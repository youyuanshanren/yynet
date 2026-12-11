/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：EventLoop（Epoll/Poll/Select）
 * @file    test_event_loop.cpp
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
// 通用：注册 pipe 读 + 跨线程 addHandler + 定时器（可选）
static bool runLoopCase( EventLoopBase& loop,
                         const std::string& name,
                         bool testTimer )
{
    section( "EventLoop: " + name );

    if ( !loop.init() )
    {
        skip( name + " init", "platform not supported" );
        return false;
    }

    Socket::FdType p1[ 2 ], p2[ 2 ];
    if ( !yynettest::makePipe( p1[ 0 ], p1[ 1 ] ) || !yynettest::makePipe( p2[ 0 ], p2[ 1 ] ) )
    {
        check( name + " pipe", false );
        return false;
    }

    // 事件循环要求 fd 非阻塞，否则回调里循环 read 会卡死
    for ( Socket::FdType fd : { p1[ 0 ], p2[ 0 ] } )
    {
        yynettest::setFdNonBlocking( fd );
    }

    std::atomic<int> r1 { 0 };
    std::atomic<int> r2 { 0 };
    std::atomic<int> timerFired { 0 };
    std::atomic<bool> timerCancelFired { false };

    PollHandler h1;
    h1.fd     = p1[ 0 ];
    h1.events = PollEvent::kRead;
    h1.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( p1[ 0 ], &c, 1 ) > 0 )
        {
            ++r1;
        }
    };
    check( name + " addHandler", loop.addHandler( h1 ) );

    std::thread runner( [ & ]() { loop.run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );

    yynettest::fdWrite( p1[ 1 ], "ab", 2 );
    bool okRead = waitFor( [ & ]() { return r1.load()>= 2; }, 2000 );
    check(
        name + " read callback", okRead, "r1=" + std::to_string( r1.load() ) );

    // 跨线程 addHandler（run 进行中），验证 wakeup
    PollHandler h2;
    h2.fd     = p2[ 0 ];
    h2.events = PollEvent::kRead;
    h2.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( p2[ 0 ], &c, 1 ) > 0 )
        {
            ++r2;
        }
    };
    check( name + " addHandler (cross-thread)", loop.addHandler( h2 ) );
    std::this_thread::sleep_for( std::chrono::milliseconds( 80 ) );
    yynettest::fdWrite( p2[ 1 ], "z", 1 );
    bool okRead2 = waitFor( [ & ]() { return r2.load()>= 1; }, 2000 );
    check( name + " cross-thread read",
           okRead2,
           "r2=" + std::to_string( r2.load() ) );

    if ( testTimer )
    {
        auto* ep = dynamic_cast<EpollLoop*>( &loop );
        auto* pl = dynamic_cast<PollLoop*>( &loop );
        if ( ep )
        {
            ep->addTimer( 100, [ & ]() { ++timerFired; } );
            auto id = ep->addTimer( 100, [ & ]() { timerCancelFired = true; } );
            check( name + " cancelTimer", ep->cancelTimer( id ) );
        }
        else if ( pl )
        {
            pl->addTimer( 100, [ & ]() { ++timerFired; } );
            auto id = pl->addTimer( 100, [ & ]() { timerCancelFired = true; } );
            check( name + " cancelTimer", pl->cancelTimer( id ) );
        }
        bool okTimer =
            waitFor( [ & ]() { return timerFired.load()>= 1; }, 2000 );
        check( name + " timer fired", okTimer );
        check( name + " timer cancelled", !timerCancelFired.load() );
    }

    // updateHandler 切到可写后立即触发
    std::atomic<int> writes { 0 };
    PollHandler h3;
    h3.fd      = p1[ 1 ];
    h3.events  = 0;
    h3.onWrite = [ & ]() { ++writes; };
    loop.addHandler( h3 );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );
    check( name + " updateHandler",
           loop.updateHandler( p1[ 1 ], PollEvent::kWrite ) );
    bool okWrite = waitFor( [ & ]() { return writes.load()> 0; }, 2000 );
    check( name + " write callback", okWrite );

    loop.removeHandler( p1[ 0 ] );
    loop.removeHandler( p1[ 1 ] );
    loop.removeHandler( p2[ 0 ] );

    loop.stop();
    runner.join();
    check( name + " stop", !loop.isRunning() );

    yynettest::fdClose( p1[ 0 ] );
    yynettest::fdClose( p1[ 1 ] );
    yynettest::fdClose( p2[ 0 ] );
    yynettest::fdClose( p2[ 1 ] );
    return true;
}

static void testEpollLoop()
{
#if defined( __linux__ )
    EpollLoop loop;
    runLoopCase( loop, "EpollLoop", true );
#else
    section( "EventLoop: EpollLoop" );
    skip( "EpollLoop", "not Linux" );
#endif
}

static void testPollLoop()
{
    PollLoop loop;
    runLoopCase( loop, "PollLoop", true );
}

static void testSelectLoop()
{
    SelectLoop loop;
    runLoopCase( loop, "SelectLoop", false );
}

// ---------------- TCP ----------------

TEST_CASE( "EventLoop EpollLoop" )
{
    testEpollLoop();
}

TEST_CASE( "EventLoop PollLoop" )
{
    testPollLoop();
}

TEST_CASE( "EventLoop SelectLoop" )
{
    testSelectLoop();
}
