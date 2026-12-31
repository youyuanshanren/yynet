/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   PollLoop 实现：POSIX 走 poll(2)，Windows 走 WSAPoll；
 *          定时器/任务/唤醒通道由基类统一提供
 * @file    poll_loop.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/poll_loop.h"

#include <cerrno>
#include <unordered_map>
#include <utility>
#include <vector>

#include "yynet/compat.h"
#include "yynet/socket.h"

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <poll.h>
#endif

namespace yynet {

namespace {

#if defined(_WIN32)
using PollFd = WSAPOLLFD;
#else
using PollFd = pollfd;
#endif

/************************************************************************
 * @brief   把 yynet 事件掩码翻译成 poll 事件掩码
 ************************************************************************/
short toPollEvents(uint32_t e) {
  short r = 0;
  if (e & PollEvent::kRead) {
    r |= POLLIN;
  }
  if (e & PollEvent::kWrite) {
    r |= POLLOUT;
  }
  return r;
}

/************************************************************************
 * @brief   把 poll 事件掩码翻译回 yynet 事件掩码
 ************************************************************************/
uint32_t fromPollRevents(short e) {
  uint32_t r = 0;
  if (e & POLLIN) {
    r |= PollEvent::kRead;
  }
  if (e & POLLOUT) {
    r |= PollEvent::kWrite;
  }
  if (e & POLLERR) {
    r |= PollEvent::kError;
  }
  if (e & POLLHUP) {
    r |= PollEvent::kClosed;
  }
  if (e & POLLNVAL) {
    r |= PollEvent::kError;
  }
  return r;
}

} // namespace

// ---- Impl ----
struct PollLoop::Impl {
  std::unordered_map<Socket::FdType, PollHandler> handlers;
  // 跨线程操作请求（Op 定义见 poll_loop.h；mtx_ 即基类的 mtx_ 保护）
  std::deque<Op> pendingOps; // 用 deque 便于 removeHandler 快照时遍历
};

// ---- PollLoop ----

PollLoop::PollLoop() : impl_(std::make_unique<Impl>()) {}

PollLoop::~PollLoop() {
  // 析构中走非虚路径：不再触发 wakeup() 的惰性初始化
  stopRequested_.store(true, std::memory_order_relaxed);
  running_.store(false, std::memory_order_release);
  wakeupWrite();
  closeWakeupChannel();
}

bool PollLoop::init() { return ensureWakeup(); }

void PollLoop::run() {
  // 4.2：入口处理 running_/stopRequested_ 竞态；已在运行则直接返回
  if (!acquireRun()) {
    return;
  }
  loopTid_.store(std::this_thread::get_id(), std::memory_order_release);

  bool inited = ensureWakeup();
  if (inited) {
    drainTasks(); // run 前入队的任务先执行
  }

  std::vector<PollFd> pollfds;
  std::vector<uint64_t> gens; // 与 pollfds 对齐的 handler 代数（0 = wakeup）
  pollfds.reserve(64);
  gens.reserve(64);

  while (running_.load(std::memory_order_acquire) && inited) {
    Socket::FdType wfd = wakeupReadFd();

    // 每次 poll 前 rebuild pollfd 数组（poll 不保存 fd 集）
    pollfds.clear();
    gens.clear();

    // 先挂 wakeup 通道
    pollfds.push_back(PollFd{wfd, POLLIN, 0});
    gens.push_back(0);

    // snapshot handlers（含代数，供派发时的过期校验）
    {
      std::lock_guard<std::mutex> lk(mtx_);
      for (auto &kv : impl_->handlers) {
        pollfds.push_back(PollFd{kv.first, toPollEvents(kv.second.events), 0});
        gens.push_back(kv.second.handlerGen);
      }
    }

    int timeoutMs = waitTimeoutMs();
#if defined(_WIN32)
    int n = ::WSAPoll(pollfds.data(), static_cast<ULONG>(pollfds.size()),
                      timeoutMs);
#else
    int n =
        ::poll(pollfds.data(), static_cast<nfds_t>(pollfds.size()), timeoutMs);
#endif
    if (n < 0) {
      // EINTR（Windows 为 WSAEINTR/WSAEINPROGRESS）或瞬时错误：
      // 处理任务与到期定时器后重试，状态不丢失
      runDueTimers(steadyNowMs());
      drainTasks();
      continue;
    }

    // 1. 排空唤醒通道
    if (pollfds[0].revents & POLLIN) {
      wakeupDrain();
    }

    // 2. 应用挂起的 add/update/remove（先于派发，就绪事件用最新 handler 集）
    applyPendingOps();

    // 3. 派发就绪事件（4.3②③：代数校验；close 在数据事件之后）
    for (size_t i = 1; i < pollfds.size(); ++i) {
      const PollFd &p = pollfds[i];
      if (p.revents == 0) {
        continue;
      }
      dispatchFd(p.fd, gens[i], fromPollRevents(p.revents));
    }

    // 4. 定时器（4.5/4.7：异常隔离，回调内可增删定时器）
    runDueTimers(steadyNowMs());

    // 5. 跨线程任务（4.9）
    drainTasks();
  }

  drainTasks(); // 出口冲刷剩余任务，保证 runInLoop 等待者完成
  releaseRun();
}

void PollLoop::applyOp(const Op &op) {
  if (op.type == Op::Add) {
    PollHandler old;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      auto it = impl_->handlers.find(op.fd);
      if (it != impl_->handlers.end()) {
        // 先把旧 handler 移出锁外析构（4.4：析构函数若再调 loop 接口
        // 不会同线程死锁）
        old = std::move(it->second);
        impl_->handlers.erase(it);
      }
      impl_->handlers.emplace(op.fd, op.handler);
    }
  } else if (op.type == Op::Update) {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = impl_->handlers.find(op.fd);
    if (it != impl_->handlers.end()) {
      it->second.events = op.events;
    }
  } else { // Remove
    PollHandler old;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      auto it = impl_->handlers.find(op.fd);
      // 4.3①：代数校验，迟到的 Remove 不会误删复用 fd 后的新 handler
      if (it != impl_->handlers.end() &&
          (op.expectGen == 0 || it->second.handlerGen == op.expectGen)) {
        old = std::move(it->second);
        impl_->handlers.erase(it);
      }
    }
  }
}

