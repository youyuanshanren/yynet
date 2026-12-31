/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   邮件模块（SMTP / IMAP）内部共享的阻塞 socket 与 TLS 收发辅助
 * @file    mail_net_util.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 1.2.0
 * @date    2026-12-31
 * **********************************************************************
 * @remarks
 *          仅供 libyynet/src 内部使用，不作为公开 API 安装。
 *          统一处理：IPv4/IPv6 多候选地址非阻塞建连（受 timeoutMs 约束）、
 *          部分写、MSG_NOSIGNAL、读写 deadline、OpenSSL 证书/SNI/主机名校验。
 ************************************************************************/

#pragma once

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include "yynet/socket.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#if defined(YYNET_HAVE_OPENSSL)
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

namespace yynet {
namespace maildetail {

inline int64_t steadyNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

inline bool closeFd(Socket::FdType fd) {
  if (fd == Socket::kInvalidFd) {
    return false;
  }
#if defined(_WIN32)
  return ::closesocket(fd) == 0;
#else
  return ::close(fd) == 0;
#endif
}

// 等待 socket 可读/可写，最多 timeoutMs 毫秒（<=0 表示非阻塞立即返回）
inline bool waitFd(Socket::FdType fd, bool write, int timeoutMs) {
  if (fd == Socket::kInvalidFd) {
    return false;
  }
#if defined(_WIN32)
  WSAPOLLFD pfd;
  pfd.fd = fd;
  pfd.events = static_cast<SHORT>(write ? POLLOUT : POLLIN);
  pfd.revents = 0;
  int r = ::WSAPoll(&pfd, 1, timeoutMs > 0 ? timeoutMs : 0);
#else
  struct pollfd pfd;
  pfd.fd = fd;
  pfd.events = static_cast<short>(write ? POLLOUT : POLLIN);
  pfd.revents = 0;
  int r = ::poll(&pfd, 1, timeoutMs > 0 ? timeoutMs : 0);
#endif
  return r > 0;
}

inline bool setSocketBlocking(Socket::FdType fd, bool blocking) {
#if defined(_WIN32)
  u_long mode = blocking ? 0UL : 1UL;
  return ::ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  if (blocking) {
    flags &= ~O_NONBLOCK;
  } else {
    flags |= O_NONBLOCK;
  }
  return ::fcntl(fd, F_SETFL, flags) == 0;
#endif
}

inline void setSocketTimeout(Socket::FdType fd, int timeoutMs) {
  if (timeoutMs <= 0) {
    timeoutMs = 10000;
  }
#if defined(_WIN32)
  DWORD tv = static_cast<DWORD>(timeoutMs);
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv),
               sizeof(tv));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&tv),
               sizeof(tv));
#else
  struct timeval tv;
  tv.tv_sec = timeoutMs / 1000;
  tv.tv_usec = (timeoutMs % 1000) * 1000;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

inline std::string lastSocketErrorText() {
  int err = Socket::lastError();
  return Socket::errorString(err);
}

// 解析域名（支持 IPv4/IPv6）并逐个尝试非阻塞 connect，总耗时受 timeoutMs 限制。
// 成功后 outSock 接管 fd（恢复阻塞模式并设置收发超时），失败返回 false。
inline bool connectTcp(const std::string &host, uint16_t port, int timeoutMs,
                       Socket &outSock, std::string &err) {
  if (timeoutMs <= 0) {
    timeoutMs = 10000;
  }
  outSock.close();
  const int64_t deadline = steadyNowMs() + timeoutMs;

  struct addrinfo hints;
  std::memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;

  struct addrinfo *res = nullptr;
  std::string portStr = std::to_string(port);
  int gai = ::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res);
  if (gai != 0 || !res) {
    err = "DNS resolution failed: " + host;
#if defined(_WIN32)
    if (gai != 0) {
      err += " (" + std::to_string(gai) + ")";
    }
#endif
    if (res) {
      ::freeaddrinfo(res);
    }
    return false;
  }

  std::string lastErr;
  for (struct addrinfo *ai = res; ai != nullptr; ai = ai->ai_next) {
    int64_t remain = deadline - steadyNowMs();
    if (remain <= 0) {
      lastErr = "connect timeout";
      break;
    }

    Socket cand(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (!cand.isValid()) {
      lastErr = "socket creation failed";
      continue;
    }
    cand.setNonBlocking();

    int rc = ::connect(cand.fd(), ai->ai_addr,
                       static_cast<socklen_t>(ai->ai_addrlen));
    if (rc != 0) {
      int e = Socket::lastError();
#if defined(_WIN32)
      bool inProgress = (e == WSAEWOULDBLOCK || e == WSAEINPROGRESS);
#else
      bool inProgress = (e == EINPROGRESS || e == EAGAIN || e == EWOULDBLOCK);
#endif
      if (!inProgress) {
        lastErr = Socket::errorString(e);
        continue;
      }
      int waitMs = static_cast<int>(deadline - steadyNowMs());
      if (waitMs <= 0 || !waitFd(cand.fd(), true, waitMs)) {
        lastErr = "connect timeout";
        continue;
      }
      int soError = 0;
      socklen_t slen = sizeof(soError);
      if (!cand.getOption(SOL_SOCKET, SO_ERROR, &soError, &slen) ||
          soError != 0) {
        lastErr = soError != 0 ? Socket::errorString(soError)
                               : "getsockopt(SO_ERROR) failed";
        continue;
      }
    }

    // 连接成功：恢复阻塞并配置超时
    setSocketBlocking(cand.fd(), true);
    setSocketTimeout(cand.fd(), timeoutMs);
    outSock = std::move(cand);
    ::freeaddrinfo(res);
    return true;
  }

  ::freeaddrinfo(res);
  err = "connect failed: " + host + ":" + portStr +
        (lastErr.empty() ? "" : " (" + lastErr + ")");
  return false;
}

