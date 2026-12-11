/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：网卡/IP 路由（NetUtil）
 * @file    test_net_util.cpp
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

// ---------------- 网卡 / IP 路由 ----------------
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
    if ( loIndex>= 0 )
    {
        Socket listener( AF_INET, SOCK_STREAM, 0 );
        listener.setReuseAddr();
        bool listenOk = listener.bind( SocketAddress( "127.0.0.1", 19106 ) )
                        && listener.listen( 2 );
        check( "iface test listener", listenOk );

        SocketAddress lo( "127.0.0.1", 19106 );

        // 1) 只绑网卡，再自己 connect
        Socket s( AF_INET, SOCK_STREAM, 0 );
        // SO_BINDTOIFINDEX / SO_BINDTODEVICE 是 Linux 专有能力，其它平台跳过
#if defined( __linux__ )
        check( "bindSocketToIface(index)",
               NetUtil::bindSocketToIface( s, loIndex ) );
#else
        skip( "bindSocketToIface(index)", "not supported on this platform" );
#endif
        bool connected = ::connect( s.fd(), lo.addr(), lo.addrLen() ) == 0;
        check( "connect via bound iface",
               connected,
               connected ? std::string() : std::string( std::strerror( errno ) ) );
        if ( connected )
        {
            Socket::FdType cfd = listener.accept( nullptr );
            if ( cfd != Socket::kInvalidFd )
            {
                yynettest::fdClose( cfd );
            }
        }

        // 2) 按网卡名绑定
        Socket s2( AF_INET, SOCK_STREAM, 0 );
#if defined( __linux__ )
        check( "bindSocketToIface(name)",
               NetUtil::bindSocketToIface( s2, std::string( "lo" ) ) );
#else
        skip( "bindSocketToIface(name)", "not supported on this platform" );
#endif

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
            if ( globIndex>= 0 )
            {
                break;
            }
        }
        if ( globIndex>= 0 )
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
#if defined( __linux__ )
        check( "connectViaIface(lo)",
               viaIface,
               viaIface ? std::string() : std::string( std::strerror( errno ) ) );
#else
        skip( "connectViaIface(lo)", "not supported on this platform" );
#endif
        if ( viaIface )
        {
            Socket::FdType cfd = listener.accept( nullptr );
            if ( cfd != Socket::kInvalidFd )
            {
                yynettest::fdClose( cfd );
            }
        }

        listener.close();
    }
}


TEST_CASE( "NetUtil" )
{
    testNetUtil();
}
