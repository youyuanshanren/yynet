/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   定时器：priority_queue 取最近到期，map 存 id -> entry 便于取消
 * @file    epoll_loop.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/epoll_loop.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined( __linux__ )
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#elif defined( _WIN32 )
#include <winsock2.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace yynet {

// ---- Impl ----
struct EpollLoop::Impl
{
    struct TimerEntry
    {
        TimerId id;
        int64_t deadlineMs;  // steady_clock 毫秒
        std::function<void()> cb;
        bool cancelled { false };
    };

    struct TimerCmp
    {
        bool operator()( const TimerEntry* a, const TimerEntry* b ) const
        {
            return a->deadlineMs > b->deadlineMs;  // 小顶堆
        }
    };

    std::mutex mtx;
    std::unordered_map<Socket::FdType, PollHandler> handlers;

    // 定时器：priority_queue 取最近到期，map 存 id -> entry 便于取消
    std::map<TimerId, std::unique_ptr<TimerEntry>> timerMap;
    std::priority_queue<TimerEntry*, std::vector<TimerEntry*>, TimerCmp>
        timerHeap;
    TimerId nextTimerId { 1 };

    // 跨线程队列：add/update/remove 请求
    struct Op
    {
        enum Type
        {
            Add,
            Update,
            Remove
        };

        Type type;
        PollHandler handler;  // Add 时有效
        Socket::FdType fd;
        uint32_t events;
    };

    std::queue<Op> pendingOps;
};

// ---- EpollLoop ----

EpollLoop::EpollLoop()
    : impl_( std::make_unique<Impl>() )
{
}

EpollLoop::~EpollLoop()
{
    stop();
#if defined( __linux__ )
    if ( epollFd_ >= 0 )
    {
        ::close( epollFd_ );
        epollFd_ = -1;
    }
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
#endif
}

namespace {

#if defined( __linux__ )
uint32_t toEpollEvents( uint32_t e )
{
    uint32_t r = 0;
    if ( e & PollEvent::kRead )
    {
        r |= EPOLLIN;
    }
    if ( e & PollEvent::kWrite )
    {
        r |= EPOLLOUT;
    }
    if ( e & PollEvent::kClosed )
    {
        r |= EPOLLRDHUP;
    }
    return r;
}

uint32_t fromEpollEvents( uint32_t e )
{
    uint32_t r = 0;
    if ( e & EPOLLIN )
    {
        r |= PollEvent::kRead;
    }
    if ( e & EPOLLOUT )
    {
        r |= PollEvent::kWrite;
    }
    if ( e & ( EPOLLRDHUP | EPOLLHUP ) )
    {
        r |= PollEvent::kClosed;
    }
    if ( e & EPOLLERR )
    {
        r |= PollEvent::kError;
    }
    return r;
}
#endif

}  // namespace

bool EpollLoop::init()
{
#if defined( __linux__ )
    epollFd_ = ::epoll_create1( 0 );
    if ( epollFd_ < 0 )
    {
        epollFd_ = ::epoll_create( 1024 );  // 老内核兜底
        if ( epollFd_ < 0 )
        {
            return false;
        }
    }

    // 唤醒：eventfd 优先，退化 pipe
    wakeupR_ = ::eventfd( 0, 0 );
    if ( wakeupR_ < 0 )
    {
        int pipefd[ 2 ];
        if ( ::pipe( pipefd ) != 0 )
        {
            return false;
        }
        wakeupR_ = pipefd[ 0 ];
        wakeupW_ = pipefd[ 1 ];
    }
    int flags = ::fcntl( wakeupR_, F_GETFL, 0 );
    ::fcntl( wakeupR_, F_SETFL, flags | O_NONBLOCK );

    epoll_event ev {};
    ev.events  = EPOLLIN;
    ev.data.fd = wakeupR_;
    if ( ::epoll_ctl( epollFd_, EPOLL_CTL_ADD, wakeupR_, &ev ) < 0 )
    {
        return false;
    }

    return true;
#else
    // 非 Linux：不支持 epoll，交由调用方改用 PollLoop / SelectLoop
    return false;
#endif
}

