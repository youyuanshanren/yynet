/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   RFC 1071 checksum
 * @file    ping.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/ping.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace yynet {

// ---- RFC 1071 checksum ----

uint16_t Ping::checksum_( const void* data, size_t len )
{
    const uint16_t* p = reinterpret_cast<const uint16_t*>( data );
    uint32_t sum      = 0;
    while ( len > 1 )
    {
        sum += *p++;
        len -= 2;
    }
    if ( len == 1 )
    {
        sum += *reinterpret_cast<const uint8_t*>( p );
    }
    sum = ( sum >> 16 ) + ( sum & 0xFFFF );
    sum += ( sum >> 16 );
    return static_cast<uint16_t>( ~sum );
}

// ---- 构造 / init ----

Ping::Ping( Mode mode )
    : mode_( mode )
{
    std::random_device rd;
    std::uniform_int_distribution<uint16_t> dist;
    ident_ = dist( rd );
}

Ping::~Ping()
{
    stopContinuous();
    if ( fd_ >= 0 )
    {
        ::close( fd_ );
    }
}

bool Ping::init()
{
    fd_ = -1;
    if ( mode_ == Mode::Subprocess )
    {
        return true;
    }
    if ( mode_ == Mode::Auto || mode_ == Mode::Raw )
    {
        if ( tryInitRaw_() )
        {
            return true;
        }
    }
    if ( mode_ == Mode::Auto || mode_ == Mode::Dgram )
    {
        if ( tryInitDgram_() )
        {
            return true;
        }
    }
    // 退化到 subprocess
    mode_ = Mode::Subprocess;
    return true;
}

bool Ping::tryInitRaw_()
{
    fd_ = ::socket( AF_INET, SOCK_RAW, IPPROTO_ICMP );
    if ( fd_ < 0 )
    {
        fd_ = -1;
        return false;
    }
    // 超时
    struct timeval tv { 2, 0 };
    ::setsockopt( fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) );
    // 非阻塞
    int flags = ::fcntl( fd_, F_GETFL, 0 );
    ::fcntl( fd_, F_SETFL, flags | O_NONBLOCK );
    return true;
}

bool Ping::tryInitDgram_()
{
    fd_ = ::socket( AF_INET, SOCK_DGRAM, IPPROTO_ICMP );
    if ( fd_ < 0 )
    {
        fd_ = -1;
        return false;
    }
    struct timeval tv { 2, 0 };
    ::setsockopt( fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) );
    int flags = ::fcntl( fd_, F_GETFL, 0 );
    ::fcntl( fd_, F_SETFL, flags | O_NONBLOCK );
    return true;
}

// ---- 单次 ping ----

Ping::Result Ping::pingOnce( const std::string& target, int timeoutMs )
{
    if ( fd_ < 0 && mode_ != Mode::Subprocess )
    {
        init();
    }

    if ( mode_ == Mode::Subprocess || fd_ < 0 )
    {
        return pingOnceSubprocess_( target, timeoutMs );
    }

    Result r = pingOnceRaw_( target, timeoutMs );

    // Auto 模式下 raw/dgram 收不到回包（无权限 / 内核限制），退化到系统 ping
    if ( !r.ok && mode_ == Mode::Auto )
    {
        r = pingOnceSubprocess_( target, timeoutMs );
    }

    return r;
}

