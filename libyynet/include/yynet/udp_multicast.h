/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   UDP 组播辅助：join/leave 组播组、TTL、回环等。
 * @file    udp_multicast.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <string>
#include <vector>

#include "yynet/export.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <netinet/in.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   UDP 组播辅助：join/leave 组播组、TTL、回环等。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          依附于一个现有 UdpServer/UdpClient 的 fd 上使用。
 *          也可以直接构造一个独立 Socket 来用。
 ************************************************************************/
class YYNET_API UdpMulticast
{
public:
    explicit UdpMulticast( Socket::FdType fd );
    explicit UdpMulticast( const Socket& sock );
    ~UdpMulticast() = default;

    // groupAddr: 组播 IP（239.x.x.x 或 224.x.x.x）
    // localIf:   本地出接口 IP，空表示让内核选
    bool joinGroup( const std::string& groupAddr,
                    const std::string& localIf = "" );
    bool leaveGroup( const std::string& groupAddr,
                     const std::string& localIf = "" );

    bool setLoopback( bool enable );
    bool setTTL( int ttl );

    // 记录已加入的组播组（便于析构时 leave）
    struct Group
    {
        std::string group;
        std::string localIf;
    };

    const std::vector<Group>& joinedGroups() const { return joined_; }

private:
    Socket::FdType fd_;
    std::vector<Group> joined_;
};

}  // namespace yynet
