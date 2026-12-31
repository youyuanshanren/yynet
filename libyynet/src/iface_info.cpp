/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   Win32：GetAdaptersAddresses
 * @file    iface_info.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/iface_info.h"

#include <cstring>
#include <sstream>
#include <string>
#include <utility>

#if defined(_WIN32)
// Win32：GetAdaptersAddresses
#include <iphlpapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "iphlpapi.lib")
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace yynet {

#if defined(_WIN32)
namespace {

/************************************************************************
 * @brief   把 UTF-16 字符串转成 UTF-8
 * @param   ws 待转换的宽字符串，可为 nullptr
 * @return  转换后的 UTF-8 字符串
 * **********************************************************************
 * @remarks
 * Windows 的 GetAdaptersAddresses 用 UTF-16 字符串，而 yynet 统一用 UTF-8。
 ************************************************************************/
std::string wideToUtf8(const wchar_t *ws) {
  if (ws == nullptr || *ws == L'\0') {
    return {};
  }
  // 第一次调用返回包含结尾 NUL 在内的所需字节数 n
  int n =
      ::WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) {
    return {};
  }
  // 缓冲区按 n 分配（含 NUL），转换后按实际写入字节数去掉 NUL，
  // 避免向 resize(n-1) 的缓冲区多写 1 字节
  std::string out;
  out.resize(static_cast<size_t>(n));
  int written =
      ::WideCharToMultiByte(CP_UTF8, 0, ws, -1, &out[0], n, nullptr, nullptr);
  if (written <= 1) {
    return {};
  }
  out.resize(static_cast<size_t>(written - 1));
  return out;
}

} // namespace
#endif

// ------------ 公共入口 ------------

bool IfaceInfo::list(std::vector<Iface> &out) {
  out.clear();
#if defined(__linux__)
  // Linux：优先用 netlink（信息全，包括 link 状态/MTU/速度）
  if (listFromNetlink(out)) {
    return true;
  }
#endif
  // 回退：Windows 走 GetAdaptersAddresses，
  //        POSIX 走 getifaddrs()（QNX、Android、macOS）
  return listFromGetifaddrs(out);
}

bool IfaceInfo::findByName(const std::string &name, Iface &out) {
  std::vector<Iface> ifaces;
  if (!list(ifaces)) {
    return false;
  }
  for (auto &i : ifaces) {
    if (i.name == name) {
      out = i;
      return true;
    }
  }
  return false;
}

bool IfaceInfo::findByIndex(int index, Iface &out) {
  std::vector<Iface> ifaces;
  if (!list(ifaces)) {
    return false;
  }
  for (auto &i : ifaces) {
    if (i.index == index) {
      out = i;
      return true;
    }
  }
  return false;
}

std::vector<SocketAddress> IfaceInfo::localIpv4s() {
  std::vector<SocketAddress> result;
  std::vector<Iface> ifaces;
  if (!list(ifaces)) {
    return result;
  }
  for (auto &i : ifaces) {
    for (auto &a : i.addrs) {
      if (a.addr.isIpv4()) {
        auto ip = a.addr.ip();
        if (ip != "127.0.0.1") {
          result.push_back(a.addr);
        }
      }
    }
  }
  return result;
}

std::vector<SocketAddress> IfaceInfo::localIpv6s() {
  std::vector<SocketAddress> result;
  std::vector<Iface> ifaces;
  if (!list(ifaces)) {
    return result;
  }
  for (auto &i : ifaces) {
    for (auto &a : i.addrs) {
      if (a.addr.isIpv6()) {
        auto ip = a.addr.ip();
        if (ip != "::1") {
          result.push_back(a.addr);
        }
      }
    }
  }
  return result;
}

std::string IfaceInfo::firstGlobalIpv4() {
  auto ips = localIpv4s();
  return ips.empty() ? std::string() : ips.front().ip();
}

