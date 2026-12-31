/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   事件类型（与 epoll EPOLLIN/EPOLLOUT 等对齐，跨平台）
 * @file    event_loop.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "yynet/compat.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"

namespace yynet {

/************************************************************************
 * @brief   事件类型（与 epoll EPOLLIN/EPOLLOUT 等对齐，跨平台）
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
struct PollEvent {
  static constexpr uint32_t kNone = 0;
  static constexpr uint32_t kRead = 1 << 0;   // 可读
  static constexpr uint32_t kWrite = 1 << 1;  // 可写
  static constexpr uint32_t kClosed = 1 << 2; // 对端关闭 / 读半关闭
  static constexpr uint32_t kError = 1 << 3;  // 错误
};

/************************************************************************
 * @brief   Poll 条目：fd + 事件掩码 + 回调
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          handlerGen 为事件循环内部维护的「代数」，用于过期
 *          removeHandler 与派发的过期校验（fd 复用防护），用户无需设置。
 ************************************************************************/
struct PollHandler {
  Socket::FdType fd{Socket::kInvalidFd};
  uint32_t events{PollEvent::kRead};
  std::function<void()> onRead;
  std::function<void()> onWrite;
  std::function<void()> onClose;
  std::function<void()> onError;
  uint64_t handlerGen{0}; // 内部代数（addHandler 时分配），用户勿改
};

/************************************************************************
 * @brief   事件循环基类。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          实现有：EpollLoop（Linux 主力）/ PollLoop / SelectLoop。
 *          run() 阻塞直到 stop()。所有 add/update/remove 操作线程安全，
 *          可从任意线程跨线程操作（内部走 eventfd / pipe 唤醒）。
 *          使用：持有基类指针即可，业务代码不依赖具体实现。
 *
 *          公共逻辑（定时器、跨线程任务队列、唤醒通道、run/stop 状态
 *          管理、回调异常隔离与派发顺序）全部收敛在本基类，三个实现
 *          行为保持一致：
 *          - 定时器：三个实现均支持（SelectLoop 亦支持）；
 *          - 未显式 init() 时，addHandler / addTimer / wakeup 等会惰性
 *            初始化唤醒通道，随后 run() 不会再挂死；
 *          - 用户回调抛出异常会被捕获并记录，循环不退出。
 ************************************************************************/
class YYNET_API EventLoopBase {
  DELETE_COPY_MOVE(EventLoopBase)

public:
  // 定时器 id：各实现自行保证唯一
  using TimerId = uint64_t;
  /************************************************************************
   * @brief   构造事件循环基类对象
   * **********************************************************************
   * @remarks
   ************************************************************************/
  EventLoopBase() = default;
  /************************************************************************
   * @brief   销毁事件循环基类对象
   * **********************************************************************
   * @remarks
   ************************************************************************/
  virtual ~EventLoopBase() = default;

  /************************************************************************
   * @brief   初始化事件循环
   * @return  true 表示初始化成功；false 表示失败
   * **********************************************************************
   * @remarks
   *          未显式调用时，addHandler / addTimer / wakeup 等接口会按需
   *          惰性初始化（见各实现），因此「不 init 直接 run」也是安全的。
   ************************************************************************/
  virtual bool init() = 0;

  /************************************************************************
   * @brief   运行事件循环，阻塞直到调用 stop()
   * **********************************************************************
   * @remarks
   *          - 已在运行时再次调用 run() 会立即返回（不重入）；
   *          - stop() 在 run() 入口前后并发调用都不会被吞掉；
   *          - stop() 在循环未运行时也会记录停止请求，下一次 run()
   *            会立即返回（一次性消费）。
   ************************************************************************/
  virtual void run() = 0; // 阻塞

  /************************************************************************
   * @brief   停止事件循环
   * **********************************************************************
   * @remarks
   *          线程安全；与 run() 并发调用不会丢失停止请求。
   *          基类提供统一实现（设置停止标志 + 唤醒），三个实现共用。
   ************************************************************************/
  virtual void stop() {
    stopRequested_.store(true, std::memory_order_relaxed);
    running_.store(false, std::memory_order_release);
    wakeup();
  }

