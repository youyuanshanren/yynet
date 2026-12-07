/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   源码文件：udp_multicast.cpp
 * @file    udp_multicast.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/udp_multicast.h"

#include <cerrno>
#include <cstring>
#include <stdexcept>

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <netinet/in.h>
#endif

namespace yynet {

UdpMulticast::UdpMulticast( Socket::FdType fd )
    : fd_( fd )
{
}

UdpMulticast::UdpMulticast( const Socket& sock )
    : fd_( sock.fd() )
{
}

bool UdpMulticast::joinGroup( const std::string& groupAddr,
                              const std::string& localIf )
{
    struct ip_mreq mreq {};
    if ( inet_pton( AF_INET, groupAddr.c_str(), &mreq.imr_multiaddr ) != 1 )
    {
        return false;
    }

    if ( localIf.empty() )
    {
        mreq.imr_interface.s_addr = htonl( INADDR_ANY );
    }
    else
    {
        if ( inet_pton( AF_INET, localIf.c_str(), &mreq.imr_interface ) != 1 )
        {
            return false;
        }
    }

    if ( ::setsockopt( fd_,
                       IPPROTO_IP,
                       IP_ADD_MEMBERSHIP,
                       reinterpret_cast<const char*>( &mreq ),
                       sizeof( mreq ) )
         < 0 )
    {
        return false;
    }

    joined_.push_back( { groupAddr, localIf } );
    return true;
}

bool UdpMulticast::leaveGroup( const std::string& groupAddr,
                               const std::string& localIf )
{
    struct ip_mreq mreq {};
    if ( inet_pton( AF_INET, groupAddr.c_str(), &mreq.imr_multiaddr ) != 1 )
    {
        return false;
    }

    if ( localIf.empty() )
    {
        mreq.imr_interface.s_addr = htonl( INADDR_ANY );
    }
    else
    {
        inet_pton( AF_INET, localIf.c_str(), &mreq.imr_interface );
    }

    int r = ::setsockopt( fd_,
                          IPPROTO_IP,
                          IP_DROP_MEMBERSHIP,
                          reinterpret_cast<const char*>( &mreq ),
                          sizeof( mreq ) );
    if ( r < 0 )
    {
        return false;
    }

    for ( auto it = joined_.begin(); it != joined_.end(); ++it )
    {
        if ( it->group == groupAddr && it->localIf == localIf )
        {
            joined_.erase( it );
            break;
        }
    }
    return true;
}

bool UdpMulticast::setLoopback( bool enable )
{
    uint8_t v = enable ? 1 : 0;
    return ::setsockopt( fd_,
                         IPPROTO_IP,
                         IP_MULTICAST_LOOP,
                         reinterpret_cast<const char*>( &v ),
                         sizeof( v ) )
           == 0;
}

bool UdpMulticast::setTTL( int ttl )
{
    return ::setsockopt( fd_,
                         IPPROTO_IP,
                         IP_MULTICAST_TTL,
                         reinterpret_cast<const char*>( &ttl ),
                         sizeof( ttl ) )
           == 0;
}

}  // namespace yynet