// 明文 socket 发送完整缓冲区（处理部分写、EINTR、超时、SIGPIPE）
inline bool plainSendAll(Socket::FdType fd, const void *data, size_t len,
                         int timeoutMs, std::string &err) {
  const char *p = static_cast<const char *>(data);
  size_t off = 0;
  int64_t deadline = steadyNowMs() + (timeoutMs > 0 ? timeoutMs : 10000);

  while (off < len) {
    int64_t remain = deadline - steadyNowMs();
    if (remain <= 0 || !waitFd(fd, true, static_cast<int>(remain))) {
      err = "send timeout";
      return false;
    }
#if defined(_WIN32)
    int flags = 0;
#else
    int flags = MSG_NOSIGNAL;
#endif
    size_t chunk = (len - off > 65536) ? 65536 : (len - off);
    int n =
        static_cast<int>(::send(fd, p + off, static_cast<int>(chunk), flags));
    if (n > 0) {
      off += static_cast<size_t>(n);
      continue;
    }
    int e = Socket::lastError();
    if (n < 0 && Socket::isInterrupted(e)) {
      continue;
    }
    if (n < 0 && Socket::isWouldBlock(e)) {
      continue;
    }
    err = "send failed: " + Socket::errorString(e);
    return false;
  }
  return true;
}

// 明文 socket 读取数据（最多 len
// 字节），返回字节数；0=对端有序关闭，-1=超时/错误
inline int plainRecv(Socket::FdType fd, void *buf, size_t len, int timeoutMs,
                     std::string &err) {
  if (len == 0) {
    return 0;
  }
  int64_t deadline = steadyNowMs() + (timeoutMs > 0 ? timeoutMs : 10000);
  while (true) {
    int64_t remain = deadline - steadyNowMs();
    if (remain <= 0 || !waitFd(fd, false, static_cast<int>(remain))) {
      err = "receive timeout";
      return -1;
    }
    int n = static_cast<int>(
        ::recv(fd, static_cast<char *>(buf), static_cast<int>(len), 0));
    if (n > 0) {
      return n;
    }
    if (n == 0) {
      return 0;
    }
    int e = Socket::lastError();
    if (Socket::isInterrupted(e) || Socket::isWouldBlock(e)) {
      continue;
    }
    err = "receive failed: " + Socket::errorString(e);
    return -1;
  }
}

#if defined(YYNET_HAVE_OPENSSL)

// 释放 SSL/SSL_CTX（nullptr 安全）
inline void freeSsl(void *&sslPtr, void *&ctxPtr) {
  if (sslPtr) {
    SSL_free(static_cast<SSL *>(sslPtr));
    sslPtr = nullptr;
  }
  if (ctxPtr) {
    SSL_CTX_free(static_cast<SSL_CTX *>(ctxPtr));
    ctxPtr = nullptr;
  }
}

