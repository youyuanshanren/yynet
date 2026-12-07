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
 ************************************************************************/

#include "yynet/heartbeat.h"

#include <chrono>
#include <thread>

namespace yynet {

Heartbeat::Heartbeat( int64_t timeoutMs,
                      TimeoutCallback cb,
                      int64_t checkIntervalMs )
    : timeoutMs_( timeoutMs )
    , checkIntervalMs_( checkIntervalMs )
    , timeoutCb_( std::move( cb ) )
{
}

Heartbeat::~Heartbeat()
{
    stop();
}

void Heartbeat::start()
{
    if ( running_.exchange( true ) )
    {
        return;  // 已经在跑
    }

    lastResetMs_.store(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch() )
            .count() );

    thread_ = std::thread( [ this ]() { this->runLoop_(); } );
}

void Heartbeat::stop()
{
    if ( !running_.exchange( false ) )
    {
        return;
    }
    if ( thread_.joinable() )
    {
        thread_.join();
    }
}

void Heartbeat::reset()
{
    lastResetMs_.store(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch() )
            .count() );
}

void Heartbeat::runLoop_()
{
    while ( running_.load() )
    {
        std::this_thread::sleep_for(
            std::chrono::milliseconds( checkIntervalMs_ ) );
        if ( !running_.load() )
        {
            break;
        }

        int64_t now  = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now().time_since_epoch() )
                           .count();
        int64_t last = lastResetMs_.load();
        if ( now - last > timeoutMs_ )
        {
            if ( timeoutCb_ )
            {
                timeoutCb_();
            }
            // 超时后把 lastResetMs_ 挪到 now，防止连续触发
            lastResetMs_.store( now );
        }
    }
}

}  // namespace yynet
