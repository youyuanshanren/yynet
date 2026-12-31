# yynet

Lightweight cross-platform networking library. Single CMake project, C++17 standard, supports Linux / Android (arm64) / QNX (aarch64) / Windows (x64 + x86).

[English](README.en.md) | [中文](README.md)

## Directory Structure

```
yynet/
├── CMakeLists.txt                # Top-level: project definition + build switches
├── cmake/yynetConfig.cmake.in    # find_package export config template
├── libyynet/                     # Library core
│   ├── CMakeLists.txt            # Build + install + export
│   ├── include/yynet/            # Public headers
│   │   ├── socket.h              # Socket RAII wrapper
│   │   ├── socket_address.h      # Address wrapper (IPv4/IPv6)
│   │   ├── compat.h              # Platform compatibility layer (winsock2 / socklen_t / packed)
│   │   ├── event_loop.h          # EventLoopBase + PollEvent / PollHandler
│   │   ├── epoll_loop.h          # EpollLoop (Linux primary, EventLoop alias)
│   │   ├── poll_loop.h           # PollLoop (POSIX poll / Windows WSAPoll)
│   │   ├── select_loop.h         # SelectLoop (POSIX select, fallback)
│   │   ├── tcp_connection.h      # TCP connection
│   │   ├── tcp_client.h          # TCP client
│   │   ├── tcp_server.h          # TCP server
│   │   ├── udp_server.h          # UDP server
│   │   ├── udp_client.h          # UDP client
│   │   ├── udp_multicast.h       # UDP multicast
│   │   ├── udp_broadcast.h       # UDP broadcast
│   │   ├── unix_socket.h         # Unix Domain Socket
│   │   ├── heartbeat.h           # Heartbeat detection
│   │   ├── websocket.h           # WebSocket lightweight implementation
│   │   ├── buffer.h              # Ring buffer
│   │   ├── iface_info.h          # NIC enumeration / status
│   │   ├── net_util.h            # Default route / multi-NIC bind / DNS
│   │   ├── ping.h                # ICMP Ping (Raw / Dgram / Subprocess)
│   │   ├── sntp.h                # RFC 4330 SNTP client
│   │   ├── ssh.h                 # SSH2 client (libssh2, password / public key / exec / execAsync)
│   │   ├── smtp_client.h         # SMTP client (SSL / STARTTLS / plaintext, AUTH LOGIN / PLAIN)
│   │   ├── imap_client.h         # IMAP client (SSL, SEARCH, ENVELOPE summaries, RFC822 fetch)
│   │   ├── email_message.h       # MIME message builder (multipart / attachments / encoded headers)
│   │   ├── email_service.h       # One-step email helper (login + send + inbox query)
│   │   ├── network_information.h # Network reachability monitor (Online / Site / Local / Disconnected)
│   │   ├── log.h                 # Unified logging (level filter + sink callback)
│   │   └── version.h             # Version and build info (version / git commit / build time)
│   ├── src/                      # Implementation
│   └── platform/qnx/             # QNX compatibility fix headers
├── demo/                         # Demo programs (BUILD_DEMO=ON)
├── catch_test/                   # Unit tests (Catch2, BUILD_TESTS=ON)
│   ├── CMakeLists.txt            # Auto-generates an executable + ctest entry per test_*.cpp
│   ├── catch/catch.hpp           # Catch2 v2.13.9 single-header
│   └── test_*.cpp                # Tests split per module (currently 20: email / log / version / network info included)
├── tools/                        # Helper scripts (consistent with yytools)
│   ├── format_all.py             # Batch clang-format + cmake-format
│   ├── search_chinese_literal.py # Chinese comment scanner
│   ├── .clang-format             # C/C++ format config
│   └── cmake-format.json         # CMake format config
├── scripts/
│   ├── package.sh                # Prebuilt artifact packaging (consistent with yytools)
│   └── pkg/                      # Integration package template (CMakeLists / README / Config)
└── docs/使用说明.md               # Usage guide (per-module API examples)
```

## Build

Top-level switches (all OFF by default, consistent with yytools):

