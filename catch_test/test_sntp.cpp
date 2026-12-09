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
}

TEST_CASE( "SntpClient" )
{
    testSntp();
}