void PollLoop::applyPendingOps() {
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

void PollLoop::dispatchFd(Socket::FdType fd, uint64_t expectGen, uint32_t ev) {
  PollHandler h;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = impl_->handlers.find(fd);
    // 事件是按快照代数收集的：handler 已被移除或被新 socket 复用替换时
    // （fd 重用/4.3①）不向新 handler 派发旧事件
    if (it == impl_->handlers.end() ||
        (expectGen != 0 && it->second.handlerGen != expectGen)) {
      return;
    }
    h = it->second;
  }

  // 每个回调后复核 handler 是否仍存在且未被替换（4.3②）
  auto alive = [this, fd, gen = h.handlerGen]() {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = impl_->handlers.find(fd);
    return it != impl_->handlers.end() && it->second.handlerGen == gen;
  };
  invokeOrdered(h, ev, alive);
}

uint64_t PollLoop::snapshotRemoveGenLocked(Socket::FdType fd) {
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

bool PollLoop::addHandler(const PollHandler &h) {
  if (h.fd == Socket::kInvalidFd) {
    return false;
  }
  // 4.1：未显式 init() 时惰性创建唤醒通道（失败仍入队，run() 会再次尝试）
  ensureWakeup();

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

bool PollLoop::updateHandler(Socket::FdType fd, uint32_t events) {
  if (fd == Socket::kInvalidFd) {
    return false;
  }
  ensureWakeup();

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

bool PollLoop::removeHandler(Socket::FdType fd) {
  if (fd == Socket::kInvalidFd) {
    return false;
  }
  ensureWakeup();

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

void PollLoop::wakeup() {
  // 4.1：唤醒通道未就绪时惰性创建，保证未 init 也能唤醒
  if (!wakeupReady()) {
    ensureWakeup();
  }
  if (wakeupReady()) {
    wakeupWrite();
  }
}

} // namespace yynet
