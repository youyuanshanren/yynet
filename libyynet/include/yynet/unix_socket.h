/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   Unix Domain Socket（SOCK_STREAM / SOCK_DGRAM 都支持）
 * @file    unix_socket.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <cstddef>
#include <string>

#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"

#if defined( _WIN32 )
// Windows 无 UDS
#else
#include <sys/socket.h>
#include <sys/un.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   Unix Domain Socket（SOCK_STREAM / SOCK_DGRAM 都支持）
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          用法和普通 socket 几乎一致：listen(path) / connect(path) / send /
 * recv。
 ************************************************************************/
class YYNET_API UnixSocket
{
    DELETE_COPY( UnixSocket )

public:
    enum class Type : uint8_t
    {
        Stream = SOCK_STREAM,
        Dgram  = SOCK_DGRAM
    };

    explicit UnixSocket( Type type = Type::Stream );
    ~UnixSocket();

    UnixSocket( UnixSocket&& ) noexcept;
    UnixSocket& operator=( UnixSocket&& ) noexcept;

    // ---- 服务端 ----
    // 监听一个路径；如路径已存在会先 unlink
    bool listen( const std::string& path, int backlog = 128 );

    bool isListening() const { return listening_; }

    // accept 返回一个新的 UnixSocket（新连接）
    UnixSocket accept();
    bool accept( UnixSocket& out );
    bool accept( int& outFd );

    // ---- 客户端 ----
    bool connect( const std::string& path );

    bool isConnected() const { return connected_; }

    // ---- 读写 ----
    ssize_t send( const void* data, size_t len );
    ssize_t recv( void* buf, size_t maxLen );

    // ---- close ----
    void close();

    bool isValid() const { return fd_.isValid(); }

    Socket::FdType fd() const { return fd_.fd(); }

private:
    UnixSocket( Socket&& sock, const std::string& peerPath, bool connected );

    Type type_;
    Socket fd_;
    std::string path_;      // server path
    std::string peerPath_;  // client peer path
    bool listening_ { false };
    bool connected_ { false };
};

}  // namespace yynet
