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
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "yynet/compat.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket_address.h"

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
 *          可设置多个 server，query(timeoutMs) 按列表顺序依次尝试，
 *          返回第一个成功的服务器结果（全部失败返回 err）。
 *          单次 query 超时默认 3s；回包经源地址、originate 时间戳、
 *          LI / Stratum / Mode 严格校验（防伪造时间攻击）。
 ************************************************************************/
class YYNET_API SntpClient {
  DELETE_COPY_MOVE(SntpClient)

public:
  struct Result {
    bool ok{false};
    int64_t utcMs{0};   // UTC 毫秒时间戳（服务器 transmit t3，Unix epoch）
    int64_t localMs{0}; // 收到回包时本机时间（Unix epoch ms，t4）
    int rttMs{0};       // 往返毫秒（steady_clock 实测，不受系统调时影响）
    int offsetMs{0};    // 服务器 - 本机（epoch 配对计算）
    std::string server;
    int version{3};
    int stratum{0};
    int leap{-1}; // -1 未知 / 0 正常 / 1 +1s / 2 -1s / 3 未同步
    std::string err;
  };

  using Callback = std::function<void(Result)>;

  /************************************************************************
   * @brief   内置 NTP 服务器域名常量（用户可直接选用）
   * **********************************************************************
   * @remarks
   *          所有域名为 NTP over UDP 默认 123 端口。
   *          defaultServers() 会把下列域名拼接成带优先级的默认列表。
   *          用户也可以 setServers() 直接指定其中任意子集，例如：
   *            sntp.setServers({ SntpClient::kAliyunMain,
   *                              SntpClient::kTsinghua });
   ************************************************************************/
  struct NtpServer {
    // ---- 阿里云（公网首选，节点多、覆盖广）----
    static constexpr const char *kAliyunMain = "ntp.aliyun.com"; // 阿里云主节点
    static constexpr const char *kAliyunTime1 =
        "time1.aliyun.com"; // 阿里云备用 1
    static constexpr const char *kAliyunTime2 =
        "time2.aliyun.com"; // 阿里云备用 2

    // ---- 腾讯云 ----
    static constexpr const char *kTencentPub =
        "ntppub.tencent.com";                                    // 腾讯云主节点
    static constexpr const char *kTencent1 = "ntp1.tencent.com"; // 腾讯云备用 1
    static constexpr const char *kTencent2 = "ntp2.tencent.com"; // 腾讯云备用 2

    // ---- 国家授时中心 ----
    static constexpr const char *kNtsc =
        "ntp.ntsc.ac.cn"; // 中科院国家授时中心（stratum 1）
    static constexpr const char *kPoolCn =
        "pool.ntp.org.cn"; // 国内 NTP pool 池

    // ---- 高校镜像站（教育网环境延迟极低）----
    static constexpr const char *kTsinghua =
        "ntp.tuna.tsinghua.edu.cn";                         // 清华大学 TUNA
    static constexpr const char *kPku = "ntp.pku.edu.cn";   // 北京大学
    static constexpr const char *kSjtu = "ntp.sjtu.edu.cn"; // 上海交通大学
    static constexpr const char *kUstc = "ntp.ustc.edu.cn"; // 中国科学技术大学
    static constexpr const char *kWhu = "ntp.whu.edu.cn";   // 武汉大学
    static constexpr const char *kFudan = "ntp.fudan.edu.cn"; // 复旦大学
    static constexpr const char *kNju = "ntp.nju.edu.cn";     // 南京大学
    static constexpr const char *kHit = "ntp.hit.edu.cn";     // 哈尔滨工业大学

    // ---- 海外兜底 ----
    static constexpr const char *kWindows = "time.windows.com"; // 微软 NTP
    static constexpr const char *kApple = "time.apple.com";     // 苹果 NTP
    static constexpr const char *kGoogle = "time.google.com";   // Google NTP
  };

  /************************************************************************
   * @brief   构造 SNTP 客户端
   * **********************************************************************
   * @remarks
   * 未设置服务器时使用内置默认列表。
   ************************************************************************/
  SntpClient() = default;

  /************************************************************************
   * @brief   销毁 SNTP 客户端
   * **********************************************************************
   * @remarks
   ************************************************************************/
  // 5.1：析构等待 queryAsync 在途线程完成（其先递减计数再调用回调），
  // 保证 detached 线程不会访问已析构对象
  ~SntpClient();

