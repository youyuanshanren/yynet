/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   计算超时（最近定时器）
 * @file    poll_loop.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/poll_loop.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <queue>
#include <thread>
#include <unistd.h>

namespace yynet {

// ---- Impl ----
struct PollLoop::Impl
{
    struct TimerEntry
    {
        TimerId id;
        int64_t deadlineMs;
        std::function<void()> cb;
        bool cancelled { false };
    };

    struct TimerCmp
    {
        bool operator()( const TimerEntry* a, const TimerEntry* b ) const
        {
            return a->deadlineMs > b->deadlineMs;
        }
    };

    std::mutex mtx;
    std::unordered_map<Socket::FdType, PollHandler> handlers;

    std::map<TimerId, std::unique_ptr<TimerEntry>> timerMap;
    std::priority_queue<TimerEntry*, std::vector<TimerEntry*>, TimerCmp>
        timerHeap;
    TimerId nextTimerId { 1 };

    struct Op
    {
        enum Type
        {
            Add,
            Update,
            Remove
        };

        Type type;
        PollHandler handler;
        Socket::FdType fd;
        uint32_t events;
    };

    std::queue<Op> pendingOps;
};

PollLoop::PollLoop()
    : impl_( std::make_unique<Impl>() )
{
}

PollLoop::~PollLoop()
{
    stop();
    if ( wakeupR_ >= 0 )
    {
        ::close( wakeupR_ );
        wakeupR_ = -1;
    }
    if ( wakeupW_ >= 0 )
    {
        ::close( wakeupW_ );
        wakeupW_ = -1;
    }
}

namespace {

short toPollEvents( uint32_t e )
{
    short r = 0;
    if ( e & PollEvent::kRead )
    {
        r |= POLLIN;
    }
    if ( e & PollEvent::kWrite )
    {
        r |= POLLOUT;
    }
    if ( e & PollEvent::kClosed )
    {
        r |= POLLHUP;  // 由 revents 区分
    }
    return r;
}

uint32_t fromPollRevents( short e )
{
    uint32_t r = 0;
    if ( e & POLLIN )
    {
        r |= PollEvent::kRead;
    }
    if ( e & POLLOUT )
    {
        r |= PollEvent::kWrite;
    }
    if ( e & POLLERR )
    {
        r |= PollEvent::kError;
    }
    if ( e & POLLHUP )
    {
        r |= PollEvent::kClosed;
    }
    if ( e & POLLNVAL )
    {
        r |= PollEvent::kError;
    }
    return r;
}

}  // namespace

bool PollLoop::init()
{
    int pipefd[ 2 ];
    if ( ::pipe( pipefd ) != 0 )
    {
        return false;
    }
    wakeupR_ = pipefd[ 0 ];
    wakeupW_ = pipefd[ 1 ];

    int flags = ::fcntl( wakeupR_, F_GETFL, 0 );
    ::fcntl( wakeupR_, F_SETFL, flags | O_NONBLOCK );
    flags = ::fcntl( wakeupW_, F_GETFL, 0 );
    ::fcntl( wakeupW_, F_SETFL, flags | O_NONBLOCK );
    return true;
}

void PollLoop::run()
{
    if ( wakeupR_ < 0 && !init() )
    {
        return;
    }

    running_.store( true );

    std::vector<pollfd> pollfds;
    std::vector<Socket::FdType> fdsSorted;
    pollfds.reserve( 64 );

    while ( running_.load() )
    {
        // 计算超时（最近定时器）
        int timeoutMs = -1;
        {
            std::lock_guard<std::mutex> lk( impl_->mtx );
            if ( !impl_->timerHeap.empty() )
            {
                auto* top = impl_->timerHeap.top();
                int64_t now =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch() )
                        .count();
                timeoutMs = static_cast<int>(
                    std::max<int64_t>( 1, top->deadlineMs - now ) );
            }
        }

        // 每次 poll 前 rebuild pollfd 数组（poll 不保存 fd 集）
        pollfds.clear();

        // 先挂 wakeup pipe
        pollfds.push_back( { wakeupR_, POLLIN, 0 } );

        // snapshot handlers
        {
            std::lock_guard<std::mutex> lk( impl_->mtx );
            for ( auto& kv : impl_->handlers )
            {
                pollfds.push_back(
                    { kv.first, toPollEvents( kv.second.events ), 0 } );
            }
        }

        int n = ::poll(
            pollfds.data(), static_cast<nfds_t>( pollfds.size() ), timeoutMs );
        if ( n < 0 && errno != EINTR )
        {
            continue;
        }

        if ( n == 0 )
        {
            // 纯超时，只处理定时器
            goto handle_timers;
        }

        // 1. 处理 wakeup pipe（drain）
        for ( auto& p : pollfds )
        {
            if ( p.fd == wakeupR_ && ( p.revents & POLLIN ) )
            {
                char buf[ 64 ];
                while ( ::read( wakeupR_, buf, sizeof( buf ) ) > 0 )
                {
                }
                break;
            }
        }

        // 2. 处理挂起的 add/update/remove
        {
            std::lock_guard<std::mutex> lk( impl_->mtx );
            while ( !impl_->pendingOps.empty() )
            {
                auto op = std::move( impl_->pendingOps.front() );
                impl_->pendingOps.pop();
                if ( op.type == Impl::Op::Add )
                {
                    impl_->handlers[ op.fd ] = std::move( op.handler );
                }
                else if ( op.type == Impl::Op::Update )
                {
                    auto it = impl_->handlers.find( op.fd );
                    if ( it != impl_->handlers.end() )
                    {
                        it->second.events = op.events;
                    }
                }
                else if ( op.type == Impl::Op::Remove )
                {
                    impl_->handlers.erase( op.fd );
                }
            }
        }

        // 3. 处理就绪事件（只扫描有 revents 的 fd）
        for ( auto& p : pollfds )
        {
            if ( p.fd == wakeupR_ )
            {
                continue;
            }
            if ( p.revents == 0 )
            {
                continue;
            }

            PollHandler h;
            {
                std::lock_guard<std::mutex> lk( impl_->mtx );
                auto it = impl_->handlers.find( p.fd );
                if ( it == impl_->handlers.end() )
                {
                    continue;
                }
                h = it->second;
            }

            uint32_t ev = fromPollRevents( p.revents );

            if ( ev & PollEvent::kError && h.onError )
            {
                h.onError();
            }
            if ( ev & PollEvent::kClosed && h.onClose )
            {
                h.onClose();
            }
            if ( ev & PollEvent::kRead && h.onRead )
            {
                h.onRead();
            }
            if ( ev & PollEvent::kWrite && h.onWrite )
            {
                h.onWrite();
            }
        }

    handle_timers:
        // 4. 定时器
        int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch() )
                          .count();
        while ( true )
        {
            std::function<void()> cb;
            {
                std::lock_guard<std::mutex> lk( impl_->mtx );
                if ( impl_->timerHeap.empty() )
                {
                    break;
                }
                auto* top = impl_->timerHeap.top();
                if ( top->deadlineMs > now )
                {
                    break;
                }
                impl_->timerHeap.pop();
                impl_->timerMap.erase( top->id );
                if ( top->cancelled )
                {
                    continue;  // 已取消，不执行
                }
                cb = std::move( top->cb );
            }
            if ( cb )
            {
                cb();
            }
        }
    }
}