| Option | Default | Description |
|---|---|---|
| `YYNET_BUILD_SHARED` | OFF | ON builds `libyynet.so`, OFF builds `libyynet.a` |
| `BUILD_DEMO` | OFF | Build demos under `demo/` |
| `BUILD_TESTS` | OFF | Build `catch_test/` and register ctest |
| `YYNET_USE_SELECT` | OFF | Force select fallback implementation |
| `YYNET_BUILD_DOC` | OFF | Build Doxygen HTML docs (skipped automatically if Doxygen is not installed) |
| `YYNET_BUILD_DOC_PDF` | OFF | Also generate PDF docs (requires LaTeX/pdflatex) |

### Linux host

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

### Android arm64

```bash
NDK=/path/to/android-ndk
cmake -S . -B build-android-arm64 \
    -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
    -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-android-arm64 -j$(nproc)
# Tests are split per module, output at build-android-arm64/bin/catch_test/test_*; run them one by one:
adb push build-android-arm64/bin/catch_test /data/local/tmp/
adb shell "cd /data/local/tmp/catch_test && for t in test_*; do echo == \$t ==; chmod +x \$t && ./\$t || echo FAILED: \$t; done"
```

### QNX aarch64

```bash
source /path/to/qnx-sdp/qnxsdp-env.sh
cmake -S . -B build-qnx-aarch64 \
    -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-aarch64.toolchain.cmake \
    -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-qnx-aarch64 -j$(nproc)
```

### Windows x64 (MSVC 2022)

```powershell
# Run from "x64 Native Tools Command Prompt for VS 2022", or call vcvars64.bat first
cmake -S . -B build-win -G Ninja `
    -DCMAKE_BUILD_TYPE=Debug `
    -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-win
ctest --test-dir build-win --output-on-failure
```

Windows x86 (MinGW i686 cross, built on Linux):

```bash
cmake -S . -B build-win32 \
    -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.toolchain.cmake \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-win32 -j$(nproc)
```

Outputs static PE32 exes depending only on system DLLs (KERNEL32 / msvcrt / WS2_32), runnable on Win10 x86 as-is (real-machine verified 2026-12: tests and demos all green, including ICMP ping, Unix domain sockets, multicast/broadcast, WebSocket).

Windows notes:

| Topic | Handling |
|---|---|
| Source encoding | Sources contain Chinese comments; CMake adds `/utf-8` for MSVC, otherwise the compiler decodes them as GBK and fails |
| Sockets | Winsock2 (`ws2_32`); `Socket::FdType` is `SOCKET` on Windows and is never truncated to `int` |
| Event loop | `PollLoop` (backed by `WSAPoll`) is the default; `EpollLoop::init()` returns false on Windows |
| ICMP ping | Uses the system `IcmpSendEcho` API (`iphlpapi`), works for normal users without elevation; falls back to the system `ping` subprocess when the loopback address is unreachable |
| NIC enumeration | Uses `GetAdaptersAddresses`; exposes name / IPv4 / IPv6 / link speed / prefix length |
| Unix domain sockets | Requires Windows 10 1803+; the path must be absolute and a socket file **is created on disk** (an existing file is deleted before bind, and removed on close) |
| `SO_REUSEPORT` | Not available on Windows; mapped to `SO_REUSEADDR` |
| `SO_BINDTOIFINDEX` / `SO_BINDTODEVICE` | Linux only; the related tests are skipped automatically on Windows |
| Timers | `addTimer / cancelTimer` were promoted to `EventLoopBase`, so Windows `PollLoop` supports them too |

## Install & Integration

Same two integration methods as yytools.

