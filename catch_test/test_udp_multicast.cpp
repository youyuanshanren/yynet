/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：UDP 组播/广播发送 + 组播收包
 * @file    test_udp_multicast.cpp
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

// ---------------- Multicast / Broadcast ----------------
static void testMulticastBroadcast()
{
    section( "UdpMulticast / UdpBroadcast" );

    Socket s( AF_INET, SOCK_DGRAM, 0 );
    check( "udp socket", s.isValid() );

    UdpMulticast mc( s );
    check( "setLoopback", mc.setLoopback( true ) );
    check( "setTTL", mc.setTTL( 1 ) );
    check( "joinGroup", mc.joinGroup( "239.255.0.1" ) );
    check( "joinedGroups", mc.joinedGroups().size() == 1 );
    check( "leaveGroup", mc.leaveGroup( "239.255.0.1" ) );

    UdpBroadcast bc( s );
    check( "broadcast enable", bc.enable() );
    // 发到本机回环广播地址，不保证能收到，仅验证调用不崩
    bc.send( "bc", "255.255.255.255", 19104 );
    bc.sendAll( "bc-all", 19104 );
}

// ---------------- 组播真实收包 ----------------
static void testMulticastReceive()
{
    section( "UdpMulticast 收包" );

    EpollLoop loop;
    if ( !loop.init() )
    {
        check( "loop init", false );
        return;
    }

    const std::string kGroup = "239.0.0.10";
    const int kPort          = 19108;

    UdpServer receiver( &loop );
    receiver.setReuseAddr();
    if ( !receiver.bind( "0.0.0.0", kPort ) )
    {
        check( "receiver.bind", false );
        return;
    }
    UdpMulticast mc( receiver.fd() );
    mc.setLoopback( true );
    mc.setTTL( 1 );
    if ( !mc.joinGroup( kGroup ) )
    {
        skip( "joinGroup", "no multicast capable interface" );
        receiver.stop();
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

    UdpClient sender( &loop );
    sender.setMulticastLoopback( true );
    sender.setMulticastTTL( 1 );
    sender.bind( "0.0.0.0", 0 );
    std::this_thread::sleep_for( std::chrono::milliseconds( 150 ) );
    sender.sendTo( "mcast-hi", SocketAddress( kGroup, kPort ) );

    bool ok = waitFor( [ & ]() { return got.load(); }, 1500 );
    if ( ok )
    {
        check(
            "multicast roundtrip", data == "mcast-hi", "got=[" + data + "]" );
    }
    else
    {
        skip( "multicast roundtrip", "环境不回环组播包（无组播路由，属正常）" );
    }

    if ( !ok )
    {
        loop.stop();
    }
    runner.join();
    sender.stop();
    receiver.stop();
}


TEST_CASE( "UdpMulticast / UdpBroadcast" )
{
    testMulticastBroadcast();
}

TEST_CASE( "UdpMulticast 收包" )
{
    testMulticastReceive();
}
