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
//   - 内置定时器（小顶堆）与跨线程 wakeup（eventfd / self-pipe）
//
// 非 Linux 平台 init() 返回 false，请改用 PollLoop 或 SelectLoop。

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

#include "yynet/event_loop.h"

namespace yynet {

class YYNET_API EpollLoop : public EventLoopBase
{
    DELETE_COPY_MOVE( EpollLoop )

public:
    using TimerId = uint64_t;

    EpollLoop();
    ~EpollLoop() override;

    bool init() override;
    void run() override;
    void stop() override;

    bool addHandler( const PollHandler& h ) override;
    bool updateHandler( Socket::FdType fd, uint32_t events ) override;
    bool removeHandler( Socket::FdType fd ) override;

    void wakeup() override;

    bool isRunning() const override { return running_.load(); }

    // 挂一个定时器（ms 精度，到了之后执行 cb）
    // 返回定时器 id，可调用 cancelTimer 取消
    TimerId addTimer( int64_t delayMs, std::function<void()> cb );
    bool cancelTimer( TimerId id );

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> running_ { false };
    int epollFd_ { -1 };  // Linux 下有效；其他平台保持 -1

    // 唤醒管道（eventfd 优先，退化 self-pipe）
    int wakeupR_ { -1 };
    int wakeupW_ { -1 };
};

// 兼容别名：默认事件循环用 epoll
using EventLoop = EpollLoop;

}  // namespace yynet
