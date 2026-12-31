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

// 纯函数单测：前缀匹配与最长前缀选路（无网络依赖）
static void testRouteMatching()
{
    section( "NetUtil prefixMatches / selectRoute" );

    // prefixMatches：IPv4 前缀掩码匹配
    check( "prefix /32 exact",
           NetUtil::prefixMatches( "192.168.1.17", "192.168.1.17", 32 ) );
    check( "prefix /24 in",
           NetUtil::prefixMatches( "192.168.1.17", "192.168.1.0", 24 ) );
    check( "prefix /24 out",
           !NetUtil::prefixMatches( "192.168.2.17", "192.168.1.0", 24 ) );
    check( "prefix /8",
           NetUtil::prefixMatches( "10.1.2.3", "10.0.0.0", 8 ) );
    check( "prefix /0 any",
           NetUtil::prefixMatches( "8.8.8.8", "0.0.0.0", 0 ) );
    check( "prefix loopback",
           NetUtil::prefixMatches( "127.0.0.1", "127.0.0.0", 8 ) );
    check( "prefix empty network is default",
           NetUtil::prefixMatches( "1.2.3.4", "", 0 ) );
    check( "prefix invalid dst",
           !NetUtil::prefixMatches( "not-an-ip", "10.0.0.0", 8 ) );
    check( "prefix invalid network",
           !NetUtil::prefixMatches( "10.1.2.3", "bogus", 8 ) );
    check( "prefix len > 32 rejected",
           !NetUtil::prefixMatches( "10.1.2.3", "10.0.0.0", 33 ) );

    // selectRoute：最长前缀匹配 + 默认路由兜底
    Route def;  def.destination = "";             def.iface = "eth0";  def.metric = 100;
    Route lan;  lan.destination = "192.168.1.0";  lan.prefixLen = 24;  lan.iface = "lan0";
    Route host; host.destination = "192.168.1.17"; host.prefixLen = 32; host.iface = "host0";
    Route loop; loop.destination = "127.0.0.0";   loop.prefixLen = 8;  loop.iface = "lo";
    std::vector<Route> routes = { def, lan, host, loop };

    Route out;
    check( "select /32 host route",
           NetUtil::selectRoute( routes, "192.168.1.17", out )
               && out.iface == "host0" );
    check( "select /24 subnet route",
           NetUtil::selectRoute( routes, "192.168.1.99", out )
               && out.iface == "lan0" );
    check( "select loopback route",
           NetUtil::selectRoute( routes, "127.0.0.1", out )
               && out.iface == "lo" );
    check( "select default fallback",
           NetUtil::selectRoute( routes, "8.8.8.8", out )
               && out.iface == "eth0" );
    check( "select invalid dst falls to default",
           NetUtil::selectRoute( routes, "not-an-ip", out )
               && out.iface == "eth0" );

    // 默认路由兜底取 metric 最小者，且不被后续非匹配路由覆盖
    Route defHi; defHi.destination = ""; defHi.iface = "wan-hi"; defHi.metric = 500;
    Route defLo; defLo.destination = ""; defLo.iface = "wan-lo"; defLo.metric = 50;
    std::vector<Route> twoDefaults = { defHi, defLo, lan };
    check( "select default lowest metric",
           NetUtil::selectRoute( twoDefaults, "8.8.8.8", out )
               && out.iface == "wan-lo" );

    // 默认路由在前的老 bug 场景：默认路由先命中后，
    // 后续不匹配的网段路由不得覆盖结果
    std::vector<Route> defFirst = { def, loop };
    check( "default not overridden by later route",
           NetUtil::selectRoute( defFirst, "8.8.8.8", out )
               && out.iface == "eth0" );

    std::vector<Route> empty;
    check( "select no route", !NetUtil::selectRoute( empty, "8.8.8.8", out ) );
}

// DNS 缓存 TTL / LRU 逻辑（注入时钟，仅依赖 localhost 解析可用）
static void testDnsCache()
{
    section( "NetUtil dns cache" );

    long long fakeNow = 1000;
    NetUtil::setDnsClockForTest(
        [&fakeNow]() { return fakeNow; } );
    NetUtil::configureDnsCache( 60000, 128 );
    auto base = NetUtil::dnsCacheStats();

    SocketAddress a1;
    check( "dns first resolve ok",
           NetUtil::resolveFirst( "localhost", a1, 80 ) );
    auto s1 = NetUtil::dnsCacheStats();
    check( "dns first resolve is miss",
           s1.misses == base.misses + 1,
           "misses=" + std::to_string( s1.misses ) );

    SocketAddress a2;
    check( "dns cache hit",
           NetUtil::resolveFirst( "localhost", a2, 80 )
               && a2.ip() == a1.ip() );
    auto s2 = NetUtil::dnsCacheStats();
    check( "dns hit counted",
           s2.hits == s1.hits + 1 && s2.size >= 1,
           "hits=" + std::to_string( s2.hits )
               + " size=" + std::to_string( s2.size ) );

    // TTL 过期后重新解析（不返回旧缓存）
    fakeNow += 60001;
    SocketAddress a3;
    check( "dns re-resolve after ttl expiry",
           NetUtil::resolveFirst( "localhost", a3, 80 )
               && a3.ip() == a1.ip() );
    auto s3 = NetUtil::dnsCacheStats();
    check( "dns expiry counted",
           s3.expiries == s2.expiries + 1 && s3.misses == s2.misses + 1,
           "expiries=" + std::to_string( s3.expiries ) );

    SocketAddress a4;
    NetUtil::resolveFirst( "localhost", a4, 80 );
    auto s4 = NetUtil::dnsCacheStats();
    check( "dns hit after re-populate",
           s4.hits == s3.hits + 1 && s4.expiries == s3.expiries,
           "hits=" + std::to_string( s4.hits ) );

    // TTL=0：禁用缓存，每次都是 miss 且缓存为空
    NetUtil::configureDnsCache( 0, 128 );
    SocketAddress a5;
    NetUtil::resolveFirst( "localhost", a5, 80 );
    auto s5 = NetUtil::dnsCacheStats();
    SocketAddress a6;
    NetUtil::resolveFirst( "localhost", a6, 80 );
    auto s6 = NetUtil::dnsCacheStats();
    check( "ttl=0 disables cache",
           s6.misses == s5.misses + 1 && s6.size == 0,
           "misses=" + std::to_string( s6.misses )
               + " size=" + std::to_string( s6.size ) );

    // 解析失败不进入缓存（不可能的主机名恒失败，size 不增长）
    SocketAddress bad;
    NetUtil::configureDnsCache( 60000, 128 );
    bool badRes = NetUtil::resolveFirst( "yynet.invalid.test.host", bad, 80 );
    auto s7 = NetUtil::dnsCacheStats();
    check( "dns failure not cached",
           !badRes && s7.size == 0,
           "size=" + std::to_string( s7.size ) );

    // 恢复默认配置与真实时钟
    NetUtil::setDnsClockForTest( nullptr );
    NetUtil::configureDnsCache();
}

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
    testRouteMatching();
    testDnsCache();
    testNetUtil();
}
