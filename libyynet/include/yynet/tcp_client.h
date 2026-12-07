/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   TCP 客户端：connect 到远端，返回 TcpConnection。
 * @file    tcp_client.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>

#include "yynet/epoll_loop.h"
#include "yynet/event_loop.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"
#include "yynet/tcp_connection.h"

namespace yynet {

/************************************************************************
 * @brief   TCP 客户端：connect 到远端，返回 TcpConnection。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          支持自动重连（connect 失败或远端断开后按 interval 重试）。
 *          connect 是异步：调用后立即返回；真正连接成功后会触发
 *          ConnectionCallback，里面拿到 TcpConnection::Ptr。
 ************************************************************************/
class YYNET_API TcpClient
{
    DELETE_COPY_MOVE( TcpClient )

public:
    using ConnectionCallback = std::function<void( TcpConnection::Ptr )>;

    TcpClient( EventLoopBase* loop );
    ~TcpClient();

    bool connect( const SocketAddress& peer );
    bool connect( const std::string& ip, int port );
    void disconnect();

    void setConnectionCallback( ConnectionCallback cb )
    {
        connectionCb_ = std::move( cb );
    }

    void setReconnect( bool enable, int intervalMs = 3000 )
    {
        reconnect_           = enable;
        reconnectIntervalMs_ = intervalMs;
    }

    TcpConnection::Ptr connection() const;
    bool isConnected() const;

    const SocketAddress& peerAddress() const { return peer_; }

private:
    void handleConnect();
    void scheduleReconnect_();

    EventLoopBase* loop_;
    SocketAddress peer_;
    Socket sock_;
    bool connecting_ { false };
    bool connected_ { false };
    bool reconnect_ { true };
    int reconnectIntervalMs_ { 3000 };

    ConnectionCallback connectionCb_;

    mutable std::mutex mtx_;
    TcpConnection::Ptr conn_;

    EpollLoop::TimerId retryTimer_ { 0 };
};

}  // namespace yynet
