/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   同步连接成功（通常本地服务才会这样）
 * @file    tcp_client.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/tcp_client.h"

#include <cerrno>
#include <cstring>
#include <utility>

#include "yynet/epoll_loop.h"

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

TcpClient::TcpClient(EventLoopBase *loop) : loop_(loop) {}

TcpClient::~TcpClient() { disconnect(); }

bool TcpClient::connect(const SocketAddress &peer) {
  // 重复 connect：先清理旧 fd 的 handler、旧 socket 与旧连接（3.4）
  cleanupConnection_();

  peer_ = peer;
  if (!peer.isValid()) {
    // 无效地址：立即失败；开启重连时安排重试（域名路径会重新解析）
    handleConnectFail_();
    return false;
  }

  sock_ = Socket(peer.isIpv6() ? AF_INET6 : AF_INET, SOCK_STREAM, 0);
  if (!sock_.isValid()) {
    handleConnectFail_();
    return false;
  }
  sock_.setNonBlocking();

  int ret = ::connect(sock_.fd(), peer.addr(), peer.addrLen());
  if (ret == 0) {
    // 同步连接成功（通常本地服务才会这样）
    connecting_ = true;
    handleConnect();
    return true;
  }
  // Windows 的 socket 错误在 WSAGetLastError()，不是 errno
  int err = Socket::lastError();
#if defined(_WIN32)
  if (err != WSAEINPROGRESS && err != WSAEWOULDBLOCK)
#else
  if (err != EINPROGRESS && err != EAGAIN && err != EWOULDBLOCK)
#endif
  {
    // 立即失败
    handleConnectFail_();
    return false;
  }

  // 非阻塞 connect：注册写事件，内核连上后可写
  connecting_ = true;
  std::weak_ptr<int> alive = alive_;
  PollHandler h;
  h.fd = sock_.fd();
  h.events = PollEvent::kWrite;
  h.onWrite = [this, alive]() {
    if (alive.expired()) {
      return; // 对象已析构，removeHandler 尚未生效，忽略本次派发
    }
    handleConnect();
  };
  h.onError = [this, alive]() {
    if (alive.expired()) {
      return;
    }
    // 先于 onWrite 把 connecting_ 置 false：同一批事件里
    // EPOLLERR|EPOLLOUT 同时就绪时，handleConnect 不会误判成功（3.3）
    connecting_ = false;
    cancelConnectTimer_();
    sock_.close();
    if (reconnect_.load(std::memory_order_relaxed)) {
      scheduleReconnect_();
    }
  };
  loop_->addHandler(h);

  // 建连超时（3.5）：基于 EventLoop 定时器，防止 SYN 黑洞永久 connecting_
  if (connectTimeoutMs_ > 0) {
    connectTimer_ = loop_->addTimer(connectTimeoutMs_, [this, alive]() {
      if (alive.expired()) {
        return;
      }
      if (!connecting_.load(std::memory_order_relaxed)) {
        return; // 已成功或已失败，超时定时器不再处理
      }
      connecting_ = false;
      connectTimer_ = 0;
      loop_->removeHandler(sock_.fd());
      sock_.close();
      if (reconnect_.load(std::memory_order_relaxed)) {
        scheduleReconnect_();
      }
    });
  }
  return true;
}

bool TcpClient::connect(const std::string &ip, int port) {
  // 记住主机名与端口：自动重连时重新解析（解析失败的重试才有意义，3.5）
  host_ = ip;
  hostPort_ = port;

  SocketAddress addr(ip, port);
  if (!addr.isValid()) {
    // ip 不是字面量地址，尝试域名解析
    auto list = SocketAddress::resolve(ip, port);
    if (list.empty()) {
      handleConnectFail_();
      return false;
    }
    addr = list.front();
  }
  return connect(addr);
}

void TcpClient::disconnect() {
  reconnect_ = false;
  if (retryTimer_ != 0) {
    loop_->cancelTimer(retryTimer_);
    retryTimer_ = 0;
  }
  cleanupConnection_();
}

