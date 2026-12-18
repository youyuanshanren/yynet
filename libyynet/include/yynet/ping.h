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

#include "yynet/compat.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"

namespace yynet {

/************************************************************************
 * @brief   ICMP Echo（Ping）客户端。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          POSIX：创建 RAW 或 DGRAM socket，发送 ICMP Echo Request，
 *          接收 Reply，并计算 RTT。
 *          Windows：走系统 ICMP API（IcmpSendEcho，iphlpapi），普通用户
 *          即可使用，无需 root / 管理员。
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
 *          注意：POSIX 的 RAW socket 在 Android 上通常需要 root，QNX 也需要
 *                root。普通用户下可以用 SOCK_DGRAM + IPPROTO_ICMP（某些系统
 *                可用），但很多内核禁止非 root 构造自定义 ICMP 包。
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

    /************************************************************************
     * @brief   构造 ICMP Echo 客户端
     * @param   mode 工作模式：auto 自动选择、raw、dgram 或 subprocess，默认
     * auto
     * **********************************************************************
     * @remarks
     * RAW/DGRAM socket 通常需要 root，无权限时回退到调用系统 ping
     * 命令的子进程方式。
     ************************************************************************/
    explicit Ping( Mode mode = Mode::Auto );

    /************************************************************************
     * @brief   销毁 Ping 客户端
     * **********************************************************************
     * @remarks
     ************************************************************************/
    ~Ping();

    /************************************************************************
     * @brief   初始化 ping 所用 socket
     * @return  true 表示初始化成功，false 表示所有可用模式均失败
     * **********************************************************************
     * @remarks
     * auto 模式下会依次探测 RAW 与 DGRAM 能力
     * 可多次调用，每次会重置 socket。
     ************************************************************************/
    bool init();

    /************************************************************************
     * @brief   执行一次 ping 并返回结果
     * @param   target 目标主机或 IP
     * @param   timeoutMs 超时时间，默认 2000 毫秒
     * @return  包含 RTT、TTL 与错误信息的 ping 结果
     * **********************************************************************
     * @remarks
     * 阻塞直到收到回复或超时。
     ************************************************************************/
    Result pingOnce( const std::string& target, int timeoutMs = 2000 );

    /************************************************************************
     * @brief   异步执行一次 ping，不阻塞当前线程
     * @param   target 目标主机或 IP
     * @param   cb 完成后触发的回调，在内部工作线程上执行
     * @param   timeoutMs 超时时间，默认 2000 毫秒
     * **********************************************************************
     * @remarks
     * 内部起独立临时线程执行 pingOnce，完成后调用 cb 传入结果。
     * 不依赖 EventLoop，任何场景都可使用。
     ************************************************************************/
    void pingOnceAsync( const std::string& target,
                        Callback cb,
                        int timeoutMs = 2000 );

    /************************************************************************
     * @brief   设置连续 ping 的结果回调
     * @param   cb 接收 ping 结果的回调函数
     * **********************************************************************
     * @remarks
     * 回调在内部工作线程上触发。
     ************************************************************************/
    void setCallback( Callback cb ) { cb_ = std::move( cb ); }

    /************************************************************************
     * @brief   启动内部线程连续 ping
     * @param   target 目标主机或 IP
     * @param   intervalMs 两次 ping 的间隔，默认 1000 毫秒
     * @param   count 总次数，-1 表示无限
     * @param   timeoutMs 单次超时，默认 2000 毫秒
     * **********************************************************************
     * @remarks
     * 重复调用会先停止上一轮
     * 每次结果通过 setCallback 设置的回调返回。
     ************************************************************************/
    void startContinuous( const std::string& target,
                          int intervalMs = 1000,
                          int count      = -1,  // -1 表示无限
                          int timeoutMs  = 2000 );

    /************************************************************************
     * @brief   停止连续 ping 并等待工作线程退出
     * **********************************************************************
     * @remarks
     ************************************************************************/
    void stopContinuous();

    /************************************************************************
     * @brief   连续 ping 线程是否正在运行
     * @return  true 表示正在连续 ping，false 表示已停止
     * **********************************************************************
     * @remarks
     ************************************************************************/
    bool isRunning() const { return running_.load(); }

private:
    // ICMP 协议细节
    YYNET_PACK_BEGIN
    struct IcmpEcho
    {
        uint8_t type;  // 8
        uint8_t code;  // 0
        uint16_t checksum;
        uint16_t ident;
        uint16_t seq;
        uint64_t timestamp;

        /************************************************************************
         * @brief   ICMP 回显报文结构以紧凑对齐方式结束
         * **********************************************************************
         * @remarks
         * 私有的 IcmpEcho 结构用于构造 ICMP Echo 包，packed
         * 避免编译器插入填充字节。
         ************************************************************************/
    } YYNET_PACKED;
    YYNET_PACK_END

    /************************************************************************
     * @brief   计算 ICMP 报文的校验和
     * @param   data 待计算的数据指针
     * @param   len 数据字节数
     * @return  16 位校验和
     * **********************************************************************
     * @remarks
     * 私有静态辅助函数。
     ************************************************************************/
    static uint16_t checksum_( const void* data, size_t len );

    /************************************************************************
     * @brief   尝试创建 RAW ICMP socket
     * @return  true 表示创建成功，false 表示失败（如权限不足）
     * **********************************************************************
     * @remarks
     * 设置接收超时并切换为非阻塞模式。
     ************************************************************************/
    bool tryInitRaw_();

    /************************************************************************
     * @brief   尝试创建 DGRAM ICMP socket
     * @return  true 表示创建成功，false 表示失败
     * **********************************************************************
     * @remarks
     * 设置接收超时并切换为非阻塞模式。
     ************************************************************************/
    bool tryInitDgram_();

    /************************************************************************
     * @brief   通过原生 ICMP 通道执行一次 ping
     * @param   target 目标主机或 IP
     * @param   timeoutMs 超时时间，单位毫秒
     * @return  包含 RTT 与 TTL 的 ping 结果
     * **********************************************************************
     * @remarks
     * POSIX：RAW/DGRAM socket 自收发；
     * Windows：IcmpSendEcho（iphlpapi）。
     ************************************************************************/
    Result pingOnceRaw_( const std::string& target, int timeoutMs );

    /************************************************************************
     * @brief   通过系统 ping 子进程执行一次 ping
     * @param   target 目标主机或 IP
     * @param   timeoutMs 超时时间，单位毫秒
     * @return  解析系统 ping 输出得到的 ping 结果
     * **********************************************************************
     * @remarks
     * 无 CAP_NET_RAW 时的回退方案。
     ************************************************************************/
    Result pingOnceSubprocess_( const std::string& target, int timeoutMs );

    Mode mode_;

    // POSIX 下是 ICMP socket fd；Windows 下不使用（恒为 kInvalidFd）
    Socket::FdType fd_ { Socket::kInvalidFd };

    // Windows：系统 ICMP 通道（IcmpCreateFile/IcmpSendEcho）是否可用
    bool icmpApi_ { false };

    // 是否已经初始化过（Windows 上 fd_ 恒为无效，不能用 fd_ 判断）
    bool inited_ { false };

    std::atomic<bool> running_ { false };
    uint16_t nextSeq_ { 0 };
    uint16_t ident_ { 0 };

    Callback cb_;
    std::thread workThread_;
};

}  // namespace yynet
