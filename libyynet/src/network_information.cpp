/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   网络可达性监控实现：链路/地址/默认路由检查 + TCP 外网探测
 * @file    network_information.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          外网探测用非阻塞 TCP connect，不需要 RAW socket 权限；
 *          ICMP Ping 可作为独立工具使用，但不作为可达性判据。
 ************************************************************************/

#include "yynet/network_information.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#include "yynet/iface_info.h"
#include "yynet/net_util.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <poll.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace yynet {

namespace detail {

/************************************************************************
 * @brief   判断地址是否不能作为"有网"判据（7.12 完整地址分类）
 * **********************************************************************
 * @remarks
 * 排除：空串、0.0.0.0 / ::（未指定）、127.0.0.0/8 与 ::1 回环、
 * 169.254.0.0/16 与 fe80::/10 link-local（大小写不敏感）、
 * IPv4 224.0.0.0/4 与 IPv6 ff00::/8 组播。
 ************************************************************************/
bool isUsableAddress(const std::string &ip) {
  if (ip.empty()) {
    return false;
  }
  std::string low;
  low.reserve(ip.size());
  for (char c : ip) {
    low.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
  }

  // IPv4
  if (low.rfind("127.", 0) == 0)
    return false; // 回环网段
  if (low == "0.0.0.0")
    return false; // 未指定
  if (low.rfind("169.254.", 0) == 0)
    return false; // IPv4 link-local
  // IPv4 组播 224.0.0.0/4（224~239）
  {
    int oct1 = -1;
    if (low.size() >= 4 && low.find('.') != std::string::npos) {
      oct1 = std::atoi(low.c_str());
    }
    if (oct1 >= 224 && oct1 <= 239) {
      return false;
    }
  }

  // IPv6
  if (low == "::" || low == "::1")
    return false; // 未指定 / 回环
  if (low.rfind("fe80:", 0) == 0)
    return false; // IPv6 link-local
  if (low.rfind("ff", 0) == 0 && low.size() > 2 && low[2] != ':') {
    return false; // IPv6 组播 ff00::/8
  }
  return true;
}

/************************************************************************
 * @brief   拆分 "host:port" / "[IPv6]:port" 探测目标（7.12）
 * **********************************************************************
 * @remarks
 * 端口必须为纯数字且 0 < port < 65536，拒绝尾部垃圾。
 ************************************************************************/
bool parseTarget(const std::string &target, std::string &host, int &port) {
  std::string portStr;
  if (!target.empty() && target[0] == '[') {
    // [IPv6]:port
    const std::size_t close = target.find(']');
    if (close == std::string::npos || close == 1) {
      return false;
    }
    if (close + 1 >= target.size() || target[close + 1] != ':') {
      return false;
    }
    host = target.substr(1, close - 1);
    portStr = target.substr(close + 2);
  } else {
    const std::size_t pos = target.rfind(':');
    if (pos == std::string::npos || pos == 0 || pos + 1 == target.size()) {
      return false;
    }
    host = target.substr(0, pos);
    portStr = target.substr(pos + 1);
  }

  // 7.12：端口必须是纯数字（std::stoi 不校验尾部垃圾）
  if (portStr.empty() || portStr.size() > 5) {
    return false;
  }
  long value = 0;
  for (char c : portStr) {
    if (c < '0' || c > '9') {
      return false;
    }
    value = value * 10 + (c - '0');
  }
  port = static_cast<int>(value);
  return port > 0 && port < 65536;
}

} // namespace detail

