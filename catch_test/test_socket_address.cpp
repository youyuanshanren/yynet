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

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <netinet/in.h>
#include <set>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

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
}


TEST_CASE( "SocketAddress" )
{
    testSocketAddress();
}
