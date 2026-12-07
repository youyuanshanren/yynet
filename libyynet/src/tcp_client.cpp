/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   同步连接成功（通常本地服务才会这样）
 * @file    tcp_client.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/tcp_client.h"

#include <cerrno>
#include <cstring>
#include <utility>

#include "yynet/epoll_loop.h"

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

TcpClient::TcpClient( EventLoopBase* loop )
    : loop_( loop )
{
}

TcpClient::~TcpClient()
{
    disconnect();
}

bool TcpClient::connect( const SocketAddress& peer )
{
    peer_ = peer;
    sock_ = Socket( peer.isIpv6() ? AF_INET6 : AF_INET, SOCK_STREAM, 0 );
    if ( !sock_.isValid() )
    {
        return false;
    }
    sock_.setNonBlocking();

    int ret = ::connect( sock_.fd(), peer.addr(), peer.addrLen() );
    if ( ret == 0 )
    {
        // 同步连接成功（通常本地服务才会这样）
        handleConnect();
        return true;
    }
    int err = errno;
#if defined( _WIN32 )
    if ( err == WSAEINPROGRESS )
    {
        err = EINPROGRESS;
    }
#endif
    if ( err != EINPROGRESS && err != EAGAIN && err != EWOULDBLOCK )
    {
        // 立即失败
        if ( reconnect_ )
        {
            scheduleReconnect_();
        }
        return false;
    }

    // 非阻塞 connect：注册写事件，内核连上后可写
    connecting_ = true;
    PollHandler h;
    h.fd      = sock_.fd();
    h.events  = PollEvent::kWrite;
    h.onWrite = [ this ]() { this->handleConnect(); };
    h.onError = [ this ]()
    {
        connecting_ = false;
        if ( reconnect_ )
        {
            scheduleReconnect_();
        }
        sock_.close();
    };
    loop_->addHandler( h );
    return true;
}

bool TcpClient::connect( const std::string& ip, int port )
{
    return connect( SocketAddress( ip, port ) );
}

void TcpClient::disconnect()
{
    reconnect_ = false;
    if ( auto ep = dynamic_cast<EpollLoop*>( loop_ ) )
    {
        if ( retryTimer_ != 0 )
        {
            ep->cancelTimer( retryTimer_ );
            retryTimer_ = 0;
        }
    }

    if ( sock_.isValid() )
    {
        loop_->removeHandler( sock_.fd() );
        sock_.close();
    }

    // close() 会触发 closeCb_ 再次加 mtx_，所以先在锁内摘出来，锁外再 close
    TcpConnection::Ptr conn;
    {
        std::lock_guard<std::mutex> lk( mtx_ );
        conn = conn_;
        conn_.reset();
        connected_  = false;
        connecting_ = false;
    }
    if ( conn )
    {
        conn->close();
    }
}

TcpConnection::Ptr TcpClient::connection() const
{
    std::lock_guard<std::mutex> lk( mtx_ );
    return conn_;
}

bool TcpClient::isConnected() const
{
    return connected_;
}

void TcpClient::handleConnect()
{
    connecting_ = false;
    // 先从事件循环里摘掉（我们只关心 connect 完成后的写事件）
    loop_->removeHandler( sock_.fd() );

    // 检查连接结果（getsockopt SO_ERROR）
    int err       = 0;
    socklen_t len = sizeof( err );
    sock_.getOption( SOL_SOCKET, SO_ERROR, &err, &len );
    if ( err != 0 )
    {
        // 连接失败
        sock_.close();
        if ( reconnect_ )
        {
            scheduleReconnect_();
        }
        return;
    }

    // 成功，转成 TcpConnection
    Socket::FdType fd = sock_.release();  // 把所有权让出去
    auto conn         = std::make_shared<TcpConnection>( fd, peer_, loop_ );

    {
        std::lock_guard<std::mutex> lk( mtx_ );
        conn_      = conn;
        connected_ = true;
    }

    conn->start();
    if ( connectionCb_ )
    {
        connectionCb_( conn );
    }

    // 放在用户回调之后追加：用户可能在里面 setCloseCallback，直接覆盖内部逻辑
    conn->addCloseCallback(
        [ this ]( TcpConnection::Ptr /*c*/ )
        {
            std::lock_guard<std::mutex> lk( mtx_ );
            connected_ = false;
            conn_.reset();
        } );
}

void TcpClient::scheduleReconnect_()
{
    if ( auto ep = dynamic_cast<EpollLoop*>( loop_ ) )
    {
        if ( retryTimer_ != 0 )
        {
            ep->cancelTimer( retryTimer_ );
        }
        retryTimer_ = ep->addTimer( reconnectIntervalMs_,
                                    [ this ]()
                                    {
                                        retryTimer_ = 0;
                                        connect( peer_ );
                                    } );
    }
}

}  // namespace yynet
