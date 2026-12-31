# yynet 架构设计文档

> 设计风格参考 `yytools`：Pimpl 习惯用法、`DELETE_COPY_MOVE` 禁拷贝、RAII 资源管理、
> 简洁的接口暴露；构建用 CMake，支持静态/动态库，C++17 为基线。
>
> 本文档描述 `yynet`（原 `network-base` 重命名后）的当前架构，与 [使用说明.md](使用说明.md) 互补：
> 本文件讲**设计口径**（模块划分、事件循环、多网卡、平台兼容、构建流程），
> 使用说明讲**API 与用法**。

---

## 1. 目标

把常见的网络编程原语封装成可单独使用的小类，几个类拼起来就能跑通一个通信 demo。
不是 all-in-one 网络框架，每个类只做一件事，组合起来就能搭：

```
TcpServer + EventLoop + Heartbeat  => 带心跳的 TCP 服务
UdpClient + EventLoop              => UDP 收发包
WsServer  + EventLoop              => WebSocket 聊天 demo
```

支持 **Linux / Android (arm64) / QNX (aarch64) / Windows (x64)** 四端。
事件循环按平台自动选择：Linux / Android 用 epoll，Windows 用 `WSAPoll`，QNX 用 `poll(2)`，
并保留 select 兜底实现；额外覆盖多网卡（IfaceInfo + NetUtil）、Ping（ICMP）、SNTP（网络时间）、
网络可达性监控（NetworkInformation）、邮件收发（SMTP / IMAP / EmailMessage / EmailService）、
SSH（libssh2）以及统一日志、版本信息等常用能力。

跨平台差异统一收敛到 `libyynet/include/yynet/compat.h`（系统头文件、`socklen_t` / `ssize_t`、
紧凑对齐宏、特性宏）与各模块的 `#if defined(_WIN32)` 分支，业务代码不感知平台差异。

---

## 2. 目录结构

```
yynet/
├── CMakeLists.txt                # 顶层：项目定义 + 构建开关 + 安装
├── cmake/
│   └── yynetConfig.cmake.in      # 安装导出的 find_package 配置模板
├── libyynet/                     # 库本体
│   ├── CMakeLists.txt            # 构建 + 安装 + 导出（库 + 别名）
│   ├── include/yynet/            # 对外头文件
│   │   ├── export.h              # YYNET_API 导出宏
│   │   ├── global_macro.h        # DELETE_COPY_MOVE / DATA_STRUCT 等
│   │   ├── endian.h              # 字节序工具
│   │   ├── buffer.h              # 环形缓冲区
│   │   ├── socket_address.h      # 地址封装（IPv4/IPv6/UDS）
│   │   ├── socket.h              # Socket RAII 封装
│   │   ├── compat.h              # 跨平台兼容层（winsock2 / socklen_t / packed 等）
│   │   ├── event_loop.h          # EventLoopBase + PollEvent / PollHandler
│   │   ├── epoll_loop.h          # EpollLoop（Linux 主力，EventLoop 别名）
│   │   ├── poll_loop.h           # PollLoop（POSIX poll / Windows WSAPoll）
│   │   ├── select_loop.h         # SelectLoop（POSIX select 兜底）
│   │   ├── tcp_connection.h      # TCP 连接
│   │   ├── tcp_client.h          # TCP 客户端
│   │   ├── tcp_server.h          # TCP 服务端
│   │   ├── udp_server.h          # UDP 服务端
│   │   ├── udp_client.h          # UDP 客户端
│   │   ├── udp_multicast.h       # UDP 组播
│   │   ├── udp_broadcast.h       # UDP 广播
│   │   ├── unix_socket.h         # Unix Domain Socket
│   │   ├── heartbeat.h           # 心跳检测
│   │   ├── websocket.h           # WebSocket 简易实现
│   │   ├── iface_info.h          # 网卡枚举 / 状态（Iface / Route）
│   │   ├── net_util.h            # 默认路由 / 多网卡 bind / DNS
│   │   ├── ping.h                # ICMP Ping（Raw / Dgram / 子进程）
│   │   ├── sntp.h                # RFC 4330 SNTP 客户端
│   │   ├── ssh.h                 # SSH2 客户端（libssh2，无 libssh2 时自动 stub）
│   │   ├── smtp_client.h         # SMTP 客户端（SSL / STARTTLS / 明文）
│   │   ├── imap_client.h         # IMAP 客户端（SSL、SEARCH、ENVELOPE、RFC822）
│   │   ├── email_message.h       # MIME 邮件消息构建
│   │   ├── email_service.h       # 邮件一步封装（EmailService）
│   │   ├── network_information.h # 网络可达性监控
│   │   ├── log.h                 # 统一日志（级别 + sink）
│   │   └── version.h             # 版本与构建信息
│   ├── src/                      # 实现
│   └── platform/qnx/             # QNX 兼容修复头（qnx_gpp_fix.h 等）
├── demo/                         # 示例程序（BUILD_DEMO=ON）
├── catch_test/                   # 单元测试（Catch2，BUILD_TESTS=ON）
│   ├── CMakeLists.txt            # 自动为每个 test_*.cpp 生成独立可执行文件并注册 ctest
│   ├── catch/catch.hpp           # Catch2 v2.13.9 单头文件
│   └── test_*.cpp                # 按模块拆分的测试（每个模块一个可执行文件）
├── tools/                        # 辅助脚本（与 yytools 一致）
│   ├── format_all.py             # 批量 clang-format + cmake-format
│   ├── search_chinese_literal.py # 中文注释扫描
│   ├── .clang-format             # C/C++ 格式配置
│   └── cmake-format.json         # CMake 格式配置
├── scripts/
│   ├── package.sh                # 预编译产物打包（与 yytools 一致）
│   └── pkg/                      # 集成包模板（CMakeLists / README / Config）
├── docs/
│   ├── design.md                 # 本文件（架构设计）
│   ├── 使用说明.md               # 各模块 API 与用法
│   └── known_issues.md           # 已知缺陷清单与安全注意事项
└── README.md                     # 项目总览
```

