/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   ICMP Echo（Ping）客户端实现
 * @file    ping.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/ping.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "yynet/compat.h"

#if defined(_WIN32)
// IcmpCreateFile / IcmpSendEcho 声明在 IPExport.h + IcmpAPI.h。
// MSVC 的 SDK 文件名首字母大写，MinGW 只提供小写版本（Linux 交叉编译
// 时文件系统大小写敏感，必须按小写包含）。
#if defined(__MINGW32__)
// MinGW：ipexport.h 定义 IPAddr/PIP_OPTION_INFORMATION，必须先于 icmpapi.h
#include <icmpapi.h>
#include <ipexport.h>
#else
#include <IPExport.h>
#include <IcmpAPI.h>
#endif
#include <iphlpapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#if defined(_MSC_VER)
#pragma comment(lib, "iphlpapi.lib")
#endif

// 老 SDK 里叫 IP_ECMP_ECHO_REPLY，新 SDK 改名 ICMP_ECHO_REPLY
#if !defined(IP_ECMP_ECHO_REPLY)
typedef ICMP_ECHO_REPLY IP_ECMP_ECHO_REPLY;
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace yynet {
#if defined(_WIN32)
/************************************************************************
 * @brief   把 Windows ICMP 状态码翻译成可读文本
 * @param   err GetLastError() 返回的状态码
 * @return  可读的错误描述
 * **********************************************************************
 * @remarks
 * IcmpSendEcho 失败时 GetLastError() 返回 IP_STATUS_* 系列状态码。
 ************************************************************************/
const char *icmpErrorText(DWORD err) {
  switch (err) {
  case IP_SUCCESS:
    return "success";
  case IP_DEST_NET_UNREACHABLE:
    return "destination network unreachable";
  case IP_DEST_HOST_UNREACHABLE:
    return "destination host unreachable";
  case IP_DEST_PROT_UNREACHABLE:
    return "destination protocol unreachable";
  case IP_DEST_PORT_UNREACHABLE:
    return "destination port unreachable";
  case IP_REQ_TIMED_OUT:
    return "request timed out";
  case IP_BAD_ROUTE:
    return "bad route (no route to destination)";
  case IP_TTL_EXPIRED_TRANSIT:
    return "ttl expired in transit";
  case IP_BAD_DESTINATION:
    return "bad destination";
  default:
    return "unknown icmp error";
  }
}
#endif

// ---- RFC 1071 checksum ----

uint16_t Ping::checksum_(const void *data, size_t len) {
  const uint16_t *p = reinterpret_cast<const uint16_t *>(data);
  uint32_t sum = 0;
  while (len > 1) {
    sum += *p++;
    len -= 2;
  }
  if (len == 1) {
    sum += *reinterpret_cast<const uint8_t *>(p);
  }
  sum = (sum >> 16) + (sum & 0xFFFF);
  sum += (sum >> 16);
  return static_cast<uint16_t>(~sum);
}

/************************************************************************
 * @brief   校验 ping 目标是否为安全的合法 IP/主机名（6.1）
 * @param   target 用户传入的目标字符串
 * @return  true 表示可以安全传给系统 ping / socket 层
 * **********************************************************************
 * @remarks
 * 仅允许字母数字与 '.' '-' ':' '%'（IPv6 与 zone-id）；
 * 首字符必须是字母或数字（防止 "-f" 等选项注入与 "$(" / ";" /
 * "`" / "|" 等 shell 元字符注入）。
 ************************************************************************/
static bool isValidPingTarget(const std::string &target) {
  if (target.empty() || target.size() > 253) {
    return false;
  }
  auto isAlnum = [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
  };
  if (!isAlnum(target[0])) {
    return false;
  }
  for (char c : target) {
    if (isAlnum(c) || c == '.' || c == '-' || c == ':' || c == '%') {
      continue;
    }
    return false;
  }
  return true;
}

// ---- 构造 / init ----

Ping::Ping(Mode mode) : mode_(mode) {
  std::random_device rd;
  std::uniform_int_distribution<uint16_t> dist;
  ident_ = dist(rd);
}

Ping::~Ping() {
  stopContinuous();
  // 5.1：等待 pingOnceAsync 在途线程完成（其先递减计数再调用回调），
  // 避免 detached 线程访问已析构对象
  {
    std::unique_lock<std::mutex> lk(asyncMu_);
    asyncCv_.wait(lk, [this]() { return asyncInFlight_ == 0; });
  }
  if (fd_ != Socket::kInvalidFd) {
#if defined(_WIN32)
    ::closesocket(fd_);
#else
    ::close(fd_);
#endif
    fd_ = Socket::kInvalidFd;
  }
}

bool Ping::init() {
  // 6.4：重复 init() 先关闭旧 fd，避免 socket 泄漏
  if (fd_ != Socket::kInvalidFd) {
#if defined(_WIN32)
    ::closesocket(fd_);
#else
    ::close(fd_);
#endif
    fd_ = Socket::kInvalidFd;
  }
  inited_ = true;
  // TODO: 目前不支持 IPv6（ICMPv6 需要伪首部校验和与 IPV6_CHECKSUM），
  // IPv6 目标会因 AF_INET 解析失败而返回错误。
#if defined(_WIN32)
  fd_ = Socket::kInvalidFd;
  icmpApi_ = false;
  if (mode_ == Mode::Subprocess) {
    return true;
  }
  // Windows 走系统 ICMP API（IcmpSendEcho），普通用户即可用，不需要特权
  HANDLE h = ::IcmpCreateFile();
  if (h != INVALID_HANDLE_VALUE) {
    ::IcmpCloseHandle(h);
    icmpApi_ = true;
    // Windows 没有 SOCK_DGRAM + IPPROTO_ICMP，Dgram 退化为系统 ping
    if (mode_ == Mode::Dgram) {
      mode_ = Mode::Subprocess;
    }
    return true;
  }
  // 系统 ICMP 通道不可用，退化为系统 ping 子进程
  mode_ = Mode::Subprocess;
  return true;
#else
  fd_ = Socket::kInvalidFd;
  if (mode_ == Mode::Subprocess) {
    return true;
  }
  if (mode_ == Mode::Auto || mode_ == Mode::Raw) {
    if (tryInitRaw_()) {
      return true;
    }
  }
  if (mode_ == Mode::Auto || mode_ == Mode::Dgram) {
    if (tryInitDgram_()) {
      return true;
    }
  }
  // 退化到 subprocess
  mode_ = Mode::Subprocess;
  return true;
#endif
}

bool Ping::tryInitRaw_() {
#if defined(_WIN32)
  // Windows 不构造 RAW ICMP socket
  return false;
#else
  fd_ = ::socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
  if (fd_ < 0) {
    fd_ = Socket::kInvalidFd;
    return false;
  }
  // 超时
  struct timeval tv{2, 0};
  ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  // 非阻塞
  int flags = ::fcntl(fd_, F_GETFL, 0);
  ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
  return true;
#endif
}

bool Ping::tryInitDgram_() {
#if defined(_WIN32)
  // Windows 没有 SOCK_DGRAM + IPPROTO_ICMP
  return false;
#else
  fd_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
  if (fd_ < 0) {
    fd_ = Socket::kInvalidFd;
    return false;
  }
  struct timeval tv{2, 0};
  ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  int flags = ::fcntl(fd_, F_GETFL, 0);
  ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
  return true;
#endif
}

// ---- 单次 ping ----

Ping::Result Ping::pingOnce(const std::string &target, int timeoutMs) {
#if defined(_WIN32)
  // Windows 上 fd_ 恒为无效，用 inited_ 判断是否需要初始化
  if (!inited_) {
    init();
  }

  if (mode_ == Mode::Subprocess || !icmpApi_) {
    return pingOnceSubprocess_(target, timeoutMs);
  }

  Result r = pingOnceRaw_(target, timeoutMs);

  // Auto 模式下系统 ICMP 通道失败（如目标是回环地址，IcmpSendEcho 无法
  // 把 echo 请求路由到 127.0.0.1），退化到系统 ping 子进程
  if (!r.ok && mode_ == Mode::Auto) {
    Result s = pingOnceSubprocess_(target, timeoutMs);
    if (s.ok) {
      return s;
    }
  }

  return r;
#else
  if (fd_ == Socket::kInvalidFd && mode_ != Mode::Subprocess) {
    init();
  }

  if (mode_ == Mode::Subprocess || fd_ == Socket::kInvalidFd) {
    return pingOnceSubprocess_(target, timeoutMs);
  }

  Result r = pingOnceRaw_(target, timeoutMs);

  // Auto 模式下 raw/dgram 收不到回包（无权限 / 内核限制），退化到系统 ping
  if (!r.ok && mode_ == Mode::Auto) {
    r = pingOnceSubprocess_(target, timeoutMs);
  }

  return r;
#endif
}

Ping::Result Ping::pingOnceRaw_(const std::string &target, int timeoutMs) {
  Result r;
  r.target = target;
  r.seq = ++nextSeq_;
  r.ident = ident_;

  // 解析目标
  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = 0;
  if (inet_pton(AF_INET, target.c_str(), &dst.sin_addr) != 1) {
    // getaddrinfo
    addrinfo hints{};
    hints.ai_family = AF_INET;
    addrinfo *ai = nullptr;
    if (::getaddrinfo(target.c_str(), nullptr, &hints, &ai) != 0 || !ai) {
      r.err = "dns failed";
      return r;
    }
    std::memcpy(&dst, ai->ai_addr, sizeof(dst));
    ::freeaddrinfo(ai);
  }

#if defined(_WIN32)
  // ---- Windows：系统 ICMP API ----
  HANDLE h = ::IcmpCreateFile();
  if (h == INVALID_HANDLE_VALUE) {
    r.err = "IcmpCreateFile failed";
    return r;
  }

  // 负载里带上 seq，便于对端/回包校验
  char sendBuf[16] = {};
  uint16_t seq = static_cast<uint16_t>(r.seq);
  std::memcpy(sendBuf, &seq, sizeof(seq));

  // 6.2：接收缓冲必须容纳 ICMP_ECHO_REPLY 结构 + 请求载荷 + 回包 IP 头
  // （最大 60B，含选项）+ ICMP 封装头（8B），并额外预留余量，否则
  // IcmpSendEcho 会返回 ERROR_INSUFFICIENT_BUFFER 导致恒失败。
  const DWORD replyBufSize = static_cast<DWORD>(sizeof(IP_ECMP_ECHO_REPLY)) +
                             static_cast<DWORD>(sizeof(sendBuf)) + 60 + 8 + 256;
  std::vector<uint8_t> replyBuf(replyBufSize, 0);
  IP_ECMP_ECHO_REPLY *reply =
      reinterpret_cast<IP_ECMP_ECHO_REPLY *>(replyBuf.data());
  DWORD ret = ::IcmpSendEcho(h, dst.sin_addr.s_addr, sendBuf,
                             static_cast<WORD>(sizeof(sendBuf)), nullptr, reply,
                             replyBufSize, static_cast<DWORD>(timeoutMs));
  if (ret == 0) {
    DWORD err = ::GetLastError();
    ::IcmpCloseHandle(h);
    r.err = std::string("icmp failed: ") + icmpErrorText(err) + " (" +
            std::to_string(err) + ")";
    return r;
  }
  ::IcmpCloseHandle(h);

  r.ok = true;
  r.rttMs = static_cast<int>(reply->RoundTripTime);
  r.ttl = static_cast<int>(reply->Options.Ttl);
  return r;
#else
  // ---- POSIX：RAW / DGRAM ICMP socket ----
  // 6.3：同一实例内串行化 socket 与序号，避免多线程/异步并发调用
  // 互相消费回包误判丢包（不同实例各自持有独立 socket 与 ident）。
  std::lock_guard<std::mutex> lock(sockMu_);

  // 构造 echo request
  IcmpEcho req{};
  req.type = 8;
  req.code = 0;
  req.ident = htons(ident_);
  req.seq = htons(static_cast<uint16_t>(r.seq));
  auto nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
                   .count();
  req.timestamp = nowNs;
  req.checksum = 0;
  req.checksum = htons(checksum_(&req, sizeof(req)));

  auto start = std::chrono::steady_clock::now();
  ssize_t n = ::sendto(fd_, &req, sizeof(req), 0,
                       reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
  if (n < 0) {
    r.err = "send failed: " + std::string(strerror(errno));
    return r;
  }

  // 收包
  uint8_t rbuf[1024];
  auto deadline = start + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline) {
    sockaddr_in from{};
    socklen_t fromLen = sizeof(from);
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd_, &rfds);
    auto remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        deadline - std::chrono::steady_clock::now())
                        .count();
    struct timeval tv{
        0, static_cast<suseconds_t>(remainMs > 0 ? remainMs * 1000 : 1000)};
    int sel = ::select(fd_ + 1, &rfds, nullptr, nullptr, &tv);
    if (sel <= 0) {
      r.err = "timeout";
      return r;
    }

    n = ::recvfrom(fd_, rbuf, sizeof(rbuf), 0,
                   reinterpret_cast<sockaddr *>(&from), &fromLen);
    if (n < 0) {
      continue;
    }
    if (fromLen < sizeof(from)) {
      continue;
    }
    // 6.3：echo reply 必须来自请求目标，拒绝其它主机的 ICMP 包
    if (from.sin_addr.s_addr != dst.sin_addr.s_addr) {
      continue;
    }

    // 6.3：RAW 模式按 IP 头 ihl*4 计算头长（带 IP 选项时不按固定
    // 20 字节跳过，避免 ICMP 报文错位）
    size_t ipHdrLen = 0;
    if (mode_ == Mode::Raw) {
      if (n < 1) {
        continue;
      }
      ipHdrLen = static_cast<size_t>(rbuf[0] & 0x0F) * 4;
      if (ipHdrLen < 20 ||
          n < static_cast<ssize_t>(ipHdrLen + sizeof(IcmpEcho))) {
        continue;
      }
    } else {
      // DGRAM ICMP（Linux ping socket）：内核按 socket ident 过滤投递，
      // 回包中的 ident 字段为内核分配值，因此按 seq 匹配即可。
      if (n < static_cast<ssize_t>(sizeof(IcmpEcho))) {
        continue;
      }
    }

    const uint8_t *icmp = rbuf + ipHdrLen;
    auto *reply = reinterpret_cast<const IcmpEcho *>(icmp);
    if (reply->type != 0) {
      continue; // 0 = echo reply
    }
    if (mode_ != Mode::Dgram && ntohs(reply->ident) != ident_) {
      continue;
    }
    if (ntohs(reply->seq) != static_cast<uint16_t>(r.seq)) {
      continue;
    }

    auto end = std::chrono::steady_clock::now();
    r.ok = true;
    r.rttMs = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
            .count());

    // TTL：RAW 模式下从 IP header 取
    if (mode_ == Mode::Raw && n >= static_cast<ssize_t>(ipHdrLen + 9)) {
      r.ttl = rbuf[8];
    }
    return r;
  }

  r.err = "timeout";
  return r;
