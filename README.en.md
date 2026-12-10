# yynet

Lightweight cross-platform networking library. Single CMake project, C++17 standard, supports Linux / Android (arm64) / QNX (aarch64).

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
│   │   ├── event_loop.h          # EventLoopBase + PollEvent / PollHandler
│   │   ├── epoll_loop.h          # EpollLoop (Linux primary, EventLoop alias)
│   │   ├── poll_loop.h           # PollLoop (POSIX poll)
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
│   │   └── sntp.h                # RFC 4330 SNTP client
│   ├── src/                      # Implementation
│   └── platform/qnx/             # QNX compatibility fix headers
├── demo/                         # Demo programs (BUILD_DEMO=ON)
├── catch_test/                   # Unit tests (Catch2, BUILD_TESTS=ON)
│   ├── CMakeLists.txt            # Auto-generates an executable for each test_*.cpp
│   └── test_yynet.cpp            # Full test suite (Linux / Android)
├── third_party/                  # Third-party single-header libraries
│   └── catch/catch.hpp           # Catch2 v2.13.9 single-header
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
adb push build-android-arm64/catch_test/test_yynet /data/local/tmp/
adb shell "chmod +x /data/local/tmp/test_yynet && /data/local/tmp/test_yynet"
```

### QNX aarch64

```bash
source /path/to/qnx-sdp/qnxsdp-env.sh
cmake -S . -B build-qnx-aarch64 \
    -DCMAKE_TOOLCHAIN_FILE=/path/to/qnx-aarch64.toolchain.cmake \
    -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-qnx-aarch64 -j$(nproc)
```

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
target_link_libraries(app PRIVATE yynet::yynet)   # Static/dynamic determined by YYNET_USE_SHARED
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

## Three-Platform Build / Self-Test Status

| Platform | Build | Self-test (test_yynet) |
|---|---|---|
| Linux x86_64  | ✅ Library + demos | ✅ 142 PASS / 0 FAIL / 0 SKIP |
| Android arm64 | ✅ Library + demos | ✅ 138 PASS / 0 FAIL / 2 SKIP (Raw ping, SNTP limited by device environment) |
| QNX aarch64   | ✅ Library + demos | Cross-compiles OK (no device run) |

## Event Loops: epoll / poll / select

All three implementations inherit `EventLoopBase` with identical interfaces; business code depends only on the base class:

```cpp
#include "yynet/event_loop.h"
#include "yynet/epoll_loop.h"    // EpollLoop + using EventLoop = EpollLoop
#include "yynet/poll_loop.h"     // PollLoop
#include "yynet/select_loop.h"   // SelectLoop
```

| Implementation | fd scale | Poll cost | Use case |
|---|---|---|---|
| `EpollLoop` | 10k+ | O(ready) | Linux / Android primary, high-concurrency servers |
| `PollLoop`  | Hundreds ~ thousands | O(N) | QNX / macOS, small-medium scale, no epoll |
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

`EpollLoop` / `PollLoop` also support timers:

```cpp
auto id = ep->addTimer(1000, [](){ /* runs after 1s */ });
ep->cancelTimer(id);
```

Full runnable example: `demo/demo_event_loop.cpp` (epoll / poll / select three backends).

## Self-Test (test_yynet)

`catch_test/test_yynet.cpp` validates each class individually, works on both Linux and Android:

```bash
./test_yynet                  # All test cases
./test_yynet tcp udp ws       # Only specified cases
# Exit code 0 = all PASS; SKIP = environment not supported (e.g. SNTP without internet)
```

Covers: Buffer (append/peek/find/reserve/read/hasWritten/retrieve/swap), SocketAddress, Socket (NonBlocking/NoDelay/KeepAlive/ReusePort/send & recv buffers/errorString), EpollLoop / PollLoop / SelectLoop (cross-thread addHandler, timers, updateHandler), TcpServer/TcpClient/TcpConnection (connection count, isConnected, peerAddress, send overloads), UdpServer/UdpClient, UdpMulticast (join/leave + real packet), UdpBroadcast (enable/sendAll + real packet), UnixSocket, Heartbeat, WsServer/WsClient/WsConnection (text/binary round-trip, ping/pong, close), IfaceInfo (list/findByName/findByIndex/localIpv4s/localIpv6s/firstGlobalIpv4/two backends), NetUtil (routeTo/defaultIface/resolveFirst/connectViaIface/bindToIfaceAddress/two bindSocketToIface), Ping (Auto/Raw/Dgram/Subprocess four modes + continuous ping callback), SntpClient.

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
| catch_test/test_yynet | Per-class self-test (Linux / Android) |

For more complete per-module API usage, see [docs/使用说明.md](docs/使用说明.md).
