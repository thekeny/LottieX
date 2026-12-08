"""Compare LottieX and nginx on Linux using the same HTTP backend."""

import argparse
from concurrent.futures import ProcessPoolExecutor, wait
from contextlib import contextmanager
from datetime import datetime, timezone
import hashlib
import http.client
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import math
import multiprocessing
import os
from pathlib import Path
import platform
import re
import signal
import statistics
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
from urllib.parse import urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from common import BINARY
from proxy import free_port
from smoke import running


ASSET = b"A" * 16384
CLIENT_COUNTS = (1, 8)
RUNS = 3
WARMUP_REQUESTS = 50
PSS_INTERVAL = 0.05


def load(port, path, expected, requests):
    durations = []
    errors = 0

    for _ in range(requests):
        client = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        started = time.perf_counter_ns()
        try:
            client.request("GET", path, headers={"Connection": "close"})
            response = client.getresponse()
            if response.status == 200 and response.read() == expected:
                durations.append((time.perf_counter_ns() - started) / 1_000_000)
            else:
                errors += 1
        except (OSError, http.client.HTTPException):
            errors += 1
        finally:
            client.close()

    return durations, errors


def measure(pool, port, path, expected, clients, requests, pid=None):
    start = time.perf_counter()
    futures = [pool.submit(load, port, path, expected, requests) for _ in range(clients)]
    pending = futures
    memory = []
    while pid is not None:
        _, pending = wait(pending, timeout=PSS_INTERVAL)
        if not pending:
            break

        pss = memory_kib(pid)
        if any(not future.done() for future in pending):
            memory.append(pss)

    wait(futures)
    elapsed = time.perf_counter() - start
    latencies = []
    errors = 0

    for future in futures:
        times, failures = future.result()
        latencies.extend(times)
        errors += failures

    latencies.sort()
    return {
        "attempts": clients * requests,
        "elapsed_seconds": elapsed,
        "requests_per_second": len(latencies) / elapsed,
        "p95_ms": percentile(latencies, 0.95),
        "p99_ms": percentile(latencies, 0.99),
        "errors": errors,
        "peak_pss_kib": max(memory, default=None),
        "pss_samples": len(memory),
    }


def percentile(sorted_values, fraction):
    return sorted_values[math.ceil(len(sorted_values) * fraction) - 1] if sorted_values else None


def memory_kib(pid):
    path = Path(f"/proc/{pid}")
    children = (path / "task" / str(pid) / "children").read_text().split()

    with (path / "smaps_rollup").open() as stats:
        own = next(int(line.split()[1]) for line in stats if line.startswith("Pss:"))

    return own + sum(memory_kib(int(child)) for child in children)


@contextmanager
def nginx_server(binary, directory, port, upstream):
    config = directory / "nginx.conf"
    config.write_text(f"""
worker_processes 8;
daemon off;
pid {directory}/nginx.pid;
error_log stderr error;
events {{ worker_connections 256; }}
http {{
    log_format benchmark '$time_iso8601 $request_method $uri $status $request_time $body_bytes_sent $upstream_addr $request_id';
    access_log /dev/stdout benchmark;
    sendfile on;
    keepalive_timeout 0;
    client_header_timeout 30s;
    client_body_timeout 30s;
    send_timeout 30s;
    server {{
        listen 127.0.0.1:{port};
        root {directory}/public;
        location /api/ {{
            proxy_pass {upstream}/;
            proxy_http_version 1.1;
            proxy_set_header Connection close;
            proxy_set_header Host $http_host;
            proxy_set_header X-Forwarded-For $remote_addr;
            proxy_set_header X-Forwarded-Host $http_host;
            proxy_set_header X-Forwarded-Proto $scheme;
            proxy_set_header X-Forwarded-Port $server_port;
            proxy_set_header X-Request-Id $request_id;
            proxy_buffering off;
            proxy_next_upstream off;
            proxy_connect_timeout 3s;
            proxy_read_timeout 30s;
            proxy_send_timeout 30s;
        }}
    }}
}}
""")

    with subprocess.Popen(
        [binary, "-p", str(directory), "-c", str(config), "-e", "stderr"],
        stdout=subprocess.DEVNULL
    ) as process:
        try:
            for _ in range(100):
                if process.poll() is not None:
                    raise RuntimeError("nginx exited at startup")

                times, _ = load(port, "/asset.bin", ASSET, 1)
                if times:
                    break

                time.sleep(0.05)
            else:
                raise RuntimeError("nginx did not start")

            yield process
        finally:
            if process.poll() is None:
                process.send_signal(signal.SIGQUIT)
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                    raise


