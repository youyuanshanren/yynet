/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   心跳检测：独立线程周期性 reset 一个计数器，若超时未被外部
 * @file    heartbeat.h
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
#include <functional>
#include <thread>

#include "yynet/export.h"
#include "yynet/global_macro.h"

namespace yynet {

/************************************************************************
 * @brief   心跳检测：独立线程周期性 reset 一个计数器，若超时未被外部
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          reset() 则触发 TimeoutCallback。
 *          使用方式：
 *            Heartbeat hb(3000, [](){ 超时处理 });
 *            hb.start();
 *            ... 收到对端心跳包时调 hb.reset() ...
 *            hb.stop();
 *          注意：回调在内部检测线程上执行，请勿阻塞太久。
 ************************************************************************/
class YYNET_API Heartbeat
{
    DELETE_COPY_MOVE( Heartbeat )

public:
    using TimeoutCallback = std::function<void()>;

    // timeoutMs：多久没收到心跳就触发回调
    // checkIntervalMs：检测间隔（不能太大，否则响应慢；太小则浪费 CPU）
    Heartbeat( int64_t timeoutMs,
               TimeoutCallback cb,
               int64_t checkIntervalMs = 500 );
    ~Heartbeat();

    void start();
    void stop();

    // 收到心跳包时调用，重置计时器
    void reset();

    bool isRunning() const { return running_.load(); }

private:
    void runLoop_();

    int64_t timeoutMs_;
    int64_t checkIntervalMs_;
    TimeoutCallback timeoutCb_;

    std::atomic<bool> running_ { false };
    std::thread thread_;

    // 上一次收到 reset 的时间戳（steady_clock ms）
    std::atomic<int64_t> lastResetMs_ { 0 };
};

}  // namespace yynet
