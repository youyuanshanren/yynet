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

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <netinet/in.h>
#include <set>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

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
}


TEST_CASE( "Heartbeat" )
{
    testHeartbeat();
}
