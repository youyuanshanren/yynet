/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：SNTP
 * @file    test_sntp.cpp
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

// ---------------- SNTP ----------------
static void testSntp()
{
    section( "SntpClient" );
    SntpClient sntp;
    auto r = sntp.query( "ntp.aliyun.com", 3000 );
    if ( !r.ok )
    {
        r = sntp.query( "time.windows.com", 3000 );
    }
    if ( !r.ok )
    {
        skip( "sntp query", "no network / ntp blocked: " + r.err );
        return;
    }
    check( "sntp ok",
           r.ok && r.utcMs> 1700000000000LL,
           "utcMs=" + std::to_string( r.utcMs ) );
    check( "rtt sane",
           r.rttMs>= 0 && r.rttMs < 3000,
           "rtt=" + std::to_string( r.rttMs ) );

    int64_t adjusted = SntpClient::adjustedNowMs( r );
    int64_t diff     = adjusted - r.utcMs;
    check( "adjustedNowMs",
           diff>= -2000 && diff <= 5000,
           "diff=" + std::to_string( diff ) );

    // ---- 异步查询 ----
    section( "SntpClient queryAsync" );
    SntpClient sntp2;
    std::atomic<bool> sntpDone { false };
    std::atomic<bool> sntpOk { false };
    SntpClient::Result sntpAsyncResult;

    sntp2.queryAsync(
        "ntp.aliyun.com",
        [ & ]( SntpClient::Result pr )
        {
            sntpAsyncResult = pr;
            sntpOk          = pr.ok;
            sntpDone        = true;
        },
        3000 );

    bool gotSntp = waitFor( [ & ]() { return sntpDone.load(); }, 6000 );
    check( "queryAsync callback fired",
           gotSntp,
           sntpAsyncResult.err );
    if ( gotSntp && !sntpOk.load() )
    {
        // 阿里云挂了，再试 time.windows.com
        sntpDone.store( false );
        sntpOk.store( false );
        sntp2.queryAsync(
            "time.windows.com",
            [ & ]( SntpClient::Result pr )
            {
                sntpAsyncResult = pr;
                sntpOk          = pr.ok;
                sntpDone        = true;
            },
            3000 );
        gotSntp = waitFor( [ & ]() { return sntpDone.load(); }, 6000 );
    }

    if ( !gotSntp || !sntpOk.load() )
    {
        skip( "queryAsync", "no ntp reachable" );
    }
    else
    {
        check( "queryAsync ok",
               sntpAsyncResult.utcMs> 1700000000000LL,
               "utcMs="
                   + std::to_string( sntpAsyncResult.utcMs )
                   + " rttMs="
                   + std::to_string( sntpAsyncResult.rttMs ) );
    }
}

TEST_CASE( "SntpClient" )
{
    testSntp();
}
