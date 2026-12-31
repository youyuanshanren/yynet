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

#if !defined( _WIN32 )
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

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

#if !defined( _WIN32 )
// ---------------- 本地假 NTP 服务器（离线测试 6.5/6.6）----------------
namespace
{

struct FakeNtpServer
{
    int fd { -1 };
    uint16_t port { 0 };
    // 0=正常 1=LI=3 2=stratum0(KoD) 3=stratum16 4=mode非4 5=originate不匹配 6=不回复
    std::atomic<int> mode { 0 };
    std::thread th;
    std::atomic<bool> stopping { false };

    bool start()
    {
        fd = ::socket( AF_INET, SOCK_DGRAM, 0 );
        if ( fd < 0 )
        {
            return false;
        }
        sockaddr_in addr {};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
        addr.sin_port        = 0;
        if ( ::bind( fd, reinterpret_cast<sockaddr*>( &addr ), sizeof( addr ) ) != 0 )
        {
            ::close( fd );
            fd = -1;
            return false;
        }
        socklen_t len = sizeof( addr );
        if ( ::getsockname( fd, reinterpret_cast<sockaddr*>( &addr ), &len ) != 0 )
        {
            ::close( fd );
            fd = -1;
            return false;
        }
        port = ntohs( addr.sin_port );
        th   = std::thread( [ this ]() { run(); } );
        return true;
    }

    void run()
    {
        while ( !stopping.load() )
        {
            uint8_t buf[ 512 ];
            sockaddr_in from {};
            socklen_t flen = sizeof( from );
            int n = static_cast<int>( ::recvfrom(
                fd, buf, sizeof( buf ), 0, reinterpret_cast<sockaddr*>( &from ), &flen ) );
            if ( n < 48 )
            {
                continue;
            }
            int m = mode.load();
            if ( m == 6 )
            {
                continue; // 静默丢弃：测试客户端超时
            }
            uint8_t resp[ 48 ];
            std::memcpy( resp, buf, 48 );
            resp[ 0 ] = static_cast<uint8_t>( ( 4 << 3 ) | 4 ); // LI=0 VN=4 Mode=4 server
            if ( m == 1 )
            {
                resp[ 0 ] = static_cast<uint8_t>( ( 3 << 6 ) | ( 4 << 3 ) | 4 ); // LI=3
            }
            if ( m == 4 )
            {
                resp[ 0 ] = static_cast<uint8_t>( ( 0 << 6 ) | ( 4 << 3 ) | 3 ); // Mode=3 非法
            }
            resp[ 1 ] = 2;   // stratum 2
            if ( m == 2 ) { resp[ 1 ] = 0; }   // Kiss-o'-Death
            if ( m == 3 ) { resp[ 1 ] = 16; }  // stratum 16
            // originate = 请求的 transmit（正常回显，客户端据此鉴权）
            std::memcpy( resp + 24, buf + 40, 8 );
            if ( m == 5 )
            {
                std::memset( resp + 24, 0xAB, 8 ); // 伪造 originate
            }
            // receive/transmit = 当前真实时间（NTP 1900 基准，毫秒精度）
            uint64_t ms1900 =
                static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch() )
                        .count() ) +
                2208988800000ULL;
            uint32_t sec  = htonl( static_cast<uint32_t>( ms1900 / 1000 ) );
            uint32_t frac = htonl( static_cast<uint32_t>(
                ( ms1900 % 1000 ) * 0x100000000ULL / 1000 ) );
            std::memcpy( resp + 32, &sec, 4 );
            std::memcpy( resp + 36, &frac, 4 ); // receive
            std::memcpy( resp + 40, &sec, 4 );
            std::memcpy( resp + 44, &frac, 4 ); // transmit
            ::sendto( fd, resp, 48, 0, reinterpret_cast<sockaddr*>( &from ), flen );
        }
    }

    void stopServer()
    {
        stopping = true;
        if ( fd >= 0 )
        {
            ::shutdown( fd, SHUT_RDWR ); // 让 recvfrom 立即返回
            ::close( fd );
            fd = -1;
        }
        if ( th.joinable() )
        {
            th.join();
        }
    }
};

} // namespace

static void testSntpFakeServer()
{
    section( "SntpClient fake server" );
    FakeNtpServer srv;
    if ( !srv.start() )
    {
        skip( "fake ntp server", "udp bind failed" );
        return;
    }

    SntpClient sntp;

    // ---- 正常响应 ----
    srv.mode = 0;
    auto ok  = sntp.queryAt( "127.0.0.1", srv.port, 1000 );
    check( "fake ntp ok", ok.ok, ok.err );
    if ( ok.ok )
    {
        check( "fake ntp rtt sane",
               ok.rttMs >= 0 && ok.rttMs < 1000,
               "rtt=" + std::to_string( ok.rttMs ) );
        check( "fake ntp stratum", ok.stratum == 2 );
        check( "fake ntp leap ok", ok.leap == 0 );
        // adjustedNowMs 应随当前墙钟推进（6.7 语义修正）
        int64_t now     = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch() )
                              .count();
        int64_t adjusted = SntpClient::adjustedNowMs( ok );
        int64_t diff     = adjusted - now;
        check( "adjustedNowMs tracks now",
               diff > -2000 && diff < 2000,
               "diff=" + std::to_string( diff ) );
    }

    // ---- 6.5/6.6：伪造与非法包必须被拒绝 ----
    struct RejectCase
    {
        int         mode;
        const char* name;
    };
    const RejectCase cases[] = {
        { 1, "LI=3 rejected" },
        { 2, "stratum0 kiss-o-death rejected" },
        { 3, "stratum16 rejected" },
        { 4, "mode!=4 rejected" },
        { 5, "originate mismatch rejected" },
        { 6, "no reply timeout" },
    };
    for ( const auto& c : cases )
    {
        srv.mode = c.mode;
        auto r   = sntp.queryAt( "127.0.0.1", srv.port, 600 );
        check( c.name, !r.ok, r.err );
    }

    srv.stopServer();
}
#endif // !_WIN32

// ---------------- SNTP ----------------
static void testSntp()
{
#if !defined( _WIN32 )
    // 本地假服务器离线用例先跑，不依赖外网
    testSntpFakeServer();
#endif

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

static void testSntpAsyncDestroy()
{
    section( "SNTP async in-flight guard (5.1)" );
    // 异步查询（本机不存在的时间服务器端口，必然超时）后立即析构
    {
        SntpClient sntp;
        std::atomic<bool> done{ false };
        sntp.queryAsync(
            "127.0.0.1",
            [ & ]( SntpClient::Result ) { done = true; }, 100 );
        // 析构在作用域结束时发生，等待在途线程退出
    }
    check( "async object destroyed safely", true );
}

TEST_CASE( "SntpClient" )
{
    testSntp();
}

TEST_CASE( "SntpClient async destroy (5.1)" )
{
    testSntpAsyncDestroy();
}
