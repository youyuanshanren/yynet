/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：WebSocket
 * @file    test_websocket.cpp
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

// ---------------- WebSocket ----------------
static void testWebSocket()
{
    section( "WsServer / WsClient" );

    EpollLoop loop;
    if ( !loop.init() )
    {
        check( "loop init", false );
        return;
    }

    WsServer server( &loop );
    WsClient client( &loop );

    std::atomic<int> step { 0 };
    std::string textReply, binReply, textAfterPing;

    // 服务端：Text 前缀回显，Binary 原样回显；连接建立后主动发一次 Pong
    server.setMessageCallback(
        [ & ]( WsConnection::Ptr c,
               WsConnection::Opcode op,
               const std::string& msg )
        {
            if ( op == WsConnection::Opcode::Text )
            {
                c->sendText( "ws:" + msg );
            }
            else if ( op == WsConnection::Opcode::Binary )
            {
                c->sendBinary( msg.data(), msg.size() );
            }
        } );
    server.setConnectionCallback(
        []( WsConnection::Ptr c )
        {
            c->sendPong( "welcome" );  // 覆盖 sendPong，客户端收到会忽略
        } );

    check( "server.listen(int)", server.listen( 19105 ) );

    // 客户端流程：text -> binary -> ping + text -> close
    client.setConnectedCallback( [ & ]( WsConnection::Ptr c )
                                 { c->sendText( "ws-hi" ); } );
    client.setMessageCallback(
        [ & ]( WsConnection::Ptr c,
               WsConnection::Opcode op,
               const std::string& msg )
        {
            if ( op == WsConnection::Opcode::Text && step.load() == 0 )
            {
                textReply = msg;
                step      = 1;
                c->sendBinary( "bin!", 4 );
            }
            else if ( op == WsConnection::Opcode::Binary && step.load() == 1 )
            {
                binReply = msg;
                step     = 2;
                c->sendPing( "ka" );  // 对端应回 Pong，连接保持可用
                c->sendText( "after-ping" );
            }
            else if ( op == WsConnection::Opcode::Text && step.load() == 2 )
            {
                textAfterPing = msg;
                step          = 3;
                c->sendClose( 1000, "bye" );
                loop.stop();
            }
        } );

    check( "client.connect", client.connect( "127.0.0.1", 19105 ) );

    std::thread runner( [ & ]() { loop.run(); } );

    bool ok = waitFor( [ & ]() { return step.load()>= 3; }, 8000 );
    check( "ws text roundtrip",
           textReply == "ws:ws-hi",
           "reply=[" + textReply + "]" );
    check(
        "ws binary roundtrip", binReply == "bin!", "reply=[" + binReply + "]" );
    check( "ws alive after ping",
           textAfterPing == "ws:after-ping",
           "reply=[" + textAfterPing + "]" );
    check( "ws 3-step done", ok && step.load() == 3 );

    check( "ws connectionCount",
           server.connectionCount() == 1,
           "count=" + std::to_string( server.connectionCount() ) );
    auto wc = client.connection();
    check( "client connection handshaked", wc && wc->isHandshaked() );

    if ( !ok )
    {
        loop.stop();
    }
    runner.join();
    client.disconnect();
    server.stop();
}


TEST_CASE( "WsServer / WsClient" )
{
    testWebSocket();
}
