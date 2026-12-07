/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   PollLoop：EventLoopBase 的 poll() 实现。
 * @file    poll_loop.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

// PollLoop：EventLoopBase 的 poll() 实现。
// 比 select() 好：无 FD_SETSIZE 限制、内核直接返回「有事件的 fd」数组。
// 比 epoll() 差：每次 poll 都要拷贝全部 pollfd 到内核，O(N)。
// Linux/macOS/QNX/Android 都可用。接口完全对齐 EpollLoop。

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

#include "yynet/event_loop.h"

namespace yynet {

class YYNET_API PollLoop : public EventLoopBase
{
    DELETE_COPY_MOVE( PollLoop )

public:
    using TimerId = uint64_t;

    PollLoop();
    ~PollLoop() override;

    bool init() override;
    void run() override;
    void stop() override;

    bool addHandler( const PollHandler& h ) override;
    bool updateHandler( Socket::FdType fd, uint32_t events ) override;
    bool removeHandler( Socket::FdType fd ) override;

    void wakeup() override;

    bool isRunning() const override { return running_.load(); }

    TimerId addTimer( int64_t delayMs, std::function<void()> cb );
    bool cancelTimer( TimerId id );

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> running_ { false };

    // wakeup pipe
    int wakeupR_ { -1 };
    int wakeupW_ { -1 };
};

}  // namespace yynet
