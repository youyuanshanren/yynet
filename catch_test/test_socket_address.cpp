/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：SocketAddress
 * @file    test_socket_address.cpp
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
// ---------------- SocketAddress ----------------
static void testSocketAddress()
{
    section( "SocketAddress" );
    SocketAddress a( "127.0.0.1", 8080 );
    check( "ipv4 valid", a.isValid() && a.isIpv4() );
    check( "ipv4 ip/port", a.ip() == "127.0.0.1" && a.port() == 8080 );
    check( "ipv4 toString", a.toString() == "127.0.0.1:8080", a.toString() );

    SocketAddress v6( "::1", 8081 );
    check( "ipv6 valid", v6.isValid() && v6.isIpv6() );
    check( "ipv6 port", v6.port() == 8081 );

    SocketAddress local = SocketAddress::fromLocalHost( 9090 );
    check( "fromLocalHost", local.isValid() && local.port() == 9090 );

    SocketAddress bad( "not-an-ip", 1 );
    check( "bad addr invalid", !bad.isValid() );

    // ---- 3.10 边界用例 ----
    section( "SocketAddress edge cases" );

    // 空指针不再段错误，得到无效地址
    const char* nullIp = nullptr;
    SocketAddress nullAddr( nullIp, 80 );
    check( "nullptr ip -> invalid (no crash)", !nullAddr.isValid() );

    // 空字符串：保留旧行为，当作 IPv4 ANY
    SocketAddress anyAddr( "", 80 );
    check( "empty ip -> ipv4 any",
           anyAddr.isValid() && anyAddr.ip() == "0.0.0.0" );

    // 端口范围：负数与 >65535 不再静默截断
    SocketAddress negPort( "127.0.0.1", -1 );
    check( "negative port -> invalid", !negPort.isValid() );
    SocketAddress bigPort( "127.0.0.1", 70000 );
    check( "port > 65535 -> invalid", !bigPort.isValid() );
    SocketAddress maxPort( "127.0.0.1", 65535 );
    check( "port 65535 valid", maxPort.isValid() && maxPort.port() == 65535 );
    SocketAddress zeroPort( "127.0.0.1", 0 );
    check( "port 0 valid", zeroPort.isValid() && zeroPort.port() == 0 );

    // IPv6 toString：[ip]:port 格式
    SocketAddress v6s( "::1", 8081 );
    check( "ipv6 toString", v6s.toString() == "[::1]:8081", v6s.toString() );

    // Unix 路径超长截断且不越界读
    SocketAddress uds( std::string( 200, 'x' ) );
    check( "uds addr valid", uds.isValid() && uds.isUnix() );
    check( "uds path bounded",
           uds.path().size() <= sizeof( sockaddr_un ) - offsetof( sockaddr_un, sun_path ) - 1,
           "len=" + std::to_string( uds.path().size() ) );
    check( "uds toString bounded", uds.toString().size()< 300, uds.toString() );

    // resolve：字面量 IP 与域名
    auto lit = SocketAddress::resolve( "127.0.0.1", 80 );
    check( "resolve literal ip", !lit.empty() && lit[ 0 ].port() == 80 );
    auto localRes = SocketAddress::resolve( "localhost", 443 );
    if ( localRes.empty() )
    {
        skip( "resolve localhost", "环境无 localhost 解析" );
    }
    else
    {
        check( "resolve localhost",
               localRes[ 0 ].port() == 443 && localRes[ 0 ].isValid() );
    }
    auto badPort = SocketAddress::resolve( "localhost", 70000 );
    check( "resolve invalid port -> empty", badPort.empty() );
}


TEST_CASE( "SocketAddress" )
{
    testSocketAddress();
}