uint8_t IfaceInfo::netmaskToPrefixLen(const uint8_t *bytes, size_t len) {
  if (bytes == nullptr || len == 0) {
    return 0;
  }
  uint8_t bits = 0;
  for (size_t i = 0; i < len; ++i) {
    unsigned b = bytes[i];
    if (b == 0xFFu) {
      bits = static_cast<uint8_t>(bits + 8);
      continue;
    }
    // 遇到非全 1 字节：统计该字节的前导 1 位后停止（CIDR 连续掩码语义）
    while ((b & 0x80u) != 0) {
      ++bits;
      b <<= 1;
    }
    break;
  }
  return bits;
}

// ------------ getifaddrs 通用实现 ------------

bool IfaceInfo::listFromGetifaddrs(std::vector<Iface> &out) {
  // 公开方法：调用方可能传入非空容器，先清空避免追加重复项
  out.clear();
#if defined(_WIN32)
  // ---------------- Windows：GetAdaptersAddresses ----------------
  ULONG bufSize = 16 * 1024;
  std::vector<uint8_t> buf(bufSize);
  ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                GAA_FLAG_SKIP_DNS_SERVER;
  ULONG rc = ::GetAdaptersAddresses(
      AF_UNSPEC, flags, nullptr,
      reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &bufSize);
  if (rc == ERROR_BUFFER_OVERFLOW) {
    buf.resize(bufSize);
    rc = ::GetAdaptersAddresses(
        AF_UNSPEC, flags, nullptr,
        reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &bufSize);
  }
  if (rc != NO_ERROR) {
    return false;
  }

  auto *adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data());
  for (auto *ad = adapters; ad != nullptr; ad = ad->Next) {
    Iface it;
    // 名称：优先用可读名（Ethernet / Wi-Fi ...），退回到适配器 GUID
    it.name = wideToUtf8(ad->FriendlyName);
    if (it.name.empty()) {
      it.name = ad->AdapterName ? ad->AdapterName : "";
    }
    it.index = static_cast<int>(ad->IfIndex);
    it.up = (ad->OperStatus == IfOperStatusUp);
    it.running = (ad->OperStatus == IfOperStatusUp);
    it.loopback = (ad->IfType == IF_TYPE_SOFTWARE_LOOPBACK);
    it.multicast = ((ad->Flags & IP_ADAPTER_NO_MULTICAST) == 0);
    it.mtu = static_cast<int>(ad->Mtu);
    // 链路速率单位是 bit/s（Windows Vista+ 用 TransmitLinkSpeed /
    // ReceiveLinkSpeed）；部分适配器返回 0，表示未知
    if (ad->TransmitLinkSpeed != 0 && ad->IfType != IF_TYPE_SOFTWARE_LOOPBACK) {
      it.speedMbps = static_cast<uint32_t>(ad->TransmitLinkSpeed / 1000000ull);
    }

    for (auto *ua = ad->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
      const sockaddr *sa = ua->Address.lpSockaddr;
      if (sa == nullptr) {
        continue;
      }
      Iface::Addr a;
      a.addr = SocketAddress(
          sa, static_cast<socklen_t>(ua->Address.iSockaddrLength));
      a.prefixLen = ua->OnLinkPrefixLength;

      // Windows 不直接给广播地址，用前缀长度反推。
      // 注意 sin_addr 是网络字节序：掩码也在网络字节序下按位或，
      // 避免"网络序读入 + 主机序运算 + htonl 写回"的字节序错乱
      if (a.addr.isIpv4() && a.prefixLen <= 32) {
        uint32_t ipv4Net = 0;
        std::memcpy(&ipv4Net,
                    &reinterpret_cast<const sockaddr_in *>(sa)->sin_addr,
                    sizeof(ipv4Net));
        // 前缀掩码：网络字节序下高位为 1（/0 时掩码为 0）
        uint32_t maskNet =
            (a.prefixLen == 0) ? 0u : htonl(0xFFFFFFFFu << (32 - a.prefixLen));
        uint32_t bcastNet = ipv4Net | ~maskNet;
        sockaddr_in b{};
        b.sin_family = AF_INET;
        b.sin_port = 0;
        b.sin_addr.s_addr = bcastNet;
        a.broadcast = SocketAddress(reinterpret_cast<const sockaddr *>(&b),
                                    static_cast<socklen_t>(sizeof(b)));
      }

      it.addrs.push_back(a);
    }

    out.push_back(std::move(it));
  }
  return !out.empty();