  /************************************************************************
   * @brief   设置 NTP 服务器列表
   * @param   servers 服务器地址列表，query 时按顺序尝试
   * **********************************************************************
   * @remarks
   * 可设置多个，查询时依次尝试直到成功。
   ************************************************************************/
  void setServers(std::vector<std::string> servers) {
    servers_ = std::move(servers);
  }

  /************************************************************************
   * @brief   返回内置的默认 NTP 服务器列表
   * @return  默认 NTP 服务器地址列表
   * **********************************************************************
   * @remarks
   * 作为本地默认配置使用。
   ************************************************************************/
  static std::vector<std::string> defaultServers();

  /************************************************************************
   * @brief   向服务器列表同步查询时间
   * @param   timeoutMs 单次查询超时，默认 3000 毫秒
   * @return  成功的查询结果，全部服务器失败时返回带错误信息的 Result
   * **********************************************************************
   * @remarks
   * 直接返回 Result，采用 optional 风格
   * 未设置服务器时先用默认列表。
   ************************************************************************/
  Result query(int timeoutMs = 3000);

  /************************************************************************
   * @brief   向指定服务器同步查询时间
   * @param   server NTP 服务器地址
   * @param   timeoutMs 查询超时，默认 3000 毫秒
   * @return  查询结果，失败时 Result 的 ok 为 false
   * **********************************************************************
   * @remarks
   * 同步阻塞调用。
   ************************************************************************/
  Result query(const std::string &server, int timeoutMs = 3000);

  /************************************************************************
   * @brief   向指定服务器与端口同步查询时间
   * @param   server NTP 服务器地址
   * @param   port NTP/UDP 端口，标准为 123（可指向本地测试服务器）
   * @param   timeoutMs 查询超时，默认 3000 毫秒
   * @return  查询结果，失败时 Result 的 ok 为 false
   * **********************************************************************
   * @remarks
   * 同步阻塞调用；port 参数主要用于本地假 NTP 服务器的离线单测。
   ************************************************************************/
  Result queryAt(const std::string &server, uint16_t port,
                 int timeoutMs = 3000);

  /************************************************************************
   * @brief   异步查询服务器列表时间，不阻塞当前线程
   * @param   cb 完成后触发的回调，在内部工作线程上执行
   * @param   timeoutMs 单次查询超时，默认 3000 毫秒
   * **********************************************************************
   * @remarks
   * 内部起独立临时线程执行 query(timeoutMs)，完成后调用 cb 传入结果。
   * 不依赖 EventLoop。
   ************************************************************************/
  void queryAsync(Callback cb, int timeoutMs = 3000);

  /************************************************************************
   * @brief   异步查询指定服务器时间，不阻塞当前线程
   * @param   server NTP 服务器地址
   * @param   cb 完成后触发的回调，在内部工作线程上执行
   * @param   timeoutMs 查询超时，默认 3000 毫秒
   * **********************************************************************
   * @remarks
   * 内部起独立临时线程执行 query(server, timeoutMs)，完成后调用 cb。
   * 不依赖 EventLoop。
   ************************************************************************/
  void queryAsync(const std::string &server, Callback cb, int timeoutMs = 3000);

  /************************************************************************
   * @brief   计算校正后的当前时间
   * @param   r 一次 SNTP 查询的结果
   * @return  当前本机时间 + 查询所得 offset 后的毫秒时间戳
   * **********************************************************************
   * @remarks
   * 随当前时间推进（基于调用时刻的 system_clock 推算，而非静态的
   * 收包时刻），可用于多机对时。
   ************************************************************************/
  static int64_t adjustedNowMs(const Result &r);

  // ---- 底层工具 ----

  /************************************************************************
   * @brief   使用已有 socket 向指定服务器查询时间
   * @param   fd 已有的 socket 描述符
   * @param   server NTP 服务器地址
   * @param   timeoutMs 查询超时，单位毫秒
   * @return  查询结果，失败时返回带错误信息的 Result
   * **********************************************************************
   * @remarks
   * 可复用 EventLoop 中的 fd。
   ************************************************************************/
  static Result queryWithSocket(int fd, const SocketAddress &server,
                                int timeoutMs);

private:
  std::vector<std::string> servers_;

  // 5.1：queryAsync 在途计数守卫（异步线程先递减再回调，回调内 delete this
  // 安全）
  std::mutex asyncMu_;
  std::condition_variable asyncCv_;
  int asyncInFlight_{0};
};

} // namespace yynet
