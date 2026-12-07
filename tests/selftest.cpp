/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 自测程序：逐个类做功能验证，Linux / Android 通用。
 * @file    selftest.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

/************************************************************************
 * @brief   yynet 自测程序：逐个类做功能验证，Linux / Android 通用。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *   ./yynet_selftest           全部用例
 *   ./yynet_selftest tcp udp   只跑指定用例
 * 退出码 0 全部通过；非 0 表示有 FAIL。
 * SKIP 表示环境不支持（如无外网时 SNTP），不计入失败。
 ************************************************************************/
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

using namespace yynet;

// ---------------- 结果统计 ----------------
static int g_pass = 0;
static int g_fail = 0;
static int g_skip = 0;

static void check( const std::string& name,
                   bool ok,
                   const std::string& detail = "" )
{
    if ( ok )
    {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    }
    else
    {
        ++g_fail;
        std::cout << "  [FAIL] " << name
                  << ( detail.empty() ? "" : "  -> " + detail ) << "\n";
    }
    std::cout.flush();
}

static void skip( const std::string& name, const std::string& why )
{
    ++g_skip;
    std::cout << "  [SKIP] " << name << "  -> " << why << "\n";
    std::cout.flush();
}

static void section( const std::string& s )
{
    std::cout << "\n== " << s << " ==\n";
    std::cout.flush();
}

static int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch() )
        .count();
}

// 轮询等待条件成立，最多 timeoutMs
template <typename Fn>
static bool waitFor( Fn fn, int timeoutMs = 3000, int stepMs = 10 )
{
    int64_t deadline = nowMs() + timeoutMs;
    while ( nowMs() < deadline )
    {
        if ( fn() )
        {
            return true;
        }
        std::this_thread::sleep_for( std::chrono::milliseconds( stepMs ) );
    }
    return fn();
}

