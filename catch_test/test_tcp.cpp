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
// ---------------- TCP ----------------

// 取一个空闲 TCP 端口：bind 0 后用 getsockname 读回实际端口（也覆盖 3.12）
static int freeTcpPort()
{
    yynet::Socket probe( AF_INET, SOCK_STREAM, 0 );
    probe.setReuseAddr();
    probe.bind( yynet::SocketAddress( "127.0.0.1", 0 ) );
    probe.listen( 1 );
    sockaddr_storage ss {};
    socklen_t ssLen = sizeof( ss );
    ::getsockname( probe.fd(), reinterpret_cast<sockaddr*>( &ss ), &ssLen );
    return yynet::SocketAddress( reinterpret_cast<sockaddr*>( &ss ), ssLen )
        .port();
}

static void testTcp()
{
    section( "TcpServer / TcpClient / TcpConnection" );

    auto loop = yynettest::makeEventLoop();
    if ( !loop )
    {
        check( "loop init", false );
        return;
    }

    TcpServer server( loop.get() );
    TcpClient client( loop.get() );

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

    std::thread runner( [ & ]() { loop->run(); } );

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

    loop->stop();
    runner.join();
    server.stop();
    client.disconnect();
    check( "server.connectionCount after stop", server.connectionCount() == 0 );
}

// ---- 3.2 FIN/半关闭不丢尾部数据 ----
static void testTcpFinTail()
{
    section( "TCP FIN tail data" );

    auto loop = yynettest::makeEventLoop();
    TcpServer server( loop.get() );

    std::string received;
    std::atomic<bool> serverClosed { false };
    server.setConnectionCallback(
        [ & ]( TcpConnection::Ptr c )
        {
            c->setMessageCallback(
                [ & ]( TcpConnection::Ptr, Buffer& buf )
                {
                    received += buf.readAsString();
                } );
            c->addCloseCallback(
                [ & ]( TcpConnection::Ptr ) { serverClosed = true; } );
        } );

    // 取一个空闲端口
    int port = freeTcpPort();

    check( "fin server.listen", server.listen( "127.0.0.1", port ) );
    check( "fin server.localAddress",
           server.localAddress().port() == port );

    TcpClient client( loop.get() );
    client.setReconnect( false );
    client.setConnectionCallback(
        [ & ]( TcpConnection::Ptr c )
        {
            // 先发数据再立即 close：FIN 前的最后分片必须被投递（3.2）
            c->send( "fin-tail" );
            c->close();
        } );
    check( "fin client.connect", client.connect( "127.0.0.1", port ) );

    std::thread runner( [ & ]() { loop->run(); } );
    bool ok = waitFor( [ & ]() { return serverClosed.load(); }, 5000 );
    loop->stop();
    runner.join();
    server.stop();

    check( "fin server saw close", ok );
    check( "fin tail data delivered",
           received == "fin-tail",
           "got=[" + received + "]" );
}

// ---- 3.1 SIGPIPE：对已 RST 的 socket 写数据，进程必须存活 ----
static void testTcpSigpipe()
{
    section( "TCP SIGPIPE protection" );

#if defined( _WIN32 )
    skip( "sigpipe test", "Windows 无 SIGPIPE" );
#elif defined( MSG_NOSIGNAL )
    // MSG_NOSIGNAL 必须在发送标志里（Linux/QNX）
    check( "defaultSendFlags has MSG_NOSIGNAL",
           Socket::defaultSendFlags() == MSG_NOSIGNAL );

    yynet::Socket listener( AF_INET, SOCK_STREAM, 0 );
    listener.setReuseAddr();
    check( "sigpipe listener.bind",
           listener.bind( yynet::SocketAddress( "127.0.0.1", 0 ) ) );
    check( "sigpipe listener.listen", listener.listen( 1 ) );

    sockaddr_storage ss {};
    socklen_t ssLen = sizeof( ss );
    ::getsockname( listener.fd(), reinterpret_cast<sockaddr*>( &ss ), &ssLen );
    yynet::SocketAddress ep( reinterpret_cast<sockaddr*>( &ss ), ssLen );

    yynet::Socket client( AF_INET, SOCK_STREAM, 0 );
    check( "sigpipe connect", ::connect( client.fd(), ep.addr(), ep.addrLen() ) == 0 );

    sockaddr_storage peer {};
    socklen_t peerLen = sizeof( peer );
    Socket::FdType srv = ::accept( listener.fd(),
                                   reinterpret_cast<sockaddr*>( &peer ),
                                   &peerLen );
    check( "sigpipe accepted", srv != Socket::kInvalidFd );

    // 服务端带 SO_LINGER{1,0} 关闭 → 发 RST；客户端随后写即触发
    // SIGPIPE 路径：修复后 MSG_NOSIGNAL 使 send 返回 -1 而不是杀进程
    linger lg {};
    lg.l_onoff  = 1;
    lg.l_linger = 0;
    ::setsockopt( srv, SOL_SOCKET, SO_LINGER,
                  reinterpret_cast<const char*>( &lg ), sizeof( lg ) );
    yynettest::fdClose( srv );
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );

    const char data[ 16 ] = "sigpipe-test";
    ssize_t n = ::send( client.fd(), data, sizeof( data ),
                        Socket::defaultSendFlags() );
    // 走到这里进程还活着：SIGPIPE 没有被触发
    check( "write after RST survives (no SIGPIPE)",
           n < 0 && ( errno == EPIPE || errno == ECONNRESET ),
           "n=" + std::to_string( n ) + " errno=" + std::to_string( errno ) );
    client.close();
    listener.close();
