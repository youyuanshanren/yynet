/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：UDP
 * @file    test_udp.cpp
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

// ---------------- UDP ----------------
static void testUdp()
{
    section( "UdpServer / UdpClient" );

    EpollLoop loop;
    if ( !loop.init() )
    {
        check( "loop init", false );
        return;
    }

    UdpServer server( &loop );
    UdpClient client( &loop );

    server.setRecvCallback(
        [ & ]( const char* data, size_t len, const SocketAddress& from )
        {
            server.sendTo( std::string( "echo:" ) + std::string( data, len ),
                           from );
        } );
    check( "server.bind", server.bind( "127.0.0.1", 19103 ) );

    std::atomic<bool> got { false };
    std::string reply;
    client.setRecvCallback(
        [ & ]( const char* data, size_t len, const SocketAddress& )
        {
            reply.assign( data, len );
            got = true;
            loop.stop();
        } );

    check( "client.bind", client.bind( "127.0.0.1", 0 ) );
    check( "client.connect",
           client.connect( SocketAddress( "127.0.0.1", 19103 ) ) );

    std::thread runner( [ & ]() { loop.run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
    check( "client.send", client.send( "udp-hi" ) );

    bool ok = waitFor( [ & ]() { return got.load(); }, 5000 );
    check( "udp roundtrip",
           ok && reply == "echo:udp-hi",
           "reply=[" + reply + "]" );

    if ( !ok )
    {
        loop.stop();
    }
    runner.join();
    server.stop();
    client.stop();
}


TEST_CASE( "UdpServer / UdpClient" )
{
    testUdp();
}