设计原则：**库与 demo / 测试分离**。库本体在 `libyynet/`，构建、安装、打包
逻辑集中在根与 `scripts/`，与 `yytools` 的目录形态保持一致，便于直接复用其
`find_package` 集成方式。

---

## 3. 命名空间与宏约定

与 yytools 保持一致的骨架，库统一在 `namespace yynet` 下：

```cpp
// export.h
#if defined(YYNET_LIBRARY)
#  define YYNET_API __attribute__((visibility("default")))   // 或 __declspec(dllexport)
#elif defined(YYNET_STATIC)
#  define YYNET_API
#else
#  define YYNET_API __attribute__((visibility("default")))   // 或 __declspec(dllimport)
#endif

// global_macro.h
#define DELETE_COPY(Class)      Class(const Class&) = delete; Class& operator=(const Class&) = delete;
#define DELETE_COPY_MOVE(Class) DELETE_COPY(Class) Class(Class&&) = delete; Class& operator=(Class&&) = delete;
#define DATA_STRUCT(Class)      struct Impl; std::unique_ptr<Impl> impl_;
```

要点：

- **禁止拷贝**：所有值类（Socket、事件循环、各类客户端/服务端）都 `DELETE_COPY_MOVE`，
  只能通过移动或构造；避免共享 fd / 循环状态的问题。
- **导出宏 `YYNET_API`**：库编译时按静态/动态库定义不同可见性，保证动态库可被 find_package 找到。
- 头文件统一 `#pragma once`，内部依赖通过头文件显式 `#include`（不依赖隐式 include）。

---

## 4. 核心模块设计

库按「基础设施 → 传输原语 → 网络应用 → 特殊能力」分层：

### 4.1 基础设施

| 模块 | 文件 | 职责 |
|---|---|---|
| 导出 / 宏 | [export.h](libyynet/include/yynet/export.h), [global_macro.h](libyynet/include/yynet/global_macro.h) | 可见性宏、拷贝/移动删除宏 |
| 字节序 | [endian.h](libyynet/include/yynet/endian.h) | 网络字节序读写工具 |
| 环形缓冲 | [buffer.h](libyynet/include/yynet/buffer.h) | 可变长读写 buffer，TCP/UDP 收发底层缓冲 |
| 地址 | [socket_address.h](libyynet/include/yynet/socket_address.h) | 统一地址结构，内部 variant 存储 `sockaddr_in`/`sockaddr_in6`/`sockaddr_un` |

### 4.2 传输原语

