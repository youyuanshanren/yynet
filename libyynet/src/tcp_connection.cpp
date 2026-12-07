/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   接管 fd：非阻塞 + TCP_NODELAY
 * @file    tcp_connection.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/tcp_connection.h"

#include <cerrno>
#include <cstring>
#include <utility>

#if defined( _WIN32 )
#include <winsock2.h>
typedef int socklen_t;
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

TcpConnection::TcpConnection( Socket::FdType fd,
                              SocketAddress peer,
                              EventLoopBase* loop )
    : socket_( fd )
    , peer_( std::move( peer ) )
    , loop_( loop )
{
    // 接管 fd：非阻塞 + TCP_NODELAY
    socket_.setNonBlocking();
    socket_.setNoDelay();
}

TcpConnection::~TcpConnection()
{
    close();
}

void TcpConnection::start()
{
    connected_ = true;
    PollHandler h;
    h.fd      = socket_.fd();
    h.events  = PollEvent::kRead;
    h.onRead  = [ self = shared_from_this() ]() { self->handleRead(); };
    h.onWrite = [ self = shared_from_this() ]() { self->handleWrite(); };
    h.onClose = [ self = shared_from_this() ]() { self->handleClose(); };
    h.onError = [ self = shared_from_this() ]() { self->handleError(); };
    loop_->addHandler( h );
}

void TcpConnection::send( const void* data, size_t len )
{
    if ( !connected_ || !data || len == 0 )
    {
        return;
    }

    // 直接写：如果 outputBuf_ 为空，优先先写一下能写多少
    if ( outputBuf_.readableBytes() == 0 )
    {
#if defined( _WIN32 )
        int flags = 0;
#else
        int flags = 0;  // MSG_NOSIGNAL 可选
#endif
        ssize_t n = ::send( socket_.fd(),
                            reinterpret_cast<const char*>( data ),
                            static_cast<int>( len ),
                            flags );
        if ( n < 0 )
        {
            if ( errno != EAGAIN && errno != EWOULDBLOCK )
            {
                handleError();
                return;
            }
            // 内核缓冲满，走 outputBuf_
            n = 0;
        }
        if ( static_cast<size_t>( n ) == len )
        {
            return;
        }

        data = reinterpret_cast<const char*>( data ) + n;
        len -= static_cast<size_t>( n );
    }

    // 剩余写到 outputBuf_
    outputBuf_.append( data, len );
    enableWriting_();
}

void TcpConnection::send( const std::string& s )
{
    send( s.data(), s.size() );
}

void TcpConnection::send( const Buffer& buf )
{
    size_t n = buf.readableBytes();
    send( buf.peek(), n );
}

void TcpConnection::shutdown()
{
    if ( !connected_ )
    {
        return;
    }
#if defined( _WIN32 )
    ::shutdown( socket_.fd(), SD_SEND );
#else
    ::shutdown( socket_.fd(), SHUT_WR );
#endif
}

void TcpConnection::close()
{
    if ( !connected_ && !socket_.isValid() )
    {
        return;
    }

    connected_ = false;
    if ( loop_ )
    {
        loop_->removeHandler( socket_.fd() );
    }

    Socket fd = std::move( socket_ );  // 让 socket_ 先置空，fd 还在这里
    SocketAddress peer = std::move( peer_ );
    loop_              = nullptr;

    // 调用回调（让调用方感知关闭），然后 fd 随局部对象析构关闭
    if ( !closeCbs_.empty() )
    {
        auto cbs = closeCbs_;  // 拷贝一份：回调里可能再次 set/追加
        if ( auto self = weak_from_this().lock() )
        {
            for ( auto& cb : cbs )
            {
                if ( cb )
                {
                    cb( self );
                }
            }
        }
        else
        {
            for ( auto& cb : cbs )
            {
                if ( cb )
                {
                    cb( nullptr );
                }
            }
        }
    }
}

// ---- callbacks ----

void TcpConnection::handleRead()
{
    char buf[ 4096 ];
    ssize_t n = 0;
    while ( true )
    {
        n = ::recv( socket_.fd(), buf, sizeof( buf ), 0 );
        if ( n > 0 )
        {
            inputBuf_.append( buf, static_cast<size_t>( n ) );
            continue;
        }
        if ( n == 0 )
        {
            handleClose();
            return;
        }
        // n < 0
        int err = errno;
        if ( err == EAGAIN || err == EWOULDBLOCK )
        {
            break;
        }
        handleError();
        return;
    }

    // 触发 message 回调
    if ( messageCb_ )
    {
        if ( auto self = weak_from_this().lock() )
        {
            messageCb_( self, inputBuf_ );
        }
    }
}

void TcpConnection::handleWrite()
{
    if ( !outputBuf_.readableBytes() )
    {
        disableWriting_();
        if ( writeDoneCb_ )
        {
            if ( auto self = weak_from_this().lock() )
            {
                writeDoneCb_( self );
            }
        }
        return;
    }

    ssize_t n = ::send( socket_.fd(),
                        outputBuf_.peek(),
                        static_cast<int>( outputBuf_.readableBytes() ),
                        0 );
    if ( n < 0 )
    {
        int err = errno;
        if ( err == EAGAIN || err == EWOULDBLOCK )
        {
            return;
        }
        handleError();
        return;
    }
    outputBuf_.retrieve( static_cast<size_t>( n ) );

    if ( outputBuf_.readableBytes() == 0 )
    {
        disableWriting_();
        if ( writeDoneCb_ )
        {
            if ( auto self = weak_from_this().lock() )
            {
                writeDoneCb_( self );
            }
        }
        // 如果已经 shutdown 并且 outputBuf 清空了，就 close
        // 这个场景由外部处理，这里不主动关
    }
}

void TcpConnection::handleClose()
{
    close();
}

void TcpConnection::handleError()
{
    // 打印一下错误（可选），然后关闭
    close();
}

// ---- helpers ----

void TcpConnection::enableWriting_()
{
    if ( writingEnabled_ )
    {
        return;
    }
    writingEnabled_ = true;
    loop_->updateHandler( socket_.fd(), PollEvent::kRead | PollEvent::kWrite );
}

void TcpConnection::disableWriting_()
{
    if ( !writingEnabled_ )
    {
        return;
    }
    writingEnabled_ = false;
    loop_->updateHandler( socket_.fd(), PollEvent::kRead );
}

}  // namespace yynet