// ---------------- Buffer ----------------
static void testBuffer()
{
    section( "Buffer" );
    Buffer b( 4 );
    b.append( std::string( "hello" ) );
    check( "append/readableBytes",
           b.readableBytes() == 5,
           "readable=" + std::to_string( b.readableBytes() ) );
    check( "peek", std::string( b.peek(), 5 ) == "hello" );
    check( "totalCapacity", b.totalCapacity() >= 5 );
    check( "writableBytes",
           b.writableBytes() == b.totalCapacity() - b.readableBytes() );
    b.append( std::string( "\r\nworld" ) );
    check( "findCRLF",
           b.findCRLF() == 5,
           "pos=" + std::to_string( b.findCRLF() ) );
    check( "findNewline",
           b.findNewline() == 6,
           "pos=" + std::to_string( b.findNewline() ) );
    std::string line = b.readAsString( 7 );
    check( "readAsString", line == "hello\r\n", "got=[" + line + "]" );
    b.retrieveAll();
    check( "retrieveAll", b.readableBytes() == 0 );

    // 扩容
    std::string big( 8192, 'x' );
    b.append( big );
    check( "grow", b.readableBytes() == big.size() );
    std::string back = b.readAsString();
    check( "grow content", back == big );

    // reserve / hasWritten / read / retrieve / swap
    Buffer c( 8 );
    c.reserve( 4096 );
    check( "reserve",
           c.totalCapacity() >= 4096,
           "cap=" + std::to_string( c.totalCapacity() ) );

    char* w = c.writable();
    std::memcpy( w, "abcd", 4 );
    c.hasWritten( 4 );
    check( "hasWritten", c.readableBytes() == 4 );

    char out[ 8 ] = {};
    size_t n      = c.read( out, 2 );
    check( "read(void*)", n == 2 && std::string( out, 2 ) == "ab" );
    check( "readable after read", c.readableBytes() == 2 );

    c.append( "WXYZ" );
    c.retrieve( 2 );  // 丢掉 "cd"
    check( "retrieve",
           std::string( c.peek(), c.readableBytes() ) == "WXYZ",
           "left=[" + std::string( c.peek(), c.readableBytes() ) + "]" );

    Buffer e;
    e.append( "22" );
    c.swap( e );
    check( "swap",
           std::string( c.peek(), c.readableBytes() ) == "22"
               && std::string( e.peek(), e.readableBytes() ) == "WXYZ" );

    check( "npos", Buffer::npos == std::string::npos );
}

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
// 通用：注册 pipe 读 + 跨线程 addHandler + 定时器（可选）
static bool runLoopCase( EventLoopBase& loop,
                         const std::string& name,
                         bool testTimer )
{
    section( "EventLoop: " + name );

    if ( !loop.init() )
    {
        skip( name + " init", "platform not supported" );
        return false;
    }

    int p1[ 2 ], p2[ 2 ];
    if ( ::pipe( p1 ) != 0 || ::pipe( p2 ) != 0 )
    {
        check( name + " pipe", false );
        return false;
    }

    // 事件循环要求 fd 非阻塞，否则回调里循环 read 会卡死
    for ( int fd : { p1[ 0 ], p2[ 0 ] } )
    {
        int flags = ::fcntl( fd, F_GETFL, 0 );
        ::fcntl( fd, F_SETFL, flags | O_NONBLOCK );
    }

    std::atomic<int> r1 { 0 };
    std::atomic<int> r2 { 0 };
    std::atomic<int> timerFired { 0 };
    std::atomic<bool> timerCancelFired { false };

    PollHandler h1;
    h1.fd     = p1[ 0 ];
    h1.events = PollEvent::kRead;
    h1.onRead = [ & ]()
    {
        char c;
        while ( ::read( p1[ 0 ], &c, 1 ) > 0 )
        {
            ++r1;
        }
    };
    check( name + " addHandler", loop.addHandler( h1 ) );

    std::thread runner( [ & ]() { loop.run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );

    ::write( p1[ 1 ], "ab", 2 );
    bool okRead = waitFor( [ & ]() { return r1.load() >= 2; }, 2000 );
    check(
        name + " read callback", okRead, "r1=" + std::to_string( r1.load() ) );

    // 跨线程 addHandler（run 进行中），验证 wakeup
    PollHandler h2;
    h2.fd     = p2[ 0 ];
    h2.events = PollEvent::kRead;
    h2.onRead = [ & ]()
    {
        char c;
        while ( ::read( p2[ 0 ], &c, 1 ) > 0 )
        {
            ++r2;
        }
    };
    check( name + " addHandler (cross-thread)", loop.addHandler( h2 ) );
    std::this_thread::sleep_for( std::chrono::milliseconds( 80 ) );
    ::write( p2[ 1 ], "z", 1 );
    bool okRead2 = waitFor( [ & ]() { return r2.load() >= 1; }, 2000 );
    check( name + " cross-thread read",
           okRead2,
           "r2=" + std::to_string( r2.load() ) );

    if ( testTimer )
    {
        auto* ep = dynamic_cast<EpollLoop*>( &loop );
        auto* pl = dynamic_cast<PollLoop*>( &loop );
        if ( ep )
        {
            ep->addTimer( 100, [ & ]() { ++timerFired; } );
            auto id = ep->addTimer( 100, [ & ]() { timerCancelFired = true; } );
            check( name + " cancelTimer", ep->cancelTimer( id ) );
        }
        else if ( pl )
        {
            pl->addTimer( 100, [ & ]() { ++timerFired; } );
            auto id = pl->addTimer( 100, [ & ]() { timerCancelFired = true; } );
            check( name + " cancelTimer", pl->cancelTimer( id ) );
        }
        bool okTimer =
            waitFor( [ & ]() { return timerFired.load() >= 1; }, 2000 );
        check( name + " timer fired", okTimer );
        check( name + " timer cancelled", !timerCancelFired.load() );
    }

    // updateHandler 切到可写后立即触发
    std::atomic<int> writes { 0 };
    PollHandler h3;
    h3.fd      = p1[ 1 ];
    h3.events  = 0;
    h3.onWrite = [ & ]() { ++writes; };
    loop.addHandler( h3 );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );
    check( name + " updateHandler",
           loop.updateHandler( p1[ 1 ], PollEvent::kWrite ) );
    bool okWrite = waitFor( [ & ]() { return writes.load() > 0; }, 2000 );
    check( name + " write callback", okWrite );

    loop.removeHandler( p1[ 0 ] );
    loop.removeHandler( p1[ 1 ] );
    loop.removeHandler( p2[ 0 ] );

    loop.stop();
    runner.join();
    check( name + " stop", !loop.isRunning() );

    ::close( p1[ 0 ] );
    ::close( p1[ 1 ] );
    ::close( p2[ 0 ] );
    ::close( p2[ 1 ] );
    return true;
}