void PollLoop::stop()
{
    running_.store( false );
    wakeup();
}

bool PollLoop::addHandler( const PollHandler& h )
{
    if ( h.fd == Socket::kInvalidFd )
    {
        return false;
    }
    {
        std::lock_guard<std::mutex> lk( impl_->mtx );
        impl_->pendingOps.push( { Impl::Op::Add, h, h.fd, h.events } );
    }
    wakeup();
    return true;
}

bool PollLoop::updateHandler( Socket::FdType fd, uint32_t events )
{
    if ( fd == Socket::kInvalidFd )
    {
        return false;
    }
    PollHandler h;
    h.fd     = fd;
    h.events = events;
    {
        std::lock_guard<std::mutex> lk( impl_->mtx );
        impl_->pendingOps.push( { Impl::Op::Update, h, fd, events } );
    }
    wakeup();
    return true;
}

bool PollLoop::removeHandler( Socket::FdType fd )
{
    if ( fd == Socket::kInvalidFd )
    {
        return false;
    }
    PollHandler h;
    h.fd = fd;
    {
        std::lock_guard<std::mutex> lk( impl_->mtx );
        impl_->pendingOps.push( { Impl::Op::Remove, h, fd, 0 } );
    }
    wakeup();
    return true;
}

void PollLoop::wakeup()
{
    if ( wakeupW_ >= 0 )
    {
        char c = 1;
        ::write( wakeupW_, &c, 1 );
    }
}

PollLoop::TimerId PollLoop::addTimer( int64_t delayMs,
                                      std::function<void()> cb )
{
    std::lock_guard<std::mutex> lk( impl_->mtx );
    auto entry = std::make_unique<Impl::TimerEntry>();
    entry->id  = impl_->nextTimerId++;
    entry->deadlineMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch() )
            .count()
        + delayMs;
    entry->cb                    = std::move( cb );
    auto* p                      = entry.get();
    impl_->timerMap[ entry->id ] = std::move( entry );
    impl_->timerHeap.push( p );
    wakeup();  // 让 poll 重新计算超时
    return p->id;
}

bool PollLoop::cancelTimer( TimerId id )
{
    std::lock_guard<std::mutex> lk( impl_->mtx );
    auto it = impl_->timerMap.find( id );
    if ( it == impl_->timerMap.end() )
    {
        return false;
    }
    // 只打标记，等堆里弹出时再释放，避免堆里留悬空指针
    it->second->cancelled = true;
    it->second->cb        = nullptr;
    return true;
}

}  // namespace yynet
