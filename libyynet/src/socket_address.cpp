/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   IPv6 检测：含 ':' 或 ip6 地址形式
 * @file    socket_address.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/socket_address.h"

#include <algorithm>
#include <cstring>
#include <sstream>
#include <stdexcept>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>

namespace {
// Windows 上 getaddrinfo 要求进程先调用 WSAStartup；若调用方尚未创建
// 任何 Socket（socket.cpp 的全局 WsaInit 未触发），静态 resolve 会失败。
// 这里按需补一次进程级初始化（与 WSACleanup 配对交由进程退出即可，
// 重复调用只增加引用计数，无副作用）。
struct WinsockEnsure {
  WinsockEnsure() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
  }
};
void ensureWinsock() { static WinsockEnsure e; }
} // namespace
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/un.h>
#endif

namespace yynet {

SocketAddress::SocketAddress() { std::memset(&raw_, 0, sizeof(raw_)); }

SocketAddress::SocketAddress(const std::string &ip, int port)
    : SocketAddress(ip.c_str(), port) {}

SocketAddress::SocketAddress(const char *ip, int port) {
  std::memset(&raw_, 0, sizeof(raw_));

  // 端口必须落在 [0, 65535]：负数或超界直接得到无效地址（3.10）
  if (port < 0 || port > 65535) {
    return;
  }

  // 空指针先判空再使用，避免段错误（3.10）；nullptr 得到无效地址
  if (ip == nullptr) {
    return;
  }

  if (ip[0] == '\0') {
    // 空 IP：当作 IPv4 ANY（保留旧行为：bind 通配地址）
    auto *v4 = reinterpret_cast<sockaddr_in *>(&raw_);
    v4->sin_family = AF_INET;
    v4->sin_port = htons(static_cast<uint16_t>(port));
    v4->sin_addr.s_addr = htonl(INADDR_ANY);
    len_ = sizeof(sockaddr_in);
    return;
  }

  // IPv6 检测：含 ':' 或 ip6 地址形式
  if (std::strchr(ip, ':') != nullptr) {
    auto *v6 = reinterpret_cast<sockaddr_in6 *>(&raw_);
    v6->sin6_family = AF_INET6;
    v6->sin6_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET6, ip, &v6->sin6_addr) != 1) {
      std::memset(&raw_, 0, sizeof(raw_));
      return;
    }
    len_ = sizeof(sockaddr_in6);
    return;
  }

  // 默认 IPv4
  auto *v4 = reinterpret_cast<sockaddr_in *>(&raw_);
  v4->sin_family = AF_INET;
  v4->sin_port = htons(static_cast<uint16_t>(port));

  if (std::strcmp(ip, "0.0.0.0") == 0) {
    v4->sin_addr.s_addr = htonl(INADDR_ANY);
  } else {
    if (inet_pton(AF_INET, ip, &v4->sin_addr) != 1) {
      std::memset(&raw_, 0, sizeof(raw_));
      return;
    }
  }
  len_ = sizeof(sockaddr_in);
}

SocketAddress::SocketAddress(const sockaddr *sa, socklen_t len) {
  std::memset(&raw_, 0, sizeof(raw_));
  if (sa == nullptr || len <= 0) {
    return;
  }
  len_ = std::min<int>(len, sizeof(raw_));
  std::memcpy(&raw_, sa, len_);
}

SocketAddress::SocketAddress(const std::string &unixPath) {
  std::memset(&raw_, 0, sizeof(raw_));
  auto *u = reinterpret_cast<sockaddr_un *>(&raw_);
  u->sun_family = AF_UNIX;
  // sun_path 长度取 min(path.size(), sizeof(sun_path) - 1)
  size_t maxLen = sizeof(u->sun_path) - 1;
  size_t copyLen = std::min(unixPath.size(), maxLen);
  std::memcpy(u->sun_path, unixPath.data(), copyLen);
  u->sun_path[copyLen] = '\0';
  len_ = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + copyLen + 1);
}

SocketAddress::~SocketAddress() = default;

SocketAddress::SocketAddress(const SocketAddress &o) {
  std::memcpy(&raw_, &o.raw_, sizeof(raw_));
  len_ = o.len_;
}

SocketAddress &SocketAddress::operator=(const SocketAddress &o) {
  if (this != &o) {
    std::memcpy(&raw_, &o.raw_, sizeof(raw_));
    len_ = o.len_;
  }
  return *this;
}

