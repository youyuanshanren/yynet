/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   SSH2 客户端（基于 libssh2）。
 * @file    ssh.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-18
 * **********************************************************************
 * @remarks
 *          基于 libssh2（需要 -DYYNET_HAVE_SSH 或 find_package(libssh2)）。
 *          支持：密码认证、公钥文件认证、exec 命令、shell 通道、
 *          SCP 文件传输。
 *          典型用法：
 *            yynet::SshClient ssh;
 *            if (!ssh.connect("192.168.1.100", 22)) {
 *                std::cerr << ssh.lastErrorText() << "\n"; return;
 *            }
 *            if (!ssh.authPassword("root", "******")) { ... }
 *            auto r = ssh.exec("ls -la /tmp");
 *            if (r.ok) std::cout << r.stdout;
 *            ssh.disconnect();
 *          若编译时未找到 libssh2，所有方法均立即返回失败，
 *          可通过 hasLibssh2() 运行时探测。
 ************************************************************************/

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "yynet/compat.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket_address.h"

namespace yynet {

/************************************************************************
 * @brief   SSH 执行命令结果
 * **********************************************************************
 * @remarks
 *          由 exec() 返回，包含 stdout / stderr 与退出码。
 ************************************************************************/
struct SshExecResult
{
    bool ok { false };           // 整体执行是否成功（连接/认证/命令执行）
    std::string stdout;          // 标准输出内容
    std::string stderr;          // 标准错误内容
    int exitCode { -1 };         // 远端进程退出码（-1 表示未获取到）
    std::string err;             // 错误信息
};

/************************************************************************
 * @brief   SSH 客户端会话（基于 libssh2）。
 * @date    2026-12-18
 * **********************************************************************
 * @remarks
 *          线程安全：非线程安全对象，一个实例代表一个 SSH 会话。
 *          所有接口均同步阻塞。
 ************************************************************************/
class YYNET_API SshClient
{
    DELETE_COPY_MOVE( SshClient )

public:
    // ---- 类型别名 ----

    using HostKeyCallback = std::function<
        bool( const std::string& host,
              int port,
              const std::string& keyType,
              const std::string& fingerprint )>;

    // ---- 构造 / 析构 ----

    /************************************************************************
     * @brief   构造 SSH 客户端
     * **********************************************************************
     * @remarks
     * 析构时若未显式 disconnect，会自动关闭会话。
     ************************************************************************/
    SshClient();

    /************************************************************************
     * @brief   析构 SSH 客户端
     * **********************************************************************
     * @remarks
     * ************************************************************************/
    ~SshClient();

    // ---- 运行时探测 ----

    /************************************************************************
     * @brief   检查当前构建是否启用了 libssh2（SSH 功能是否可用）
     * @return  true 表示可用；false 表示编译时未找到 libssh2
     * **********************************************************************
     * @remarks
     * 未启用时 connect/auth/exec 等所有方法均立即返回失败。
     ************************************************************************/
    static bool hasLibssh2();

    // ---- 连接 ----

    /************************************************************************
     * @brief   连接到 SSH 服务器（默认 22 端口）
     * @param   host 服务器主机名或 IP
     * @param   port 服务器端口，默认 22
     * @param   timeoutMs Socket 连接超时，默认 5000 毫秒
     * @return  true 表示连接成功；false 表示失败
     * **********************************************************************
     * @remarks
     * 建立 TCP 连接 + SSH 握手。
     * 主机密钥校验默认接受首次连接（strictHostKeyCheck 默认 false），
     * 或可通过 setHostKeyCallback 自定义校验逻辑。
     ************************************************************************/
    bool connect( const std::string& host,
                  int port      = 22,
                  int timeoutMs = 5000 );

    /************************************************************************
     * @brief   连接到 SSH 服务器（从 SocketAddress）
     * @param   addr 服务器地址
     * @param   timeoutMs Socket 连接超时，默认 5000 毫秒
     * @return  true 表示连接成功；false 表示失败
     * **********************************************************************
     * @remarks
     * ************************************************************************/
    bool connect( const SocketAddress& addr, int timeoutMs = 5000 );

    /************************************************************************
     * @brief   断开 SSH 会话
     * **********************************************************************
     * @remarks
     * 若未认证，直接关闭 TCP 连接；已认证则发送 SSH_MSG_DISCONNECT。
     ************************************************************************/
    void disconnect();

    /************************************************************************
     * @brief   查询当前是否已建立 SSH 会话
     * @return  true 表示已连接；false 表示未连接或已断开
     * **********************************************************************
     * @remarks
     * ************************************************************************/
    bool isConnected() const;

