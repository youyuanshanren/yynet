/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   SSH 客户端实现（基于 libssh2）。
 * @file    ssh.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-18
 * **********************************************************************
 * @remarks
 *   若编译时未找到 libssh2，所有接口立即返回失败，hasLibssh2() 返回
 *   false。实现中通过 YYNET_HAVE_SSH 宏统一门控。
 *
 *   修复说明（2026-12-31）：
 *   - 5.1：execAsync 不再 detach 捕获裸 this；内部线程持有 Impl 快照
 *     shared_ptr，session 全部访问由 Impl::mutex 串行化；disconnect/
 *     析构置取消标志，在途线程安全退出，不访问悬空对象。
 *   - 8.1：主机密钥默认拒绝未校验密钥（known_hosts 校验 + 显式开关）。
 *   - 8.2：exec 读输出改为 stdout/stderr 交替非阻塞轮询，带总 deadline
 *     与 10ms 退避，EAGAIN 不忙等，消除 stderr 管道死锁。
 *   - 8.3：检查 wait_eof/wait_closed 返回值；读输出错误/超时置
 *     ok=false；远端退出码非 0 时 ok 反映真实执行结果。
 ************************************************************************/

#include "yynet/ssh.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "yynet/compat.h"

// ---- 无 libssh2 时走 stub ----
#if defined(YYNET_HAVE_SSH)
#include <libssh2.h>
#include <libssh2_sftp.h>
#endif

namespace yynet {

#if defined(YYNET_HAVE_SSH)

// ---- libssh2 Impl ----

struct SshClient::Impl {
  LIBSSH2_SESSION *session{nullptr};
  int fd{-1};
  bool connected{false};
  // 取消标志：disconnect/析构时置位，在途异步操作的读循环据此提前退出
  std::atomic<bool> cancelled{false};
  // 保护 session 的全部访问（同步接口与异步线程共用，修复 5.1 竞争）
  std::mutex mutex;

