/************************************************************************
 * @brief   广播 demo：UdpBroadcast + UdpServer 收
 *          广播依赖网卡 + 子网设置，本 demo 只演示 API。
 * @file    demo_broadcast.cpp
 * @date    2026-12-04
 ************************************************************************/
#include "yynet/epoll_loop.h"
#include "yynet/udp_broadcast.h"
#include "yynet/udp_server.h"

#include <chrono>
#include <iostream>
#include <thread>

int main()
{
    yynet::EventLoop loop;
    if ( !loop.init() ) return 1;

    yynet::UdpServer srv( &loop );
    if ( !srv.bind( "0.0.0.0", 9003 ) ) return 1;

    srv.setRecvCallback( []( const char* data, size_t len, const yynet::SocketAddress& from ) {
        std::cout << "[srv] from " << from.toString() << ": "
                  << std::string( data, len ) << "\n";
    } );

    // 构造一个 sender：就是一个临时的 Socket + UdpBroadcast
    yynet::Socket sendSock( AF_INET, SOCK_DGRAM, 0 );
    sendSock.setBroadcast();
    yynet::UdpBroadcast bcast( sendSock );
    bcast.enable();
    bcast.send( "broadcast hello", "255.255.255.255", 9003 );

    // 简单：跑一下 loop 让收包回调有机会触发
    std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) );
    loop.stop();
    srv.stop();
    std::cout << "done（广播需要多进程/多网卡才能看到效果）\n";
    return 0;
}