SocketAddress::Family SocketAddress::family() const {
  switch (raw_.ss_family) {
  case AF_INET:
    return Family::Ipv4;
  case AF_INET6:
    return Family::Ipv6;
  case AF_UNIX:
    return Family::Unix;
  default:
    return Family::Unknown;
  }
}

bool SocketAddress::isValid() const {
  return len_ > 0 && family() != Family::Unknown;
}

bool SocketAddress::isIpv4() const { return family() == Family::Ipv4; }

bool SocketAddress::isIpv6() const { return family() == Family::Ipv6; }

bool SocketAddress::isUnix() const { return family() == Family::Unix; }

const sockaddr *SocketAddress::addr() const {
  return reinterpret_cast<const sockaddr *>(&raw_);
}

socklen_t SocketAddress::addrLen() const { return len_; }

int SocketAddress::port() const {
  if (isIpv4()) {
    return ntohs(reinterpret_cast<const sockaddr_in *>(&raw_)->sin_port);
  }
  if (isIpv6()) {
    return ntohs(reinterpret_cast<const sockaddr_in6 *>(&raw_)->sin6_port);
  }
  return 0;
}

std::string SocketAddress::ip() const {
  char buf[INET6_ADDRSTRLEN] = {};
  if (isIpv4()) {
    const auto *v4 = reinterpret_cast<const sockaddr_in *>(&raw_);
    inet_ntop(AF_INET, &v4->sin_addr, buf, sizeof(buf));
  } else if (isIpv6()) {
    const auto *v6 = reinterpret_cast<const sockaddr_in6 *>(&raw_);
    inet_ntop(AF_INET6, &v6->sin6_addr, buf, sizeof(buf));
  }
  return std::string(buf);
}

std::string SocketAddress::path() const {
  if (!isUnix()) {
    return {};
  }
  const auto *u = reinterpret_cast<const sockaddr_un *>(&raw_);
  // sun_path 不保证 NUL 结尾：以 addrLen 内的实际长度截取，防越界读（3.11）
  size_t maxLen =
      static_cast<size_t>(len_) > offsetof(sockaddr_un, sun_path)
          ? static_cast<size_t>(len_) - offsetof(sockaddr_un, sun_path)
          : 0;
  if (maxLen == 0) {
    return {};
  }
  return std::string(
      u->sun_path, strnlen(u->sun_path, std::min(maxLen, sizeof(u->sun_path))));
}

std::string SocketAddress::toString() const {
  std::ostringstream oss;
  if (isUnix()) {
    oss << "unix:" << path();
  } else if (isIpv6()) {
    oss << "[" << ip() << "]";
    // IPv6 scope：sin6_scope_id 非零时补 %zone（3.10）
    const auto *v6 = reinterpret_cast<const sockaddr_in6 *>(&raw_);
    if (v6->sin6_scope_id != 0) {
      oss << "%" << v6->sin6_scope_id;
    }
    oss << ":" << port();
  } else if (isIpv4()) {
    oss << ip() << ":" << port();
  } else {
    oss << "invalid";
  }
  return oss.str();
}

SocketAddress SocketAddress::fromLocalHost(int port) {
  return SocketAddress("127.0.0.1", port);
}

std::vector<SocketAddress> SocketAddress::resolve(const std::string &host,
                                                  int port) {
  std::vector<SocketAddress> out;
  if (port < 0 || port > 65535 || host.empty()) {
    return out;
  }
#if defined(_WIN32)
  ensureWinsock();
#endif

  addrinfo hints{};
  hints.ai_family = AF_UNSPEC; // IPv4 / IPv6 都要
  hints.ai_socktype = SOCK_STREAM;
#if defined(AI_ADDRCONFIG)
  hints.ai_flags = AI_ADDRCONFIG;
#else
  hints.ai_flags = 0; // QNX 没有 AI_ADDRCONFIG
#endif

  addrinfo *res = nullptr;
  int rc =
      ::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
  if (rc != 0 || res == nullptr) {
    return out;
  }

  for (addrinfo *p = res; p != nullptr; p = p->ai_next) {
    if (p->ai_addr == nullptr || p->ai_addrlen <= 0) {
      continue;
    }
    out.emplace_back(p->ai_addr, static_cast<socklen_t>(p->ai_addrlen));
  }
  ::freeaddrinfo(res);
  return out;
}

} // namespace yynet
