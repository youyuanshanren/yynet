/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试公共辅助：PASS/SKIP 记录、轮询等待、时间戳
 * @file    test_helpers.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *   由 test_yynet.cpp 顶层 static 函数抽出，供拆分后的各测试 TU 共享。
 *   改为 inline：多 TU 包含时语义与 static 等价，且不会重复定义。
 *   注意本文件不定义任何 CATCH_CONFIG_* 宏 —— 宏集合必须与 catch_pch.cpp
 *   及各测试 TU 保持一致，否则预编译头会被编译器判定不匹配而丢弃。
 * ************************************************************************/
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

#include "catch.hpp"

#include "yynet/compat.h"
#include "yynet/epoll_loop.h"
#include "yynet/event_loop.h"
#include "yynet/poll_loop.h"
#include "yynet/select_loop.h"
#include "yynet/socket.h"

// 断言结果统计（沿用旧 selftest 的 PASS/SKIP 输出语义）
inline void check( const std::string& name,
                   bool ok,
                   const std::string& detail = "" )
{
    std::string msg = name;
    if ( !detail.empty() )
    {
        msg += "  -> " + detail;
    }
    if ( ok )
    {
        INFO( "  [PASS] " << msg );
    }
    else
    {
        FAIL( msg );
    }
}

inline void skip( const std::string& name, const std::string& why )
{
    INFO( "  [SKIP] " << name << "  -> " << why );
}

inline void section( const std::string& s )
{
    INFO( "== " << s << " ==" );
}

inline int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch() )
        .count();
}

// 轮询等待条件成立，最多 timeoutMs
template <typename Fn>
inline bool waitFor( Fn fn, int timeoutMs = 3000, int stepMs = 10 )
{
    int64_t deadline = nowMs() + timeoutMs;
    while ( nowMs() < deadline )
    {
        if ( fn() )
        {
            return true;
        }
        std::this_thread::sleep_for( std::chrono::milliseconds( stepMs ) );
    }
    return fn();
}

/************************************************************************
 * @brief   测试用的跨平台 fd 辅助
 * **********************************************************************
 * @remarks
 *   POSIX 用 pipe(2) + read/write；Windows 没有 pipe，改用一对已连接的
 *   loopback socket，并用 recv/send 收发。
 *   统一暴露 Socket::FdType，避免在 Windows 上把 SOCKET 截断成 int。
 ************************************************************************/
namespace yynettest {

// 建立一对可读写的 fd
inline bool makePipe( yynet::Socket::FdType& r, yynet::Socket::FdType& w )
{
#if defined( _WIN32 )
    yynet::Socket listener( AF_INET, SOCK_STREAM, IPPROTO_TCP );
    if ( !listener.isValid() )
    {
        return false;
    }
    if ( !listener.bind( yynet::SocketAddress( "127.0.0.1", 0 ) ) )
    {
        return false;
    }
    if ( !listener.listen( 1 ) )
    {
        return false;
    }

    sockaddr_storage ss {};
    int ssLen = static_cast<int>( sizeof( ss ) );
    if ( ::getsockname( listener.fd(),
                        reinterpret_cast<sockaddr*>( &ss ),
                        &ssLen )
         != 0 )
    {
        return false;
    }

    yynet::Socket client( AF_INET, SOCK_STREAM, IPPROTO_TCP );
    if ( !client.isValid() )
    {
        return false;
    }
    if ( ::connect( client.fd(),
                   reinterpret_cast<const sockaddr*>( &ss ),
                   ssLen )
         != 0 )
    {
        return false;
    }

    yynet::Socket::FdType server = listener.accept();
    if ( server == yynet::Socket::kInvalidFd )
    {
        return false;
    }
    r = server;
    w = client.release();
    return true;
#else
    int pipefd[ 2 ];
    if ( ::pipe( pipefd ) != 0 )
    {
        return false;
    }
    r = pipefd[ 0 ];
    w = pipefd[ 1 ];
    return true;
#endif
}

// 设为非阻塞
inline bool setFdNonBlocking( yynet::Socket::FdType fd )
{
#if defined( _WIN32 )
    u_long v = 1;
    return ::ioctlsocket( fd, FIONBIO, &v ) == 0;
#else
    int flags = ::fcntl( fd, F_GETFL, 0 );
    if ( flags == -1 )
    {
        return false;
    }
    return ::fcntl( fd, F_SETFL, flags | O_NONBLOCK ) == 0;
#endif
}

// 读：返回读到的字节数，<=0 表示无数据或出错
inline int fdRead( yynet::Socket::FdType fd, void* buf, size_t len )
{
#if defined( _WIN32 )
    return ::recv( fd, reinterpret_cast<char*>( buf ), static_cast<int>( len ), 0 );
#else
    return static_cast<int>( ::read( fd, buf, len ) );
#endif
}

// 写：返回写出的字节数
inline int fdWrite( yynet::Socket::FdType fd, const void* buf, size_t len )
{
#if defined( _WIN32 )
    return ::send( fd,
                   reinterpret_cast<const char*>( buf ),
                   static_cast<int>( len ),
                   0 );
#else
    return static_cast<int>( ::write( fd, buf, len ) );
#endif
}

// 关闭 fd
inline void fdClose( yynet::Socket::FdType fd )
{
#if defined( _WIN32 )
    ::closesocket( fd );
#else
    ::close( fd );
#endif
}

// 删除路径（Windows 的 AF_UNIX 同样会在磁盘上创建套接字文件）
inline void fdUnlink( const std::string& path )
{
#if defined( _WIN32 )
    ::DeleteFileA( path.c_str() );
#else
    ::unlink( path.c_str() );
#endif
}

// 取一个可写的临时路径（Windows 的 AF_UNIX 要求绝对路径）
inline std::string tempPath( const std::string& name )
{
#if defined( _WIN32 )
    char buf[ 260 ] = {};
    DWORD n = ::GetTempPathA( sizeof( buf ), buf );
    std::string dir = ( n > 0 ) ? std::string( buf, n ) : std::string( ".\\" );
    return dir + name;
#else
    const char* candidates[] = { "/tmp", "/data/local/tmp", "." };
    for ( const char* dir : candidates )
    {
        if ( ::access( dir, W_OK ) == 0 )
        {
            return std::string( dir ) + "/" + name;
        }
    }
    return "/tmp/" + name;
#endif
}
// 平台默认事件循环：Linux 用 epoll，其它平台用 poll（Windows 为 WSAPoll）
inline std::unique_ptr<yynet::EventLoopBase> makeEventLoop()
{
#if defined( __linux__ )
    auto ep = std::make_unique<yynet::EpollLoop>();
    if ( ep->init() )
    {
        return ep;
    }
#endif
    auto pl = std::make_unique<yynet::PollLoop>();
    if ( pl->init() )
    {
        return pl;
    }
    return std::make_unique<yynet::SelectLoop>();
}
}  // namespace yynettest
