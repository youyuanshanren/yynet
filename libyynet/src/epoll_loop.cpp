/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   EpollLoop：epoll(7) 实现；定时器/任务/唤醒通道由基类统一提供
 * @file    epoll_loop.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/epoll_loop.h"

#include <cerrno>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <sys/epoll.h>
#include <unistd.h>
#endif

namespace yynet {

// ---- Impl ----
struct EpollLoop::Impl {
  std::unordered_map<Socket::FdType, PollHandler> handlers;
  // 跨线程操作请求（Op 定义见 epoll_loop.h；mtx_ 即基类的 mtx_ 保护）
  std::deque<Op> pendingOps; // 用 deque 便于 removeHandler 快照时遍历
};

// ---- EpollLoop ----

EpollLoop::EpollLoop() : impl_(std::make_unique<Impl>()) {}

EpollLoop::~EpollLoop() {
  // 析构中走非虚路径：不再触发 wakeup() 的惰性初始化
  stopRequested_.store(true, std::memory_order_relaxed);
  running_.store(false, std::memory_order_release);
  wakeupWrite();
#if defined(__linux__)
  if (epollFd_ >= 0) {
    ::close(epollFd_);
    epollFd_ = -1;
  }
#endif
  closeWakeupChannel();
}

namespace {

#if defined(__linux__)
uint32_t toEpollEvents(uint32_t e) {
  uint32_t r = 0;
  if (e & PollEvent::kRead) {
    r |= EPOLLIN;
  }
  if (e & PollEvent::kWrite) {
    r |= EPOLLOUT;
  }
  if (e & PollEvent::kClosed) {
    r |= EPOLLRDHUP;
  }
  return r;
}

uint32_t fromEpollEvents(uint32_t e) {
  uint32_t r = 0;
  if (e & EPOLLIN) {
    r |= PollEvent::kRead;
  }
  if (e & EPOLLOUT) {
    r |= PollEvent::kWrite;
  }
  if (e & (EPOLLRDHUP | EPOLLHUP)) {
    r |= PollEvent::kClosed;
  }
  if (e & EPOLLERR) {
    r |= PollEvent::kError;
  }
  return r;
}
#endif

} // namespace

bool EpollLoop::init() { return ensureInit(); }

bool EpollLoop::ensureInit() {
#if defined(__linux__)
  if (epollFd_ >= 0) {
    return true;
  }
  std::lock_guard<std::mutex> lk(initMtx_);
  if (epollFd_ >= 0) {
    return true;
  }
  int fd = ::epoll_create1(0);
  if (fd < 0) {
    fd = ::epoll_create(1024); // 老内核兜底
    if (fd < 0) {
      return false;
    }
  }

  // 唤醒通道：惰性创建（self-pipe，两端非阻塞），修复 4.1/4.6
  if (!ensureWakeup()) {
    ::close(fd);
    return false;
  }

  epoll_event ev{};
  ev.events = EPOLLIN;
  ev.data.fd = wakeupReadFd();
  if (::epoll_ctl(fd, EPOLL_CTL_ADD, ev.data.fd, &ev) < 0) {
    ::close(fd);
    return false;
  }

  epollFd_ = fd;
  return true;
#else
  // 非 Linux：不支持 epoll，交由调用方改用 PollLoop / SelectLoop
  return false;
#endif
}

void EpollLoop::run() {
#if defined(__linux__)
  // 4.2：入口处理 running_/stopRequested_ 竞态；已在运行则直接返回
  if (!acquireRun()) {
    return;
  }
  loopTid_.store(std::this_thread::get_id(), std::memory_order_release);

  bool inited = ensureInit();
  if (inited) {
    drainTasks(); // run 前入队的任务先执行
  }

  std::vector<epoll_event> events(128);
  Socket::FdType wfd = wakeupReadFd();

  while (running_.load(std::memory_order_acquire) && inited) {
    wfd = wakeupReadFd();
    int timeoutMs = waitTimeoutMs();

    int n = ::epoll_wait(epollFd_, events.data(),
                         static_cast<int>(events.size()), timeoutMs);
    if (n < 0) {
      // EINTR / 瞬时错误：处理任务与到期定时器后重试，状态不丢失
      runDueTimers(steadyNowMs());
      drainTasks();
      continue;
    }

    // 1. 排空唤醒通道
    for (int i = 0; i < n; ++i) {
      if (events[i].data.fd == wfd) {
        wakeupDrain();
        break;
      }
    }

    // 2. 应用挂起的 add/update/remove（先于派发，就绪事件用最新 handler 集）
    applyPendingOps();

    // 3. 派发就绪事件（4.3②③：实时查表 + 代数校验；close 在数据事件之后）
    for (int i = 0; i < n; ++i) {
      Socket::FdType fd = events[i].data.fd;
      if (fd == wfd) {
        continue;
      }
      dispatchFd(fd, fromEpollEvents(events[i].events));
    }

    // 4. 定时器（4.5/4.7：异常隔离，回调内可增删定时器）
    runDueTimers(steadyNowMs());

    // 5. 跨线程任务（4.9）
    drainTasks();
  }

  drainTasks(); // 出口冲刷剩余任务，保证 runInLoop 等待者完成
  releaseRun();
#else
  // 非 Linux 不使用 EpollLoop（init() 已返回 false）
#endif
}

void EpollLoop::applyOp(const Op &op) {
#if defined(__linux__)
  epoll_event ev{};
  ev.events = toEpollEvents(op.events);
  ev.data.fd = op.fd;

  if (op.type == Op::Add) {
    PollHandler old;
    bool replaced = false;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      auto it = impl_->handlers.find(op.fd);
      if (it != impl_->handlers.end()) {
        // 先把旧 handler 移出锁外析构（4.4：析构函数若再调 loop 接口
        // 不会同线程死锁）
        old = std::move(it->second);
        impl_->handlers.erase(it);
        replaced = true;
      }
      impl_->handlers.emplace(op.fd, op.handler);
    }
    ::epoll_ctl(epollFd_, replaced ? EPOLL_CTL_MOD : EPOLL_CTL_ADD, op.fd, &ev);
  } else if (op.type == Op::Update) {
    bool found = false;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      auto it = impl_->handlers.find(op.fd);
      if (it != impl_->handlers.end()) {
        it->second.events = op.events;
        found = true;
      }
    }
    if (found) {
      ::epoll_ctl(epollFd_, EPOLL_CTL_MOD, op.fd, &ev);
    }
  } else { // Remove
    PollHandler old;
    bool removed = false;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      auto it = impl_->handlers.find(op.fd);
      // 4.3①：代数校验，迟到的 Remove 不会误删复用 fd 后的新 handler
      if (it != impl_->handlers.end() &&
          (op.expectGen == 0 || it->second.handlerGen == op.expectGen)) {
        old = std::move(it->second);
        impl_->handlers.erase(it);
        removed = true;
      }
    }
    if (removed) {
      ::epoll_ctl(epollFd_, EPOLL_CTL_DEL, op.fd, nullptr);
    }
  }