#else
  struct ifaddrs *head = nullptr;
  if (::getifaddrs(&head) != 0 || !head) {
    return false;
  }

  // 先按名字分组收集地址，再合并状态
  std::vector<Iface> ifaces;
  auto findIface = [&](const std::string &name) -> Iface * {
    for (auto &i : ifaces) {
      if (i.name == name) {
        return &i;
      }
    }
    return nullptr;
  };

  // 所有接口共用一个 ioctl socket 查询 MTU/速率，避免每个地址都
  // 重复建 socket + close
  int ioctlSock = ::socket(AF_INET, SOCK_DGRAM, 0);

  for (struct ifaddrs *ifa = head; ifa; ifa = ifa->ifa_next) {
    if (!ifa->ifa_addr) {
      continue;
    }

    // 跳过 AF_UNIX / AF_PACKET / AF_LINK 等
    sa_family_t fam = ifa->ifa_addr->sa_family;
    if (fam != AF_INET && fam != AF_INET6) {
      continue;
    }

    auto *it = findIface(ifa->ifa_name);
    if (!it) {
      ifaces.emplace_back();
      it = &ifaces.back();
      it->name = ifa->ifa_name;
      it->index = if_nametoindex(ifa->ifa_name);

      it->up = (ifa->ifa_flags & IFF_UP) != 0;
      it->running = (ifa->ifa_flags & IFF_RUNNING) != 0;
      it->loopback = (ifa->ifa_flags & IFF_LOOPBACK) != 0;
      it->multicast = (ifa->ifa_flags & IFF_MULTICAST) != 0;

      // MTU / SPEED：尝试 SIOCGIFMTU / SIOCGIFSPEED（每接口只查一次）
      if (ioctlSock >= 0) {
        struct ifreq ifr{};
        std::strncpy(ifr.ifr_name, ifa->ifa_name, IFNAMSIZ - 1);
        if (::ioctl(ioctlSock, SIOCGIFMTU, &ifr) == 0) {
          it->mtu = ifr.ifr_mtu;
        }
#if defined(SIOCGIFSPEED)
        unsigned short sp = 0;
        if (::ioctl(ioctlSock, SIOCGIFSPEED, &ifr) == 0) {
          it->speedMbps = ifr.ifr_ifru.ifru_speed;
        }
#endif
      }
    }

    Iface::Addr a;
    a.addr =
        SocketAddress(ifa->ifa_addr, fam == AF_INET ? sizeof(sockaddr_in)
                                                    : sizeof(sockaddr_in6));

    // 前缀长度：从 netmask 的前导连续 1 位计数（IPv4 与 IPv6 都支持）
    if (ifa->ifa_netmask) {
      if (fam == AF_INET && ifa->ifa_netmask->sa_family == AF_INET) {
        auto *nm = reinterpret_cast<sockaddr_in *>(ifa->ifa_netmask);
        a.prefixLen = netmaskToPrefixLen(
            reinterpret_cast<const uint8_t *>(&nm->sin_addr), 4);
      } else if (fam == AF_INET6 && ifa->ifa_netmask->sa_family == AF_INET6) {
        auto *nm = reinterpret_cast<sockaddr_in6 *>(ifa->ifa_netmask);
        a.prefixLen = netmaskToPrefixLen(
            reinterpret_cast<const uint8_t *>(&nm->sin6_addr), 16);
      }
    }

    // 广播地址：仅 IFF_BROADCAST 置位时 ifa_broadaddr 才是广播地址
    // （点对点链路里该字段可能是对端地址）
    if (fam == AF_INET && ifa->ifa_broadaddr &&
        (ifa->ifa_flags & IFF_BROADCAST) != 0) {
      a.broadcast = SocketAddress(ifa->ifa_broadaddr, sizeof(sockaddr_in));
    }

    it->addrs.push_back(a);
  }

  if (ioctlSock >= 0) {
    ::close(ioctlSock);
  }

  ::freeifaddrs(head);
  out = std::move(ifaces);
  return true;