  /************************************************************************
   * @brief   向事件循环注册一个 PollHandler
   * @param   h 待注册的 Poll 条目，含 fd、事件掩码及各类回调
   * @return  true 表示注册成功；false 表示失败
   * **********************************************************************
   * @remarks
   ************************************************************************/
  virtual bool addHandler(const PollHandler &h) = 0;

  /************************************************************************
   * @brief   更新指定 fd 监听的事件掩码
   * @param   fd 要更新的 fd
   * @param   events 新的事件掩码，取值见 PollEvent
   * @return  true 表示更新成功；false 表示失败
   * **********************************************************************
   * @remarks
   ************************************************************************/
  virtual bool updateHandler(Socket::FdType fd, uint32_t events) = 0;

  /************************************************************************
   * @brief   移除指定 fd 的监听
   * @param   fd 要移除监听的 fd
   * @return  true 表示移除成功；false 表示失败
   * **********************************************************************
   * @remarks
   *          带代数校验：close 后 fd 号被新 socket 复用时，迟到的
   *          removeHandler 不会误删新 fd 的 handler。
   ************************************************************************/
  virtual bool removeHandler(Socket::FdType fd) = 0;

  /************************************************************************
   * @brief   唤醒阻塞在 run() 中的线程
   * **********************************************************************
   * @remarks
   * 跨线程调用 add/update/remove 后内部也会自动调用。
   * 唤醒通道未创建时会按需惰性创建，未显式 init() 时调用也安全。
   ************************************************************************/
  virtual void wakeup() = 0;

  /************************************************************************
   * @brief   挂载一个毫秒精度的定时器，到期后执行回调
   * @param   delayMs 延迟时间，单位毫秒（int64_t，内部保持 64 位，
   *          不会被窄化为 int）
   * @param   cb 定时器到期时执行的回调
   * @return  返回定时器 id（0 表示该实现不支持定时器）
   * **********************************************************************
   * @remarks
   *          三个实现均支持（基类统一实现，内部小顶堆 + 有序集合）。
   *          cancelTimer 会真正从容器移除（非仅打标记）。
   *          定时器回调内可以安全地 addTimer / cancelTimer（包括删除
   *          自身），迭代安全由基类保证。
   ************************************************************************/
  virtual TimerId addTimer(int64_t delayMs, std::function<void()> cb);

  /************************************************************************
   * @brief   取消指定 id 的定时器
   * @param   id addTimer 返回的定时器 id
   * @return  true 表示取消成功；false 表示未找到对应定时器
   * **********************************************************************
   * @remarks
   *          真正从堆/容器移除并析构回调，取消的长定时器不会滞留内存。
   ************************************************************************/
  virtual bool cancelTimer(TimerId id);

  /************************************************************************
   * @brief   向事件循环投递一个跨线程任务，在 loop 线程中执行
   * @param   task 待执行的可调用对象
   * **********************************************************************
   * @remarks
   * 线程语义：
   *          - 可从任意线程调用（线程安全）；
   *          - loop 正在运行：任务在 loop 线程串行执行（与 fd 回调、
   *            定时器回调互斥调度，天然串行化，无数据竞争）；
   *          - loop 未运行：任务暂存，run() 启动后首先执行；
   *          - loop 线程内调用：同样入队，在下一轮循环开头执行
   *            （不会立即重入）。
   *          典型用途：工作线程把结果投递回 loop 线程（如跨线程 send）。
   ************************************************************************/
  void queueInLoop(std::function<void()> task);

  /************************************************************************
   * @brief   在 loop 线程中执行任务；非 loop 线程调用则投递并阻塞等待
   * @param   task 待执行的可调用对象
   * **********************************************************************
   * @remarks
   * 线程语义：
   *          - 当前是 loop 线程：立即同步执行（无死锁）；
   *          - loop 正在运行且当前非 loop 线程：投递到 loop 线程并阻塞
   *            直到任务执行完毕（勿在 loop 线程要执行的回调里对同一
   *            loop 调用 runInLoop 等待自身，会死锁——loop 线程内调用
   *            则直接执行，无此问题）；
   *          - loop 未运行：在调用线程直接执行。
   ************************************************************************/
  void runInLoop(std::function<void()> task);