// 加载系统常见 CA bundle 兜底路径（当 OpenSSL 编译默认路径不含 CA 时）
inline void loadFallbackCaBundles(SSL_CTX *ctx) {
  static const char *paths[] = {
      "/etc/ssl/certs/ca-certificates.crt",
      "/etc/pki/tls/certs/ca-bundle.crt",
      "/etc/ssl/ca-bundle.pem",
      "/etc/ssl/cert.pem",
      "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
  };
  for (const char *p : paths) {
    SSL_CTX_load_verify_locations(ctx, p, nullptr);
  }
}

inline bool isIpLiteral(const std::string &host) {
  struct in_addr a4;
  struct in6_addr a6;
  return ::inet_pton(AF_INET, host.c_str(), &a4) == 1 ||
         ::inet_pton(AF_INET6, host.c_str(), &a6) == 1;
}

inline std::string sslLastErrorText(SSL *ssl, int ret, const char *fallback) {
  (void)ret;
  unsigned long e = ERR_get_error();
  if (e != 0) {
    const char *s = ERR_reason_error_string(e);
    std::string msg = s ? s : ERR_error_string(e, nullptr);
    if (msg.empty()) {
      return fallback;
    }
    return msg;
  }
  long vr = SSL_get_verify_result(ssl);
  if (vr != X509_V_OK) {
    return std::string("certificate verify failed: ") +
           X509_verify_cert_error_string(vr);
  }
  return fallback;
}

// 执行 SSL/TLS 握手，开启证书链 + 主机名/IP SAN 校验与 SNI
inline bool tlsHandshake(void *&ctxOut, void *&sslOut, Socket::FdType fd,
                         const std::string &host, int timeoutMs,
                         std::string &err) {
  freeSsl(sslOut, ctxOut);

  SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
  if (!ctx) {
    err = "SSL_CTX_new failed";
    return false;
  }
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
  if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
    loadFallbackCaBundles(ctx);
  } else {
    // 即使默认目录存在，也补充常见 bundle，避免自定义 OpenSSL 默认路径为空
    loadFallbackCaBundles(ctx);
  }

  SSL *ssl = SSL_new(ctx);
  if (!ssl) {
    SSL_CTX_free(ctx);
    err = "SSL_new failed";
    return false;
  }
  SSL_set_mode(ssl, SSL_MODE_AUTO_RETRY);
  if (SSL_set_fd(ssl, static_cast<int>(fd)) != 1) {
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    err = "SSL_set_fd failed";
    return false;
  }

  // SNI（IP 字面量无需发送 SNI）
  if (!isIpLiteral(host)) {
    SSL_set_tlsext_host_name(ssl, host.c_str());
  }

  // 证书链校验由 SSL_CTX_set_verify(SSL_VERIFY_PEER) 负责；
  // 主机名 / IP SAN 校验在握手成功后统一用 X509_check_host / X509_check_ip_asc
  // 完成（兼容 OpenSSL 1.0.2~3.x）。

  // 非阻塞式驱动 SSL_connect，确保受 timeoutMs 控制
  setSocketBlocking(fd, false);
  int64_t deadline = steadyNowMs() + (timeoutMs > 0 ? timeoutMs : 10000);
  bool ok = false;
  while (true) {
    ERR_clear_error();
    int r = SSL_connect(ssl);
    if (r == 1) {
      ok = true;
      break;
    }
    int se = SSL_get_error(ssl, r);
    if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE) {
      int64_t remain = deadline - steadyNowMs();
      if (remain <= 0 ||
          !waitFd(fd, se == SSL_ERROR_WANT_WRITE, static_cast<int>(remain))) {
        err = "SSL_connect timeout";
        break;
      }
      continue;
    }
    err = "SSL handshake failed: " + sslLastErrorText(ssl, r, "unknown error");
    break;
  }

  setSocketBlocking(fd, true);
  setSocketTimeout(fd, timeoutMs);

  if (!ok) {
    // 低版本 OpenSSL 或非 OpenSSL 1.1+ 环境下补做主机名检查
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    return false;
  }

  // 校验证书主机名 / IP SAN
  X509 *cert = SSL_get_peer_certificate(ssl);
  if (!cert) {
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    err = "TLS handshake returned no peer certificate";
    return false;
  }
  int hostOk = 0;
  if (isIpLiteral(host)) {
    hostOk = X509_check_ip_asc(cert, host.c_str(), 0);
  } else {
    hostOk = X509_check_host(cert, host.c_str(), 0, 0, nullptr);
  }
  X509_free(cert);
  if (hostOk != 1) {
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    err = "TLS certificate hostname/IP verification failed for " + host;
    return false;
  }

  ctxOut = static_cast<void *>(ctx);
  sslOut = static_cast<void *>(ssl);
  return true;
}

