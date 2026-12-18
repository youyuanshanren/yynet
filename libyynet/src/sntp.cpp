/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   NTP 时间戳：整数 32-bit 秒 + 小数 32-bit 秒
 * @file    sntp.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/sntp.h"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

#include <sys/time.h>

#include "yynet/compat.h"
#include "yynet/socket.h"

namespace yynet {

namespace {

// NTP 时间戳：整数 32-bit 秒 + 小数 32-bit 秒
YYNET_PACK_BEGIN
struct NtpTimestamp
{
    uint32_t sec;
    uint32_t frac;
};

// NTP 报文（简化版）—— RFC 5905
struct NtpPacket
{
    uint8_t li_version_mode;  // 2-bit LI | 3-bit VN | 3-bit Mode (client=3,
                              // server=4)
    uint8_t stratum;
    uint8_t poll;
    uint8_t precision;
    uint32_t root_delay;
    uint32_t root_dispersion;
    uint32_t reference_id;
    NtpTimestamp reference;
    NtpTimestamp originate;
    NtpTimestamp receive;
    NtpTimestamp transmit;
};
YYNET_PACK_END

constexpr uint64_t kNtpEpochOffsetMs =
    2208988800ULL * 1000ULL;  // 1900-01-01 -> 1970-01-01

// 把 steady_clock 毫秒转 NTP 时间戳
NtpTimestamp toNtp( int64_t epochMsSince1900 )
{
    uint64_t ms  = static_cast<uint64_t>( epochMsSince1900 );
    uint32_t sec = static_cast<uint32_t>( ms / 1000 );
    uint32_t frac =
        static_cast<uint32_t>( ( ms % 1000 ) * 0x100000000ULL / 1000 );
    NtpTimestamp ts;
    ts.sec  = htonl( sec );
    ts.frac = htonl( frac );
    return ts;
}

int64_t fromNtpMs( uint32_t secNet, uint32_t fracNet )
{
    uint32_t sec  = ntohl( secNet );
    uint32_t frac = ntohl( fracNet );
    uint64_t ms   = ( uint64_t( sec ) * 1000 )
                    + ( uint64_t( frac ) * 1000 / 0x100000000ULL );
    return static_cast<int64_t>( ms );
}

// steady_clock -> Unix epoch ms
int64_t nowEpochMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch() )
        .count();
}

}  // namespace

std::vector<std::string> SntpClient::defaultServers()
{
    // 国内常用 NTP 服务器列表，按优先级排列：
    //   1) 阿里云主节点  + 备用节点
    //   2) 腾讯云主节点  + 备用节点
    //   3) 国家授时中心 + pool 池
    //   4) 高校镜像站（教育网延迟极低）
    //   5) 苹果 / Windows / Google 作海外兜底
    // 所有域名常量定义在 sntp.h 的 SntpClient::NtpServer 中。
    using NS = NtpServer;
    return {
        // 阿里云
        NS::kAliyunMain,
        NS::kAliyunTime1,
        NS::kAliyunTime2,
        // 腾讯云
        NS::kTencentPub,
        NS::kTencent1,
        NS::kTencent2,
        // 国家授时中心
        NS::kNtsc,
        NS::kPoolCn,
        // 高校镜像站（教育网环境下优先命中、延迟低）
        NS::kTsinghua,
        NS::kPku,
        NS::kSjtu,
        NS::kUstc,
        NS::kWhu,
        NS::kFudan,
        NS::kNju,
        NS::kHit,
        // 海外兜底
        NS::kWindows,
        NS::kApple,
        NS::kGoogle,
    };
}

SntpClient::Result SntpClient::query( int timeoutMs )
{
    if ( servers_.empty() )
    {
        servers_ = defaultServers();
    }
    for ( auto& s : servers_ )
    {
        auto r = query( s, timeoutMs );
        if ( r.ok )
        {
            return r;
        }
    }
    Result fail;
    fail.err = "all servers failed";
    return fail;
}

SntpClient::Result SntpClient::query( const std::string& server, int timeoutMs )
{
    Result r;
    r.server = server;

    // DNS
    addrinfo hints {};
    hints.ai_family = AF_INET;
    addrinfo* ai    = nullptr;
    if ( ::getaddrinfo( server.c_str(), "123", &hints, &ai ) != 0 || !ai )
    {
        r.err = "dns failed";
        return r;
    }
    sockaddr_in* sin = reinterpret_cast<sockaddr_in*>( ai->ai_addr );
    SocketAddress addr( reinterpret_cast<sockaddr*>( sin ), sizeof( *sin ) );
    ::freeaddrinfo( ai );

    Socket sock( AF_INET, SOCK_DGRAM, 0 );
    if ( !sock.isValid() )
    {
        r.err = "socket";
        return r;
    }
    // 注意：Windows 上 fd 是 SOCKET（无符号指针宽），不能截断成 int
    Socket::FdType fd = sock.fd();
#if defined( _WIN32 )
    // Windows 的 SO_RCVTIMEO 取 DWORD 毫秒数（不是 timeval）
    DWORD tvMs = static_cast<DWORD>( timeoutMs );
    ::setsockopt( fd,
                  SOL_SOCKET,
                  SO_RCVTIMEO,
                  reinterpret_cast<const char*>( &tvMs ),
                  sizeof( tvMs ) );
#else
    struct timeval tv { timeoutMs / 1000, ( timeoutMs % 1000 ) * 1000 };
    ::setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) );
