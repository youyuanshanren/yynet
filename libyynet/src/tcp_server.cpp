/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   先把集合里的连接挪出来，再在锁外 close：
 * @file    tcp_server.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/tcp_server.h"

#include <cerrno>
#include <cstring>
#include <utility>
#include <vector>

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yynet {

TcpServer::TcpServer( EventLoopBase* loop )
    : loop_( loop )
{
}

TcpServer::~TcpServer()
{
    stop();
}

bool TcpServer::listen( const SocketAddress& addr )
{
    listenFd_ = Socket( addr.isIpv6() ? AF_INET6 : AF_INET, SOCK_STREAM, 0 );
    if ( !listenFd_.isValid() )
    {
        return false;
    }

    listenFd_.setNonBlocking();
    listenFd_.setReuseAddr();
    listenFd_.setReusePort();

    if ( !listenFd_.bind( addr ) )
    {
        return false;
    }
    if ( !listenFd_.listen() )
    {
        return false;
    }

    local_     = addr;
    listening_ = true;

    PollHandler h;
    h.fd     = listenFd_.fd();
    h.events = PollEvent::kRead;
    h.onRead = [ this ]() { this->handleAccept(); };
    loop_->addHandler( h );

    return true;
}

bool TcpServer::listen( const std::string& ip, int port )
{
    return listen( SocketAddress( ip, port ) );
}

void TcpServer::stop()
{
    if ( !listening_ )
    {
        return;
    }
    listening_ = false;
    if ( loop_ )
    {
        loop_->removeHandler( listenFd_.fd() );
    }
    listenFd_.close();

    // 先把集合里的连接挪出来，再在锁外 close：
    // close() 会触发 closeCb_ -> 再次加 mtx_，持锁 close 会自死锁
    std::vector<TcpConnection::Ptr> conns;
    {
        std::lock_guard<std::mutex> lk( mtx_ );
        conns.assign( connections_.begin(), connections_.end() );
        connections_.clear();
    }
    for ( auto& c : conns )
    {
        c->close();
    }
}

size_t TcpServer::connectionCount() const
{
    std::lock_guard<std::mutex> lk( mtx_ );
    return connections_.size();
}

std::shared_ptr<TcpConnection> TcpServer::makeConnection_(
    Socket::FdType fd,
    const SocketAddress& peer )
{
    return std::make_shared<TcpConnection>( fd, peer, loop_ );
}

void TcpServer::handleAccept()
{
    // accept 直到 EAGAIN
    while ( true )
    {
        SocketAddress peer;
        Socket::FdType fd = listenFd_.accept( &peer );
        if ( fd == Socket::kInvalidFd )
        {
            int err = Socket::lastError();
            if ( Socket::isWouldBlock( err ) )
            {
                break;
            }
            // 其他错误，暂时忽略
            continue;
        }

        auto conn = makeConnection_( fd, peer );
        {
            std::lock_guard<std::mutex> lk( mtx_ );
            connections_.insert( conn );
        }

        // 连接关闭时从集合里移除（追加而不是覆盖用户的 close 回调）
        conn->addCloseCallback(
            [ this ]( TcpConnection::Ptr c )
            {
                std::lock_guard<std::mutex> lk( mtx_ );
                connections_.erase( c );
            } );

        // 先 start() 再回调用户：回调里 isConnected()/send() 语义才正确
        conn->start();

        if ( connectionCb_ )
        {
            connectionCb_( conn );
        }
    }
}

}  // namespace yynet