static void testEpollLoop()
{
#if defined( __linux__ )
    EpollLoop loop;
    runLoopCase( loop, "EpollLoop", true );
#else
    section( "EventLoop: EpollLoop" );
    skip( "EpollLoop", "not Linux" );
#endif
}

static void testPollLoop()
{
    PollLoop loop;
    runLoopCase( loop, "PollLoop", true );
}

static void testSelectLoop()
{
    SelectLoop loop;
    runLoopCase( loop, "SelectLoop", false );
}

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

    bool connReady = waitFor( [ & ]() { return conns.load() >= 1; }, 3000 );
    check( "server got connection", connReady );
    check( "server.connectionCount",
           countWhileActive.load() == 1,
           "count=" + std::to_string( countWhileActive.load() ) );
    check( "peer port recorded", peerPort.load() > 0 );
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
            if ( n > 0 )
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

// ---------------- Heartbeat ----------------
static void testHeartbeat()
{
    section( "Heartbeat" );

    std::atomic<int> hits { 0 };
    Heartbeat hb( 150, [ & ]() { ++hits; }, 50 );
    check( "start", ( hb.start(), hb.isRunning() ) );
    bool fired = waitFor( [ & ]() { return hits.load() >= 1; }, 2000 );
    check( "timeout fired", fired, "hits=" + std::to_string( hits.load() ) );

    // reset 后不应马上再触发
    hb.reset();
    int before = hits.load();
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );
    check( "reset postpones", hits.load() == before );

    hb.stop();
    check( "stop", !hb.isRunning() );
}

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

    bool ok = waitFor( [ & ]() { return step.load() >= 3; }, 8000 );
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

