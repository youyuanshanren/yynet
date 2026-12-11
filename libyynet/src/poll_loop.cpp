/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   PollLoop 实现：POSIX 走 poll(2)，Windows 走 WSAPoll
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
#include <map>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <vector>

#include "yynet/compat.h"
#include "yynet/socket.h"

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace yynet {

namespace {

#if defined( _WIN32 )
using PollFd = WSAPOLLFD;
#else
using PollFd = pollfd;
#endif

/************************************************************************
 * @brief   建立一对可互相通信的唤醒通道
 * @param   r 读端
 * @param   w 写端
 * @return  true 表示创建成功
 * **********************************************************************
 * @remarks
 * POSIX：pipe(2)。
 * Windows：pipe 不存在，改用一对已连接的 loopback TCP socket。
 ************************************************************************/
bool createWakeupPair( Socket::FdType& r, Socket::FdType& w )
{
#if defined( _WIN32 )
    Socket listener( AF_INET, SOCK_STREAM, IPPROTO_TCP );
    if ( !listener.isValid() )
    {
        return false;
    }
    if ( !listener.bind( SocketAddress( "127.0.0.1", 0 ) ) )
    {
        return false;
    }
    if ( !listener.listen( 1 ) )
    {
        return false;
    }

    // 取回实际绑定的端口
    sockaddr_storage ss {};
    int ssLen = static_cast<int>( sizeof( ss ) );
    if ( ::getsockname( listener.fd(),
                        reinterpret_cast<sockaddr*>( &ss ),
                        &ssLen )
         != 0 )
    {
        return false;
    }

    Socket client( AF_INET, SOCK_STREAM, IPPROTO_TCP );
    if ( !client.isValid() )
    {
        return false;
    }
    if ( ::connect( client.fd(),
                   reinterpret_cast<const sockaddr*>( &ss ),
                   ssLen )
         != 0 )
    {
        return false;
    }

    Socket::FdType server = listener.accept();
    if ( server == Socket::kInvalidFd )
    {
        return false;
    }

    // 读端设为非阻塞，drain 时不会被写端的多次写入卡住
    u_long nb = 1;
    ::ioctlsocket( server, FIONBIO, &nb );

    r = server;
    w = client.release();
    return true;
#else
    int pipefd[ 2 ];
    if ( ::pipe( pipefd ) != 0 )
    {
        return false;
    }
    int flags = ::fcntl( pipefd[ 0 ], F_GETFL, 0 );
    ::fcntl( pipefd[ 0 ], F_SETFL, flags | O_NONBLOCK );
    flags = ::fcntl( pipefd[ 1 ], F_GETFL, 0 );
    ::fcntl( pipefd[ 1 ], F_SETFL, flags | O_NONBLOCK );
    r = pipefd[ 0 ];
    w = pipefd[ 1 ];
    return true;
#endif
}

/************************************************************************
 * @brief   关闭唤醒通道的一端
 ************************************************************************/
void closeWakeupFd( Socket::FdType& fd )
{
    if ( fd == Socket::kInvalidFd )
    {
        return;
    }
#if defined( _WIN32 )
    ::closesocket( fd );
#else
    ::close( fd );
#endif
    fd = Socket::kInvalidFd;
}

/************************************************************************
 * @brief   唤醒通道写入一个字节
 ************************************************************************/
void writeWakeup( Socket::FdType fd )
{
    if ( fd == Socket::kInvalidFd )
    {
        return;
    }
    char c = 1;
#if defined( _WIN32 )
    ::send( fd, &c, 1, 0 );
#else
    ssize_t ignored = ::write( fd, &c, 1 );
    (void)ignored;
#endif
}

/************************************************************************
 * @brief   排空唤醒通道中的所有数据
 ************************************************************************/
void drainWakeup( Socket::FdType fd )
{
    if ( fd == Socket::kInvalidFd )
    {
        return;
    }
    char buf[ 64 ];
    while ( true )
    {
#if defined( _WIN32 )
        int n = ::recv( fd, buf, static_cast<int>( sizeof( buf ) ), 0 );
#else
        ssize_t n = ::read( fd, buf, sizeof( buf ) );
#endif
        if ( n <= 0 )
        {
            break;
        }
    }
}

/************************************************************************
 * @brief   把 yynet 事件掩码翻译成 poll 事件掩码
 ************************************************************************/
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

/************************************************************************
 * @brief   把 poll 事件掩码翻译回 yynet 事件掩码
 ************************************************************************/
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
        PollHandler handler;  // Add 时有效
        Socket::FdType fd;
        uint32_t events;
    };

    std::queue<Op> pendingOps;
};

// ---- PollLoop ----

PollLoop::PollLoop()
    : impl_( std::make_unique<Impl>() )
{
}

PollLoop::~PollLoop()
{
    stop();
    closeWakeupFd( wakeupR_ );
    closeWakeupFd( wakeupW_ );
}

bool PollLoop::init()
{
    if ( wakeupR_ != Socket::kInvalidFd && wakeupW_ != Socket::kInvalidFd )
    {
        return true;
    }
    return createWakeupPair( wakeupR_, wakeupW_ );
}

void PollLoop::run()
{
    if ( wakeupR_ == Socket::kInvalidFd && !init() )
    {
        return;
    }

    running_.store( true );

    std::vector<PollFd> pollfds;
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

        // 先挂 wakeup 通道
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

#if defined( _WIN32 )
        int n = ::WSAPoll( pollfds.data(),
                           static_cast<ULONG>( pollfds.size() ),
                           timeoutMs );
#else
        int n = ::poll( pollfds.data(),
                        static_cast<nfds_t>( pollfds.size() ),
                        timeoutMs );
#endif
        if ( n < 0 )
        {
#if defined( _WIN32 )
            int err = WSAGetLastError();
            if ( err != WSAEINTR && err != WSAEINPROGRESS )
            {
                continue;
            }
#else
            if ( errno != EINTR )
            {
                continue;
            }
#endif
        }

        if ( n == 0 )
        {
            // 纯超时，只处理定时器
            goto handle_timers;
        }

        // 1. 处理 wakeup 通道（drain）
        for ( auto& p : pollfds )
        {
            if ( p.fd == wakeupR_ && ( p.revents & POLLIN ) )
            {
                drainWakeup( wakeupR_ );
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
    writeWakeup( wakeupW_ );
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
