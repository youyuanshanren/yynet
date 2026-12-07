/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   TCP 服务器：bind + listen，accept 新连接并生成 TcpConnection。
 * @file    tcp_server.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <unordered_set>

#include "yynet/event_loop.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"
#include "yynet/tcp_connection.h"

namespace yynet {

/************************************************************************
 * @brief   TCP 服务器：bind + listen，accept 新连接并生成 TcpConnection。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          accept 本身是一个非阻塞 poll 事件，在 EventLoop 上监听。
 *          新连接默认开启 non-blocking、TCP_NODELAY。
 ************************************************************************/
class YYNET_API TcpServer
{
    DELETE_COPY_MOVE( TcpServer )

public:
    using ConnectionCallback = std::function<void( TcpConnection::Ptr )>;

    TcpServer( EventLoopBase* loop );
    ~TcpServer();

    bool listen( const SocketAddress& addr );
    bool listen( const std::string& ip, int port );

    void stop();

    void setConnectionCallback( ConnectionCallback cb )
    {
        connectionCb_ = std::move( cb );
    }

    size_t connectionCount() const;

    const SocketAddress& localAddress() const { return local_; }

private:
    void handleAccept();

    EventLoopBase* loop_;
    Socket listenFd_;
    SocketAddress local_;
    bool listening_ { false };

    ConnectionCallback connectionCb_;

    mutable std::mutex mtx_;
    std::unordered_set<TcpConnection::Ptr> connections_;

    std::shared_ptr<TcpConnection> makeConnection_( Socket::FdType fd,
                                                    const SocketAddress& peer );
};

}  // namespace yynet