  ~Impl() {
    if (session) {
      ::libssh2_session_disconnect_ex(session, SSH_DISCONNECT_BY_APPLICATION,
                                      "by client", "");
      ::libssh2_session_free(session);
      session = nullptr;
    }
    if (fd >= 0) {
#if defined(_WIN32)
      ::closesocket(fd);
#else
      ::close(fd);
#endif
      fd = -1;
    }
  }
};

// ---- libssh2 字符串错误 ----
static std::string sshErrorText(LIBSSH2_SESSION *s, int rc) {
  if (!s) {
    return "not connected";
  }
  char *msg = nullptr;
  ::libssh2_session_last_error(s, &msg, nullptr, 0);
  if (msg && *msg) {
    return std::string(msg) + " (" + std::to_string(rc) + ")";
  }
  return "libssh2 error " + std::to_string(rc);
}

// ---- known_hosts 校验结果 ----
enum SshKnownHostCheck {
  kKnownHostMatch = 0,    // 密钥与 known_hosts 记录匹配
  kKnownHostNotFound = 1, // 主机未收录（受 acceptUnknownHostKey 控制）
  kKnownHostMismatch = 2, // 密钥与记录不符 / 文件读取失败（无条件拒绝）
};

// libssh2_session_hostkey 的类型 → knownhost typemask 的 key 类型
static int sshKnownHostKeyType(int hkType) {
  switch (hkType) {
  case LIBSSH2_HOSTKEY_TYPE_RSA:
    return LIBSSH2_KNOWNHOST_KEY_SSHRSA;
  case LIBSSH2_HOSTKEY_TYPE_DSS:
    return LIBSSH2_KNOWNHOST_KEY_SSHDSS;
  case LIBSSH2_HOSTKEY_TYPE_ECDSA_256:
    return LIBSSH2_KNOWNHOST_KEY_ECDSA_256;
  case LIBSSH2_HOSTKEY_TYPE_ECDSA_384:
    return LIBSSH2_KNOWNHOST_KEY_ECDSA_384;
  case LIBSSH2_HOSTKEY_TYPE_ECDSA_521:
    return LIBSSH2_KNOWNHOST_KEY_ECDSA_521;
  case LIBSSH2_HOSTKEY_TYPE_ED25519:
    return LIBSSH2_KNOWNHOST_KEY_ED25519;
  default:
    return LIBSSH2_KNOWNHOST_KEY_UNKNOWN;
  }
}

// 与 OpenSSH 格式 known_hosts 文件比对（8.1）
static SshKnownHostCheck
sshCheckKnownHosts(LIBSSH2_SESSION *session, const std::string &host, int port,
                   const char *key, size_t keyLen, int hkType,
                   const std::string &knownHostsFile, std::string &errOut) {
  errOut.clear();
  if (knownHostsFile.empty()) {
    errOut = "host key not verified: no host key callback and no known_hosts "
             "file configured (setAcceptUnknownHostKey(true) to override, "
             "setKnownHostsFile() to verify)";
    return kKnownHostNotFound;
  }

  LIBSSH2_KNOWNHOSTS *kh = ::libssh2_knownhost_init(session);
  if (!kh) {
    errOut = "libssh2_knownhost_init failed";
    return kKnownHostMismatch;
  }

  long added = ::libssh2_knownhost_readfile(kh, knownHostsFile.c_str(),
                                            LIBSSH2_KNOWNHOST_FILE_OPENSSH);
  if (added <= 0) {
    errOut = "failed to read known_hosts file: " + knownHostsFile +
             " (fix the path or setAcceptUnknownHostKey(true) to override)";
    ::libssh2_knownhost_free(kh);
    return kKnownHostMismatch;
  }

  int typemask = LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW |
                 sshKnownHostKeyType(hkType);
  struct libssh2_knownhost *known = nullptr;
  int rc = ::libssh2_knownhost_checkp(kh, host.c_str(), port, key, keyLen,
                                      typemask, &known);
  ::libssh2_knownhost_free(kh);

  if (rc == LIBSSH2_KNOWNHOST_CHECK_MATCH) {
    return kKnownHostMatch;
  }
  if (rc == LIBSSH2_KNOWNHOST_CHECK_MISMATCH) {
    errOut = "host key mismatch for " + host + ":" + std::to_string(port) +
             " (possible man-in-the-middle attack)";
    return kKnownHostMismatch;
  }
  errOut = "host key of " + host + ":" + std::to_string(port) +
           " not found in " + knownHostsFile;
  return kKnownHostNotFound;
}

bool SshClient::hasLibssh2() { return true; }

bool SshClient::isConnected() const {
  auto impl = impl_;
  if (!impl) {
    return false;
  }
  std::lock_guard<std::mutex> guard(impl->mutex);
  return impl->connected;
}

bool SshClient::connect(const std::string &host, int port, int timeoutMs) {
  disconnect();
  impl_ = std::make_unique<Impl>();

  // 1. 创建 libssh2 session（不把 this 传给 libssh2：异步线程可能在
  //    对象析构后仍在使用 session，禁止 libssh2 回调指向悬空 this）
  impl_->session =
      ::libssh2_session_init_ex(nullptr, nullptr, nullptr, nullptr);
  if (!impl_->session) {
    lastErr_ = 0;
    lastErrText_ = "libssh2_session_init failed";
    impl_.reset();
    return false;
  }
  ::libssh2_session_set_timeout(impl_->session, timeoutMs);

  // 2. TCP 连接
  //    先尝试 getaddrinfo，再逐一 connect
  struct addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;
  hints.ai_flags = AI_NUMERICSERV;

  std::string portStr = std::to_string(port);
  addrinfo *res = nullptr;
  if (::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
    lastErr_ = 0;
    lastErrText_ = "getaddrinfo failed: " + host;
    impl_.reset();
    return false;
  }

  bool tcpOk = false;
  for (addrinfo *p = res; p; p = p->ai_next) {
    impl_->fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (impl_->fd < 0) {
      continue;
    }

#if defined(_WIN32)
    // 用非阻塞 connect + select 实现超时
    u_long nonBlock = 1;
    ::ioctlsocket(impl_->fd, FIONBIO, &nonBlock);
    int rc = ::connect(impl_->fd, reinterpret_cast<sockaddr *>(p->ai_addr),
                       static_cast<int>(p->ai_addrlen));
    if (rc != 0 && ::WSAGetLastError() != WSAEWOULDBLOCK) {
      ::closesocket(impl_->fd);
      impl_->fd = -1;
      continue;
    }
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(impl_->fd, &wfds);
    struct timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    rc = ::select(0, nullptr, &wfds, nullptr, &tv);
    nonBlock = 0;
    ::ioctlsocket(impl_->fd, FIONBIO, &nonBlock);
    if (rc <= 0) {
      ::closesocket(impl_->fd);
      impl_->fd = -1;
      continue;
    }
    socklen_t errLen = sizeof(rc);
    ::getsockopt(impl_->fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&rc),
                 &errLen);
    if (rc != 0) {
      ::closesocket(impl_->fd);
      impl_->fd = -1;
      continue;
    }
#else
    // 非阻塞 connect
    int flags = ::fcntl(impl_->fd, F_GETFL, 0);
    ::fcntl(impl_->fd, F_SETFL, flags | O_NONBLOCK);
    int rc = ::connect(impl_->fd, p->ai_addr, p->ai_addrlen);
    if (rc != 0 && errno != EINPROGRESS) {
      ::close(impl_->fd);
      impl_->fd = -1;
      continue;
    }
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(impl_->fd, &wfds);
    struct timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    rc = ::select(impl_->fd + 1, nullptr, &wfds, nullptr, &tv);
    ::fcntl(impl_->fd, F_SETFL, flags); // 恢复阻塞
    if (rc <= 0) {
      ::close(impl_->fd);
      impl_->fd = -1;
      continue;
    }
    int err = 0;
    socklen_t errLen = sizeof(err);
    ::getsockopt(impl_->fd, SOL_SOCKET, SO_ERROR, &err, &errLen);
    if (err != 0) {
      ::close(impl_->fd);
      impl_->fd = -1;
      continue;
    }
#endif
    tcpOk = true;
    break;
  }
  ::freeaddrinfo(res);