  /************************************************************************
   * @brief   返回事件循环是否正在运行
   * @return  true 表示正在运行；false 表示未运行
   * **********************************************************************
   * @remarks
   ************************************************************************/
  virtual bool isRunning() const = 0;

protected:
  /************************************************************************
   * @brief   当前时间（steady_clock 毫秒）
   ************************************************************************/
  static int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  /************************************************************************
   * @brief   当前线程是否为事件循环线程
   ************************************************************************/
  bool isLoopThread() const {
    return loopTid_.load(std::memory_order_acquire) ==
           std::this_thread::get_id();
  }

  /************************************************************************
   * @brief   run() 入口：处理 running_/stopRequested_ 并发竞态
   * @return  false 表示应立即返回（已在运行，或 stop() 先到达）
   * **********************************************************************
   * @remarks
   *          修复：run() 无条件 running_.store(true) 会覆盖并发 stop()。
   ************************************************************************/
  bool acquireRun() {
    if (running_.exchange(true)) {
      return false; // 已在其他线程运行，不重入
    }
    if (stopRequested_.exchange(false)) {
      // stop() 与本次 run() 入口并发（甚至先于 run()）到达：尊重请求
      running_.store(false, std::memory_order_release);
      return false;
    }
    return true;
  }

  /************************************************************************
   * @brief   run() 出口：清理循环线程标记与一次性停止请求
   ************************************************************************/
  void releaseRun() {
    loopTid_.store(std::thread::id{}, std::memory_order_release);
    stopRequested_.store(false, std::memory_order_relaxed);
  }

  /************************************************************************
   * @brief   统一的定时器实现：注册定时器（线程安全）
   ************************************************************************/
  TimerId addTimerImpl(int64_t delayMs, std::function<void()> cb) {
    if (delayMs < 0) {
      delayMs = 0;
    }
    TimerId id = 0;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      id = nextTimerId_++;
      int64_t deadlineMs = steadyNowMs() + delayMs;
      timers_.emplace(id, TimerEntry{deadlineMs, std::move(cb)});
      timerOrder_.emplace(deadlineMs, id);
    }
    wakeup(); // 让等待中的 loop 重新计算超时
    return id;
  }