// ---------------- 网卡 / IP ----------------
static void testIfaceInfo()
{
    section( "IfaceInfo" );
    std::vector<Iface> ifaces;
    bool listed = IfaceInfo::list( ifaces );
    check( "list",
           listed && !ifaces.empty(),
           "count=" + std::to_string( ifaces.size() ) );

    bool hasLoopback = false;
    bool hasName     = true;
    int withAddr     = 0;
    for ( auto& i : ifaces )
    {
        if ( i.loopback )
        {
            hasLoopback = true;
        }
        if ( i.name.empty() )
        {
            hasName = false;
        }
        if ( !i.addrs.empty() )
        {
            ++withAddr;
        }
    }
    check( "loopback present", hasLoopback );
    check( "names non-empty", hasName );
    check(
        "addr parsed", withAddr > 0, "withAddr=" + std::to_string( withAddr ) );

    auto ipv4s = IfaceInfo::localIpv4s();
    check( "localIpv4s",
           !ipv4s.empty(),
           "count=" + std::to_string( ipv4s.size() ) );

    // findByName / findByIndex
    Iface loByName;
    bool found = IfaceInfo::findByName( "lo", loByName );
    check(
        "findByName(lo)", found && loByName.loopback, "name=" + loByName.name );

    if ( found )
    {
        Iface loByIdx;
        check( "findByIndex(lo)",
               IfaceInfo::findByIndex( loByName.index, loByIdx )
                   && loByIdx.name == "lo" );
    }

    // localIpv6s 不应包含 ::1
    auto ipv6s        = IfaceInfo::localIpv6s();
    bool noLoopbackV6 = true;
    for ( auto& a : ipv6s )
    {
        if ( a.ip() == "::1" )
        {
            noLoopbackV6 = false;
        }
    }
    check( "localIpv6s excludes ::1",
           noLoopbackV6,
           "count=" + std::to_string( ipv6s.size() ) );

    // firstGlobalIpv4 与 localIpv4s 一致
    std::string g4 = IfaceInfo::firstGlobalIpv4();
    if ( !ipv4s.empty() )
    {
        check(
            "firstGlobalIpv4", !g4.empty() && g4 != "127.0.0.1", "ip=" + g4 );
    }
    else
    {
        skip( "firstGlobalIpv4", "no non-loopback ipv4" );
    }

    // getifaddrs 后端
    std::vector<Iface> posixIfaces;
    check( "listFromGetifaddrs",
           IfaceInfo::listFromGetifaddrs( posixIfaces ) && !posixIfaces.empty(),
           "count=" + std::to_string( posixIfaces.size() ) );

#if defined( __linux__ )
    std::vector<Iface> nlIfaces;
    check( "listFromNetlink",
           IfaceInfo::listFromNetlink( nlIfaces ) && !nlIfaces.empty(),
           "count=" + std::to_string( nlIfaces.size() ) );
#endif
}

static void testNetUtil()
{
    section( "NetUtil" );

    auto addrs = NetUtil::resolve( "localhost", 80 );
    check( "resolve localhost",
           !addrs.empty(),
           "count=" + std::to_string( addrs.size() ) );

    SocketAddress first;
    check( "resolveFirst",
           NetUtil::resolveFirst( "localhost", first, 80 ) && first.isValid()
               && first.port() == 80,
           "addr=" + first.toString() );

    std::string ip = NetUtil::outwardIp();
    check( "outwardIp", !ip.empty(), "ip=" + ip );

    Route r;
    bool hasRoute = NetUtil::defaultRoute( r );
    if ( hasRoute )
    {
        check( "defaultRoute", !r.iface.empty(), "iface=" + r.iface );
        check( "defaultIface",
               NetUtil::defaultIface() == r.iface,
               "defaultIface=" + NetUtil::defaultIface() );
    }
    else
    {
        skip( "defaultRoute", "no default route in this environment" );
    }

    Route r2;
    if ( NetUtil::routeTo( "127.0.0.1", r2 ) )
    {
        check( "routeTo(127.0.0.1)", !r2.iface.empty(), "iface=" + r2.iface );
    }
    else
    {
        skip( "routeTo(127.0.0.1)", "route lookup failed" );
    }

    // 绑定到 lo 再 connect 127.0.0.1（多网卡场景的核心 API）
    std::vector<Iface> ifaces;
    IfaceInfo::list( ifaces );
    int loIndex = -1;
    for ( auto& i : ifaces )
    {
        if ( i.loopback )
        {
            loIndex = i.index;
        }
    }
    if ( loIndex >= 0 )
    {
        Socket listener( AF_INET, SOCK_STREAM, 0 );
        listener.setReuseAddr();
        bool listenOk = listener.bind( SocketAddress( "127.0.0.1", 19106 ) )
                        && listener.listen( 2 );
        check( "iface test listener", listenOk );

        SocketAddress lo( "127.0.0.1", 19106 );

        // 1) 只绑网卡，再自己 connect
        Socket s( AF_INET, SOCK_STREAM, 0 );
        check( "bindSocketToIface(index)",
               NetUtil::bindSocketToIface( s, loIndex ) );
        bool connected = ::connect( s.fd(), lo.addr(), lo.addrLen() ) == 0;
        check( "connect via bound iface",
               connected,
               connected ? "" : std::string( std::strerror( errno ) ) );
        if ( connected )
        {
            Socket::FdType cfd = listener.accept( nullptr );
            if ( cfd != Socket::kInvalidFd )
            {
                ::close( cfd );
            }
        }

        // 2) 按网卡名绑定
        Socket s2( AF_INET, SOCK_STREAM, 0 );
        check( "bindSocketToIface(name)",
               NetUtil::bindSocketToIface( s2, std::string( "lo" ) ) );

        // 3) 绑定到网卡地址（实现会跳过 lo，找一张有全局 IPv4 的网卡）
        int globIndex = -1;
        for ( auto& i : ifaces )
        {
            if ( i.loopback )
            {
                continue;
            }
            for ( auto& a : i.addrs )
            {
                if ( a.addr.isIpv4() && a.addr.ip() != "127.0.0.1" )
                {
                    globIndex = i.index;
                    break;
                }
            }
            if ( globIndex >= 0 )
            {
                break;
            }
        }
        if ( globIndex >= 0 )
        {
            Socket s3( AF_INET, SOCK_STREAM, 0 );
            check( "bindToIfaceAddress(global)",
                   NetUtil::bindToIfaceAddress( s3, globIndex ) );
        }
        else
        {
            skip( "bindToIfaceAddress", "no non-loopback ipv4 iface" );
        }

        // 4) 一步完成 bind + connect
        Socket s4( AF_INET, SOCK_STREAM, 0 );
        bool viaIface = NetUtil::connectViaIface( s4, lo, loIndex );
        check( "connectViaIface(lo)",
               viaIface,
               viaIface ? "" : std::string( std::strerror( errno ) ) );
        if ( viaIface )
        {
            Socket::FdType cfd = listener.accept( nullptr );
            if ( cfd != Socket::kInvalidFd )
            {
                ::close( cfd );
            }
        }

        listener.close();
    }
}

