/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   其他平台：用 outwardIp() 反推 iface + 用 connect trick 拿到路由
 * @file    net_util.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/net_util.h"

#include <chrono>
#include <cstring>
#include <functional>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include "yynet/iface_info.h"
#include "yynet/socket.h"

#if defined(_WIN32)
#include <iphlpapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "iphlpapi.lib")
#else
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#endif
#endif

namespace yynet {

// ------------ 默认路由 ------------

#if defined(__linux__)

static bool parseRoutesFromNetlink(std::vector<Route> &out) {
  struct sockaddr_nl sa{};
  sa.nl_family = AF_NETLINK;

  struct {
    nlmsghdr nlh;
    rtgenmsg rtg;
  } req{};

  req.nlh.nlmsg_len = sizeof(req);
  req.nlh.nlmsg_type = RTM_GETROUTE;
  req.nlh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
  req.nlh.nlmsg_seq = 1;
  req.rtg.rtgen_family = AF_UNSPEC;

  int fd = ::socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
  if (fd < 0) {
    return false;
  }
  struct timeval tv{1, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  struct sockaddr_nl src{};
  src.nl_family = AF_NETLINK;
  if (::bind(fd, reinterpret_cast<sockaddr *>(&src), sizeof(src)) < 0) {
    ::close(fd);
    return false;
  }
  if (::sendto(fd, &req, sizeof(req), 0, reinterpret_cast<sockaddr *>(&sa),
               sizeof(sa)) < 0) {
    ::close(fd);
    return false;
  }

  std::vector<char> buf(8192 * 8);
  struct sockaddr_nl from{};
  socklen_t fromLen = sizeof(from);

  // dump 可能分多包返回（大路由表一包放不下），必须循环 recv 直到
  // NLMSG_DONE；超时/出错/NLMSG_ERROR 均视为失败，避免解析半条消息
  bool done = false;
  bool failed = false;
  bool sawAny = false;
  while (!done && !failed) {
    int n = ::recvfrom(fd, buf.data(), buf.size(), 0,
                       reinterpret_cast<sockaddr *>(&from), &fromLen);
    if (n <= 0) {
      failed = true; // 超时或出错：dump 不完整
      break;
    }
    sawAny = true;

    int remain = n;
    for (struct nlmsghdr *nlh = reinterpret_cast<nlmsghdr *>(buf.data());
         NLMSG_OK(nlh, remain); nlh = NLMSG_NEXT(nlh, remain)) {
      if (nlh->nlmsg_type == NLMSG_DONE) {
        done = true;
        break;
      }
      if (nlh->nlmsg_type == NLMSG_ERROR) {
        auto *err = reinterpret_cast<nlmsgerr *>(NLMSG_DATA(nlh));
        if (err->error != 0) {
          failed = true;
        }
        done = true;
        break;
      }
      if (nlh->nlmsg_type != RTM_NEWROUTE) {
        continue;
      }
      auto *rtm = reinterpret_cast<rtmsg *>(NLMSG_DATA(nlh));
      Route r;
      r.prefixLen = rtm->rtm_dst_len;
      r.family = rtm->rtm_family;
      r.type = rtm->rtm_type;
      r.table = static_cast<uint8_t>(rtm->rtm_table);

      void *dst = nullptr;
      void *gw = nullptr;
      auto payloadLen = nlh->nlmsg_len - NLMSG_LENGTH(sizeof(*rtm));
      for (struct rtattr *rta = RTM_RTA(rtm); RTA_OK(rta, payloadLen);
           rta = RTA_NEXT(rta, payloadLen)) {
        if (rta->rta_type == RTA_DST) {
          dst = RTA_DATA(rta);
        } else if (rta->rta_type == RTA_GATEWAY) {
          gw = RTA_DATA(rta);
        } else if (rta->rta_type == RTA_OIF) {
          unsigned idx = *reinterpret_cast<unsigned *>(RTA_DATA(rta));
          char name[IFNAMSIZ] = {};
          if (if_indextoname(idx, name)) {
            r.iface = name;
          }
        } else if (rta->rta_type == RTA_PRIORITY) {
          r.metric = *reinterpret_cast<uint32_t *>(RTA_DATA(rta));
        } else if (rta->rta_type == RTA_TABLE) {
          // 表号 >255 时通过 RTA_TABLE 属性编码
          r.table = static_cast<uint8_t>(
              *reinterpret_cast<uint32_t *>(RTA_DATA(rta)));
        }
      }
      if (dst) {
        char ip[INET6_ADDRSTRLEN] = {};
        inet_ntop(rtm->rtm_family, dst, ip, sizeof(ip));
        r.destination = ip;
      }
      if (gw) {
        char ip[INET6_ADDRSTRLEN] = {};
        inet_ntop(rtm->rtm_family, gw, ip, sizeof(ip));
        r.gateway = ip;
      }
      out.push_back(std::move(r));
    }
  }
  ::close(fd);
  return done && !failed && sawAny;
}

#endif

bool NetUtil::defaultRoute(Route &out) {
#if defined(__linux__)
  std::vector<Route> routes;
  if (!parseRoutesFromNetlink(routes)) {
    return false;
  }
  // 只认 MAIN 表、IPv4、单播、destination 为空的默认路由；
  // 多条时取 metric 最小者；找不到不兜底返回其它路由
  bool found = false;
  uint32_t bestMetric = 0;
  for (const auto &r : routes) {
    if (!r.destination.empty()) {
      continue;
    }
    if (r.family != 0 && r.family != AF_INET) {
      continue;
    }
    if (r.type != 0 && r.type != RTN_UNICAST) {
      continue;
    }
    if (r.table != 0 && r.table != RT_TABLE_MAIN) {
      continue;
    }
    if (r.iface.empty()) {
      continue;
    }
    if (!found || r.metric < bestMetric) {
      out = r;
      bestMetric = r.metric;
      found = true;
    }
  }
  return found;
#else
  // 其他平台：用 outwardIp() 反推 iface + 用 connect trick 拿到路由
  // 简化：这里只给 outwardIp，后续补 iface
  std::string ip = outwardIp();
  if (!ip.empty()) {
    std::vector<Iface> ifaces;
    if (IfaceInfo::list(ifaces)) {
      for (auto &i : ifaces) {
        // 回环网卡不作为默认出口
        if (i.loopback) {
          continue;
        }
        for (auto &a : i.addrs) {
          if (a.addr.ip() == ip) {
            out.iface = i.name;
            out.destination.clear();
            out.gateway.clear();
            return true;
          }
        }
      }
    }
  }
  return false;
#endif
}

bool NetUtil::routeTo(const std::string &dstIp, Route &out) {
#if defined(__linux__)
  std::vector<Route> routes;
  if (!parseRoutesFromNetlink(routes)) {
    return defaultRoute(out);
  }
  // 只在 MAIN 表的单播 IPv4 路由里做最长前缀匹配
  std::vector<Route> candidates;
  candidates.reserve(routes.size());
  for (auto &r : routes) {
    if (r.type != 0 && r.type != RTN_UNICAST) {
      continue;
    }
    if (r.table != 0 && r.table != RT_TABLE_MAIN) {
      continue;
    }
    if (r.family != 0 && r.family != AF_INET) {
      continue;
    }
    candidates.push_back(std::move(r));
  }
  if (selectRoute(candidates, dstIp, out)) {
    return true;
  }
#endif
  return defaultRoute(out);
}

bool NetUtil::prefixMatches(const std::string &dstIp,
                            const std::string &network, uint8_t prefixLen) {
  if (network.empty()) {
    // 默认路由匹配任意目的地址
    return true;
  }
  if (prefixLen > 32) {
    return false;
  }
  uint32_t dst = 0;
  uint32_t net = 0;
  if (::inet_pton(AF_INET, dstIp.c_str(), &dst) != 1) {
    return false;
  }
  if (::inet_pton(AF_INET, network.c_str(), &net) != 1) {
    return false;
  }
  // inet_pton 写入的是网络字节序，先转主机序再做掩码运算
  dst = ::ntohl(dst);
  net = ::ntohl(net);
  uint32_t mask = (prefixLen == 0) ? 0u : (0xFFFFFFFFu << (32 - prefixLen));
  return (dst & mask) == (net & mask);
}

bool NetUtil::selectRoute(const std::vector<Route> &routes,
                          const std::string &dstIp, Route &out) {
  int bestBits = -1;
  bool found = false;
  bool hasDefault = false;
  Route bestDefault;
  uint32_t bestDefaultMetric = 0;
  for (const auto &r : routes) {
    if (r.destination.empty()) {
      // 默认路由兜底：仅当没有更精确的网段匹配时使用，多条取 metric 最小
      if (!hasDefault || r.metric < bestDefaultMetric) {
        bestDefault = r;
        bestDefaultMetric = r.metric;
        hasDefault = true;
      }
      continue;
    }
    if (!prefixMatches(dstIp, r.destination, r.prefixLen)) {
      continue;
    }
    if (static_cast<int>(r.prefixLen) > bestBits) {
      bestBits = static_cast<int>(r.prefixLen);
      out = r;
      found = true;
    }
  }
  if (!found && hasDefault) {
    out = bestDefault;
    found = true;
  }
  return found;
}

std::string NetUtil::defaultIface() {
  Route r;
  if (defaultRoute(r)) {
    return r.iface;
  }
  return {};
}

// ------------ outward IP trick ------------

std::string NetUtil::outwardIp(const std::string &probe, int port) {
  // 用 Socket 托管 fd，避免在 Windows 上误用 POSIX 的 ::close
  Socket sock(AF_INET, SOCK_DGRAM, 0);
  if (!sock.isValid()) {
    return {};
  }
  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(static_cast<uint16_t>(port));
  if (inet_pton(AF_INET, probe.c_str(), &dst.sin_addr) != 1) {
    return {};
  }
  if (::connect(sock.fd(), reinterpret_cast<sockaddr *>(&dst), sizeof(dst)) <
      0) {
    return {};
  }
  sockaddr_in local{};
  socklen_t len = sizeof(local);
  if (::getsockname(sock.fd(), reinterpret_cast<sockaddr *>(&local), &len) <
      0) {
    return {};
  }
  char ip[INET_ADDRSTRLEN] = {};
  inet_ntop(AF_INET, &local.sin_addr, ip, sizeof(ip));
  return ip;
}

// ------------ 绑网卡 ------------

bool NetUtil::bindSocketToIface(Socket &sock, int ifIndex) {
  if (!sock.isValid()) {
    return false;
  }
#if defined(__linux__)
  // 优先 SO_BINDTOIFINDEX（Linux 3.2+）
  int idx = ifIndex;
  if (sock.setOption(SOL_SOCKET, SO_BINDTOIFINDEX, &idx, sizeof(idx))) {
    return true;
  }
  // 退化 SO_BINDTODEVICE
  char name[IFNAMSIZ] = {};
  if (if_indextoname(static_cast<unsigned>(ifIndex), name)) {
    return sock.setOption(SOL_SOCKET, SO_BINDTODEVICE, name,
                          static_cast<socklen_t>(IFNAMSIZ));
  }
  return false;
#else
  (void)sock;
  (void)ifIndex;
  return false;
#endif
}

bool NetUtil::bindSocketToIface(Socket &sock, const std::string &ifaceName) {
  if (!sock.isValid()) {
    return false;
  }
#if defined(__linux__)
  return sock.setOption(SOL_SOCKET, SO_BINDTODEVICE, ifaceName.c_str(),
                        static_cast<socklen_t>(ifaceName.size() + 1));
#else
  (void)sock;
  (void)ifaceName;
  return false;
#endif
}

bool NetUtil::bindToIfaceAddress(Socket &sock, int ifIndex) {
  std::vector<Iface> ifaces;
  if (!IfaceInfo::list(ifaces)) {
    return false;
  }
  for (auto &i : ifaces) {
    if (i.index != ifIndex || i.name == "lo") {
      continue;
    }
    for (auto &a : i.addrs) {
      if (a.addr.isIpv4() && a.addr.ip() != "127.0.0.1") {
        return sock.bind(a.addr);
      }
    }
  }
  return false;
}

bool NetUtil::connectViaIface(Socket &sock, const SocketAddress &peer,
                              int ifIndex) {
  if (!sock.isValid()) {
    return false;
  }
  // 先把源地址/网卡绑好；指定的网卡两种绑定方式都失败时直接报错返回，
  // 避免静默从默认网卡发出连接
  bool boundAddr = bindToIfaceAddress(sock, ifIndex);
  bool boundDev = bindSocketToIface(sock, ifIndex);
  if (!boundAddr && !boundDev) {
    return false;
  }
  // IPv6 link-local 目的地址尽力补 scope id
  if (peer.isIpv6() &&
      peer.addrLen() >= static_cast<socklen_t>(sizeof(sockaddr_in6))) {
    sockaddr_in6 sin6{};
    std::memcpy(&sin6, peer.addr(), sizeof(sin6));
    if (IN6_IS_ADDR_LINKLOCAL(&sin6.sin6_addr) && sin6.sin6_scope_id == 0) {
      sin6.sin6_scope_id = static_cast<uint32_t>(ifIndex);
      return ::connect(sock.fd(), reinterpret_cast<sockaddr *>(&sin6),
                       sizeof(sin6)) == 0;
    }
  }
  return ::connect(sock.fd(), peer.addr(), peer.addrLen()) == 0;
}

// ------------ DNS ------------

namespace {

struct DnsCacheEntry {
  SocketAddress addr;
  long long expiryMs{0}; // 过期时刻（注入时钟或 steady_clock 毫秒）
  uint64_t lastUse{0};   // 递增序号，用于简单 LRU 逐出
};

std::mutex g_dnsCacheMtx;
std::unordered_map<std::string, DnsCacheEntry> g_dnsCache;
long long g_dnsTtlMs = 60000; // <=0 表示禁用缓存
size_t g_dnsMaxEntries = 128;
uint64_t g_dnsUseSeq = 0;
NetUtil::DnsCacheStats g_dnsStats;
std::function<long long()> g_dnsClock; // 测试注入时钟；空则用 steady_clock

long long dnsNowMs() {
  if (g_dnsClock) {
    return g_dnsClock();
  }
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// 需持有 g_dnsCacheMtx
void dnsCacheInsertLocked(const std::string &key, const SocketAddress &addr) {
  auto &map = g_dnsCache;
  auto it = map.find(key);
  if (it != map.end()) {
    it->second.addr = addr;
    it->second.expiryMs = dnsNowMs() + g_dnsTtlMs;
    it->second.lastUse = ++g_dnsUseSeq;
    return;
  }
  if (g_dnsMaxEntries > 0 && map.size() >= g_dnsMaxEntries) {
    // 简单 LRU：容量满时逐出 lastUse 最小的条目（容量 <=128，O(n) 可接受）
    auto victim = map.begin();
    for (auto i = map.begin(); i != map.end(); ++i) {
      if (i->second.lastUse < victim->second.lastUse) {
        victim = i;
      }
    }
    map.erase(victim);
    ++g_dnsStats.evictions;
  }
  DnsCacheEntry e;
  e.addr = addr;
  e.expiryMs = dnsNowMs() + g_dnsTtlMs;
  e.lastUse = ++g_dnsUseSeq;
  map[key] = std::move(e);
}

} // namespace

void NetUtil::configureDnsCache(long long ttlMs, size_t maxEntries) {
  std::lock_guard<std::mutex> lk(g_dnsCacheMtx);
  g_dnsTtlMs = ttlMs;
  g_dnsMaxEntries = maxEntries;
  g_dnsCache.clear();
  g_dnsUseSeq = 0;
  g_dnsStats = DnsCacheStats{};
}

void NetUtil::setDnsClockForTest(std::function<long long()> nowMs) {
  std::lock_guard<std::mutex> lk(g_dnsCacheMtx);
  g_dnsClock = std::move(nowMs);
}

NetUtil::DnsCacheStats NetUtil::dnsCacheStats() {
  std::lock_guard<std::mutex> lk(g_dnsCacheMtx);
  DnsCacheStats s = g_dnsStats;
  s.size = g_dnsCache.size();
  return s;
}

std::vector<SocketAddress> NetUtil::resolve(const std::string &host, int port) {
  // 注意：getaddrinfo 同步阻塞，DNS 无响应时可能卡数秒，
  // 不要在事件循环线程调用
  std::vector<SocketAddress> result;
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = 0;
  hints.ai_flags = 0; // QNX 没有 AI_ADDRCONFIG，用 0

  std::string portStr = std::to_string(port > 0 ? port : 80);
  addrinfo *head = nullptr;
  int ret = ::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &head);
  if (ret != 0 || !head) {
    return result;
  }

  for (addrinfo *p = head; p; p = p->ai_next) {
    result.emplace_back(p->ai_addr, static_cast<socklen_t>(p->ai_addrlen));
  }

  ::freeaddrinfo(head);
  return result;
}

bool NetUtil::resolveFirst(const std::string &host, SocketAddress &out,
                           int port) {
  // 带缓存：TTL 过期后重查；容量满按 LRU 逐出；失败结果不缓存
  std::string key = host + ":" + std::to_string(port);
  {
    std::lock_guard<std::mutex> lk(g_dnsCacheMtx);
    auto it = g_dnsCache.find(key);
    if (it != g_dnsCache.end()) {
      if (g_dnsTtlMs > 0 && dnsNowMs() < it->second.expiryMs) {
        it->second.lastUse = ++g_dnsUseSeq;
        out = it->second.addr;
        ++g_dnsStats.hits;
        return true;
      }
      // 条目过期：删除后走重新解析
      g_dnsCache.erase(it);
      ++g_dnsStats.expiries;
    }
    ++g_dnsStats.misses;
  }

  auto addrs = resolve(host, port);
  if (addrs.empty()) {
    return false; // 解析失败不缓存，避免 DNS 故障期间永久返回旧值/假失败
  }
  out = addrs.front();
  {
    std::lock_guard<std::mutex> lk(g_dnsCacheMtx);
    if (g_dnsTtlMs > 0) {
      dnsCacheInsertLocked(key, out);
    }
  }
  return true;
}

} // namespace yynet