#endif
}

Ping::Result Ping::pingOnceSubprocess_(const std::string &target,
                                       int timeoutMs) {
  Result r;
  r.target = target;
  r.seq = ++nextSeq_;
  r.ident = ident_;

  // 6.1：先严格校验目标，拒绝任何包含 shell 元字符或以 '-' 开头的
  // 字符串，杜绝命令注入与选项注入。
  if (!isValidPingTarget(target)) {
    r.err = "invalid target";
    return r;
  }

  // 调系统 ping
#if defined(_WIN32)
  // Windows：-n 1 只发一次，-w 是超时毫秒数
  // （目标已通过 isValidPingTarget 校验，不含 shell 元字符）
  std::string cmd =
      "ping -n 1 -w " + std::to_string(timeoutMs) + " " + target + " 2>&1";
  // MSVC 的 C++ 模式下不提供 POSIX 名字，只有 _popen / _pclose
  FILE *pipe = ::_popen(cmd.c_str(), "r");
  if (!pipe) {
    r.err = "popen failed";
    return r;
  }

  std::string output;
  char buf[256];
  while (fgets(buf, sizeof(buf), pipe)) {
    output += buf;
  }
  int st = ::_pclose(pipe);
  int exitCode = (st == 0) ? 0 : 1;
#else
  // POSIX：fork + execvp 数组传参，完全不经过 shell（6.1）；
  // 并带整体超时，超时 kill+SIGKILL 强杀并 waitpid 回收，
  // 不会出现 popen/pclose 永久阻塞。
  const int secs = (timeoutMs + 999) / 1000 > 0 ? (timeoutMs + 999) / 1000 : 1;

  int outPipe[2];
  if (::pipe(outPipe) != 0) {
    r.err = "pipe failed";
    return r;
  }
  pid_t pid = ::fork();
  if (pid < 0) {
    ::close(outPipe[0]);
    ::close(outPipe[1]);
    r.err = "fork failed";
    return r;
  }
  if (pid == 0) {
    // 子进程：stdout/stderr 汇入管道（等价 2>&1），execvp 数组传参
    ::close(outPipe[0]);
    ::dup2(outPipe[1], STDOUT_FILENO);
    ::dup2(outPipe[1], STDERR_FILENO);
    ::close(outPipe[1]);
    char secsBuf[16];
    std::snprintf(secsBuf, sizeof(secsBuf), "%d", secs);
    char *argv[] = {const_cast<char *>("ping"),
                    const_cast<char *>("-c"),
                    const_cast<char *>("1"),
                    const_cast<char *>("-W"),
                    secsBuf,
                    const_cast<char *>(target.c_str()),
                    nullptr};
    ::execvp("ping", argv);
    _exit(127);
  }

  ::close(outPipe[1]);
  std::string output;
  bool timedOut = false;
  {
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 2000);
    char buf[256];
    for (;;) {
      auto remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                          deadline - std::chrono::steady_clock::now())
                          .count();
      if (remainMs <= 0) {
        timedOut = true;
        break;
      }
      fd_set rfds;
      FD_ZERO(&rfds);
      FD_SET(outPipe[0], &rfds);
      struct timeval tv{0, static_cast<suseconds_t>(remainMs * 1000)};
      int sel = ::select(outPipe[0] + 1, &rfds, nullptr, nullptr, &tv);
      if (sel < 0) {
        if (errno == EINTR) {
          continue;
        }
        break;
      }
      if (sel == 0) {
        timedOut = true;
        break;
      }
      ssize_t n = ::read(outPipe[0], buf, sizeof(buf));
      if (n == 0) {
        break; // EOF：子进程输出结束
      }
      if (n < 0) {
        if (errno == EINTR) {
          continue;
        }
        break;
      }
      output.append(buf, static_cast<size_t>(n));
    }
  }

  int st = 0;
  if (timedOut) {
    // 6.1：超时强杀
    ::kill(pid, SIGKILL);
  }
  while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {
  }
  ::close(outPipe[0]);

  if (timedOut) {
    r.err = "ping subprocess timeout";
    return r;
  }
  int exitCode = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
