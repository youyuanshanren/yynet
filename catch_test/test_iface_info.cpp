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

// ---------------- 网卡 / IP ----------------
static void testIfaceInfo()
{
    section( "IfaceInfo" );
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

#if defined( __linux__ )
    std::vector<Iface> nlIfaces;
    check( "listFromNetlink",
           IfaceInfo::listFromNetlink( nlIfaces ) && !nlIfaces.empty(),
           "count=" + std::to_string( nlIfaces.size() ) );
#endif
}


TEST_CASE( "IfaceInfo" )
{
    testIfaceInfo();
}