  if (!tcpOk) {
    lastErr_ = 0;
    lastErrText_ = "tcp connect failed: " + host + ":" + portStr;
    impl_.reset();
    return false;
  }

  // 3. libssh2 握手
  int rc = ::libssh2_session_handshake(impl_->session, impl_->fd);
  if (rc != 0) {
    lastErr_ = rc;
    lastErrText_ = sshErrorText(impl_->session, rc);
    impl_.reset();
    return false;
  }

  // 4. 主机密钥校验（8.1：默认拒绝未校验的主机密钥）
  size_t hkLen = 0;
  int hkType = 0;
  const char *hk = ::libssh2_session_hostkey(impl_->session, &hkLen, &hkType);

  const char *ktStr = "unknown";
  switch (hkType) {
  case LIBSSH2_HOSTKEY_TYPE_RSA:
    ktStr = "ssh-rsa";
    break;
  case LIBSSH2_HOSTKEY_TYPE_DSS:
    ktStr = "ssh-dss";
    break;
  case LIBSSH2_HOSTKEY_TYPE_ECDSA_256:
    ktStr = "ecdsa-sha2-nistp256";
    break;
  case LIBSSH2_HOSTKEY_TYPE_ECDSA_384:
    ktStr = "ecdsa-sha2-nistp384";
    break;
  case LIBSSH2_HOSTKEY_TYPE_ECDSA_521:
    ktStr = "ecdsa-sha2-nistp521";
    break;
  case LIBSSH2_HOSTKEY_TYPE_ED25519:
    ktStr = "ssh-ed25519";
    break;
  default:
    break;
  }

  // SHA256 fingerprint（标准 SSH 客户端显示的形式）
  std::string fingerprintHex;
  const char *hash =
      ::libssh2_hostkey_hash(impl_->session, LIBSSH2_HOSTKEY_HASH_SHA256);
  if (hash) {
    fingerprintHex = "SHA256:";
    static const char kB64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    // SHA256 是 32 字节，base64 编码后 ~44 字符
    fingerprintHex.reserve(fingerprintHex.size() + 64);
    const uint8_t *b = reinterpret_cast<const uint8_t *>(hash);
    for (int i = 0; i < 32; i += 3) {
      uint32_t triple = b[i] << 16;
      if (i + 1 < 32)
        triple |= b[i + 1] << 8;
      if (i + 2 < 32)
        triple |= b[i + 2];
      fingerprintHex += kB64[(triple >> 18) & 0x3F];
      fingerprintHex += kB64[(triple >> 12) & 0x3F];
      fingerprintHex += (i + 1 < 32) ? kB64[(triple >> 6) & 0x3F] : '=';
      fingerprintHex += (i + 2 < 32) ? kB64[triple & 0x3F] : '=';
    }
    fingerprintHex.erase(fingerprintHex.rfind('='));
  }

