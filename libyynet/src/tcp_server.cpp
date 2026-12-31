/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   先把集合里的连接挪出来，再在锁外 close：
 * @file    tcp_server.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/tcp_server.h"

#include <cerrno>
#include <cstring>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

TcpServer::TcpServer(EventLoopBase *loop) : loop_(loop) {}

TcpServer::~TcpServer() { stop(); }

bool TcpServer::listen(const SocketAddress &addr) {
  listenFd_ = Socket(addr.isIpv6() ? AF_INET6 : AF_INET, SOCK_STREAM, 0);
  if (!listenFd_.isValid()) {
    return false;
  }

  listenFd_.setNonBlocking();
  listenFd_.setReuseAddr();
  listenFd_.setReusePort();

  if (!listenFd_.bind(addr)) {
    return false;
  }
  if (!listenFd_.listen()) {
    return false;
  }

  local_ = addr;
  listening_ = true;

  // 绑定端口 0 时，通过 getsockname 取内核实际分配的端口（3.12）
  if (addr.port() == 0) {
    sockaddr_storage ss{};
    socklen_t ssLen = sizeof(ss);
    if (::getsockname(listenFd_.fd(), reinterpret_cast<sockaddr *>(&ss),
                      &ssLen) == 0) {
      local_ = SocketAddress(reinterpret_cast<sockaddr *>(&ss), ssLen);
    }
  }

  PollHandler h;
  h.fd = listenFd_.fd();
  h.events = PollEvent::kRead;
  std::weak_ptr<int> alive = alive_;
  h.onRead = [this, alive]() { handleAcceptEntry(alive); };
  loop_->addHandler(h);

  return true;
}

bool TcpServer::listen(const std::string &ip, int port) {
  return listen(SocketAddress(ip, port));
}

void TcpServer::stop() {
  if (!listening_) {
    return;
  }
  listening_ = false;
  if (loop_) {
    loop_->removeHandler(listenFd_.fd());
  }
  listenFd_.close();

  // 先把集合里的连接挪出来，再在锁外 close：
  // close() 会触发 closeCb_ -> 再次加 mtx_，持锁 close 会自死锁
  std::vector<TcpConnection::Ptr> conns;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    conns.assign(connections_.begin(), connections_.end());
    connections_.clear();
  }
  for (auto &c : conns) {
    c->close();
  }
}

size_t TcpServer::connectionCount() const {
  std::lock_guard<std::mutex> lk(mtx_);
  return connections_.size();
}

std::shared_ptr<TcpConnection>
TcpServer::makeConnection_(Socket::FdType fd, const SocketAddress &peer) {
  return std::make_shared<TcpConnection>(fd, peer, loop_);
}

void TcpServer::handleAcceptEntry(const std::weak_ptr<int> &alive) {
  // 回调入口判存活：removeHandler 异步生效前，事件循环仍可能派发
  // 本 fd 的回调，此时对象可能已析构（3.8）
  if (alive.expired()) {
    return;
  }
  handleAccept(alive);
}

void TcpServer::handleAccept(const std::weak_ptr<int> &alive) {
  // accept 直到 EAGAIN；每轮先检查存活标记，用户在连接回调里销毁
  // 本对象时立即退出，不再访问已释放的成员（3.8）
  while (true) {
    if (alive.expired() || !listening_) {
      return;
    }
    SocketAddress peer;
    Socket::FdType fd = listenFd_.accept(&peer);
    if (fd == Socket::kInvalidFd) {
      int err = Socket::lastError();
      if (Socket::isInterrupted(err)) {
        continue; // EINTR 重试
      }
      if (Socket::isWouldBlock(err)) {
        break;
      }
      // EMFILE/ENFILE/EBADF 等非暂时性错误：退出循环，
      // 等待下一次可读事件再试，避免 100% CPU 死循环（3.7）
      break;
    }

    auto conn = makeConnection_(fd, peer);
    {
      std::lock_guard<std::mutex> lk(mtx_);
      connections_.insert(conn);
    }

    // 连接关闭时从集合里移除（追加而不是覆盖用户的 close 回调）
    // 捕获存活标记，服务器先于连接销毁时不再访问悬空 this（3.8）
    conn->addCloseCallback([this, alive](TcpConnection::Ptr c) {
      if (alive.expired()) {
        return;
      }
      std::lock_guard<std::mutex> lk(mtx_);
      connections_.erase(c);
    });

    // 先 start() 再回调用户：回调里 isConnected()/send() 语义才正确
    conn->start();

    if (connectionCb_) {
      connectionCb_(conn);
    }
  }
}

} // namespace yynet
