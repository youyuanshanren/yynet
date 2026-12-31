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

// ---------------- UDP ----------------
static void testUdp()
{
    section( "UdpServer / UdpClient" );

    auto loop = yynettest::makeEventLoop();
    if ( !loop )
    {
        check( "loop init", false );
        return;
    }

    UdpServer server( loop.get() );
    UdpClient client( loop.get() );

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
            loop->stop();
        } );

    check( "client.bind", client.bind( "127.0.0.1", 0 ) );
    // 3.12：bind 端口 0 后 localAddress() 应返回 getsockname 实际端口
    check( "client local port != 0",
           client.localAddress().port()> 0,
           "port=" + std::to_string( client.localAddress().port() ) );
    check( "client.connect",
           client.connect( SocketAddress( "127.0.0.1", 19103 ) ) );

    std::thread runner( [ & ]() { loop->run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
    check( "client.send", client.send( "udp-hi" ) );

    bool ok = waitFor( [ & ]() { return got.load(); }, 5000 );
    check( "udp roundtrip",
           ok && reply == "echo:udp-hi",
           "reply=[" + reply + "]" );

    if ( !ok )
    {
        loop->stop();
    }
    runner.join();
    server.stop();
    client.stop();
}

// ---- 3.12 合法 0 字节 UDP 报文不被丢弃 ----
static void testUdpZeroLen()
{
    section( "UDP zero-length datagram" );

    auto loop = yynettest::makeEventLoop();
    UdpServer server( loop.get() );

    std::atomic<int> packets { 0 };
    std::atomic<int> zeroPackets { 0 };
    server.setRecvCallback(
        [ & ]( const char*, size_t len, const SocketAddress& from )
        {
            ++packets;
            if ( len == 0 )
            {
                ++zeroPackets;
            }
            // 回复 1 字节，让发送方知道 0 字节报已达
            const char ack = 'A';
            server.sendTo( &ack, 1, from );
        } );

    int port = 19104;
    check( "z0 server.bind", server.bind( "127.0.0.1", port ) );

    std::thread runner( [ & ]() { loop->run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );

    // 用原始 socket 发送 0 字节数据报
    yynet::Socket sender( AF_INET, SOCK_DGRAM, 0 );
    sender.bind( yynet::SocketAddress( "127.0.0.1", 0 ) );
    sockaddr_storage ss {};
    socklen_t ssLen = sizeof( ss );
    ::getsockname( sender.fd(), reinterpret_cast<sockaddr*>( &ss ), &ssLen );
    int senderPort =
        yynet::SocketAddress( reinterpret_cast<sockaddr*>( &ss ), ssLen )
            .port();

    sockaddr_in dst {};
    dst.sin_family = AF_INET;
    dst.sin_port   = htons( static_cast<uint16_t>( port ) );
    inet_pton( AF_INET, "127.0.0.1", &dst.sin_addr );
    ssize_t sn = ::sendto( sender.fd(), "", 0, 0,
                           reinterpret_cast<sockaddr*>( &dst ), sizeof( dst ) );
    check( "send 0-byte datagram", sn == 0,
           "sn=" + std::to_string( sn ) );

    // 等服务端收到 0 字节报并回复 ACK
    char ack[ 8 ] = {};
    bool gotAck = false;
    for ( int i = 0; i < 100 && !gotAck; ++i )
    {
        sockaddr_storage from {};
        socklen_t fromLen = sizeof( from );
        ssize_t rn = ::recvfrom( sender.fd(), ack, sizeof( ack ), 0,
                                 reinterpret_cast<sockaddr*>( &from ),
                                 &fromLen );
        if ( rn> 0 )
        {
            gotAck = true;
        }
        std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
    }

    loop->stop();
    runner.join();
    server.stop();
    sender.close();

    check( "zero-length datagram delivered", zeroPackets.load() == 1,
           "packets=" + std::to_string( packets.load() ) );
    check( "server acked zero-length datagram", gotAck );
    (void)senderPort;
}

TEST_CASE( "UdpServer / UdpClient" )
{
    testUdp();
}

TEST_CASE( "UDP zero-length datagram" )
{
    testUdpZeroLen();
}