### 1) Install then use find_package

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
cmake --install build --prefix /usr/local     # Headers + library + cmake config
```

Consumer:

```cmake
find_package(yynet REQUIRED)
target_link_libraries(app PRIVATE yynet::yynet)   # Static/dynamic chosen by YYNET_BUILD_SHARED at build time
```

Install artifacts:

```
<prefix>/include/yynet/*.h
<prefix>/lib/libyynet.a
<prefix>/lib/cmake/yynet/{yynetConfig.cmake,yynetConfigVersion.cmake,yynetTargets.cmake}
```

### 2) Source subdirectory / prebuilt package

```cmake
add_subdirectory(3rd/yynet)       # Compile source directly
# Or use the prebuilt package from package.sh:
# find_package(yynet REQUIRED HINTS 3rd/yynet/cmake/yynet NO_CMAKE_FIND_ROOT_PATH)
```

Generate prebuilt packages (linux-x64 / android-arm64 / qnx-aarch64, static + dynamic):

```bash
scripts/package.sh --platform linux-x64 --platform android-arm64 --platform qnx-aarch64
# Artifacts in dist/yynet/, structure see scripts/pkg/README.md
```

## Build / Self-Test Status

Tests are split into `catch_test/test_*.cpp`: each file builds one executable target and registers
a ctest entry with the same name. PASS / SKIP counts evolve with the test suite; consult the actual
`ctest` output after building.

| Platform | Build | Self-test (ctest) |
|---|---|---|
| Linux x86_64  | ✅ Library + demos | ✅ Full ctest run green (verified 2026-12-31, incl. offline email protocol tests) |
| Android arm64 | ✅ Library + demos | ✅ All tests pass (Raw ping, SNTP and other environment-limited cases SKIP automatically) |
| QNX aarch64   | ✅ Library + demos | Cross-compiles OK (no device run) |
| Windows x64   | ✅ Library + demos | ✅ Tests pass on real machine (MSVC 2022 + Ninja, Win10 19045) |
| Windows x86 (MinGW i686 cross) | ✅ Library + demos, system DLLs only | ✅ Tests + demos pass (run on real Win10) |

## Event Loops: epoll / poll / select

All three implementations inherit `EventLoopBase` with identical interfaces; business code depends only on the base class:

```cpp
#include "yynet/event_loop.h"
#include "yynet/epoll_loop.h"    // EpollLoop; EventLoop alias: Linux=EpollLoop, others=PollLoop
#include "yynet/poll_loop.h"     // PollLoop (POSIX poll / Windows WSAPoll)
#include "yynet/select_loop.h"   // SelectLoop
```

| Implementation | fd scale | Poll cost | Use case |
|---|---|---|---|
| `EpollLoop` | 10k+ | O(ready) | Linux / Android primary, high-concurrency servers |
| `PollLoop`  | Hundreds ~ thousands | O(N) | QNX / macOS / Windows (`WSAPoll`), platforms without epoll |
| `SelectLoop` | ≤ FD_SETSIZE | O(N) + memcpy | Cross-platform fallback, simple scenarios with few fds |

Selection:

```cpp
std::unique_ptr<yynet::EventLoopBase> loop;
auto ep = std::make_unique<yynet::EpollLoop>();
if (ep->init()) loop = std::move(ep);          // Linux / Android
else            loop = std::make_unique<yynet::PollLoop>();  // Other platforms

// Register fd (fd must be non-blocking)
yynet::PollHandler h;
h.fd = sock.fd();
h.events = yynet::PollEvent::kRead | yynet::PollEvent::kWrite;
h.onRead = [](){ /* ... */ };
loop->addHandler(h);

loop->run();   // Blocks until loop->stop()
```

All three implementations support timers (the API was promoted to the `EventLoopBase` base class,
including `SelectLoop`), and tasks can be dispatched from other threads onto the loop thread:

```cpp
auto id = ep->addTimer(1000, [](){ /* runs after 1s */ });
ep->cancelTimer(id);

