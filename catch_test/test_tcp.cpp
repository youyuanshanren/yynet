/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：TCP
 * @file    test_tcp.cpp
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
// ---------------- TCP ----------------
static void testTcp()
{
    section( "TcpServer / TcpClient / TcpConnection" );

    EpollLoop loop;
#if defined( __linux__ )
    if ( !loop.init() )
    {
        check( "loop init", false );
        return;
    }
#else
    if ( !loop.init() )
    {
        check( "loop init", false );
        return;
    }
#endif

    TcpServer server( &loop );
    TcpClient client( &loop );

    std::atomic<int> conns { 0 };
    std::atomic<int> peerPort { 0 };
    std::atomic<bool> connConnected { false };
    std::atomic<int> countWhileActive { 0 };
    server.setConnectionCallback(
        [ & ]( TcpConnection::Ptr c )
        {
            ++conns;
            peerPort      = c->peerAddress().port();
            connConnected = c->isConnected();
            c->setMessageCallback(
                [ & ]( TcpConnection::Ptr cc, Buffer& buf )
                {
                    countWhileActive =
                        static_cast<int>( server.connectionCount() );
                    std::string msg = buf.readAsString();
                    // 覆盖 send(string) 与 send(Buffer) 两种重载
                    Buffer out;
                    out.append( "echo:" + msg );
                    cc->send( out );
                } );
        } );

    check( "server.listen", server.listen( "127.0.0.1", 19102 ) );
    check( "server.localAddress", server.localAddress().port() == 19102 );

    std::atomic<bool> gotReply { false };
    std::atomic<bool> clientConn { false };
    std::string reply;
    client.setConnectionCallback(
        [ & ]( TcpConnection::Ptr c )
        {
            clientConn = c->isConnected();  // 回调时连接已建立
            c->send( "tcp-hi" );
            c->setMessageCallback(
                [ & ]( TcpConnection::Ptr cc, Buffer& buf )
                {
                    reply    = buf.readAsString();
                    gotReply = true;
                    cc->close();
                } );
        } );

    check( "client.connect", client.connect( "127.0.0.1", 19102 ) );
    check( "client.peerAddress", client.peerAddress().port() == 19102 );

    std::thread runner( [ & ]() { loop.run(); } );

    bool connReady = waitFor( [ & ]() { return conns.load()>= 1; }, 3000 );
    check( "server got connection", connReady );
    check( "server.connectionCount",
           countWhileActive.load() == 1,
           "count=" + std::to_string( countWhileActive.load() ) );
    check( "peer port recorded", peerPort.load()> 0 );
    check( "server conn isConnected", connConnected.load() );
    // 连接存活窗口很短（回调后立刻关闭），用回调里采样的结果判断
    check( "client.isConnected", clientConn.load() );

    bool ok = waitFor( [ & ]() { return gotReply.load(); }, 5000 );
    check( "echo roundtrip",
           ok && reply == "echo:tcp-hi",
           "reply=[" + reply + "]" );

    loop.stop();
    runner.join();
    server.stop();
    client.disconnect();
    check( "server.connectionCount after stop", server.connectionCount() == 0 );
}


TEST_CASE( "TcpServer / TcpClient / TcpConnection" )
{
    testTcp();
}
