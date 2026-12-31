/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：网卡/IP
 * @file    test_iface_info.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *   由 test_yynet.cpp 拆分而来；公共断言辅助见 test_helpers.h。
 * ************************************************************************/

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "yynet/compat.h"
#include "yynet/buffer.h"
#include "yynet/epoll_loop.h"
#include "yynet/event_loop.h"
#include "yynet/heartbeat.h"
#include "yynet/iface_info.h"
#include "yynet/net_util.h"
#include "yynet/ping.h"
#include "yynet/poll_loop.h"
#include "yynet/select_loop.h"
#include "yynet/sntp.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"
#include "yynet/tcp_client.h"
#include "yynet/tcp_server.h"
#include "yynet/udp_broadcast.h"
#include "yynet/udp_client.h"
#include "yynet/udp_multicast.h"
#include "yynet/udp_server.h"
#include "yynet/unix_socket.h"
#include "yynet/websocket.h"

#include "test_helpers.h"

using namespace yynet;

// 纯函数单测：网掩码 -> 前缀长度（无网络依赖）
static void testNetmaskPrefixLen()
{
    section( "IfaceInfo netmaskToPrefixLen" );

    const uint8_t m0[4]   = { 0, 0, 0, 0 };
    const uint8_t m8[4]   = { 255, 0, 0, 0 };
    const uint8_t m23[4]  = { 255, 255, 254, 0 };
    const uint8_t m24[4]  = { 255, 255, 255, 0 };
    const uint8_t m32[4]  = { 255, 255, 255, 255 };
    const uint8_t mixed[4]= { 255, 0, 255, 0 };  // 非 CIDR 连续掩码：只数前导 1
    const uint8_t v6_64[16] = { 255, 255, 255, 255, 255, 255, 255, 255,
                                0, 0, 0, 0, 0, 0, 0, 0 };
    const uint8_t v6_128[16] = { 255, 255, 255, 255, 255, 255, 255, 255,
                                 255, 255, 255, 255, 255, 255, 255, 255 };

    check( "netmask /0",  IfaceInfo::netmaskToPrefixLen( m0, 4 ) == 0 );
    check( "netmask /8",  IfaceInfo::netmaskToPrefixLen( m8, 4 ) == 8 );
    check( "netmask /23", IfaceInfo::netmaskToPrefixLen( m23, 4 ) == 23 );
    check( "netmask /24", IfaceInfo::netmaskToPrefixLen( m24, 4 ) == 24 );
    check( "netmask /32", IfaceInfo::netmaskToPrefixLen( m32, 4 ) == 32 );
    check( "netmask non-contiguous counts leading ones",
           IfaceInfo::netmaskToPrefixLen( mixed, 4 ) == 8 );
    check( "netmask v6 /64",
           IfaceInfo::netmaskToPrefixLen( v6_64, 16 ) == 64 );
    check( "netmask v6 /128",
           IfaceInfo::netmaskToPrefixLen( v6_128, 16 ) == 128 );
    check( "netmask null", IfaceInfo::netmaskToPrefixLen( nullptr, 4 ) == 0 );
    check( "netmask zero len",
           IfaceInfo::netmaskToPrefixLen( m32, 0 ) == 0 );
}

