/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   UDP 客户端：可以是「已 connect」也可以是「未 connect」。
 * @file    udp_client.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <functional>
#include <mutex>

#include "yynet/event_loop.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

namespace yynet {

/************************************************************************
 * @brief   UDP 客户端：可以是「已 connect」也可以是「未 connect」。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          connect() 之后可以直接 send()，内核自动填充对端；
 *          未 connect 必须用 sendTo()。
 ************************************************************************/
class YYNET_API UdpClient
{
    DELETE_COPY_MOVE( UdpClient )

public:
    using RecvCallback = std::function<
        void( const char* data, size_t len, const SocketAddress& from )>;

    UdpClient( EventLoopBase* loop );
    ~UdpClient();

    bool connect( const SocketAddress& peer );  // 调用后 send() 可直接用
    bool bind( const SocketAddress& local );    // 可选：绑定本地端口
    bool bind( const std::string& ip, int port );

    Socket::FdType fd() const { return sock_.fd(); }

    void stop();

    void setRecvCallback( RecvCallback cb ) { recvCb_ = std::move( cb ); }

    // connect 模式下可用
    bool send( const void* data, size_t len );
    bool send( const std::string& s );

    // 随时可用
    bool sendTo( const void* data, size_t len, const SocketAddress& peer );
    bool sendTo( const std::string& s, const SocketAddress& peer );

    // Socket 选项
    bool setBroadcast() { return sock_.setBroadcast(); }

    bool setMulticastLoopback( bool enable );
    bool setMulticastTTL( int ttl );

private:
    void handleRead();

    EventLoopBase* loop_;
    Socket sock_;
    SocketAddress peer_;
    SocketAddress local_;
    bool running_ { false };
    bool connected_ { false };

    RecvCallback recvCb_;
};

}  // namespace yynet