loop->queueInLoop([](){ /* posted from another thread, runs on the loop thread */ });
loop->runInLoop([](){ /* runs synchronously on the loop thread; called from another thread it waits for completion there */ });
```

`run()` blocks until `stop()`; `stop()` may be called before `run()` or from any thread
(the request is recorded, the next `run()` returns immediately), and interfaces lazily
initialize when `init()` was not called explicitly.

Full runnable example: `demo/demo_event_loop.cpp` (epoll / poll / select three backends).

## Self-Test (Catch2, split per module)

With `BUILD_TESTS=ON`, every `test_*.cpp` under `catch_test/` builds into its own executable
(output at `build/bin/catch_test/`) and registers a ctest entry with the same name:

```bash
ctest --test-dir build --output-on-failure            # All tests
./build/bin/catch_test/test_tcp -s -r compact          # TCP module only
# Exit code 0 = all PASS; SKIP = environment not supported (e.g. SNTP without internet)
```

Currently 20 test modules (about 54 cases), covering: Buffer (append/peek/find/reserve/read/hasWritten/retrieve/swap),
SocketAddress, Socket (NonBlocking/NoDelay/KeepAlive/ReusePort/send & recv buffers/errorString),
EventLoop (three backends: cross-thread addHandler, timers, updateHandler, queueInLoop/runInLoop),
TcpServer/TcpClient/TcpConnection (connection count, isConnected, peerAddress, send overloads,
connect timeout, domain connect, input/output high water marks), UdpServer/UdpClient,
UdpMulticast (join/leave + real packet), UdpBroadcast (enable/sendAll + real packet), UnixSocket,
Heartbeat, WsServer/WsClient/WsConnection (client frame masking, Sec-WebSocket-Accept validation,
text/binary round-trip, ping/pong, close), IfaceInfo (list/findByName/findByIndex/localIpv4s/localIpv6s/firstGlobalIpv4/two backends),
NetUtil (routeTo/defaultIface/resolveFirst/connectViaIface/bindToIfaceAddress/two bindSocketToIface, DNS cache),
Ping (Auto/Raw/Dgram/Subprocess four modes + continuous ping callback), SntpClient, NetworkInformation,
Log, Version, SSH (stub + optional env-var end-to-end), Email (SMTP/IMAP/EmailMessage/EmailService
offline protocol tests against a local fake server, plus optional real-mailbox integration tests, see Usage Guide 13.5).

## Multi-NIC Usage Example

```cpp
#include "yynet/iface_info.h"
#include "yynet/net_util.h"
#include "yynet/socket.h"

// Enumerate all NICs
std::vector<yynet::Iface> ifaces;
yynet::IfaceInfo::list(ifaces);

// Default route
yynet::Route route;
yynet::NetUtil::defaultRoute(route);   // iface / gateway / metric

// Multi-NIC: bind to a specific NIC then connect
yynet::Iface ifc;
yynet::IfaceInfo::findByName(route.iface, ifc);
yynet::Socket sock(AF_INET, SOCK_STREAM, 0);
yynet::NetUtil::bindSocketToIface(sock, ifc.index);
::connect(sock.fd(), peer.addr(), peer.addrLen());

// Outbound IP
std::string outIp = yynet::NetUtil::outwardIp();
```

## Ping + SNTP

```cpp
#include "yynet/ping.h"
#include "yynet/sntp.h"

yynet::Ping ping;
ping.init();                              // auto selects Raw / Dgram / subprocess
auto p = ping.pingOnce("127.0.0.1");
// p.ok / p.rttMs / p.ttl / p.err

yynet::SntpClient sntp;
sntp.setServers({"ntp.aliyun.com", "time.windows.com"});
auto r = sntp.query(3000);
// r.ok / r.utcMs / r.rttMs / r.offsetMs
int64_t now = yynet::SntpClient::adjustedNowMs(r);   // System time aligned
```

## Demos

| Demo | Description |
|---|---|
| demo_tcp_echo | TCP echo server / client |
| demo_tcp_heartbeat | TCP heartbeat (mutual heartbeat packets) |
| demo_udp_chat | UDP chat room |
| demo_multicast | IP multicast send/receive |
| demo_broadcast | UDP broadcast |
| demo_unix_socket | Unix Domain Socket |
| demo_event_loop | Same echo server demonstrating epoll / poll / select three backends |
| demo_network_information | Network reachability probing (online / site-limited) |
| demo_email | Verification-code mail send + inbox check (SMTP / IMAP, see Usage Guide chapter 13) |

For more complete per-module API usage, see [docs/使用说明.md](docs/使用说明.md).

- Known defects and security notes (audit list covering email, WebSocket, event loop, etc.): [docs/known_issues.md](docs/known_issues.md)
