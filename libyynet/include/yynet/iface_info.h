/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   网卡信息结构（枚举后返回的一条记录）
 * @file    iface_info.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket_address.h"

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   网卡信息结构（枚举后返回的一条记录）
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
struct YYNET_API Iface
{
    std::string name;  // 网卡名字，如 "eth0" / "enp3s0f0" / "wlan0"
    int index { 0 };   // 接口索引（Linux if_nametoindex / Windows IfIndex）

    // IP 地址 + 前缀长度（CIDR）。一张网卡可以有多条（IPv4/IPv6、多个地址）
    struct Addr
    {
        SocketAddress addr;
        SocketAddress broadcast;  // IPv4 有效；IPv6 空
        uint8_t prefixLen { 0 };
    };

    std::vector<Addr> addrs;

    // 状态
    bool up { false };       // IFF_UP
    bool running { false };  // IFF_RUNNING / RFC2863 OPER_UP
    bool loopback { false };
    bool multicast { false };

    int mtu { 0 };
    uint32_t speedMbps { 0 };  // 0 表示未知
};

/************************************************************************
 * @brief   网卡枚举 / 查询
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          主入口：IfaceInfo::list() 返回当前系统所有网卡。
 ************************************************************************/
class YYNET_API IfaceInfo
{
    DELETE_COPY_MOVE( IfaceInfo )

public:
    IfaceInfo()  = default;
    ~IfaceInfo() = default;

    // ---- 枚举 ----
    // 枚举所有网卡。成功返回 true，结果放入 out。
    static bool list( std::vector<Iface>& out );

    // 按名字找网卡，找不到返回 false
    static bool findByName( const std::string& name, Iface& out );

    // 按 index 找网卡
    static bool findByIndex( int index, Iface& out );

    // ---- 地址查询 ----
    // 返回本机所有 IPv4 地址（排除 127.0.0.1）
    static std::vector<SocketAddress> localIpv4s();
    // 返回本机所有 IPv6 地址（排除 ::1）
    static std::vector<SocketAddress> localIpv6s();

    // 拿到某张网卡的「第一个可用」 IPv4（按顺序取第一个非回环地址）
    static std::string firstGlobalIpv4();

    // ---- 平台相关 ----
#if defined( _WIN32 )
#else
    // 通过 netlink (RTM_GETADDR / RTM_GETLINK) 枚举：Linux 最权威；
    // QNX/Android/Linux 通用。
    static bool listFromNetlink( std::vector<Iface>& out );
#endif

    // 通过 getifaddrs() 枚举（POSIX 通用；QNX 上可用）
    static bool listFromGetifaddrs( std::vector<Iface>& out );
};

}  // namespace yynet
