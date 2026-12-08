"""Run against a built binary: python3 tests/smoke.py."""

import concurrent.futures
from contextlib import contextmanager
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import tempfile
import time

from common import BINARY, cli


@contextmanager
def running(config, host, port):
    with tempfile.TemporaryFile() as log:
        process = subprocess.Popen([BINARY, "run", "--config", config], stdout=log)
        ready = f" listening on {host}:{port}\n".encode()

        try:
            # A readiness connection can consume the only slot in the queue.
            for _ in range(100):
                if process.poll() is not None:
                    raise RuntimeError("Server exited at startup")
                if ready in os.pread(log.fileno(), 4096, 0):
                    break
                time.sleep(.05)
            else:
                raise RuntimeError("Server did not start")

            yield process
        finally:
            if process.poll() is None:
                process.send_signal(signal.SIGTERM)
                try:
                    process.wait(timeout=35)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                    raise

            assert process.returncode == 0, process.returncode


def receive(client):
    chunks = []

    while chunk := client.recv(65536):
        chunks.append(chunk)

    header, body = b"".join(chunks).split(b"\r\n\r\n", 1)
    return int(header.split()[1]), header, body


def test_init(root):
    config = root / "lottiex.json"
    for args in (
        ("--strip-prefix",),
        ("--root",),
        ("--api", "https://backend:8000"),
        ("--config", "other.json"),
    ):
        cli("init", *args, cwd=root, success=False)
        assert not config.exists()

    cli("init", cwd=root)
    original = config.read_bytes()
    assert json.loads(original) == {
        "server": {"host": "127.0.0.1", "port": 8080},
        "static": {"enabled": True, "root": "./public", "index": "index.html"},
    }
    cli("check", cwd=root)
    output = cli("explain", "GET /?v=1", cwd=root).stdout.splitlines()
    assert output == ["Rule: default static", f"File: {root / 'public/index.html'}"]

    result = cli("init", "--api", "http://127.0.0.1:8000", cwd=root, success=False)
    assert "already exists" in result.stderr
    assert config.read_bytes() == original

    config.unlink()
    target = root / "missing-config.json"
    config.symlink_to(target)
    cli("init", cwd=root, success=False)
    assert config.is_symlink() and not target.exists()


def test_config_errors(config, settings):
    def expect_error(contents, path, expected):
        config.write_text(contents)
        result = cli("check", "--config", config, success=False)
        assert f"{path} (expected {expected}" in result.stderr, result.stderr

    expect_error('{"server":', "$", "valid JSON, parse error at byte")
    expect_error("[]", "$", "a JSON object")
    expect_error("{}", "server", "a JSON object")
    expect_error(json.dumps({**settings, "static": []}), "static", "a JSON object")

    server = settings["server"]
    files = settings["static"]
    missing_port = {key: value for key, value in server.items() if key != "port"}
    expect_error(json.dumps({**settings, "server": missing_port}),
                 "server.port", "an integer from 1 to 65535")

    for field, value, expected in (
        ("host", "localhost", "a numeric IPv4 or IPv6 address"),
        ("host", "127.0.0.1\0bad", "a numeric IPv4 or IPv6 address"),
        ("port", 0, "an integer from 1 to 65535"),
        ("port", 65536, "an integer from 1 to 65535"),
        ("port", "8080", "an integer from 1 to 65535"),
        ("workers", -1, "an integer from 1 to 128"),
        ("trusted_proxies", {}, "a JSON array"),
    ):
        contents = json.dumps({**settings, "server": {**server, field: value}})
        expect_error(contents, f"server.{field}", expected)

    for proxy in ("localhost", 42):
        proxies = ["127.0.0.1", proxy]
        contents = json.dumps({**settings, "server": {**server, "trusted_proxies": proxies}})
        expect_error(contents, "server.trusted_proxies[1]", "a numeric IPv4 or IPv6 address")

    for field, value, expected in (
        ("enabled", "true", "a JSON boolean"),
        ("root", "nonexistent", "an existing directory"),
        ("index", "../secret", "a non-empty relative path"),
        ("index", "/absolute", "a non-empty relative path"),
        ("index", "", "a non-empty relative path"),
    ):
        contents = json.dumps({**settings, "static": {**files, field: value}})
        expect_error(contents, f"static.{field}", expected)


