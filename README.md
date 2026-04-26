# PlusBot

A high-performance Telegram bot in modern C++20 that watches a configurable
set of group chats, parses monetary amounts from messages in real time, and
reacts with a configurable text response (a `+` by default) within
**hundreds of microseconds** of the source message hitting the wire.

The bot is fully managed through a built-in web panel — no config files
to edit, no restarts to add a chat or change the response text.

> **Status:** running in production on a single VPS, ~36 hours of continuous
> uptime per restart cycle, hundreds of thousands of Telegram updates
> processed without leaks or crashes.

---

## Why C++?

Most Telegram bots are written in Python with `aiogram` or `pyrogram`,
which is fine for the vast majority of use cases. PlusBot was built for
a different requirement: **the response has to land in the chat first**,
ahead of any human or competing bot.

End-to-end latency from "message appeared in TDLib's update stream" to
"reply request sent to MTProto" is in the **microsecond range**, not the
millisecond range. Achieving this required:

- C++20 with aggressive release optimizations (`-O3 -march=native -mtune=native`)
- **TDLib** (the official Telegram library) over a thin wrapper rather than
  a third-party MTProto stack
- `jemalloc` as the allocator to keep tail latency predictable under load
- A lock-free hot path: rule lookups during message handling never take a
  mutex, only `std::atomic` reads

---

## Live Metrics (Production Snapshot)

Real numbers from a running instance on a 4 GB / 1 vCPU VPS:

| Metric                   | Value                          |
|--------------------------|--------------------------------|
| End-to-end reaction latency | **234 µs** (0.234 ms)       |
| Updates processed        | **277 000+** in one session    |
| Memory footprint (RSS)   | **62 MB**                      |
| CPU usage                | **3 %** of one vCPU            |
| Continuous uptime        | **1 d 12 h+** without restart  |
| Watched chats            | **100+** simultaneously        |

For context, a typical Python-based Telegram bot on the same hardware
runs with reaction latencies in the **30–100 ms** range — i.e. roughly
**100–400× slower** than PlusBot.

### Resource usage on a live host

Snapshot of the running process after ~36 hours of uptime, taken with
`ps` and `top`:

```
$ pidof plusbot
245210

$ ps -p 245210 -o pid,pcpu,pmem,rss,vsz,etime,cmd
    PID %CPU %MEM   RSS    VSZ     ELAPSED CMD
 245210  3.2  1.4 62524 226780  1-12:48:34 /opt/plusbot/build/plusbot

$ top -p 245210
%Cpu(s):  1.3 us,  1.0 sy,  0.0 ni, 97.7 id
MiB Mem :   4096.0 total,   2439.0 free,     99.7 used,  1557.2 buff/cache
    PID USER      PR  NI    VIRT    RES    SHR S  %CPU  %MEM     TIME+ COMMAND
 245210 root      20   0  226780  62524  27144 S   3.0   1.5  72:45.65 plusbot
```

---

## Screenshots

### Watched chats

![Chats](docs/screenshots/01_chats.png)

The "Chats" tab — add a Telegram chat by name, configure per-chat user
whitelist and amount range. Header shows live metrics: auth state,
updates seen, reactions sent, last reaction latency in microseconds.

### DM test mode

![DM test](docs/screenshots/02_dm_test.png)

Dry-run mode — react in DMs from a list of trusted users, without
spamming a real group. Useful for verifying the parser and the end-to-end
flow before going live.

### Settings

![Settings](docs/screenshots/03_settings.png)

Change the response text and the web-panel password.

---

## Features

### Message handling
- Watches an arbitrary number of Telegram group chats simultaneously
- Per-chat rules: which user IDs to react to, min/max amount range
- UTF-8-aware parser for monetary amounts written in mixed Cyrillic/Latin:
  `50000`, `50к`, `50 кк`, `2 млн`, `1.5m` are all understood
- Configurable response text (default `+`)
- Test mode: react in DMs from a whitelist of users for end-to-end
  verification without spamming a real group

### Web panel
- Single-binary HTTP server (cpp-httplib), no external web stack
- Pages: chat rules, DM test mode, Telegram authorization, settings
- Live metrics in the header: auth state, updates seen, reactions sent,
  last reaction latency in microseconds
- HTTP Basic Auth, password change from the UI

### Operations
- POSIX signal handling for graceful shutdown (`SIGINT`, `SIGTERM`)
- All state persisted in SQLite — survives restarts, no data loss
- TDLib session is reused across restarts (no need to re-enter SMS code)

---

## Architecture