#else
  (void)op;
#endif
}

void EpollLoop::applyPendingOps() {
  std::vector<Op> ops;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    if (impl_->pendingOps.empty()) {
      return;
    }
    ops.reserve(impl_->pendingOps.size());
    while (!impl_->pendingOps.empty()) {
      ops.push_back(std::move(impl_->pendingOps.front()));
      impl_->pendingOps.pop_front();
    }
  }
  for (const auto &op : ops) {
    applyOp(op);
  }
}

void EpollLoop::dispatchFd(Socket::FdType fd, uint32_t ev) {
  PollHandler h;
  uint64_t gen = 0;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = impl_->handlers.find(fd);
    if (it == impl_->handlers.end()) {
      return; // 已被移除（含本轮回调内 removeHandler 的同步生效）
    }
    gen = it->second.handlerGen;
    h = it->second;
  }

  // 每个回调后复核 handler 是否仍存在且未被替换（4.3②）
  auto alive = [this, fd, gen]() {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = impl_->handlers.find(fd);
    return it != impl_->handlers.end() && it->second.handlerGen == gen;
  };
  invokeOrdered(h, ev, alive);
}

uint64_t EpollLoop::snapshotRemoveGenLocked(Socket::FdType fd) {
  auto it = impl_->handlers.find(fd);
  if (it != impl_->handlers.end()) {
    return it->second.handlerGen;
  }
  // handler 尚未应用但 Add 已入队：取其代数，保证 add→remove 成对生效
  uint64_t gen = 0;
  for (const auto &o : impl_->pendingOps) {
    if (o.type == Op::Add && o.fd == fd && o.handler.handlerGen != 0) {
      gen = o.handler.handlerGen;
    }
  }
  return gen;
}

bool EpollLoop::addHandler(const PollHandler &h) {
  if (h.fd == Socket::kInvalidFd) {
    return false;
  }
  // 4.1：未显式 init() 时惰性创建 epoll 与唤醒通道（失败仍入队，
  // run() 会再次尝试）
  ensureInit();

  Op op;
  op.type = Op::Add;
  op.handler = h;
  op.handler.handlerGen =
      nextHandlerGen_.fetch_add(1, std::memory_order_relaxed);
  op.fd = h.fd;
  op.events = h.events;

  if (isLoopThread()) {
    // loop 线程内联生效：同轮后续派发立刻可见（4.3②）
    applyOp(op);
    return true;
  }
  {
    std::lock_guard<std::mutex> lk(mtx_);
    impl_->pendingOps.push_back(std::move(op));
  }
  wakeup();
  return true;
}

bool EpollLoop::updateHandler(Socket::FdType fd, uint32_t events) {
  if (fd == Socket::kInvalidFd) {
    return false;
  }
  ensureInit();

  Op op;
  op.type = Op::Update;
  op.fd = fd;
  op.events = events;

  if (isLoopThread()) {
    applyOp(op);
    return true;
  }
  {
    std::lock_guard<std::mutex> lk(mtx_);
    impl_->pendingOps.push_back(std::move(op));
  }
  wakeup();
  return true;
}

bool EpollLoop::removeHandler(Socket::FdType fd) {
  if (fd == Socket::kInvalidFd) {
    return false;
  }
  ensureInit();

  Op op;
  op.type = Op::Remove;
  op.fd = fd;

  if (isLoopThread()) {
    // loop 线程：立即生效（本轮回调里 removeHandler(B) 后 B 不再派发）
    {
      std::lock_guard<std::mutex> lk(mtx_);
      op.expectGen = snapshotRemoveGenLocked(fd);
    }
    applyOp(op);
    return true;
  }
  {
    std::lock_guard<std::mutex> lk(mtx_);
    op.expectGen = snapshotRemoveGenLocked(fd);
    impl_->pendingOps.push_back(std::move(op));
  }
  wakeup();
  return true;
}

void EpollLoop::wakeup() {
#if defined(__linux__)
  // 4.1：唤醒通道未就绪时惰性创建，保证未 init 也能唤醒
  if (!wakeupReady()) {
    ensureInit();
  }
  if (wakeupReady()) {
    wakeupWrite();
  }
#endif
}

} // namespace yynet