#endif

    auto t1 = nowEpochMs();

    NtpPacket pkt {};
    uint8_t ntpVersion  = 3;
    uint8_t ntpMode     = 3;  // client
    pkt.li_version_mode = ( ( ntpVersion << 3 ) | ntpMode );
    pkt.transmit        = toNtp( nowEpochMs() + kNtpEpochOffsetMs );

    if ( ::sendto( fd,
                   reinterpret_cast<const char*>( &pkt ),
                   static_cast<int>( sizeof( pkt ) ),
                   0,
                   addr.addr(),
                   addr.addrLen() )
         < 0 )
    {
        r.err = "send";
        return r;
    }

    char buf[ 256 ];
#if defined( _WIN32 )
    ::setsockopt( fd,
                  SOL_SOCKET,
                  SO_RCVTIMEO,
                  reinterpret_cast<const char*>( &tvMs ),
                  sizeof( tvMs ) );
#else
    struct timeval tv2 { timeoutMs / 1000, ( timeoutMs % 1000 ) * 1000 };
    ::setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &tv2, sizeof( tv2 ) );
#endif

    sockaddr_in from {};
    socklen_t fromLen = sizeof( from );
    ssize_t n         = ::recvfrom( fd,
                                    buf,
                                    sizeof( buf ),
                                    0,
                                    reinterpret_cast<sockaddr*>( &from ),
                                    &fromLen );
    auto t4           = nowEpochMs();

    if ( n < static_cast<ssize_t>( sizeof( pkt ) ) )
    {
        r.err = "recv/timeout";
        return r;
    }

    auto* reply  = reinterpret_cast<const NtpPacket*>( buf );
    uint8_t vn   = ( reply->li_version_mode >> 3 ) & 0x07;
    uint8_t mode = reply->li_version_mode & 0x07;
    uint8_t li   = ( reply->li_version_mode >> 6 ) & 0x03;

    if ( mode != 4 && mode != 5 )
    {
        r.err = "bad mode";
        return r;
    }

    r.ok      = true;
    r.version = vn;
    r.stratum = reply->stratum;
    r.leap    = li == 3 ? 3 : li;

    int64_t t1_epochMs = t1;
    int64_t t2_epochMs = fromNtpMs( reply->receive.sec, reply->receive.frac )
                         - static_cast<int64_t>( kNtpEpochOffsetMs );
    int64_t t3_epochMs = fromNtpMs( reply->transmit.sec, reply->transmit.frac )
                         - static_cast<int64_t>( kNtpEpochOffsetMs );
    int64_t t4_epochMs = t4;

    // RFC 4330：
    //   offset = ((t2 - t1) + (t3 - t4)) / 2
    //   delay  = (t4 - t1) - (t3 - t2)
    r.offsetMs = static_cast<int>(
        ( ( t2_epochMs - t1_epochMs ) + ( t3_epochMs - t4_epochMs ) ) / 2 );
    r.rttMs = static_cast<int>( ( t4_epochMs - t1_epochMs )
                                - ( t3_epochMs - t2_epochMs ) );
    if ( r.rttMs < 0 )
    {
        r.rttMs = 0;
    }

    r.utcMs   = t3_epochMs;  // 服务器发包时间
    r.localMs = t4_epochMs;  // 本机收到时间
    return r;
}

int64_t SntpClient::adjustedNowMs( const Result& r )
{
    // r.localMs 是 t4，本机收包时刻；t4 + offset ≈ 服务器时刻
    return r.localMs + r.offsetMs;
}

// ---- 异步查询 ----

void SntpClient::queryAsync( Callback cb, int timeoutMs )
{
    std::thread(
        [ this, cb = std::move( cb ), timeoutMs ]()
        {
            Result r = query( timeoutMs );
            if ( cb )
            {
                cb( r );
            }
        } )
        .detach();
}

void SntpClient::queryAsync( const std::string& server,
                             Callback cb,
                             int timeoutMs )
{
    std::thread(
        [ this, server, cb = std::move( cb ), timeoutMs ]()
        {
            Result r = query( server, timeoutMs );
            if ( cb )
            {
                cb( r );
            }
        } )
        .detach();
}

}  // namespace yynet
