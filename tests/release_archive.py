"""Verify a Linux x86_64 release archive as an unprivileged user."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import platform
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
from urllib.error import URLError
from urllib.request import build_opener, ProxyHandler


class Api(BaseHTTPRequestHandler):
    def do_GET(self):
        body = self.path.encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_):
        pass


def verify(directory):
    if (platform.system(), platform.machine()) != ("Linux", "x86_64") or os.geteuid() == 0:
        raise RuntimeError("Run this check on Linux x86_64 as an unprivileged user")

    archive = directory / "lottiex-linux-x86_64.tar.gz"
    subprocess.run(["sha256sum", "--check", "--strict", "SHA256SUMS"], cwd=directory, check=True)

    with tempfile.TemporaryDirectory() as temporary, ThreadingHTTPServer(("127.0.0.1", 0), Api) as api:
        project = Path(temporary)
        bin_dir = project / ".local/bin"
        bin_dir.mkdir(parents=True)
        binary = bin_dir / "lttx"
        with tarfile.open(archive) as bundle, bundle.extractfile("lttx") as source, binary.open("wb") as target:
            shutil.copyfileobj(source, target)
        binary.chmod(0o755)

        public = project / "public"
        public.mkdir()
        static = b"LottieX release static check\n"
        (public / "index.html").write_bytes(static)
        upstream = f"http://127.0.0.1:{api.server_port}"
        subprocess.run([binary, "init", "--api", upstream, "--strip-prefix"], cwd=project, check=True)

        config_path = project / "lottiex.json"
        config = json.loads(config_path.read_text())
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        config["server"]["port"] = port
        config_path.write_text(json.dumps(config))
        subprocess.run([binary, "check"], cwd=project, check=True)

        thread = threading.Thread(target=api.serve_forever)
        thread.start()
        try:
            origin = f"http://127.0.0.1:{port}"
            client = build_opener(ProxyHandler({}))
            with subprocess.Popen([binary, "run"], cwd=project) as process:
                try:
                    deadline = time.monotonic() + 10
                    while True:
                        try:
                            with client.open(origin + "/", timeout=2) as response:
                                assert response.status == 200 and response.read() == static
                            break
                        except URLError:
                            if process.poll() is not None or time.monotonic() >= deadline:
                                raise
                            time.sleep(0.05)

                    with client.open(origin + "/api/health?check=archive", timeout=5) as response:
                        assert response.status == 200 and response.read() == b"/health?check=archive"
                    assert process.poll() is None, "Server exited before SIGTERM"
                finally:
                    if process.poll() is None:
                        process.terminate()
                    try:
                        status = process.wait(timeout=35)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                        raise

                assert status == 0, f"Server exited with {status}"
        finally:
            api.shutdown()
            thread.join()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(f"Usage: {sys.argv[0]} RELEASE_DIRECTORY")
    started = time.monotonic()
    verify(Path(sys.argv[1]).resolve())
    print(f"Release archive verified in {time.monotonic() - started:.2f}s")
