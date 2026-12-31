/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   Windows 无 UDS stub
 * @file    unix_socket.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/unix_socket.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <utility>

#if defined(_WIN32)
// Windows 无 UDS stub
#include <windows.h>
#include <winsock2.h>
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace yynet {

namespace {
#if defined(_WIN32)
// Windows 没有 stat dev/ino 可比对的可靠方案，直接按创建标志清理
bool sameSocketFile(const std::string &, uint64_t, uint64_t) { return true; }
void recordSocketFileStat(const std::string &, uint64_t &, uint64_t &) {}
#else
// 记录 socket 文件的 dev/ino，供 close 时比对（防误删他人重建的同名文件）
void recordSocketFileStat(const std::string &path, uint64_t &dev,
                          uint64_t &ino) {
  struct stat st{};
  if (::stat(path.c_str(), &st) == 0) {
    dev = static_cast<uint64_t>(st.st_dev);
    ino = static_cast<uint64_t>(st.st_ino);
  } else {
    dev = 0;
    ino = 0;
  }
}

bool sameSocketFile(const std::string &path, uint64_t dev, uint64_t ino) {
  if (dev == 0 && ino == 0) {
    return false;
  }
  struct stat st{};
  if (::stat(path.c_str(), &st) != 0) {
    return false;
  }
  return dev == static_cast<uint64_t>(st.st_dev) &&
         ino == static_cast<uint64_t>(st.st_ino);
}
#endif

// 从 sockaddr_un 取出 NUL 结尾安全的路径字符串（3.11：防越界读）
std::string safeSunPath(const sockaddr_un &sa) {
  return std::string(sa.sun_path, strnlen(sa.sun_path, sizeof(sa.sun_path)));
}
} // namespace

UnixSocket::UnixSocket(Type type)
    : type_(type), fd_(AF_UNIX, static_cast<int>(type), 0) {
  // macOS/QNX 等平台：SO_NOSIGPIPE 防 SIGPIPE；Linux/Windows 返回 true 不做事
  Socket::setNoSigpipe(fd_.fd());
}

UnixSocket::UnixSocket(Socket &&sock, const std::string &peerPath,
                       bool connected)
    : type_(Type::Stream), fd_(std::move(sock)), peerPath_(peerPath),
      connected_(connected) {
  Socket::setNoSigpipe(fd_.fd());
}

UnixSocket::~UnixSocket() { close(); }

UnixSocket::UnixSocket(UnixSocket &&o) noexcept
    : type_(o.type_), fd_(std::move(o.fd_)), path_(std::move(o.path_)),
      peerPath_(std::move(o.peerPath_)), listening_(o.listening_),
      connected_(o.connected_), ownPath_(o.ownPath_), pathDev_(o.pathDev_),
      pathIno_(o.pathIno_) {
  o.listening_ = false;
  o.connected_ = false;
  o.ownPath_ = false;
}

UnixSocket &UnixSocket::operator=(UnixSocket &&o) noexcept {
  if (this != &o) {
    close();
    type_ = o.type_;
    fd_ = std::move(o.fd_);
    path_ = std::move(o.path_);
    peerPath_ = std::move(o.peerPath_);
    listening_ = o.listening_;
    connected_ = o.connected_;
    ownPath_ = o.ownPath_;
    pathDev_ = o.pathDev_;
    pathIno_ = o.pathIno_;
    o.listening_ = false;
    o.connected_ = false;
    o.ownPath_ = false;
  }
  return *this;
}

bool UnixSocket::listen(const std::string &path, int backlog) {
  // 限制 sun_path 长度，超长直接失败（拒绝静默截断，3.11）
#if defined(_WIN32)
  sockaddr_un sa{};
  sa.sun_family = AF_UNIX;
  size_t maxLen = sizeof(sa.sun_path) - 1;
  if (path.size() > maxLen) {
    return false;
  }
  std::memcpy(sa.sun_path, path.data(), path.size());
  sa.sun_path[path.size()] = '\0';
  socklen_t len =
      static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.size() + 1);

  path_ = path;
  ownPath_ = false;
  // Windows 10 1803+ 的 AF_UNIX：bind 要求文件不存在（WSAEADDRINUSE 10048），
  // 且磁盘上会真实创建套接字文件，因此 bind 前删除同名旧文件
  ::DeleteFileA(path.c_str());

  if (::bind(fd_.fd(), reinterpret_cast<sockaddr *>(&sa), len) < 0) {
    return false;
  }
  if (::listen(fd_.fd(), backlog) < 0) {
    return false;
  }

  ownPath_ = true; // bind 成功：文件由本进程创建，close 时负责清理
  listening_ = true;
  return true;
#else
  sockaddr_un sa{};
  sa.sun_family = AF_UNIX;
  size_t maxLen = sizeof(sa.sun_path) - 1;
  if (path.size() > maxLen) {
    return false;
  }
  std::memcpy(sa.sun_path, path.data(), path.size());
  sa.sun_path[path.size()] = '\0';
  socklen_t len =
      static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.size() + 1);

  path_ = path;
  ownPath_ = false;
  // 不预先 unlink：路径已存在时 bind 直接失败（EADDRINUSE），
  // 避免误删其他进程正在使用的活跃 socket 或普通文件（3.11）
  if (::bind(fd_.fd(), reinterpret_cast<sockaddr *>(&sa), len) < 0) {
    return false;
  }
  if (::listen(fd_.fd(), backlog) < 0) {
    return false;
  }

  // bind 成功：记录文件 stat，标记为本进程创建，close 时安全清理
  recordSocketFileStat(path_, pathDev_, pathIno_);
  ownPath_ = true;
  listening_ = true;
  return true;