  /************************************************************************
   * @brief   统一的定时器实现：真正从容器移除并析构回调（线程安全）
   ************************************************************************/
  bool cancelTimerImpl(TimerId id) {
    // 先取出回调再解锁析构：回调析构函数若再调 loop 接口不会同线程死锁
    TimerEntry dead;
    bool found = false;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      auto it = timers_.find(id);
      if (it == timers_.end()) {
        return false;
      }
      found = true;
      dead = std::move(it->second);
      timerOrder_.erase(std::make_pair(dead.deadlineMs, id));
      timers_.erase(it);
    }
    return found;
  }

  /************************************************************************
   * @brief   距最近一个定时器到期的毫秒数；-1 表示当前无定时器
   ************************************************************************/
  int64_t nextTimerDelayMs() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (timerOrder_.empty()) {
      return -1;
    }
    int64_t delay = timerOrder_.begin()->first - steadyNowMs();
    return delay > 0 ? delay : 0;
  }

  /************************************************************************
   * @brief   执行所有到期定时器（仅 loop 线程调用）
   * **********************************************************************
   * @remarks
   *          逐个取出回调后在锁外执行，因此回调内 addTimer /
   *          cancelTimer（含删除自身）都是迭代安全的。
   ************************************************************************/
  void runDueTimers(int64_t nowMs) {
    for (;;) {
      std::function<void()> cb;
      {
        std::lock_guard<std::mutex> lk(mtx_);
        if (timerOrder_.empty()) {
          break;
        }
        auto it = timerOrder_.begin();
        if (it->first > nowMs) {
          break;
        }
        auto tit = timers_.find(it->second);
        timerOrder_.erase(it);
        if (tit == timers_.end()) {
          continue; // 不应发生（自洽性保护）
        }
        cb = std::move(tit->second.cb);
        timers_.erase(tit);
      }
      safeInvoke("timer", cb);
    }
  }

  /************************************************************************
   * @brief   计算本轮 wait 的超时（毫秒）
   * @return  -1 表示可无限等待（有唤醒通道）；否则为 0 ~ INT_MAX
   * **********************************************************************
   * @remarks
   *          64 位定时器延迟只在收敛到平台 int 上限时截断（不再
   *          窄化为 int 溢出变负）；唤醒通道不可用时退化为 200ms
   *          轮询，保证挂起操作最终会被处理。
   ************************************************************************/
  int waitTimeoutMs() {
    int64_t delay = nextTimerDelayMs();
    bool ready = wakeupReady();
    if (delay < 0) {
      return ready ? -1 : 200;
    }
    if (!ready) {
      delay = delay < 200 ? delay : 200;
    }
    constexpr int64_t kMaxWait = 0x7FFFFFFF; // int 上限，约 24.8 天
    if (delay > kMaxWait) {
      delay = kMaxWait;
    }
    return static_cast<int>(delay);
  }

  /************************************************************************
   * @brief   执行所有已投递的跨线程任务（仅 loop 线程调用）
   ************************************************************************/
  void drainTasks() {
    for (;;) {
      std::vector<std::function<void()>> batch;
      {
        std::lock_guard<std::mutex> lk(mtx_);
        if (tasks_.empty()) {
          break;
        }
        batch.reserve(tasks_.size());
        while (!tasks_.empty()) {
          batch.push_back(std::move(tasks_.front()));
          tasks_.pop_front();
        }
      }
      for (auto &t : batch) {
        safeInvoke("queued task", t);
      }
    }
  }

  /************************************************************************
   * @brief   带异常隔离的回调调用：异常被捕获记录，循环不退出
   ************************************************************************/
  static void safeInvoke(const char *what, const std::function<void()> &cb) {
    if (!cb) {
      return;
    }
    try {
      cb();
    } catch (const std::exception &e) {
      std::fprintf(stderr, "[yynet] EventLoop: exception in %s: %s\n", what,
                   e.what());
    } catch (...) {
      std::fprintf(stderr, "[yynet] EventLoop: unknown exception in %s\n",
                   what);
    }
  }

  /************************************************************************
   * @brief   按固定顺序派发单个 fd 的就绪事件：read → write → close → error
   * @param   h 就绪事件的 handler（调用方已查表取得）
   * @param   ev 就绪事件掩码（PollEvent 位集）
   * @param   alive 每个回调后调用：返回 false 表示 handler 已被移除或
   *          替换，立即停止本 fd 后续派发
   * **********************************************************************
   * @remarks
   *          - HUP（close）在数据事件之后触发，避免先 close 丢尾部数据；
   *          - 每个回调都带异常隔离。
   ************************************************************************/
  static void invokeOrdered(const PollHandler &h, uint32_t ev,
                            const std::function<bool()> &alive) {
    if (ev & PollEvent::kRead) {
      safeInvoke("onRead", h.onRead);
      if (!alive()) {
        return;
      }
    }
    if (ev & PollEvent::kWrite) {
      safeInvoke("onWrite", h.onWrite);
      if (!alive()) {
        return;
      }
    }
    if (ev & PollEvent::kClosed) {
      safeInvoke("onClose", h.onClose);
      if (!alive()) {
        return;
      }
    }
    if (ev & PollEvent::kError) {
      safeInvoke("onError", h.onError);
    }
  }

  // ---- 唤醒通道（惰性创建，三实现共用） ----

  /************************************************************************
   * @brief   惰性创建唤醒通道（线程安全）
   * @return  true 表示通道可用；false 表示创建失败
   * **********************************************************************
   * @remarks
   *          POSIX 为 pipe（两端均非阻塞，4.6）；Windows 为一对
   *          已连接 loopback socket。
   ************************************************************************/
  bool ensureWakeup() {
    std::lock_guard<std::mutex> lk(wakeupMtx_);
    if (wakeupR_ != Socket::kInvalidFd) {
      return true;
    }
    Socket::FdType r = Socket::kInvalidFd;
    Socket::FdType w = Socket::kInvalidFd;
    if (!createWakeupPair(r, w)) {
      return false;
    }
    wakeupR_ = r;
    wakeupW_ = w;
    return true;
  }

  /************************************************************************
   * @brief   唤醒通道是否已创建
   ************************************************************************/
  bool wakeupReady() const {
    std::lock_guard<std::mutex> lk(wakeupMtx_);
    return wakeupR_ != Socket::kInvalidFd;
  }

  /************************************************************************
   * @brief   读端 fd（未创建时返回 kInvalidFd）
   ************************************************************************/
  Socket::FdType wakeupReadFd() const {
    std::lock_guard<std::mutex> lk(wakeupMtx_);
    return wakeupR_;
  }

  /************************************************************************
   * @brief   写端 fd（未创建时返回 kInvalidFd）
   ************************************************************************/
  Socket::FdType wakeupWriteFd() const {
    std::lock_guard<std::mutex> lk(wakeupMtx_);
    return wakeupW_;
  }

  /************************************************************************
   * @brief   写一个唤醒字节（写满时丢弃，不阻塞调用线程）
   ************************************************************************/
  void wakeupWrite() { writeWakeupFd(wakeupWriteFd()); }

  /************************************************************************
   * @brief   排空唤醒通道（仅 loop 线程调用）
   ************************************************************************/
  void wakeupDrain() { drainWakeupFd(wakeupReadFd()); }

  /************************************************************************
   * @brief   关闭并复位唤醒通道
   ************************************************************************/
  void closeWakeupChannel() {
    std::lock_guard<std::mutex> lk(wakeupMtx_);
    closeWakeupFd(wakeupR_);
    closeWakeupFd(wakeupW_);
  }

  /************************************************************************
   * @brief   创建一对唤醒通道
   * @param   r 读端（输出）
   * @param   w 写端（输出）
   * @return  true 表示创建成功
   * **********************************************************************
   * @remarks
   *          POSIX：pipe(2)，两端均设 O_NONBLOCK（写满丢弃不阻塞）。
   *          Windows：一对已连接的 loopback TCP socket，两端 FIONBIO。
   ************************************************************************/
  static bool createWakeupPair(Socket::FdType &r, Socket::FdType &w) {
#if defined(_WIN32)
    SOCKET listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) {
      return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) !=
        0) {
      ::closesocket(listener);
      return false;
    }
    if (::listen(listener, 1) != 0) {
      ::closesocket(listener);
      return false;
    }
    int len = static_cast<int>(sizeof(addr));
    if (::getsockname(listener, reinterpret_cast<sockaddr *>(&addr), &len) !=
        0) {
      ::closesocket(listener);
      return false;
    }
    SOCKET client = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (client == INVALID_SOCKET) {
      ::closesocket(listener);
      return false;
    }
    if (::connect(client, reinterpret_cast<sockaddr *>(&addr), len) != 0) {
      ::closesocket(client);
      ::closesocket(listener);
      return false;
    }
    SOCKET server = ::accept(listener, nullptr, nullptr);
    ::closesocket(listener);
    if (server == INVALID_SOCKET) {
      ::closesocket(client);
      return false;
    }
    u_long nb = 1;
    ::ioctlsocket(server, FIONBIO, &nb); // 读端非阻塞
    ::ioctlsocket(client, FIONBIO, &nb); // 写端非阻塞
    r = static_cast<Socket::FdType>(server);
    w = static_cast<Socket::FdType>(client);
    return true;