| 模块 | 文件 | 职责 |
|---|---|---|
| Socket 封装 | [socket.h](libyynet/include/yynet/socket.h) | fd 的 RAII 拥有者 + 通用 socket 选项（NonBlocking/NoDelay/KeepAlive/ReusePort/收发缓冲/errorString） |
| 事件循环 | [event_loop.h](libyynet/include/yynet/event_loop.h)、[epoll_loop.h](libyynet/include/yynet/epoll_loop.h)、[poll_loop.h](libyynet/include/yynet/poll_loop.h)、[select_loop.h](libyynet/include/yynet/select_loop.h) | 单线程事件驱动核心，三种实现接口一致 |
| TCP 三件套 | [tcp_connection.h](libyynet/include/yynet/tcp_connection.h)、[tcp_client.h](libyynet/include/yynet/tcp_client.h)、[tcp_server.h](libyynet/include/yynet/tcp_server.h) | 单连接读写、主动 connect 客户端、被动 accept 服务端；客户端支持域名连接（非字面量 IP 自动解析）、建连超时（`setConnectTimeout`，默认 5000ms）与断线自动重连，连接支持输入/输出高水位背压（`setInputHighWaterMark` / `setOutputHighWaterMark`） |
| UDP | [udp_server.h](libyynet/include/yynet/udp_server.h)、[udp_client.h](libyynet/include/yynet/udp_client.h) | UDP 服务端 / 客户端（connect 模式与 sendTo 非连接模式） |
| 组播 / 广播 | [udp_multicast.h](libyynet/include/yynet/udp_multicast.h)、[udp_broadcast.h](libyynet/include/yynet/udp_broadcast.h) | IP 组播 join/leave、UDP 广播 |
| 域套接字 | [unix_socket.h](libyynet/include/yynet/unix_socket.h) | SOCK_STREAM / SOCK_DGRAM 的 Unix Domain Socket |

### 4.3 网络应用

| 模块 | 文件 | 职责 |
|---|---|---|
| 网卡枚举 | [iface_info.h](libyynet/include/yynet/iface_info.h) | `IfaceInfo` 枚举网卡名/索引/地址/状态、路由表 `Route`；支持 POSIX `getifaddrs` 与 Linux netlink 两种后端 |
| 多网卡辅助 | [net_util.h](libyynet/include/yynet/net_util.h) | 默认路由/出口 IP、按网卡 connect、bind 到指定网卡、DNS 解析 |
| 心跳 | [heartbeat.h](libyynet/include/yynet/heartbeat.h) | 独立线程做超时检测，收到心跳包时 `reset()` |
| WebSocket | [websocket.h](libyynet/include/yynet/websocket.h) | RFC 6455 基础实现：`WsServer` / `WsClient` / `WsConnection`；客户端帧按 RFC 6455 §5.1 掩码，客户端校验 `Sec-WebSocket-Accept`，服务端校验 Upgrade/Connection/Key/Version 握手 |
| 网络状态 | [network_information.h](libyynet/include/yynet/network_information.h) | `NetworkInformation` 周期探测网络可达性（Unknown / Disconnected / Local / Site / Online），支持自定义探测目标与超时、状态变化回调；内部 Impl 用 `shared_ptr` 保证回调内 `stop()`/析构安全 |

### 4.4 特殊能力

| 模块 | 文件 | 职责 |
|---|---|---|
| ICMP Ping | [ping.h](libyynet/include/yynet/ping.h) | Ping 类，支持 Raw / Dgram / 子进程三种模式，自动探测能力并 fallback；Windows 走系统 `IcmpSendEcho` |
| SNTP | [sntp.h](libyynet/include/yynet/sntp.h) | RFC 4330 网络时间客户端，支持多服务器、`queryAt`（指定服务器与端口）、同步/异步查询与可调超时 |
| SSH | [ssh.h](libyynet/include/yynet/ssh.h) | `SshClient`（libssh2）：密码 / 公钥认证、exec / execAsync；默认拒绝未校验的主机密钥，可用 `setAcceptUnknownHostKey` / `setKnownHostsFile` / `setHostKeyCallback` 校验；无 libssh2 的平台自动编译 stub，接口立即返回失败 |
| 邮件 | [email_message.h](libyynet/include/yynet/email_message.h)、[smtp_client.h](libyynet/include/yynet/smtp_client.h)、[imap_client.h](libyynet/include/yynet/imap_client.h)、[email_service.h](libyynet/include/yynet/email_service.h) | MIME 消息构建（multipart/alternative、附件、中文头 encoded-word）、SMTP 发送（隐式 SSL / STARTTLS / 明文，AUTH LOGIN/PLAIN，证书链 + SNI + 主机名校验）、IMAP 读取（SEARCH / ENVELOPE 摘要 / RFC822 原文）、`EmailService` 一步封装；需 OpenSSL（`YYNET_HAVE_OPENSSL`），无 OpenSSL 时 `useSsl=true` 显式报错 |
| 日志 | [log.h](libyynet/include/yynet/log.h) | 统一日志：`LogLevel` 九级过滤（原子级别变量）、`setLogSink` 结构化输出回调（锁外调用，回调内可再打日志）、`YYNET_LOG_*` 宏 |
| 版本 | [version.h](libyynet/include/yynet/version.h) | 版本号 / git 短码 / 编译时间 / `buildString` 版本横幅，均由 CMake 构建信息生成 |

