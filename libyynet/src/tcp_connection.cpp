/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   接管 fd：非阻塞 + TCP_NODELAY
 * @file    tcp_connection.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/tcp_connection.h"

#include <cerrno>
#include <cstring>
#include <utility>

#include "yynet/compat.h"

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

TcpConnection::TcpConnection(Socket::FdType fd, SocketAddress peer,
                             EventLoopBase *loop)
    : socket_(fd), peer_(std::move(peer)), loop_(loop) {
  // 接管 fd：非阻塞 + TCP_NODELAY
  socket_.setNonBlocking();
  socket_.setNoDelay();
  // macOS/QNX 等平台：SO_NOSIGPIPE 防 SIGPIPE；Linux/Windows 返回 true 不做事
  Socket::setNoSigpipe(socket_.fd());
}

TcpConnection::~TcpConnection() { close(); }

SocketAddress TcpConnection::localAddress() const {
  sockaddr_storage ss{};
  socklen_t ssLen = sizeof(ss);
  if (::getsockname(socket_.fd(), reinterpret_cast<sockaddr *>(&ss), &ssLen) !=
      0) {
    return SocketAddress();
  }
  return SocketAddress(reinterpret_cast<sockaddr *>(&ss), ssLen);
}

void TcpConnection::start() {
  connected_ = true;
  PollHandler h;
  h.fd = socket_.fd();
  h.events = PollEvent::kRead;
  h.onRead = [self = shared_from_this()]() { self->handleRead(); };
  h.onWrite = [self = shared_from_this()]() { self->handleWrite(); };
  h.onClose = [self = shared_from_this()]() { self->handleClose(); };
  h.onError = [self = shared_from_this()]() { self->handleError(); };
  loop_->addHandler(h);
}

void TcpConnection::send(const void *data, size_t len) {
  if (!connected_.load(std::memory_order_relaxed) || !data || len == 0) {
    return;
  }

  bool failed = false;
  bool overflow = false;
  {
    // send 可能被任意线程调用，与 loop 线程的 handleWrite 互斥
    std::lock_guard<std::mutex> lk(bufMtx_);

    // 直接写：如果 outputBuf_ 为空，优先先写一下能写多少
    if (outputBuf_.readableBytes() == 0) {
      ssize_t n = ::send(socket_.fd(), reinterpret_cast<const char *>(data),
                         static_cast<int>(len), Socket::defaultSendFlags());
      if (n < 0) {
        if (!Socket::isWouldBlock(Socket::lastError())) {
          failed = true; // 出锁后再关闭，避免持锁回调重入
        } else {
          // 内核缓冲满，走 outputBuf_
          n = 0;
        }
      }
      if (!failed) {
        if (static_cast<size_t>(n) == len) {
          return;
        }
        data = reinterpret_cast<const char *>(data) + n;
        len -= static_cast<size_t>(n);
      }
    }

    if (!failed) {
      outputBuf_.append(data, len);
      enableWriting_();

      // 背压：待发送数据超过高水位，视为对端消费过慢，关闭连接
      if (outputHighWaterMark_ > 0 &&
          outputBuf_.readableBytes() > outputHighWaterMark_) {
        overflow = true;
      }
    }
  }

  if (failed || overflow) {
    close();
  }
}

void TcpConnection::send(const std::string &s) { send(s.data(), s.size()); }

void TcpConnection::send(const Buffer &buf) {
  size_t n = buf.readableBytes();
  send(buf.peek(), n);
}

void TcpConnection::shutdown() {
  if (!connected_.load(std::memory_order_relaxed)) {
    return;
  }
#if defined(_WIN32)
  ::shutdown(socket_.fd(), SD_SEND);
#else
  ::shutdown(socket_.fd(), SHUT_WR);
#endif
}

