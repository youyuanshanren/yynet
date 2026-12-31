# yynet 已知缺陷清单与改进建议（Known Issues）

> 审计基准提交：`819efb4`（版本 1.2.0）
> 审计日期：2026-12-31
> 说明：下文代码位置均相对本仓库根目录，行号以审计基准提交为准（后续修复改动代码后行号会偏移）。严重级别分为 **P0（致命/安全/模块不可用）**、**P1（功能错误或高概率故障）**、**P2（边界/健壮性/工程质量）**。
>
> **状态说明**：标记 `✅ 已修复` 的条目分两批解决：第一批为 2026-12-31 邮件专项修复（含中国移动 139 邮箱真实收发验证与本地协议单元测试）；第二批为 2026-12-31 全量修复（第 2~9 节 P0~P3 全部条目），经 7 个并行修复实施、单文件零警告语法校验、专项离线测试与全量构建 + `ctest` 20/20 通过验证。其余条目（1.20、10.3 部分）保持 `⬜ 待修复`。各条目行号以审计基准提交 `819efb4` 为准，修复后行号已偏移。

---

## 目录

1. [邮件子系统（SMTP / IMAP / EmailMessage / EmailService）](#1-邮件子系统)
2. [WebSocket（RFC 6455 兼容性与安全）](#2-websocket)
3. [TCP / UDP / UnixSocket / Buffer / SocketAddress](#3-tcp--udp--unixsocket--buffer--socketaddress)
4. [事件循环（epoll / poll / select / 定时器）](#4-事件循环)
5. [线程与异步对象生命周期](#5-线程与异步对象生命周期)
6. [Ping / SNTP](#6-ping--sntp)
7. [NetUtil / IfaceInfo / NetworkInformation / Log](#7-netutil--ifaceinfo--networkinformation--log)
8. [SSH](#8-ssh)
9. [CMake 构建、安装导出与打包](#9-cmake-构建安装导出与打包)
10. [测试与文档](#10-测试与文档)
11. [建议新增的常用网络功能](#11-建议新增的常用网络功能)

---

## 1. 邮件子系统

审计时实测基线：`SmtpClient("smtp.139.com", 465, true).connect()` 与 `ImapClient("imap.139.com", 993, true).connect()` 均返回 `false`（`error = "no server greeting"`），因为 socket 在 `connect()` 返回前已被局部 RAII 对象关闭。

| # | 级别 | 状态 | 位置 | 缺陷描述与后果 |
|---|---|---|---|---|
| 1.1 | P0 | ✅ 已修复 | `libyynet/src/smtp_client.cpp:139-144`、`libyynet/src/imap_client.cpp:111-116` | **fd 提前关闭与二次 close**：局部 `Socket sock` 执行 `fd_ = sock.fd()` 未 `release()`，函数返回时 `sock` 析构关闭 fd，后续全部 I/O 在已关闭 fd 上进行；析构函数再次 `close(fd_)`，可能误关已被其他线程复用的 fd。自首次提交 `86f2cd9` 引入即存在。 |
| 1.2 | P0 | ✅ 已修复 | `smtp_client.cpp:216,234,327,356,384`、`imap_client.cpp:248,306,406,435,463,514` | **SSL 握手后业务 I/O 绕过 TLS**：全部直接使用裸 `::send/::recv`，全文件无 `SSL_read/SSL_write`。STARTTLS/SSL 握手成功后立即发送明文，协议损坏或在纯 SSL 端口直接无法通信。 |
| 1.3 | P0 | ✅ 已修复 | `smtp_client.cpp:426-457`、`imap_client.cpp:124-147` | **TLS 无证书校验、无主机名校验、无 SNI**：未调用 `SSL_CTX_set_verify(SSL_VERIFY_PEER)`、`SSL_set_tlsext_host_name`、`SSL_set1_host`/`X509_check_host`，任意自签证书均可通过，易受中间人攻击。 |
| 1.4 | P1 | ✅ 已修复 | `smtp_client.cpp:200-219` | **SMTP `AUTH LOGIN` 多读一次 334**：`sendCommand("AUTH LOGIN", 334)` 已消费第一个 334，随后又 `readLine` 等待第二个 334 才发用户名，而服务器必须收到用户名才回第二个 334，必卡至超时。 |
| 1.5 | P1 | ✅ 已修复 | `smtp_client.cpp:354-376`（`sendCommand` 只读单行）、`378-408`（`readLine` 局部 `buf[1024]`）、`imap_client.cpp:457-485` | **多行响应与接收缓冲丢字节**：EHLO/STARTTLS 多行 `250-...` 只读首行，残留行污染后续响应；`readLine` 使用局部数组，一次 `recv` 多行时 `\r\n` 之后的剩余字节随局部数组销毁而丢失；行超长直接失败失步。 |
| 1.6 | P1 | ✅ 已修复 | `smtp_client.cpp:145-151,378`（`timeoutMs` 形参未使用）、`imap_client.cpp:378,457` | **超时参数无效与建连超时失控**：`readLine` 忽略 `timeoutMs`；`SO_SNDTIMEO` 不限制 TCP `connect` 时间（SYN 黑洞可卡数十秒以上）；`SSL_connect` 无独立超时。 |
| 1.7 | P1 | ✅ 已修复 | `smtp_client.cpp:139`（固定 `AF_INET`）、`imap_client.cpp:111` | **IPv6 地址族不匹配**：`NetUtil::resolveFirst` 以 `AF_UNSPEC` 解析，`smtp.139.com` 等双栈域名若返回 IPv6 地址，对 `AF_INET` socket 执行 `connect` 必失败；不会回退尝试其余候选 IP。 |
| 1.8 | P1 | ✅ 已修复 | `smtp_client.cpp:316-330` | **SMTP DATA 未做 dot-stuffing**：正文中单独一行 `.` 会被服务器当作 DATA 结束符提前截断，行首为 `.` 的行未双写；消息裸 `\n` 未统一规范为 `\r\n`；发送未处理部分写与 SIGPIPE。 |
| 1.9 | P1 | ✅ 已修复 | `smtp_client.cpp:261-309` | **From/To 解析过于脆弱**：只匹配字面 `"From: "`/`"To: "`（大小写敏感、无空格变体失败、不处理折行），不支持 `Cc`、不支持无尖括号裸地址；解析不到时拼出非法 `MAIL FROM:<From: >` 或零收件人仍继续 `DATA`。 |
| 1.10 | P2 | ✅ 已修复 | `smtp_client.cpp:436-450`、`imap_client.cpp:126-135` | **SSL 对象泄漏与重复 `connect` 状态污染**：重复 `connect` 覆盖 `fd_`/`sslCtx_`/`ssl_`，旧对象不释放；握手失败路径不释放 `ssl_`；`connect` 前不清理旧连接；`smtp.h` 注释称无 OpenSSL 自动降级明文与实现直接报错矛盾（已统一为显式报错避免明文泄露密码，并修正注释）。 |
| 1.11 | P1 | ✅ 已修复 | `imap_client.cpp:418-421,446-450` | **IMAP tagged 状态截取错位**：对包含 `* ...` 未标记行的完整响应执行 `resp.substr(tag.size()+1)`，例如 `* SEARCH ...` 截出 `EARCH...`，导致 SELECT/SEARCH 等带未标记行的命令在真实服务器上系统性判失败；缺少 tagged 行时反而返回 `true` 假成功。 |
| 1.12 | P1 | ✅ 已修复 | `imap_client.cpp:170,181,205,217,407,413` | **IMAP 命令注入与密码泄露**：`username` 未加引号、`password` 未转义 `"`/`\`/CRLF，存在命令注入与解析失败；`error_` 直接拼接完整 `"LOGIN user \"password\""` 命令文本泄露密码。 |
| 1.13 | P1 | ✅ 已修复 | `imap_client.cpp:274-293,562-614` | **`fetchSummaries` 永不产出结果**：嵌套 `while (getline)` 互相吞行且首行被跳过；`parseEnvelope` 从不设置 `seqNum`/`uid`/`to`/`size`，入库条件 `if (sum.seqNum > 0)` 恒为假；字符串 find 双引号方式不兼容 `NIL`、转义引号与复杂地址结构。 |
| 1.14 | P1 | ✅ 已修复 | `imap_client.cpp:343-359,506-531` | **`fetchMail` literal 读取完全错误**：解析出 `{size}` 的 `dataSize` 未传给 `readLiteralData`（其签名也无长度参数），`readLiteralData` 循环 `recv` 到超时/连接关闭/10MB 上限，吞入后续 `)`、tagged 行和后续响应导致永久失步；随后主循环 `readLine` 再阻塞超时返回失败；`dataSize==0` 不读。 |
| 1.15 | P2 | ✅ 已修复 | `imap_client.cpp:369-391`（硬编码 `STATUS INBOX`，`recent` 未找到时保留调用方原值）、`397-400`（`logout` 不关闭连接/释放 SSL）、`404`（未连接时 `send(-1)`） | **IMAP 状态与连接管理缺陷**：`getMailboxStatus` 无视已选邮箱且输出参数未初始化；`logout` 只发命令不断连；所有公开方法不检查连接有效性。 |
| 1.16 | P1 | ✅ 已修复 | `libyynet/include/yynet/email_service.h:58,197-198`、`email_service.cpp:37,52` | **EmailService 无析构函数必泄漏**：`smtp_/imap_` 为裸指针成员，`EmailService` 仅 `= default` 构造、无析构，用户未显式 `logout()` 即泄漏两个客户端、socket 与 SSL 上下文；重复 `login()` 覆盖旧指针继续泄漏。 |
| 1.17 | P1 | ✅ 已修复 | `email_service.cpp:128-176` | **`listInbox`/`searchBy*` 错误掩盖**：`listInbox` 未 `SELECT INBOX` 即 `searchAll`，且空结果直接当成功返回（未检查 `imap_->error()`）；`searchBySubject`/`searchByFrom` 无论底层成败恒返回 `true`。`login` IMAP 失败时 SMTP 未发 `QUIT` 直接 `delete`。 |
| 1.18 | P1 | ✅ 已修复 | `libyynet/src/email_message.cpp:24-35,145-167,252-256` | **邮件头注入**：`Subject`、发件人/收件人显示名与地址、附件 `filename`/`mimeType` 未过滤 `\r\n` 与引号，可注入任意额外邮件头或附件属性。 |
| 1.19 | P2 | ✅ 已修复 | `email_message.cpp:61-87,140-209,15-17` | **MIME 编码不规范**：boundary 用 `std::rand()`（未播种、可预测且非线程安全）；Quoted-Printable 不做 76 列软换行、不编码行尾空格、不规范化裸 `\n`；encoded-word 超长不分片；无 `Date`/`Message-ID`；空正文缺 `Content-Type`；`setHtmlBody` 注释与保留 `textBody_` 的实现矛盾；缺 `<cstdio>/<cstdlib>` 显式包含。 |
| 1.20 | P2 | ⬜ 待修复 | `email_service.h:193` | **明文密码长期驻留内存**：`password_` 明文保存于成员变量且退出时不擦除（本次保留接口形态未改；调用方应注意进程内存安全）。 |

---

### 邮件模块专项修复与 139 邮箱验证记录（2026-12-31）

- **139 邮箱真实环境端到端验证通过**（授权码通过外部环境变量/临时命令注入，仓库及本文档不保存授权码）：
  - SMTP `465`（隐式 SSL）：证书链 + SNI + 主机名校验通过、`AUTH LOGIN` 成功、发送含中文主题、以 `.` 开头正文行（dot-stuffing）及附件的邮件成功（服务端返回 250）。
  - SMTP `25`：STARTTLS 升级加密登录成功；纯明文模式 `AUTH LOGIN` 也成功。
  - IMAP `993`（隐式 SSL）：证书校验与登录通过、`SELECT INBOX`、`STATUS`（正确解析 MESSAGES/RECENT）、`SEARCH SUBJECT`（数字与中文关键词均实测搜到目标邮件）、`FETCH ENVELOPE` 摘要（seqNum/uid/size/subject/from/to/date 全部正确填充，UTF-8 与 GBK encoded-word 主题正确解码）、`FETCH RFC822` 完整原文读取（与验证码比对一致）全部通过。
  - `EmailService`（`smtp.139.com:465` + `imap.139.com:993`）：login、`sendMail`（HTML+附件）、`sendTextMail`、`listInbox`、`searchBySubject`、`readMail`、`logout` 全流程实测通过。
  - 新增可执行示例 `demo/demo_email` 实测输出：`Verification code mail sent!` -> `Mail arrived in INBOX, contains code: yes`，退出码 0。
- **139 服务器侧行为（非客户端缺陷）**：短时间内连续发多封邮件会触发 `552 Sender one minutes sent mail exceed limit` 频率限制；带附件邮件进入 INBOX 可能存在 20~40 秒投递延迟。
- **测试与跨平台编译验证**：
  - Linux `BUILD_TESTS=ON` 全量 `ctest` 19/19 通过（含新增 `test_email` 的本地假 SMTP/IMAP 协议测试）。
  - MinGW i686 无 OpenSSL 分支单独编译 `smtp_client.cpp`/`imap_client.cpp`/`email_message.cpp`/`email_service.cpp` 四个文件全部零警告通过；QNX 当前机器无交叉工具链未实测编译。

---

## 2. WebSocket

位置均在 `libyynet/src/websocket.cpp`（未特别注明时）。全部 `✅ 已修复`（2.10 的 wss:// 与 permessage-deflate 作为新功能明确注释不支持）。

| # | 级别 | 位置 | 缺陷描述与后果 |
|---|---|---|---|
| 2.1 | P0 | `:320-343,521-544` | **客户端帧从不 mask**：`sendText/Binary/Ping/Pong/Close` 全部调用未 mask 的 `encodeFrame_`，`encodeFrameMasked_` 成为死代码。违反 RFC 6455 §5.1，标准服务端（Nginx、浏览器、Python websockets）会报 1002 直接断开；自测通过仅因库内服务端也不校验 mask。 |
| 2.2 | P1 | `:269-316`（客户端握手）、`:233-246`（服务端 101） | **客户端不校验 `Sec-WebSocket-Accept`**（未保存 key、未比对 accept 值），状态行仅做 `status.find("101")` 子串匹配；服务端不校验请求方法 GET、`Sec-WebSocket-Version: 13`、Upgrade/Connection 头。易受跨协议攻击/误判握手成功。 |
| 2.3 | P1 | `:403-409` | **分片帧（FIN=0）解析错位**：遇到非 FIN 帧仅 `consumed++` 跳过 1 字节后继续按帧头解析，把 payload 字节当成 opcode/长度，后续流彻底错乱或抛出超大长度。不支持 continuation 重组。 |
| 2.4 | P0 | `:416-443`（64 位长度解析、reserve）+ 事件循环无 try/catch | **超大帧长度导致整数回绕与未捕获异常终止进程**：不校验 127 长度字段最高位（RFC 要求为 0）、无最大帧/消息大小配置；`total = consumed + headerEnd + plen` 可溢出回绕使长度校验失效，`payload.reserve(plen)` 抛 `std::bad_alloc`/`length_error`，事件循环无异常捕获直接 `std::terminate`。 |
| 2.5 | P1 | `:464-474,508` | **Close 帧回调触发 UAF**：`wsCloseCb_` 中 `WsServer` 执行 `conns_.erase(wc)`，若这是最后一个 `shared_ptr` 引用，`wc` 被析构，返回 `onTcpMessage_` 后继续访问成员 `handshakeBuf_`（UAF）。 |
| 2.6 | P1 | `:158-166` | **底层 TCP 断开未同步清理 `WsServer::conns_`**：`WsConnection` 只设置 TCP 的 message 回调，未监听 close 回调，对端直接断 TCP 或异常 RST 时 `WsConnection` 长期残留，`wsCloseCb_` 不触发。 |
| 2.7 | P1 | `:548-598` | **握手完成前回调用户连接事件**：`WsServer` 在 TCP 刚 accept 时调 `connCb_`（此时 HTTP Upgrade 未完成），`WsClient` 在 TCP 刚连上时调 `connectedCb_`；用户在这些回调里发 WebSocket 帧会污染 HTTP 握手字节流。 |
| 2.8 | P1 | `:174-186`（HTTP 头缓冲无上限） | **握手阶段内存 DoS**：客户端未发完整头前 `handshakeBuf_` 无限追加且无头大小上限（如 16KB）和握手超时；也不支持 HTTP 头大小写不敏感查找（仅固定大小写匹配）。 |
| 2.9 | P1 | `:466-468,481-485` | **控制帧合规性缺失**：Ping/Pong/Close 控制帧允许 payload > 125 字节（RFC 禁止），收到超大 Ping 直接回同样超大 Pong；未校验文本帧 UTF-8 合法性；Ping 无超时机制。 |
| 2.10 | P2 | 全文 | **Close 状态码与 reason 未按 2 字节网络序完整校验/封装** 已修复；`wss://`（TLS 层）、HTTP 代理与 `permessage-deflate` 扩展属新功能，本次明确在代码注释中标注不支持，留待后续版本。 |

---

## 3. TCP / UDP / UnixSocket / Buffer / SocketAddress

| # | 级别 | 状态 | 位置 | 缺陷描述与后果 |
|---|---|---|---|---|
| 3.1 | P0 | ✅ 已修复 | `libyynet/src/tcp_connection.cpp:56-58,175`、`unix_socket.cpp:215,226` | **写已关闭连接产生 SIGPIPE 杀进程**：全库未设 `MSG_NOSIGNAL`，也未全局忽略 `SIGPIPE`，对端 RST/FIN 后发送即终止进程。 |
| 3.2 | P0 | ✅ 已修复 | `tcp_connection.cpp:134-161`（尤其 `143-145`）、`epoll_loop.cpp:126-128,264-277` | **FIN/半关闭时丢失尾部数据**：`handleRead` 遇到 `recv==0` 先 `handleClose()` 直接返回，不投递已读入 `inputBuf_` 的数据；同时 `EpollLoop` 把 `EPOLLHUP` 映射为 `kClosed` 并按 `onError→onClose→onRead` 顺序派发，`EPOLLIN|EPOLLHUP` 同时到达时先 close 再对已关闭 fd `onRead`。 |
| 3.3 | P0 | ✅ 已修复 | `libyynet/src/tcp_client.cpp:65-76,118-149` | **connect 失败产生 `fd=-1` 假连接**：`EPOLLOUT|EPOLLERR` 同时就绪时先跑 `onError`（关 fd 置 -1），紧接着同批 `onWrite` 调 `handleConnect()`，对 `fd=-1` `getsockopt(SO_ERROR)` 失败而局部 `err` 初值为 0，误判连接成功并构造 `fd=-1` 的 `TcpConnection` 回调成功。 |
| 3.4 | P1 | ✅ 已修复 | `tcp_client.cpp:35-77,152-156` | **断线不重连与重复 `connect` 泄漏**：close 回调只置 `connected_=false`，从不调 `scheduleReconnect_()`（与重连承诺不符）；重复 `connect()` 不清理旧 fd handler、旧 socket 与旧连接。 |
| 3.5 | P1 | ✅ 已修复 | `tcp_client.cpp:81-83`（`SocketAddress(ip, port)` 不支持域名）、`tcp_client.cpp:64-78`（无 connect 超时） | **不支持域名连接与建连无超时**：`connect("example.com", 80)` 解析出空地址 `len_=0` 失败后若开重连会永久无效重试；非阻塞 connect 无超时定时器，SYN 黑洞永久 `connecting_`；无基于 EventLoop 的主动 `shutdown` 清理。 |
| 3.6 | P1 | ✅ 已修复 | `tcp_connection.cpp:46-86,134-161`（`outputBuf_`/`inputBuf_` 无上限）、`send` 非线程安全 | **无背压与缓冲上限、跨线程调用数据竞争**（已修复：高水位可配 + `bufMtx_` 互斥 + `connected_` 原子化；跨线程任务投递由 4.9 的 `queueInLoop`/`runInLoop` 提供）：发送缓冲和接收缓冲都无高水位限制，慢消费端或灌包导致内存无限增长 OOM；`send()` 返回 `void` 无背压信号，且跨线程调 `send/close` 与 loop 线程读写 `Buffer` 存在数据竞争；`close()` 后 `connected_` 等非原子变量跨线程读写不安全。 |
| 3.7 | P1 | ✅ 已修复 | `tcp_server.cpp:102-112`、`udp_client.cpp:100-104`、`udp_server.cpp`（recv 循环） | **错误分支死循环（100% CPU）**：`accept`/`recvfrom` 遇到非 wouldblock 错误（EMFILE、回调里 `stop()` 后 fd 已关 EBADF）执行 `continue` 且循环条件未重查 `running`/`connected`，形成忙等死循环。 |
| 3.8 | P1 | ✅ 已修复 | `tcp_server.cpp`（裸 `this` handler 回调 + 异步 `removeHandler`） | **回调中析构对象 UAF**（已修复：handler 改捕获 `weak_ptr` 存活标记判活；局限：用户在同一回调内同步析构对象且之后继续使用本对象的极端场景无法完全防护）：handler lambda 捕获裸 `this`，若用户在消息回调中销毁 `TcpConnection`/`TcpServer`/`UdpClient`，`removeHandler` 只是异步入队，本轮及后续在途回调仍可能访问悬空 `this`（`TcpConnection` 内部部分使用 `weak_from_this()`，但外部对象与 TcpClient/TcpServer 未防护）。 |
| 3.9 | P2 | ✅ 已修复 | `libyynet/src/buffer.cpp:54-60` | **`Buffer` 自追加 UAF**：`buf.append(buf.peek(), n)` 时先扩容导致原内部指针失效，再用失效源指针拷贝；`retrieve`/`reserve` 边界组合缺乏极端测试。 |
| 3.10 | P2 | ✅ 已修复 | `libyynet/src/socket_address.cpp:39-54` | **`SocketAddress` 空指针解引用与端口窄化**：`ip == nullptr` 时先 `strchr(ip, ':')` 后判空导致段错误；端口 `int` 直接转 `uint16_t`，负数或 `>65535` 静默截断；`toString()` IPv6 格式/scope 处理需完善。 |
| 3.11 | P1 | ✅ 已修复 | `libyynet/src/unix_socket.cpp:97,144-151` | **UnixSocket 任意文件删除与越界读**：`listen` 前无条件 `unlink(path)`（可删除非本进程创建的活跃 socket 或普通文件），析构同样无条件 unlink（`close` 后路径可能被他人重建而误删）；`accept`/`getsockname` 直接 `std::string(sa.sun_path)`，未限制 `sun_len` 内长度，未 NUL 结尾时越界读。 |
| 3.12 | P2 | ✅ 已修复 | `udp_client.cpp`/`udp_server.cpp`（`n == 0` 分支）、`tcp_connection.cpp`（`localAddress`） | **合法 0 字节 UDP 报文被丢弃**（`if (n == 0) continue`）；本地端口绑定为 `0` 时 `localAddress()` 返回缓存的请求地址（端口 0）而非 `getsockname` 实际分配端口；未暴露 `SO_RCVBUF` 水位/UDP 丢包计数。 |

---

## 4. 事件循环

位置主要在 `libyynet/src/epoll_loop.cpp`、`poll_loop.cpp`、`select_loop.cpp`。全部 `✅ 已修复`（三实现行为统一收敛到 `EventLoopBase` 基类；新增 `queueInLoop`/`runInLoop` 通用任务投递；原 eventfd 唤醒统一为 self-pipe 两端非阻塞）。

| # | 级别 | 位置 | 缺陷描述与后果 |
|---|---|---|---|
| 4.1 | P0 | `epoll_loop.cpp:177,200-245,321-331,362-371`、`poll_loop.cpp:262-306,333-350,425-435` | **未显式 `init()` 时先 `addHandler` 后 `run()` 永久挂死**：`addHandler` 把操作入 `pendingOps` 后调用 `wakeup()`，但 wakeup fd 在 `init()` 才创建，此时 wakeup 空操作；`run()` 内先进入无限超时 `epoll_wait/poll`，`pendingOps` 在 wait 返回后才处理，永远等不到唤醒。现有测试均显式先调 `init()` 掩盖了该 bug。 |
| 4.2 | P1 | `epoll_loop.cpp:181`、`poll_loop.cpp:266`、`select_loop.cpp:38` | **`run()` 覆盖并发 `stop()`**：`running_.store(true)` 无条件执行，若外部线程在 `run()` 入口与首次循环判断之间调用 `stop()`，停止请求被吞掉。 |
| 4.3 | P1 | `epoll_loop.cpp:220-278`（poll 同理） | **异步 Remove 与事件派发语义缺陷**：① `close()` 后 fd 号立即被新 socket 复用，队列中迟到的 Remove(fd) 会把新 fd 的 handler 误删；② 同一轮就绪事件列表中，回调 A 调用 `removeHandler(B)`，B 的回调仍会在本轮被调用；③ `EPOLLHUP` 映射为 `kClosed` 后与 `EPOLLIN/EPOLLOUT` 同时派发。 |
| 4.4 | P1 | `epoll_loop.cpp`（update/add 覆盖逻辑）、`tcp_client.cpp:153`（回调内调 loop 接口） | **锁内覆盖/析构 handler 导致自死锁**：非递归 `mutex` 下覆盖旧 `PollHandler`（`handlers[fd] = h`）或 erase 触发旧 `std::function` 析构，若旧 lambda 捕获对象析构函数里再次调用 loop 接口（如 `cancelTimer`/`removeHandler`）即同线程死锁。 |
| 4.5 | P1 | `epoll_loop.cpp` / `poll_loop.cpp` 回调调用点 | **回调异常无捕获**：用户 `onRead/onWrite/onError/onClose`/定时器回调抛出异常会直接穿透 `run()`，`running_` 保持 `true` 无法重新 `run()`，资源未清理（甚至进程 terminate）。 |
| 4.6 | P2 | `epoll_loop.cpp`（pipe 退化 wakeup） | **pipe 唤醒通道写端未设非阻塞**：无 `eventfd` 环境退化 pipe 时只把读端设为非阻塞，连续跨线程 `wakeup()` 写满管道后写端阻塞调用线程。 |
| 4.7 | P2 | `epoll_loop.cpp` / `poll_loop.cpp` 定时器实现 | **定时器边界问题**：`timeoutMs` 由 `int64_t` 窄化为 `int`（>24.8 天溢出成负值变无限等待或立即触发）；`cancelTimer` 只置取消标记不从堆/容器移除，大量取消的长定时器滞留内存到期；定时器回调内删除自身/其他定时器缺乏迭代安全保护。 |
| 4.8 | P1 | `select_loop.cpp:38,60-120` | **`SelectLoop` 多项缺陷**：`FD_SET` 前不检查 `fd >= FD_SETSIZE`（栈越界写）；不支持定时器（基类 timer 在非 epoll/poll 退化时行为不一致）；不支持 `onError/onClose`（从不映射异常/挂断事件）；`wakeup` 固定 50ms 轮询超时不精确；wakeup 后 `continue` 丢弃当轮已收集的就绪 fd。 |
| 4.9 | P2 | `event_loop.h` | **缺少 `queueInLoop`/`runInLoop` 通用任务投递接口**：业务无法把跨线程任务安全投递到 loop 线程执行（`pendingOps` 只支持 fd 和 timer 操作）。 |

---

## 5. 线程与异步对象生命周期

| # | 级别 | 状态 | 位置 | 缺陷描述与后果 |
|---|---|---|---|---|
| 5.1 | P1 | ✅ 已修复 | `libyynet/src/ping.cpp`（`pingOnceAsync`）、`sntp.cpp`（`queryAsync`）、`ssh.cpp:434-442`（`execAsync`） | **`std::thread + detach` 捕获裸 `this` UAF**：异步操作进行中调用方析构对象或 `disconnect()`，detached 线程继续访问悬空 `this`、`lastErr_`、已关闭 session/fd；并发调同步接口与异步接口无锁竞争 `libssh2` session。 |
| 5.2 | P1 | ✅ 已修复 | `libyynet/src/heartbeat.cpp:26-71` | **Heartbeat 回调内 `stop()`/析构自 join 崩溃与并发竞态**：在超时回调（心跳线程内）调用 `stop()` 或析构对象会对当前线程 `join()`，抛 `std::system_error` 导致 terminate；`start`/`stop` 无锁保护 `worker_`，并发调用导致对 joinable 线程再次赋值或析构触发 terminate。 |
| 5.3 | P1 | ✅ 已修复 | `libyynet/src/network_information.cpp:289-352`（尤其 `338-352`）、`:321-329` | **NetworkInformation 回调内 `stop()` detach 引发 UAF 与多线程并发**：回调线程里调 `stop()` 改为 `detach()`，随后对象析构 `impl_` 销毁，detached 线程仍访问 `impl_`/`this`；或 `start()` 被再次调用产生两个并发工作线程。 |
| 5.4 | P2 | ✅ 已修复 | `network_information.cpp:289-298,343-344`（无锁 notify 丢通知窗口）、`321-329`（`start` 恒返回 `true`，`std::thread` 构造抛异常后 `running_` 卡 `true`） | **条件变量通知与异常安全**：`stop()` 在未持有 `cvMu_` 情况下修改 `running` 并 `notify_all()`，存在丢失唤醒窗口，最坏多等一个完整 `intervalMs` 才退出/join；线程创建异常无回滚。 |

---

## 6. Ping / SNTP

| # | 级别 | 状态 | 位置 | 缺陷描述与后果 |
|---|---|---|---|---|
| 6.1 | P0 | ✅ 已修复 | `libyynet/src/ping.cpp:405-416` | **子进程 ping 模式命令注入**：`"ping -c 1 -W ... " + target` 直接拼接目标字符串给 `popen`，若 `target` 包含 `;`、`|`、`$()`、反引号等 shell 元字符即执行任意命令；同时无超时强杀机制，子进程卡死时 `pclose` 永久阻塞。 |
| 6.2 | P1 | ✅ 已修复 | `ping.cpp:293-300`（Windows `IcmpSendEcho`） | **Windows Ping 接收缓冲区过小**：回复缓冲只给 `sizeof(ICMP_ECHO_REPLY)`，未计入请求载荷字节（16B）及封装头长度，容易返回 `ERROR_INSUFFICIENT_BUFFER` 导致 Windows 下 Ping 恒失败/不稳定。 |
| 6.3 | P1 | ✅ 已修复 | `ping.cpp`（Raw/Dgram 收包匹配） | **ICMP 回包校验不严与多实例串包**：RAW 模式硬编码跳过 20 字节 IP 头（未按 `ihl * 4` 计算，带 IP 选项时报文错位）；不校验回包源 IP 是否为请求目标；DGRAM 模式不校验 ICMP ident；多线程或同进程多 `Ping` 实例共享 socket/序号无锁保护，会互相消费回包误判丢包。 |
| 6.4 | P2 | ✅ 已修复 | `ping.cpp`（`init()` 重复调用） | **重复 `init()` 泄漏 socket fd** 已修复（先关闭旧 `fd_`）；IPv6 Ping（ICMPv6）属新功能，代码注释标注 TODO，留待后续版本。 |
| 6.5 | P1 | ✅ 已修复 | `libyynet/src/sntp.cpp:172-248` | **SNTP 响应不鉴权、易受伪造时间攻击**：不校验回包源 IP/端口是否与请求服务器一致，不校验 `originate timestamp`（t1）是否等于本包发送时间戳，任何主机都可伪造 UDP 包篡改客户端计算的时间偏移。 |
| 6.6 | P1 | ✅ 已修复 | `sntp.cpp:172-248`（LI/VN/Mode/Stratum 字段未校验） | **SNTP 协议状态字段忽略**：不检查 Leap Indicator=3（时钟未同步告警）、Stratum=0（Kiss-o'-Death 拒绝服务包）或 Stratum≥16（未同步），一律判 `ok=true`。 |
| 6.7 | P2 | ✅ 已修复 | `sntp.cpp:172-248`、`libyynet/include/yynet/sntp.h:189-197` | **SNTP 时钟源与 API 语义错误**：t1/t4 用 `system_clock` 计算 RTT（系统时间被调整时 RTT 和 offset 失真，应用 `steady_clock` 测 RTT、与 epoch 配对）；`adjustedNowMs(r)` 只返回 `localMs + offsetMs` 静态值，不随当前时间推进，且 `localMs` 注释称 `steady_clock` 实际存 epoch 毫秒；宣称多服务器取 RTT 最小，实际串行取第一个成功的服务器。 |

---

## 7. NetUtil / IfaceInfo / NetworkInformation / Log

| # | 级别 | 状态 | 位置 | 缺陷描述与后果 |
|---|---|---|---|---|
| 7.1 | P1 | ✅ 已修复 | `libyynet/src/net_util.cpp:174-195` | **`NetUtil::routeTo` 完全未使用 `dstIp`**：不做目的地址与路由网段按位与匹配，只挑 `prefixLen` 最大的路由（极易命中 local 表的 /32 本机地址路由或无关直连网段）；默认路由分支 `out = r; continue;` 不更新 `bestBits`，结果被后续非默认路由覆盖。 |
| 7.2 | P1 | ✅ 已修复 | `net_util.cpp:131-146`（`defaultRoute`） | **默认路由选择不可靠**：未过滤 `RT_TABLE_MAIN`、IPv4 族、`RTN_UNICAST` 类型和最小 `metric`；找不到默认路由时兜底返回 `routes.front()`，可能是 `lo` 本地路由，导致后续绑定网卡错误。 |
| 7.3 | P1 | ✅ 已修复 | `net_util.cpp`（`parseRoutesFromNetlink`） | **路由 netlink 解析不完整**：只 `recvfrom` 一次固定 64KB 缓冲（未循环处理 `NLMSG_MULTI` 直到 `NLMSG_DONE`），大路由表被截断或解析出半条消息；每次查询新建 socket 并阻塞等待最多 1s，不能在事件循环线程调用。 |
| 7.4 | P1 | ✅ 已修复 | `net_util.cpp:305-354`（`resolve`/`resolveFirst`） | **DNS 解析同步阻塞且缓存永不过期**：`resolve` 同步 `getaddrinfo` 卡住调用方事件循环；`resolveFirst` 的全局缓存无 TTL、无容量上限，IP 变更/DNS 故障切换后永久返回旧 IP，失败结果未区分错误类型。 |
| 7.5 | P2 | ✅ 已修复 | `net_util.cpp`（`connectViaIface`/`bindSocketToIface`） | **多网卡绑定错误被忽略**：`connectViaIface` 忽略 `bind` 到指定网卡的返回值，绑定失败时静默从默认网卡发出连接；IPv6 源地址选择未排除 link-local 或带 scope 处理问题。 |
| 7.6 | P1 | ✅ 已修复 | `libyynet/src/iface_info.cpp:55-63`（Windows `wideToUtf8`） | **Windows UTF-16 转 UTF-8 堆越界写 1 字节**：`WideCharToMultiByte` 第一次返回长度 `n` 包含 NUL，代码 `out.resize(n - 1)` 却第二次以 `cbMultiByte = n` 写入，向堆缓冲区末尾多写 1 个 NUL。 |
| 7.7 | P1 | ✅ 已修复 | `iface_info.cpp:208-220`（Windows 广播地址） | **Windows 广播地址字节序计算错误**：网络字节序 `sin_addr` 直接 `memcpy` 到主机 `uint32_t` 与主机掩码运算后再 `htonl`，小端机器算出的广播地址错乱；`a.prefixLen == 0` 分支处于 `prefixLen > 0` 内为死代码。 |
| 7.8 | P2 | ✅ 已修复 | `iface_info.cpp:292-304,307-309`（getifaddrs 后端） | **POSIX getifaddrs 信息缺失**：IPv6 前缀长度恒为 0（只处理了 AF_INET netmask）；不检查 `IFF_BROADCAST` 就把 `ifa_broadaddr` 当广播地址（点对点链路可能是对端地址）；每个地址重复建 socket+ioctl 查 MTU/速率效率低。 |
| 7.9 | P2 | ✅ 已修复 | `libyynet/include/yynet/iface_info.h:138-151`、`iface_info.cpp:322-484` | **`listFromNetlink` 跨平台声明与定义不符**：头文件在所有非 `_WIN32` 平台声明，实现仅 `#if defined(__linux__)` 编译，QNX/macOS 调用直接链接失败；`docs/使用说明.md` 还指导非 Linux 调用。 |
| 7.10 | P2 | ✅ 已修复 | `iface_info.cpp:475-481,388-391,352-353,412-415` | **netlink 错误与状态处理不全**：忽略 `RTM_GETADDR` dump 构造失败返回值，地址获取失败仍返回 `true` 导致上层不触发 getifaddrs 回退；`NLMSG_ERROR` 只置 `done` 不判错；`recvfrom` 超时截断也当成功；`running` 只看 `IFLA_OPERSTATE == IF_OPER_UP` 忽略 `ifi_flags` 的 `IFF_RUNNING`（虚拟/桥接口 OPERSTATE=UNKNOWN 时误判非运行）；fd 在异常路径泄漏。 |
| 7.11 | P2 | ✅ 已修复 | `iface_info.cpp:157-228`（Windows `listFromGetifaddrs`） | **Windows `listFromGetifaddrs` 不清空 `out`**：作为公开方法直接调用且传入非空 `vector` 时追加重复项（`list()` 内部有 clear 掩盖了该问题）。 |
| 7.12 | P2 | ✅ 已修复 | `network_information.cpp:49-52,232-252,74-86,102-105` | **网络可达性探测逻辑缺陷**：`isUsableAddress` 未排除 `127.0.0.0/8` 其他地址、`0.0.0.0`、`169.254.0.0/16` link-local、多播地址及大写 `FE80:`；选中默认路由网卡无可用地址时直接判 `Disconnected` 而不尝试其它活动网卡；`parseTarget` 不支持 `[IPv6]:port`、`std::stoi` 不校验尾部垃圾；`tcpProbe` 阻塞 DNS 不受 `probeTimeoutMs` 限制，多目标串行探测总耗时可数倍于设定超时。 |
| 7.13 | P2 | ✅ 已修复 | `network_information.cpp:366`（`update()`）与 `network_information.h:13-14` | **回调线程承诺不一致与并发重入**：头文件称回调在工作线程且仅状态变化时触发，但 `update()` 直接在调用方线程执行 `refresh()` 并同步触发回调，且可与工作线程同时进入 `refresh` 并发回调；回调内再次 `update`/`stop` 存在重入风险；`probe()` 枚举失败返回 `Unknown` 与初始状态相同时首次失败不回调。 |
| 7.14 | P1 | ✅ 已修复 | `libyynet/src/log.cpp:41-43,157-161`（`log.h` 注释称原子级别） | **日志级别变量非原子 + 持锁调用外部回调死锁**：`g_currentLevel` 是普通全局变量，跨线程 `setLogLevel` 与写日志存在数据竞争；日志输出时持有全局互斥锁调用用户注册的 `g_sink`，sink 内若再次打日志或调用 `setLogSink` 立即自死锁。 |

---

## 8. SSH

位置在 `libyynet/src/ssh.cpp` 与 `ssh.h`。全部 `✅ 已修复`（8.1 为 BREAKING CHANGE：默认拒绝未校验主机密钥，新增 `setAcceptUnknownHostKey`/`setKnownHostsFile`；5.1 异步接口改在途计数/Impl 快照方案）。

| # | 级别 | 状态 | 位置 | 缺陷描述与后果 |
|---|---|---|---|---|
| 8.1 | P1 | ✅ 已修复 | `ssh.cpp:251-260`、`ssh.h:114-115` | **默认接受任意主机密钥（MITM 风险）**（已修复为默认拒绝，BREAKING）：`accept` 默认 `true`，未设置 `hostKeyCb_` 时不校验 known_hosts，生产环境默认配置可被中间人劫持。 |
| 8.2 | P1 | ✅ 已修复 | `ssh.cpp:392-420` | **`exec` 先读完 stdout 再读 stderr 导致管道死锁**：远端向 stderr 输出超过管道缓冲（通常 64KB）时阻塞远端，客户端在 stdout 等到 EOF 形成死锁；遇到 `LIBSSH2_ERROR_EAGAIN` 直接 `continue` 忙等烧 CPU，无退避与总 deadline。 |
| 8.3 | P1 | ✅ 已修复 | `ssh.cpp:422-430` | **执行结果错误掩盖**：忽略 `libssh2_channel_wait_eof`/`wait_closed` 返回值；读输出中途出错/超时中断仍设 `r.ok = true`；远端命令退出码非 0 时 `ok` 依然为 `true`。 |
| 8.4 | P1 | ✅ 已修复 | `libyynet/CMakeLists.txt:32-35` | **QNX 不编译 `ssh.cpp`（含 stub 分支）却安装 `ssh.h`**：QNX 消费方只要调用任何 `SshClient` 方法就会 undefined reference 链接失败，违背头文件“无 libssh2 时编译 stub 并立即返回失败”的承诺。 |

---

## 9. CMake 构建、安装导出与打包

| # | 级别 | 状态 | 位置 | 缺陷描述与后果 |
|---|---|---|---|---|
| 9.1 | P1 | ✅ 已修复 | `libyynet/CMakeLists.txt:130-155,168-196` 及生成的 `yynetTargets.cmake` | **导出目标写入构建机绝对路径、不可重定位**：实测当前 build 导出的 `INTERFACE_INCLUDE_DIRECTORIES` 含 `/home/wangyongliang/miniconda3/include`，`INTERFACE_LINK_LIBRARIES` 含裸库名 `ssh2`（非 imported target，无搜索路径），换机器或路径后消费方配置/链接失败。 |
| 9.2 | P1 | ✅ 已修复 | `libyynet/CMakeLists.txt:153,196`、`cmake/yynetConfig.cmake.in` | **静态库链接顺序与传递依赖缺失**：先链 `OpenSSL::SSL/Crypto` 后链 `libssh2`，静态链接时链接器不回头扫描 OpenSSL，libssh2 引入的 `SSL_*` 符号解析失败；libssh2 pkg-config 分支只取 `_LIBRARIES` 不取 `_STATIC_LIBRARIES`/`Requires.private`（缺 crypto/ssl/z/dl），回退分支硬编码 `crypto;ssl;z` 且无 OpenSSL/ZLIB target 保证。 |
| 9.3 | P1 | ✅ 已修复 | `cmake/yynetConfig.cmake.in:20-24`、`libyynet/CMakeLists.txt:123,213` | **`yynetConfig` 无条件 `find_dependency(OpenSSL)`**：未编译 OpenSSL 或消费机无 OpenSSL 开发包时，因继承父 `REQUIRED` 而直接配置失败；`find_package(Threads QUIET)` 找不到时仍无条件链 `Threads::Threads`（目标不存在配置报错）；静态 OpenSSL 所需的 `dl` 未链接。 |
| 9.4 | P1 | ✅ 已修复 | `scripts/pkg/yynetConfig.cmake:53-82,124-128` | **预编译包配置完全漏掉第三方库依赖与 PUBLIC 宏**：静态目标只链 Threads/socket，不含 OpenSSL/libssh2/zlib/dl，消费方链接 `libyynet.a` 必报大量 undefined reference；漏传 `YYNET_HAVE_OPENSSL`/`YYNET_HAVE_SSH`/`YYNET_USE_SELECT_FALLBACK` 等 PUBLIC 编译定义，导致头文件宏状态与预编译库 ABI 不一致；默认版本写死 `1.0.0`（项目为 `1.2.0`）。 |
| 9.5 | P2 | ✅ 已修复 | `libyynet/CMakeLists.txt:168-179`（`_yy_ssh_inc` 从未使用、`bug` 在 176 行判断条件） | **libssh2 include 探测逻辑错误**：176 行判断 `if(NOT _yy_ssh_inc AND ...)` 时 `_yy_ssh_inc` 必为空（168 行只设 `_yy_ssh_INCLUDE_DIR`），192 行只检查 `_yy_ssh_INCLUDE_DIR` 和只加入该目录，pkg-config 提供的路径被忽略。 |
| 9.6 | P2 | ✅ 已修复 | `libyynet/CMakeLists.txt:103` | **`CMAKE_CXX_EXTENSIONS ON` 写在 `add_library` 之后**：目标创建时已完成变量初始化，QNX 上设置不作用于已创建的 `yynet` 目标（应设 target 属性 `CXX_EXTENSIONS ON`）。 |
| 9.7 | P2 | ✅ 已修复 | `libyynet/CMakeLists.txt:115` | **`--gc-sections` 只加在 `INTERFACE` 链接选项**：仅传给下游消费方，且未排除 QNX/非 GNU ld 链接器，可能给不支持该参数的链接器带来兼容问题。 |
| 9.8 | P2 | ✅ 已修复 | `cmake/YyBuildInfo.cmake:162,193-213` | **版本生成每次构建触发重链**：`file(WRITE ...)` 无条件更新 mtime（不比较内容变化），自定义 target `ALL` 每次 `cmake --build` 都重编版本 TU 并重新打包/链接库和所有下游 demo/测试；不利于增量构建与可复现构建（`git status --porcelain` 未跟踪文件也会导致 `-dirty` 抖动）。 |
| 9.9 | P2 | ✅ 已修复 | `scripts/package.sh:84-90,94-134,145-149` | **打包脚本健壮性不足**（已修复：产物收集失败即报错、build-pkg 清理、分发 LICENSE、版本注入与校验；Windows 预编译包暂不支持，脚本头注释注明 TODO）：`find ... -exec cp {} ... \;` 无匹配文件时 `find` 仍返回 0，`\|\| { error; exit 1; }` 错误分支永不触发，构建产物缺失时静默打出空库包；不支持 Windows 预编译包；不清理 `build-pkg` 易混入旧配置；QNX 包复制了无实现的 `ssh.h`；未随包分发 `LICENSE`。 |
| 9.10 | P3 | ✅ 已修复 | `cmake/qnx-aarch64.toolchain.cmake:5-6` | 注释引用的 `scripts/build_qnx.sh` 在仓库中不存在（过期路径）。 |
| 9.11 | P1 | ✅ 已修复 | `libyynet/CMakeLists.txt:130-153` | **交叉编译 OpenSSL 探测污染目标编译路径**：`find_package(OpenSSL)` 在交叉编译时仍找到宿主机 OpenSSL（含 `/usr/include`），并通过 `PUBLIC` include/link 传给 `yynet` 目标，导致 MinGW 交叉编译时所有源文件 `#include /usr/include/...` 报 `bits/libc-header-start.h: No such file` 全库编译失败（2026-12-31 MinGW i686 实测复现）。交叉编译应禁止或显式隔离宿主 OpenSSL/libssh2 探测。 |
| 9.12 | P2 | ✅ 已修复 | `tools/.clang-format:38,117` | **clang-format 配置过期无法被新版解析**：存在重复键 `SpaceBeforeCpp11BracedList`（第 117 行），且 `EmptyLineBeforeAccessModifier: true` 使用布尔值而新版要求枚举字符串，clang-format 报错退出，`tools/format_all.py` 无法在本机直接运行。 |

---

## 10. 测试与文档

10.1/10.2/10.4/10.5/10.6 已修复，10.3 保持 `⬜ 待修复`（部分缓解）。（第一批邮件专项修复新增 `test_email.cpp`；第二批全量修复新增 `test_network_information.cpp`，并补齐 WebSocket 原始字节流对拍、SSH 默认拒绝、Ping 注入拒绝、SNTP 伪造包拒绝、Heartbeat/Log 并发与异常、Buffer/SocketAddress/UnixSocket 边界、事件循环无 init/并发 stop/queueInLoop/定时器边界等用例；README/design/使用说明已与当前实现同步。）

| # | 级别 | 位置 | 问题描述 |
|---|---|---|---|
| 10.1 | P1 | `catch_test/`（原有 18 个 `test_*.cpp`、30 个 `TEST_CASE`） | **邮件与网络监控零测试** ✅ 已修复：已新增 `catch_test/test_email.cpp`（5 用例）与 `catch_test/test_network_information.cpp`（113 断言，离线地址分类/目标解析/生命周期），全部通过。 |
| 10.2 | P1 | `catch_test/test_websocket.cpp`、`test_ssh.cpp` 等 | **测试只覆盖自洽 happy path** ✅ 已修复：WebSocket 新增原始字节流对拍测试（测试内独立帧编码器模拟第三方客户端：未掩码拒绝 1002、分片重组、64 位长度 MSB 校验、控制帧 >125、Close 大端回显、超限 1009）与假服务端 `Sec-WebSocket-Accept` 校验用例；SSH 补默认拒绝主机密钥/显式开启/stub 语义用例（可选环境变量端到端保留）。 |
| 10.3 | P2 | `catch_test/` 全局、`test_helpers.h:28-58` | **缺少异常/并发/背压测试与 SKIP 语义** ⬜ 待修复（部分缓解）：已补 Heartbeat 回调内 stop/析构与并发 start-stop、Log 4 线程竞争、事件循环回调异常/并发 stop、TCP RST/半关闭与高水位背压等用例；ASan/TSan/LSan 常规用例、固定端口冲突治理与 Catch2 SKIP 统计仍待做。 |
| 10.4 | P2 | `README.md:44-45,107-108,142,205-209,255-265,323`、`README.en.md` 对应处 | **README 测试说明严重过期** ✅ 已修复（目录树/自测章节/Android 推送路径/删除虚构 PASS 计数，中英文同步；不再写具体 PASS 数，以 ctest 实际输出为准）：仍写单一 `catch_test/test_yynet.cpp`、`third_party/catch/catch.hpp`、`test_yynet tcp udp ws`、Android 推送 `build-android-arm64/catch_test/test_yynet`（实际输出在 `bin/catch_test/test_*`）；PASS 数量（142/138/15）与实际 18 文件 30 用例不符。 |
| 10.5 | P2 | `docs/design.md:73-74,246,279-280,313-337,356-365`、`docs/使用说明.md:6,654-662` | **设计文档与使用说明命令/结构过期** ✅ 已修复（版本 1.2.0；selftest 相关全部改为 catch_test/ctest；安装导出与预编译包目标描述按当前 CMake 实现修正）：仍写 `tests/selftest.cpp`、`tests/yynet_selftest`、`third_party/`；文档写安装后支持 `YYNET_USE_SHARED` 和 `yynet::yynet_static`/`yynet_shared`，但安装版 `yynetConfig` 实际只导出 `yynet::yynet`（只有预编译包模板支持）；版本仍写 `1.0.0`（项目为 `1.2.0`）。 |
| 10.6 | P2 | `docs/design.md:149-163`、`docs/使用说明.md`、`README.md:31-40` | **新模块文档缺失** ✅ 已修复（smtp/imap/email/network_information/log/version 进入目录树、design 模块表与使用说明章节；README 增加 Known Issues 指引）：`smtp_client`、`imap_client`、`email_message`、`email_service`、`network_information`、`log`、`version` 未进入 README 目录树、design 模块职责表与使用说明章节（本次补充邮件相关说明）；SSH 默认不校验密钥等仅作使用提示未集中列为安全风险；无集中的 Known Issues / Roadmap 章节（本文档补齐 Known Issues）。 |

---

## 11. 建议新增的常用网络功能

按投入产出比排序：

### 第一梯队（基础设施级）
1. **通用非阻塞 TLS 层（`TlsStream`/`TlsSocket`）**：包装非阻塞 socket 接入 EventLoop，支持 SNI、CA/hostname 校验、ALPN。有了它才能统一支撑 HTTPS、`wss://`、MQTT over TLS 等（本次邮件模块先内置了独立的阻塞 TLS 收发与证书校验）。
2. **事件循环 `queueInLoop`/`runInLoop` 通用任务投递 + 跨线程安全 `TcpConnection::send`**：根治跨线程 send 数据竞争与裸指针回调 UAF 的地基。
3. **HTTP/1.1 客户端 + 轻量 HTTP 服务端**：用于 OTA 查询/下载、REST 云上报、本地配置页。建议协议解析使用成熟单头库（如 `llhttp`）或成熟封装，避免手写解析器踩边界坑；HTTPS 基于通用 TLS 层。
4. **异步 DNS 与完整解析能力**：非阻塞 DNS（线程池/getaddrinfo_a/c-ares 投递回 loop）、带 TTL 的缓存与容量上限、多 IP 回退与 Happy Eyeballs、A/AAAA/PTR/SRV/TXT/MX 查询。

### 第二梯队（常用网络诊断与局域网工具）
5. **Traceroute / MTR + Ping 统计**：复用 ICMP socket 递增 TTL 解析 ICMP Time Exceeded（11），输出逐跳 RTT；持续 Ping 统计 min/avg/max/mdev 与丢包率。
6. **带宽/吞吐与链路质量测试（iperf 风格）**：TCP 吞吐（Mbps）、UDP 吞吐/抖动/丢包率测量类与 demo，适合多网卡和车载以太网链路验收。
7. **mDNS（DNS-SD）与 SSDP/UPnP 发现**：基于已有 UDP 组播能力实现局域网 `.local` 解析、服务浏览与设备发现。
8. **STUN 客户端 + 批量端口连通性探测**：NAT 类型/公网映射探测用于远程穿透场景；非阻塞批量 TCP connect 快速检查端口存活。
9. **多网卡/链路可观测性增强**：修复 LPM `routeTo`（过滤 MAIN 表 + metric）；netlink `RTM_GETNEIGH` 读 ARP/邻居表；接口流量字节/速率统计；`TCP_INFO`（RTT/重传/拥塞窗口）；netlink `RTMGRP_LINK`/`RTMGRP_IPV4_IFADDR` 链路事件订阅，让 `NetworkInformation` 从纯轮询升级为事件驱动。

### 第三梯队（按业务场景选做）
- **代理客户端**：SOCKS5 与 HTTP CONNECT（让 TCP/HTTP/SSH 走代理，受限网络常用）。
- **IPv6 与 UDS 补齐**：Ping6（ICMPv6 伪首部校验和）、IPv6 组播（`IPV6_ADD_MEMBERSHIP`/`IPV6_MULTICAST_IF`/scope id）、SNTP IPv6、Unix Socket 抽象命名空间与 `SO_PEERCRED`。
- **MQTT 客户端**：有 TCP+TLS 地基后实现 MQTT 3.1.1（QoS0/1），适合车云/IoT。
- **可靠 UDP（类 KCP ARQ）或 RTP/RTCP**：仅在弱网高丢包传输或音视频流场景下按需引入。

---

## 12. 跨平台实机验证补充记录（2026-12-31）

利用局域网 Win10 设备（`10.75.50.208`，SSH 密钥认证）与 USB/局域网连接的 Android 16 设备（arm64-v8a）完成此前跳过/无法本机执行的验证，并新发现并修复以下缺陷：

| 来源 | 级别 | 位置 | 问题与修复 |
|---|---|---|---|
| Win10 实测（ASan 定位） | P1 | `ssh.cpp` `supportedAuthMethods` | **double free（新发现）**：错误调用 `libssh2_free` 释放了 `libssh2_userauth_list` 返回的会话内部缓冲（归 session 所有），`disconnect()` 释放 session 时再次释放。已删除该释放，端到端 ASan 复跑干净。 |
| Win10 实测 | P1 | `select_loop.cpp` | **Windows 下 SelectLoop 完全不派发事件（新发现）**：① `maxFd` 只在 POSIX 分支更新，Windows 下恒为 -1 导致 `run()` 永远走"无 fd 可等"分支，`select` 从未被调用；② 唤醒通道错误套用 POSIX `fd < FD_SETSIZE` 数值检查（Windows socket 句柄值常 >64）。已改为按集合容量判断并引入 `waitable` 标志。 |
| Win10 实测 | P1 | `select_loop.cpp` | **WSAPoll 二次分类导致读事件被覆盖（新发现）**：WSAPoll 对已连接 TCP socket 恒报 `POLLWRNORM`（MSKB 263957），覆盖 select 的可读事件。Windows 分支改为直接使用 select 位映射。 |
| Win10 实测 | P1 | `socket_address.cpp` `resolve` | **未初始化 Winsock（新发现）**：调用方未创建任何 `Socket` 对象时进程尚未 `WSAStartup`，静态 `resolve` 的 `getaddrinfo` 失败。已加按需初始化（`ensureWinsock()`）。 |
| MinGW x64 全量交叉编译 | — | `ssh.h` / `log.cpp` / `ping.cpp` / `iface_info.cpp` / `test_*` | **4 处 Windows 编译阻塞（新发现）**：① `SshExecResult::stdout/stderr` 成员名与 MinGW/UCRT `stdio.h` 的宏冲突 → **BREAKING：重命名为 `stdOut` / `stdErr`**；② `log.cpp` 的 pthread 辅助函数在 Windows 下编译 → 加 `#if !defined(_WIN32)`；③ MinGW 下 `icmpapi.h` 需先于其包含 `ipexport.h`（定义 `IPAddr`）→ 调整 include 顺序；④ `IfaceInfo::listFromNetlink` 实现在 `_WIN32` 下被编译但头文件未声明 → 补 `#if !defined(_WIN32)` 守卫。 |
| Win10 测试假服务器 | — | `catch_test/test_email.cpp` | **假服务器非阻塞 socket 继承（测试问题）**：Windows 上 `accept` 返回的 socket 继承监听 socket 的非阻塞模式（Linux 不继承），服务端 `recv` 立即返回 `WSAEWOULDBLOCK` 被误判为对端关闭并提前断连（客户端收到 10053）。已在 accept 后恢复阻塞模式。 |

**实机验证矩阵（全部通过）**：

- **Linux（本机）**：全量构建零警告，`ctest` **20/20 通过**（修复 SSH double free、SelectLoop 改动后复跑仍 20/20）。
- **Win10 x64（MinGW 静态链接，SSH 远控执行）**：**20 个测试二进制全部退出码 0**（含 `test_ping` 真实走 Windows `IcmpSendEcho` 分支验证 6.2 缓冲修复；`test_iface_info` 验证 Windows 网卡枚举）。说明：loop 层 `POLLHUP` 语义断言在 Windows 按平台跳过（select/poll 不消费数据无法区分 EOF，EOF 由 TCP 层 `recv==0` 处理，`test_tcp` 已验证）；`listFromNetlink` 在 Windows 不声明、跳过 stub 断言；`UnixSocket` 在 Windows 覆盖已存在普通文件属设计行为（Windows AF_UNIX 要求路径不存在）。
- **Android 16（arm64-v8a，adb 推送 `/data/local/tmp` 运行）**：**20 个测试二进制全部退出码 0**（未配置 `YYNET_HAVE_OPENSSL`/SSH，对应模块走无 OpenSSL/Stub 路径）。
- **SshClient 对 Win10 sshd 端到端（Linux 主机 + libssh2 + ASan）**：默认拒绝未校验主机密钥、`setAcceptUnknownHostKey`、认证方式枚举、`authPublicKey`(ed25519)、stdout/stderr 捕获、退出码透传（`exit 3` → `exitCode=3, ok=false`）、`execAsync` 全过。注：Win10 sshd 默认 shell 为 PowerShell，`cmd /c` 的退出码由 PowerShell 吞掉属远端 shell 行为，非客户端缺陷。

仍未覆盖：QNX 实机（按用户要求跳过）、iOS/macOS、ASan/TSan 常态化测试矩阵（10.3）。