#endif
}

// ---- 3.3 connect 失败不得产生假连接 ----
static void testTcpFakeConnect()
{
    section( "TCP fake connect on failure" );

    auto loop = yynettest::makeEventLoop();
    TcpClient client( loop.get() );
    client.setReconnect( false );

    std::atomic<bool> connCbFired { false };
    client.setConnectionCallback(
        [ & ]( TcpConnection::Ptr ) { connCbFired = true; } );

    // 连接一个确定无人监听的端口
    int deadPort = freeTcpPort();

    // 内核行为差异：对 loopback 死端口，非阻塞 connect 可能同步返回
    // ECONNREFUSED（connect() 返回 false），也可能 EINPROGRESS 后经
    // EPOLLERR 异步失败（connect() 返回 true 仅表示已发起）。两者均合法，
    // 真正的验证点是下方三个异步断言（不产生假连接）。
    client.connect( "127.0.0.1", deadPort );

    std::thread runner( [ & ]() { loop->run(); } );
    // 给事件循环时间处理 EPOLLERR|EPOLLOUT
    waitFor( [ & ]() { return false; }, 500 );
    loop->stop();
    runner.join();

    check( "no fake connection cb", !connCbFired.load() );
    check( "isConnected false", !client.isConnected() );
    check( "connection() empty", client.connection() == nullptr );
    client.disconnect();
}

// ---- 3.6 背压：输出/输入缓冲高水位 ----
static void testTcpHighWater()
{
    section( "TCP buffer high water mark" );

    auto loop = yynettest::makeEventLoop();
    TcpServer server( loop.get() );
    // 服务端只收不读：制造慢消费端
    server.setConnectionCallback(
        [ & ]( TcpConnection::Ptr c )
        {
            c->setMessageCallback( []( TcpConnection::Ptr, Buffer& ) {} );
        } );

    int port = freeTcpPort();
    check( "hw server.listen", server.listen( "127.0.0.1", port ) );

    std::atomic<bool> connClosed { false };
    std::atomic<bool> clientConn { false };
    TcpClient client( loop.get() );
    client.setReconnect( false );
    client.setConnectionCallback(
        [ & ]( TcpConnection::Ptr c )
        {
            clientConn = true;
            c->addCloseCallback(
                [ & ]( TcpConnection::Ptr ) { connClosed = true; } );
            // 输出高水位 64KB；灌 4MB，超过后连接应被断开（3.6）
            c->setOutputHighWaterMark( 64 * 1024 );
            std::string chunk( 256 * 1024, 'x' );
            for ( int i = 0; i < 16 && c->isConnected(); ++i )
            {
                c->send( chunk );
            }
        } );
    check( "hw client.connect", client.connect( "127.0.0.1", port ) );

    std::thread runner( [ & ]() { loop->run(); } );

    waitFor( [ & ]() { return clientConn.load(); }, 3000 );

    // 慢消费端（服务端不读）导致 outputBuf_ 超过高水位 → 连接被断开
    bool closed = waitFor(
        [ & ]() { return connClosed.load() || !client.isConnected(); }, 8000 );
    loop->stop();
    runner.join();
    server.stop();

    check( "high water closed connection", closed );
    client.disconnect();
}