Ping::Result Ping::pingOnceRaw_( const std::string& target, int timeoutMs )
{
    Result r;
    r.target = target;
    r.seq    = ++nextSeq_;
    r.ident  = ident_;

    // 解析目标
    sockaddr_in dst {};
    dst.sin_family = AF_INET;
    dst.sin_port   = 0;
    if ( inet_pton( AF_INET, target.c_str(), &dst.sin_addr ) != 1 )
    {
        // getaddrinfo
        addrinfo hints {};
        hints.ai_family = AF_INET;
        addrinfo* ai    = nullptr;
        if ( ::getaddrinfo( target.c_str(), nullptr, &hints, &ai ) != 0 || !ai )
        {
            r.err = "dns failed";
            return r;
        }
        std::memcpy( &dst, ai->ai_addr, sizeof( dst ) );
        ::freeaddrinfo( ai );
    }

    // 构造 echo request
    IcmpEcho req {};
    req.type      = 8;
    req.code      = 0;
    req.ident     = htons( ident_ );
    req.seq       = htons( nextSeq_ );
    auto nowNs    = std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch() )
                        .count();
    req.timestamp = nowNs;
    req.checksum  = 0;
    req.checksum  = htons( checksum_( &req, sizeof( req ) ) );

    auto start = std::chrono::steady_clock::now();
    ssize_t n  = ::sendto( fd_,
                           &req,
                           sizeof( req ),
                           0,
                           reinterpret_cast<sockaddr*>( &dst ),
                           sizeof( dst ) );
    if ( n < 0 )
    {
        r.err = "send failed: " + std::string( strerror( errno ) );
        return r;
    }

    // 收包
    uint8_t rbuf[ 1024 ];
    auto deadline = start + std::chrono::milliseconds( timeoutMs );
    while ( std::chrono::steady_clock::now() < deadline )
    {
        sockaddr_in from {};
        socklen_t fromLen = sizeof( from );
        fd_set rfds;
        FD_ZERO( &rfds );
        FD_SET( fd_, &rfds );
        auto remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            deadline - std::chrono::steady_clock::now() )
                            .count();
        struct timeval tv {
            0, static_cast<suseconds_t>( remainMs > 0 ? remainMs * 1000 : 1000 )
        };
        int sel = ::select( fd_ + 1, &rfds, nullptr, nullptr, &tv );
        if ( sel <= 0 )
        {
            r.err = "timeout";
            return r;
        }

        n = ::recvfrom( fd_,
                        rbuf,
                        sizeof( rbuf ),
                        0,
                        reinterpret_cast<sockaddr*>( &from ),
                        &fromLen );
        if ( n < 0 )
        {
            continue;
        }

        // DGRAM ICMP（Linux ping socket）里内核会把 ident 换成 socket 的 port，
        // 不能按 ident 过滤，只按 seq 匹配
        const uint8_t* icmp = ( mode_ == Mode::Dgram ) ? rbuf : rbuf + 20;
        auto* reply         = reinterpret_cast<const IcmpEcho*>( icmp );
        if ( reply->type != 0 )
        {
            continue;  // 0 = echo reply
        }
        if ( mode_ != Mode::Dgram && ntohs( reply->ident ) != ident_ )
        {
            continue;
        }
        if ( ntohs( reply->seq ) != nextSeq_ )
        {
            continue;
        }

        auto end = std::chrono::steady_clock::now();
        r.ok     = true;
        r.rttMs  = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>( end - start )
                .count() );

        // TTL：RAW 模式下从 IP header 取
        if ( mode_ == Mode::Raw && n >= 21 )
        {
            r.ttl = rbuf[ 8 ];
        }
        return r;
    }

    r.err = "timeout";
    return r;
}

Ping::Result Ping::pingOnceSubprocess_( const std::string& target,
                                        int timeoutMs )
{
    Result r;
    r.target = target;
    r.seq    = ++nextSeq_;
    r.ident  = ident_;

    // 调系统 ping：-c 1 只发一次，-W timeout
    std::string cmd = "ping -c 1 -W "
                      + std::to_string( ( timeoutMs + 999 ) / 1000 ) + " "
                      + target + " 2>&1";
    FILE* pipe      = ::popen( cmd.c_str(), "r" );
    if ( !pipe )
    {
        r.err = "popen failed";
        return r;
    }

    std::string output;
    char buf[ 256 ];
    while ( fgets( buf, sizeof( buf ), pipe ) )
    {
        output += buf;
    }
    int st = ::pclose( pipe );
#if defined( _WIN32 )
    int exitCode = ( st == 0 ) ? 0 : 1;
#else
    int exitCode = WIFEXITED( st ) ? WEXITSTATUS( st ) : 1;
#endif

    if ( exitCode == 0 )
    {
        r.ok = true;
        // 从输出里抠 rtt：形如 "time=12.3 ms"
        auto pos = output.find( "time=" );
        if ( pos != std::string::npos )
        {
            pos += 5;
            char* end = nullptr;
            double ms = std::strtod( output.c_str() + pos, &end );
            r.rttMs   = static_cast<int>( ms );
        }
    }
    else
    {
        r.err = output;
        if ( r.err.size() > 100 )
        {
            r.err.resize( 100 );
        }
    }
    return r;
}

// ---- 连续 ping ----

void Ping::startContinuous( const std::string& target,
                            int intervalMs,
                            int count,
                            int timeoutMs )
{
    stopContinuous();
    if ( fd_ < 0 )
    {
        init();
    }

    running_.store( true );
    workThread_ = std::thread(
        [ this, target, intervalMs, count, timeoutMs ]()
        {
            int sent = 0;
            while ( running_.load() && ( count < 0 || sent < count ) )
            {
                Result r = pingOnce( target, timeoutMs );
                sent++;
                if ( cb_ )
                {
                    cb_( r );
                }
                if ( count > 0 && sent >= count )
                {
                    break;
                }
                std::this_thread::sleep_for(
                    std::chrono::milliseconds( intervalMs ) );
            }
            running_.store( false );
        } );
}

void Ping::stopContinuous()
{
    running_.store( false );
    if ( workThread_.joinable() )
    {
        workThread_.join();
    }
}

}  // namespace yynet
