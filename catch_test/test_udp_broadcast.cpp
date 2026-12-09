/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：UDP 广播收包
 * @file    test_udp_broadcast.cpp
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

// ---------------- 广播真实收包 ----------------
static void testBroadcastReceive()
{
    section( "UdpBroadcast 收包" );

    EpollLoop loop;
    if ( !loop.init() )
    {
        check( "loop init", false );
        return;
    }

    const int kPort = 19109;

    UdpServer receiver( &loop );
    receiver.setReuseAddr();
    if ( !receiver.bind( "0.0.0.0", kPort ) )
    {
        check( "receiver.bind", false );
        return;
    }

    std::atomic<bool> got { false };
    std::string data;
    receiver.setRecvCallback(
        [ & ]( const char* d, size_t n, const SocketAddress& )
        {
            data.assign( d, n );
            got = true;
            loop.stop();
        } );

    std::thread runner( [ & ]() { loop.run(); } );

    Socket sendSock( AF_INET, SOCK_DGRAM, 0 );
    sendSock.setBroadcast();
    UdpBroadcast bcast( sendSock );
    bcast.enable();
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
    bcast.send( "bcast-hi", "255.255.255.255", kPort );

    bool ok = waitFor( [ & ]() { return got.load(); }, 1500 );
    if ( ok )
    {
        check(
            "broadcast roundtrip", data == "bcast-hi", "got=[" + data + "]" );
    }
    else
    {
        skip( "broadcast roundtrip", "环境不回环广播包（属正常）" );
    }

    if ( !ok )
    {
        loop.stop();
    }
    runner.join();
    receiver.stop();
}


TEST_CASE( "UdpBroadcast 收包" )
{
    testBroadcastReceive();
}