#else
    int pipefd[2];
    if (::pipe(pipefd) != 0) {
      return false;
    }
    // 两端都设非阻塞：写端写满时丢弃唤醒字节而不是阻塞调用线程
    for (int i = 0; i < 2; ++i) {
      int flags = ::fcntl(pipefd[i], F_GETFL, 0);
      if (flags >= 0) {
        ::fcntl(pipefd[i], F_SETFL, flags | O_NONBLOCK);
      }
    }
    r = pipefd[0];
    w = pipefd[1];
    return true;
#endif
  }

  /************************************************************************
   * @brief   向唤醒通道写端写一个字节（非阻塞，写满丢弃）
   ************************************************************************/
  static void writeWakeupFd(Socket::FdType w) {
    if (w == Socket::kInvalidFd) {
      return;
    }
    char c = 1;
#if defined(_WIN32)
    ::send(w, &c, 1, 0);
#else
    ssize_t ignored = ::write(w, &c, 1);
    (void)ignored; // EAGAIN（写满）时唤醒请求本就挂起，直接丢弃
#endif
  }

  /************************************************************************
   * @brief   排空唤醒通道读端的所有数据
   ************************************************************************/
  static void drainWakeupFd(Socket::FdType r) {
    if (r == Socket::kInvalidFd) {
      return;
    }
    char buf[64];
    for (;;) {
#if defined(_WIN32)
      int n = ::recv(r, buf, static_cast<int>(sizeof(buf)), 0);
#else
      ssize_t n = ::read(r, buf, sizeof(buf));
#endif
      if (n <= 0) {
        break;
      }
    }
  }

  /************************************************************************
   * @brief   关闭唤醒通道的一端并置为 kInvalidFd
   ************************************************************************/
  static void closeWakeupFd(Socket::FdType &fd) {
    if (fd == Socket::kInvalidFd) {
      return;
    }
#if defined(_WIN32)
    ::closesocket(fd);
#else
    ::close(fd);
#endif
    fd = Socket::kInvalidFd;
  }

  // ---- 共享状态 ----

  // run/stop 状态
  std::atomic<bool> running_{false};
  std::atomic<bool> stopRequested_{false};
  std::atomic<std::thread::id> loopTid_{std::thread::id{}};

  // handler 代数（addHandler 时分配，用于过期 Remove / 派发校验）
  std::atomic<uint64_t> nextHandlerGen_{1};

  // 定时器与任务队列（mtx_ 保护）
  std::mutex mtx_;
  struct TimerEntry {
    int64_t deadlineMs{0};
    std::function<void()> cb;
  };
  std::map<TimerId, TimerEntry> timers_;
  std::set<std::pair<int64_t, TimerId>> timerOrder_; // (deadline, id) 小顶
  TimerId nextTimerId_{1};
  std::deque<std::function<void()>> tasks_;

  // 唤醒通道（POSIX pipe / Windows loopback socket，惰性创建）
  Socket::FdType wakeupR_{Socket::kInvalidFd};
  Socket::FdType wakeupW_{Socket::kInvalidFd};
  mutable std::mutex wakeupMtx_;
  std::mutex initMtx_; // 惰性 init 的双重检查锁
};

