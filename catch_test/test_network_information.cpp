/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：NetworkInformation（纯离线部分）
 * @file    test_network_information.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-31
 * **********************************************************************
 * @remarks
 *   覆盖 7.12 地址分类与目标解析、7.13 回调线程承诺与重入、
 *   5.3/5.4 start/stop 幂等与并发安全。
 *   探测目标全部使用本机回环地址，不做真实外网强断言。
 * ************************************************************************/

#include <catch.hpp>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include "yynet/network_information.h"

using namespace yynet;

namespace
{

// 简单轮询等待，避免引入 test_helpers 的线程基础设施
template <typename Predicate>
bool waitFor(Predicate pred, int timeoutMs)
{
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!pred())
    {
        if (std::chrono::steady_clock::now() >= deadline)
        {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

} // namespace

// ---------------- 7.12：地址分类 ----------------
TEST_CASE("isUsableAddress 地址分类", "[network_information]")
{
    // 可用：私网/公网/全局 IPv6
    REQUIRE(detail::isUsableAddress("192.168.1.10"));
    REQUIRE(detail::isUsableAddress("10.0.0.1"));
    REQUIRE(detail::isUsableAddress("172.16.5.4"));
    REQUIRE(detail::isUsableAddress("223.5.5.5"));
    REQUIRE(detail::isUsableAddress("2001:db8::1"));

    // 回环：整个 127.0.0.0/8 与 ::1
    REQUIRE_FALSE(detail::isUsableAddress(""));
    REQUIRE_FALSE(detail::isUsableAddress("127.0.0.1"));
    REQUIRE_FALSE(detail::isUsableAddress("127.8.8.8"));

    // 未指定地址
    REQUIRE_FALSE(detail::isUsableAddress("0.0.0.0"));
    REQUIRE_FALSE(detail::isUsableAddress("::"));

    // IPv4 link-local（169.254.0.0/16）
    REQUIRE_FALSE(detail::isUsableAddress("169.254.10.20"));

    // IPv6 link-local：小写与大写都要排除
    REQUIRE_FALSE(detail::isUsableAddress("fe80::1"));
    REQUIRE_FALSE(detail::isUsableAddress("FE80::1"));
    REQUIRE_FALSE(detail::isUsableAddress("FE80:0:0:0:0:0:0:1"));

    // IPv4 组播 224.0.0.0/4
    REQUIRE_FALSE(detail::isUsableAddress("224.0.0.1"));
    REQUIRE_FALSE(detail::isUsableAddress("239.255.255.250"));

    // IPv6 组播 ff00::/8（大小写不敏感）
    REQUIRE_FALSE(detail::isUsableAddress("ff02::1"));
    REQUIRE_FALSE(detail::isUsableAddress("FF08::1"));
}

// ---------------- 7.12：目标解析 ----------------
TEST_CASE("parseTarget 目标解析", "[network_information]")
{
    std::string host;
    int port = 0;

    REQUIRE(detail::parseTarget("8.8.8.8:53", host, port));
    REQUIRE(host == "8.8.8.8");
    REQUIRE(port == 53);

    REQUIRE(detail::parseTarget("example.com:443", host, port));
    REQUIRE(host == "example.com");
    REQUIRE(port == 443);

    // [IPv6]:port 形式
    REQUIRE(detail::parseTarget("[2001:db8::1]:443", host, port));
    REQUIRE(host == "2001:db8::1");
    REQUIRE(port == 443);

    REQUIRE(detail::parseTarget("[fe80::1%eth0]:8080", host, port));
    REQUIRE(host == "fe80::1%eth0");
    REQUIRE(port == 8080);

    // 非法目标
    REQUIRE_FALSE(detail::parseTarget("no-port", host, port));
    REQUIRE_FALSE(detail::parseTarget(":80", host, port));
    REQUIRE_FALSE(detail::parseTarget("host:", host, port));
    REQUIRE_FALSE(detail::parseTarget("host:0", host, port));
    REQUIRE_FALSE(detail::parseTarget("host:99999", host, port));
    REQUIRE_FALSE(detail::parseTarget("host:80x", host, port));   // 尾部垃圾
    REQUIRE_FALSE(detail::parseTarget("host:8 0", host, port));   // 内嵌垃圾
    REQUIRE_FALSE(detail::parseTarget("[2001:db8::1]", host, port)); // 缺端口
}

// ---------------- 5.3/5.4：start/stop 幂等与回调 ----------------
TEST_CASE("NetworkInformation start/stop 幂等与回调触发", "[network_information]")
{
    NetworkInformation ni;
    // 本机关闭端口：探测必然失败但不依赖外网
    ni.setProbeTargets({"127.0.0.1:1"});
    ni.setProbeTimeoutMs(100);

    std::atomic<int> cbCount{0};
    ni.setReachabilityCallback(
        [&cbCount](Reachability, const NetworkStatus &) { ++cbCount; });

    // 5.3：start 幂等，不产生双工作线程
    REQUIRE(ni.start(100));
    REQUIRE(ni.start(100));
    REQUIRE(ni.isRunning());

    // 初始状态 Unknown，首次探测后状态必然变化并触发回调
    REQUIRE(waitFor([&cbCount]() { return cbCount.load() >= 1; }, 5000));

    // 5.4：stop 幂等；两次调用无副作用
    ni.stop();
    ni.stop();
    REQUIRE_FALSE(ni.isRunning());

    // stop 后手动 update() 仍可用，且状态快照与 reachability() 一致
    NetworkStatus st = ni.update();
    REQUIRE(st.reachability == ni.reachability());

    // 5.4：线程创建异常路径不炸（重复 start/stop 压力）
    for (int i = 0; i < 20; ++i)
    {
        REQUIRE(ni.start(50));
        REQUIRE(ni.isRunning());
        ni.stop();
        REQUIRE_FALSE(ni.isRunning());
    }
}

// ---------------- 7.13：回调内 update/stop 安全、探测串行化 ----------------
TEST_CASE("NetworkInformation 回调内 update 安全", "[network_information]")
{
    NetworkInformation ni;
    ni.setProbeTargets({"127.0.0.1:1"});
    ni.setProbeTimeoutMs(100);

    std::atomic<bool> reentered{false};
    std::atomic<bool> done{false};
    ni.setReachabilityCallback([&](Reachability, const NetworkStatus &) {
        if (!reentered.exchange(true))
        {
            // 7.13：回调（此处为调用方线程）内再次 update 不得死锁；
            // 状态未变化时不会再触发回调，天然终止递归
            ni.update();
        }
        done = true;
    });

    ni.update();
    REQUIRE(done.load());
    REQUIRE(reentered.load());

    // 回调内 stop 安全（5.3 协议）
    std::atomic<bool> stoppedInCb{false};
    NetworkInformation ni2;
    ni2.setProbeTargets({"127.0.0.1:1"});
    ni2.setProbeTimeoutMs(100);
    ni2.setReachabilityCallback([&](Reachability, const NetworkStatus &) {
        ni2.stop();
        stoppedInCb = true;
    });
    ni2.start(100);
    REQUIRE(waitFor([&stoppedInCb]() { return stoppedInCb.load(); }, 5000));
    ni2.stop(); // 再 stop 一次，确保线程被回收
    REQUIRE_FALSE(ni2.isRunning());
}

// ---------------- 5.3：回调线程内 stop + 重新 start ----------------
TEST_CASE("NetworkInformation stop 后重新 start", "[network_information]")
{
    NetworkInformation ni;
    ni.setProbeTargets({"127.0.0.1:1"});
    ni.setProbeTimeoutMs(100);

    std::atomic<int> cbCount{0};
    ni.setReachabilityCallback(
        [&cbCount](Reachability, const NetworkStatus &) { ++cbCount; });

    ni.start(50);
    REQUIRE(waitFor([&cbCount]() { return cbCount.load() >= 1; }, 5000));
    ni.stop();

    // 重新 start：旧线程已退出、新代数生效。此时状态已稳定，
    // 不再触发回调属预期（仅状态变化时回调）；验证线程正常运行即可
    REQUIRE(ni.start(50));
    REQUIRE(ni.isRunning());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    REQUIRE(ni.isRunning()); // 周期探测线程仍在运行
    ni.stop();
    REQUIRE_FALSE(ni.isRunning());
}
