/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   其他平台：用 outwardIp() 反推 iface + 用 connect trick 拿到路由
 * @file    net_util.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/net_util.h"

#include <cstring>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include "yynet/iface_info.h"
#include "yynet/socket.h"

#if defined( _WIN32 )
#include <iphlpapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment( lib, "iphlpapi.lib" )
#else
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#if defined( __linux__ )
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#endif
#endif

namespace yynet {

// ------------ 默认路由 ------------

#if defined( __linux__ )

static bool parseRoutesFromNetlink( std::vector<Route>& out )
{
    struct sockaddr_nl sa {};
    sa.nl_family = AF_NETLINK;

    struct
    {
        nlmsghdr nlh;
        rtgenmsg rtg;
    } req {};

    req.nlh.nlmsg_len    = sizeof( req );
    req.nlh.nlmsg_type   = RTM_GETROUTE;
    req.nlh.nlmsg_flags  = NLM_F_REQUEST | NLM_F_DUMP;
    req.nlh.nlmsg_seq    = 1;
    req.rtg.rtgen_family = AF_UNSPEC;

    int fd = ::socket( AF_NETLINK, SOCK_RAW, NETLINK_ROUTE );
    if ( fd < 0 )
    {
        return false;
    }
    struct timeval tv { 1, 0 };
    ::setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) );
    struct sockaddr_nl src {};
    src.nl_family = AF_NETLINK;
    ::bind( fd, reinterpret_cast<sockaddr*>( &src ), sizeof( src ) );
    ::sendto( fd,
              &req,
              sizeof( req ),
              0,
              reinterpret_cast<sockaddr*>( &sa ),
              sizeof( sa ) );

    std::vector<char> buf( 8192 * 8 );
    struct sockaddr_nl from {};
    socklen_t fromLen = sizeof( from );
    int n             = ::recvfrom( fd,
                                    buf.data(),
                                    buf.size(),
                                    0,
                                    reinterpret_cast<sockaddr*>( &from ),
                                    &fromLen );
    ::close( fd );
    if ( n < 0 )
    {
        return false;
    }

    for ( struct nlmsghdr* nlh = reinterpret_cast<nlmsghdr*>( buf.data() );
          NLMSG_OK( nlh, n );
          nlh = NLMSG_NEXT( nlh, n ) )
    {
        if ( nlh->nlmsg_type != RTM_NEWROUTE )
        {
            continue;
        }
        auto* rtm = reinterpret_cast<rtmsg*>( NLMSG_DATA( nlh ) );
        Route r;
        r.prefixLen = rtm->rtm_dst_len;

        void* dst       = nullptr;
        void* gw        = nullptr;
        auto payloadLen = nlh->nlmsg_len - NLMSG_LENGTH( sizeof( *rtm ) );
        for ( struct rtattr* rta = RTM_RTA( rtm ); RTA_OK( rta, payloadLen );
              rta                = RTA_NEXT( rta, payloadLen ) )
        {
            if ( rta->rta_type == RTA_DST )
            {
                dst = RTA_DATA( rta );
            }
            else if ( rta->rta_type == RTA_GATEWAY )
            {
                gw = RTA_DATA( rta );
            }
            else if ( rta->rta_type == RTA_OIF )
            {
                unsigned idx = *reinterpret_cast<unsigned*>( RTA_DATA( rta ) );
                char name[ IFNAMSIZ ] = {};
                if ( if_indextoname( idx, name ) )
                {
                    r.iface = name;
                }
            }
            else if ( rta->rta_type == RTA_PRIORITY )
            {
                r.metric = *reinterpret_cast<uint32_t*>( RTA_DATA( rta ) );
            }
        }
        if ( dst )
        {
            char ip[ INET6_ADDRSTRLEN ] = {};
            inet_ntop( rtm->rtm_family, dst, ip, sizeof( ip ) );
            r.destination = ip;
        }
        if ( gw )
        {
            char ip[ INET6_ADDRSTRLEN ] = {};
            inet_ntop( rtm->rtm_family, gw, ip, sizeof( ip ) );
            r.gateway = ip;
        }
        out.push_back( r );
    }
    return true;
}

#endif

bool NetUtil::defaultRoute( Route& out )
{
#if defined( __linux__ )
    std::vector<Route> routes;
    if ( parseRoutesFromNetlink( routes ) )
    {
        for ( auto& r : routes )
        {
            if ( r.destination.empty()
                 && r.iface.find( "lo" ) == std::string::npos )
            {
                out = r;
                return true;
            }
        }
        if ( !routes.empty() )
        {
            out = routes.front();
            return true;
        }
    }
    return false;
#else
    // 其他平台：用 outwardIp() 反推 iface + 用 connect trick 拿到路由
    // 简化：这里只给 outwardIp，后续补 iface
    std::string ip = outwardIp();
    if ( !ip.empty() )
    {
        std::vector<Iface> ifaces;
        if ( IfaceInfo::list( ifaces ) )
        {
            for ( auto& i : ifaces )
            {
                // 回环网卡不作为默认出口
                if ( i.loopback )
                {
                    continue;
                }
                for ( auto& a : i.addrs )
                {
                    if ( a.addr.ip() == ip )
                    {
                        out.iface = i.name;
                        out.destination.clear();
                        out.gateway.clear();
                        return true;
                    }
                }
            }
        }
    }
    return false;
#endif
}

bool NetUtil::routeTo( const std::string& dstIp, Route& out )
{
#if defined( __linux__ )
    std::vector<Route> routes;
    if ( parseRoutesFromNetlink( routes ) )
    {
        // 简化：找最长前缀匹配
        int bestBits = -1;
        for ( auto& r : routes )
        {
            if ( r.destination.empty() )
            {
                out = r;
                continue;
            }
            // 前缀更长更优
            if ( static_cast<int>( r.prefixLen ) > bestBits )
            {
                bestBits = r.prefixLen;
                out      = r;
            }
        }
        return true;
    }
#endif
    return defaultRoute( out );
}

