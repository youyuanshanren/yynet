/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   NTP 时间戳：整数 32-bit 秒 + 小数 32-bit 秒
 * @file    sntp.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/sntp.h"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include <sys/time.h>

#include "yynet/compat.h"
#include "yynet/socket.h"

namespace yynet {

namespace {

// NTP 时间戳：整数 32-bit 秒 + 小数 32-bit 秒
YYNET_PACK_BEGIN
struct NtpTimestamp {
  uint32_t sec;
  uint32_t frac;
};

// NTP 报文（简化版）—— RFC 5905
struct NtpPacket {
  uint8_t li_version_mode; // 2-bit LI | 3-bit VN | 3-bit Mode (client=3,
                           // server=4)
  uint8_t stratum;
  uint8_t poll;
  uint8_t precision;
  uint32_t root_delay;
  uint32_t root_dispersion;
  uint32_t reference_id;
  NtpTimestamp reference;
  NtpTimestamp originate;
  NtpTimestamp receive;
  NtpTimestamp transmit;
};
YYNET_PACK_END

constexpr uint64_t kNtpEpochOffsetMs =
    2208988800ULL * 1000ULL; // 1900-01-01 -> 1970-01-01

// 把 steady_clock 毫秒转 NTP 时间戳
NtpTimestamp toNtp(int64_t epochMsSince1900) {
  uint64_t ms = static_cast<uint64_t>(epochMsSince1900);
  uint32_t sec = static_cast<uint32_t>(ms / 1000);
  uint32_t frac = static_cast<uint32_t>((ms % 1000) * 0x100000000ULL / 1000);
  NtpTimestamp ts;
  ts.sec = htonl(sec);
  ts.frac = htonl(frac);
  return ts;
}

int64_t fromNtpMs(uint32_t secNet, uint32_t fracNet) {
  uint32_t sec = ntohl(secNet);
  uint32_t frac = ntohl(fracNet);
  uint64_t ms =
      (uint64_t(sec) * 1000) + (uint64_t(frac) * 1000 / 0x100000000ULL);
  return static_cast<int64_t>(ms);
}

// steady_clock -> Unix epoch ms
int64_t nowEpochMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

} // namespace

std::vector<std::string> SntpClient::defaultServers() {
  // 国内常用 NTP 服务器列表，按优先级排列：
  //   1) 阿里云主节点  + 备用节点
  //   2) 腾讯云主节点  + 备用节点
  //   3) 国家授时中心 + pool 池
  //   4) 高校镜像站（教育网延迟极低）
  //   5) 苹果 / Windows / Google 作海外兜底
  // 所有域名常量定义在 sntp.h 的 SntpClient::NtpServer 中。
  using NS = NtpServer;
  return {
      // 阿里云
      NS::kAliyunMain,
      NS::kAliyunTime1,
      NS::kAliyunTime2,
      // 腾讯云
      NS::kTencentPub,
      NS::kTencent1,
      NS::kTencent2,
      // 国家授时中心
      NS::kNtsc,
      NS::kPoolCn,
      // 高校镜像站（教育网环境下优先命中、延迟低）
      NS::kTsinghua,
      NS::kPku,
      NS::kSjtu,
      NS::kUstc,
      NS::kWhu,
      NS::kFudan,
      NS::kNju,
      NS::kHit,
      // 海外兜底
      NS::kWindows,
      NS::kApple,
      NS::kGoogle,
  };
}

SntpClient::Result SntpClient::query(int timeoutMs) {
  if (servers_.empty()) {
    servers_ = defaultServers();
  }
  // 行为说明（6.7）：按列表顺序依次尝试，返回第一个成功的服务器结果；
  // 全部失败时返回带 "all servers failed" 的 Result。
  for (auto &s : servers_) {
    auto r = query(s, timeoutMs);
    if (r.ok) {
      return r;
    }
  }
  Result fail;
  fail.err = "all servers failed";
  return fail;
}

SntpClient::Result SntpClient::query(const std::string &server, int timeoutMs) {
  return queryAt(server, 123, timeoutMs);
}

SntpClient::Result SntpClient::queryAt(const std::string &server, uint16_t port,
                                       int timeoutMs) {
  Result r;
  r.server = server;

  // DNS（固定走 NTP/UDP，端口由 port 指定，默认 123）
  char portStr[8];
  std::snprintf(portStr, sizeof(portStr), "%u", static_cast<unsigned>(port));
  addrinfo hints{};
  hints.ai_family = AF_INET;
  addrinfo *ai = nullptr;
  if (::getaddrinfo(server.c_str(), portStr, &hints, &ai) != 0 || !ai) {
    r.err = "dns failed";
    return r;
  }
  sockaddr_in serverAddr{};
  std::memcpy(&serverAddr, ai->ai_addr,
              sizeof(serverAddr) < ai->ai_addrlen ? sizeof(serverAddr)
                                                  : ai->ai_addrlen);
  ::freeaddrinfo(ai);

  Socket sock(AF_INET, SOCK_DGRAM, 0);
  if (!sock.isValid()) {
    r.err = "socket";
    return r;
  }
  // 注意：Windows 上 fd 是 SOCKET（无符号指针宽），不能截断成 int
  Socket::FdType fd = sock.fd();
#if defined(_WIN32)
  // Windows 的 SO_RCVTIMEO 取 DWORD 毫秒数（不是 timeval）
  DWORD tvMs = static_cast<DWORD>(timeoutMs);
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char *>(&tvMs), sizeof(tvMs));
#else
  struct timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

