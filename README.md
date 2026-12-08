<div align="center">
  <img src="public/logo.png" alt="LottieX" width="336">
  <h1>LottieX - Reverse Proxy and HTTP Server</h1>
  <p>LOTT-ee eks /ˈlɒti ɛks/</p>
  <p><strong>Route requests to your apps and serve static files from one address.</strong></p>
  <p>
    <img src="https://img.shields.io/badge/version-0.2.1-2ea44f" alt="Version 0.2.1">
    <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20">
    <img src="https://img.shields.io/badge/platform-Linux-FCC624?logo=linux&amp;logoColor=black" alt="Linux">
    <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue" alt="MIT license"></a>
  </p>
  <p>
    <a href="docs/en.md">English documentation</a> •
    <a href="docs/ru.md">Russian documentation</a> •
    <a href="lottiex.json">Configuration</a> •
    <a href="LICENSE">License</a>
  </p>
</div>

---

## Quick start

### Install

```bash
curl -fsSL https://lottiex.ru/install.sh | bash
```

The Linux x86_64 installer puts `lttx` in `~/.local/bin`. To build from a checkout, run `./scripts/install.sh`.

### Serve static files and proxy `/api`

Put your site in `public/` and use your running API’s URL after `--api`.

```bash
lttx init --api http://127.0.0.1:8000
lttx run
```

Open http://localhost:8080 for the site. Requests under `/api` go to your backend. If you already have a `lottiex.json`, edit it directly.

### Change the backend path

Set `strip_prefix` to `true` on the `/api` route in `lottiex.json` and restart LottieX. A request to `/api/users` now reaches the backend as `/users`.

### Find a proxy error

In your browser’s Network tab, open the failed request and copy its response header `X-Request-Id`. In the terminal where LottieX is running, find the matching `request_id` and read the `error=` field.

## Features

- **Static file serving:** GET and HEAD, extension-based MIME types and configurable directory indexes.
- **Reverse proxy:** exact and segment-prefix routes, optional prefix stripping, request bodies, redirects, cookies and streaming SSR/SSE.
- **JSON configuration:** numeric IPv4/IPv6 listener, DNS names for upstream services, and configurable limits and timeouts.
- **Configuration validation:** the `check` command validates settings and the static root without starting the server.
- **Path containment:** requests containing `..` and symlinks that resolve outside the static root receive 404.
- **File streaming:** files are read in blocks of up to 64 KiB without loading the entire file into a response string.
- **Concurrent requests:** 8 worker threads, a queue of up to 64 connections and 30-second read and write timeouts.
- **Graceful shutdown:** SIGINT and SIGTERM stop new work from entering the queue and let accepted work finish.
- **Offline builds:** cpp-httplib and nlohmann/json are bundled in the repository.

## Configuration

The supplied [`lottiex.json`](lottiex.json):

```json
{
  "server": { "host": "0.0.0.0", "port": 8080 },
  "static": { "enabled": true, "root": "./public", "index": "index.html" }
}
```

A relative `static.root` is resolved against the configuration file's directory. Use a numeric IP address for `server.host`, such as `127.0.0.1`, `0.0.0.0` or `::1`; the hostname `localhost` is not accepted in the configuration.

To use a different configuration file:

```bash
lttx check --config /path/to/lottiex.json
lttx run --config /path/to/lottiex.json
```

Fields in the example are required. Routing and server limits are optional. See the [English](docs/en.md#4-configuration) or [Russian](docs/ru.md#4-конфигурация) reference for field types, validation rules and examples.

## Commands

| Command | Purpose |
| :--- | :--- |
| `lttx init [--root PATH] [--api URL] [--strip-prefix]` | Create a configuration for static files and an optional API |
| `lttx run [--config PATH]` | Start the server |
| `lttx check [--config PATH]` | Validate configuration |
| `lttx explain 'GET /api/users?limit=10' [--config PATH]` | Show the matching rule, upstream URL, static file or reason for a 404 without starting the server |
| `lttx fetch` | Show the version, build mode, platform, license and project links alongside an ASCII axolotl |
| `lttx help` | Show usage; also displayed when invoked without arguments |
| `make release` | Build with `-O2 -DNDEBUG` |
| `make debug` | Build with `-O0 -g` |
| `make clean` | Remove build artifacts |

Both build modes write `build/lttx` and use separate object directories.

## Releases and website

To build and serve the LottieX website with `lttx` itself, run `npm --prefix website ci` once, then `make serve-website` from the repository root and open http://127.0.0.1:8080. [Website instructions](website/README.md)

The Pages workflow deploys the website and serves the installer at `/LottieX/install.sh`. Set **Settings → Pages → Build and deployment → Source** to **GitHub Actions** to enable deployment.

To publish a release, sign in with GitHub CLI using `gh auth login`, commit the desired version in `includes/lottiex/LottieX.hpp` on `master`, and run `./scripts/release.sh`. The script pushes `master` and the matching `vX.Y.Z` tag to `origin` and requests the GitHub Actions workflow that builds, tests, and publishes the Linux x86_64 archive. Use `./scripts/release.sh --package` to build the archive and checksum locally in `build/release-assets/`.

## Deploy a stack on one VM

Run `./examples/fullstack/demo up` to build a Next.js notes app, FastAPI, PostgreSQL and LottieX from this checkout. Open http://127.0.0.1:8080 to try sign-in, notes and file uploads through one origin. [Fullstack demo instructions](examples/fullstack/README.md)

Set your HTTP service addresses and routes in `lottiex.json`. The included Docker Compose and VM examples connect Next.js, FastAPI, PostgreSQL and Grafana. The public HTTPS variant starts Caddy for automatic certificates and keeps the LottieX port internal. [Deployment instructions](examples/reverse-proxy/README.md)

## Verification

Smoke tests start their own local servers:

```bash
make release
python3 tests/smoke.py
python3 tests/proxy.py
make debug
python3 tests/smoke.py
python3 tests/proxy.py
make release
```

Both HTTP suites run on pull requests. The release workflow verifies the Linux x86_64 archive on clean Debian before publishing it.

## Benchmarks

![Successful requests per second for LottieX and Nginx, serving a file and proxying an API with 1 and 8 clients](website/public/benchmarks/throughput.png)

[Full results and methodology](docs/en.md#comparison-with-nginx) · [Результаты и методика](docs/ru.md#сравнение-с-nginx)

## Scope

LottieX serves and proxies HTTP/1.1, with one request per connection. A directory index comes from `static.index` and missing files return 404. Caddy handles public TLS in the deployment example. The HTTP proxy supports SSR and SSE. Applications that use Grafana Live require WebSocket support.

## Dependencies

- [cpp-httplib](https://github.com/yhirose/cpp-httplib): networking; [bundled license](includes/cpp-httplib/LICENSE).
- [nlohmann/json](https://github.com/nlohmann/json): JSON parsing; [bundled license](includes/nlohmann/LICENSE).

LottieX is distributed under the [MIT license](LICENSE). Third-party dependencies retain their own licenses.
