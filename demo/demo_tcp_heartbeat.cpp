/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   TCP + 心跳 demo：client 连 server 成功后，每隔 1s 发一次
 * @file    demo_tcp_heartbeat.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

/************************************************************************
 * @brief   TCP + 心跳 demo：client 连 server 成功后，每隔 1s 发一次
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          "ping"，server 收到后 reset 自己的 Heartbeat；若 3s 没
 *          收到 ping，server 的 Heartbeat 触发 timeout，打印并关闭
 *          连接。
 ************************************************************************/
#include <atomic>
#include <iostream>
#include <thread>

#include "yynet/epoll_loop.h"
#include "yynet/heartbeat.h"
#include "yynet/tcp_client.h"
#include "yynet/tcp_server.h"

int main()
{
    yynet::EventLoop loop;
    if ( !loop.init() )
    {
        return 1;
    }

    yynet::TcpServer server( &loop );
    yynet::TcpClient client( &loop );

    server.setConnectionCallback(
        [ & ]( yynet::TcpConnection::Ptr c )
        {
            std::cout << "[server] new connection\n";

            // 每个连接自己的心跳（3s 内没有任何数据就认为超时）
            auto hb = std::make_shared<yynet::Heartbeat>(
                3000,
                [ c ]()
                {
                    std::cout << "[server] heartbeat timeout, closing\n";
                    c->close();
                } );
            hb->start();

            c->setMessageCallback(
                [ hb ]( yynet::TcpConnection::Ptr /*cc*/, yynet::Buffer& buf )
                {
                    std::string msg = buf.readAsString();
                    std::cout << "[server] recv: " << msg << "\n";
                    hb->reset();
                } );

            c->setCloseCallback( [ hb ]( yynet::TcpConnection::Ptr /*c*/ )
                                 { hb->stop(); } );
        } );
    server.listen( "127.0.0.1", 9004 );

    client.setConnectionCallback(
        [ & ]( yynet::TcpConnection::Ptr c )
        {
            std::cout << "[client] connected\n";

            // 起一个心跳发送线程，每秒发一次 "ping"，5s 后停掉（模拟网络断开）
            std::thread sender(
                [ c ]()
                {
                    for ( int i = 0; i < 5; ++i )
                    {
                        std::this_thread::sleep_for(
                            std::chrono::seconds( 1 ) );
                        if ( !c->isConnected() )
                        {
                            break;
                        }
                        c->send( "ping" );
                    }
                    std::cout << "[client] stop sending\n";
                } );
            sender.detach();

            c->setMessageCallback(
                [ & ]( yynet::TcpConnection::Ptr /*cc*/, yynet::Buffer& buf )
                {
                    std::string msg = buf.readAsString();
                    std::cout << "[client] recv: " << msg << "\n";
                } );

            c->setCloseCallback(
                [ & ]( yynet::TcpConnection::Ptr /*c*/ )
                {
                    std::cout << "[client] connection closed by server\n";
                    loop.stop();
                } );
        } );
    client.connect( "127.0.0.1", 9004 );

    std::thread t( [ & ]() { loop.run(); } );
    int seconds = 0;
    while ( seconds < 15 )
    {
        std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) );
        seconds++;
    }
    loop.stop();
    t.join();
    server.stop();
    client.disconnect();
    std::cout << "done\n";
    return 0;
}
