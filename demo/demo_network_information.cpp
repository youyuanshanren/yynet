/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   网络状态监控 demo：周期打印链路/地址/路由/外网可达性变化
 * @file    demo_network_information.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          运行约 10 秒后自动退出；可插拔网线观察 Disconnected / Local /
 *          Site / Online 之间的切换。
 ************************************************************************/

#include <chrono>
#include <iostream>
#include <thread>

#include "yynet/network_information.h"

int main()
{
    yynet::NetworkInformation net;

    net.setReachabilityCallback(
        []( yynet::Reachability r, const yynet::NetworkStatus& s )
        {
            std::cout << "[state] " << yynet::reachability_name( r )
                      << " iface=" << s.iface << " addr=" << s.address
                      << " gateway=" << s.gateway << " link=" << s.linkUp
                      << " route=" << s.hasDefaultRoute
                      << " internet=" << s.internetReachable;
            if ( !s.detail.empty() )
            {
                std::cout << " detail=" << s.detail;
            }
            std::cout << std::endl;
        } );

    const yynet::NetworkStatus first = net.update();
    std::cout << "initial: " << yynet::reachability_name( first.reachability )
              << std::endl;

    net.start( 1000 );
    std::this_thread::sleep_for( std::chrono::seconds( 10 ) );
    net.stop();

    std::cout << "final  : " << yynet::reachability_name( net.reachability() )
              << std::endl;
    return 0;
}
