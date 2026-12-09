/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：Socket
 * @file    test_socket.cpp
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
// ---------------- Socket ----------------
static void testSocket()
{
    section( "Socket" );

    Socket listener( AF_INET, SOCK_STREAM, 0 );
    check( "create", listener.isValid() );
    check( "setReuseAddr", listener.setReuseAddr() );
    check( "bind", listener.bind( SocketAddress( "127.0.0.1", 19101 ) ) );
    check( "listen", listener.listen( 4 ) );

    std::atomic<bool> accepted { false };
    std::thread th(
        [ & ]()
        {
            SocketAddress peer;
            Socket::FdType fd = listener.accept( &peer );
            if ( fd == Socket::kInvalidFd )
            {
                return;
            }
            char buf[ 16 ] = {};
            ::read( fd, buf, sizeof( buf ) );
            ::write( fd, "pong", 4 );
            ::close( fd );
            accepted = true;
        } );

    int c = ::socket( AF_INET, SOCK_STREAM, 0 );
    sockaddr_in sin {};
    sin.sin_family = AF_INET;
    sin.sin_port   = htons( 19101 );
    ::inet_pton( AF_INET, "127.0.0.1", &sin.sin_addr );
    bool connected =
        ::connect( c, reinterpret_cast<sockaddr*>( &sin ), sizeof( sin ) ) == 0;
    check( "connect(accept)", connected );
    if ( connected )
    {
        ::write( c, "ping", 4 );
        char buf[ 16 ] = {};
        ssize_t n      = ::read( c, buf, sizeof( buf ) );
        check( "echo via raw socket",
               n == 4 && std::string( buf, 4 ) == "pong" );
    }
    ::close( c );
    th.join();
    check( "accept handler ran", accepted.load() );
    listener.close();
    check( "close", !listener.isValid() );

    // ---- Socket 选项 ----
    Socket optSock( AF_INET, SOCK_STREAM, 0 );
    check( "setNonBlocking", optSock.setNonBlocking() );
    check( "setNoDelay", optSock.setNoDelay() );
    check( "setKeepAlive", optSock.setKeepAlive() );
    check( "setReusePort", optSock.setReusePort() );
    check( "setReceiveBuffer", optSock.setReceiveBuffer( 65536 ) );
    check( "setSendBuffer", optSock.setSendBuffer( 65536 ) );
    check( "errorString", !Socket::errorString( ECONNREFUSED ).empty() );
    optSock.close();
    check( "explicit close", !optSock.isValid() );
}

// ---------------- 三种 EventLoop ----------------

TEST_CASE( "Socket" )
{
    testSocket();
}
