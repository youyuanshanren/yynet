/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   源码文件：udp_server.cpp
 * @file    udp_server.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/udp_server.h"

#include <cerrno>
#include <cstring>

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

UdpServer::UdpServer( EventLoopBase* loop )
    : loop_( loop )
{
}

UdpServer::~UdpServer()
{
    stop();
}

bool UdpServer::bind( const SocketAddress& local )
{
    sock_ = Socket( local.isIpv6() ? AF_INET6 : AF_INET, SOCK_DGRAM, 0 );
    if ( !sock_.isValid() )
    {
        return false;
    }
    sock_.setNonBlocking();
    sock_.setReuseAddr();
    if ( !sock_.bind( local ) )
    {
        return false;
    }
    local_ = local;

    PollHandler h;
    h.fd     = sock_.fd();
    h.events = PollEvent::kRead;
    h.onRead = [ this ]() { this->handleRead(); };
    loop_->addHandler( h );
    running_ = true;
    return true;
}

bool UdpServer::bind( int port )
{
    return bind( SocketAddress( "0.0.0.0", port ) );
}

bool UdpServer::bind( const std::string& ip, int port )
{
    return bind( SocketAddress( ip, port ) );
}

void UdpServer::stop()
{
    if ( !running_ )
    {
        return;
    }
    running_ = false;
    loop_->removeHandler( sock_.fd() );
    sock_.close();
}

void UdpServer::handleRead()
{
    char buf[ 65536 ];
    while ( true )
    {
        sockaddr_storage from {};
        socklen_t fromLen = sizeof( from );
        ssize_t n         = ::recvfrom( sock_.fd(),
                                        buf,
                                        sizeof( buf ),
                                        0,
                                        reinterpret_cast<sockaddr*>( &from ),
                                        &fromLen );
        if ( n < 0 )
        {
            if ( Socket::isWouldBlock( Socket::lastError() ) )
            {
                break;
            }
            continue;
        }
        if ( n == 0 )
        {
            continue;
        }

        SocketAddress peer( reinterpret_cast<sockaddr*>( &from ), fromLen );
        if ( recvCb_ )
        {
            recvCb_( buf, static_cast<size_t>( n ), peer );
        }
    }
}

bool UdpServer::sendTo( const void* data,
                        size_t len,
                        const SocketAddress& peer )
{
    ssize_t n = ::sendto( sock_.fd(),
                          reinterpret_cast<const char*>( data ),
                          static_cast<int>( len ),
                          0,
                          peer.addr(),
                          peer.addrLen() );
    return n == static_cast<ssize_t>( len );
}

bool UdpServer::sendTo( const std::string& s, const SocketAddress& peer )
{
    return sendTo( s.data(), s.size(), peer );
}

}  // namespace yynet
