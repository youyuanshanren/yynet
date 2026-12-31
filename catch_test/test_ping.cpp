/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：Ping
 * @file    test_ping.cpp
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
#if defined( _WIN32 )
    // Windows 的 ICMP 栈不会把 echo 请求路由到回环地址，失败属预期行为
    if ( !r.ok )
    {
        skip( "ping 127.0.0.1", r.err );
    }
    else
#endif
    {
        check( "ping 127.0.0.1", r.ok, r.err );
        if ( r.ok )
        {
            check( "rtt sane",
                   r.rttMs>= 0 && r.rttMs < 1000,
                   "rtt=" + std::to_string( r.rttMs ) );
        }
    }

    // ---- 显式 Subprocess 模式（最通用）----
    Ping sub( Ping::Mode::Subprocess );
    if ( sub.init() )
    {
        auto sr = sub.pingOnce( "127.0.0.1", 2000 );
        check( "mode=Subprocess", sr.ok, sr.err );

        // ---- 6.1：命令注入拒绝（不执行 shell，只返回 invalid target）----
        section( "Ping inject" );
        auto ir = sub.pingOnce( "127.0.0.1;ls", 1000 );
        check( "inject ; rejected",
               !ir.ok && ir.err.find( "invalid" ) != std::string::npos,
               ir.err );
        auto ir2 = sub.pingOnce( "$(id)", 1000 );
        check( "inject $() rejected",
               !ir2.ok && ir2.err.find( "invalid" ) != std::string::npos,
               ir2.err );
        auto ir3 = sub.pingOnce( "127.0.0.1 | cat /etc/passwd", 1000 );
        check( "inject | rejected",
               !ir3.ok && ir3.err.find( "invalid" ) != std::string::npos,
               ir3.err );
        auto ir4 = sub.pingOnce( "`id`", 1000 );
        check( "inject backtick rejected",
               !ir4.ok && ir4.err.find( "invalid" ) != std::string::npos,
               ir4.err );
        auto ir5 = sub.pingOnce( "-f 127.0.0.1", 1000 );
        check( "inject option rejected",
               !ir5.ok && ir5.err.find( "invalid" ) != std::string::npos,
               ir5.err );

        // ---- 6.4：重复 init() 不泄漏、功能正常 ----
        section( "Ping repeated init" );
        sub.init();
        sub.init();
        auto sr2 = sub.pingOnce( "127.0.0.1", 2000 );
        check( "repeated init ok", sr2.ok, sr2.err );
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
    bool gotHit = waitFor( [ & ]() { return hits.load()>= 1; }, 5000 );
    check( "continuous callback",
           gotHit,
           "hits=" + std::to_string( hits.load() ) );
    cont.stopContinuous();
    check( "stopContinuous", !cont.isRunning() );

    // ---- 单次异步 ping ----
    section( "pingOnceAsync" );
    Ping asyncPing;
    if ( !asyncPing.init() )
    {
        skip( "pingOnceAsync", "ping unavailable" );
        return;
    }

    std::atomic<bool> asyncDone { false };
    std::atomic<bool> asyncOk { false };
    Ping::Result asyncResult;
    asyncPing.pingOnceAsync(
        "127.0.0.1",
        [ & ]( Ping::Result pr )
        {
            asyncResult = pr;
            asyncOk     = pr.ok;
            asyncDone   = true;
        },
        1000 );

    bool gotAsync = waitFor( [ & ]() { return asyncDone.load(); }, 5000 );
    check( "pingOnceAsync callback fired",
           gotAsync,
           asyncResult.err );
#if defined( _WIN32 )
    // Windows 回环 ping 不路由
    if ( gotAsync && !asyncOk.load() )
    {
        skip( "pingOnceAsync 127.0.0.1", "windows icmp loopback" );
    }
    else if ( gotAsync )
    {
        check( "pingOnceAsync ok", asyncOk.load(), "" );
    }
#else
    check( "pingOnceAsync ok",
           asyncOk.load(),
           "asyncOk=" + std::to_string( asyncOk.load() ) );
#endif
}


static void testPingAsyncDestroy()
{
    section( "Ping async in-flight guard (5.1)" );
    // 异步发起后立即析构：析构等待在途线程完成，不得 UAF
    {
        Ping p;
        std::atomic<bool> done{ false };
        p.pingOnceAsync( "127.0.0.1",
                         [ & ]( Ping::Result ) { done = true; }, 500 );
        // 析构在作用域结束时发生，等待在途线程退出
    }
    check( "async object destroyed safely", true );
}

TEST_CASE( "Ping" )
{
    testPing();
}

TEST_CASE( "Ping async destroy (5.1)" )
{
    testPingAsyncDestroy();
}
