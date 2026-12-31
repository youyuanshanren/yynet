# yynet

[English](README.en.md) | [中文](README.md)

轻量级跨平台网络基础库。单一 CMake 工程，C++17 标准，支持 Linux / Android (arm64) / QNX (aarch64) / Windows (x64 + x86) 四端。

## 目录结构

```
yynet/
├── CMakeLists.txt                # 顶层：项目定义 + 构建开关
├── cmake/yynetConfig.cmake.in    # 安装导出的 find_package 配置模板
├── libyynet/                     # 库本体
│   ├── CMakeLists.txt            # 构建 + 安装 + 导出
│   ├── include/yynet/            # 对外头文件
│   │   ├── socket.h              # Socket RAII 封装
│   │   ├── socket_address.h      # 地址封装（IPv4/IPv6）
│   │   ├── compat.h              # 跨平台兼容层（winsock2 / socklen_t / packed 等）
│   │   ├── event_loop.h          # EventLoopBase + PollEvent / PollHandler
│   │   ├── epoll_loop.h          # EpollLoop（Linux 主力，EventLoop 别名）
│   │   ├── poll_loop.h           # PollLoop（POSIX poll / Windows WSAPoll）
│   │   ├── select_loop.h         # SelectLoop（POSIX select，退化方案）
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
│   │   ├── buffer.h              # 环形缓冲区
│   │   ├── iface_info.h          # 网卡枚举 / 状态
│   │   ├── net_util.h            # 默认路由 / 多网卡 bind / DNS
│   │   ├── ping.h                # ICMP Ping（Raw / Dgram / 子进程）
│   │   ├── sntp.h                # RFC 4330 SNTP 客户端（含国内服务器常量）
│   │   ├── ssh.h                 # SSH2 客户端（libssh2，密码 / 公钥 / exec / execAsync）
│   │   ├── smtp_client.h         # SMTP 客户端（SSL / STARTTLS / 明文，AUTH LOGIN / PLAIN）
│   │   ├── imap_client.h         # IMAP 客户端（SSL、SEARCH、ENVELOPE 摘要、RFC822 原文）
│   │   ├── email_message.h       # MIME 邮件消息构建（multipart / 附件 / 中文头编码）
│   │   ├── email_service.h       # 邮件一步封装（登录 + 发信 + 收件箱查询）
│   │   ├── network_information.h # 网络可达性监控（Online / Site / Local / Disconnected）
│   │   ├── log.h                 # 统一日志（级别过滤 + sink 回调）
│   │   └── version.h             # 版本与构建信息（版本号 / git 短码 / 编译时间）
│   ├── src/                      # 实现
│   └── platform/qnx/             # QNX 兼容修复头
├── demo/                         # 示例程序（BUILD_DEMO=ON）
├── catch_test/                   # 单元测试（Catch2，BUILD_TESTS=ON）
│   ├── CMakeLists.txt            # 自动为每个 test_*.cpp 生成独立可执行文件并注册 ctest
│   ├── catch/catch.hpp           # Catch2 v2.13.9 单头文件
│   └── test_*.cpp                # 按模块拆分的测试（当前 20 个，含邮件 / 日志 / 版本 / 网络状态）
├── tools/                        # 辅助脚本（与 yytools 一致）
│   ├── format_all.py             # 批量 clang-format + cmake-format
│   ├── search_chinese_literal.py # 中文注释扫描
│   ├── .clang-format             # C/C++ 格式配置
│   └── cmake-format.json         # CMake 格式配置
├── scripts/
│   ├── package.sh                # 预编译产物打包（与 yytools 一致）
│   └── pkg/                      # 集成包模板（CMakeLists / README / Config）
└── docs/使用说明.md               # 使用说明（各模块 API 示例）
```

## 构建

顶层开关（默认全 OFF，与 yytools 一致）：

| 选项 | 默认 | 说明 |
|---|---|---|
| `YYNET_BUILD_SHARED` | OFF | ON 构建 `libyynet.so`，OFF 构建 `libyynet.a` |
| `BUILD_DEMO` | OFF | 构建 `demo/` 下的示例 |
| `BUILD_TESTS` | OFF | 构建 `catch_test/` 并注册 ctest |
| `YYNET_USE_SELECT` | OFF | 强制使用 select 退化实现 |
| `YYNET_BUILD_DOC` | OFF | 构建 Doxygen 帮助文档（需要本机安装 Doxygen，未安装时自动跳过） |
| `YYNET_BUILD_DOC_PDF` | OFF | 同时生成 PDF 文档（需要本机安装 LaTeX/pdflatex） |

