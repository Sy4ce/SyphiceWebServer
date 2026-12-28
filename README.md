# Syphice Web Server (SWS)

A lightweight, nginx-like HTTP server built with C++ and the [Drogon](https://github.com/drogonframework/drogon) framework. SWS provides virtual server (virtual host) support, file-system-based routing, per-endpoint configuration, and reverse proxy forwarding — all driven by simple INI configuration files.

## Table of Contents

- [Architecture Overview](#architecture-overview)
- [Quick Start](#quick-start)
  - [Prerequisites](#prerequisites)
  - [Build](#build)
  - [Run](#run)
- [Configuration](#configuration)
  - [Global Configuration (sws.ini)](#global-configuration-swsini)
  - [Virtual Server Configuration (xxx.ini)](#virtual-server-configuration-xxxini)
  - [Per-File Endpoint Configuration (.swscf)](#per-file-endpoint-configuration-swscf)
  - [Proxy Endpoint Configuration (.swstg)](#proxy-endpoint-configuration-swstg)
- [How Routing Works](#how-routing-works)
- [Project Structure](#project-structure)
- [Development](#development)
  - [Git Branch Strategy](#git-branch-strategy)
  - [Building from Source](#building-from-source)
- [Continuous Integration and Releases](#continuous-integration-and-releases)
- [License](#license)

---

## Architecture Overview

```
                    ┌──────────────────────────────────┐
                    │         Incoming Request          │
                    └────────────────┬─────────────────┘
                                     │
                                     ▼
                    ┌──────────────────────────────────┐
                    │    Match Host header against     │
                    │    virtual server configs         │
                    └────────────────┬─────────────────┘
                                     │
                          ┌──────────┴──────────┐
                          │  Virtual Server      │
                          │  domain → root dir   │
                          └──────────┬──────────┘
                                     │
                          ┌──────────┴──────────┐
                          │  Resolve path to     │
                          │  filesystem:         │
                          │  /a/b/c.html →       │
                          │  <root>/a/b/c.html   │
                          └──────────┬──────────┘
                                     │
                    ┌────────────────┼────────────────┐
                    │                │                │
                    ▼                ▼                ▼
            ┌──────────────┐ ┌──────────────┐ ┌──────────────┐
            │ .swstg found │ │ File exists  │ │  404 Not     │
            │  → Proxy to  │ │ → Serve file │ │  Found       │
            │   backend    │ │ (+ .swscf)   │ │              │
            └──────────────┘ └──────────────┘ └──────────────┘
```

**Request processing priority:**
1. **Proxy (.swstg)** — If `<root>/path.swstg` exists, forward the request to the configured backend.
2. **Static file** — If the file at `<root>/path` exists, serve it directly. Apply `.swscf` config if present.
3. **Clean URL** — Try appending `.html` to the path.
4. **Directory index** — If the path is a directory, look for `index.html` inside it.
5. **404** — Return a 404 response.

---

## Quick Start

### Prerequisites

- **C++17** compatible compiler (GCC 8+, Clang 7+, MSVC 2019+)
- **CMake** 3.16 or higher
- **OpenSSL**, **brotli**, and **zlib** development headers (required by Drogon)

> **Drogon is downloaded automatically by CMake** via `FetchContent` — no manual
> installation needed. If Drogon is already installed on your system, the system
> copy is used preferentially.
>
> On Windows, the CI workflow obtains Drogon through vcpkg (`drogon:x64-windows-static`).
> For local builds, install that port, pass the vcpkg toolchain file to CMake and use
> `-DSWS_STATIC_MSVC_RUNTIME=ON` so the project matches the static CRT.

On Ubuntu/Debian:

```bash
sudo apt install build-essential cmake libssl-dev libbrotli-dev zlib1g-dev
```

### Build

```bash
# Clone the repository
git clone https://github.com/Sy4ce/SyphiceWebServer.git
cd SyphiceWebServer
git checkout develop

# Configure and build (Drogon is fetched automatically if not installed)
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j$(nproc)
```

### Run

```bash
# From the project root directory
cd ..
./build/sws

# Or specify a custom config file path
./build/sws /path/to/custom/sws.ini
```

Then visit `http://localhost:8080` in your browser (make sure your Host header matches a configured virtual server, or use `curl -H "Host: example.com" http://localhost:8080`).

---

## Configuration

SWS uses a layered INI-based configuration system:

| Level | File | Scope |
|-------|------|-------|
| Global | `sws.ini` | Server-wide settings (port, threads, vhosts directory) |
| Virtual Server | `sites/*.ini` | Per-domain settings (domain, document root) |
| Per-File Endpoint | `<root>/path.swscf` | Cache headers, content-type overrides for a specific file |
| Proxy Endpoint | `<root>/path.swstg` | Backend target for reverse-proxying a specific path |

### Global Configuration (sws.ini)

```ini
[global]
port = 8080                  ; Listening port (all interfaces)
threads = 4                  ; Number of worker threads
vhosts_dir = sites           ; Directory containing virtual server .ini files
```

### Virtual Server Configuration (xxx.ini)

Place one `.ini` file per virtual server in the `vhosts_dir` directory:

```ini
[server]
domain = example.com         ; Domain name (matched against the Host header)
root = www/example.com       ; Document root for this virtual server
port = 0                     ; Optional port override (0 = use global port)

[ssl]
enable = false               ; Enable SSL/TLS for this virtual server
cert_file =                  ; Path to SSL certificate (PEM)
key_file =                   ; Path to SSL private key (PEM)
```
**Listener behaviour:**

- `port = 0` uses the global port for HTTP vhosts and defaults to `443` for HTTPS vhosts.
  Set an explicit `[server] port` to override.
- `[ssl] enable = true` opens an HTTPS listener with the configured `cert_file` and `key_file`.
- One certificate per port is supported. Multiple HTTPS vhosts on the same port must use the
  same certificate; otherwise startup fails with a clear error.
- Host matching is case-insensitive, ignores the port and ignores a trailing dot. A vhost only
  answers on its configured port/TLS listener, and unmatched hosts fall back to the first vhost
  on that listener.
### Per-File Endpoint Configuration (.swscf)

When a file is served, SWS checks for a corresponding `.swscf` file at the same path with the `.swscf` extension appended. This applies regardless of how the file was resolved: a direct request, a clean URL (`/blog` → `blog.html`), or a directory index (`/docs/` → `docs/index.html`). For example, for the request path `/12/34/56.html`, the config file would be `<root>/12/34/56.html.swscf`. Endpoint config files themselves are never served publicly (they return 404).

```ini
[cache]
max_age = 3600               ; Cache-Control max-age in seconds (0 = no header)

[file]
content_type =               ; Override MIME type (leave empty for auto-detect)

[headers]
X-Custom-Header = value      ; Arbitrary response headers (key = value)
X-Served-By = SWS
```

### Proxy Endpoint Configuration (.swstg)

For paths that should be forwarded to a backend service, create a `.swstg` file. For example, to proxy `/api/upload`, create `<root>/api/upload.swstg`:

```ini
[proxy]
target = http://127.0.0.1:3000   ; Backend URL (scheme required, optional base path)
timeout = 30                     ; Request timeout in seconds
```

The `.swstg` endpoint covers its own path and every path below it. The deepest matching
`.swstg` wins. Path rewriting mirrors nginx `proxy_pass`:

- If the target has **no path** (`target = http://127.0.0.1:3000`), the original request path is
  forwarded unchanged.
- If the target has an **explicit path** (`target = http://127.0.0.1:3000/` or
  `target = http://127.0.0.1:3000/v1`), the matched `.swstg` prefix is replaced by that path
  before forwarding.

| Request | Target | Upstream URL |
|---|---|---|
| `/api/upload` | `http://127.0.0.1:3000` | `http://127.0.0.1:3000/api/upload` |
| `/api/upload/image?w=200` | `http://127.0.0.1:3000` | `http://127.0.0.1:3000/api/upload/image?w=200` |
| `/api/upload` | `http://127.0.0.1:3000/` | `http://127.0.0.1:3000/` |
| `/api/upload/image` | `http://127.0.0.1:3000/` | `http://127.0.0.1:3000/image` |
| `/api/upload/image?w=200` | `http://127.0.0.1:3000/v1` | `http://127.0.0.1:3000/v1/image?w=200` |
| `/api/upload/image` | `/api/upload/image.swstg` (if present) | deepest matching config wins |

Targets must use `http://` or `https://`; query strings and fragments in the target are rejected.
The original request method, headers (except hop-by-hop headers), raw query string and body are
preserved. `.swstg` files themselves are never served publicly (they return 404).

---

## How Routing Works

Given a virtual server with `root = www/example.com`:

| Request Path | Filesystem Lookup | Result |
|---|---|---|
| `/` | `www/example.com/index.html` | Serves `index.html` |
| `/about.html` | `www/example.com/about.html` | Serves the file (with `.swscf` if present) |
| `/12/34/56.html` | `www/example.com/12/34/56.html` | Serves the file + applies `56.html.swscf` |
| `/api/upload` | `www/example.com/api/upload.swstg` exists | Proxies to configured backend |
| `/blog` | `www/example.com/blog.html` exists | Clean URL → serves `blog.html` |
| `/docs/` | `www/example.com/docs/index.html` exists | Directory index → serves `index.html` |
| `/nonexistent` | No file, no proxy config | Returns 404 |

### File System Layout Example

```
www/example.com/
├── index.html                          # Home page
├── about.html                          # Static page
├── 12/
│   └── 34/
│       ├── 56.html                     # Nested static file
│       └── 56.html.swscf               # Per-file config for 56.html
└── api/
    └── upload.swstg                    # Proxy config for /api/upload
```

---

## Project Structure

```
SyphiceWebServer/
├── .github/workflows/ci.yml    # CI: build + test + package + release
├── CMakeLists.txt              # CMake build configuration
├── LICENSE                     # Project license
├── README.md                   # This file
├── sws.ini                     # Global server configuration
├── src/
│   ├── Config.h                # Configuration data structures
│   ├── ConfigManager.h         # Config manager interface
│   ├── ConfigManager.cpp       # Config loading and lookup
│   ├── IniParser.h             # Minimal INI file parser (header-only)
│   ├── PathUtils.h             # Document-root containment / path normalization
│   ├── ProxyUtils.h            # Proxy target parsing, prefix routing, path encoding
│   ├── Version.h.in            # Version header template
│   └── main.cpp                # Entry point, routing, file serving, proxying, listeners
├── sites/
│   └── example.com.ini         # Example virtual server configuration
├── tests/
│   └── test_core.cpp           # Unit tests (no Drogon dependency)
└── www/
    └── example.com/
        ├── index.html          # Default home page
        ├── 12/
        │   └── 34/
        │       ├── 56.html     # Nested file example
        │       └── 56.html.swscf # Per-file config for 56.html
        └── api/
            └── upload.swstg    # Proxy config for /api/upload
```

---

## Development

### Git Branch Strategy

- **`main`** — Stable, production-ready releases.
- **`develop`** — Active development branch. Feature branches are merged here.
- **`feature/*`** — Feature branches for new functionality (e.g., `feature/ssl-support`).
- **`fix/*`** — Bug fix branches.
- **`release/*`** — Release preparation branches.

**Workflow:**

```bash
# Start a new feature
git checkout develop
git checkout -b feature/my-feature

# ... make changes ...

# Commit and merge back
git checkout develop
git merge feature/my-feature
```

### Building from Source

```bash
git checkout develop
mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Debug
make -j$(nproc)

# Run unit tests (built by default; disable with -DSWS_BUILD_TESTS=OFF)
ctest --output-on-failure
```

---

## Continuous Integration and Releases

[`.github/workflows/ci.yml`](.github/workflows/ci.yml) runs on every push to `develop` and `main`
and on pull requests:

1. Builds and tests SWS on `ubuntu-latest` (Drogon from FetchContent) and `windows-latest`
   (Drogon from vcpkg with the `x64-windows-static` triplet and static MSVC runtime, so the
   executable needs no extra DLLs).
2. Packages each build with `sws.ini`, `sites/`, `www/`, README and LICENSE:
   - `sws-<package_version>-linux-x64.tar.gz`
   - `sws-<package_version>-windows-x64.zip`
3. The next version is computed automatically: start from the base version in
   `CMakeLists.txt`, then take the highest stable `vX.Y.Z` tag and bump its patch if it is not
   lower than the base. Each push to `main` therefore increments the patch version; a re-run of
   an already-released commit keeps its version.
4. On push to `develop`, publishes a GitHub pre-release tagged `v<next>-dev.<run_number>` with
   package names `sws-<next>-dev.<run_number>-...`.
5. On push to `main`, publishes a release tagged `v<next>` with package names
   `sws-<next>-...`. The computed version is passed via `-DSWS_VERSION_OVERRIDE=...`, so the
   binary's reported version and artifact names match the tag without editing the source tree.

To set a higher baseline than the automatic patch increments, bump
`project(SyphiceWebServer VERSION ...)` in `CMakeLists.txt`. Otherwise, merging into `main` and
pushing is all that is needed; `develop` builds are pre-releases of the next version.

---

## License

This project is licensed under the MIT License. See the [LICENSE](LICENSE) file for details.