namespace {

/************************************************************************
 * @brief   取网卡上第一个可用非回环地址
 * **********************************************************************
 * @remarks
 ************************************************************************/
std::string firstUsableAddress(const Iface &iface) {
  for (const Iface::Addr &addr : iface.addrs) {
    std::string ip = addr.addr.ip();
    if (detail::isUsableAddress(ip)) {
      return ip;
    }
  }
  return {};
}

/************************************************************************
 * @brief   用一次短超时 TCP connect 判断外网是否可达
 * **********************************************************************
 * @remarks
 *          非阻塞 connect + poll/select + SO_ERROR，避免阻塞工作线程；
 *          任一目标连通即认为外网可达。
 *          7.12：字面 IP 不走 getaddrinfo（DNS 无法限时），仅主机名
 *          才回退 DNS 解析；timeoutMs 由调用方按整体 deadline 折算。
 ************************************************************************/
bool tcpProbe(const std::string &target, int timeoutMs) {
  std::string host;
  int port = 0;
  if (!detail::parseTarget(target, host, port)) {
    return false;
  }

  // 7.12：优先按字面 IP 构造地址，避免 getaddrinfo 无超时阻塞
  SocketAddress addr;
  sockaddr_in sin{};
  std::memset(&sin, 0, sizeof(sin));
  sin.sin_family = AF_INET;
  sin.sin_port = htons(static_cast<uint16_t>(port));
  if (::inet_pton(AF_INET, host.c_str(), &sin.sin_addr) == 1) {
    addr = SocketAddress(reinterpret_cast<sockaddr *>(&sin), sizeof(sin));
  } else if (!NetUtil::resolveFirst(host, addr, port) || !addr.isValid()) {
    return false;
  }
  if (!addr.isValid()) {
    return false;
  }

  Socket sock(static_cast<int>(addr.family()), SOCK_STREAM, IPPROTO_TCP);
  if (!sock.isValid() || !sock.setNonBlocking()) {
    return false;
  }

  const int rc = ::connect(sock.fd(), addr.addr(), addr.addrLen());
  if (rc == 0) {
    return true;
  }

#if defined(_WIN32)
  const int err = Socket::lastError();
  if (err != WSAEWOULDBLOCK && err != WSAEINPROGRESS) {
    return false;
  }
  fd_set writeSet;
  FD_ZERO(&writeSet);
  FD_SET(sock.fd(), &writeSet);
  timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
  if (::select(0, nullptr, &writeSet, nullptr, &tv) <= 0) {
    return false;
  }
#else
  const int err = Socket::lastError();
  if (err != EINPROGRESS && err != EWOULDBLOCK) {
    return false;
  }
  pollfd pfd{};
  pfd.fd = sock.fd();
  pfd.events = POLLOUT;
  if (::poll(&pfd, 1, timeoutMs) <= 0) {
    return false;
  }
#endif

  int soError = 0;
  socklen_t len = sizeof(soError);
  if (!sock.getOption(SOL_SOCKET, SO_ERROR, &soError, &len)) {
    return false;
  }
  return soError == 0;
}

} // namespace

/************************************************************************
 * @brief   NetworkInformation 内部状态
 * **********************************************************************
 * @remarks
 *          mu_ 同时保护 status/callback/targets；lifeMu_ 保护 start/stop 串行。
 ************************************************************************/
class NetworkInformation::Impl {
public:
  std::atomic<bool> running{false};
  // 5.3：启动代数；重新 start 时递增，旧工作线程据此自行退出，
  // 避免回调内 stop()+start() 产生双工作线程
  std::atomic<uint64_t> generation{0};
  std::atomic<int> intervalMs{1000};
  std::atomic<int> probeTimeoutMs{800};

  std::mutex mu_;
  std::mutex lifeMu_;
  std::mutex cvMu_;
  std::condition_variable cv_;
  std::thread worker_;
  // 7.13：串行化 probe/refresh，保证 update() 与工作线程不并发重入
  std::mutex refreshMu_;

  ReachabilityCallback callback_;
  std::vector<std::string> probeTargets{"8.8.8.8:53", "1.1.1.1:443"};
  NetworkStatus current;

  /************************************************************************
   * @brief   执行一次完整探测，状态变化时触发回调
   * @return  本次状态快照
   * **********************************************************************
   * @remarks
   * 7.13：探测与状态更新在 refreshMu_ 内完成，回调在锁外触发，
   * 因此回调内可安全调用 update()/stop()（不会自死锁；状态未变化
   * 时不会再次触发回调）。
   ************************************************************************/
  NetworkStatus refresh() {
    ReachabilityCallback cb;
    NetworkStatus next;
    {
      std::lock_guard<std::mutex> probeLock(refreshMu_);
      next = probe();

      std::lock_guard<std::mutex> lock(mu_);
      const bool changed = current.reachability != next.reachability;
      current = next;
      if (changed) {
        cb = callback_;
      }
    }
    if (cb) {
      cb(next.reachability, next);
    }
    return next;
  }