### 帮助文档

源码中已包含 Doxygen 风格的注释（`@brief` / `@param` / `@return` 等），可通过 Doxygen 生成 HTML 文档：

```bash
# 需要本机已安装 Doxygen（https://www.doxygen.nl/）
cmake -S . -B build -DYYNET_BUILD_DOC=ON
cmake --build build --target docs
# 文档输出：build/docs/doxygen/html/index.html
```

生成 PDF 文档（需要本机安装 LaTeX，如 texlive 或 tectonic）：

```bash
cmake -S . -B build -DYYNET_BUILD_DOC=ON -DYYNET_BUILD_DOC_PDF=ON
cmake --build build --target docs
# PDF 输出：build/docs/doxygen/latex/refman.pdf
```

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
# 测试按模块拆分，输出在 build-android-arm64/bin/catch_test/test_*，逐个执行：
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

### Windows x64（MSVC 2022）

```powershell
# 需要 "x64 Native Tools Command Prompt for VS 2022"，或先执行 vcvars64.bat
cmake -S . -B build-win -G Ninja `
    -DCMAKE_BUILD_TYPE=Debug `
    -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-win
ctest --test-dir build-win --output-on-failure
```

Windows x86（MinGW i686 交叉，Linux 下构建）：

```bash
cmake -S . -B build-win32 \
    -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.toolchain.cmake \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_DEMO=ON -DBUILD_TESTS=ON
cmake --build build-win32 -j$(nproc)
```

产物为静态 PE32 exe，仅依赖 KERNEL32 / msvcrt / WS2_32 等系统 DLL，
拷到 Win10 x86 直接运行（2026-12 实机验证：测试与 demo 全绿，
含 ICMP ping、Unix domain socket、组播/广播、WebSocket）。

Windows 适配说明：

| 项目 | 处理方式 |
|---|---|
| 源码编码 | 源码含中文注释，CMake 对 MSVC 统一加 `/utf-8`，否则按 GBK 解码导致编译错误 |
| 套接字 | Winsock2（`ws2_32`），`Socket::FdType` 在 Windows 下为 `SOCKET`，不再截断成 `int` |
| 事件循环 | 默认 `PollLoop`（走 `WSAPoll`）；`EpollLoop` 在 Windows 上 `init()` 返回 false |
| ICMP Ping | 走系统 `IcmpSendEcho`（`iphlpapi`），普通用户即可用，无需管理员；回环地址不通时自动退化到系统 `ping` 子进程 |
| 网卡枚举 | 走 `GetAdaptersAddresses`，可读出网卡名 / IPv4 / IPv6 / 链路速度 / 前缀长度 |
| Unix Domain Socket | 需要 Windows 10 1803 及以上；路径必须是绝对路径，且**会在磁盘上创建套接字文件**（bind 前会先删除同名旧文件，close 时删除） |
| `SO_REUSEPORT` | Windows 无此选项，映射为 `SO_REUSEADDR` |
| `SO_BINDTOIFINDEX` / `SO_BINDTODEVICE` | Linux 专有，Windows 上相关测试自动 SKIP |
| 定时器 | `addTimer / cancelTimer` 已提升到 `EventLoopBase`，Windows 的 `PollLoop` 同样支持 |

## 安装与集成

与 yytools 相同的两种集成方式。

