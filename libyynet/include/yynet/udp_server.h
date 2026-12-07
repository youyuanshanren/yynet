/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   UDP 服务端（收包 + sendto 回复）
 * @file    udp_server.h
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

#include "yynet/event_loop.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

namespace yynet {

/************************************************************************
 * @brief   UDP 服务端（收包 + sendto 回复）
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
class YYNET_API UdpServer
{
    DELETE_COPY_MOVE( UdpServer )

public:
    using RecvCallback = std::function<
        void( const char* data, size_t len, const SocketAddress& from )>;

    UdpServer( EventLoopBase* loop );
    ~UdpServer();

    bool bind( const SocketAddress& local );
    bool bind( int port );  // 0.0.0.0:port
    bool bind( const std::string& ip, int port );

    Socket::FdType fd() const { return sock_.fd(); }

    void stop();

    void setRecvCallback( RecvCallback cb ) { recvCb_ = std::move( cb ); }

    // 发送到指定对端
    bool sendTo( const void* data, size_t len, const SocketAddress& peer );
    bool sendTo( const std::string& s, const SocketAddress& peer );

    // Socket 选项（转发）
    bool setBroadcast() { return sock_.setBroadcast(); }

    bool setReuseAddr() { return sock_.setReuseAddr(); }

    bool setReceiveBuffer( int s ) { return sock_.setReceiveBuffer( s ); }

    bool setSendBuffer( int s ) { return sock_.setSendBuffer( s ); }

    const SocketAddress& localAddress() const { return local_; }

private:
    void handleRead();

    EventLoopBase* loop_;
    Socket sock_;
    SocketAddress local_;
    bool running_ { false };

    RecvCallback recvCb_;
};

}  // namespace yynet
