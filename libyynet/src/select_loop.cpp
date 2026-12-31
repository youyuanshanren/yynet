/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   SelectLoop 实现：select(2) 退化方案；
 *          定时器/任务/唤醒通道由基类统一提供（4.8/4.9）
 * @file    select_loop.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/select_loop.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <poll.h>
#include <sys/select.h>
#include <sys/time.h>
#endif

namespace yynet {

namespace {

#if defined(_WIN32)
using PollFd = WSAPOLLFD;
#else
using PollFd = pollfd;
#endif

/************************************************************************
 * @brief   把 poll 事件掩码翻译回 yynet 事件掩码
 *          （用于就绪 fd 的精确分类：HUP->onClose、ERR/NVAL->onError）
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

// ---- SelectLoop ----

SelectLoop::SelectLoop() = default;

SelectLoop::~SelectLoop() {
  // 析构中走非虚路径：不再触发 wakeup() 的惰性初始化
  stopRequested_.store(true, std::memory_order_relaxed);
  running_.store(false, std::memory_order_release);
  wakeupWrite();
  closeWakeupChannel();
}

bool SelectLoop::init() { return ensureWakeup(); }

void SelectLoop::run() {
  // 4.2：入口处理 running_/stopRequested_ 竞态；已在运行则直接返回
  if (!acquireRun()) {
    return;
  }
  loopTid_.store(std::this_thread::get_id(), std::memory_order_release);

  bool inited = ensureWakeup();
  if (inited) {
    drainTasks(); // run 前入队的任务先执行
  }

  // 派发单个就绪 fd：代数校验（fd 复用防护）+ 异常隔离 + 固定顺序
  auto dispatch = [this](Socket::FdType fd, uint64_t gen, uint32_t ev) {
    PollHandler h;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      auto it = handlers_.find(fd);
      if (it == handlers_.end() || (gen != 0 && it->second.handlerGen != gen)) {
        return; // 已被移除（含本轮回调内 removeHandler 的同步生效）
      }
      h = it->second;
    }
    auto alive = [this, fd, gen]() {
      std::lock_guard<std::mutex> lk(mtx_);
      auto it = handlers_.find(fd);
      return it != handlers_.end() && it->second.handlerGen == gen;
    };
    invokeOrdered(h, ev, alive);
  };

  while (running_.load(std::memory_order_acquire) && inited) {
    Socket::FdType wfd = wakeupReadFd();

    // 快照（含代数，供派发时的过期校验）
    std::vector<PollHandler> snapshot;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      snapshot.reserve(handlers_.size());
      for (auto &kv : handlers_) {
        snapshot.push_back(kv.second);
      }
    }

    fd_set readfds, writefds, exceptfds;
    FD_ZERO(&readfds);
    FD_ZERO(&writefds);
    FD_ZERO(&exceptfds);

    int maxFd = -1;
    int readCount = 0;
    int writeCount = 0;
#if defined(_WIN32)
    int exceptCount = 0;
#endif

    for (auto &h : snapshot) {
#if defined(_WIN32)
      // Windows 的 FD_SETSIZE 限制的是「集合里最多放多少个套接字」，
      // 不是 fd 的数值大小；POSIX 才是 fd 上界（见下方越界检查）。
      if ((h.events & PollEvent::kRead) && readCount < FD_SETSIZE) {
        FD_SET(h.fd, &readfds);
        ++readCount;
      }
      if ((h.events & PollEvent::kWrite) && writeCount < FD_SETSIZE) {
        FD_SET(h.fd, &writefds);
        ++writeCount;
      }
      if (exceptCount < FD_SETSIZE) {
        FD_SET(h.fd, &exceptfds);
        ++exceptCount;
      }
#else
      // 4.8：FD_SET 前检查 fd >= FD_SETSIZE（报错不越界；addHandler
      // 已拒绝此类 fd，这里做防御性跳过）
      int fdi = static_cast<int>(h.fd);
      if (fdi < 0 || fdi >= FD_SETSIZE) {
        continue;
      }
      if (fdi > maxFd) {
        maxFd = fdi;
      }
      if (h.events & PollEvent::kRead) {
        FD_SET(h.fd, &readfds);
        ++readCount;
      }
      if (h.events & PollEvent::kWrite) {
        FD_SET(h.fd, &writefds);
        ++writeCount;
      }
      FD_SET(h.fd, &exceptfds);
#endif
    }

    // 唤醒通道（精确 wakeup：select 直接等管道可读，不再固定 50ms 轮询）
    bool wakeupAdded = false;
#if defined(_WIN32)
    // Windows：FD_SETSIZE 限制集合容量而非句柄值；socket 句柄值通常
    // 远大于 64（如 228），不能套用 POSIX 的 fd 数值检查
    // （2026-12-31 Win10 实机验证：按数值检查导致 select 永不等待、
    //  读回调永不触发，且 maxFd 在 Windows 分支不更新）
    if (wfd != Socket::kInvalidFd && readCount + writeCount < FD_SETSIZE) {
      FD_SET(wfd, &readfds);
      wakeupAdded = true;
    }
#else
    int wfdi = static_cast<int>(wfd);
    if (wfdi >= 0 && wfdi < FD_SETSIZE) {
      FD_SET(wfd, &readfds);
      if (wfdi > maxFd) {
        maxFd = wfdi;
      }
      wakeupAdded = true;
    }
#endif

#if defined(_WIN32)
    bool waitable = wakeupAdded || readCount > 0 || writeCount > 0;
#else
    bool waitable = wakeupAdded || maxFd >= 0;
#endif
    if (!waitable) {
      // 无任何可等待 fd（防御：正常情况下唤醒通道必然在集合里）
      runDueTimers(steadyNowMs());
      drainTasks();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }

    int timeout = waitTimeoutMs();
    timeval tv{};
    if (timeout < 0) {
      tv.tv_sec = 3600; // 唤醒通道已就绪，任何 fd 就绪/唤醒都会提前返回
      tv.tv_usec = 0;
    } else {
      tv.tv_sec = timeout / 1000;
      tv.tv_usec = static_cast<long>(timeout % 1000) * 1000;
    }

    int n = ::select(maxFd + 1, &readfds, &writefds, &exceptfds, &tv);
    if (n < 0) {
      // EINTR（Windows 为 WSAEINTR）或瞬时错误：处理任务与到期定时器后重试
      runDueTimers(steadyNowMs());
      drainTasks();
      continue;
    }

    // 先排空唤醒通道，但**不**丢弃本轮已收集的就绪 fd（4.8）
    if (FD_ISSET(wfd, &readfds)) {
      wakeupDrain();
    }

    // 就绪 fd 的精确分类：用一次 poll(revents) 把 HUP/ERR/NVAL 映射为
    // onClose/onError（select 本身无法区分挂断/异常）
    struct Ready {
      Socket::FdType fd;
      uint64_t gen;
      uint32_t ev; // select 位回退映射
    };
    std::vector<Ready> ready;
    std::vector<PollFd> pfds;
    for (auto &h : snapshot) {
      bool r = FD_ISSET(h.fd, &readfds) != 0;
      bool wr = FD_ISSET(h.fd, &writefds) != 0;
      bool ex = FD_ISSET(h.fd, &exceptfds) != 0;
      if (!r && !wr && !ex) {
        continue;
      }
      Ready item{};
      item.fd = h.fd;
      item.gen = h.handlerGen;
      item.ev = (r ? PollEvent::kRead : 0u) | (wr ? PollEvent::kWrite : 0u) |
                (ex ? PollEvent::kError : 0u);
      ready.push_back(item);
      pfds.push_back(PollFd{h.fd, static_cast<short>(POLLIN | POLLOUT), 0});
    }

#if defined(_WIN32)
    // 不用 WSAPoll 二次分类：WSAPoll 对已连接 TCP socket 恒报 POLLWRNORM
    // （MSKB 263957），会把可读事件覆盖成可写，读回调永不触发
    // （2026-12-31 Win10 实机复现）。直接使用上面的 select 位映射。
#else
    if (!pfds.empty()) {
      int rn = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 0);
      if (rn >= 0) {
        for (size_t i = 0; i < pfds.size(); ++i) {
          if (pfds[i].revents != 0) {
            ready[i].ev = fromPollRevents(pfds[i].revents);
          }
        }
      }
      // poll 失败时保留 select 位映射（可读/可写/异常）
    }
#endif

    for (auto &item : ready) {
      if (item.ev != 0) {
        dispatch(item.fd, item.gen, item.ev);
      }
    }

    // 定时器（4.5/4.7：异常隔离，回调内可增删定时器；SelectLoop 亦支持）
    runDueTimers(steadyNowMs());

    // 跨线程任务（4.9）
    drainTasks();
  }

  drainTasks(); // 出口冲刷剩余任务，保证 runInLoop 等待者完成
  releaseRun();
}

bool SelectLoop::addHandler(const PollHandler &h) {
  if (h.fd == Socket::kInvalidFd) {
    return false;
  }
#if !defined(_WIN32)
  // 4.8：fd >= FD_SETSIZE 会越界写 fd_set，直接拒绝注册
  int fdi = static_cast<int>(h.fd);
  if (fdi < 0 || fdi >= FD_SETSIZE) {
    return false;
  }
#endif
  // 4.1：未显式 init() 时惰性创建唤醒通道（失败不阻断注册，run() 会重试）
  ensureWakeup();

  PollHandler old;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = handlers_.find(h.fd);
    if (it != handlers_.end()) {
      // 旧 handler 移出锁外析构（4.4：析构函数若再调 loop 接口不会死锁）
      old = std::move(it->second);
      handlers_.erase(it);
    }
    PollHandler copy = h;
    copy.handlerGen = nextHandlerGen_.fetch_add(1, std::memory_order_relaxed);
    handlers_.emplace(h.fd, std::move(copy));
  }
  wakeup();
  return true;
}

bool SelectLoop::updateHandler(Socket::FdType fd, uint32_t events) {
  if (fd == Socket::kInvalidFd) {
    return false;
  }
  ensureWakeup();

  {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = handlers_.find(fd);
    if (it == handlers_.end()) {
      return false;
    }
    it->second.events = events;
  }
  wakeup();
  return true;
}

bool SelectLoop::removeHandler(Socket::FdType fd) {
  if (fd == Socket::kInvalidFd) {
    return false;
  }
  ensureWakeup();

  PollHandler old;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = handlers_.find(fd);
    if (it == handlers_.end()) {
      return false;
    }
    old = std::move(it->second);
    handlers_.erase(it);
  }
  wakeup();
  return true;
}

void SelectLoop::wakeup() {
  // 4.1：唤醒通道未就绪时惰性创建，保证未 init 也能唤醒
  if (!wakeupReady()) {
    ensureWakeup();
  }
  if (wakeupReady()) {
    wakeupWrite();
  }
}

} // namespace yynet