void TcpConnection::close() {
  if (!connected_.load(std::memory_order_relaxed) && !socket_.isValid()) {
    return;
  }

  connected_ = false;
  if (loop_) {
    loop_->removeHandler(socket_.fd());
  }

  Socket fd = std::move(socket_); // 让 socket_ 先置空，fd 还在这里
  SocketAddress peer = std::move(peer_);
  loop_ = nullptr;

  // 调用回调（让调用方感知关闭），然后 fd 随局部对象析构关闭
  if (!closeCbs_.empty()) {
    auto cbs = closeCbs_; // 拷贝一份：回调里可能再次 set/追加
    if (auto self = weak_from_this().lock()) {
      for (auto &cb : cbs) {
        if (cb) {
          cb(self);
        }
      }
    } else {
      for (auto &cb : cbs) {
        if (cb) {
          cb(nullptr);
        }
      }
    }
  }
}

// ---- callbacks ----

void TcpConnection::handleRead() {
  char buf[4096];
  ssize_t n = 0;
  bool peerClosed = false;
  bool error = false;
  while (true) {
    n = ::recv(socket_.fd(), buf, sizeof(buf), 0);
    if (n > 0) {
      // inputBuf_ 仅 loop 线程读写，无需加锁（bufMtx_ 只保护 outputBuf_）
      inputBuf_.append(buf, static_cast<size_t>(n));
      continue;
    }
    if (n == 0) {
      // 对端关闭写方向（FIN）：本轮已读入 inputBuf_ 的尾部数据要先
      // 投递给消息回调，再关闭，否则丢最后一个分片（P0 缺陷 3.2）
      peerClosed = true;
      break;
    }
    // n < 0
    int err = Socket::lastError();
    if (Socket::isWouldBlock(err)) {
      break;
    }
    error = true;
    break;
  }

  // 触发 message 回调（FIN 尾包也走这里）。
  // 注意：回调在 bufMtx_ 锁外执行——用户回调里可能调 send()，
  // send 需要拿同一把锁，持锁回调会自死锁。
  if (messageCb_) {
    if (inputBuf_.readableBytes() > 0) {
      if (auto self = weak_from_this().lock()) {
        messageCb_(self, inputBuf_);
      }
    }
  }

  // 输入缓冲高水位：回调消费不掉（用户没 retrieve）则断开，防 OOM
  if (inputHighWaterMark_ > 0 &&
      inputBuf_.readableBytes() > inputHighWaterMark_) {
    peerClosed = true;
    error = false;
  }

  if (error) {
    handleError();
    return;
  }
  if (peerClosed) {
    handleClose();
  }
}

void TcpConnection::handleWrite() {
  ssize_t n = -1;
  bool drained = false;
  {
    std::lock_guard<std::mutex> lk(bufMtx_);
    if (!outputBuf_.readableBytes()) {
      drained = true;
    } else {
      n = ::send(socket_.fd(), outputBuf_.peek(),
                 static_cast<int>(outputBuf_.readableBytes()),
                 Socket::defaultSendFlags());
      if (n >= 0) {
        outputBuf_.retrieve(static_cast<size_t>(n));
        if (outputBuf_.readableBytes() == 0) {
          drained = true;
        }
      }
    }
    if (drained) {
      disableWriting_();
    }
  }

  if (n < 0 && !drained) {
    if (!Socket::isWouldBlock(Socket::lastError())) {
      handleError();
      return;
    }
    return; // EAGAIN，等下次可写
  }

  if (drained && writeDoneCb_) {
    if (auto self = weak_from_this().lock()) {
      writeDoneCb_(self);
    }
  }
}

void TcpConnection::handleClose() { close(); }

void TcpConnection::handleError() {
  // 打印一下错误（可选），然后关闭
  close();
}

// ---- helpers ----

void TcpConnection::enableWriting_() {
  if (writingEnabled_ || loop_ == nullptr) {
    return;
  }
  writingEnabled_ = true;
  loop_->updateHandler(socket_.fd(), PollEvent::kRead | PollEvent::kWrite);
}

void TcpConnection::disableWriting_() {
  if (!writingEnabled_ || loop_ == nullptr) {
    return;
  }
  writingEnabled_ = false;
  loop_->updateHandler(socket_.fd(), PollEvent::kRead);
}

} // namespace yynet