### 1) 安装后用 find_package

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
cmake --install build --prefix /usr/local     # 头文件 + 库 + cmake 配置
```

消费方：

```cmake
find_package(yynet REQUIRED)
target_link_libraries(app PRIVATE yynet::yynet)   # 静态/动态由构建时 YYNET_BUILD_SHARED 决定
```

安装产物：

```
<prefix>/include/yynet/*.h
<prefix>/lib/libyynet.a
<prefix>/lib/cmake/yynet/{yynetConfig.cmake,yynetConfigVersion.cmake,yynetTargets.cmake}
```

### 2) 源码子目录 / 预编译包

```cmake
add_subdirectory(3rd/yynet)       # 直接编译源码
# 或者用 package.sh 产出的预编译包：
# find_package(yynet REQUIRED HINTS 3rd/yynet/cmake/yynet NO_CMAKE_FIND_ROOT_PATH)
```

生成预编译包（linux-x64 / android-arm64 / qnx-aarch64，静态 + 动态）：

```bash
scripts/package.sh --platform linux-x64 --platform android-arm64 --platform qnx-aarch64
# 产物在 dist/yynet/，结构见 scripts/pkg/README.md
```

## 构建 / 自测状态

测试按模块拆为 `catch_test/test_*.cpp`：每个文件生成一个可执行目标并注册同名 ctest 用例，
PASS / SKIP 数量随用例演进变化，以构建后 `ctest` 的实际输出为准。

| 平台 | 构建 | 自测（ctest） |
|---|---|---|
| Linux x86_64  | ✅ 库 + demos | ✅ 全量 ctest 通过（2026-12-31 专项验证，含邮件离线协议测试） |
| Android arm64 | ✅ 库 + demos | ✅ 全量测试通过（Raw ping、SNTP 等环境受限用例自动 SKIP） |
| QNX aarch64   | ✅ 库 + demos | 交叉编译通过（无设备运行） |
| Windows x64   | ✅ 库 + demos | ✅ 测试实机通过（MSVC 2022 + Ninja，Win10 19045） |
| Windows x86（MinGW i686 交叉） | ✅ 库 + demos，仅依赖系统 DLL | ✅ 测试 + demo 实机通过（Win10 实机运行） |

## 事件循环：epoll / poll / select

三个实现都继承 `EventLoopBase`，接口完全一致，业务代码只依赖基类：

```cpp
#include "yynet/event_loop.h"
#include "yynet/epoll_loop.h"    // EpollLoop；EventLoop 别名：Linux=EpollLoop，其它平台=PollLoop
#include "yynet/poll_loop.h"     // PollLoop（POSIX poll / Windows WSAPoll）
#include "yynet/select_loop.h"   // SelectLoop
```

| 实现 | fd 规模 | 每次轮询成本 | 适用场景 |
|---|---|---|---|
| `EpollLoop` | 10k+ | O(就绪数) | Linux / Android 主力，高并发服务 |
| `PollLoop`  | 几百 ~ 几千 | O(N) | QNX / macOS / Windows（`WSAPoll`），无 epoll 的平台 |
| `SelectLoop` | ≤ FD_SETSIZE | O(N) + memcpy | 跨平台兜底、fd 很少的简单场景 |

选择方式：

```cpp
std::unique_ptr<yynet::EventLoopBase> loop;
auto ep = std::make_unique<yynet::EpollLoop>();
if (ep->init()) loop = std::move(ep);          // Linux / Android
else            loop = std::make_unique<yynet::PollLoop>();  // 其它平台

// 注册 fd（fd 必须非阻塞）
yynet::PollHandler h;
h.fd = sock.fd();
h.events = yynet::PollEvent::kRead | yynet::PollEvent::kWrite;
h.onRead = [](){ /* ... */ };
loop->addHandler(h);

loop->run();   // 阻塞直到 loop->stop()
```

三种实现都支持定时器（接口已提升到 `EventLoopBase` 基类，`SelectLoop` 亦可），
并支持把任务跨线程投递到 loop 线程执行：

```cpp
auto id = ep->addTimer(1000, [](){ /* 1s 后执行 */ });
ep->cancelTimer(id);