inline bool tlsSendAll(void *sslPtr, Socket::FdType fd, const void *data,
                       size_t len, int timeoutMs, std::string &err) {
  SSL *ssl = static_cast<SSL *>(sslPtr);
  if (!ssl) {
    return plainSendAll(fd, data, len, timeoutMs, err);
  }
  const char *p = static_cast<const char *>(data);
  size_t off = 0;
  int timeout = (timeoutMs > 0 ? timeoutMs : 10000);
  int64_t deadline = steadyNowMs() + timeout;
  bool nonblockSet = false;

  while (off < len) {
    int64_t remain = deadline - steadyNowMs();
    if (remain <= 0) {
      if (nonblockSet) {
        setSocketBlocking(fd, true);
      }
      err = "SSL_write timeout";
      return false;
    }
    if (!nonblockSet) {
      setSocketBlocking(fd, false);
      nonblockSet = true;
    }
    ERR_clear_error();
    size_t chunk = (len - off > 16384) ? 16384 : (len - off);
    int r = SSL_write(ssl, p + off, static_cast<int>(chunk));
    if (r > 0) {
      off += static_cast<size_t>(r);
      continue;
    }
    int se = SSL_get_error(ssl, r);
    if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE) {
      if (!waitFd(fd, se == SSL_ERROR_WANT_WRITE, static_cast<int>(remain))) {
        if (nonblockSet) {
          setSocketBlocking(fd, true);
        }
        err = "SSL_write timeout";
        return false;
      }
      continue;
    }
    if (nonblockSet) {
      setSocketBlocking(fd, true);
    }
    err = "SSL_write failed: " + sslLastErrorText(ssl, r, "connection closed");
    return false;
  }

  if (nonblockSet) {
    setSocketBlocking(fd, true);
  }
  return true;
}

// 返回 >0 字节数；0=TLS close_notify；负值=超时/错误
inline int tlsRecv(void *sslPtr, Socket::FdType fd, void *buf, size_t len,
                   int timeoutMs, std::string &err) {
  SSL *ssl = static_cast<SSL *>(sslPtr);
  if (!ssl) {
    return plainRecv(fd, buf, len, timeoutMs, err);
  }
  if (len == 0) {
    return 0;
  }
  int timeout = (timeoutMs > 0 ? timeoutMs : 10000);
  int64_t deadline = steadyNowMs() + timeout;
  setSocketBlocking(fd, false);

  while (true) {
    ERR_clear_error();
    size_t chunk = len > 16384 ? 16384 : len;
    int r = SSL_read(ssl, buf, static_cast<int>(chunk));
    if (r > 0) {
      setSocketBlocking(fd, true);
      return r;
    }
    int se = SSL_get_error(ssl, r);
    if (se == SSL_ERROR_ZERO_RETURN) {
      setSocketBlocking(fd, true);
      return 0;
    }
    if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE) {
      int64_t remain = deadline - steadyNowMs();
      if (remain <= 0 ||
          !waitFd(fd, se == SSL_ERROR_WANT_WRITE, static_cast<int>(remain))) {
        setSocketBlocking(fd, true);
        err = "receive timeout";
        return -1;
      }
      continue;
    }
    setSocketBlocking(fd, true);
    err = "SSL_read failed: " + sslLastErrorText(ssl, r, "connection closed");
    return -1;
  }
}

#endif // YYNET_HAVE_OPENSSL

// 统一收发入口：ssl 非空且编译开启 OpenSSL 时走 TLS，否则走明文
inline bool sendAll(Socket::FdType fd, void *ssl, const void *data, size_t len,
                    int timeoutMs, std::string &err) {
#if defined(YYNET_HAVE_OPENSSL)
  if (ssl) {
    return tlsSendAll(ssl, fd, data, len, timeoutMs, err);
  }
#else
  (void)ssl;
#endif
  return plainSendAll(fd, data, len, timeoutMs, err);
}

// 返回 >0 字节数；0=对端关闭；-1=超时或错误（err 填充原因）
inline int recvSome(Socket::FdType fd, void *ssl, void *buf, size_t len,
                    int timeoutMs, std::string &err) {
#if defined(YYNET_HAVE_OPENSSL)
  if (ssl) {
    return tlsRecv(ssl, fd, buf, len, timeoutMs, err);
  }
#else
  (void)ssl;
#endif
  return plainRecv(fd, buf, len, timeoutMs, err);
}

} // namespace maildetail
} // namespace yynet
