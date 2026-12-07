/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   组播 demo：两个 UdpServer 都 join 239.0.0.10:9002，
 * @file    demo_multicast.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

/************************************************************************
 * @brief   组播 demo：两个 UdpServer 都 join 239.0.0.10:9002，
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          一个发消息，另一个应该能收到。
 *          注意：不同进程/机器上的两个实例更能体现组播；这里用
 *          两个 server 在同一进程监听不同端口。
 ************************************************************************/
#include <atomic>
#include <iostream>
#include <thread>

#include "yynet/epoll_loop.h"
#include "yynet/udp_client.h"
#include "yynet/udp_multicast.h"
#include "yynet/udp_server.h"

int main()
{
    yynet::EventLoop loop;
    if ( !loop.init() )
    {
        return 1;
    }

    const std::string kGroup = "239.0.0.10";
    const int kPort          = 9002;

    // 接收方：join 组播组
    yynet::UdpServer receiver( &loop );
    if ( !receiver.bind( "0.0.0.0", kPort ) )
    {
        std::cerr << "receiver bind failed\n";
        return 1;
    }
    yynet::UdpMulticast mcRecv( receiver.fd() );
    mcRecv.setLoopback( true );
    mcRecv.joinGroup( kGroup );

    std::atomic<bool> got { false };
    receiver.setRecvCallback(
        [ & ]( const char* data, size_t len, const yynet::SocketAddress& from )
        {
            std::string msg( data, len );
            std::cout << "[receiver] got: " << msg << " from "
                      << from.toString() << "\n";
            got = true;
            loop.stop();
        } );

    // 发送方：用 UdpClient（未 connect）+ sendTo 组播地址
    yynet::UdpClient sender( &loop );
    sender.bind( "0.0.0.0", 0 );  // 随便绑一个
    yynet::UdpMulticast mcSend( sender.fd() );
    mcSend.setLoopback( true );
    mcSend.setTTL( 1 );

    // 稍等 receiver 完成 join 再发
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
    sender.sendTo( "multicast hello", yynet::SocketAddress( kGroup, kPort ) );

    std::thread t( [ & ]() { loop.run(); } );
    int seconds = 0;
    while ( !got && seconds < 10 )
    {
        std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) );
        seconds++;
    }
    if ( !got )
    {
        std::cerr << "未收到组播消息（本进程内组播 loopback "
                     "可能被系统忽略，属正常现象）\n";
        loop.stop();
    }
    t.join();
    receiver.stop();
    sender.stop();
    std::cout << "done\n";
    return 0;
}