loop->queueInLoop([](){ /* 由外部线程投递，在 loop 线程执行 */ });
loop->runInLoop([](){ /* loop 线程内立即执行；外部线程调用则等它在 loop 线程完成 */ });
```

`run()` 阻塞直到 `stop()`；`stop()` 可在 `run()` 之前或任意线程调用（请求会被记录，
下次 `run()` 立即返回），未显式 `init()` 时相关接口会惰性初始化，同样安全。

完整可运行示例见 `demo/demo_event_loop.cpp`（`epoll` / `poll` / `select` 三种后端）。

## 自测（Catch2，按模块拆分）

`BUILD_TESTS=ON` 时，`catch_test/` 下每个 `test_*.cpp` 生成一个独立可执行文件
（输出在 `build/bin/catch_test/`），并注册同名 ctest 用例：

```bash
ctest --test-dir build --output-on-failure            # 全部测试
./build/bin/catch_test/test_tcp -s -r compact          # 只跑 TCP 模块
# 退出码 0 表示全部 PASS；SKIP 表示环境不支持（如无外网的 SNTP）
```

当前 20 个测试模块（约 54 个用例），覆盖：Buffer（append/peek/find/reserve/read/hasWritten/retrieve/swap）、
SocketAddress、Socket（含 NonBlocking/NoDelay/KeepAlive/ReusePort/收发缓冲/errorString）、
EventLoop（三种后端：跨线程 addHandler、定时器、updateHandler、queueInLoop/runInLoop）、
TcpServer/TcpClient/TcpConnection（连接数、isConnected、peerAddress、send 重载、
建连超时、域名连接、输入/输出高水位）、UdpServer/UdpClient、UdpMulticast（join/leave + 真实收包）、
UdpBroadcast（enable/sendAll + 真实收包）、UnixSocket、Heartbeat、
WsServer/WsClient/WsConnection（客户端帧掩码、Sec-WebSocket-Accept 校验、text/binary 往返、ping/pong、close）、
IfaceInfo（list/findByName/findByIndex/localIpv4s/localIpv6s/firstGlobalIpv4/两种后端）、
NetUtil（routeTo/defaultIface/resolveFirst/connectViaIface/bindToIfaceAddress/两种 bindSocketToIface、DNS 缓存）、
Ping（Auto/Raw/Dgram/Subprocess 四模式 + 连续 ping 回调）、SntpClient、NetworkInformation、Log、Version、
SSH（stub + 可选环境变量端到端）、Email（SMTP/IMAP/EmailMessage/EmailService 本地假服务器离线协议测试，
另含可选真实邮箱集成测试，见《使用说明》13.5）。

## 多网卡使用示例

```cpp
#include "yynet/iface_info.h"
#include "yynet/net_util.h"
#include "yynet/socket.h"

// 枚举所有网卡
std::vector<yynet::Iface> ifaces;
yynet::IfaceInfo::list(ifaces);

// 默认出口
yynet::Route route;
yynet::NetUtil::defaultRoute(route);   // iface / gateway / metric

// 多网卡场景：绑定指定网卡再 connect
yynet::Iface ifc;
yynet::IfaceInfo::findByName( route.iface, ifc );
yynet::Socket sock(AF_INET, SOCK_STREAM, 0);
yynet::NetUtil::bindSocketToIface(sock, ifc.index);
::connect(sock.fd(), peer.addr(), peer.addrLen());

// 对外 IP
std::string outIp = yynet::NetUtil::outwardIp();
```

## Ping + SNTP

```cpp
#include "yynet/ping.h"
#include "yynet/sntp.h"

yynet::Ping ping;
ping.init();                              // auto 选 Raw / Dgram / subprocess
auto p = ping.pingOnce("127.0.0.1");
// p.ok / p.rttMs / p.ttl / p.err

yynet::SntpClient sntp;
sntp.setServers({"ntp.aliyun.com", "time.windows.com"});
auto r = sntp.query(3000);
// r.ok / r.utcMs / r.rttMs / r.offsetMs
int64_t now = yynet::SntpClient::adjustedNowMs(r);   // 已对齐的系统时间
```

## Demo

| Demo | 说明 |
|---|---|
| demo_tcp_echo | TCP 回显服务 / 客户端 |
| demo_tcp_heartbeat | TCP 心跳（两端互发心跳包） |
| demo_udp_chat | UDP 聊天室 |
| demo_multicast | IP 组播收发 |
| demo_broadcast | UDP 广播 |
| demo_unix_socket | Unix Domain Socket |
| demo_event_loop | 同一个 echo server 演示 epoll / poll / select 三种后端 |
| demo_network_information | 网络状态探测（在线 / 站点限制） |
| demo_email | 邮件验证码发送 + 收件箱校验（SMTP / IMAP，用法见《使用说明》第 13 章） |

更完整的各模块 API 用法见 [docs/使用说明.md](docs/使用说明.md)。

- 已知缺陷与安全注意事项（含邮件、WebSocket、事件循环等审计清单）：[docs/known_issues.md](docs/known_issues.md)
- 邮件验证码收发示例：`demo/demo_email.cpp`（用法见《使用说明》第 13 章）

---

## 打赏 / 赞助

如果这个项目对你有帮助，欢迎扫码支持：

![赞赏码](赞赏码.jpg)
