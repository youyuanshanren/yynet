/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   默认路由入口（用于找默认出口网卡）
 * @file    net_util.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   默认路由入口（用于找默认出口网卡）
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
struct YYNET_API Route
{
    std::string iface;    // 出口网卡名
    std::string gateway;  // 网关 IP（空表示直连）
    uint8_t prefixLen { 0 };
    std::string destination;  // 目的网段（空表默认）
    uint32_t metric { 0 };
};

/************************************************************************
 * @brief   网络辅助工具：默认出口、选网卡、bind 到网卡、DNS 查询等。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          多网卡场景下，建议：
 *            1. Route default = NetUtil::defaultRoute() 拿默认出口
 *            2. 用 connectViaIface() 或先 socket.bind() + SO_BINDTOIFINDEX
 ************************************************************************/
class YYNET_API NetUtil
{
    DELETE_COPY_MOVE( NetUtil )

public:
    NetUtil()  = default;
    ~NetUtil() = default;

    // ---- 默认路由 / 出口 ----
    // 返回 IPv4 默认路由（destination 空）
    static bool defaultRoute( Route& out );

    // 返回到指定目标 IP 的路由（根据路由表）
    static bool routeTo( const std::string& dstIp, Route& out );

    // 拿到默认出口网卡名（简化版，等同于 defaultRoute().iface）
    static std::string defaultIface();

    // ---- 本机出口 IP ----
    // 用 trick：创建一个连接到公共 IP（如 8.8.8.8）的 UDP socket，
    // 读 getsockname()，得到本机在默认出接口上的源地址。
    static std::string outwardIp( const std::string& probe = "8.8.8.8",
                                  int port                 = 80 );

    // ---- 多网卡下 connect ----
    // 在指定网卡上 connect：通过 SO_BINDTOIFINDEX（Linux 3.2+）或
    // SO_BINDTODEVICE 把 socket 绑定到某网卡，再 connect。
    // 返回一个已 connect 的 Socket（或无效 fd）
    static bool connectViaIface( Socket& sock,
                                 const SocketAddress& peer,
                                 int ifIndex );

    // 仅 bind 到指定网卡的源地址（ifIndex 对应的第一个非回环 IPv4）
    static bool bindToIfaceAddress( Socket& sock, int ifIndex );

    // 直接给 socket 绑网卡（SO_BINDTOIFINDEX / SO_BINDTODEVICE）
    static bool bindSocketToIface( Socket& sock, int ifIndex );
    static bool bindSocketToIface( Socket& sock, const std::string& ifaceName );

    // ---- DNS ----
    // 同步阻塞查询（getaddrinfo 封装）
    static std::vector<SocketAddress> resolve( const std::string& host,
                                               int port = 0 );
    // 首个结果（带缓存的小 wrapper）
    static bool resolveFirst( const std::string& host,
                              SocketAddress& out,
                              int port = 0 );
};

}  // namespace yynet
