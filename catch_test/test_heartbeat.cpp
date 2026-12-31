/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：Heartbeat
 * @file    test_heartbeat.cpp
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
#include <functional>
#include <iostream>
#include <memory>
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

// ---------------- Heartbeat ----------------
static void testHeartbeat()
{
    section( "Heartbeat" );

    std::atomic<int> hits { 0 };
    Heartbeat hb( 150, [ & ]() { ++hits; }, 50 );
    check( "start", ( hb.start(), hb.isRunning() ) );
    bool fired = waitFor( [ & ]() { return hits.load()>= 1; }, 2000 );
    check( "timeout fired", fired, "hits=" + std::to_string( hits.load() ) );

    // reset 后不应马上再触发
    hb.reset();
    int before = hits.load();
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );
    check( "reset postpones", hits.load() == before );

    hb.stop();
    check( "stop", !hb.isRunning() );

    // ---- 5.2：超时回调内 stop() 不得对自身 join ----
    section( "Heartbeat stop in callback" );
    {
        std::atomic<int> hits { 0 };
        std::shared_ptr<Heartbeat> hb2;
        hb2 = std::make_shared<Heartbeat>(
            50,
            [ &hb2, &hits ]()
            {
                ++hits;
                hb2->stop();  // 回调线程内 stop：内部为请求退出 + 由线程自退，不 join
            },
            30 );
        hb2->start();
        std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) );
        check( "stop in callback no crash", true, "hits=" + std::to_string( hits.load() ) );
        check( "stopped by callback", !hb2->isRunning() );
        hb2.reset();  // 主线程析构（此时线程已在退出路径上）
    }

    // ---- 5.2：回调内直接析构对象（delete this）不崩溃、不 UAF ----
    section( "Heartbeat destroy in callback" );
    {
        std::atomic<bool> destroyed { false };
        Heartbeat* raw = nullptr;
        raw = new Heartbeat(
            50,
            [ &raw, &destroyed ]()
            {
                raw->stop();
                delete raw;      // 在工作线程回调中析构自身
                raw = nullptr;
                destroyed = true;
            },
            30 );
        raw->start();
        std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) );
        check( "destroy in callback", destroyed.load() );
    }

    // ---- 5.2：start/stop 并发调用不 terminate ----
    section( "Heartbeat concurrent start/stop" );
    {
        Heartbeat hb3( 10000, []() {}, 20 );
        hb3.start();
        std::thread t1( [ &hb3 ]()
        {
            for ( int i = 0; i < 100; ++i )
            {
                hb3.stop();
            }
        } );
        std::thread t2( [ &hb3 ]()
        {
            for ( int i = 0; i < 100; ++i )
            {
                hb3.start();
            }
        } );
        t1.join();
        t2.join();
        hb3.stop();
        check( "concurrent start/stop", !hb3.isRunning() );

        // stop 后可重新 start
        hb3.start();
        check( "restart after stop", hb3.isRunning() );
        hb3.stop();
        check( "final stop", !hb3.isRunning() );
    }
}


TEST_CASE( "Heartbeat" )
{
    testHeartbeat();
}