std::string NetUtil::defaultIface()
{
    Route r;
    if ( defaultRoute( r ) )
    {
        return r.iface;
    }
    return {};
}

// ------------ outward IP trick ------------

std::string NetUtil::outwardIp( const std::string& probe, int port )
{
    // 用 Socket 托管 fd，避免在 Windows 上误用 POSIX 的 ::close
    Socket sock( AF_INET, SOCK_DGRAM, 0 );
    if ( !sock.isValid() )
    {
        return {};
    }
    sockaddr_in dst {};
    dst.sin_family = AF_INET;
    dst.sin_port   = htons( static_cast<uint16_t>( port ) );
    if ( inet_pton( AF_INET, probe.c_str(), &dst.sin_addr ) != 1 )
    {
        return {};
    }
    if ( ::connect( sock.fd(),
                    reinterpret_cast<sockaddr*>( &dst ),
                    sizeof( dst ) )
         < 0 )
    {
        return {};
    }
    sockaddr_in local {};
    socklen_t len = sizeof( local );
    if ( ::getsockname( sock.fd(),
                        reinterpret_cast<sockaddr*>( &local ),
                        &len )
         < 0 )
    {
        return {};
    }
    char ip[ INET_ADDRSTRLEN ] = {};
    inet_ntop( AF_INET, &local.sin_addr, ip, sizeof( ip ) );
    return ip;
}

// ------------ 绑网卡 ------------

bool NetUtil::bindSocketToIface( Socket& sock, int ifIndex )
{
    if ( !sock.isValid() )
    {
        return false;
    }
#if defined( __linux__ )
    // 优先 SO_BINDTOIFINDEX（Linux 3.2+）
    int idx = ifIndex;
    if ( sock.setOption( SOL_SOCKET, SO_BINDTOIFINDEX, &idx, sizeof( idx ) ) )
    {
        return true;
    }
    // 退化 SO_BINDTODEVICE
    char name[ IFNAMSIZ ] = {};
    if ( if_indextoname( static_cast<unsigned>( ifIndex ), name ) )
    {
        return sock.setOption( SOL_SOCKET,
                               SO_BINDTODEVICE,
                               name,
                               static_cast<socklen_t>( IFNAMSIZ ) );
    }
    return false;
#else
    (void)sock;
    (void)ifIndex;
    return false;
#endif
}

bool NetUtil::bindSocketToIface( Socket& sock, const std::string& ifaceName )
{
    if ( !sock.isValid() )
    {
        return false;
    }
#if defined( __linux__ )
    return sock.setOption( SOL_SOCKET,
                           SO_BINDTODEVICE,
                           ifaceName.c_str(),
                           static_cast<socklen_t>( ifaceName.size() + 1 ) );
#else
    (void)sock;
    (void)ifaceName;
    return false;
#endif
}

bool NetUtil::bindToIfaceAddress( Socket& sock, int ifIndex )
{
    std::vector<Iface> ifaces;
    if ( !IfaceInfo::list( ifaces ) )
    {
        return false;
    }
    for ( auto& i : ifaces )
    {
        if ( i.index != ifIndex || i.name == "lo" )
        {
            continue;
        }
        for ( auto& a : i.addrs )
        {
            if ( a.addr.isIpv4() && a.addr.ip() != "127.0.0.1" )
            {
                return sock.bind( a.addr );
            }
        }
    }
    return false;
}

bool NetUtil::connectViaIface( Socket& sock,
                               const SocketAddress& peer,
                               int ifIndex )
{
    if ( !sock.isValid() )
    {
        return false;
    }
    // 先把源地址/网卡绑好
    bindToIfaceAddress( sock, ifIndex );
    bindSocketToIface( sock, ifIndex );
    return ::connect( sock.fd(), peer.addr(), peer.addrLen() ) == 0;
}

// ------------ DNS ------------

static std::mutex g_dnsCacheMtx;
static std::unordered_map<std::string, SocketAddress> g_dnsCache;

std::vector<SocketAddress> NetUtil::resolve( const std::string& host, int port )
{
    std::vector<SocketAddress> result;
    addrinfo hints {};
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = 0;
    hints.ai_flags    = 0;  // QNX 没有 AI_ADDRCONFIG，用 0

    std::string portStr = std::to_string( port > 0 ? port : 80 );
    addrinfo* head      = nullptr;
    int ret = ::getaddrinfo( host.c_str(), portStr.c_str(), &hints, &head );
    if ( ret != 0 || !head )
    {
        return result;
    }

    for ( addrinfo* p = head; p; p = p->ai_next )
    {
        result.emplace_back( p->ai_addr,
                             static_cast<socklen_t>( p->ai_addrlen ) );
    }

    ::freeaddrinfo( head );
    return result;
}

bool NetUtil::resolveFirst( const std::string& host,
                            SocketAddress& out,
                            int port )
{
    // 带缓存
    std::string key = host + ":" + std::to_string( port );
    {
        std::lock_guard<std::mutex> lk( g_dnsCacheMtx );
        auto it = g_dnsCache.find( key );
        if ( it != g_dnsCache.end() )
        {
            out = it->second;
            return true;
        }
    }

    auto addrs = resolve( host, port );
    if ( addrs.empty() )
    {
        return false;
    }
    out = addrs.front();
    {
        std::lock_guard<std::mutex> lk( g_dnsCacheMtx );
        g_dnsCache[ key ] = out;
    }
    return true;
}

}  // namespace yynet