  /************************************************************************
   * @brief   根据网卡、路由与探测结果生成状态快照
   * **********************************************************************
   * @remarks
   ************************************************************************/
  NetworkStatus probe() {
    NetworkStatus status;

    std::vector<Iface> ifaces;
    if (!IfaceInfo::list(ifaces) || ifaces.empty()) {
      status.detail = "枚举网卡失败";
      return status;
    }

    Route route;
    const bool hasRoute = NetUtil::defaultRoute(route);
    status.hasDefaultRoute = hasRoute;
    if (hasRoute) {
      status.gateway = route.gateway;
    }

    std::vector<const Iface *> active;
    for (const Iface &iface : ifaces) {
      if (!iface.loopback && iface.up && iface.running) {
        active.push_back(&iface);
      }
    }
    status.linkUp = !active.empty();
    if (!status.linkUp) {
      status.reachability = Reachability::Disconnected;
      status.detail = "无活动链路（网口可能未插）";
      return status;
    }

    // 7.12：优先选默认路由网卡；若其无可用地址，依次尝试其它活动网卡，
    // 而不是直接判 Disconnected。
    const Iface *chosen = nullptr;
    if (hasRoute) {
      for (const Iface *iface : active) {
        if (iface->name == route.iface) {
          chosen = iface;
          break;
        }
      }
    }
    // 依次：默认路由网卡（若有） -> 其它活动网卡
    std::vector<const Iface *> order;
    if (chosen != nullptr) {
      order.push_back(chosen);
    }
    for (const Iface *iface : active) {
      if (iface != chosen) {
        order.push_back(iface);
      }
    }
    std::string address;
    for (const Iface *iface : order) {
      address = firstUsableAddress(*iface);
      if (!address.empty()) {
        chosen = iface;
        break;
      }
    }

    if (chosen == nullptr || address.empty()) {
      status.reachability = Reachability::Disconnected;
      status.detail = "活动网卡均没有可用地址";
      return status;
    }

    status.iface = chosen->name;
    status.address = address;
    status.hasAddress = true;

    if (!hasRoute) {
      status.reachability = Reachability::Local;
      status.detail = "有地址但无默认路由";
      return status;
    }

    std::vector<std::string> targets;
    int timeoutMs = 0;
    {
      std::lock_guard<std::mutex> lock(mu_);
      targets = probeTargets;
      timeoutMs = probeTimeoutMs.load();
    }
    // 7.12：整体 deadline 约束多目标串行探测总耗时——每个目标的
    // connect 预算为 min(probeTimeoutMs, 剩余预算)，超出即停止。
    // （主机名目标的 DNS 解析仍可能阻塞，无法可移植地限时；
    // 字面 IP 目标——含默认目标——完全不受 DNS 影响。）
    const auto probeDeadline =
        std::chrono::steady_clock::now() +
        std::chrono::milliseconds(timeoutMs * static_cast<int>(targets.size()));
    for (const std::string &target : targets) {
      const auto remainMs =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              probeDeadline - std::chrono::steady_clock::now())
              .count();
      if (remainMs <= 0) {
        break;
      }
      const int budget = static_cast<int>(
          std::min<int64_t>(remainMs, static_cast<int64_t>(timeoutMs)));
      if (tcpProbe(target, budget)) {
        status.reachability = Reachability::Online;
        status.internetReachable = true;
        status.probeTarget = target;
        return status;
      }
    }

    status.reachability = Reachability::Site;
    status.detail = "有默认路由但外网探测失败";
    return status;
  }

  /************************************************************************
   * @brief   工作线程主循环
   * @param   gen 启动代数，generation 变化说明有新一轮 start，本线程退出
   * **********************************************************************
   * @remarks
   ************************************************************************/
  void loop(uint64_t gen) {
    refresh();
    for (;;) {
      {
        std::unique_lock<std::mutex> lock(cvMu_);
        cv_.wait_for(lock, std::chrono::milliseconds(intervalMs.load()),
                     [this, gen]() {
                       return !running.load() || generation.load() != gen;
                     });
        if (!running.load() || generation.load() != gen) {
          break;
        }
      }
      refresh();
    }
  }
};

/************************************************************************
 * @brief   构造网络监控器
 * **********************************************************************
 * @remarks
 ************************************************************************/
NetworkInformation::NetworkInformation() : impl_(std::make_shared<Impl>()) {}

/************************************************************************
 * @brief   析构：停止并等待工作线程
 * **********************************************************************
 * @remarks
 ************************************************************************/
NetworkInformation::~NetworkInformation() { stop(); }

/************************************************************************
 * @brief   启动周期探测
 * **********************************************************************
 * @remarks
 * 5.3/5.4：幂等；running 置位与线程创建为原子序列，线程创建异常
 * 时回滚 running；生命周期由 lifeMu_ 串行化。
 ************************************************************************/
