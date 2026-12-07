/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   WebSocket RFC 6455 的极简实现。
 * @file    websocket.h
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
#include <string>
#include <unordered_set>
#include <vector>

#include "yynet/event_loop.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/tcp_client.h"
#include "yynet/tcp_connection.h"
#include "yynet/tcp_server.h"

namespace yynet {

/************************************************************************
 * @brief   WebSocket RFC 6455 的极简实现。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          - 帧解析（FIN / opcode / mask / payload）
 *          - 握手（HTTP GET / Upgrade）
 *          - 支持 ping/pong
 *          - 文本 / 二进制消息
 *          不支持：
 *          - 分片（所有帧都是 FIN=1）
 *          - 压缩
 *          - 子协议协商（只回一个 Sec-WebSocket-Protocol）
 *          通过 WsServer / WsClient 两个类暴露：
 *            auto srv = yynet::WsServer(loop);
 *            srv.listen(8080);
 *            srv.setMessageCallback([](WsConnPtr c, const std::string& msg){
 * ... });
 ************************************************************************/
class YYNET_API WsConnection : public std::enable_shared_from_this<WsConnection>
{
public:
    using Ptr = std::shared_ptr<WsConnection>;

    enum class Opcode : uint8_t
    {
        Continuation = 0x0,
        Text         = 0x1,
        Binary       = 0x2,
        Close        = 0x8,
        Ping         = 0x9,
        Pong         = 0xA
    };

    using MessageCallback =
        std::function<void( WsConnection::Ptr, Opcode, const std::string& )>;
    using CloseCallback = std::function<void( WsConnection::Ptr )>;

    explicit WsConnection( TcpConnection::Ptr tcp );
    ~WsConnection();

    void setMessageCallback( MessageCallback cb ) { msgCb_ = std::move( cb ); }

    void setCloseCallback( CloseCallback cb )
    {
        closeCbs_.clear();
        if ( cb )
        {
            closeCbs_.push_back( std::move( cb ) );
        }
    }

    void addCloseCallback( CloseCallback cb )
    {
        if ( cb )
        {
            closeCbs_.push_back( std::move( cb ) );
        }
    }

    // ---- 握手 ----
    // 服务端：对刚 accept 到的原始 TCP 连接做握手
    bool doServerHandshake();

    // 客户端：发起握手（在 connect 成功的回调里调用）
    void doClientHandshake( const std::string& host = "",
                            const std::string& path = "/" );

    bool isHandshaked() const { return handshaked_; }

    // ---- 发送 ----
    void sendText( const std::string& s );
    void sendBinary( const void* data, size_t len );
    void sendClose( uint16_t code = 1000, const std::string& reason = "" );
    void sendPing( const std::string& payload = "" );
    void sendPong( const std::string& payload = "" );

    // ---- 访问 ----
    TcpConnection::Ptr tcp() const { return tcp_; }

private:
    void onTcpMessage_( TcpConnection::Ptr, const Buffer& buf );

    // 客户端：解析服务端的 101 响应
    bool doClientHandshakeResponse_();

    // 帧解析：从 buf 中剥出完整帧
    // 返回成功解析出的帧数；不完整则返回 0
    size_t parseFrames_( const Buffer& buf,
                         std::vector<std::pair<Opcode, std::string>>& out,
                         size_t& consumed );

    // 帧编码（不带 mask，服务端发给客户端时用）
    static std::string encodeFrame_( Opcode op, const std::string& payload );
    // 帧编码（带 mask，客户端发给服务端时用）
    static std::string encodeFrameMasked_( Opcode op,
                                           const std::string& payload );

    // 内部消息缓冲（握手未完成前先收着）
    TcpConnection::Ptr tcp_;
    bool handshaked_ { false };
    bool clientMode_ { false };
    Buffer handshakeBuf_;

    MessageCallback msgCb_;
    std::vector<CloseCallback> closeCbs_;
};

/************************************************************************
 * @brief   WebSocket 服务器：TcpServer + WsConnection 升级。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
class YYNET_API WsServer
{
    DELETE_COPY_MOVE( WsServer )

public:
    using ConnectionCallback = std::function<void( WsConnection::Ptr )>;
    using MessageCallback    = std::function<
        void( WsConnection::Ptr, WsConnection::Opcode, const std::string& )>;

    explicit WsServer( EventLoopBase* loop );
    ~WsServer();

    bool listen( const std::string& ip, int port );
    bool listen( int port );

    void stop();

    void setConnectionCallback( ConnectionCallback cb )
    {
        connCb_ = std::move( cb );
    }

    void setMessageCallback( MessageCallback cb ) { msgCb_ = std::move( cb ); }

    size_t connectionCount() const { return tcp_.connectionCount(); }

private:
    EventLoopBase* loop_;
    TcpServer tcp_;

    ConnectionCallback connCb_;
    MessageCallback msgCb_;

    // 持有已升级的连接，避免 WsConnection 提前析构导致回调悬空
    mutable std::mutex mtx_;
    std::unordered_set<WsConnection::Ptr> conns_;
};

/************************************************************************
 * @brief   WebSocket 客户端：TcpClient + WsConnection 升级。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
class YYNET_API WsClient
{
    DELETE_COPY_MOVE( WsClient )

public:
    using ConnectedCallback = std::function<void( WsConnection::Ptr )>;
    using MessageCallback   = std::function<
        void( WsConnection::Ptr, WsConnection::Opcode, const std::string& )>;

    explicit WsClient( EventLoopBase* loop );
    ~WsClient();

    bool connect( const std::string& host,
                  int port,
                  const std::string& path = "/" );
    void disconnect();

    void setConnectedCallback( ConnectedCallback cb )
    {
        connectedCb_ = std::move( cb );
    }

    void setMessageCallback( MessageCallback cb ) { msgCb_ = std::move( cb ); }

    WsConnection::Ptr connection() const { return ws_; }

private:
    EventLoopBase* loop_;
    TcpClient tcp_;

    ConnectedCallback connectedCb_;
    MessageCallback msgCb_;

    WsConnection::Ptr ws_;
    std::string lastPath_ { "/" };
};

}  // namespace yynet