#endif
}

UnixSocket UnixSocket::accept() {
  UnixSocket out;
  if (!accept(out)) {
    throw std::runtime_error("UnixSocket::accept failed");
  }
  return out;
}

bool UnixSocket::accept(UnixSocket &out) {
#if defined(_WIN32)
  sockaddr_un sa{};
  socklen_t len = sizeof(sa);
  Socket::FdType c =
      ::accept(fd_.fd(), reinterpret_cast<sockaddr *>(&sa), &len);
  if (c == Socket::kInvalidFd) {
    return false;
  }
  Socket sock(c);
  out = UnixSocket(std::move(sock), safeSunPath(sa), true);
  return true;
#else
  sockaddr_un sa{};
  socklen_t len = sizeof(sa);
  int c = ::accept(fd_.fd(), reinterpret_cast<sockaddr *>(&sa), &len);
  if (c < 0) {
    return false;
  }
  Socket sock(c);
  out = UnixSocket(std::move(sock), safeSunPath(sa), true);
  return true;
#endif
}

bool UnixSocket::accept(int &outFd) {
#if defined(_WIN32)
  Socket::FdType c = ::accept(fd_.fd(), nullptr, nullptr);
  if (c == Socket::kInvalidFd) {
    return false;
  }
  outFd = static_cast<int>(c);
  return true;
#else
  outFd = ::accept(fd_.fd(), nullptr, nullptr);
  return outFd >= 0;
#endif
}

bool UnixSocket::connect(const std::string &path) {
  sockaddr_un sa{};
  sa.sun_family = AF_UNIX;
  size_t maxLen = sizeof(sa.sun_path) - 1;
  if (path.size() > maxLen) {
    return false;
  }
  std::memcpy(sa.sun_path, path.data(), path.size());
  sa.sun_path[path.size()] = '\0';

  socklen_t len =
      static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.size() + 1);
#if defined(_WIN32)
  if (::connect(fd_.fd(), reinterpret_cast<sockaddr *>(&sa), len) < 0) {
    return false;
  }
#else
  if (::connect(fd_.fd(), reinterpret_cast<sockaddr *>(&sa), len) < 0) {
    return false;
  }
#endif

  peerPath_ = path;
  connected_ = true;
  return true;
}

ssize_t UnixSocket::send(const void *data, size_t len) {
  // MSG_NOSIGNAL（Linux/QNX）防 SIGPIPE；Windows/macOS 标志为 0
  // （macOS 已在构造时设置 SO_NOSIGPIPE）
#if defined(_WIN32)
  int n = ::send(fd_.fd(), reinterpret_cast<const char *>(data),
                 static_cast<int>(len), Socket::defaultSendFlags());
  return n < 0 ? -1 : static_cast<ssize_t>(n);
#else
  return ::send(fd_.fd(), reinterpret_cast<const char *>(data),
                static_cast<int>(len), Socket::defaultSendFlags());
#endif
}

ssize_t UnixSocket::recv(void *buf, size_t maxLen) {
#if defined(_WIN32)
  int n = ::recv(fd_.fd(), reinterpret_cast<char *>(buf),
                 static_cast<int>(maxLen), 0);
  return n < 0 ? -1 : static_cast<ssize_t>(n);
#else
  return ::recv(fd_.fd(), reinterpret_cast<char *>(buf),
                static_cast<int>(maxLen), 0);
#endif
}

void UnixSocket::close() {
  if (fd_.isValid()) {
    // 仅清理本进程 bind 创建的 socket 文件，且路径未被他人重建时才
    // unlink，避免误删活跃 socket 或普通文件（3.11）
    if (ownPath_ && !path_.empty()) {
#if defined(_WIN32)
      ::DeleteFileA(path_.c_str());
#else
      if (sameSocketFile(path_, pathDev_, pathIno_)) {
        ::unlink(path_.c_str());
      }
#endif
    }
    fd_.close();
  }
  listening_ = false;
  connected_ = false;
  ownPath_ = false;
  pathDev_ = 0;
  pathIno_ = 0;
}

} // namespace yynet
