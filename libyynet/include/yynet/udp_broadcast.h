/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   UDP 广播辅助：setsockopt SO_BROADCAST + 直接 sendto 广播地址。
 * @file    udp_broadcast.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <string>

#include "yynet/export.h"
#include "yynet/socket.h"

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   UDP 广播辅助：setsockopt SO_BROADCAST + 直接 sendto 广播地址。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
class YYNET_API UdpBroadcast
{
public:
    explicit UdpBroadcast( Socket::FdType fd );
    explicit UdpBroadcast( const Socket& sock );

    bool enable();

    // 发送到指定广播地址（如 255.255.255.255:port 或 子网广播）
    bool send( const void* data,
               size_t len,
               const std::string& broadcastAddr,
               int port );
    bool send( const std::string& s,
               const std::string& broadcastAddr,
               int port );

    // 便捷：直接发给 255.255.255.255
    bool sendAll( const void* data, size_t len, int port );
    bool sendAll( const std::string& s, int port );

private:
    Socket::FdType fd_;
    bool enabled_ { false };
};

}  // namespace yynet
