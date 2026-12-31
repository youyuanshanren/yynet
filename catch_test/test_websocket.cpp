/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：WebSocket
 * @file    test_websocket.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * @remarks 由 test_yynet.cpp 拆分而来；公共断言辅助见 test_helpers.h。
 * @remarks 另含基于原始 socket 字节流的协议健壮性用例（掩码 / 分片 /
 *          畸形帧 / 控制帧合规 / Sec-WebSocket-Accept 校验），全部使用
 *          库内服务端自连，不依赖第三方实现。
 * ************************************************************************/

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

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

// ---------------- WebSocket ----------------
static void testWebSocket()
{
    section( "WsServer / WsClient" );

    auto loop = yynettest::makeEventLoop();
    if ( !loop )
    {
        check( "loop init", false );
        return;
    }

    WsServer server( loop.get() );
    WsClient client( loop.get() );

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
    // 注意：客户端发出的帧现在按 RFC 6455 §5.1 强制掩码，服务端会校验
    // mask 位——这条链路不再是"两端都不 mask"的假绿。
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
                loop->stop();
            }
        } );

    check( "client.connect", client.connect( "127.0.0.1", 19105 ) );

    std::thread runner( [ & ]() { loop->run(); } );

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
        loop->stop();
    }
    runner.join();
    client.disconnect();
    server.stop();
}

// ---------------- 原始字节流测试辅助（绕过库实现，直接按 RFC 6455 构造帧） ----------------
#if !defined( _WIN32 )
namespace wsrawtest {

// 建立到 127.0.0.1:port 的阻塞 TCP 连接（收发均带超时）
inline int rawConnect( int port )
{
    int fd = ::socket( AF_INET, SOCK_STREAM, 0 );
    if ( fd < 0 )
    {
        return -1;
    }
    sockaddr_in addr {};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons( static_cast<uint16_t>( port ) );
    addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    if ( ::connect( fd, reinterpret_cast<sockaddr*>( &addr ), sizeof( addr ) ) != 0 )
    {
        ::close( fd );
        return -1;
    }
    timeval tv { 1, 0 };  // 单次 recv/send 最多阻塞 1s，外层用预算控制总时长
    ::setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) );
    ::setsockopt( fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof( tv ) );
    return fd;
}

inline bool rawSend( int fd, const std::string& data )
{
    size_t off = 0;
    while ( off < data.size() )
    {
        ssize_t n = ::send( fd, data.data() + off, data.size() - off,
#if defined( MSG_NOSIGNAL )
                            MSG_NOSIGNAL );
#else
                            0 );
#endif
        if ( n <= 0 )
        {
            if ( errno == EINTR )
            {
                continue;
            }
            return false;
        }
        off += static_cast<size_t>( n );
    }
    return true;
}

// 读直到包含 pat（或对端关闭/超时），返回累计收到的数据
inline std::string rawRecvUntil( int fd, const std::string& pat, int budgetMs )
{
    std::string all;
    char buf[ 4096 ];
    int64_t deadline = nowMs() + budgetMs;
    while ( nowMs() < deadline )
    {
        ssize_t n = ::recv( fd, buf, sizeof( buf ), 0 );
        if ( n > 0 )
        {
            all.append( buf, static_cast<size_t>( n ) );
            if ( !pat.empty() && all.find( pat ) != std::string::npos )
            {
                break;
            }
            continue;
        }
        if ( n == 0 )
        {
            break;  // 对端关闭
        }
        if ( errno == EINTR )
        {
            continue;
        }
        break;  // EAGAIN（本轮超时）或其他错误
    }
    return all;
}

// 等待服务端断开连接（读到 EOF）；期间收到的数据写入 collected
inline bool rawWaitClosed( int fd, int budgetMs, std::string* collected = nullptr )
{
    std::string all;
    char buf[ 2048 ];
    int64_t deadline = nowMs() + budgetMs;
    bool closed      = false;
    while ( nowMs() < deadline )
    {
        ssize_t n = ::recv( fd, buf, sizeof( buf ), 0 );
        if ( n > 0 )
        {
            all.append( buf, static_cast<size_t>( n ) );
            continue;
        }
        if ( n == 0 )
        {
            closed = true;
            break;
        }
        if ( errno == EINTR )
        {
            continue;
        }
        break;
    }
    if ( collected )
    {
        *collected = all;
    }
    return closed || all.find( '\x88' ) != std::string::npos;
}

