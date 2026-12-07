/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   SNTP 客户端（RFC 4330）。
 * @file    sntp.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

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
 * @brief   SNTP 客户端（RFC 4330）。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          UDP 连到 NTP server 默认 123 端口，获取 UTC 时间。
 *          用法：
 *            yynet::SntpClient sntp;
 *            if (auto t = sntp.query("ntp.aliyun.com")) {
 *                std::cout << t->utcMs << " rtt=" << t->rttMs << "ms\n";
 *            }
 *          可设置多个 server，自动选最优（RTT 最小 / 可用）的那个。
 *          同步阻塞，单次 query 超时默认 3s。
 ************************************************************************/
class YYNET_API SntpClient
{
    DELETE_COPY_MOVE( SntpClient )

public:
    struct Result
    {
        bool ok { false };
        int64_t utcMs { 0 };    // UTC 毫秒时间戳（服务器时间）
        int64_t localMs { 0 };  // 收到时本机 steady_clock 毫秒
        int rttMs { 0 };        // 往返（t4 - t1 - xmit - recv）
        int offsetMs { 0 };     // 服务器 - 本机
        std::string server;
        int version { 3 };
        int stratum { 0 };
        int leap { -1 };  // -1 未知 / 0 正常 / 1 +1s / 2 -1s / 3 未同步
        std::string err;
    };

    SntpClient()  = default;
    ~SntpClient() = default;

    // 设置 server 列表（可多个，query 时按顺序试）
    void setServers( std::vector<std::string> servers )
    {
        servers_ = std::move( servers );
    }

    // 设置本地默认
    static std::vector<std::string> defaultServers();

    // 同步查询。直接返回 Result（用 optional 风格）。
    Result query( int timeoutMs = 3000 );
    Result query( const std::string& server, int timeoutMs = 3000 );

    // 拿到「调整过 RTT/offset」的当前时间（本机时间 + offset）
    // 可用于多机对时
    static int64_t adjustedNowMs( const Result& r );

    // ---- 底层工具 ----
    // 手动指定 socket（可复用已有的 EventLoop 里的 fd）
    static Result queryWithSocket( int fd,
                                   const SocketAddress& server,
                                   int timeoutMs );

private:
    std::vector<std::string> servers_;
};

}  // namespace yynet