### 4.5 事件循环设计

所有事件循环实现**都继承同一个基类 `EventLoopBase`**，业务代码只依赖基类接口，
三种实现（epoll / poll / select）可互换：

```cpp
class YYNET_API EventLoopBase { /* 循环运行、注册/更新/移除 handler、定时器、跨线程唤醒 */ };

class YYNET_API EpollLoop : public EventLoopBase { /* Linux/Android 主力 */ };
class YYNET_API PollLoop  : public EventLoopBase { /* POSIX poll / Windows WSAPoll */ };
class YYNET_API SelectLoop : public EventLoopBase { /* POSIX select 兜底实现 */ };
```

- `EventLoop` 是平台别名：Linux / Android 为 `EpollLoop`，Windows / QNX 为 `PollLoop`，
  业务通常直接 `#include "yynet/epoll_loop.h"` 拿 `EventLoop`。
- 定时器 `addTimer / cancelTimer` 已提升到 `EventLoopBase` 基类，三种实现（含 `SelectLoop`）
  均支持；`cancelTimer` 真正从容器移除，定时器回调内可安全增删定时器。
- 支持 `queueInLoop` / `runInLoop` 通用任务投递：外部线程可把任务安全调度到 loop 线程执行。
- `run` / `stop` 状态管理收敛在基类：`stop()` 可在 `run()` 之前或任意线程调用（请求会被记录，
  下次 `run()` 立即返回）；未显式 `init()` 时 `addHandler` / `addTimer` / `wakeup` 等会惰性
  初始化唤醒通道，「不 init 直接 run」也是安全的；用户回调抛出的异常会被捕获并记录，循环不退出。
- `PollHandler` 描述一个被监听 fd 的事件配置：`fd`、`onRead/onWrite/onClose/onError` 回调、
  关注的 `events`（EPOLLIN / EPOLLOUT / EPOLLRDHUP）。
- 支持 `addHandler` / `updateHandler` / `removeHandler` / `run` / `stop` / `addTimer` / `cancelTimer`，
  `run` 阻塞直到 `stop()`。

**选择方式**（按平台能力判断，默认 epoll）：

```cpp
std::unique_ptr<EventLoopBase> loop;
auto ep = std::make_unique<EpollLoop>();
if (ep->init()) loop = std::move(ep);                 // Linux / Android
else            loop = std::make_unique<PollLoop>();    // 其它平台无 epoll

// 注册 fd（fd 必须非阻塞）
EventLoopBase* l = loop.get();
yynet::PollHandler h;
h.fd = sock.fd();
h.events = yynet::PollEvent::kRead | yynet::PollEvent::kWrite;
h.onRead = [](){ /* ... */ };
l->addHandler(h);

l->run();   // 阻塞直到 loop->stop()
```

---

## 5. 多网卡设计

多网卡场景下，核心是「确定默认出口 + 在指定网卡上收发」：

