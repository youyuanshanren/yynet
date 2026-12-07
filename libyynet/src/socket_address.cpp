/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   IPv6 检测：含 ':' 或 ip6 地址形式
 * @file    socket_address.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/socket_address.h"

#include <cstring>
#include <sstream>
#include <stdexcept>

#if defined( _WIN32 )
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/un.h>
#endif

namespace yynet {

SocketAddress::SocketAddress()
{
    std::memset( &raw_, 0, sizeof( raw_ ) );
}

SocketAddress::SocketAddress( const std::string& ip, int port )
    : SocketAddress( ip.c_str(), port )
{
}

SocketAddress::SocketAddress( const char* ip, int port )
{
    std::memset( &raw_, 0, sizeof( raw_ ) );

    // IPv6 检测：含 ':' 或 ip6 地址形式
    if ( std::strchr( ip, ':' ) != nullptr )
    {
        auto* v6        = reinterpret_cast<sockaddr_in6*>( &raw_ );
        v6->sin6_family = AF_INET6;
        v6->sin6_port   = htons( static_cast<uint16_t>( port ) );
        if ( inet_pton( AF_INET6, ip, &v6->sin6_addr ) != 1 )
        {
            std::memset( &raw_, 0, sizeof( raw_ ) );
            return;
        }
        len_ = sizeof( sockaddr_in6 );
        return;
    }

    // 默认 IPv4
    auto* v4       = reinterpret_cast<sockaddr_in*>( &raw_ );
    v4->sin_family = AF_INET;
    v4->sin_port   = htons( static_cast<uint16_t>( port ) );

    if ( ip == nullptr || ip[ 0 ] == '\0' || std::strcmp( ip, "0.0.0.0" ) == 0 )
    {
        v4->sin_addr.s_addr = htonl( INADDR_ANY );
    }
    else
    {
        if ( inet_pton( AF_INET, ip, &v4->sin_addr ) != 1 )
        {
            std::memset( &raw_, 0, sizeof( raw_ ) );
            return;
        }
    }
    len_ = sizeof( sockaddr_in );
}

SocketAddress::SocketAddress( const sockaddr* sa, socklen_t len )
{
    std::memset( &raw_, 0, sizeof( raw_ ) );
    if ( sa == nullptr || len <= 0 )
    {
        return;
    }
    len_ = std::min<int>( len, sizeof( raw_ ) );
    std::memcpy( &raw_, sa, len_ );
}

SocketAddress::SocketAddress( const std::string& unixPath )
{
    std::memset( &raw_, 0, sizeof( raw_ ) );
    auto* u       = reinterpret_cast<sockaddr_un*>( &raw_ );
    u->sun_family = AF_UNIX;
    // sun_path 长度取 min(path.size(), sizeof(sun_path) - 1)
    size_t maxLen  = sizeof( u->sun_path ) - 1;
    size_t copyLen = std::min( unixPath.size(), maxLen );
    std::memcpy( u->sun_path, unixPath.data(), copyLen );
    u->sun_path[ copyLen ] = '\0';
    len_ = static_cast<socklen_t>( offsetof( sockaddr_un, sun_path ) + copyLen
                                   + 1 );
}

SocketAddress::~SocketAddress() = default;

SocketAddress::SocketAddress( const SocketAddress& o )
{
    std::memcpy( &raw_, &o.raw_, sizeof( raw_ ) );
    len_ = o.len_;
}

SocketAddress& SocketAddress::operator=( const SocketAddress& o )
{
    if ( this != &o )
    {
        std::memcpy( &raw_, &o.raw_, sizeof( raw_ ) );
        len_ = o.len_;
    }
    return *this;
}

SocketAddress::Family SocketAddress::family() const
{
    switch ( raw_.ss_family )
    {
        case AF_INET :
            return Family::Ipv4;
        case AF_INET6 :
            return Family::Ipv6;
        case AF_UNIX :
            return Family::Unix;
        default :
            return Family::Unknown;
    }
}

bool SocketAddress::isValid() const
{
    return len_ > 0 && family() != Family::Unknown;
}

bool SocketAddress::isIpv4() const
{
    return family() == Family::Ipv4;
}

bool SocketAddress::isIpv6() const
{
    return family() == Family::Ipv6;
}

bool SocketAddress::isUnix() const
{
    return family() == Family::Unix;
}

const sockaddr* SocketAddress::addr() const
{
    return reinterpret_cast<const sockaddr*>( &raw_ );
}

socklen_t SocketAddress::addrLen() const
{
    return len_;
}

int SocketAddress::port() const
{
    if ( isIpv4() )
    {
        return ntohs( reinterpret_cast<const sockaddr_in*>( &raw_ )->sin_port );
    }
    if ( isIpv6() )
    {
        return ntohs(
            reinterpret_cast<const sockaddr_in6*>( &raw_ )->sin6_port );
    }
    return 0;
}

std::string SocketAddress::ip() const
{
    char buf[ INET6_ADDRSTRLEN ] = {};
    if ( isIpv4() )
    {
        const auto* v4 = reinterpret_cast<const sockaddr_in*>( &raw_ );
        inet_ntop( AF_INET, &v4->sin_addr, buf, sizeof( buf ) );
    }
    else if ( isIpv6() )
    {
        const auto* v6 = reinterpret_cast<const sockaddr_in6*>( &raw_ );
        inet_ntop( AF_INET6, &v6->sin6_addr, buf, sizeof( buf ) );
    }
    return std::string( buf );
}

std::string SocketAddress::path() const
{
    if ( !isUnix() )
    {
        return {};
    }
    const auto* u = reinterpret_cast<const sockaddr_un*>( &raw_ );
    return std::string( u->sun_path );
}

std::string SocketAddress::toString() const
{
    std::ostringstream oss;
    if ( isUnix() )
    {
        oss << "unix:" << path();
    }
    else if ( isIpv6() )
    {
        oss << "[" << ip() << "]:" << port();
    }
    else if ( isIpv4() )
    {
        oss << ip() << ":" << port();
    }
    else
    {
        oss << "invalid";
    }
    return oss.str();
}

SocketAddress SocketAddress::fromLocalHost( int port )
{
    return SocketAddress( "127.0.0.1", port );
}

}  // namespace yynet