def main():
    help_output = cli("help").stdout
    assert "Usage:" in help_output and "  fetch " in help_output and "  init " in help_output
    assert "  explain " in help_output

    fetch = cli("fetch").stdout
    assert "LottieX" in fetch and "Version:" in fetch
    assert "https://lottiex.ru" in fetch
    assert "https://github.com/thekeny/LottieX" in fetch
    assert "\x1b" not in fetch

    cli("version", success=False)
    cli("fetch", "extra", success=False)
    cli("unknown", success=False)
    cli("run", "--config", success=False)
    cli("explain", success=False)

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        public = root / "public"
        public.mkdir()

        (public / "index.html").write_bytes(b"hello")
        (public / "empty.txt").write_bytes(b"")
        test_init(root)

        large = bytes(range(256)) * 8192
        (public / "large.bin").write_bytes(large)

        (public / "%2e%2e").mkdir()
        (public / "%2e%2e" / "literal.txt").write_bytes(b"decoded once")
        (public / "hash#name.txt").write_bytes(b"hash")

        (public / "sub").mkdir()
        (public / "sub" / "index.html").write_bytes(b"nested")
        (public / "custom.html").write_bytes(b"custom index")

        (root / "secret").write_bytes(b"secret")
        (public / "escape").symlink_to(root / "secret")
        (public / "outside").symlink_to(root, target_is_directory=True)
        (public / "inside").symlink_to(public / "sub", target_is_directory=True)
        (public / "outside-index").mkdir()
        (public / "outside-index" / "index.html").symlink_to(root / "secret")
        (public / "no-index").mkdir()

        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]

        config = root / "config.json"
        settings = {
            "server": {
                "host": "127.0.0.1",
                "port": port
            },
            "static": {
                "enabled": True,
                "root": "public",
                "index": "index.html"
            }
        }

        def save():
            config.write_text(json.dumps(settings))

        def request(path="/", method="GET", raw=None):
            with socket.create_connection(("127.0.0.1", port), timeout=3) as client:
                client.sendall(
                    raw or f"{method} {path} HTTP/1.1\r\nHost: localhost\r\n\r\n".encode()
                )
                return receive(client)

        test_config_errors(config, settings)
        save()
        cli("check", "--config", config)
        cli("explain", "GET", "--config", config, success=False)

        with running(config, "127.0.0.1", port) as process:
            cli("run", "--config", config, success=False)  # Occupied port

            status, headers, body = request()
            assert status == 200 and body == b"hello"
            assert b"Server: LottieX" in headers and b"Connection: close" in headers
            assert b"Content-Type: text/html; charset=utf-8" in headers

            status, headers, body = request(method="HEAD")
            assert status == 200 and b"Content-Length: 5" in headers and not body

            assert request("/?x=1")[2] == b"hello"
            assert request("/sub/")[2] == b"nested"
            assert request("/inside/")[2] == b"nested"
            assert request("/%252e%252e/literal.txt")[2] == b"decoded once"
            assert request("/hash%23name.txt")[2] == b"hash"

            for target, method, file in (
                ("/?x=1", "GET", "index.html"),
                ("/inside/", "HEAD", "sub/index.html"),
                ("/%252e%252e/literal.txt", "GET", "%2e%2e/literal.txt"),
                ("/hash%23name.txt", "GET", "hash#name.txt")
            ):
                output = cli("explain", f"{method} {target}", "--config", config).stdout.splitlines()
                assert output == ["Rule: default static", f"File: {public / file}"]

            assert request("/large.bin")[2] == large
            status, headers, body = request("/large.bin", method="HEAD")
            assert status == 200 and f"Content-Length: {len(large)}".encode() in headers and not body
            assert b"Content-Type: application/octet-stream" in headers

            status, headers, body = request(raw=(
                b"GET /large.bin HTTP/1.1\r\nHost: localhost\r\nRange: bytes=0-9\r\n\r\n"
            ))
            assert status == 206 and body == large[:10]
            assert f"Content-Range: bytes 0-9/{len(large)}".encode() in headers

            status, headers, body = request("/empty.txt")
            assert status == 200 and b"Content-Length: 0" in headers and not body

            for path, reason in (
                ("/missing", "path does not exist"),
                ("/../secret", "parent traversal"),
                ("/%2e%2e/secret", "parent traversal"),
                ("/escape", "path is outside the static root"),
                ("/outside/secret", "path is outside the static root"),
                ("/outside-index/", "directory index is outside the static root"),
                ("/no-index/", "directory index does not exist")
            ):
                assert request(path)[0] == 404, path
                output = cli("explain", f"GET {path}", "--config", config).stdout
                assert "404 Not Found:" in output and reason in output

            for path in ("/%zz", "/%00", "/%5csecret", "/%"):
                assert request(path)[0] == 400, path
                assert "400 Bad Request:" in cli("explain", f"GET {path}", "--config", config).stdout

            for method in ("POST", "PUT", "DELETE", "OPTIONS", "PATCH", "TRACE"):
                status, headers, _ = request(method=method)
                assert status == 405 and b"Allow: GET, HEAD" in headers, method
                assert "405 Method Not Allowed:" in cli("explain", f"{method} /", "--config", config).stdout

            assert request(raw=b"GET / HTTP/1.1\r\n\r\n")[0] == 400
            assert request(raw=b"GET / HTTP/1.1\r\nHost:\r\n\r\n")[0] == 400
            assert request(raw=b"GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n")[0] == 400
            assert request(raw=(
                b"GET / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 00\r\n\r\n"
            ))[0] == 200

            with concurrent.futures.ThreadPoolExecutor(max_workers=8) as executor:
                assert all(
                    result[0] == 200
                    for result in executor.map(lambda _: request(), range(32))
                )

            process.send_signal(signal.SIGINT)
            assert process.wait(timeout=7) == 0

        settings["static"]["index"] = "custom.html"
        save()
        with running(config, "127.0.0.1", port):
            assert request()[2] == b"custom index"
            output = cli("explain", "GET /", "--config", config).stdout
            assert f"File: {public / 'custom.html'}\n" in output

        settings["server"].update(workers=1, queue=1)
        save()
        with running(config, "127.0.0.1", port) as process:
            with socket.create_connection(("127.0.0.1", port), timeout=3) as active:
                active.sendall(b"GET /large.bin HTTP/1.1\r\nHost: localhost\r\n")
                time.sleep(.1)

                with socket.create_connection(("127.0.0.1", port), timeout=3) as queued:
                    queued.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n")
                    time.sleep(.1)
                    process.send_signal(signal.SIGTERM)
                    time.sleep(.2)
                    assert process.poll() is None

                    active.sendall(b"\r\n")
                    assert receive(active)[2] == large
                    assert receive(queued)[2] == b"custom index"

            assert process.wait(timeout=7) == 0

        del settings["server"]["workers"], settings["server"]["queue"]
        settings["static"]["enabled"] = False
        settings["static"]["root"] = "nonexistent"
        save()
        cli("check", "--config", config)

        with running(config, "127.0.0.1", port):
            assert request()[0] == 404
            assert request(method="HEAD")[0::2] == (404, b"")
            assert request(method="POST")[0] == 405
            output = cli("explain", "HEAD /", "--config", config).stdout
            assert "404 Not Found: static serving is disabled" in output

        settings["static"]["index"] = "index.html"
        settings["server"]["host"] = "::1"
        save()
        cli("check", "--config", config)

        try:
            with socket.socket(socket.AF_INET6) as probe:
                probe.bind(("::1", 0))
                settings["server"]["port"] = probe.getsockname()[1]
        except OSError:
            print("IPv6 listener check skipped: loopback unavailable")
        else:
            save()
            with running(config, "::1", settings["server"]["port"]):
                with socket.create_connection(
                    ("::1", settings["server"]["port"]), timeout=3
                ) as client:
                    client.sendall(b"GET / HTTP/1.1\r\nHost: [::1]\r\n\r\n")
                    assert receive(client)[0] == 404

    print("HTTP integration checks passed")


if __name__ == "__main__":
    main()
