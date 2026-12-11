/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   Win32：GetAdaptersAddresses
 * @file    iface_info.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/iface_info.h"

#include <cstring>
#include <sstream>
#include <string>
#include <utility>

#if defined( _WIN32 )
// Win32：GetAdaptersAddresses
#include <iphlpapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment( lib, "iphlpapi.lib" )
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace yynet {

#if defined( _WIN32 )
namespace {

/************************************************************************
 * @brief   把 UTF-16 字符串转成 UTF-8
 * @param   ws 待转换的宽字符串，可为 nullptr
 * @return  转换后的 UTF-8 字符串
 * **********************************************************************
 * @remarks
 * Windows 的 GetAdaptersAddresses 用 UTF-16 字符串，而 yynet 统一用 UTF-8。
 ************************************************************************/
std::string wideToUtf8( const wchar_t* ws )
{
    if ( ws == nullptr || *ws == L'\0' )
    {
        return {};
    }
    int n = ::WideCharToMultiByte( CP_UTF8,
                                   0,
                                   ws,
                                   -1,
                                   nullptr,
                                   0,
                                   nullptr,
                                   nullptr );
    if ( n <= 1 )
    {
        return {};
    }
    std::string out;
    out.resize( static_cast<size_t>( n - 1 ) );
    ::WideCharToMultiByte( CP_UTF8,
                           0,
                           ws,
                           -1,
                           &out[ 0 ],
                           n,
                           nullptr,
                           nullptr );
    return out;
}

}  // namespace
#endif

// ------------ 公共入口 ------------

bool IfaceInfo::list( std::vector<Iface>& out )
{
    out.clear();
#if defined( __linux__ )
    // Linux：优先用 netlink（信息全，包括 link 状态/MTU/速度）
    if ( listFromNetlink( out ) )
    {
        return true;
    }
#endif
    // 回退：Windows 走 GetAdaptersAddresses，
    //        POSIX 走 getifaddrs()（QNX、Android、macOS）
    return listFromGetifaddrs( out );
}

bool IfaceInfo::findByName( const std::string& name, Iface& out )
{
    std::vector<Iface> ifaces;
    if ( !list( ifaces ) )
    {
        return false;
    }
    for ( auto& i : ifaces )
    {
        if ( i.name == name )
        {
            out = i;
            return true;
        }
    }
    return false;
}

bool IfaceInfo::findByIndex( int index, Iface& out )
{
    std::vector<Iface> ifaces;
    if ( !list( ifaces ) )
    {
        return false;
    }
    for ( auto& i : ifaces )
    {
        if ( i.index == index )
        {
            out = i;
            return true;
        }
    }
    return false;
}

std::vector<SocketAddress> IfaceInfo::localIpv4s()
{
    std::vector<SocketAddress> result;
    std::vector<Iface> ifaces;
    if ( !list( ifaces ) )
    {
        return result;
    }
    for ( auto& i : ifaces )
    {
        for ( auto& a : i.addrs )
        {
            if ( a.addr.isIpv4() )
            {
                auto ip = a.addr.ip();
                if ( ip != "127.0.0.1" )
                {
                    result.push_back( a.addr );
                }
            }
        }
    }
    return result;
}

std::vector<SocketAddress> IfaceInfo::localIpv6s()
{
    std::vector<SocketAddress> result;
    std::vector<Iface> ifaces;
    if ( !list( ifaces ) )
    {
        return result;
    }
    for ( auto& i : ifaces )
    {
        for ( auto& a : i.addrs )
        {
            if ( a.addr.isIpv6() )
            {
                auto ip = a.addr.ip();
                if ( ip != "::1" )
                {
                    result.push_back( a.addr );
                }
            }
        }
    }
    return result;
}

std::string IfaceInfo::firstGlobalIpv4()
{
    auto ips = localIpv4s();
    return ips.empty() ? std::string() : ips.front().ip();
}

// ------------ getifaddrs 通用实现 ------------

bool IfaceInfo::listFromGetifaddrs( std::vector<Iface>& out )
{
#if defined( _WIN32 )
    // ---------------- Windows：GetAdaptersAddresses ----------------
    ULONG bufSize = 16 * 1024;
    std::vector<uint8_t> buf( bufSize );
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST
                  | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG rc = ::GetAdaptersAddresses( AF_UNSPEC,
                                       flags,
                                       nullptr,
                                       reinterpret_cast<IP_ADAPTER_ADDRESSES*>(
                                           buf.data() ),
                                       &bufSize );
    if ( rc == ERROR_BUFFER_OVERFLOW )
    {
        buf.resize( bufSize );
        rc = ::GetAdaptersAddresses( AF_UNSPEC,
                                    flags,
                                    nullptr,
                                    reinterpret_cast<IP_ADAPTER_ADDRESSES*>(
                                        buf.data() ),
                                    &bufSize );
    }
    if ( rc != NO_ERROR )
    {
        return false;
    }

    auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>( buf.data() );
    for ( auto* ad = adapters; ad != nullptr; ad = ad->Next )
    {
        Iface it;
        // 名称：优先用可读名（Ethernet / Wi-Fi ...），退回到适配器 GUID
        it.name = wideToUtf8( ad->FriendlyName );
        if ( it.name.empty() )
        {
            it.name = ad->AdapterName ? ad->AdapterName : "";
        }
        it.index    = static_cast<int>( ad->IfIndex );
        it.up       = ( ad->OperStatus == IfOperStatusUp );
        it.running  = ( ad->OperStatus == IfOperStatusUp );
        it.loopback = ( ad->IfType == IF_TYPE_SOFTWARE_LOOPBACK );
        it.multicast = ( ( ad->Flags & IP_ADAPTER_NO_MULTICAST ) == 0 );
        it.mtu      = static_cast<int>( ad->Mtu );
        // 链路速率单位是 bit/s（Windows Vista+ 用 TransmitLinkSpeed /
        // ReceiveLinkSpeed）；部分适配器返回 0，表示未知
        if ( ad->TransmitLinkSpeed != 0
             && ad->IfType != IF_TYPE_SOFTWARE_LOOPBACK )
        {
            it.speedMbps =
                static_cast<uint32_t>( ad->TransmitLinkSpeed / 1000000ull );
        }

        for ( auto* ua = ad->FirstUnicastAddress; ua != nullptr;
              ua = ua->Next )
        {
            const sockaddr* sa = ua->Address.lpSockaddr;
            if ( sa == nullptr )
            {
                continue;
            }
            Iface::Addr a;
            a.addr = SocketAddress(
                sa, static_cast<socklen_t>( ua->Address.iSockaddrLength ) );
            a.prefixLen = ua->OnLinkPrefixLength;

            // Windows 不直接给广播地址，用前缀长度反推
            if ( a.addr.isIpv4() && a.prefixLen > 0 && a.prefixLen <= 32 )
            {
                uint32_t ipv4 = 0;
                std::memcpy( &ipv4,
                             &reinterpret_cast<const sockaddr_in*>( sa )
                                  ->sin_addr,
                             sizeof( ipv4 ) );
                uint32_t mask = ( a.prefixLen == 0 )
                                    ? 0u
                                    : ( 0xFFFFFFFFu << ( 32 - a.prefixLen ) );
                uint32_t bcast = ipv4 | ~mask;
                sockaddr_in b {};
                b.sin_family      = AF_INET;
                b.sin_port        = 0;
                b.sin_addr.s_addr = htonl( bcast );
                a.broadcast       = SocketAddress(
                    reinterpret_cast<const sockaddr*>( &b ),
                    static_cast<socklen_t>( sizeof( b ) ) );
            }

            it.addrs.push_back( a );
        }

        out.push_back( std::move( it ) );
    }
    return !out.empty();
#else
    struct ifaddrs* head = nullptr;
    if ( ::getifaddrs( &head ) != 0 || !head )
    {
        return false;
    }

    // 先按名字分组收集地址，再合并状态
    std::vector<Iface> ifaces;
    auto findIface = [ & ]( const std::string& name ) -> Iface*
    {
        for ( auto& i : ifaces )
        {
            if ( i.name == name )
            {
                return &i;
            }
        }
        return nullptr;
    };

    for ( struct ifaddrs* ifa = head; ifa; ifa = ifa->ifa_next )
    {
        if ( !ifa->ifa_addr )
        {
            continue;
        }

        // 跳过 AF_UNIX / AF_PACKET / AF_LINK 等
        sa_family_t fam = ifa->ifa_addr->sa_family;
        if ( fam != AF_INET && fam != AF_INET6 )
        {
            continue;
        }

        auto* it = findIface( ifa->ifa_name );
        if ( !it )
        {
            ifaces.emplace_back();
            it        = &ifaces.back();
            it->name  = ifa->ifa_name;
            it->index = if_nametoindex( ifa->ifa_name );
        }

        it->up        = ( ifa->ifa_flags & IFF_UP ) != 0;
        it->running   = ( ifa->ifa_flags & IFF_RUNNING ) != 0;
        it->loopback  = ( ifa->ifa_flags & IFF_LOOPBACK ) != 0;
        it->multicast = ( ifa->ifa_flags & IFF_MULTICAST ) != 0;

        // MTU / SPEED：尝试 SIOCGIFMTU / SIOCGIFSPEED
        int sock = ::socket( AF_INET, SOCK_DGRAM, 0 );
        if ( sock >= 0 )
        {
            struct ifreq ifr {};
            std::strncpy( ifr.ifr_name, ifa->ifa_name, IFNAMSIZ - 1 );
            if ( ::ioctl( sock, SIOCGIFMTU, &ifr ) == 0 )
            {
                it->mtu = ifr.ifr_mtu;
            }
#if defined( SIOCGIFSPEED )
            unsigned short sp = 0;
            if ( ::ioctl( sock, SIOCGIFSPEED, &ifr ) == 0 )
            {
                it->speedMbps = ifr.ifr_ifru.ifru_speed;
            }
#endif
            ::close( sock );
        }

        Iface::Addr a;
        a.addr = SocketAddress(
            ifa->ifa_addr,
            fam == AF_INET ? sizeof( sockaddr_in ) : sizeof( sockaddr_in6 ) );

        // 前缀长度：ifaddrs 不直接给，尝试从 netmask 算；算不出来设 0
        if ( ifa->ifa_netmask )
        {
            uint32_t m =
                fam == AF_INET
                    ? reinterpret_cast<sockaddr_in*>( ifa->ifa_netmask )
                          ->sin_addr.s_addr
                    : 0;
            int bits = 0;
            while ( m )
            {
                bits += m & 1;
                m >>= 1;
            }
            a.prefixLen = static_cast<uint8_t>( bits );
        }

        // 广播地址
        if ( ifa->ifa_broadaddr && fam == AF_INET )
        {
            a.broadcast =
                SocketAddress( ifa->ifa_broadaddr, sizeof( sockaddr_in ) );
        }

        it->addrs.push_back( a );
    }

    ::freeifaddrs( head );
    out = std::move( ifaces );
    return true;
#endif
}

// ------------ Linux netlink 实现 ------------

#if defined( __linux__ )

#include <linux/if_arp.h>
#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>

bool IfaceInfo::listFromNetlink( std::vector<Iface>& out )
{
    struct sockaddr_nl sa {};
    sa.nl_family = AF_NETLINK;

    // 两步：先 GETLINK（拿 name/index/flags/mtu/speed），再 GETADDR（拿
    // IP/prefix）
    auto buildMsg = [ & ]( int type ) -> int
    {
        struct
        {
            nlmsghdr nlh;
            rtgenmsg rtg;
        } req {};
        req.nlh.nlmsg_len    = sizeof( req );
        req.nlh.nlmsg_type   = type;
        req.nlh.nlmsg_flags  = NLM_F_REQUEST | NLM_F_DUMP;
        req.nlh.nlmsg_pid    = 0;
        req.nlh.nlmsg_seq    = 1;
        req.rtg.rtgen_family = AF_UNSPEC;

        int fd = ::socket( AF_NETLINK, SOCK_RAW, NETLINK_ROUTE );
        if ( fd < 0 )
        {
            return -1;
        }

        struct timeval tv { 1, 0 };
        ::setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) );

        struct sockaddr_nl src {};
        src.nl_family = AF_NETLINK;
        ::bind( fd, reinterpret_cast<sockaddr*>( &src ), sizeof( src ) );

        if ( ::sendto( fd,
                       &req,
                       sizeof( req ),
                       0,
                       reinterpret_cast<sockaddr*>( &sa ),
                       sizeof( sa ) )
             < 0 )
        {
            ::close( fd );
            return -1;
        }

        std::vector<char> buf( 32768 );
        struct sockaddr_nl from {};
        socklen_t fromLen = sizeof( from );

        // netlink dump 可能分多包返回（网卡多时一包放不下），必须循环读到
        // NLMSG_DONE
        bool done = false;
        int total = 0;
        while ( !done )
        {
            int n = ::recvfrom( fd,
                                buf.data(),
                                buf.size(),
                                0,
                                reinterpret_cast<sockaddr*>( &from ),
                                &fromLen );
            if ( n <= 0 )
            {
                break;  // 超时或出错
            }
            total += n;

            int remain = n;
            for ( struct nlmsghdr* nlh =
                      reinterpret_cast<nlmsghdr*>( buf.data() );
                  NLMSG_OK( nlh, remain );
                  nlh = NLMSG_NEXT( nlh, remain ) )
            {
                if ( nlh->nlmsg_type == NLMSG_DONE )
                {
                    done = true;
                    break;
                }
                if ( nlh->nlmsg_type == NLMSG_ERROR )
                {
                    done = true;
                    break;
                }

                auto payloadLen = nlh->nlmsg_len - NLMSG_LENGTH( 0 );
                Iface* it       = nullptr;

                if ( type == RTM_GETLINK )
                {
                    auto* ifi =
                        reinterpret_cast<ifinfomsg*>( NLMSG_DATA( nlh ) );
                    auto ifiAttrsLen =
                        payloadLen - NLMSG_ALIGN( sizeof( *ifi ) );
                    out.emplace_back();
                    it            = &out.back();
                    it->index     = ifi->ifi_index;
                    it->up        = ( ifi->ifi_flags & IFF_UP ) != 0;
                    it->loopback  = ( ifi->ifi_flags & IFF_LOOPBACK ) != 0;
                    it->multicast = ( ifi->ifi_flags & IFF_MULTICAST ) != 0;
                    // operstate: OPER_UP 认为 running
                    for ( struct rtattr* rta = IFLA_RTA( ifi );
                          RTA_OK( rta, ifiAttrsLen );
                          rta = RTA_NEXT( rta, ifiAttrsLen ) )
                    {
                        if ( rta->rta_type == IFLA_IFNAME )
                        {
                            it->name = reinterpret_cast<const char*>(
                                RTA_DATA( rta ) );
                        }
                        else if ( rta->rta_type == IFLA_MTU )
                        {
                            it->mtu =
                                *reinterpret_cast<uint32_t*>( RTA_DATA( rta ) );
                        }
                        else if ( rta->rta_type == IFLA_OPERSTATE )
                        {
                            it->running =
                                ( *reinterpret_cast<uint8_t*>( RTA_DATA( rta ) )
                                  == IF_OPER_UP );
                        }
#if defined( IFLA_SPEED )
                        else if ( rta->rta_type == IFLA_SPEED )
                            it->speedMbps =
                                *reinterpret_cast<uint32_t*>( RTA_DATA( rta ) )
                                / 10000;
#endif
                    }
                }
                else if ( type == RTM_GETADDR )
                {
                    auto* ifa =
                        reinterpret_cast<ifaddrmsg*>( NLMSG_DATA( nlh ) );
                    auto ifaAttrsLen =
                        payloadLen - NLMSG_ALIGN( sizeof( *ifa ) );
                    it = nullptr;
                    for ( auto& i : out )
                        if ( i.index == ifa->ifa_index )
                        {
                            it = &i;
                            break;
                        }
                    if ( !it )
                        continue;
                    Iface::Addr a;
                    a.prefixLen  = ifa->ifa_prefixlen;
                    bool hasAddr = false;
                    for ( struct rtattr* rta = IFA_RTA( ifa );
                          RTA_OK( rta, ifaAttrsLen );
                          rta = RTA_NEXT( rta, ifaAttrsLen ) )
                    {
                        if ( rta->rta_type == IFA_ADDRESS
                             || rta->rta_type == IFA_LOCAL )
                        {
                            void* p = RTA_DATA( rta );
                            if ( ifa->ifa_family == AF_INET )
                            {
                                sockaddr_in si {};
                                si.sin_family = AF_INET;
                                std::memcpy( &si.sin_addr, p, 4 );
                                a.addr = SocketAddress(
                                    reinterpret_cast<sockaddr*>( &si ),
                                    sizeof( si ) );
                            }
                            else if ( ifa->ifa_family == AF_INET6 )
                            {
                                sockaddr_in6 si {};
                                si.sin6_family = AF_INET6;
                                std::memcpy( &si.sin6_addr, p, 16 );
                                a.addr = SocketAddress(
                                    reinterpret_cast<sockaddr*>( &si ),
                                    sizeof( si ) );
                            }
                            hasAddr = true;
                        }
                        else if ( rta->rta_type == IFA_BROADCAST )
                        {
                            void* p = RTA_DATA( rta );
                            if ( ifa->ifa_family == AF_INET )
                            {
                                sockaddr_in si {};
                                si.sin_family = AF_INET;
                                std::memcpy( &si.sin_addr, p, 4 );
                                a.broadcast = SocketAddress(
                                    reinterpret_cast<sockaddr*>( &si ),
                                    sizeof( si ) );
                            }
                        }
                    }
                    if ( hasAddr )
                        it->addrs.push_back( a );
                }
            }
        }
        ::close( fd );
        return total > 0 ? 0 : -1;
    };

    // 先 GETLINK 建立 name/index
    if ( buildMsg( RTM_GETLINK ) < 0 )
    {
        return false;
    }
    // 再 GETADDR 把 IP 挂到对应 ifindex
    buildMsg( RTM_GETADDR );

    return !out.empty();
}

#endif  // __linux__

}  // namespace yynet