void TcpClient::cleanupConnection_() {
  cancelConnectTimer_();
  // 用户主动重新 connect 时，取消尚在排队等待的重连定时器，
  // 避免新连接建立后旧的重试定时器再次触发 connect（3.4）
  if (retryTimer_ != 0) {
    loop_->cancelTimer(retryTimer_);
    retryTimer_ = 0;
  }

  if (sock_.isValid()) {
    loop_->removeHandler(sock_.fd());
    sock_.close();
  }

  // close() 会触发 closeCb_ 再次加 mtx_，所以先在锁内摘出来，锁外再 close
  TcpConnection::Ptr conn;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    conn = conn_;
    conn_.reset();
    connected_ = false;
    connecting_ = false;
  }
  if (conn) {
    conn->close();
  }
}

TcpConnection::Ptr TcpClient::connection() const {
  std::lock_guard<std::mutex> lk(mtx_);
  return conn_;
}

bool TcpClient::isConnected() const {
  return connected_.load(std::memory_order_relaxed);
}

void TcpClient::handleConnect() {
  // onError 先判定失败时会把 connecting_ 置 false，
  // 同批派发的 onWrite 不能再把 fd=-1 误判为连接成功（3.3）
  if (!connecting_.load(std::memory_order_relaxed)) {
    return;
  }
  connecting_ = false;
  cancelConnectTimer_();
  loop_->removeHandler(sock_.fd());

  // fd 必须仍然有效
  if (!sock_.isValid()) {
    handleConnectFail_();
    return;
  }

  // 检查连接结果（getsockopt SO_ERROR）
  int err = 0;
  socklen_t len = sizeof(err);
  if (!sock_.getOption(SOL_SOCKET, SO_ERROR, &err, &len) || err != 0) {
    handleConnectFail_();
    return;
  }

  // 成功，转成 TcpConnection
  Socket::FdType fd = sock_.release(); // 把所有权让出去
  auto conn = std::make_shared<TcpConnection>(fd, peer_, loop_);

  {
    std::lock_guard<std::mutex> lk(mtx_);
    conn_ = conn;
    connected_ = true;
  }

  conn->start();
  if (connectionCb_) {
    connectionCb_(conn);
  }

  // 放在用户回调之后追加：用户可能在里面 setCloseCallback，直接覆盖内部逻辑
  // 断线后按配置自动重连（3.4）
  conn->addCloseCallback(
      [this, alive = std::weak_ptr<int>(alive_)](TcpConnection::Ptr /*c*/) {
        if (alive.expired()) {
          return;
        }
        {
          std::lock_guard<std::mutex> lk(mtx_);
          connected_ = false;
          conn_.reset();
        }
        if (reconnect_.load(std::memory_order_relaxed)) {
          scheduleReconnect_();
        }
      });
}

void TcpClient::handleConnectFail_() {
  cancelConnectTimer_();
  connecting_ = false;
  if (sock_.isValid()) {
    loop_->removeHandler(sock_.fd());
    sock_.close();
  }
  if (reconnect_.load(std::memory_order_relaxed)) {
    scheduleReconnect_();
  }
}

void TcpClient::scheduleReconnect_() {
  if (retryTimer_ != 0) {
    loop_->cancelTimer(retryTimer_);
  }
  std::weak_ptr<int> alive = alive_;
  retryTimer_ = loop_->addTimer(reconnectIntervalMs_, [this, alive]() {
    retryTimer_ = 0;
    if (alive.expired()) {
      return;
    }
    if (!host_.empty()) {
      connect(host_, hostPort_); // 域名路径：重新解析
    } else {
      connect(peer_);
    }
  });
}

void TcpClient::cancelConnectTimer_() {
  if (connectTimer_ != 0) {
    loop_->cancelTimer(connectTimer_);
    connectTimer_ = 0;
  }
}

} // namespace yynet