// 构造一帧（测试自带的独立编码实现，与服务端实现互为对拍）
inline std::string wsFrame( uint8_t opcode,
                            const std::string& payload,
                            bool mask,
                            bool fin = true )
{
    std::string out;
    out.push_back( static_cast<char>( ( fin ? 0x80 : 0x00 ) | ( opcode & 0x0F ) ) );
    size_t  plen    = payload.size();
    uint8_t lenByte = mask ? 0x80 : 0x00;
    if ( plen < 126 )
    {
        out.push_back( static_cast<char>( lenByte | plen ) );
    }
    else if ( plen <= 0xFFFF )
    {
        out.push_back( static_cast<char>( lenByte | 126 ) );
        out.push_back( static_cast<char>( ( plen >> 8 ) & 0xFF ) );
        out.push_back( static_cast<char>( plen & 0xFF ) );
    }
    else
    {
        out.push_back( static_cast<char>( lenByte | 127 ) );
        for ( int i = 7; i >= 0; --i )
        {
            out.push_back( static_cast<char>( ( plen >> ( i * 8 ) ) & 0xFF ) );
        }
    }
    if ( mask )
    {
        const char m[ 4 ] = { '\x11', '\x22', '\x33', '\x44' };
        out.append( m, 4 );
        for ( size_t i = 0; i < plen; ++i )
        {
            out.push_back( static_cast<char>( payload[ i ] ^ m[ i % 4 ] ) );
        }
    }
    else
    {
        out += payload;
    }
    return out;
}

// 合规握手请求（key 为 RFC 6455 §1.3 示例值：16 字节的 base64）
inline std::string wsHandshakeRequest( const std::string& version = "13" )
{
    std::string req;
    req += "GET / HTTP/1.1\r\n";
    req += "Host: 127.0.0.1\r\n";
    req += "Upgrade: websocket\r\n";
    req += "Connection: Upgrade\r\n";
    req += "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n";
    req += "Sec-WebSocket-Version: " + version + "\r\n";
    req += "\r\n";
    return req;
}

}  // namespace wsrawtest

// 服务端协议错误对应的 Close 帧字节（服务端帧不掩码：0x88 0x02 code 大端）
static const std::string kCloseFrame1002 = std::string( "\x88\x02\x03\xea", 4 );
static const std::string kCloseFrame1009 = std::string( "\x88\x02\x03\xf1", 4 );
#endif  // !_WIN32