#endif
}

// ------------ Linux netlink 实现 ------------
// （Windows 下不编译本函数：头文件也未声明；非 Linux 走内部 stub）

#if !defined(_WIN32)

#if defined(__linux__)

#include <linux/if_arp.h>
#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>

#endif // __linux__

bool IfaceInfo::listFromNetlink(std::vector<Iface> &out) {
#if defined(__linux__)
  struct sockaddr_nl sa{};
  sa.nl_family = AF_NETLINK;

  // 两步：先 GETLINK（拿 name/index/flags/mtu/speed），再 GETADDR（拿
  // IP/prefix）
  auto buildMsg = [&](int type) -> int {
    struct {
      nlmsghdr nlh;
      rtgenmsg rtg;
    } req{};
    req.nlh.nlmsg_len = sizeof(req);
    req.nlh.nlmsg_type = type;
    req.nlh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    req.nlh.nlmsg_pid = 0;
    req.nlh.nlmsg_seq = 1;
    req.rtg.rtgen_family = AF_UNSPEC;

    int fd = ::socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
    if (fd < 0) {
      return -1;
    }

    struct timeval tv{1, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_nl src{};
    src.nl_family = AF_NETLINK;
    ::bind(fd, reinterpret_cast<sockaddr *>(&src), sizeof(src));

    if (::sendto(fd, &req, sizeof(req), 0, reinterpret_cast<sockaddr *>(&sa),
                 sizeof(sa)) < 0) {
      ::close(fd);
      return -1;
    }

    std::vector<char> buf(32768);
    struct sockaddr_nl from{};
    socklen_t fromLen = sizeof(from);

    // netlink dump 可能分多包返回（网卡多时一包放不下），必须循环读到
    // NLMSG_DONE；超时/出错视为失败（dump 不完整不能当成功）
    bool done = false;
    bool failed = false;
    long total = 0;
    while (!done && !failed) {
      int n = ::recvfrom(fd, buf.data(), buf.size(), 0,
                         reinterpret_cast<sockaddr *>(&from), &fromLen);
      if (n <= 0) {
        failed = true; // 超时或出错：dump 未完成
        break;
      }
      total += n;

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

        auto payloadLen = nlh->nlmsg_len - NLMSG_LENGTH(0);
        Iface *it = nullptr;

        if (type == RTM_GETLINK) {
          auto *ifi = reinterpret_cast<ifinfomsg *>(NLMSG_DATA(nlh));
          auto ifiAttrsLen = payloadLen - NLMSG_ALIGN(sizeof(*ifi));
          out.emplace_back();
          it = &out.back();
          it->index = ifi->ifi_index;
          it->up = (ifi->ifi_flags & IFF_UP) != 0;
          it->loopback = (ifi->ifi_flags & IFF_LOOPBACK) != 0;
          it->multicast = (ifi->ifi_flags & IFF_MULTICAST) != 0;
          // IFF_RUNNING 兜底：虚拟/桥接口 OPERSTATE=UNKNOWN 但链路在跑
          it->running = (ifi->ifi_flags & IFF_RUNNING) != 0;
          // operstate: OPER_UP 认为 running
          for (struct rtattr *rta = IFLA_RTA(ifi); RTA_OK(rta, ifiAttrsLen);
               rta = RTA_NEXT(rta, ifiAttrsLen)) {
            if (rta->rta_type == IFLA_IFNAME) {
              it->name = reinterpret_cast<const char *>(RTA_DATA(rta));
            } else if (rta->rta_type == IFLA_MTU) {
              it->mtu = *reinterpret_cast<uint32_t *>(RTA_DATA(rta));
            } else if (rta->rta_type == IFLA_OPERSTATE) {
              auto oper = *reinterpret_cast<uint8_t *>(RTA_DATA(rta));
              it->running =
                  (oper == IF_OPER_UP) || (ifi->ifi_flags & IFF_RUNNING) != 0;
            }
#if defined(IFLA_SPEED)
            else if (rta->rta_type == IFLA_SPEED)
              it->speedMbps =
                  *reinterpret_cast<uint32_t *>(RTA_DATA(rta)) / 10000;
#endif
          }
        } else if (type == RTM_GETADDR) {
          auto *ifa = reinterpret_cast<ifaddrmsg *>(NLMSG_DATA(nlh));
          auto ifaAttrsLen = payloadLen - NLMSG_ALIGN(sizeof(*ifa));
          it = nullptr;
          for (auto &i : out)
            if (i.index == static_cast<int>(ifa->ifa_index)) {
              it = &i;
              break;
            }
          if (!it)
            continue;
          Iface::Addr a;
          a.prefixLen = ifa->ifa_prefixlen;
          bool hasAddr = false;
          for (struct rtattr *rta = IFA_RTA(ifa); RTA_OK(rta, ifaAttrsLen);
               rta = RTA_NEXT(rta, ifaAttrsLen)) {
            if (rta->rta_type == IFA_ADDRESS || rta->rta_type == IFA_LOCAL) {
              void *p = RTA_DATA(rta);
              if (ifa->ifa_family == AF_INET) {
                sockaddr_in si{};
                si.sin_family = AF_INET;
                std::memcpy(&si.sin_addr, p, 4);
                a.addr = SocketAddress(reinterpret_cast<sockaddr *>(&si),
                                       sizeof(si));
              } else if (ifa->ifa_family == AF_INET6) {
                sockaddr_in6 si{};
                si.sin6_family = AF_INET6;
                std::memcpy(&si.sin6_addr, p, 16);
                a.addr = SocketAddress(reinterpret_cast<sockaddr *>(&si),
                                       sizeof(si));
              }
              hasAddr = true;
            } else if (rta->rta_type == IFA_BROADCAST) {
              void *p = RTA_DATA(rta);
              if (ifa->ifa_family == AF_INET) {
                sockaddr_in si{};
                si.sin_family = AF_INET;
                std::memcpy(&si.sin_addr, p, 4);
                a.broadcast = SocketAddress(reinterpret_cast<sockaddr *>(&si),
                                            sizeof(si));
              }
            }
          }
          if (hasAddr)
            it->addrs.push_back(a);
        }
      }
    }
    ::close(fd);
    // 只有完整收到 NLMSG_DONE 且没有错误才算成功；
    // 超时截断/出错均返回 -1，让上层触发 getifaddrs 回退
    return (done && !failed && total > 0) ? 0 : -1;
  };

  // 先 GETLINK 建立 name/index
  if (buildMsg(RTM_GETLINK) < 0) {
    return false;
  }
  // 再 GETADDR 把 IP 挂到对应 ifindex；失败同样返回 false 触发回退
  if (buildMsg(RTM_GETADDR) < 0) {
    return false;
  }

  return !out.empty();
#else
  // 非 Linux 平台没有 netlink 后端（QNX/macOS/Android 等），
  // 恒返回 false，调用方应使用 listFromGetifaddrs()
  (void)out;
  return false;
#endif
}

#endif // !_WIN32

} // namespace yynet
