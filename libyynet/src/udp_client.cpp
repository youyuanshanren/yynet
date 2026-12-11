/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   源码文件：udp_client.cpp
 * @file    udp_client.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/udp_client.h"

#include <cerrno>
#include <cstring>

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

UdpClient::UdpClient( EventLoopBase* loop )
    : loop_( loop )
{
}

UdpClient::~UdpClient()
{
    stop();
}

bool UdpClient::bind( const SocketAddress& local )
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

bool UdpClient::bind( const std::string& ip, int port )
{
    return bind( SocketAddress( ip, port ) );
}

bool UdpClient::connect( const SocketAddress& peer )
{
    if ( !sock_.isValid() )
    {
        sock_ = Socket( peer.isIpv6() ? AF_INET6 : AF_INET, SOCK_DGRAM, 0 );
        if ( !sock_.isValid() )
        {
            return false;
        }
        sock_.setNonBlocking();

        PollHandler h;
        h.fd     = sock_.fd();
        h.events = PollEvent::kRead;
        h.onRead = [ this ]() { this->handleRead(); };
        loop_->addHandler( h );
        running_ = true;
    }

    if ( ::connect( sock_.fd(), peer.addr(), peer.addrLen() ) != 0 )
    {
        return false;
    }

    peer_      = peer;
    connected_ = true;
    return true;
}

void UdpClient::stop()
{
    if ( !running_ )
    {
        return;
    }
    running_ = false;
    loop_->removeHandler( sock_.fd() );
    sock_.close();
    connected_ = false;
}

void UdpClient::handleRead()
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

bool UdpClient::send( const void* data, size_t len )
{
    if ( !connected_ )
    {
        return false;
    }
    ssize_t n = ::send( sock_.fd(),
                        reinterpret_cast<const char*>( data ),
                        static_cast<int>( len ),
                        0 );
    return n == static_cast<ssize_t>( len );
}

bool UdpClient::send( const std::string& s )
{
    return send( s.data(), s.size() );
}

bool UdpClient::sendTo( const void* data,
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

bool UdpClient::sendTo( const std::string& s, const SocketAddress& peer )
{
    return sendTo( s.data(), s.size(), peer );
}

bool UdpClient::setMulticastLoopback( bool enable )
{
    uint8_t v = enable ? 1 : 0;
    return sock_.setOption( IPPROTO_IP, IP_MULTICAST_LOOP, &v, sizeof( v ) );
}

bool UdpClient::setMulticastTTL( int ttl )
{
    return sock_.setOption( IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof( ttl ) );
}

}  // namespace yynet