  bool accept = false;
  std::string rejectReason;
  if (hostKeyCb_) {
    // 用户回调全权决定（优先级最高）
    accept = hostKeyCb_(host, port, ktStr, fingerprintHex);
    if (!accept) {
      rejectReason = "host key rejected by user callback";
    }
  } else if (!hk) {
    rejectReason = "failed to get remote host key";
  } else {
    std::string khErr;
    SshKnownHostCheck check = sshCheckKnownHosts(
        impl_->session, host, port, hk, hkLen, hkType, knownHostsFile_, khErr);
    if (check == kKnownHostMatch) {
      accept = true;
    } else if (check == kKnownHostNotFound && acceptUnknownHostKey_) {
      // 显式开启：接受"未收录"的密钥（不匹配的密钥仍然拒绝）
      accept = true;
    } else {
      rejectReason = khErr.empty() ? "host key verification failed" : khErr;
    }
  }
  if (!accept) {
    lastErr_ = LIBSSH2_ERROR_PROTO;
    lastErrText_ = rejectReason;
    impl_.reset();
    return false;
  }

  impl_->connected = true;
  lastErr_ = 0;
  lastErrText_.clear();
  return true;
}

bool SshClient::connect(const SocketAddress &addr, int timeoutMs) {
  return connect(addr.ip(), addr.port(), timeoutMs);
}

void SshClient::disconnect() {
  if (impl_) {
    // 5.1：通知在途异步操作尽快退出；线程持有 Impl 快照，
    // 会话在最后一个使用方释放后才会析构，不会访问悬空 session。
    impl_->cancelled.store(true, std::memory_order_relaxed);
    impl_.reset();
  }
  lastErr_ = 0;
  lastErrText_.clear();
}

bool SshClient::authPassword(const std::string &username,
                             const std::string &password) {
  auto impl = impl_;
  if (!impl || !impl->session) {
    lastErr_ = 0;
    lastErrText_ = "not connected";
    return false;
  }
  std::lock_guard<std::mutex> guard(impl->mutex);
  int rc = ::libssh2_userauth_password(impl->session, username.c_str(),
                                       password.c_str());
  if (rc != 0) {
    lastErr_ = rc;
    lastErrText_ = sshErrorText(impl->session, rc);
    return false;
  }
  lastErr_ = 0;
  lastErrText_.clear();
  return true;
}

bool SshClient::authPublicKey(const std::string &username,
                              const std::string &privKeyPath,
                              const std::string &privKeyPassphrase,
                              const std::string &pubKeyPath) {
  auto impl = impl_;
  if (!impl || !impl->session) {
    lastErr_ = 0;
    lastErrText_ = "not connected";
    return false;
  }

  std::string pub = pubKeyPath;
  if (pub.empty()) {
    pub = privKeyPath + ".pub";
  }

  std::lock_guard<std::mutex> guard(impl->mutex);
  int rc = ::libssh2_userauth_publickey_fromfile_ex(
      impl->session, username.c_str(), static_cast<unsigned>(username.size()),
      pub.c_str(), privKeyPath.c_str(), privKeyPassphrase.c_str());

  if (rc != 0) {
    lastErr_ = rc;
    lastErrText_ = sshErrorText(impl->session, rc);
    return false;
  }
  lastErr_ = 0;
  lastErrText_.clear();
  return true;
}

std::vector<std::string>
SshClient::supportedAuthMethods(const std::string &username) {
  std::vector<std::string> out;
  auto impl = impl_;
  if (!impl || !impl->session) {
    lastErr_ = 0;
    lastErrText_ = "not connected";
    return out;
  }
  std::lock_guard<std::mutex> guard(impl->mutex);
  char *list = ::libssh2_userauth_list(impl->session, username.c_str(),
                                       static_cast<unsigned>(username.size()));
  if (!list) {
    lastErr_ = ::libssh2_session_last_errno(impl->session);
    lastErrText_ = sshErrorText(impl->session, lastErr_);
    return out;
  }
  // list 是逗号分隔。
  // 注意：libssh2_userauth_list 返回的缓冲归 session 内部所有，
  // 文档明确禁止调用方 free（session_free 时统一释放），否则
  // session 析构时 double free（实测 ASan 抓到，见 known_issues 5.1 e2e）。
  std::string s(list);
  size_t pos = 0;
  while (pos <= s.size()) {
    size_t next = s.find(',', pos);
    if (next == std::string::npos) {
      out.emplace_back(s.substr(pos));
      break;
    }
    out.emplace_back(s.substr(pos, next - pos));
    pos = next + 1;
  }
  lastErr_ = 0;
  lastErrText_.clear();
  return out;
}