// ---------------- 网卡 / IP ----------------
static void testIfaceInfo()
{
    section( "IfaceInfo" );
    testNetmaskPrefixLen();
    std::vector<Iface> ifaces;
    bool listed = IfaceInfo::list( ifaces );
    check( "list",
           listed && !ifaces.empty(),
           "count=" + std::to_string( ifaces.size() ) );

    bool hasLoopback = false;
    bool hasName     = true;
    int withAddr     = 0;
    for ( auto& i : ifaces )
    {
        if ( i.loopback )
        {
            hasLoopback = true;
        }
        if ( i.name.empty() )
        {
            hasName = false;
        }
        if ( !i.addrs.empty() )
        {
            ++withAddr;
        }
    }
    check( "loopback present", hasLoopback );
    check( "names non-empty", hasName );
    check(
        "addr parsed", withAddr> 0, "withAddr=" + std::to_string( withAddr ) );

    auto ipv4s = IfaceInfo::localIpv4s();
    check( "localIpv4s",
           !ipv4s.empty(),
           "count=" + std::to_string( ipv4s.size() ) );

    // findByName / findByIndex
    // 回环网卡名字各平台不同（Linux 是 lo，Windows 是 Loopback Pseudo-Interface），
    // 这里按回环标志来找
    Iface loByName;
    bool found = false;
    for ( const auto& i : ifaces )
    {
        if ( i.loopback )
        {
            loByName = i;
            found = true;
            break;
        }
    }
    check( "find loopback iface",
           found && loByName.loopback,
           "name=" + loByName.name );

    if ( found )
    {
        Iface loByIdx;
        check( "findByIndex(loopback)",
               IfaceInfo::findByIndex( loByName.index, loByIdx )
                   && loByIdx.index == loByName.index );
    }

    // localIpv6s 不应包含 ::1
    auto ipv6s        = IfaceInfo::localIpv6s();
    bool noLoopbackV6 = true;
    for ( auto& a : ipv6s )
    {
        if ( a.ip() == "::1" )
        {
            noLoopbackV6 = false;
        }
    }
    check( "localIpv6s excludes ::1",
           noLoopbackV6,
           "count=" + std::to_string( ipv6s.size() ) );

    // firstGlobalIpv4 与 localIpv4s 一致
    std::string g4 = IfaceInfo::firstGlobalIpv4();
    if ( !ipv4s.empty() )
    {
        check(
            "firstGlobalIpv4", !g4.empty() && g4 != "127.0.0.1", "ip=" + g4 );
    }
    else
    {
        skip( "firstGlobalIpv4", "no non-loopback ipv4" );
    }

    // getifaddrs 后端
    std::vector<Iface> posixIfaces;
    check( "listFromGetifaddrs",
           IfaceInfo::listFromGetifaddrs( posixIfaces ) && !posixIfaces.empty(),
           "count=" + std::to_string( posixIfaces.size() ) );

    // 公开方法不应向非空容器追加重复项（传入带垃圾数据的 vector）
    std::vector<Iface> junk( 3 );
    IfaceInfo::listFromGetifaddrs( junk );
    std::vector<Iface> fresh;
    IfaceInfo::listFromGetifaddrs( fresh );
    check( "listFromGetifaddrs clears out",
           !fresh.empty() && junk.size() == fresh.size(),
           "junk=" + std::to_string( junk.size() )
               + " fresh=" + std::to_string( fresh.size() ) );

    // IPv6 前缀长度应从 netmask 计算（正常系统 link-local 为 /64）
    {
        int v6AddrCount = 0;
        bool v6PrefixOk = true;
        for ( const auto& i : posixIfaces )
        {
            for ( const auto& a : i.addrs )
            {
                if ( a.addr.isIpv6() )
                {
                    ++v6AddrCount;
                    if ( a.prefixLen == 0 )
                    {
                        v6PrefixOk = false;
                    }
                }
            }
        }
        if ( v6AddrCount> 0 )
        {
            check( "ipv6 prefixLen computed", v6PrefixOk,
                   "v6Addrs=" + std::to_string( v6AddrCount ) );
        }
        else
        {
            skip( "ipv6 prefixLen computed", "no ipv6 address on this host" );
        }
    }

    // netlink 后端
#if defined( __linux__ )
    std::vector<Iface> nlIfaces;
    check( "listFromNetlink",
           IfaceInfo::listFromNetlink( nlIfaces ) && !nlIfaces.empty(),
           "count=" + std::to_string( nlIfaces.size() ) );
#elif !defined( _WIN32 )
    // 非 Linux 非 Windows 平台 listFromNetlink 为 stub（恒返回 false），
    // 不得链接失败（Windows 下头文件不声明该 API，直接跳过）
    std::vector<Iface> nlIfaces;
    check( "listFromNetlink stub",
           !IfaceInfo::listFromNetlink( nlIfaces ) );
#else
    skip( "listFromNetlink", "windows: API not declared" );
#endif
}


TEST_CASE( "IfaceInfo" )
{
    testIfaceInfo();
}
