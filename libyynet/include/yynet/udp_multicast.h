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
    /************************************************************************
     * @brief   以已有 socket fd 构造 UDP 组播辅助对象
     * @param   fd 用于组播的 UDP socket fd
     * **********************************************************************
     * @remarks
     * 可依附于现有 UdpServer/UdpClient 的 socket，也可直接用于独立 Socket
     ************************************************************************/
    explicit UdpMulticast( Socket::FdType fd );

    /************************************************************************
     * @brief   以已有 Socket 对象构造 UDP 组播辅助对象
     * @param   sock 用于组播的 UDP Socket
     * **********************************************************************
     * @remarks
     * 可依附于现有 UdpServer/UdpClient 的 socket，也可直接用于独立 Socket
     ************************************************************************/
    explicit UdpMulticast( const Socket& sock );

    /************************************************************************
     * @brief   析构 UDP 组播辅助对象
     * **********************************************************************
     * @remarks
     ************************************************************************/
    ~UdpMulticast() = default;

    /************************************************************************
     * @brief   通过 IP_ADD_MEMBERSHIP 加入指定组播组并记录已加入的组
     * @param   groupAddr 组播 IP（239.x.x.x 或 224.x.x.x）
     * @param   localIf 本地出接口 IP，空表示让内核选
     * @return  true 表示加入成功；false 表示地址无效或 setsockopt 失败
     * **********************************************************************
     * @remarks
     * groupAddr 为组播 IP（239.x.x.x 或 224.x.x.x）
     * localIf 为本地出接口 IP，空表示让内核选
     ************************************************************************/
    bool joinGroup( const std::string& groupAddr,
                    const std::string& localIf = "" );

    /************************************************************************
     * @brief   通过 IP_DROP_MEMBERSHIP 退出指定组播组并从已加入记录中移除
     * @param   groupAddr 组播 IP（239.x.x.x 或 224.x.x.x）
     * @param   localIf 本地出接口 IP，空表示让内核选
     * @return  true 表示退出成功；false 表示地址无效或 setsockopt 失败
     * **********************************************************************
     * @remarks
     * groupAddr 为组播 IP（239.x.x.x 或 224.x.x.x）
     * localIf 为本地出接口 IP，空表示让内核选
     ************************************************************************/
    bool leaveGroup( const std::string& groupAddr,
                     const std::string& localIf = "" );

    /************************************************************************
     * @brief   开启或关闭组播回环（IP_MULTICAST_LOOP）
     * @param   enable 是否允许组播数据回环到本地
     * @return  true 表示设置成功；false 表示设置失败
     * **********************************************************************
     * @remarks
     ************************************************************************/
    bool setLoopback( bool enable );

    /************************************************************************
     * @brief   设置组播数据报的 TTL（IP_MULTICAST_TTL）
     * @param   ttl 组播生存时间
     * @return  true 表示设置成功；false 表示设置失败
     * **********************************************************************
     * @remarks
     ************************************************************************/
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