bool NetworkInformation::start(int intervalMs) {
  setIntervalMs(intervalMs);
  std::lock_guard<std::mutex> lock(impl_->lifeMu_);
  if (impl_->running.load()) {
    return true;
  }
  // 5.3：递增启动代数，让上一轮仍在退出的旧工作线程自行终止
  const uint64_t gen = impl_->generation.load() + 1;
  impl_->generation.store(gen);
  impl_->running.store(true);

  // 工作线程持有 Impl 的 shared_ptr 副本：即使回调内 stop()/析构
  // 后对象被销毁，线程仍能安全访问并退出
  std::shared_ptr<Impl> impl = impl_;
  try {
    impl_->worker_ = std::thread([impl, gen]() { impl->loop(gen); });
  } catch (...) {
    // 5.4：线程创建失败回滚 running_ 标志
    impl_->running.store(false);
    return false;
  }
  return true;
}

/************************************************************************
 * @brief   停止周期探测
 * **********************************************************************
 * @remarks
 * 5.3/5.4：先持 cvMu_ 修改 running 并 notify（消除丢唤醒窗口），
 * 再 join 工作线程；回调线程内调用时改为"请求退出 + detach"协议，
 * 工作线程持有 Impl 的 shared_ptr，不会 use-after-free，也绝不
 * join 自身。
 ************************************************************************/
void NetworkInformation::stop() {
  std::unique_lock<std::mutex> lifeLock(impl_->lifeMu_);
  if (!impl_->running.exchange(false)) {
    return;
  }
  {
    // 5.4：必须持 cvMu_ 修改 running 并通知，否则与 wait_for 存在
    // 丢失唤醒窗口（最坏多等一个完整 intervalMs）
    std::lock_guard<std::mutex> cvLock(impl_->cvMu_);
    impl_->running.store(false);
    impl_->cv_.notify_all();
  }
  if (!impl_->worker_.joinable()) {
    return;
  }
  if (impl_->worker_.get_id() == std::this_thread::get_id()) {
    // 回调（工作线程）内调用 stop()：不能 join 自己，交由线程
    // 自行退出；线程持有 Impl shared_ptr，安全
    std::thread worker = std::move(impl_->worker_);
    lifeLock.unlock();
    worker.detach();
    return;
  }
  std::thread worker = std::move(impl_->worker_);
  lifeLock.unlock();
  worker.join();
}

/************************************************************************
 * @brief   是否正在周期探测
 * **********************************************************************
 * @remarks
 ************************************************************************/
bool NetworkInformation::isRunning() const { return impl_->running.load(); }

/************************************************************************
 * @brief   立即刷新一次状态
 * **********************************************************************
 * @remarks
 ************************************************************************/
NetworkStatus NetworkInformation::update() { return impl_->refresh(); }

/************************************************************************
 * @brief   当前可达性等级
 * **********************************************************************
 * @remarks
 ************************************************************************/
Reachability NetworkInformation::reachability() const {
  std::lock_guard<std::mutex> lock(impl_->mu_);
  return impl_->current.reachability;
}

/************************************************************************
 * @brief   当前状态快照
 * **********************************************************************
 * @remarks
 ************************************************************************/
NetworkStatus NetworkInformation::status() const {
  std::lock_guard<std::mutex> lock(impl_->mu_);
  return impl_->current;
}

/************************************************************************
 * @brief   是否外网可达
 * **********************************************************************
 * @remarks
 ************************************************************************/
bool NetworkInformation::isOnline() const {
  return reachability() == Reachability::Online;
}

/************************************************************************
 * @brief   设置状态变化回调
 * **********************************************************************
 * @remarks
 ************************************************************************/
void NetworkInformation::setReachabilityCallback(ReachabilityCallback cb) {
  std::lock_guard<std::mutex> lock(impl_->mu_);
  impl_->callback_ = std::move(cb);
}

/************************************************************************
 * @brief   设置外网探测目标
 * **********************************************************************
 * @remarks
 ************************************************************************/
void NetworkInformation::setProbeTargets(std::vector<std::string> targets) {
  std::lock_guard<std::mutex> lock(impl_->mu_);
  impl_->probeTargets = std::move(targets);
}

/************************************************************************
 * @brief   设置探测超时
 * **********************************************************************
 * @remarks
 ************************************************************************/
void NetworkInformation::setProbeTimeoutMs(int timeoutMs) {
  impl_->probeTimeoutMs.store(std::max(50, timeoutMs));
}

/************************************************************************
 * @brief   调整周期探测间隔
 * **********************************************************************
 * @remarks
 ************************************************************************/
void NetworkInformation::setIntervalMs(int intervalMs) {
  impl_->intervalMs.store(std::max(100, intervalMs));
}

} // namespace yynet
