/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   源码文件：udp_client.cpp
 * @file    udp_client.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/udp_client.h"

#include <cerrno>
#include <cstring>

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

UdpClient::UdpClient(EventLoopBase *loop) : loop_(loop) {}

UdpClient::~UdpClient() { stop(); }

bool UdpClient::bind(const SocketAddress &local) {
  sock_ = Socket(local.isIpv6() ? AF_INET6 : AF_INET, SOCK_DGRAM, 0);
  if (!sock_.isValid()) {
    return false;
  }
  sock_.setNonBlocking();
  sock_.setReuseAddr();
  if (!sock_.bind(local)) {
    return false;
  }
  local_ = local;
  // 绑定端口 0 时，通过 getsockname 取内核实际分配的端口（3.12）
  if (local.port() == 0) {
    sockaddr_storage ss{};
    socklen_t ssLen = sizeof(ss);
    if (::getsockname(sock_.fd(), reinterpret_cast<sockaddr *>(&ss), &ssLen) ==
        0) {
      local_ = SocketAddress(reinterpret_cast<sockaddr *>(&ss), ssLen);
    }
  }

  PollHandler h;
  h.fd = sock_.fd();
  h.events = PollEvent::kRead;
  std::weak_ptr<int> alive = alive_;
  h.onRead = [this, alive]() { handleReadEntry(alive); };
  loop_->addHandler(h);
  running_ = true;
  return true;
}

bool UdpClient::bind(const std::string &ip, int port) {
  return bind(SocketAddress(ip, port));
}

bool UdpClient::connect(const SocketAddress &peer) {
  if (!sock_.isValid()) {
    sock_ = Socket(peer.isIpv6() ? AF_INET6 : AF_INET, SOCK_DGRAM, 0);
    if (!sock_.isValid()) {
      return false;
    }
    sock_.setNonBlocking();

    PollHandler h;
    h.fd = sock_.fd();
    h.events = PollEvent::kRead;
    std::weak_ptr<int> alive = alive_;
    h.onRead = [this, alive]() { handleReadEntry(alive); };
    loop_->addHandler(h);
    running_ = true;
  }

  if (::connect(sock_.fd(), peer.addr(), peer.addrLen()) != 0) {
    return false;
  }

  peer_ = peer;
  connected_ = true;
  return true;
}

void UdpClient::stop() {
  if (!running_) {
    return;
  }
  running_ = false;
  loop_->removeHandler(sock_.fd());
  sock_.close();
  connected_ = false;
}

void UdpClient::handleReadEntry(const std::weak_ptr<int> &alive) {
  // 回调入口判存活：removeHandler 异步生效前回调仍可能被派发（3.8）
  if (alive.expired()) {
    return;
  }
  handleRead(alive);
}

void UdpClient::handleRead(const std::weak_ptr<int> &alive) {
  char buf[65536];
  while (true) {
    // 循环内判存活与运行状态：回调里 stop()/析构后立即退出（3.7/3.8）
    if (alive.expired() || !running_) {
      return;
    }
    sockaddr_storage from{};
    socklen_t fromLen = sizeof(from);
    ssize_t n = ::recvfrom(sock_.fd(), buf, sizeof(buf), 0,
                           reinterpret_cast<sockaddr *>(&from), &fromLen);
    if (n < 0) {
      int err = Socket::lastError();
      if (Socket::isInterrupted(err)) {
        continue; // EINTR 重试
      }
      if (Socket::isWouldBlock(err)) {
        break;
      }
      // 非 wouldblock 错误（含回调里 stop() 后的 EBADF）：退出循环，
      // 等待下一次可读事件，避免 100% CPU 死循环（3.7）
      break;
    }
    // n == 0 是合法的 0 字节数据报，照常回调（3.12）

    SocketAddress peer(reinterpret_cast<sockaddr *>(&from), fromLen);
    if (recvCb_) {
      recvCb_(buf, static_cast<size_t>(n), peer);
    }
  }
}

bool UdpClient::send(const void *data, size_t len) {
  if (!connected_) {
    return false;
  }
  ssize_t n = ::send(sock_.fd(), reinterpret_cast<const char *>(data),
                     static_cast<int>(len), Socket::defaultSendFlags());
  return n == static_cast<ssize_t>(len);
}

bool UdpClient::send(const std::string &s) { return send(s.data(), s.size()); }

bool UdpClient::sendTo(const void *data, size_t len,
                       const SocketAddress &peer) {
  ssize_t n = ::sendto(sock_.fd(), reinterpret_cast<const char *>(data),
                       static_cast<int>(len), Socket::defaultSendFlags(),
                       peer.addr(), peer.addrLen());
  return n == static_cast<ssize_t>(len);
}

bool UdpClient::sendTo(const std::string &s, const SocketAddress &peer) {
  return sendTo(s.data(), s.size(), peer);
}

bool UdpClient::setMulticastLoopback(bool enable) {
  uint8_t v = enable ? 1 : 0;
  return sock_.setOption(IPPROTO_IP, IP_MULTICAST_LOOP, &v, sizeof(v));
}

bool UdpClient::setMulticastTTL(int ttl) {
  return sock_.setOption(IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
}

} // namespace yynet
