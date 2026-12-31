/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   超时后把 lastResetMs_ 挪到 now，防止连续触发
 * @file    heartbeat.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *  5.2 修复说明：
 *  - start()/stop() 以 mutex_ 串行化，worker 状态由 control_->running
 *    状态机表达，杜绝并发 start/stop 对 joinable 线程二次赋值/析构。
 *  - 工作线程只持有 shared_ptr<Control>（超时回调也在 Control 内），
 *    不再捕获裸 this；因此在超时回调内调用 stop() 或析构对象：
 *    1) 回调线程调用 stop()：检测到 thread_.get_id() == 当前线程，
 *       改为请求退出 + detach，绝不 join 自身；
 *    2) 回调内 delete this：析构同样走 detach 路径，工作线程依靠
 *       shared_ptr<Control> 安全退出后自动释放资源。
 ************************************************************************/

#include "yynet/heartbeat.h"

#include <chrono>
#include <thread>

namespace yynet {

namespace {

int64_t nowSteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

} // namespace

/************************************************************************
 * @brief   工作线程共享的控制块（5.2）
 * **********************************************************************
 * @remarks
 * 线程只触碰本结构；Heartbeat 对象析构不影响本结构的生命周期。
 ************************************************************************/
struct Heartbeat::Control {
  std::atomic<bool> running{false};
  std::atomic<int64_t> lastResetMs{0}; // steady_clock ms
  int64_t timeoutMs{0};
  int64_t checkIntervalMs{0};
  TimeoutCallback cb;
};

Heartbeat::Heartbeat(int64_t timeoutMs, TimeoutCallback cb,
                     int64_t checkIntervalMs)
    : timeoutMs_(timeoutMs), checkIntervalMs_(checkIntervalMs),
      timeoutCb_(std::move(cb)) {}

Heartbeat::~Heartbeat() { stop(); }

void Heartbeat::start() {
  std::lock_guard<std::mutex> lock(mutex_);

  if (control_ && control_->running.load(std::memory_order_acquire)) {
    return; // 已经在跑（幂等）
  }
  // 回收上一轮已结束但尚未 join 的线程
  if (thread_.joinable()) {
    thread_.join();
  }

  auto ctrl = std::make_shared<Control>();
  ctrl->timeoutMs = timeoutMs_;
  ctrl->checkIntervalMs = checkIntervalMs_ > 0 ? checkIntervalMs_ : 1;
  ctrl->cb = timeoutCb_;
  ctrl->lastResetMs.store(nowSteadyMs(), std::memory_order_relaxed);
  ctrl->running.store(true, std::memory_order_release);
  control_ = ctrl;

  try {
    thread_ = std::thread([ctrl]() { Heartbeat::workerLoop(ctrl); });
  } catch (...) {
    // 线程创建失败：回滚状态，保持对象可重新 start
    ctrl->running.store(false, std::memory_order_release);
    control_.reset();
    throw;
  }
}

void Heartbeat::stop() {
  std::unique_lock<std::mutex> lock(mutex_);

  if (control_) {
    control_->running.store(false, std::memory_order_release); // 请求退出
  }

  if (!thread_.joinable()) {
    return;
  }
  if (thread_.get_id() == std::this_thread::get_id()) {
    // 5.2：超时回调内调用 stop()（或回调内析构）——不能 join 自身。
    // 工作线程只持有 control_，detach 后线程自行退出并释放资源。
    std::thread worker = std::move(thread_);
    lock.unlock();
    worker.detach();
    return;
  }
  std::thread worker = std::move(thread_);
  lock.unlock();
  worker.join();
}

void Heartbeat::reset() {
  std::shared_ptr<Control> ctrl;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ctrl = control_;
  }
  if (ctrl) {
    ctrl->lastResetMs.store(nowSteadyMs(), std::memory_order_relaxed);
  }
}

bool Heartbeat::isRunning() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return control_ && control_->running.load(std::memory_order_acquire);
}

void Heartbeat::workerLoop(std::shared_ptr<Control> ctrl) {
  while (ctrl->running.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(
        std::chrono::milliseconds(ctrl->checkIntervalMs));
    if (!ctrl->running.load(std::memory_order_relaxed)) {
      break;
    }

    int64_t now = nowSteadyMs();
    int64_t last = ctrl->lastResetMs.load(std::memory_order_relaxed);
    if (now - last > ctrl->timeoutMs) {
      if (ctrl->cb) {
        ctrl->cb();
      }
      // 超时后把 lastResetMs_ 挪到 now，防止连续触发
      ctrl->lastResetMs.store(now, std::memory_order_relaxed);
    }
  }
}

} // namespace yynet