    // ---- 认证 ----

    /************************************************************************
     * @brief   用户名 + 密码认证
     * @param   username SSH 用户名
     * @param   password SSH 密码
     * @return  true 表示认证成功；false 表示失败
     * **********************************************************************
     * @remarks
     * 需要先 connect()。
     ************************************************************************/
    bool authPassword( const std::string& username,
                       const std::string& password );

    /************************************************************************
     * @brief   用户名 + 私钥文件认证
     * @param   username SSH 用户名
     * @param   privKeyPath 私钥文件路径（默认 ~/.ssh/id_rsa / id_ed25519）
     * @param   privKeyPassphrase 私钥口令，空字符串表示无口令
     * @param   pubKeyPath 公钥文件路径，空则自动推断（privKeyPath + ".pub"）
     * @return  true 表示认证成功；false 表示失败
     * **********************************************************************
     * @remarks
     * 需要先 connect()。优先尝试 ed25519，再 rsa / ecdsa。
     ************************************************************************/
    bool authPublicKey( const std::string& username,
                        const std::string& privKeyPath,
                        const std::string& privKeyPassphrase = "",
                        const std::string& pubKeyPath        = "" );

    /************************************************************************
     * @brief   查询远端支持的认证方式
     * @param   username SSH 用户名
     * @return  认证方法列表（如 "password", "publickey"）
     * **********************************************************************
     * @remarks
     * 需在 connect 之后、auth 之前调用。
     * 内部走 libssh2_userauth_list。
     ************************************************************************/
    std::vector<std::string> supportedAuthMethods(
        const std::string& username );

    // ---- 命令执行 ----

    using ExecCallback = std::function<void( SshExecResult )>;

    /************************************************************************
     * @brief   执行一条远端命令（同步阻塞）
     * @param   command 待执行的 shell 命令
     * @param   timeoutMs 通道读写超时，默认 30000 毫秒（超时只影响读，
     *                    远端进程仍在运行）
     * @return  SshExecResult（含 stdout / stderr / exitCode）
     * **********************************************************************
     * @remarks
     * 已认证后才能调用。命令执行完成后通道自动关闭，会话仍可用。
     ************************************************************************/
    SshExecResult exec( const std::string& command,
                        int timeoutMs = 30000 );

    /************************************************************************
     * @brief   异步执行一条远端命令，不阻塞当前线程
     * @param   command 待执行的 shell 命令
     * @param   cb 完成后触发的回调，在内部工作线程上执行
     * @param   timeoutMs 通道读写超时，默认 30000 毫秒
     * **********************************************************************
     * @remarks
     * 内部起独立临时线程执行 exec(command, timeoutMs)，完成后调用 cb。
     * 不依赖 EventLoop。会话生命周期必须覆盖到回调触发为止。
     ************************************************************************/
    void execAsync( const std::string& command,
                    ExecCallback cb,
                    int timeoutMs = 30000 );

    // ---- 主机密钥校验 ----

    /************************************************************************
     * @brief   设置主机密钥校验回调
     * @param   cb 回调函数；返回 true 表示接受该主机密钥，false 表示拒绝
     * **********************************************************************
     * @remarks
     * 回调签名：
     *   bool cb(host, port, keyType, fingerprint)
     * 默认不设置时，首次连接的任何密钥都接受（仅打印 fingerprint）。
     * 典型做法：把 fingerprint 与 known_hosts 比对后返回 true/false。
     ************************************************************************/
    void setHostKeyCallback( HostKeyCallback cb )
    {
        hostKeyCb_ = std::move( cb );
    }

    // ---- 错误查询 ----

    /************************************************************************
     * @brief   最近一次操作的错误码（libssh2 错误码，未启用 SSH 时恒 0）
     * @return  libssh2 错误码或 0（无错 / 未启用）
     * **********************************************************************
     * @remarks
     * ************************************************************************/
    int lastError() const { return lastErr_; }

    /************************************************************************
     * @brief   最近一次操作的可读错误信息
     * @return  错误描述字符串
     * **********************************************************************
     * @remarks
     * ************************************************************************/
    const std::string& lastErrorText() const { return lastErrText_; }

private:
    // PIMPL：隐藏 libssh2 具体类型（struct 内部声明）
    struct Impl;
    std::unique_ptr<Impl> impl_;

    HostKeyCallback hostKeyCb_;
    int lastErr_ { 0 };
    std::string lastErrText_;
};

}  // namespace yynet
