/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   EpollLoop：EventLoopBase 的 epoll() 实现（Linux 主力）。
 * @file    epoll_loop.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

// EpollLoop：EventLoopBase 的 epoll() 实现（Linux 主力）。
//
// 特点：
//   - 内核维护 interest set，一次 epoll_ctl 之后无需重复提交
//   - epoll_wait 只返回就绪 fd，复杂度 O(就绪数)
//   - 支持 10k+ 并发连接（C10K 以上）
//   - 定时器/跨线程任务与 wakeup（self-pipe，两端非阻塞）由基类统一提供
//
// 非 Linux 平台 init() 返回 false，请改用 PollLoop 或 SelectLoop。

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

#include "yynet/event_loop.h"
#if !defined(__linux__)
// 非 Linux 平台（Windows / QNX 等）没有 epoll，默认事件循环用 PollLoop。
#include "yynet/poll_loop.h"
#endif

namespace yynet {

class YYNET_API EpollLoop : public EventLoopBase {
  DELETE_COPY_MOVE(EpollLoop)

public:
  using TimerId = uint64_t;

  /************************************************************************
   * @brief   构造 EpollLoop 对象
   * **********************************************************************
   * @remarks
   ************************************************************************/
  EpollLoop();

  /************************************************************************
   * @brief   销毁 EpollLoop 对象
   * **********************************************************************
   * @remarks
   ************************************************************************/
  ~EpollLoop() override;

  /************************************************************************
   * @brief   初始化 epoll 事件循环
   * @return  true 表示初始化成功；false 表示失败
   * **********************************************************************
   * @remarks
   * 非 Linux 平台返回 false，应改用 PollLoop 或 SelectLoop
   ************************************************************************/
  bool init() override;

  /************************************************************************
   * @brief   运行 epoll 事件循环，阻塞直到调用 stop()
   * **********************************************************************
   * @remarks
   * epoll_wait 只返回就绪 fd，复杂度为 O(就绪数)
   ************************************************************************/
  void run() override;

  /************************************************************************
   * @brief   停止 epoll 事件循环
   * **********************************************************************
   * @remarks
   *          使用基类统一实现（设置停止标志 + 唤醒）
   ************************************************************************/

  /************************************************************************
   * @brief   向 epoll 注册一个 PollHandler
   * @param   h 待注册的 Poll 条目，含 fd、事件掩码及各类回调
   * @return  true 表示注册成功；false 表示失败
   * **********************************************************************
   * @remarks
   * 注册后由内核维护 interest set，无需重复提交
   ************************************************************************/
  bool addHandler(const PollHandler &h) override;

  /************************************************************************
   * @brief   更新指定 fd 在 epoll 中监听的事件
   * @param   fd 要更新的 fd
   * @param   events 新的事件掩码，取值见 PollEvent
   * @return  true 表示更新成功；false 表示失败
   * **********************************************************************
   * @remarks
   ************************************************************************/
  bool updateHandler(Socket::FdType fd, uint32_t events) override;

  /************************************************************************
   * @brief   从 epoll 中移除指定 fd 的监听
   * @param   fd 要移除监听的 fd
   * @return  true 表示移除成功；false 表示失败
   * **********************************************************************
   * @remarks
   ************************************************************************/
  bool removeHandler(Socket::FdType fd) override;

  /************************************************************************
   * @brief   唤醒阻塞在 epoll_wait 中的线程
   * **********************************************************************
   * @remarks
   * 内部通过 self-pipe 实现；唤醒通道未创建时按需惰性创建，
   * 未显式 init() 时调用也安全（修复：addHandler 后未 init 直接
   * run() 永久挂死的问题）
   ************************************************************************/
  void wakeup() override;

  /************************************************************************
   * @brief   返回事件循环是否正在运行
   * @return  true 表示正在运行；false 表示未运行
   * **********************************************************************
   * @remarks
   ************************************************************************/
  bool isRunning() const override { return running_.load(); }

  /************************************************************************
   * @brief   挂载一个毫秒精度的定时器，到期后执行回调
   * @param   delayMs 延迟时间，单位毫秒（int64_t，不窄化）
   * @param   cb 定时器到期时执行的回调
   * @return  返回定时器 id，可传给 cancelTimer 取消
   * **********************************************************************
   * @remarks
   *          基类统一实现（小顶堆 + 有序集合，cancelTimer 真正移除）
   ************************************************************************/

  /************************************************************************
   * @brief   取消指定 id 的定时器
   * @param   id addTimer 返回的定时器 id
   * @return  true 表示取消成功；false 表示未找到对应定时器
   * **********************************************************************
   * @remarks
   *          基类统一实现，真正从容器移除并析构回调
   ************************************************************************/

private:
  struct Impl;

  // 跨线程操作请求（Add/Update/Remove），由 loop 线程按序应用
  struct Op {
    enum Type { Add, Update, Remove };

    Type type;
    PollHandler handler;   // Add 时有效
    Socket::FdType fd;     // 目标 fd
    uint32_t events{0};    // Update 时有效
    uint64_t expectGen{0}; // Remove 时的代数校验（4.3①）
  };

  // 惰性初始化 epoll fd + 唤醒通道（线程安全），init()/run()/addHandler
  // 等入口都会调用
  bool ensureInit();

  // 应用单个挂起操作（仅 loop 线程调用；旧 handler 在锁外析构）
  void applyOp(const Op &op);
  // 取出并应用全部挂起操作
  void applyPendingOps();
  // 派发单个 fd 的就绪事件（实时查表 + 代数校验 + 异常隔离）
  void dispatchFd(Socket::FdType fd, uint32_t ev);
  // 在持锁状态下为迟到的 Remove 快照当前 handler 代数
  uint64_t snapshotRemoveGenLocked(Socket::FdType fd);

  std::unique_ptr<Impl> impl_;
  int epollFd_{-1}; // Linux 下有效；其他平台保持 -1
};

// 兼容别名：默认事件循环用 epoll
#if defined(__linux__)
using EventLoop = EpollLoop;
#else
// Windows 上没有 epoll，PollLoop 走 WSAPoll；QNX 上走 poll(2)
using EventLoop = PollLoop;
#endif

} // namespace yynet