// ---- 3.4 断线自动重连 ----
static void testTcpReconnect()
{
    section( "TCP auto reconnect" );

    auto loop = yynettest::makeEventLoop();
    TcpServer server( loop.get() );
    std::atomic<int> conns { 0 };
    server.setConnectionCallback(
        [ & ]( TcpConnection::Ptr c )
        {
            ++conns;
            // 第一个连接立即踢掉，触发客户端自动重连
            if ( conns.load() == 1 )
            {
                c->close();
            }
        } );

    int port = freeTcpPort();
    check( "rc server.listen", server.listen( "127.0.0.1", port ) );

    TcpClient client( loop.get() );
    client.setReconnect( true, 50 );
    check( "rc client.connect", client.connect( "127.0.0.1", port ) );

    std::thread runner( [ & ]() { loop->run(); } );
    bool ok = waitFor( [ & ]() { return conns.load()>= 2; }, 5000 );
    loop->stop();
    runner.join();
    server.stop();
    client.disconnect();

    check( "auto reconnect got 2nd connection", ok,
           "conns=" + std::to_string( conns.load() ) );
}

// ---- 3.5 建连超时 ----
static void testTcpConnectTimeout()
{
    section( "TCP connect timeout" );

    auto loop = yynettest::makeEventLoop();

    // 确定性构造"连接不完成"场景：backlog=1 的监听 + 占位连接（不
    // accept）把未完成队列占满，使新 connect 停留在半连接状态，
    // 200ms 建连超时定时器应把它清理掉。
    yynet::Socket listener( AF_INET, SOCK_STREAM, 0 );
    listener.setReuseAddr();
    listener.bind( yynet::SocketAddress( "127.0.0.1", 0 ) );
    listener.listen( 1 );
    sockaddr_storage ls {};
    socklen_t lsLen = sizeof( ls );
    ::getsockname( listener.fd(), reinterpret_cast<sockaddr*>( &ls ), &lsLen );
    int port =
        yynet::SocketAddress( reinterpret_cast<sockaddr*>( &ls ), lsLen )
            .port();

    // 占位 1：完成握手，占据 accept 队列
    yynet::Socket blocker1( AF_INET, SOCK_STREAM, 0 );
    sockaddr_in d1 {};
    d1.sin_family = AF_INET;
    d1.sin_port   = htons( static_cast<uint16_t>( port ) );
    inet_pton( AF_INET, "127.0.0.1", &d1.sin_addr );
    check( "timeout blocker1 connected",
           ::connect( blocker1.fd(), reinterpret_cast<sockaddr*>( &d1 ),
                      sizeof( d1 ) ) == 0 );
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );

    // 占位 2：非阻塞发起，SYN 停在队列里
    yynet::Socket blocker2( AF_INET, SOCK_STREAM, 0 );
    blocker2.setNonBlocking();
    ::connect( blocker2.fd(), reinterpret_cast<sockaddr*>( &d1 ),
               sizeof( d1 ) );

    TcpClient client( loop.get() );
    client.setReconnect( false );
    client.setConnectTimeout( 200 );

    std::atomic<bool> connCbFired { false };
    client.setConnectionCallback(
        [ & ]( TcpConnection::Ptr ) { connCbFired = true; } );
    client.connect( "127.0.0.1", port );

    std::thread runner( [ & ]() { loop->run(); } );
    waitFor( [ & ]() { return false; }, 1500 );
    loop->stop();
    runner.join();

    if ( connCbFired.load() )
    {
        // 内核没有把队列占满（backlog 语义随实现有差异），握手很快完成，
        // 超时路径未被触发：跳过而非失败
        skip( "connect timeout",
              "内核很快完成握手，超时定时器未抢到窗口" );
    }
    else
    {
        check( "connect timeout cleans state",
               !client.isConnected() && client.connection() == nullptr );
    }
    client.disconnect();
    blocker1.close();
    blocker2.close();
    listener.close();
}


TEST_CASE( "TcpServer / TcpClient / TcpConnection" )
{
    testTcp();
}

TEST_CASE( "TcpConnection FIN tail / SIGPIPE / fake connect / high water / reconnect / timeout" )
{
    testTcpFinTail();
    testTcpSigpipe();
    testTcpFakeConnect();
    testTcpHighWater();
    testTcpReconnect();
    testTcpConnectTimeout();
}
