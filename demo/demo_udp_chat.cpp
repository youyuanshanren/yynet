/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   UDP 回显 demo
 * @file    demo_udp_chat.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

/************************************************************************
 * @brief   UDP 回显 demo
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
#include <atomic>
#include <iostream>
#include <thread>

#include "yynet/epoll_loop.h"
#include "yynet/udp_client.h"
#include "yynet/udp_server.h"

int main()
{
    yynet::EventLoop loop;
    if ( !loop.init() )
    {
        return 1;
    }

    yynet::UdpServer server( &loop );
    yynet::UdpClient client( &loop );

    server.setRecvCallback(
        [ & ]( const char* data, size_t len, const yynet::SocketAddress& from )
        {
            std::string msg( data, len );
            std::cout << "[server] from " << from.toString() << ": " << msg
                      << "\n";
            server.sendTo( msg, from );
        } );
    server.bind( "127.0.0.1", 9001 );

    std::atomic<bool> got { false };
    client.setRecvCallback(
        [ & ]( const char* data, size_t len, const yynet::SocketAddress& from )
        {
            std::string msg( data, len );
            std::cout << "[client] from " << from.toString() << ": " << msg
                      << "\n";
            got = true;
            loop.stop();
        } );

    // 先 bind 本地任意端口，然后 connect 对端
    client.bind( "127.0.0.1", 0 );
    client.connect( yynet::SocketAddress( "127.0.0.1", 9001 ) );

    client.send( "udp hello" );

    std::thread t( [ & ]() { loop.run(); } );
    int seconds = 0;
    while ( !got && seconds < 10 )
    {
        std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) );
        seconds++;
    }
    if ( !got )
    {
        loop.stop();
    }
    t.join();

    server.stop();
    client.stop();
    std::cout << "done\n";
    return 0;
}