- `IfaceInfo`：枚举本机所有网卡（`list` / `findByName` / `findByIndex` / `localIpv4s` / `localIpv6s` / `firstGlobalIpv4` / `listFromGetifaddrs` / `listFromNetlink`），每个网卡含名、索引、地址、up/running/loopback/multicast/mtu/speed。
- `Route`：描述一条路由（出口网卡名、网关、前缀长度、目的网段、metric），`NetUtil::defaultRoute` 取默认 IPv4 路由，`NetUtil::routeTo` 按目的 IP 查路由。
- `NetUtil` 提供多网卡收发工具：
  - `outwardIp()`：创建连到公共 IP 的 UDP socket，用 `getsockname()` 得到本机默认出口源地址。
  - `bindToIfaceAddress(sock, ifIndex)`：仅把 socket 绑定到某网卡源地址。
  - `bindSocketToIface(sock, ifIndex)` / `(sock, ifaceName)`：直接对 socket 做
    `SO_BINDTOIFINDEX`（Linux 3.2+）/ `SO_BINDTODEVICE` 绑定网卡。
  - `connectViaIface(sock, peer, ifIndex)`：绑定网卡后再 connect，得到指定网卡上的连接。
  - `configureDnsCache(ttlMs, maxEntries)` / `dnsCacheStats()`：`resolve` / `resolveFirst`
    背后带 TTL 与 LRU 容量上限的解析缓存（`ttlMs <= 0` 禁用），统计命中 / 未命中 / 过期 / 逐出。

典型用法：

```cpp
std::vector<Iface> ifaces;
yynet::IfaceInfo::list(ifaces);

yynet::Route route;
yynet::NetUtil::defaultRoute(route);       // iface / gateway / metric

yynet::Iface ifc;
yynet::IfaceInfo::findByName(route.iface, ifc);

yynet::Socket sock(AF_INET, SOCK_STREAM, 0);
yynet::NetUtil::bindSocketToIface(sock, ifc.index);
::connect(sock.fd(), peer.addr(), peer.addrLen());   // 在指定网卡上 connect
```

---

## 6. 构建

顶层 `CMakeLists.txt`：

```cmake
cmake_minimum_required(VERSION 3.14)
project(yynet VERSION 1.2.0 LANGUAGES CXX)

# 构建开关（默认全 OFF，与 yytools 一致）
option(YYNET_BUILD_SHARED "Build shared library" OFF)
option(BUILD_DEMO     "Build demo executables" OFF)
option(BUILD_TESTS    "Build catch_test tests and register ctest" OFF)
option(YYNET_USE_SELECT "Force select fallback event loop" OFF)
```

- 库默认构建静态 `libyynet.a`；`YYNET_BUILD_SHARED=ON` 构建 `libyynet.so`。
- 顶层负责构建/安装库本体，并根据开关 `add_subdirectory` 到 `libyynet`、`demo`、`tests`。
- `libyynet/CMakeLists.txt` 构建库并生成 `yynet::yynet` 别名，配置 install/export：
  导出头文件、构建库、生成 `yynetConfig.cmake` + 版本信息，供 find_package 使用。

### 6.1 Linux host

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DYYNET_BUILD_SHARED=ON -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

### 6.2 Android arm64（NDK）

```bash
NDK=/path/to/android-ndk
cmake -S . -B build-android-arm64 \
    -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
    -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-android-arm64 -j$(nproc)
# 跑自测：测试按模块拆分，把可执行文件 push 到设备后逐个执行
adb push build-android-arm64/bin/catch_test /data/local/tmp/
adb shell "cd /data/local/tmp/catch_test && for t in test_*; do chmod +x \$t && ./\$t || echo FAILED: \$t; done"
```

### 6.3 QNX aarch64

```bash
source /path/to/qnx-sdp/qnxsdp-env.sh
cmake -S . -B build-qnx-aarch64 \
    -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-aarch64.toolchain.cmake \
    -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-qnx-aarch64 -j$(nproc)
```

### 6.4 Windows x64（MSVC 2022）

```powershell
cmake -S . -B build-win -G Ninja `
    -DCMAKE_BUILD_TYPE=Debug `
    -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-win
ctest --test-dir build-win --output-on-failure
```

- 需要 "x64 Native Tools Command Prompt for VS 2022"（或先 `call vcvars64.bat`）。
- 源码含中文注释，CMake 对 MSVC 统一追加 `/utf-8`，否则按 GBK 解码直接编译失败。
- 链接 `ws2_32`（Winsock2）与 `iphlpapi`（`IcmpSendEcho` / `GetAdaptersAddresses`）。

---

## 7. 安装与集成

与 yytools 相同的两种集成方式。