  // 6.7：RTT 用 steady_clock 测量，不受系统时间被调整的影响；
  // offset 用 system_clock（Unix epoch）与服务器 t2/t3 配对计算。
  auto t1s = std::chrono::steady_clock::now();
  int64_t t1_epochMs = nowEpochMs();

  NtpPacket pkt{};
  uint8_t ntpVersion = 3;
  uint8_t ntpMode = 3; // client
  pkt.li_version_mode = ((ntpVersion << 3) | ntpMode);
  pkt.transmit = toNtp(t1_epochMs + kNtpEpochOffsetMs);
  // 6.5：记录本包发送时间戳，回包的 originate 必须与之相等
  const NtpTimestamp sentTransmit = pkt.transmit;

  if (::sendto(fd, reinterpret_cast<const char *>(&pkt),
               static_cast<int>(sizeof(pkt)), 0,
               reinterpret_cast<sockaddr *>(&serverAddr),
               sizeof(serverAddr)) < 0) {
    r.err = "send";
    return r;
  }

  char buf[256];
  sockaddr_in from{};
  socklen_t fromLen = sizeof(from);
  ssize_t n = ::recvfrom(fd, buf, sizeof(buf), 0,
                         reinterpret_cast<sockaddr *>(&from), &fromLen);
  auto t4s = std::chrono::steady_clock::now();
  int64_t t4_epochMs = nowEpochMs();

  if (n < static_cast<ssize_t>(sizeof(pkt))) {
    r.err = "recv/timeout";
    return r;
  }

  // 6.5：回包必须来自请求的服务器地址与端口
  if (fromLen < sizeof(from) ||
      from.sin_addr.s_addr != serverAddr.sin_addr.s_addr ||
      ntohs(from.sin_port) != port) {
    r.err = "reply from unexpected source";
    return r;
  }

  auto *reply = reinterpret_cast<const NtpPacket *>(buf);

  // 6.5：originate timestamp 必须等于本包发送时间戳，拒绝伪造/重放包
  if (std::memcmp(&reply->originate, &sentTransmit, sizeof(NtpTimestamp)) !=
      0) {
    r.err = "originate timestamp mismatch";
    return r;
  }

  uint8_t vn = (reply->li_version_mode >> 3) & 0x07;
  uint8_t mode = reply->li_version_mode & 0x07;
  uint8_t li = (reply->li_version_mode >> 6) & 0x03;

