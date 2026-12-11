/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   网络可达性监控实现：链路/地址/默认路由检查 + TCP 外网探测
 * @file    network_information.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          外网探测用非阻塞 TCP connect，不需要 RAW socket 权限；
 *          ICMP Ping 可作为独立工具使用，但不作为可达性判据。
 ************************************************************************/

#include "yynet/network_information.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "yynet/iface_info.h"
#include "yynet/net_util.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

#if defined( _WIN32 )
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <poll.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace yynet {
namespace {

/************************************************************************
 * @brief   判断地址是否不能作为"有网"判据
 * **********************************************************************
 * @remarks
 *          排除空串、IPv4/IPv6 回环与 IPv6 link-local。
 ************************************************************************/
bool isUsableAddress( const std::string& ip )
{
    return !ip.empty() && ip != "127.0.0.1" && ip != "::1"
           && ip.rfind( "fe80:", 0 ) != 0;
}

/************************************************************************
 * @brief   取网卡上第一个可用非回环地址
 * **********************************************************************
 * @remarks
 ************************************************************************/
std::string firstUsableAddress( const Iface& iface )
{
    for ( const Iface::Addr& addr : iface.addrs )
    {
        std::string ip = addr.addr.ip();
        if ( isUsableAddress( ip ) )
        {
            return ip;
        }
    }
    return {};
}

/************************************************************************
 * @brief   拆分 "host:port" 探测目标
 * **********************************************************************
 * @remarks
 ************************************************************************/
bool parseTarget( const std::string& target, std::string& host, int& port )
{
    const std::size_t pos = target.rfind( ':' );
    if ( pos == std::string::npos || pos == 0 || pos + 1 == target.size() )
    {
        return false;
    }
    host = target.substr( 0, pos );
    try
    {
        port = std::stoi( target.substr( pos + 1 ) );
    }
    catch ( ... )
    {
        return false;
    }
    return port > 0 && port < 65536;
}

/************************************************************************
 * @brief   用一次短超时 TCP connect 判断外网是否可达
 * **********************************************************************
 * @remarks
 *          非阻塞 connect + poll/select + SO_ERROR，避免阻塞工作线程；
 *          任一目标连通即认为外网可达。
 ************************************************************************/
bool tcpProbe( const std::string& target, int timeoutMs )
{
    std::string host;
    int port = 0;
    if ( !parseTarget( target, host, port ) )
    {
        return false;
    }

    SocketAddress addr;
    if ( !NetUtil::resolveFirst( host, addr, port ) || !addr.isValid() )
    {
        return false;
    }

    Socket sock( static_cast<int>( addr.family() ), SOCK_STREAM, IPPROTO_TCP );
    if ( !sock.isValid() || !sock.setNonBlocking() )
    {
        return false;
    }

    const int rc = ::connect( sock.fd(), addr.addr(), addr.addrLen() );
    if ( rc == 0 )
    {
        return true;
    }

#if defined( _WIN32 )
    const int err = Socket::lastError();
    if ( err != WSAEWOULDBLOCK && err != WSAEINPROGRESS )
    {
        return false;
    }
    fd_set writeSet;
    FD_ZERO( &writeSet );
    FD_SET( sock.fd(), &writeSet );
    timeval tv { timeoutMs / 1000, ( timeoutMs % 1000 ) * 1000 };
    if ( ::select( 0, nullptr, &writeSet, nullptr, &tv ) <= 0 )
    {
        return false;
    }
#else
    const int err = Socket::lastError();
    if ( err != EINPROGRESS && err != EWOULDBLOCK )
    {
        return false;
    }
    pollfd pfd {};
    pfd.fd     = sock.fd();
    pfd.events = POLLOUT;
    if ( ::poll( &pfd, 1, timeoutMs ) <= 0 )
    {
        return false;
    }
#endif

    int soError   = 0;
    socklen_t len = sizeof( soError );
    if ( !sock.getOption( SOL_SOCKET, SO_ERROR, &soError, &len ) )
    {
        return false;
    }
    return soError == 0;
}

}  // namespace

/************************************************************************
 * @brief   NetworkInformation 内部状态
 * **********************************************************************
 * @remarks
 *          mu_ 同时保护 status/callback/targets；lifeMu_ 保护 start/stop 串行。
 ************************************************************************/
class NetworkInformation::Impl
{
public:
    std::atomic<bool> running { false };
    std::atomic<int> intervalMs { 1000 };
    std::atomic<int> probeTimeoutMs { 800 };

    std::mutex mu_;
    std::mutex lifeMu_;
    std::mutex cvMu_;
    std::condition_variable cv_;
    std::thread worker_;

    ReachabilityCallback callback_;
    std::vector<std::string> probeTargets { "8.8.8.8:53", "1.1.1.1:443" };
    NetworkStatus current;

    /************************************************************************
     * @brief   执行一次完整探测，状态变化时触发回调
     * @return  本次状态快照
     * **********************************************************************
     * @remarks
     ************************************************************************/
    NetworkStatus refresh()
    {
        const NetworkStatus next = probe();

        ReachabilityCallback cb;
        {
            std::lock_guard<std::mutex> lock( mu_ );
            const bool changed = current.reachability != next.reachability;
            current            = next;
            if ( changed )
            {
                cb = callback_;
            }
        }
        if ( cb )
        {
            cb( next.reachability, next );
        }
        return next;
    }

    /************************************************************************
     * @brief   根据网卡、路由与探测结果生成状态快照
     * **********************************************************************
     * @remarks
     ************************************************************************/
    NetworkStatus probe()
    {
        NetworkStatus status;

        std::vector<Iface> ifaces;
        if ( !IfaceInfo::list( ifaces ) || ifaces.empty() )
        {
            status.detail = "枚举网卡失败";
            return status;
        }

        Route route;
        const bool hasRoute    = NetUtil::defaultRoute( route );
        status.hasDefaultRoute = hasRoute;
        if ( hasRoute )
        {
            status.gateway = route.gateway;
        }

        std::vector<const Iface*> active;
        for ( const Iface& iface : ifaces )
        {
            if ( !iface.loopback && iface.up && iface.running )
            {
                active.push_back( &iface );
            }
        }
        status.linkUp = !active.empty();
        if ( !status.linkUp )
        {
            status.reachability = Reachability::Disconnected;
            status.detail       = "无活动链路（网口可能未插）";
            return status;
        }

        const Iface* chosen = nullptr;
        if ( hasRoute )
        {
            for ( const Iface* iface : active )
            {
                if ( iface->name == route.iface )
                {
                    chosen = iface;
                    break;
                }
            }
        }
        if ( chosen == nullptr )
        {
            chosen = active.front();
        }

        status.iface      = chosen->name;
        status.address    = firstUsableAddress( *chosen );
        status.hasAddress = !status.address.empty();
        if ( !status.hasAddress )
        {
            status.reachability = Reachability::Disconnected;
            status.detail       = "链路已 up 但没有可用地址";
            return status;
        }

        if ( !hasRoute )
        {
            status.reachability = Reachability::Local;
            status.detail       = "有地址但无默认路由";
            return status;
        }

        std::vector<std::string> targets;
        int timeoutMs = 0;
        {
            std::lock_guard<std::mutex> lock( mu_ );
            targets   = probeTargets;
            timeoutMs = probeTimeoutMs.load();
        }
        for ( const std::string& target : targets )
        {
            if ( tcpProbe( target, timeoutMs ) )
            {
                status.reachability      = Reachability::Online;
                status.internetReachable = true;
                status.probeTarget       = target;
                return status;
            }
        }

        status.reachability = Reachability::Site;
        status.detail       = "有默认路由但外网探测失败";
        return status;
    }

    /************************************************************************
     * @brief   工作线程主循环
     * **********************************************************************
     * @remarks
     ************************************************************************/
    void loop()
    {
        refresh();
        for ( ;; )
        {
            {
                std::unique_lock<std::mutex> lock( cvMu_ );
                cv_.wait_for( lock,
                              std::chrono::milliseconds( intervalMs.load() ),
                              [ this ]() { return !running.load(); } );
                if ( !running.load() )
                {
                    break;
                }
            }
            refresh();
        }
    }
};

/************************************************************************
 * @brief   构造网络监控器
 * **********************************************************************
 * @remarks
 ************************************************************************/
NetworkInformation::NetworkInformation()
    : impl_( new Impl )
{
}

/************************************************************************
 * @brief   析构：停止并等待工作线程
 * **********************************************************************
 * @remarks
 ************************************************************************/
NetworkInformation::~NetworkInformation()
{
    stop();
}

/************************************************************************
 * @brief   启动周期探测
 * **********************************************************************
 * @remarks
 ************************************************************************/
bool NetworkInformation::start( int intervalMs )
{
    setIntervalMs( intervalMs );
    std::lock_guard<std::mutex> lock( impl_->lifeMu_ );
    if ( impl_->running.load() )
    {
        return true;
    }
    impl_->running.store( true );
    impl_->worker_ = std::thread( [ this ]() { impl_->loop(); } );
    return true;
}

/************************************************************************
 * @brief   停止周期探测
 * **********************************************************************
 * @remarks
 *          从回调里调用 stop() 时不能 join 自己，改为 detach。
 ************************************************************************/
void NetworkInformation::stop()
{
    std::lock_guard<std::mutex> lock( impl_->lifeMu_ );
    if ( !impl_->running.load() )
    {
        return;
    }
    impl_->running.store( false );
    impl_->cv_.notify_all();
    if ( impl_->worker_.joinable() )
    {
        if ( impl_->worker_.get_id() == std::this_thread::get_id() )
        {
            impl_->worker_.detach();
        }
        else
        {
            impl_->worker_.join();
        }
    }
}

/************************************************************************
 * @brief   是否正在周期探测
 * **********************************************************************
 * @remarks
 ************************************************************************/
bool NetworkInformation::isRunning() const
{
    return impl_->running.load();
}

/************************************************************************
 * @brief   立即刷新一次状态
 * **********************************************************************
 * @remarks
 ************************************************************************/
NetworkStatus NetworkInformation::update()
{
    return impl_->refresh();
}

/************************************************************************
 * @brief   当前可达性等级
 * **********************************************************************
 * @remarks
 ************************************************************************/
Reachability NetworkInformation::reachability() const
{
    std::lock_guard<std::mutex> lock( impl_->mu_ );
    return impl_->current.reachability;
}

/************************************************************************
 * @brief   当前状态快照
 * **********************************************************************
 * @remarks
 ************************************************************************/
NetworkStatus NetworkInformation::status() const
{
    std::lock_guard<std::mutex> lock( impl_->mu_ );
    return impl_->current;
}

/************************************************************************
 * @brief   是否外网可达
 * **********************************************************************
 * @remarks
 ************************************************************************/
bool NetworkInformation::isOnline() const
{
    return reachability() == Reachability::Online;
}

/************************************************************************
 * @brief   设置状态变化回调
 * **********************************************************************
 * @remarks
 ************************************************************************/
void NetworkInformation::setReachabilityCallback( ReachabilityCallback cb )
{
    std::lock_guard<std::mutex> lock( impl_->mu_ );
    impl_->callback_ = std::move( cb );
}

/************************************************************************
 * @brief   设置外网探测目标
 * **********************************************************************
 * @remarks
 ************************************************************************/
void NetworkInformation::setProbeTargets( std::vector<std::string> targets )
{
    std::lock_guard<std::mutex> lock( impl_->mu_ );
    impl_->probeTargets = std::move( targets );
}

/************************************************************************
 * @brief   设置探测超时
 * **********************************************************************
 * @remarks
 ************************************************************************/
void NetworkInformation::setProbeTimeoutMs( int timeoutMs )
{
    impl_->probeTimeoutMs.store( std::max( 50, timeoutMs ) );
}

/************************************************************************
 * @brief   调整周期探测间隔
 * **********************************************************************
 * @remarks
 ************************************************************************/
void NetworkInformation::setIntervalMs( int intervalMs )
{
    impl_->intervalMs.store( std::max( 100, intervalMs ) );
}

}  // namespace yynet