// ---------------- 协议健壮性（原始字节流） ----------------
static void testWsProtocol()
{
#if defined( _WIN32 )
    skip( "ws raw protocol tests", "仅 POSIX 原始 socket" );
#else
    section( "WsServer 协议健壮性（原始字节流）" );

    auto loop = yynettest::makeEventLoop();
    if ( !loop )
    {
        check( "loop init", false );
        return;
    }

    WsServer server( loop.get() );
    server.setMessageCallback(
        []( WsConnection::Ptr c, WsConnection::Opcode op, const std::string& msg )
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
    check( "server.listen", server.listen( 19115 ) );

    std::thread runner( [ & ]() { loop->run(); } );

    namespace raw = wsrawtest;

    // a) 合规握手（GET / Upgrade / Connection / Version:13 / Key）应得到 101
    {
        int fd = raw::rawConnect( 19115 );
        check( "raw connect", fd >= 0 );
        check( "raw handshake send", raw::rawSend( fd, raw::wsHandshakeRequest() ) );
        std::string resp = raw::rawRecvUntil( fd, "\r\n\r\n", 3000 );
        check( "server 101 + accept header",
               resp.find( "101" ) != std::string::npos &&
                   resp.find( "Sec-WebSocket-Accept" ) != std::string::npos,
               resp.substr( 0, 60 ) );
        ::close( fd );
    }

    // b) Sec-WebSocket-Version != 13 -> 400
    {
        int fd = raw::rawConnect( 19115 );
        raw::rawSend( fd, raw::wsHandshakeRequest( "8" ) );
        std::string resp = raw::rawRecvUntil( fd, "\r\n\r\n", 3000 );
        check( "bad version -> 400",
               resp.find( "400" ) != std::string::npos,
               resp.substr( 0, 60 ) );
        ::close( fd );
    }

    // c) 非 GET 方法 -> 400
    {
        int fd = raw::rawConnect( 19115 );
        std::string req = raw::wsHandshakeRequest();
        req.replace( 0, 4, "POST" );
        raw::rawSend( fd, req );
        std::string resp = raw::rawRecvUntil( fd, "\r\n\r\n", 3000 );
        check( "non-GET -> 400",
               resp.find( "400" ) != std::string::npos,
               resp.substr( 0, 60 ) );
        ::close( fd );
    }

    // d) 分片消息（FIN=0 文本 + FIN=1 Continuation）正确重组
    {
        int fd = raw::rawConnect( 19115 );
        raw::rawSend( fd, raw::wsHandshakeRequest() );
        raw::rawRecvUntil( fd, "\r\n\r\n", 3000 );
        std::string data =
            raw::wsFrame( 0x1, "hel", true, false ) +  // 文本分片，FIN=0
            raw::wsFrame( 0x0, "lo", true, true );     // Continuation，FIN=1
        raw::rawSend( fd, data );
        std::string echo = raw::rawRecvUntil( fd, "ws:hello", 3000 );
        check( "fragmented message reassembled",
               echo.find( "ws:hello" ) != std::string::npos,
               echo.substr( 0, 40 ) );
        ::close( fd );
    }

    // e) 未掩码的客户端帧必须被服务端拒绝（RFC 6455 §5.1 -> Close 1002）
    {
        int fd = raw::rawConnect( 19115 );
        raw::rawSend( fd, raw::wsHandshakeRequest() );
        raw::rawRecvUntil( fd, "\r\n\r\n", 3000 );
        raw::rawSend( fd, raw::wsFrame( 0x1, "no-mask", false, true ) );
        std::string got;
        bool closed = raw::rawWaitClosed( fd, 3000, &got );
        check( "unmasked client frame rejected", closed );
        check( "unmasked frame -> close 1002",
               got.find( kCloseFrame1002 ) != std::string::npos );
        ::close( fd );
    }

    // f) 64 位长度最高位为 1 的畸形帧被拒绝（防整数回绕）
    {
        int fd = raw::rawConnect( 19115 );
        raw::rawSend( fd, raw::wsHandshakeRequest() );
        raw::rawRecvUntil( fd, "\r\n\r\n", 3000 );
        std::string bad;
        bad.push_back( '\x81' );                // FIN=1 opcode=1
        bad.push_back( '\xff' );                // MASK=1 len7=127
        bad.push_back( '\x80' );                // 64 位长度最高位必须为 0
        bad.append( 7, '\x00' );
        bad.append( 4, '\x55' );                // 掩码占位
        raw::rawSend( fd, bad );
        std::string got;
        bool closed = raw::rawWaitClosed( fd, 3000, &got );
        check( "msb-set 64-bit length rejected", closed );
        check( "msb-set length -> close 1002",
               got.find( kCloseFrame1002 ) != std::string::npos );
        ::close( fd );
    }

    // g) 控制帧 payload > 125 被拒绝（RFC 6455 §5.5）
    {
        int fd = raw::rawConnect( 19115 );
        raw::rawSend( fd, raw::wsHandshakeRequest() );
        raw::rawRecvUntil( fd, "\r\n\r\n", 3000 );
        raw::rawSend( fd, raw::wsFrame( 0x9, std::string( 200, 'x' ), true ) );
        std::string got;
        bool closed = raw::rawWaitClosed( fd, 3000, &got );
        check( "oversize control frame rejected", closed );
        check( "oversize control -> close 1002",
               got.find( kCloseFrame1002 ) != std::string::npos );
        ::close( fd );
    }

    // h) 正常关闭：服务端回显 Close 状态码（2 字节大端）后断开
    {
        int fd = raw::rawConnect( 19115 );
        raw::rawSend( fd, raw::wsHandshakeRequest() );
        raw::rawRecvUntil( fd, "\r\n\r\n", 3000 );
        std::string payload;
        payload.push_back( '\x03' );  // 1000 = 0x03E8，大端
        payload.push_back( '\xe8' );
        payload += "bye";
        raw::rawSend( fd, raw::wsFrame( 0x8, payload, true ) );
        std::string got = raw::rawRecvUntil( fd, kCloseFrame1002.substr( 0, 2 ), 3000 );
        check( "close code echoed big-endian 1000",
               got.find( std::string( "\x88\x02\x03\xe8", 4 ) ) != std::string::npos );
        ::close( fd );
    }

    loop->stop();
    runner.join();
    server.stop();
#endif
}

// ---------------- 最大消息大小限制 ----------------
static void testWsMaxMessageSize()
{
#if defined( _WIN32 )
    skip( "ws max message size test", "仅 POSIX 原始 socket" );
#else
    section( "WsServer 最大消息限制" );

    auto loop = yynettest::makeEventLoop();
    if ( !loop )
    {
        check( "loop init", false );
        return;
    }

    WsServer server( loop.get() );
    server.setMaxMessageSize( 64 );  // 上限 64 字节
    check( "server.listen", server.listen( 19116 ) );

    std::thread runner( [ & ]() { loop->run(); } );

    int fd = wsrawtest::rawConnect( 19116 );
    wsrawtest::rawSend( fd, wsrawtest::wsHandshakeRequest() );
    wsrawtest::rawRecvUntil( fd, "\r\n\r\n", 3000 );

    // 发送 100 字节的二进制帧（掩码合规），应被 1009 拒绝并断开
    wsrawtest::rawSend( fd, wsrawtest::wsFrame( 0x2, std::string( 100, 'b' ), true ) );
    std::string got;
    bool closed = wsrawtest::rawWaitClosed( fd, 3000, &got );
    check( "oversize frame closed", closed );
    check( "oversize frame -> close 1009",
           got.find( kCloseFrame1009 ) != std::string::npos );
    ::close( fd );

    loop->stop();
    runner.join();
    server.stop();
#endif
}

// ---------------- 客户端校验 Sec-WebSocket-Accept ----------------
static void testWsClientAccept()
{
#if defined( _WIN32 )
    skip( "ws client accept verify test", "仅 POSIX 原始 socket" );
#else
    section( "WsClient 校验 Sec-WebSocket-Accept" );

    auto loop = yynettest::makeEventLoop();
    if ( !loop )
    {
        check( "loop init", false );
        return;
    }

    // 假服务端：接受连接后回一个 Sec-WebSocket-Accept 错误的 101
    yynet::Socket lsn( AF_INET, SOCK_STREAM, 0 );
    lsn.setReuseAddr();
    check( "fake server bind", lsn.bind( yynet::SocketAddress( "127.0.0.1", 19117 ) ) );
    check( "fake server listen", lsn.listen( 4 ) );
    lsn.setNonBlocking();
    int port = 0;
    {
        sockaddr_storage ss {};
        socklen_t        sl = sizeof( ss );
        if ( ::getsockname( lsn.fd(), reinterpret_cast<sockaddr*>( &ss ), &sl ) == 0 )
        {
            port = ntohs( reinterpret_cast<sockaddr_in*>( &ss )->sin_port );
        }
    }
    check( "fake server port", port > 0 );

    WsClient client( loop.get() );
    std::atomic<int> connected { 0 };
    client.setConnectedCallback(
        [ & ]( WsConnection::Ptr )
        { connected = 1; } );  // accept 错误时不应触发
    check( "client.connect", client.connect( "127.0.0.1", port ) );

    std::thread runner( [ & ]() { loop->run(); } );

    int cfd = yynet::Socket::kInvalidFd;
    waitFor( [ & ]()
             {
                 cfd = lsn.accept();
                 return cfd != yynet::Socket::kInvalidFd;
             },
             3000 );
    check( "fake server accepted", cfd != yynet::Socket::kInvalidFd );

    std::string req = wsrawtest::rawRecvUntil( cfd, "\r\n\r\n", 3000 );
    check( "client sends Sec-WebSocket-Version: 13",
           req.find( "Sec-WebSocket-Version: 13" ) != std::string::npos );
    check( "client sends Sec-WebSocket-Key",
           req.find( "Sec-WebSocket-Key: " ) != std::string::npos );

    // 回一个 accept 错误的 101：客户端必须拒绝握手并断开
    std::string resp =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: AAAAAAAAAAAAAAAAAAAAAAAAAAA=\r\n"
        "\r\n";
    wsrawtest::rawSend( cfd, resp );

    std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) );
    check( "connectedCb_ not fired on bad accept", connected.load() == 0 );
    auto ws = client.connection();
    check( "client not handshaked on bad accept",
           ws && !ws->isHandshaked() );
    check( "client closed bad-accept connection",
           ws && ws->tcp() && !ws->tcp()->isConnected() );

    loop->stop();
    runner.join();
    ::close( cfd );
    client.disconnect();
#endif
}

TEST_CASE( "WsServer / WsClient" )
{
    testWebSocket();
}

#if !defined( _WIN32 )
TEST_CASE( "WsServer protocol robustness (raw)" )
{
    testWsProtocol();
}

TEST_CASE( "WsServer max message size" )
{
    testWsMaxMessageSize();
}
#endif

TEST_CASE( "WsClient Sec-WebSocket-Accept" )
{
    testWsClientAccept();
}
