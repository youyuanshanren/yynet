/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   Windows 无 UDS stub
 * @file    unix_socket.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/unix_socket.h"

#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <utility>

#if defined( _WIN32 )
// Windows 无 UDS stub
#include <winsock2.h>
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace yynet {

UnixSocket::UnixSocket( Type type )
    : type_( type )
    , fd_( AF_UNIX, static_cast<int>( type ), 0 )
{
}

UnixSocket::UnixSocket( Socket&& sock,
                        const std::string& peerPath,
                        bool connected )
    : type_( Type::Stream )
    , fd_( std::move( sock ) )
    , peerPath_( peerPath )
    , connected_( connected )
{
}

UnixSocket::~UnixSocket()
{
    close();
}

UnixSocket::UnixSocket( UnixSocket&& o ) noexcept
    : type_( o.type_ )
    , fd_( std::move( o.fd_ ) )
    , path_( std::move( o.path_ ) )
    , peerPath_( std::move( o.peerPath_ ) )
    , listening_( o.listening_ )
    , connected_( o.connected_ )
{
    o.listening_ = false;
    o.connected_ = false;
}

UnixSocket& UnixSocket::operator=( UnixSocket&& o ) noexcept
{
    if ( this != &o )
    {
        close();
        type_        = o.type_;
        fd_          = std::move( o.fd_ );
        path_        = std::move( o.path_ );
        peerPath_    = std::move( o.peerPath_ );
        listening_   = o.listening_;
        connected_   = o.connected_;
        o.listening_ = false;
        o.connected_ = false;
    }
    return *this;
}

bool UnixSocket::listen( const std::string& path, int backlog )
{
#if defined( _WIN32 )
    // Windows 10 1803+ 支持 AF_UNIX。
    // bind 的路径必须是绝对路径（文件系统路径）。
    // 与 POSIX 不同，Windows 的 AF_UNIX 会真的在磁盘上创建一个套接字文件，
    // 且文件已存在时 bind 会失败（WSAEADDRINUSE / 10048），
    // 因此这里先删除同名旧文件。
    path_ = path;
    ::DeleteFileA( path.c_str() );

    sockaddr_un sa {};
    sa.sun_family  = AF_UNIX;
    size_t maxLen  = sizeof( sa.sun_path ) - 1;
    size_t copyLen = std::min( path.size(), maxLen );
    std::memcpy( sa.sun_path, path.data(), copyLen );
    sa.sun_path[ copyLen ] = '\0';

    socklen_t len = static_cast<socklen_t>( offsetof( sockaddr_un, sun_path )
                                            + copyLen + 1 );

    if ( ::bind( fd_.fd(), reinterpret_cast<sockaddr*>( &sa ), len ) < 0 )
    {
        return false;
    }
    if ( ::listen( fd_.fd(), backlog ) < 0 )
    {
        return false;
    }

    listening_ = true;
    return true;
#else
    path_ = path;

    ::unlink( path.c_str() );

    sockaddr_un sa {};
    sa.sun_family  = AF_UNIX;
    size_t maxLen  = sizeof( sa.sun_path ) - 1;
    size_t copyLen = std::min( path.size(), maxLen );
    std::memcpy( sa.sun_path, path.data(), copyLen );
    sa.sun_path[ copyLen ] = '\0';

    socklen_t len = static_cast<socklen_t>( offsetof( sockaddr_un, sun_path )
                                            + copyLen + 1 );

    if ( ::bind( fd_.fd(), reinterpret_cast<sockaddr*>( &sa ), len ) < 0 )
    {
        return false;
    }
    if ( ::listen( fd_.fd(), backlog ) < 0 )
    {
        return false;
    }

    listening_ = true;
    return true;
#endif
}

UnixSocket UnixSocket::accept()
{
    UnixSocket out;
    if ( !accept( out ) )
    {
        throw std::runtime_error( "UnixSocket::accept failed" );
    }
    return out;
}

bool UnixSocket::accept( UnixSocket& out )
{
#if defined( _WIN32 )
    sockaddr_un sa {};
    socklen_t len = sizeof( sa );
    Socket::FdType c =
        ::accept( fd_.fd(), reinterpret_cast<sockaddr*>( &sa ), &len );
    if ( c == Socket::kInvalidFd )
    {
        return false;
    }
    Socket sock( c );
    out = UnixSocket( std::move( sock ), std::string( sa.sun_path ), true );
    return true;
#else
    sockaddr_un sa {};
    socklen_t len = sizeof( sa );
    int c = ::accept( fd_.fd(), reinterpret_cast<sockaddr*>( &sa ), &len );
    if ( c < 0 )
    {
        return false;
    }
    Socket sock( c );
    out = UnixSocket( std::move( sock ), std::string( sa.sun_path ), true );
    return true;
#endif
}

bool UnixSocket::accept( int& outFd )
{
#if defined( _WIN32 )
    Socket::FdType c = ::accept( fd_.fd(), nullptr, nullptr );
    if ( c == Socket::kInvalidFd )
    {
        return false;
    }
    outFd = static_cast<int>( c );
    return true;
#else
    outFd = ::accept( fd_.fd(), nullptr, nullptr );
    return outFd >= 0;
#endif
}

bool UnixSocket::connect( const std::string& path )
{
#if defined( _WIN32 )
    // Windows 10 1803+ 支持 AF_UNIX，路径需为绝对路径
    sockaddr_un sa {};
    sa.sun_family  = AF_UNIX;
    size_t maxLen  = sizeof( sa.sun_path ) - 1;
    size_t copyLen = std::min( path.size(), maxLen );
    std::memcpy( sa.sun_path, path.data(), copyLen );
    sa.sun_path[ copyLen ] = '\0';

    socklen_t len = static_cast<socklen_t>( offsetof( sockaddr_un, sun_path )
                                            + copyLen + 1 );
    if ( ::connect( fd_.fd(), reinterpret_cast<sockaddr*>( &sa ), len ) < 0 )
    {
        return false;
    }

    peerPath_  = path;
    connected_ = true;
    return true;
#else
    sockaddr_un sa {};
    sa.sun_family  = AF_UNIX;
    size_t maxLen  = sizeof( sa.sun_path ) - 1;
    size_t copyLen = std::min( path.size(), maxLen );
    std::memcpy( sa.sun_path, path.data(), copyLen );
    sa.sun_path[ copyLen ] = '\0';

    socklen_t len = static_cast<socklen_t>( offsetof( sockaddr_un, sun_path )
                                            + copyLen + 1 );
    if ( ::connect( fd_.fd(), reinterpret_cast<sockaddr*>( &sa ), len ) < 0 )
    {
        return false;
    }

    peerPath_  = path;
    connected_ = true;
    return true;
#endif
}

ssize_t UnixSocket::send( const void* data, size_t len )
{
#if defined( _WIN32 )
    int n = ::send( fd_.fd(),
                    reinterpret_cast<const char*>( data ),
                    static_cast<int>( len ),
                    0 );
    return n < 0 ? -1 : static_cast<ssize_t>( n );
#else
    return ::send( fd_.fd(),
                   reinterpret_cast<const char*>( data ),
                   static_cast<int>( len ),
                   0 );
#endif
}

ssize_t UnixSocket::recv( void* buf, size_t maxLen )
{
#if defined( _WIN32 )
    int n = ::recv( fd_.fd(),
                    reinterpret_cast<char*>( buf ),
                    static_cast<int>( maxLen ),
                    0 );
    return n < 0 ? -1 : static_cast<ssize_t>( n );
#else
    return ::recv( fd_.fd(),
                   reinterpret_cast<char*>( buf ),
                   static_cast<int>( maxLen ),
                   0 );
#endif
}

void UnixSocket::close()
{
    if ( fd_.isValid() )
    {
        // 关闭时删除磁盘上的套接字文件（Windows 的 AF_UNIX 也会创建文件）
        if ( !path_.empty() )
        {
#if defined( _WIN32 )
            ::DeleteFileA( path_.c_str() );
#else
            ::unlink( path_.c_str() );
#endif
        }
        fd_.close();
    }
    listening_ = false;
    connected_ = false;
}

}  // namespace yynet