#endif

  if (exitCode == 0) {
    r.ok = true;
    // 从输出里抠 rtt。系统 ping 的输出格式随语言而变，且 Windows 下
    // 小于 1ms 时会打印成 "time<1ms"（没有等号），因此：
    //   1) 先按 "time=" / "time<" / "时间=" / "时间<" 精确匹配；
    //   2) 匹配不到时，退化为"找第一处 Nms"，从 ms 往前回扫数字。
    static const char *kKeys[] = {"time=", "time<", "时间=", "时间<"};
    for (const char *key : kKeys) {
      auto pos = output.find(key);
      if (pos == std::string::npos) {
        continue;
      }
      pos += std::strlen(key);
      char *end = nullptr;
      double ms = std::strtod(output.c_str() + pos, &end);
      if (end != output.c_str() + pos) {
        r.rttMs = static_cast<int>(ms);
        break;
      }
    }
    if (r.rttMs < 0) {
      auto pos = output.find("ms");
      if (pos != std::string::npos) {
        // 从 "ms" 往前回扫数字（含小数点）
        size_t end = pos;
        size_t beg = end;
        while (beg > 0) {
          char c = output[beg - 1];
          if ((c >= '0' && c <= '9') || c == '.') {
            --beg;
            continue;
          }
          break;
        }
        if (beg < end) {
          char *endp = nullptr;
          double ms = std::strtod(output.c_str() + beg, &endp);
          if (endp != output.c_str() + beg) {
            r.rttMs = static_cast<int>(ms);
          }
        }
      }
    }
  } else {
    r.err = output;
    if (r.err.size() > 100) {
      r.err.resize(100);
    }
  }
  return r;
}