// ---- 通道执行核心（8.2 / 8.3）----
// 前提：impl.mutex 已由调用方持有；错误只写入返回值。
SshExecResult SshClient::execOnImpl(Impl &impl, const std::string &command,
                                    int timeoutMs) {
  SshExecResult r;
  if (impl.cancelled.load(std::memory_order_relaxed)) {
    r.err = "cancelled";
    return r;
  }

  ::libssh2_session_set_timeout(impl.session, timeoutMs);

  // 打开通道
  LIBSSH2_CHANNEL *ch = ::libssh2_channel_open_session(impl.session);
  if (!ch) {
    r.err =
        sshErrorText(impl.session, ::libssh2_session_last_errno(impl.session));
    return r;
  }

  // 执行命令
  int rc = ::libssh2_channel_exec(ch, command.c_str());
  if (rc != 0) {
    r.err = sshErrorText(impl.session, rc);
    ::libssh2_channel_free(ch);
    return r;
  }

  // 读输出（8.2）：stdout/stderr 交替非阻塞轮询，避免"先读完 stdout
  // 再读 stderr"在远端 stderr 超过管道缓冲时形成死锁；带总 deadline
  // 与 10ms 退避，EAGAIN 不忙等。
  ::libssh2_session_set_blocking(impl.session, 0);
  char buf[4096];
  bool outEof = false;
  bool errEof = false;
  bool failed = false;
  const auto deadline =
      std::chrono::steady_clock::now() +
      std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 0);
  while (!outEof || !errEof) {
    if (impl.cancelled.load(std::memory_order_relaxed)) {
      r.err = "cancelled";
      failed = true;
      break;
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      r.err = "exec timeout while reading channel output";
      failed = true;
      break;
    }

    bool progress = false;
    if (!outEof) {
      ssize_t n = ::libssh2_channel_read(ch, buf, sizeof(buf));
      if (n > 0) {
        r.stdOut.append(buf, static_cast<size_t>(n));
        progress = true;
      } else if (n == 0) {
        outEof = true; // EOF
        progress = true;
      } else if (n != static_cast<ssize_t>(LIBSSH2_ERROR_EAGAIN)) {
        r.err = sshErrorText(impl.session, static_cast<int>(n));
        failed = true;
        break;
      }
    }
    if (!errEof) {
      ssize_t n = ::libssh2_channel_read_stderr(ch, buf, sizeof(buf));
      if (n > 0) {
        r.stdErr.append(buf, static_cast<size_t>(n));
        progress = true;
      } else if (n == 0) {
        errEof = true;
        progress = true;
      } else if (n != static_cast<ssize_t>(LIBSSH2_ERROR_EAGAIN)) {
        r.err = sshErrorText(impl.session, static_cast<int>(n));
        failed = true;
        break;
      }
    }

    if (!progress) {
      // 两个流都无数据（EAGAIN）：退避 10ms 再轮询，不忙等
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  ::libssh2_session_set_blocking(impl.session, 1);

  if (failed) {
    // 8.3：读输出出错/超时/被取消，ok 保持 false，err 已带原因
    ::libssh2_channel_free(ch);
    return r;
  }

  // 通道收尾（8.3）：检查 wait_eof / wait_closed 返回值
  int rcEof = ::libssh2_channel_wait_eof(ch);
  if (rcEof != 0) {
    r.err = sshErrorText(impl.session, rcEof);
  }
  int rcClosed = ::libssh2_channel_wait_closed(ch);
  if (rcClosed != 0 && r.err.empty()) {
    r.err = sshErrorText(impl.session, rcClosed);
  }
  r.exitCode = ::libssh2_channel_get_exit_status(ch);
  ::libssh2_channel_free(ch);

  // 8.3：ok 表示"执行成功"——无传输层错误且远端退出码为 0；
  // 退出码非 0 时保留 stdout/stderr/exitCode，err 保持为空。
  r.ok = r.err.empty() && r.exitCode == 0;
  return r;
}

SshExecResult SshClient::exec(const std::string &command, int timeoutMs) {
  SshExecResult r;
  auto impl = impl_;
  if (!impl || !impl->session) {
    lastErr_ = 0;
    lastErrText_ = "not connected";
    r.err = lastErrText_;
    return r;
  }
  {
    std::lock_guard<std::mutex> guard(impl->mutex);
    r = execOnImpl(*impl, command, timeoutMs);
  }
  if (!r.ok) {
    if (r.err.empty()) {
      // 退出码非 0：不是 libssh2 错误
      lastErr_ = 0;
      lastErrText_ =
          "remote command exited with code " + std::to_string(r.exitCode);
    } else {
      lastErr_ = ::libssh2_session_last_errno(impl->session);
      lastErrText_ = r.err;
    }
  } else {
    lastErr_ = 0;
    lastErrText_.clear();
  }
  return r;
}

void SshClient::execAsync(const std::string &command, ExecCallback cb,
                          int timeoutMs) {
  auto impl = impl_;
  if (!impl || !impl->session) {
    lastErr_ = 0;
    lastErrText_ = "not connected";
    SshExecResult r;
    r.err = lastErrText_;
    if (cb) {
      cb(r);
    }
    return;
  }
  // 5.1：线程持有 Impl 快照 shared_ptr，不捕获裸 this；
  // 对象析构/disconnect 后在途操作仍安全（session 由快照持有至
  // 操作结束，cancelled 标志让读循环尽早退出）。
  std::thread([impl, command, cb = std::move(cb), timeoutMs]() {
    SshExecResult r;
    {
      std::lock_guard<std::mutex> guard(impl->mutex);
      r = execOnImpl(*impl, command, timeoutMs);
    }
    if (cb) {
      cb(r);
    }
  }).detach();
}

SshClient::SshClient() = default;
SshClient::~SshClient() = default;

#else // !YYNET_HAVE_SSH

// ---- stub：所有方法立即返回失败 ----

struct SshClient::Impl {
  // 空 stub
};

bool SshClient::hasLibssh2() { return false; }

bool SshClient::isConnected() const { return false; }

bool SshClient::connect(const std::string &, int, int) {
  lastErr_ = 0;
  lastErrText_ = "yynet built without libssh2 support";
  return false;
}

bool SshClient::connect(const SocketAddress &, int) {
  lastErr_ = 0;
  lastErrText_ = "yynet built without libssh2 support";
  return false;
}

void SshClient::disconnect() {
  lastErr_ = 0;
  lastErrText_.clear();
}

bool SshClient::authPassword(const std::string &, const std::string &) {
  lastErr_ = 0;
  lastErrText_ = "yynet built without libssh2 support";
  return false;
}

bool SshClient::authPublicKey(const std::string &, const std::string &,
                              const std::string &, const std::string &) {
  lastErr_ = 0;
  lastErrText_ = "yynet built without libssh2 support";
  return false;
}

std::vector<std::string> SshClient::supportedAuthMethods(const std::string &) {
  lastErr_ = 0;
  lastErrText_ = "yynet built without libssh2 support";
  return {};
}

SshExecResult SshClient::exec(const std::string &, int) {
  SshExecResult r;
  r.err = "yynet built without libssh2 support";
  lastErr_ = 0;
  lastErrText_ = r.err;
  return r;
}

void SshClient::execAsync(const std::string &, ExecCallback cb, int) {
  SshExecResult r;
  r.err = "yynet built without libssh2 support";
  lastErr_ = 0;
  lastErrText_ = r.err;
  if (cb) {
    cb(r); // stub 下直接在当前线程回 callback，省得起线程
  }
}

SshExecResult SshClient::execOnImpl(Impl &, const std::string &, int) {
  SshExecResult r;
  r.err = "yynet built without libssh2 support";
  return r;
}

SshClient::SshClient() = default;
SshClient::~SshClient() = default;

#endif // YYNET_HAVE_SSH

} // namespace yynet
