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
    NetUtil() = default;

    /************************************************************************
     * @brief   销毁网络辅助工具类对象
     * **********************************************************************
     * @remarks
     ************************************************************************/
    ~NetUtil() = default;

    // ---- 默认路由 / 出口 ----

    /************************************************************************
     * @brief   查询 IPv4 默认路由
     * @param   out 存放路由信息的结果对象
     * @return  true 表示查询成功，false 表示未找到默认路由
     * **********************************************************************
     * @remarks
     * 默认路由的 destination 为空。
     ************************************************************************/
    static bool defaultRoute( Route& out );

    /************************************************************************
     * @brief   查询到指定目标 IP 的路由
     * @param   dstIp 目标 IP 地址
     * @param   out 存放路由信息的结果对象
     * @return  true 表示查询成功，false 表示未找到路由
     * **********************************************************************
     * @remarks
     * 依据系统路由表查找。
     ************************************************************************/
    static bool routeTo( const std::string& dstIp, Route& out );

    /************************************************************************
     * @brief   获取默认出口网卡名
     * @return  默认出口网卡名，获取失败时为空串
     * **********************************************************************
     * @remarks
     * 简化版，等同于 defaultRoute().iface。
     ************************************************************************/
    static std::string defaultIface();

    // ---- 本机出口 IP ----

    /************************************************************************
     * @brief   获取本机在默认出接口上的出口 IP
     * @param   probe 探测用的公网 IP，默认 8.8.8.8
     * @param   port 探测端口，默认 80
     * @return  本机出口 IPv4 地址字符串，失败时为空串
     * **********************************************************************
     * @remarks
     * 创建连接到公网 IP 的 UDP socket 后读取 getsockname，得到本机源地址。
     ************************************************************************/
    static std::string outwardIp( const std::string& probe = "8.8.8.8",
                                  int port                 = 80 );

    // ---- 多网卡下 connect ----

    /************************************************************************
     * @brief   在指定网卡上连接对端
     * @param   sock 待连接的 socket
     * @param   peer 对端地址
     * @param   ifIndex 指定网卡的接口索引
     * @return  true 表示连接成功，false 表示绑定或连接失败
     * **********************************************************************
     * @remarks
     * 通过 SO_BINDTOIFINDEX（Linux 3.2+）或 SO_BINDTODEVICE 把 socket
     * 绑定到网卡后再 connect。
     ************************************************************************/
    static bool connectViaIface( Socket& sock,
                                 const SocketAddress& peer,
                                 int ifIndex );

    /************************************************************************
     * @brief   将 socket 绑定到指定网卡的源地址
     * @param   sock 待绑定的 socket
     * @param   ifIndex 指定网卡的接口索引
     * @return  true 表示绑定成功，false 表示未找到可用地址或绑定失败
     * **********************************************************************
     * @remarks
     * 取 ifIndex 对应网卡的第一个非回环 IPv4 地址。
     ************************************************************************/
    static bool bindToIfaceAddress( Socket& sock, int ifIndex );

    /************************************************************************
     * @brief   将 socket 直接绑定到指定网卡
     * @param   sock 待绑定的 socket
     * @param   ifIndex 网卡接口索引
     * @return  true 表示绑定成功，false 表示失败
     * **********************************************************************
     * @remarks
     * 通过 SO_BINDTOIFINDEX 或 SO_BINDTODEVICE 实现。
     ************************************************************************/
    static bool bindSocketToIface( Socket& sock, int ifIndex );

    /************************************************************************
     * @brief   将 socket 直接绑定到指定名称的网卡
     * @param   sock 待绑定的 socket
     * @param   ifaceName 网卡名称
     * @return  true 表示绑定成功，false 表示失败
     * **********************************************************************
     * @remarks
     * 通过 SO_BINDTOIFINDEX 或 SO_BINDTODEVICE 实现。
     ************************************************************************/
    static bool bindSocketToIface( Socket& sock, const std::string& ifaceName );

    // ---- DNS ----

    /************************************************************************
     * @brief   同步解析主机名对应的地址
     * @param   host 主机名或 IP 字符串
     * @param   port 要填充的端口，默认 0
     * @return  解析得到的 SocketAddress 列表，失败时为空
     * **********************************************************************
     * @remarks
     * 封装 getaddrinfo，同步阻塞查询。
     ************************************************************************/
    static std::vector<SocketAddress> resolve( const std::string& host,
                                               int port = 0 );

    /************************************************************************
     * @brief   解析并返回首个地址
     * @param   host 主机名或 IP 字符串
     * @param   out 存放首个解析结果的对象
     * @param   port 要填充的端口，默认 0
     * @return  true 表示解析成功，false 表示解析失败
     * **********************************************************************
     * @remarks
     * 带缓存的小 wrapper，重复查询直接命中缓存。
     ************************************************************************/
    static bool resolveFirst( const std::string& host,
                              SocketAddress& out,
                              int port = 0 );
};

}  // namespace yynet