// ---- 单次异步 ping ----

void Ping::pingOnceAsync(const std::string &target, Callback cb,
                         int timeoutMs) {
#if defined(_WIN32)
  if (!inited_) {
    init();
  }
#else
  if (fd_ == Socket::kInvalidFd && mode_ != Mode::Subprocess) {
    init();
  }
#endif
  {
    std::lock_guard<std::mutex> lk(asyncMu_);
    ++asyncInFlight_;
  }
  std::thread([this, target, cb = std::move(cb), timeoutMs]() {
    Result r = pingOnce(target, timeoutMs);
    // 先递减计数并唤醒析构等待者，之后不再触碰成员；回调内 delete this 安全
    {
      std::lock_guard<std::mutex> lk(asyncMu_);
      --asyncInFlight_;
      asyncCv_.notify_all();
    }
    if (cb) {
      cb(r);
    }
  }).detach();
}

// ---- 连续 ping ----

void Ping::startContinuous(const std::string &target, int intervalMs, int count,
                           int timeoutMs) {
  stopContinuous();
#if defined(_WIN32)
  if (!inited_) {
    init();
  }
#else
  if (fd_ == Socket::kInvalidFd) {
    init();
  }
#endif

  running_.store(true);
  workThread_ = std::thread([this, target, intervalMs, count, timeoutMs]() {
    int sent = 0;
    while (running_.load() && (count < 0 || sent < count)) {
      Result r = pingOnce(target, timeoutMs);
      sent++;
      if (cb_) {
        cb_(r);
      }
      if (count > 0 && sent >= count) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs));
    }
    running_.store(false);
  });
}

void Ping::stopContinuous() {
  running_.store(false);
  if (workThread_.joinable()) {
    workThread_.join();
  }
}

} // namespace yynet
