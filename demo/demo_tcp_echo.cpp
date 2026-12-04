/************************************************************************
 * @brief   TCP 回显 demo：一个进程里起 server 和 client，client 发消息，
 *          server 原样回，client 收到后退出。
 * @file    demo_tcp_echo.cpp
 * @date    2026-12-04
 ************************************************************************/
#include "yynet/epoll_loop.h"
#include "yynet/tcp_client.h"
#include "yynet/tcp_server.h"

#include <atomic>
#include <csignal>
#include <iostream>
#include <thread>

int main()
{
    yynet::EventLoop loop;
    if ( !loop.init() )
    {
        std::cerr << "epoll 不可用，尝试 SelectLoop...\n";
        return 1;
    }

    yynet::TcpServer server( &loop );
    yynet::TcpClient client( &loop );

    // server：回显
    server.setConnectionCallback( []( yynet::TcpConnection::Ptr c ) {
        std::cout << "[server] 新连接: " << c->peerAddress().toString() << "\n";
        c->setMessageCallback( []( yynet::TcpConnection::Ptr cc, yynet::Buffer& buf ) {
            std::string msg = buf.readAsString();
            std::cout << "[server] recv: " << msg << "\n";
            cc->send( msg );
        } );
    } );

    if ( !server.listen( "127.0.0.1", 9000 ) )
    {
        std::cerr << "server listen failed\n";
        return 1;
    }

    std::atomic<bool> gotReply { false };
    client.setConnectionCallback( [&]( yynet::TcpConnection::Ptr c ) {
        std::cout << "[client] 连上了\n";
        c->send( "hello yynet!" );
        c->setMessageCallback( [&]( yynet::TcpConnection::Ptr cc, yynet::Buffer& buf ) {
            std::string msg = buf.readAsString();
            std::cout << "[client] recv echo: " << msg << "\n";
            gotReply = true;
            loop.stop();
        } );
    } );

    client.connect( "127.0.0.1", 9000 );

    // 起一个线程运行 loop；主线程等 gotReply 后 stop loop
    std::thread t( [&]() { loop.run(); } );

    int seconds = 0;
    while ( !gotReply && seconds < 10 )
    {
        std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) );
        seconds++;
    }

    if ( !gotReply )
    {
        std::cerr << "超时未收到 echo\n";
        loop.stop();
    }

    t.join();
    server.stop();
    client.disconnect();

    std::cout << "done\n";
    return 0;
}