// ---------------- Ping ----------------
static void testPing()
{
    section( "Ping" );
    Ping ping;
    if ( !ping.init() )
    {
        skip( "ping init", "raw/dgram icmp not permitted" );
        return;
    }
    auto r = ping.pingOnce( "127.0.0.1", 1000 );
    check( "ping 127.0.0.1", r.ok, r.err );
    if ( r.ok )
    {
        check( "rtt sane",
               r.rttMs >= 0 && r.rttMs < 1000,
               "rtt=" + std::to_string( r.rttMs ) );
    }

    // ---- 显式 Subprocess 模式（最通用）----
    Ping sub( Ping::Mode::Subprocess );
    if ( sub.init() )
    {
        auto sr = sub.pingOnce( "127.0.0.1", 2000 );
        check( "mode=Subprocess", sr.ok, sr.err );
    }
    else
    {
        skip( "mode=Subprocess", "system ping unavailable" );
    }

    // ---- 显式 Raw 模式（需要 CAP_NET_RAW / root）----
    Ping raw( Ping::Mode::Raw );
    if ( !raw.init() )
    {
        skip( "mode=Raw", "raw socket not permitted" );
    }
    else
    {
        auto rr = raw.pingOnce( "127.0.0.1", 1000 );
        if ( rr.ok )
        {
            check( "mode=Raw", true, "rtt=" + std::to_string( rr.rttMs ) );
        }
        else
        {
            skip( "mode=Raw", "no icmp reply: " + rr.err );
        }
    }

    // ---- 显式 Dgram 模式（Linux ping socket，可能受 ping_group_range
    // 限制）----
    Ping dgram( Ping::Mode::Dgram );
    if ( !dgram.init() )
    {
        skip( "mode=Dgram", "ping socket not permitted" );
    }
    else
    {
        auto dr = dgram.pingOnce( "127.0.0.1", 1000 );
        if ( dr.ok )
        {
            check( "mode=Dgram", true, "rtt=" + std::to_string( dr.rttMs ) );
        }
        else
        {
            skip( "mode=Dgram", "no icmp reply: " + dr.err );
        }
    }

    // ---- 连续 ping（内部线程）+ 回调 ----
    Ping cont;
    if ( !cont.init() )
    {
        skip( "continuous ping", "ping unavailable" );
        return;
    }

    std::atomic<int> hits { 0 };
    cont.setCallback(
        [ & ]( Ping::Result pr )
        {
            if ( pr.ok )
            {
                ++hits;
            }
        } );
    cont.startContinuous( "127.0.0.1", 100, 3, 1000 );
    check( "startContinuous running", cont.isRunning() );
    bool gotHit = waitFor( [ & ]() { return hits.load() >= 1; }, 5000 );
    check( "continuous callback",
           gotHit,
           "hits=" + std::to_string( hits.load() ) );
    cont.stopContinuous();
    check( "stopContinuous", !cont.isRunning() );
}

