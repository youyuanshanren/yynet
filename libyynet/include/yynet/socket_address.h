/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   统一地址封装：IPv4 / IPv6 / Unix Domain Socket
 * @file    socket_address.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <cstdint>
#include <string>

#include "yynet/export.h"

#if defined( _WIN32 )
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t;
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   统一地址封装：IPv4 / IPv6 / Unix Domain Socket
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
class YYNET_API SocketAddress
{
public:
    enum class Family : uint8_t
    {
        Ipv4    = AF_INET,
        Ipv6    = AF_INET6,
        Unix    = AF_UNIX,
        Unknown = 0
    };

    SocketAddress();
    SocketAddress( const std::string& ip, int port );  // IPv4/IPv6
    SocketAddress( const char* ip, int port );
    SocketAddress( const sockaddr* sa, socklen_t len );  // 从原生结构
    SocketAddress( const std::string& unixPath );        // UDS
    ~SocketAddress();

    // 可拷贝
    SocketAddress( const SocketAddress& );
    SocketAddress& operator=( const SocketAddress& );

    Family family() const;
    bool isValid() const;
    bool isIpv4() const;
    bool isIpv6() const;
    bool isUnix() const;

    const sockaddr* addr() const;
    socklen_t addrLen() const;

    int port() const;          // IPv4/IPv6 有效
    std::string ip() const;    // IPv4/IPv6 有效
    std::string path() const;  // UDS 有效
    std::string toString() const;

    static SocketAddress fromLocalHost( int port );

private:
    sockaddr_storage raw_ {};
    socklen_t len_ { 0 };
};

}  // namespace yynet
