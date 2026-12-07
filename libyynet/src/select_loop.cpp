/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   先检查 wakeup（被外部 wakeup() 或 add/update/remove 触发）
 * @file    select_loop.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/select_loop.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <list>
#include <thread>

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/select.h>
#include <unistd.h>
#endif

namespace yynet {

SelectLoop::SelectLoop() = default;

SelectLoop::~SelectLoop()
{
    stop();
}

void SelectLoop::run()
{
    running_.store( true );

    fd_set readfds, writefds;

    while ( running_.load() )
    {
        FD_ZERO( &readfds );
        FD_ZERO( &writefds );

        int maxFd = -1;
        std::vector<PollHandler> snapshot;
        {
            std::lock_guard<std::mutex> lk( mtx_ );
            snapshot.reserve( handlers_.size() );
            for ( auto& kv : handlers_ )
            {
                snapshot.push_back( kv.second );
            }
        }

        for ( auto& h : snapshot )
        {
#if defined( _WIN32 )
            if ( static_cast<int>( h.fd ) >= FD_SETSIZE )
            {
                continue;
            }
#else
            if ( static_cast<int>( h.fd ) > maxFd )
            {
                maxFd = static_cast<int>( h.fd );
            }
#endif
            if ( h.events & PollEvent::kRead )
            {
                FD_SET( h.fd, &readfds );
            }
            if ( h.events & PollEvent::kWrite )
            {
                FD_SET( h.fd, &writefds );
            }
        }

        timeval tv { 0, 50 * 1000 };  // 50ms 超时，让 wakeup 有机会处理
#if defined( _WIN32 )
        int n = ::select( 0, &readfds, &writefds, nullptr, &tv );
#else
        int n = ::select( maxFd + 1, &readfds, &writefds, nullptr, &tv );
#endif

        if ( n < 0 && errno != EINTR )
        {
            continue;
        }

        // 先检查 wakeup（被外部 wakeup() 或 add/update/remove 触发）
        if ( wakeup_.exchange( false ) )
        {
            continue;
        }

        for ( auto& h : snapshot )
        {
            bool gotRead  = FD_ISSET( h.fd, &readfds );
            bool gotWrite = FD_ISSET( h.fd, &writefds );

            if ( gotRead && h.onRead )
            {
                h.onRead();
            }
            if ( gotWrite && h.onWrite )
            {
                h.onWrite();
            }
            // 错误通过 onRead/onWrite 里 read/write 返回 0/-1 检测
        }
    }
}

void SelectLoop::stop()
{
    running_.store( false );
    wakeup_.store( true );
}

bool SelectLoop::addHandler( const PollHandler& h )
{
    std::lock_guard<std::mutex> lk( mtx_ );
    handlers_[ h.fd ] = h;
    wakeup_.store( true );
    return true;
}

bool SelectLoop::updateHandler( Socket::FdType fd, uint32_t events )
{
    std::lock_guard<std::mutex> lk( mtx_ );
    auto it = handlers_.find( fd );
    if ( it != handlers_.end() )
    {
        it->second.events = events;
        wakeup_.store( true );
        return true;
    }
    return false;
}

bool SelectLoop::removeHandler( Socket::FdType fd )
{
    std::lock_guard<std::mutex> lk( mtx_ );
    handlers_.erase( fd );
    wakeup_.store( true );
    return true;
}

void SelectLoop::wakeup()
{
    wakeup_.store( true );
}

}  // namespace yynet