  // 6.6：协议状态字段校验
  if (li == 3) {
    // LI=3：服务器时钟未同步（告警位）
    r.err = "leap indicator 3 (server clock not synchronized)";
    return r;
  }
  if (reply->stratum == 0) {
    // Stratum=0：Kiss-o'-Death（服务器拒绝服务）
    r.err = "kiss-o'-death (stratum 0)";
    return r;
  }
  if (reply->stratum >= 16) {
    r.err = "stratum >= 16 (not synchronized)";
    return r;
  }
  if (mode != 4) {
    // 单播客户端查询只接受 server（mode 4）应答
    r.err = "bad mode";
    return r;
  }

  r.ok = true;
  r.version = vn;
  r.stratum = reply->stratum;
  r.leap = li; // 校验后只可能是 0/1/2

  int64_t t2_epochMs = fromNtpMs(reply->receive.sec, reply->receive.frac) -
                       static_cast<int64_t>(kNtpEpochOffsetMs);
  int64_t t3_epochMs = fromNtpMs(reply->transmit.sec, reply->transmit.frac) -
                       static_cast<int64_t>(kNtpEpochOffsetMs);

  // RFC 4330：
  //   offset = ((t2 - t1) + (t3 - t4)) / 2
  // 6.7：t1/t4 与 t2/t3 均为 Unix epoch 配对；RTT 单独用 steady_clock：
  //   rtt = t4_steady - t1_steady（系统时间被调整时 RTT 仍真实）
  r.offsetMs = static_cast<int>(
      ((t2_epochMs - t1_epochMs) + (t3_epochMs - t4_epochMs)) / 2);
  int rttMs = static_cast<int>(
      std::chrono::duration_cast<std::chrono::milliseconds>(t4s - t1s).count());
  r.rttMs = rttMs < 0 ? 0 : rttMs;

  r.utcMs = t3_epochMs;   // 服务器发包时间（Unix epoch ms）
  r.localMs = t4_epochMs; // 本机收到回包时间（Unix epoch ms）
  return r;
}

int64_t SntpClient::adjustedNowMs(const Result &r) {
  // 6.7：基于当前 system_clock 时间 + 查询得到的 offset 推算校正后的
  // 当前时间（随时间推进），而不是返回静态的收包时刻。
  return nowEpochMs() + r.offsetMs;
}

// ---- 异步查询 ----

SntpClient::~SntpClient() {
  // 5.1：等待 queryAsync 在途线程完成（其先递减计数再调用回调）
  std::unique_lock<std::mutex> lk(asyncMu_);
  asyncCv_.wait(lk, [this]() { return asyncInFlight_ == 0; });
}

namespace {
// 5.1：在途计数 RAII——线程先递减计数再调用回调，之后不触碰成员
struct SntpAsyncGuard {
  std::mutex &mu;
  std::condition_variable &cv;
  int &count;
  void arm() {
    std::lock_guard<std::mutex> lk(mu);
    ++count;
  }
  void disarm() {
    std::lock_guard<std::mutex> lk(mu);
    --count;
    cv.notify_all();
  }
};
} // namespace

void SntpClient::queryAsync(Callback cb, int timeoutMs) {
  SntpAsyncGuard guard{asyncMu_, asyncCv_, asyncInFlight_};
  guard.arm();
  std::thread([this, cb = std::move(cb), timeoutMs, guard]() mutable {
    Result r = query(timeoutMs);
    // 先递减计数并唤醒析构等待者，之后不再触碰成员；回调内 delete this 安全
    guard.disarm();
    if (cb) {
      cb(r);
    }
  }).detach();
}

void SntpClient::queryAsync(const std::string &server, Callback cb,
                            int timeoutMs) {
  SntpAsyncGuard guard{asyncMu_, asyncCv_, asyncInFlight_};
  guard.arm();
  std::thread([this, server, cb = std::move(cb), timeoutMs, guard]() mutable {
    Result r = query(server, timeoutMs);
    guard.disarm();
    if (cb) {
      cb(r);
    }
  }).detach();
}

} // namespace yynet