```
┌─────────────────────────────────────────────────────┐
│                    main thread                      │
│         (loads config, waits for shutdown)          │
└──────────────────┬──────────────────────────────────┘
                   │
        ┌──────────┴──────────┬──────────────────┐
        ▼                     ▼                  ▼
┌──────────────┐     ┌─────────────────┐  ┌────────────┐
│  TgClient    │     │   WebServer     │  │   Config   │
│  receiver    │◀───▶│  (cpp-httplib)  │  │  (SQLite)  │
│   thread     │     │   thread pool   │  │  singleton │
└──────┬───────┘     └─────────────────┘  └────────────┘
       │
       ▼
   libtdjson
   (TDLib)
```

- **TgClient** runs a dedicated receiver thread that pulls updates from
  TDLib's JSON interface in a tight loop. Per-update handling uses
  lock-free reads against `Config::rules`.
- **WebServer** runs cpp-httplib's thread pool. REST endpoints under
  `/api/*` mutate the config; GET endpoints serve the SPA from `web/`.
- **Config** is a process-wide singleton backed by SQLite. Writes are
  serialized with a single mutex, reads on the hot path are atomic.
- Authentication callbacks coming back from TDLib are correlated to the
  originating REST request via TDLib's `@extra` field and a small
  `unordered_map<int64_t, callback>` protected by a mutex (cold path only).

---

## Stack

- **Language:** C++20
- **Telegram:** [TDLib](https://github.com/tdlib/td) (libtdjson)
- **HTTP server:** [cpp-httplib](https://github.com/yhirose/cpp-httplib) (header-only)
- **JSON:** [nlohmann/json](https://github.com/nlohmann/json) (header-only)
- **Storage:** SQLite 3
- **Allocator:** jemalloc
- **Build:** CMake 3.16+
- **Frontend:** vanilla HTML / CSS / JS (no build step)

---

## Build

### Prerequisites

```bash
# Debian / Ubuntu
sudo apt install build-essential cmake git \
                 libssl-dev zlib1g-dev \
                 libsqlite3-dev libjemalloc-dev \
                 gperf
```

### TDLib

PlusBot links against `libtdjson.so` from a prebuilt TDLib at
`/opt/build/td` (path is hardcoded in `CMakeLists.txt`, change it if
yours lives elsewhere). Follow the
[official TDLib build guide](https://tdlib.github.io/td/build.html) to
produce it.

### PlusBot

```bash
git clone https://github.com/<your-user>/plusbot.git
cd plusbot
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
cmake --build . -j$(nproc)
```

The resulting binary is `build/plusbot`.

---

## Run

```bash
sudo mkdir -p /opt/plusbot/data
sudo cp build/plusbot /opt/plusbot/
sudo cp -r web /opt/plusbot/

cd /opt/plusbot
./plusbot
```

On first run the bot will:

1. Create `/opt/plusbot/data/config.db` with default settings
2. Set the web-panel password to `admin` (change it immediately)
3. Wait for Telegram credentials to be entered through the web panel

### First-time setup

1. Get an `api_id` and `api_hash` at <https://my.telegram.org> →
   *API development tools*
2. Open `http://<your-host>:8080` in a browser, log in with `admin/admin`
3. Go to **Authorization** → enter `api_id`, `api_hash`, phone number
4. Enter the SMS code (and 2FA password if you have one)
5. Once `auth: Ready` lights up in the header, add chats under the
   **Chats** tab and switch the master toggle to `ON`

### Optional: systemd

A minimal unit file:

```ini
[Unit]
Description=PlusBot
After=network-online.target

[Service]
Type=simple
ExecStart=/opt/plusbot/plusbot
Restart=on-failure
RestartSec=5
WorkingDirectory=/opt/plusbot

[Install]
WantedBy=multi-user.target
```

---

## Project layout

```
plusbot/
├── CMakeLists.txt
├── include/                  # header-only deps (httplib.h, json.hpp)
├── src/
│   ├── main.cpp              # entry point, signal handling
│   ├── tg_client.{h,cpp}     # TDLib wrapper, receiver thread
│   ├── web_server.{h,cpp}    # cpp-httplib REST API + static serving
│   ├── config.{h,cpp}        # SQLite-backed config singleton
│   ├── filter.{h,cpp}        # per-chat rule matching (hot path)
│   ├── sum_parser.{h,cpp}    # UTF-8 amount parser (50к / 1.5м / 2 млн)
│   └── test_*.cpp            # standalone unit-test executables
├── web/                      # static SPA (index.html, app.js, style.css)
└── scripts/run.sh
```

---

## License

[MIT](LICENSE)

---

## Notes for reviewers / clients

- The Telegram credentials and the runtime SQLite database live under
  `data/` and are excluded from the repository via `.gitignore`. Nothing
  in the source tree contains personal information.
- The web panel ships with `admin/admin` defaults intentionally — the
  bot is expected to run on a private host behind a firewall or reverse
  proxy. For internet-facing deployments, change the password on first
  login and put the panel behind TLS.