class BenchmarkBackend(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        if self.path != "/bench":
            self.send_error(404)
            return

        body = b"benchmark response\n"
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_):
        pass


class BackendServer(ThreadingHTTPServer):
    request_queue_size = 128


@contextmanager
def benchmark_backend(origin):
    if origin:
        yield origin
        return

    with BackendServer(("127.0.0.1", 0), BenchmarkBackend) as server:
        thread = threading.Thread(target=server.serve_forever)
        thread.start()
        try:
            yield f"http://127.0.0.1:{server.server_port}"
        finally:
            server.shutdown()
            thread.join()


def backend_response(upstream):
    url = urlsplit(upstream)
    if (
        url.scheme != "http" or not url.hostname or not url.port or url.username is not None
        or url.path or url.query or url.fragment or not url.hostname.isascii()
        or any(char not in "abcdefghijklmnopqrstuvwxyz0123456789.-:" for char in url.hostname.lower())
    ):
        raise ValueError("Backend must be an HTTP origin with an explicit port")

    client = http.client.HTTPConnection(url.hostname, url.port, timeout=5)
    try:
        client.request("GET", "/bench")
        response = client.getresponse()
        if response.status != 200:
            raise RuntimeError("Backend GET /bench must return 200")
        return response.read()
    finally:
        client.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nginx", default="nginx", help="path to nginx")
    parser.add_argument("--backend", help="HTTP origin serving a fixed GET /bench (default: built-in fixture)")
    parser.add_argument("--requests", type=int, default=500, help="requests per client per run")
    parser.add_argument("--archive", type=Path, help="release archive containing the binary under test")
    parser.add_argument("--output", type=Path, help="write a JSON report instead of JSON Lines to stdout")
    args = parser.parse_args()
    if args.requests < 1:
        parser.error("--requests must be positive")

    fetch = subprocess.check_output([BINARY, "fetch"], text=True)
    version = re.search(r"Version:\s+(\S+)", fetch).group(1)
    build = re.search(r"Build:\s+(\S+)", fetch).group(1)
    nginx_version = subprocess.check_output(
        [args.nginx, "-v"], stderr=subprocess.STDOUT, text=True
    ).strip().removeprefix("nginx version: ")
    nginx_build = subprocess.check_output([args.nginx, "-V"], stderr=subprocess.STDOUT, text=True).strip()
    cpu = next((line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines()
                if line.startswith("model name")), platform.machine())
    archive = None
    if args.archive is not None:
        with tarfile.open(args.archive) as bundle, bundle.extractfile("lttx") as packaged, BINARY.open("rb") as binary:
            if hashlib.file_digest(packaged, "sha256").digest() != hashlib.file_digest(binary, "sha256").digest():
                parser.error("--archive must contain the same lttx binary used for the benchmark")
        with args.archive.open("rb") as source:
            archive = {
                "name": args.archive.name,
                "bytes": args.archive.stat().st_size,
                "sha256": hashlib.file_digest(source, "sha256").hexdigest(),
            }

    metadata = {
        "date_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "system": platform.platform(),
        "distribution": platform.freedesktop_os_release().get("PRETTY_NAME"),
        "cpu": cpu,
        "logical_cpus_available": len(os.sched_getaffinity(0)),
        "python": platform.python_version(),
        "versions": {"lottiex": version, "lottiex_build": build, "nginx": nginx_version, "nginx_build": nginx_build},
        "settings": {
            "lottiex": {"workers": 8, "queue": 64, "keep_alive": False, "tcp_defer_accept_seconds": 1},
            "nginx": {"worker_processes": 8, "worker_connections": 256, "sendfile": True,
                      "keep_alive": False, "proxy_buffering": False, "proxy_next_upstream": False},
            "both": {"access_log": "/dev/null", "client_timeout_seconds": 30,
                     "upstream_connect_timeout_seconds": 3, "upstream_io_timeout_seconds": 30},
        },
        "workload": {
            "http": "HTTP/1.1",
            "connections": "one per request",
            "client_io_timeout_seconds": 5,
            "backend": "external HTTP origin" if args.backend else "built-in Python ThreadingHTTPServer",
            "clients": CLIENT_COUNTS,
            "requests_per_client": args.requests,
            "warmup_requests_per_client": WARMUP_REQUESTS,
            "runs": RUNS,
            "pss_sample_interval_seconds": PSS_INTERVAL,
        },
        "archive": archive,
    }
    if args.output is None:
        print(json.dumps(metadata), flush=True)
    results = []

    with (
        tempfile.TemporaryDirectory() as temporary,
        benchmark_backend(args.backend) as origin,
        ProcessPoolExecutor(max_workers=max(CLIENT_COUNTS), mp_context=multiprocessing.get_context("spawn")) as pool,
    ):
        proxy_body = backend_response(origin)
        directory = Path(temporary)
        (directory / "public").mkdir()
        (directory / "public/asset.bin").write_bytes(ASSET)

        lottiex_port, nginx_port = free_port(), free_port()
        config = directory / "lottiex.json"
        config.write_text(json.dumps({
            "server": {"host": "127.0.0.1", "port": lottiex_port},
            "static": {"enabled": True, "root": "public", "index": "index.html"},
            "upstreams": {"api": origin},
            "routes": [
                {"path": "/api", "match": "prefix", "action": "proxy", "upstream": "api", "strip_prefix": True}
            ]
        }))

        with (
            running(config, "127.0.0.1", lottiex_port) as lottiex,
            nginx_server(args.nginx, directory, nginx_port, origin) as nginx,
        ):
            servers = (("lottiex", lottiex_port, lottiex.pid), ("nginx", nginx_port, nginx.pid))
            idle_pss = {name: [] for name, _, _ in servers}
            for _ in range(5):
                for name, _, pid in servers:
                    idle_pss[name].append(memory_kib(pid))
                time.sleep(PSS_INTERVAL)

            scenarios = (("/asset.bin", ASSET), ("/api/bench", proxy_body))
            for scenario, (path, expected) in enumerate(scenarios):
                for concurrency, clients in enumerate(CLIENT_COUNTS):
                    runs = {name: [] for name, _, _ in servers}
                    for _, port, _ in servers:
                        measure(pool, port, path, expected, clients, WARMUP_REQUESTS)

                    for iteration in range(RUNS):
                        order = servers if (scenario + concurrency + iteration) % 2 == 0 else reversed(servers)
                        for name, port, pid in order:
                            runs[name].append(measure(pool, port, path, expected, clients, args.requests, pid))

                    for name, samples in runs.items():
                        error_count = sum(sample["errors"] for sample in samples)
                        attempts = sum(sample["attempts"] for sample in samples)
                        result = {
                            "server": name, "path": path, "clients": clients, "body_bytes": len(expected),
                            "median_rps": statistics.median(sample["requests_per_second"] for sample in samples),
                            "median_p95_ms": median_metric(samples, "p95_ms"),
                            "median_p99_ms": median_metric(samples, "p99_ms"),
                            "median_peak_pss_kib": median_metric(samples, "peak_pss_kib"),
                            "error_rate_percent": 100 * error_count / attempts,
                            "errors": error_count,
                            "attempts": attempts,
                            "runs": samples,
                        }
                        results.append(result)
                        if args.output is None:
                            print(json.dumps(result), flush=True)

    memory = {name: {"median_kib": statistics.median(samples), "samples_kib": samples}
              for name, samples in idle_pss.items()}
    if args.output is None:
        print(json.dumps({"idle_pss": memory}), flush=True)
    else:
        report = {"metadata": metadata, "idle_pss": memory, "results": results}
        args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


def median_metric(samples, key):
    values = [sample[key] for sample in samples if sample[key] is not None]
    return statistics.median(values) if values else None


if __name__ == "__main__":
    main()
