/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   ICMP Echo（Ping）客户端。
 * @file    ping.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket_address.h"

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   ICMP Echo（Ping）客户端。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          创建 RAW 或 DGRAM socket，发送 ICMP Echo Request，
 *          接收 Reply，并计算 RTT。
 *          典型用法（阻塞模式）：
 *            yynet::Ping ping;
 *            ping.init();
 *            for (int i=0; i<5; ++i) {
 *                auto r = ping.pingOnce("127.0.0.1");
 *                if (r.ok) std::cout << "rtt=" << r.rttMs << "ms\n";
 *                std::this_thread::sleep_for(1s);
 *            }
 *          异步模式：
 *            ping.setCallback([](Ping::Result r){ ... });
 *            ping.startLoop();   // 起独立线程循环发
 *            // ... ping.stopLoop();
 *          注意：RAW socket 在 Android 上通常需要 root。QNX 也需要 root。
 *                普通用户下可以用 SOCK_DGRAM + IPPROTO_ICMP（某些系统可用），
 *                但很多内核禁止非 root 构造自定义 ICMP 包。
 *          建议：如果本进程没有 CAP_NET_RAW，Ping 会 fallback 到
 *                "调用系统 ping 命令" 子进程方式（subprocess mode）。
 ************************************************************************/
class YYNET_API Ping
{
    DELETE_COPY_MOVE( Ping )

public:
    struct Result
    {
        bool ok { false };
        std::string target;
        uint16_t seq { 0 };
        uint16_t ident { 0 };
        int rttMs { -1 };  // 往返毫秒
        int ttl { -1 };    // reply TTL（RAW 模式）
        std::string err;
    };

    using Callback = std::function<void( Result )>;

    // mode: auto（自动选） | raw | dgram | subprocess
    enum class Mode : uint8_t
    {
        Auto = 0,
        Raw,
        Dgram,
        Subprocess
    };

    explicit Ping( Mode mode = Mode::Auto );
    ~Ping();

    // 初始化 socket（auto 下会探测能力）。可多次调用。
    bool init();

    // 单次 ping：阻塞直到超时（默认 2s）
    Result pingOnce( const std::string& target, int timeoutMs = 2000 );

    // 连续 ping（内部线程）
    void setCallback( Callback cb ) { cb_ = std::move( cb ); }

    void startContinuous( const std::string& target,
                          int intervalMs = 1000,
                          int count      = -1,  // -1 表示无限
                          int timeoutMs  = 2000 );
    void stopContinuous();

    bool isRunning() const { return running_.load(); }

private:
    // ICMP 协议细节
    struct IcmpEcho
    {
        uint8_t type;  // 8
        uint8_t code;  // 0
        uint16_t checksum;
        uint16_t ident;
        uint16_t seq;
        uint64_t timestamp;
    } __attribute__( ( packed ) );

    static uint16_t checksum_( const void* data, size_t len );

    bool tryInitRaw_();
    bool tryInitDgram_();
    Result pingOnceRaw_( const std::string& target, int timeoutMs );
    Result pingOnceSubprocess_( const std::string& target, int timeoutMs );

    Mode mode_;
    int fd_ { -1 };
    std::atomic<bool> running_ { false };
    uint16_t nextSeq_ { 0 };
    uint16_t ident_ { 0 };

    Callback cb_;
    std::thread workThread_;
};

}  // namespace yynet
