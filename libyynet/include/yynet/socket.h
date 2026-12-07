/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   RAII socket 拥有者：封装一个 fd，提供通用选项与基础操作。
 * @file    socket.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket_address.h"

#if defined( _WIN32 )
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <sys/types.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   RAII socket 拥有者：封装一个 fd，提供通用选项与基础操作。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          不做 connect/listen/accept 的高层封装（留给 TcpServer 等）。
 *          支持 move，禁止 copy。
 ************************************************************************/
class YYNET_API Socket
{
    DELETE_COPY( Socket )

public:
#if defined( _WIN32 )
    using FdType                       = SOCKET;
    static constexpr FdType kInvalidFd = INVALID_SOCKET;
#else
    using FdType                       = int;
    static constexpr FdType kInvalidFd = -1;
#endif

    Socket();                      // 无效 socket
    explicit Socket( FdType fd );  // 接管外部 fd，析构会 close
    Socket( int family, int type, int protocol = 0 );  // 直接创建
    ~Socket();

    Socket( Socket&& ) noexcept;
    Socket& operator=( Socket&& ) noexcept;

    // ---- 访问 ----
    FdType fd() const { return fd_; }

    bool isValid() const { return fd_ != kInvalidFd; }

    explicit operator bool() const { return isValid(); }

    // 释放所有权，返回底层 fd；本对象置空，调用方负责 close
    FdType release();

    // 显式关闭，幂等
    void close();

    // ---- Socket 选项 ----
    bool setNonBlocking();
    bool setReuseAddr();
    bool setReusePort();  // Linux 3.9+ SO_REUSEPORT
    bool setKeepAlive( int idleSec = 60, int intervalSec = 10, int count = 3 );
    bool setNoDelay();    // TCP_NODELAY
    bool setBroadcast();  // SO_BROADCAST
    bool setReceiveBuffer( int size );
    bool setSendBuffer( int size );

    bool getOption( int level, int optname, void* val, socklen_t* len ) const;
    bool setOption( int level,
                    int optname,
                    const void* val,
                    socklen_t len ) const;

    // ---- 基础操作 ----
    bool bind( const SocketAddress& addr );
    bool listen( int backlog = 128 );
    // accept 新连接；peer 非空时填入对端地址
    // 返回新 fd（返回 Socket 包装更友好，但会分配），失败返回 kInvalidFd
    FdType accept( SocketAddress* peer = nullptr );

    // 错误辅助
    static int lastError();
    static std::string errorString( int err );

private:
    FdType fd_ { kInvalidFd };
};

}  // namespace yynet
