/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   源码文件：udp_broadcast.cpp
 * @file    udp_broadcast.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/udp_broadcast.h"

#include <cerrno>
#include <cstring>

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

namespace yynet {

UdpBroadcast::UdpBroadcast( Socket::FdType fd )
    : fd_( fd )
{
}

UdpBroadcast::UdpBroadcast( const Socket& sock )
    : fd_( sock.fd() )
{
}

bool UdpBroadcast::enable()
{
    int v = 1;
    if ( ::setsockopt( fd_,
                       SOL_SOCKET,
                       SO_BROADCAST,
                       reinterpret_cast<const char*>( &v ),
                       sizeof( v ) )
         < 0 )
    {
        return false;
    }
    enabled_ = true;
    return true;
}

bool UdpBroadcast::send( const void* data,
                         size_t len,
                         const std::string& broadcastAddr,
                         int port )
{
    if ( !enabled_ )
    {
        enable();
    }
    sockaddr_in sa {};
    sa.sin_family = AF_INET;
    sa.sin_port   = htons( static_cast<uint16_t>( port ) );
    inet_pton( AF_INET, broadcastAddr.c_str(), &sa.sin_addr );

    ssize_t n = ::sendto( fd_,
                          reinterpret_cast<const char*>( data ),
                          static_cast<int>( len ),
                          0,
                          reinterpret_cast<sockaddr*>( &sa ),
                          sizeof( sa ) );
    return n == static_cast<ssize_t>( len );
}

bool UdpBroadcast::send( const std::string& s, const std::string& ba, int port )
{
    return send( s.data(), s.size(), ba, port );
}

bool UdpBroadcast::sendAll( const void* data, size_t len, int port )
{
    return send( data, len, "255.255.255.255", port );
}

bool UdpBroadcast::sendAll( const std::string& s, int port )
{
    return send( s.data(), s.size(), "255.255.255.255", port );
}

}  // namespace yynet