void EpollLoop::run()
{
#if defined( __linux__ )
    if ( epollFd_ < 0 && !init() )
    {
        return;
    }

    running_.store( true );

    std::vector<epoll_event> events( 128 );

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

        int n = ::epoll_wait( epollFd_,
                              events.data(),
                              static_cast<int>( events.size() ),
                              timeoutMs );
        if ( n < 0 && errno != EINTR )
        {
            continue;
        }

        // 1. 处理唤醒管道（drain 掉所有字节）
        for ( int i = 0; i < n; ++i )
        {
            if ( events[ i ].data.fd == wakeupR_ )
            {
                char buf[ 64 ];
                while ( true )
                {
                    ssize_t r = ::read( wakeupR_, buf, sizeof( buf ) );
                    if ( r <= 0 )
                    {
                        break;
                    }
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

                epoll_event ev {};
                ev.events  = toEpollEvents( op.events );
                ev.data.fd = op.fd;

                if ( op.type == Impl::Op::Add )
                {
                    impl_->handlers[ op.fd ] = std::move( op.handler );
                    ::epoll_ctl( epollFd_, EPOLL_CTL_ADD, op.fd, &ev );
                }
                else if ( op.type == Impl::Op::Update )
                {
                    auto it = impl_->handlers.find( op.fd );
                    if ( it != impl_->handlers.end() )
                    {
                        it->second.events = op.events;
                        ::epoll_ctl( epollFd_, EPOLL_CTL_MOD, op.fd, &ev );
                    }
                }
                else if ( op.type == Impl::Op::Remove )
                {
                    impl_->handlers.erase( op.fd );
                    ::epoll_ctl( epollFd_, EPOLL_CTL_DEL, op.fd, nullptr );
                }
            }
        }

        // 3. 处理就绪事件
        for ( int i = 0; i < n; ++i )
        {
            int fd = events[ i ].data.fd;
            if ( fd == wakeupR_ )
            {
                continue;
            }

            PollHandler h;
            {
                std::lock_guard<std::mutex> lk( impl_->mtx );
                auto it = impl_->handlers.find( fd );
                if ( it == impl_->handlers.end() )
                {
                    continue;
                }
                h = it->second;
            }

            uint32_t ev = fromEpollEvents( events[ i ].events );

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

        // 4. 处理定时器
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
                // 注意：top 指向 timerMap 里的 TimerEntry，erase 会把它销毁，
                // 所以必须先把要用的字段取出来，再 erase。
                bool cancelled = top->cancelled;
                cb            = std::move( top->cb );
                impl_->timerHeap.pop();
                impl_->timerMap.erase( top->id );
                if ( cancelled )
                {
                    continue;  // 已取消，不执行
                }
            }
            if ( cb )
            {
                cb();
            }
        }
    }
#else
    // 非 Linux 不使用 EpollLoop（init() 已返回 false）
    (void)0;
#endif
}

void EpollLoop::stop()
{
    running_.store( false );
    wakeup();
}

bool EpollLoop::addHandler( const PollHandler& h )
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

bool EpollLoop::updateHandler( Socket::FdType fd, uint32_t events )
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

bool EpollLoop::removeHandler( Socket::FdType fd )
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

void EpollLoop::wakeup()
{
#if defined( __linux__ )
    if ( wakeupW_ >= 0 )
    {
        uint64_t v = 1;
        ::write( wakeupW_, &v, sizeof( v ) );
    }
    else if ( wakeupR_ >= 0 )
    {
        uint64_t v = 1;
        ::write( wakeupR_, &v, sizeof( v ) );
    }
#endif
}

EpollLoop::TimerId EpollLoop::addTimer( int64_t delayMs,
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
    wakeup();  // 让 epoll_wait 重新计算超时
    return p->id;
}

bool EpollLoop::cancelTimer( TimerId id )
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