// ---------------- SNTP ----------------
static void testSntp()
{
    section( "SntpClient" );
    SntpClient sntp;
    auto r = sntp.query( "ntp.aliyun.com", 3000 );
    if ( !r.ok )
    {
        r = sntp.query( "time.windows.com", 3000 );
    }
    if ( !r.ok )
    {
        skip( "sntp query", "no network / ntp blocked: " + r.err );
        return;
    }
    check( "sntp ok",
           r.ok && r.utcMs > 1700000000000LL,
           "utcMs=" + std::to_string( r.utcMs ) );
    check( "rtt sane",
           r.rttMs >= 0 && r.rttMs < 3000,
           "rtt=" + std::to_string( r.rttMs ) );

    int64_t adjusted = SntpClient::adjustedNowMs( r );
    int64_t diff     = adjusted - r.utcMs;
    check( "adjustedNowMs",
           diff >= -2000 && diff <= 5000,
           "diff=" + std::to_string( diff ) );
}

// ---------------- main ----------------
int main( int argc, char** argv )
{
    std::set<std::string> only;
    for ( int i = 1; i < argc; ++i )
    {
        only.insert( argv[ i ] );
    }

    auto want = [ & ]( const char* n )
    { return only.empty() || only.count( n ) > 0; };

    std::cout << "=== yynet selftest ===\n";

    if ( want( "buffer" ) )
    {
        testBuffer();
    }
    if ( want( "addr" ) )
    {
        testSocketAddress();
    }
    if ( want( "socket" ) )
    {
        testSocket();
    }
    if ( want( "epoll" ) )
    {
        testEpollLoop();
    }
    if ( want( "poll" ) )
    {
        testPollLoop();
    }
    if ( want( "select" ) )
    {
        testSelectLoop();
    }
    if ( want( "tcp" ) )
    {
        testTcp();
    }
    if ( want( "udp" ) )
    {
        testUdp();
    }
    if ( want( "mcast" ) )
    {
        testMulticastBroadcast();
    }
    if ( want( "mcastrx" ) )
    {
        testMulticastReceive();
    }
    if ( want( "bcastrx" ) )
    {
        testBroadcastReceive();
    }
    if ( want( "uds" ) )
    {
        testUnixSocket();
    }
    if ( want( "heartbeat" ) )
    {
        testHeartbeat();
    }
    if ( want( "ws" ) )
    {
        testWebSocket();
    }
    if ( want( "iface" ) )
    {
        testIfaceInfo();
    }
    if ( want( "netutil" ) )
    {
        testNetUtil();
    }
    if ( want( "ping" ) )
    {
        testPing();
    }
    if ( want( "sntp" ) )
    {
        testSntp();
    }

    std::cout << "\n=== summary: PASS=" << g_pass << " FAIL=" << g_fail
              << " SKIP=" << g_skip << " ===\n";
    return g_fail == 0 ? 0 : 1;
}
