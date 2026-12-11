/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   demo_event_loop.cpp —— 同一个 TCP echo server，三种 EventLoop 实现
 * @file    demo_event_loop.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

// demo_event_loop.cpp —— 同一个 TCP echo server，三种 EventLoop 实现
//
// 用法：
//   ./demo_event_loop epoll     (Linux 默认，Windows 不可用)
//   ./demo_event_loop poll      (POSIX poll / Windows WSAPoll)
//   ./demo_event_loop select    (跨平台 select)
//
// 业务代码只依赖 EventLoopBase，换实现只改 main 里一行。
//
//   ┌────────┬───────────────┬──────────────┬────────────────────────┐
//   │        │ fd 规模        │ 每次轮询成本  │ 适用场景                │
//   ├────────┼───────────────┼──────────────┼────────────────────────┤
//   │ epoll  │ 10k+          │ O(就绪数)     │ Linux 主力 / C10K      │
//   │ poll   │ 几百 ~ 几千     │ O(N)          │ QNX / macOS / 小型服务 │
//   │ select │ <= FD_SETSIZE │ O(N)+memcpy   │ 跨平台最宽 / 退化      │
//   └────────┴───────────────┴──────────────┴────────────────────────┘

#include <atomic>
#include <csignal>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>

#if !defined( _WIN32 )
#include <unistd.h>
#endif

#include "yynet/epoll_loop.h"
#include "yynet/event_loop.h"
#include "yynet/poll_loop.h"
#include "yynet/select_loop.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

using namespace yynet;

static EventLoopBase* g_loop = nullptr;

static void onSignal( int )
{
    if ( g_loop )
    {
        g_loop->stop();
    }
}

class EchoServer
{
public:
    struct Conn
    {
        Socket sock;
        std::atomic<bool> closed { false };
    };

    EchoServer( EventLoopBase& loop, int port )
        : loop_( loop )
        , listenSock_( AF_INET, SOCK_STREAM, 0 )
    {
        if ( !listenSock_.setReuseAddr() )
        {
            return;
        }
        if ( !listenSock_.bind( SocketAddress( "0.0.0.0", port ) ) )
        {
            return;
        }
        if ( !listenSock_.listen( 16 ) )
        {
            return;
        }
        listenSock_.setNonBlocking();

        PollHandler h;
        h.fd     = listenSock_.fd();
        h.events = PollEvent::kRead;
        h.onRead = [ this ]() { acceptAll(); };
        loop_.addHandler( h );
    }

    bool ok() const { return listenSock_.isValid(); }

private:
    void acceptAll()
    {
        while ( true )
        {
            SocketAddress peer;
            Socket::FdType fd = listenSock_.accept( &peer );
            if ( fd == Socket::kInvalidFd )
            {
                break;
            }

            auto c  = std::make_shared<Conn>();
            c->sock = Socket( fd );
            c->sock.setNonBlocking();

            PollHandler h;
            h.fd      = fd;
            h.events  = PollEvent::kRead;
            h.onRead  = [ this, c ]() { echoOnce( *c ); };
            h.onClose = [ this, c ]() { closeConn( *c ); };
            h.onError = [ this, c ]() { closeConn( *c ); };

            loop_.addHandler( h );
            conns_[ fd ] = c;
        }
    }

    void echoOnce( Conn& c )
    {
        char buf[ 4096 ];
        // recv/send 在 Windows 与 POSIX 上都是标准套接字接口
        ssize_t n = ::recv( c.sock.fd(), buf, sizeof( buf ), 0 );
        if ( n > 0 )
        {
            size_t off = 0;
            while ( off < static_cast<size_t>( n ) )
            {
                ssize_t w = ::send( c.sock.fd(),
                                    buf + off,
                                    static_cast<int>( static_cast<size_t>( n )
                                                     - off ),
                                    0 );
                if ( w <= 0 )
                {
                    return;
                }
                off += static_cast<size_t>( w );
            }
        }
        else if ( n == 0 )
        {
            closeConn( c );
        }
    }

    void closeConn( Conn& c )
    {
        if ( c.closed.exchange( true ) )
        {
            return;
        }
        loop_.removeHandler( c.sock.fd() );
        conns_.erase( c.sock.fd() );
    }

    EventLoopBase& loop_;
    Socket listenSock_;
    std::unordered_map<Socket::FdType, std::shared_ptr<Conn>> conns_;
};

int main( int argc, char** argv )
{
#if defined( __linux__ )
    // Linux 默认 epoll；其它平台默认 poll（Windows 走 WSAPoll）
    const char* name = ( argc > 1 ) ? argv[ 1 ] : "epoll";
#else
    const char* name = ( argc > 1 ) ? argv[ 1 ] : "poll";
#endif
    const int port = 9000;

    std::unique_ptr<EventLoopBase> loop;
    std::string backend;

    if ( std::strcmp( name, "poll" ) == 0 )
    {
        auto p = std::make_unique<PollLoop>();
        if ( !p->init() )
        {
            std::cerr << "poll init failed\n";
            return 1;
        }
        loop    = std::move( p );
        backend = "poll";
    }
    else if ( std::strcmp( name, "select" ) == 0 )
    {
        loop    = std::make_unique<SelectLoop>();
        backend = "select";
#if defined( __linux__ )
    }
    else
    {
        auto e = std::make_unique<EpollLoop>();
        if ( !e->init() )
        {
            std::cerr << "epoll init failed\n";
            return 1;
        }
        loop    = std::move( e );
        backend = "epoll";
#else
    }
    else
    {
        std::cerr << "epoll is only available on Linux, fallback to select\n";
        loop    = std::make_unique<SelectLoop>();
        backend = "select (fallback)";
#endif
    }

    EchoServer server( *loop, port );
    if ( !server.ok() )
    {
        std::cerr << "listen 0.0.0.0:" << port << " failed\n";
        return 1;
    }

    std::cout << "=== demo_event_loop ===\n"
              << "  backend : " << backend << "\n"
              << "  listen  : 0.0.0.0:" << port << "\n"
              << "  test    : echo hello | nc -q1 127.0.0.1 " << port << "\n"
              << "  quit    : Ctrl-C\n"
              << std::flush;

    g_loop = loop.get();
    std::signal( SIGINT, onSignal );
    std::signal( SIGTERM, onSignal );

    loop->run();
    std::cout << "=== exit ===\n";
    return 0;
}
