/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   WSAStartup/WSACleanup 做一次，挂在进程生命周期里
 * @file    socket.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/socket.h"

#include <cerrno>
#include <cstring>
#include <sstream>

#if defined( _WIN32 )
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment( lib, "ws2_32.lib" )

// WSAStartup/WSACleanup 做一次，挂在进程生命周期里
namespace {
struct WsaInit
{
    WsaInit()
    {
        WSADATA wsa;
        WSAStartup( MAKEWORD( 2, 2 ), &wsa );
    }

    ~WsaInit() { WSACleanup(); }
} g_wsaInit;
}  // namespace
#else
#include <fcntl.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

Socket::Socket() = default;

Socket::Socket( FdType fd )
    : fd_( fd )
{
}

Socket::Socket( int family, int type, int protocol )
{
    fd_ = ::socket( family, type, protocol );
}

Socket::~Socket()
{
    close();
}

Socket::Socket( Socket&& o ) noexcept
    : fd_( o.fd_ )
{
    o.fd_ = kInvalidFd;
}

Socket& Socket::operator=( Socket&& o ) noexcept
{
    if ( this != &o )
    {
        close();
        fd_   = o.fd_;
        o.fd_ = kInvalidFd;
    }
    return *this;
}

Socket::FdType Socket::release()
{
    FdType f = fd_;
    fd_      = kInvalidFd;
    return f;
}

void Socket::close()
{
    if ( fd_ == kInvalidFd )
    {
        return;
    }
#if defined( _WIN32 )
    ::closesocket( fd_ );
#else
    ::close( fd_ );
#endif
    fd_ = kInvalidFd;
}

// ---- 选项 ----

bool Socket::setNonBlocking()
{
#if defined( _WIN32 )
    u_long v = 1;
    return ::ioctlsocket( fd_, FIONBIO, &v ) == 0;
#else
    int flags = ::fcntl( fd_, F_GETFL, 0 );
    if ( flags == -1 )
    {
        return false;
    }
    return ::fcntl( fd_, F_SETFL, flags | O_NONBLOCK ) == 0;
#endif
}

bool Socket::setReuseAddr()
{
    int v = 1;
    return setOption( SOL_SOCKET, SO_REUSEADDR, &v, sizeof( v ) );
}

bool Socket::setReusePort()
{
#if defined( SO_REUSEPORT )
    int v = 1;
    return setOption( SOL_SOCKET, SO_REUSEPORT, &v, sizeof( v ) );
#elif defined( _WIN32 )
    // Windows 没有 SO_REUSEPORT，语义上用 SO_REUSEADDR 近似：
    // 允许多个套接字绑定到同一个本地地址端口
    int v = 1;
    return setOption( SOL_SOCKET, SO_REUSEADDR, &v, sizeof( v ) );
#else
    return false;
#endif
}

bool Socket::setKeepAlive( int idleSec, int intervalSec, int count )
{
    int v = 1;
    if ( !setOption( SOL_SOCKET, SO_KEEPALIVE, &v, sizeof( v ) ) )
    {
        return false;
    }
#if defined( TCP_KEEPIDLE ) && defined( TCP_KEEPINTVL ) \
    && defined( TCP_KEEPCNT )
    int idle = idleSec, intv = intervalSec, cnt = count;
    setOption( IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof( idle ) );
    setOption( IPPROTO_TCP, TCP_KEEPINTVL, &intv, sizeof( intv ) );
    setOption( IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof( cnt ) );
#else
    (void)idleSec;
    (void)intervalSec;
    (void)count;
#endif
    return true;
}

bool Socket::setNoDelay()
{
    int v = 1;
    return setOption( IPPROTO_TCP, TCP_NODELAY, &v, sizeof( v ) );
}

bool Socket::setBroadcast()
{
    int v = 1;
    return setOption( SOL_SOCKET, SO_BROADCAST, &v, sizeof( v ) );
}

bool Socket::setReceiveBuffer( int size )
{
    return setOption( SOL_SOCKET, SO_RCVBUF, &size, sizeof( size ) );
}

bool Socket::setSendBuffer( int size )
{
    return setOption( SOL_SOCKET, SO_SNDBUF, &size, sizeof( size ) );
}

bool Socket::getOption( int level,
                        int optname,
                        void* val,
                        socklen_t* len ) const
{
    return ::getsockopt(
               fd_, level, optname, reinterpret_cast<char*>( val ), len )
           == 0;
}

bool Socket::setOption( int level,
                        int optname,
                        const void* val,
                        socklen_t len ) const
{
    return ::setsockopt(
               fd_, level, optname, reinterpret_cast<const char*>( val ), len )
           == 0;
}

// ---- 基础操作 ----

bool Socket::bind( const SocketAddress& addr )
{
    return ::bind( fd_, addr.addr(), addr.addrLen() ) == 0;
}

bool Socket::listen( int backlog )
{
    return ::listen( fd_, backlog ) == 0;
}

Socket::FdType Socket::accept( SocketAddress* peer )
{
    sockaddr_storage sa {};
    socklen_t len = sizeof( sa );
    FdType c      = ::accept( fd_, reinterpret_cast<sockaddr*>( &sa ), &len );
    if ( c == kInvalidFd )
    {
        return kInvalidFd;
    }
    if ( peer )
    {
        *peer = SocketAddress( reinterpret_cast<sockaddr*>( &sa ), len );
    }
    return c;
}

// ---- error ----

int Socket::lastError()
{
#if defined( _WIN32 )
    return WSAGetLastError();
#else
    return errno;
#endif
}

std::string Socket::errorString( int err )
{
    std::ostringstream oss;
    oss << "err=" << err;
#if defined( _WIN32 )
    LPSTR msg = nullptr;
    size_t n  = FormatMessageA( FORMAT_MESSAGE_ALLOCATE_BUFFER
                                    | FORMAT_MESSAGE_FROM_SYSTEM
                                    | FORMAT_MESSAGE_IGNORE_INSERTS,
                                nullptr,
                                static_cast<DWORD>( err ),
                                0,
                                reinterpret_cast<LPSTR>( &msg ),
                                0,
                                nullptr );
    if ( msg && n > 0 )
    {
        std::string s( msg, n );
        LocalFree( msg );
        oss << ": " << s;
    }
#else
    char buf[ 256 ] = {};
    // strerror_r 有两版：
    //   GNU：返回 const char*（可能等于 buf 或静态 buffer）
    //   XSI：返回 int（0=成功，buf 仍然填入）
#if defined( _GNU_SOURCE ) || defined( __linux__ )
    const char* s = ::strerror_r( err, buf, sizeof( buf ) );
    oss << ": " << ( s ? s : buf );
#else
    ::strerror_r( err, buf, sizeof( buf ) );
    oss << ": " << buf;
#endif
#endif
    return oss.str();
}
bool Socket::isWouldBlock( int err )
{
#if defined( _WIN32 )
    return err == WSAEWOULDBLOCK || err == WSAETIMEDOUT;
#else
    return err == EAGAIN || err == EWOULDBLOCK;
#endif
}
bool Socket::isInterrupted( int err )
{
#if defined( _WIN32 )
    return err == WSAEINTR;
#else
    return err == EINTR;
#endif
}

}  // namespace yynet