### 7.1 安装后用 find_package

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
cmake --install build --prefix /usr/local   # 头文件 + 库 + cmake 配置
```

消费方：

```cmake
find_package(yynet REQUIRED)
target_link_libraries(app PRIVATE yynet::yynet)   # 静态/动态由构建时 YYNET_BUILD_SHARED 决定
```

安装产物：

```
<prefix>/include/yynet/*.h
<prefix>/lib/libyynet.a        # 或 .so（YYNET_BUILD_SHARED）
<prefix>/lib/cmake/yynet/{yynetConfig.cmake, yynetConfigVersion.cmake, yynetTargets.cmake}
```

`yynetConfig.cmake` 只导出单一目标 `yynet::yynet`（静态或动态库由构建时的
`YYNET_BUILD_SHARED` 决定），并按构建时的实际依赖条件化 `find_dependency`
（Threads 必需；OpenSSL / ZLIB / libssh2 仅在启用时探测，libssh2 在消费机就地
重建 `yynet::libssh2` imported target）。

> `yynet::yynet_static` / `yynet::yynet_shared` / `YYNET_USE_SHARED` 仅由预编译包
> 模板 [scripts/pkg/yynetConfig.cmake](../scripts/pkg/yynetConfig.cmake) 提供，
> 安装版配置不含这些目标。

### 7.2 源码子目录 / 预编译包

```cmake
add_subdirectory(3rd/yynet)      # 直接编译源码
# 或预编译包：
find_package(yynet REQUIRED HINTS 3rd/yynet/cmake/yynet NO_CMAKE_FIND_ROOT_PATH)
```

预编译包通过 [scripts/package.sh](../scripts/package.sh) 生成，与 yytools 产物同构：
`--platform` 指定 `linux-x64` / `android-arm64` / `qnx-aarch64`，可静态+动态各打一份，
输出到 `dist/yynet/`，内含 `lib<name>.a|.so`、`include/`、`cmake/` 集成模板、
`MANIFEST.txt`（源提交、sha256、构建配置、产物路径）。集成模板见 [scripts/pkg/](../scripts/pkg/)。

---

## 8. 自测策略

单元测试基于 Catch2，放在 `catch_test/`，按 API 模块拆成多个 TU：
每个 `test_*.cpp` 生成一个独立可执行文件（输出在 `build/bin/catch_test/`），
并通过 `add_test` 注册同名 ctest 用例，失败时能直接定位到模块。

- 当前覆盖：Buffer、SocketAddress、Socket、事件循环（epoll / poll / select：跨线程
  addHandler、定时器、updateHandler、queueInLoop/runInLoop）、TCP 服务端/客户端/连接
  （含建连超时、域名连接、高水位）、UDP 服务端/客户端、组播、广播、UnixSocket、Heartbeat、
  WebSocket（客户端帧掩码、Sec-WebSocket-Accept 校验、ping/pong、close）、IfaceInfo、NetUtil
  （含 DNS 缓存）、Ping（四种模式 + 连续 ping 回调）、SntpClient、NetworkInformation、Log、
  Version、SSH（stub + 可选环境变量端到端）、Email（SMTP/IMAP/EmailMessage/EmailService
  本地假服务器离线协议测试，另含可选真实邮箱集成测试）。
- Catch2 实现体只在 `catch_main.cpp` 一个 TU 展开，`catch.hpp` 经 `CatchPch` 预编译一次
  供各测试目标复用（见 `catch_test/CMakeLists.txt` 注释）。
- 通过 ctest 或直接运行单个可执行文件选择模块（如 `./build/bin/catch_test/test_tcp -s -r compact`）。
- 退出码 `0` 表示全部 PASS；SKIP 表示环境不支持（如无外网依赖的 SNTP）。
- 平台状态：Linux 全量 ctest 通过；Android 全部通过（仅 Raw ping、SNTP 等环境受限项 SKIP）；
  QNX 交叉编译通过；Windows x64 / x86 实机验证通过。
- 具体用例数随演进变化，以 `ctest` 实际输出为准。

---

## 9. 线程模型

- **事件循环本身单线程**：所有基于事件循环的类（TCP/UDP/WebSocket/组播等）运行在同一个 EventLoop 线程上，
  fd 与 handler 注册都在该线程进行。
- **可复用的对象允许不同线程持有**，但须注意线程安全：`addHandler` / `updateHandler` / `removeHandler` /
  `stop` / `addTimer` / `cancelTimer` 必须是线程安全的（内部使用锁保护）。
- **独立能力类自带线程**：如 `Heartbeat`（超时检测线程）、`Ping::startContinuous`（连续 ping 工作线程），
  回调在内部检测线程上执行，应避免回调内做长时间阻塞操作。
- 库整体不强制单线程，业务可根据场景把不同类放到不同线程 + 各自独立 EventLoop。

---

## 10. 平台兼容处理

四端共用同一份源码，差异通过 `compat.h`、头文件条件编译与 CMake 选项处理：

| 差异点 | 处理方式 |
|---|---|
| pthread | 仅 Linux 链接 `Threads::Threads`；Android 用 Bionic 内置、QNX 把 pthread 合并进库 |
| QNX 链接 socket | 对 QNX 显式 `target_link_libraries(yynet PUBLIC socket)` |
| `strerror_r` 返回类型 | Linux 下用 `strerror`，其它平台用 `strerror_r` 适配 XSI 返回 |
| netlink 字段 | 使用标准 `ifinfomsg.ifi_index` / `ifaddrmsg.ifa_index`（非标准 `nlmsg_ifindex`） |
| `<linux/if.h>` 与 `<net/if.h>` 冲突 | Linux netlink 代码放入 `#if defined(__linux__)` 块，getifaddrs 用 `<net/if.h>` |
| QNX 编译兼容 | `libyynet/platform/qnx/` 提供 `qnx_gpp_fix.h`，CMake 对 QNX 注入 `-include` 与 `CMAKE_CXX_EXTENSIONS ON` |
| Ping 能力 | 普通用户无 `CAP_NET_RAW` 时，Ping 自动 fallback 到「调用系统 ping 命令」子进程模式 |
| 网络时间 | SNTP 在无外网/设备受限环境下 SKIP，不阻塞主流程 |
| Windows 系统头 | `compat.h` 统一引入 `winsock2.h` / `ws2tcpip.h` / `afunix.h`，并补齐 `socklen_t` / `ssize_t` |
| Windows 紧凑对齐 | MSVC 不支持 `__attribute__((packed))`，改用 `YYNET_PACK_BEGIN/END` + `#pragma pack` |
| Windows 错误码 | Winsock 错误在 `WSAGetLastError()` 而非 `errno`；统一走 `Socket::lastError()` / `Socket::isWouldBlock()` |
| Windows fd 类型 | `Socket::FdType` 在 Windows 为 `SOCKET`，避免截断成 `int` |
| Windows 事件循环 | `PollLoop` 改走 `WSAPoll`；跨线程唤醒通道用一对已连接的 loopback socket（Windows 无 `pipe(2)`） |
| Windows `SO_REUSEPORT` | 无此选项，映射为 `SO_REUSEADDR` |
| Windows 网卡枚举 | 改用 `GetAdaptersAddresses`（`getifaddrs` 不可用），读链路速度与前缀长度 |
| Windows ICMP | 用系统 `IcmpSendEcho`（无需特权）；回环地址不通时 Auto 模式退化到系统 ping 子进程 |
| Windows AF_UNIX | 需 Win10 1803+，路径必须绝对；会在磁盘创建套接字文件，bind 前删除旧文件、close 时删除 |
| Windows `SO_BINDTOIFINDEX` | Linux 专有，Windows 上相关自测用例自动 SKIP |

---

## 11. 实现顺序建议

1. 基础设施：`export.h`、`global_macro.h`、`endian.h`、`buffer.h`、`socket_address.h`
2. 传输原语：`socket.h`、`event_loop.h`（epoll）/ `poll_loop.h` / `select_loop.h`
3. 网络应用：`tcp_connection.h` / `tcp_client.h` / `tcp_server.h`、`udp_server.h` / `udp_client.h`
4. 特殊传输：`udp_multicast.h` / `udp_broadcast.h` / `unix_socket.h` / `heartbeat.h` / `websocket.h`
5. 增强能力：`iface_info.h` / `net_util.h` / `ping.h` / `sntp.h` / `network_information.h` /
   `smtp_client.h` / `imap_client.h` / `email_message.h` / `email_service.h` / `ssh.h` / `log.h` / `version.h`
6. 示例与测试：`demo/*`、`catch_test/test_*.cpp`
7. 构建与打包：顶层 `CMakeLists.txt`、`libyynet/CMakeLists.txt`、`scripts/package.sh`、集成模板

每完成一组就编译 + 跑自测，保证每个模块都能单独编译并验证。