/************************************************************************
 * @brief   统一实现：挂载定时器
 ************************************************************************/
inline auto EventLoopBase::addTimer(int64_t delayMs, std::function<void()> cb)
    -> TimerId {
  return addTimerImpl(delayMs, std::move(cb));
}

/************************************************************************
 * @brief   统一实现：取消定时器（真正移除）
 ************************************************************************/
inline bool EventLoopBase::cancelTimer(TimerId id) {
  return cancelTimerImpl(id);
}

inline void EventLoopBase::queueInLoop(std::function<void()> task) {
  {
    std::lock_guard<std::mutex> lk(mtx_);
    tasks_.push_back(std::move(task));
  }
  wakeup(); // 唤醒 loop 线程立即处理（未 init 时会惰性创建通道）
}

inline void EventLoopBase::runInLoop(std::function<void()> task) {
  if (isLoopThread() || !running_.load(std::memory_order_acquire)) {
    // loop 线程内：直接执行；loop 未运行：在调用线程执行（避免死锁）
    safeInvoke("runInLoop", task);
    return;
  }
  std::promise<void> done;
  auto fut = done.get_future();
  queueInLoop([&task, &done]() {
    safeInvoke("runInLoop", task);
    done.set_value();
  });
  fut.wait();
  // loop 退出前出口会冲刷剩余任务，等待者不会悬挂
}

} // namespace yynet
