/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：UnixSocket
 * @file    test_unix_socket.cpp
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

// ---------------- UnixSocket ----------------
static std::string udsPath()
{
    const char* candidates[] = { "/tmp", "/data/local/tmp", "." };
    for ( const char* dir : candidates )
    {
        std::string p = std::string( dir ) + "/yynet_selftest.sock";
        if ( ::access( dir, W_OK ) == 0 )
        {
            return p;
        }
    }
    return "/tmp/yynet_selftest.sock";
}

static void testUnixSocket()
{
    section( "UnixSocket" );

    std::string path = udsPath();
    ::unlink( path.c_str() );

    UnixSocket server;
    check( "server.listen", server.listen( path ), path );

    std::atomic<bool> serverDone { false };
    std::string serverRecv;
    std::thread th(
        [ & ]()
        {
            UnixSocket conn;
            if ( !server.accept( conn ) )
            {
                return;
            }
            char buf[ 128 ] = {};
            ssize_t n       = conn.recv( buf, sizeof( buf ) );
            if ( n> 0 )
            {
                serverRecv.assign( buf, static_cast<size_t>( n ) );
                conn.send( "echo:", 5 );
                conn.send( buf, static_cast<size_t>( n ) );
            }
            serverDone = true;
        } );

    UnixSocket client;
    check( "client.connect", client.connect( path ), path );
    if ( client.isConnected() )
    {
        client.send( "uds-hi", 6 );
        std::string all;
        char buf[ 128 ];
        while ( all.size() < 11 )
        {
            ssize_t n = client.recv( buf, sizeof( buf ) );
            if ( n <= 0 )
            {
                break;
            }
            all.append( buf, static_cast<size_t>( n ) );
        }
        check( "uds echo", all == "echo:uds-hi", "got=[" + all + "]" );
    }
    th.join();
    check( "server handled", serverDone.load() && serverRecv == "uds-hi" );

    client.close();
    server.close();
    ::unlink( path.c_str() );
}


TEST_CASE( "UnixSocket" )
{
    testUnixSocket();
}
