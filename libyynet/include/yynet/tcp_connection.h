/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   一条 TCP 连接：fd + EventLoop + 回调 + 输入/输出 Buffer。
 * @file    tcp_connection.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "yynet/buffer.h"
#include "yynet/event_loop.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

namespace yynet {

/************************************************************************
 * @brief   一条 TCP 连接：fd + EventLoop + 回调 + 输入/输出 Buffer。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          由 TcpServer accept 产生（在 EventLoop 上），或由 TcpClient
 *          connect 产生。所有 I/O 回调都在 EventLoop 的 run 线程执行。
 ************************************************************************/
class YYNET_API TcpConnection
    : public std::enable_shared_from_this<TcpConnection>
{
public:
    using Ptr = std::shared_ptr<TcpConnection>;

    using MessageCallback = std::function<void( TcpConnection::Ptr, Buffer& )>;
    using CloseCallback   = std::function<void( TcpConnection::Ptr )>;
    using WriteDoneCallback = std::function<void( TcpConnection::Ptr )>;

    TcpConnection( Socket::FdType fd, SocketAddress peer, EventLoopBase* loop );
    ~TcpConnection();

    DELETE_COPY_MOVE( TcpConnection )

    // ---- 回调 ----
    void setMessageCallback( MessageCallback cb )
    {
        messageCb_ = std::move( cb );
    }

    // setCloseCallback：替换已有回调；addCloseCallback：追加（框架内部用）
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

    void setWriteDoneCallback( WriteDoneCallback cb )
    {
        writeDoneCb_ = std::move( cb );
    }

    // ---- 启动（在 loop 里注册可读）----
    void start();

    // ---- 发送 ----
    void send( const void* data, size_t len );
    void send( const std::string& s );
    void send( const Buffer& buf );

    // ---- 关闭 ----
    void shutdown();  // shutdown(SHUT_WR)
    void close();     // 立即关闭

    // ---- 访问 ----
    Socket::FdType fd() const { return socket_.fd(); }

    const SocketAddress& peerAddress() const { return peer_; }

    bool isConnected() const { return connected_; }

    Buffer& inputBuffer() { return inputBuf_; }

    Buffer& outputBuffer() { return outputBuf_; }

private:
    void handleRead();
    void handleWrite();
    void handleClose();
    void handleError();

    // 保证写事件在 loop 线程注册
    void enableWriting_();
    void disableWriting_();

    Socket socket_;
    SocketAddress peer_;
    EventLoopBase* loop_;
    bool connected_ { false };

    Buffer inputBuf_;
    Buffer outputBuf_;

    MessageCallback messageCb_;
    std::vector<CloseCallback> closeCbs_;
    WriteDoneCallback writeDoneCb_;
    bool writingEnabled_ { false };
};

}  // namespace yynet
