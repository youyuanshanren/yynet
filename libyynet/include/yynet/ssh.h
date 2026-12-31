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
 *
 *          线程安全（修复 5.1 后）：
 *          - 同一实例上的阻塞会话操作（auth/exec/...）由内部互斥锁
 *            串行化，可与 execAsync 在途操作并发调用而不竞争 session。
 *          - execAsync 的内部线程持有会话状态的快照（shared_ptr），
 *            不捕获裸 this；对象析构或 disconnect() 后，在途异步操作
 *            仍可安全结束（disconnect 会置取消标志让其在读循环中提前
 *            退出），不会访问悬空对象。
 *          - execAsync 的完成回调在内部工作线程上触发，回调触发时
 *            SshClient 本体可能已经析构：回调不得解引用 SshClient。
 *          - connect/disconnect 本身仍非线程安全，不要多线程并发调用。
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
 *          由 exec() / execAsync() 返回，包含 stdOut / stdErr 与退出码。
 *
 *          ok 语义（修复 8.3 后）：
 *          - ok == true 仅表示：命令成功下发执行、输出读取完整、
 *            通道正常收尾，且远端进程退出码为 0。
 *          - 远端进程退出码非 0 时 ok == false，但 stdout / stderr /
 *            exitCode 仍然填充（执行层面的失败不是传输层错误，
 *            此时 err 可能为空，请用 exitCode 判断）。
 *          - 读输出中途出错、总超时或 wait_eof/wait_closed 失败时
 *            ok == false 且 err 给出原因，此时 exitCode 可能为 -1。
 ************************************************************************/
struct SshExecResult {
  bool ok{false}; // 见上方 remarks：true 仅当执行完整成功且退出码为 0
  std::string stdOut; // 标准输出内容（不得用 stdout/stderr：与 MinGW/UCRT 的
                      // stdio 宏冲突）
  std::string stdErr; // 标准错误内容
  int exitCode{-1};   // 远端进程退出码（-1 表示未获取到）
  std::string err;    // 错误信息（传输层/协议层错误；退出码非 0 时可能为空）
};

/************************************************************************
 * @brief   SSH 客户端会话（基于 libssh2）。
 * @date    2026-12-18
 * **********************************************************************
 * @remarks
 *          线程安全说明见类上方 remarks。
 ************************************************************************/
class YYNET_API SshClient {
  DELETE_COPY_MOVE(SshClient)

public:
  // ---- 类型别名 ----

  using HostKeyCallback = std::function<bool(const std::string &host, int port,
                                             const std::string &keyType,
                                             const std::string &fingerprint)>;

  // ---- 构造 / 析构 ----

  /************************************************************************
   * @brief   构造 SSH 客户端
   * **********************************************************************
   * @remarks
   * 析构时若未显式 disconnect，会自动关闭会话。
   * 析构不会等待或打断在途的 execAsync（内部线程持有会话状态快照，
   * 会安全收尾后自行释放会话），因此析构总是及时返回且不悬空。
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
   *
   * !!! BREAKING CHANGE（修复 8.1，自 2026-12-31 修复版起）!!!
   * 主机密钥校验策略从"默认接受任意密钥"改为"默认拒绝未校验密钥"：
   * - 设置了 setHostKeyCallback()：由回调决定是否接受（行为不变）。
   * - 否则按顺序：
   *   1) 设置了 setKnownHostsFile()：与该 known_hosts 文件比对，
   *      匹配才接受；密钥与记录不一致时无条件拒绝（防 MITM）。
   *   2) 未配置 known_hosts 且密钥未校验：默认拒绝，连接失败，
   *      lastErrorText() 说明原因。
   *   3) 显式调用 setAcceptUnknownHostKey(true) 后，"未收录"的
   *      主机密钥可被接受（known_hosts 不匹配仍拒绝）。
   * 迁移方法：老代码若依赖"首次连接任意密钥都接受"的行为，请显式
   * 调用 ssh.setAcceptUnknownHostKey(true)（仅建议用于可信内网），
   * 或改用 setKnownHostsFile() / setHostKeyCallback() 做真正校验。
   ************************************************************************/
  bool connect(const std::string &host, int port = 22, int timeoutMs = 5000);

  /************************************************************************
   * @brief   连接到 SSH 服务器（从 SocketAddress）
   * @param   addr 服务器地址
   * @param   timeoutMs Socket 连接超时，默认 5000 毫秒
   * @return  true 表示连接成功；false 表示失败
   * **********************************************************************
   * @remarks
   * 主机密钥校验策略与 connect(host, port, timeoutMs) 相同
   * （默认拒绝未校验密钥，见 BREAKING CHANGE 说明）。
   ************************************************************************/
  bool connect(const SocketAddress &addr, int timeoutMs = 5000);

  /************************************************************************
   * @brief   断开 SSH 会话
   * **********************************************************************
   * @remarks
   * 若未认证，直接关闭 TCP 连接；已认证则发送 SSH_MSG_DISCONNECT。
   * 会置取消标志使在途 execAsync 的读循环尽快退出；内部线程持有的
   * 会话快照在操作结束后自行释放，因此本调用总是安全且及时返回。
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
  bool authPassword(const std::string &username, const std::string &password);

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
  bool authPublicKey(const std::string &username,
                     const std::string &privKeyPath,
                     const std::string &privKeyPassphrase = "",
                     const std::string &pubKeyPath = "");

  /************************************************************************
   * @brief   查询远端支持的认证方式
   * @param   username SSH 用户名
   * @return  认证方法列表（如 "password", "publickey"）
   * **********************************************************************
   * @remarks
   * 需在 connect 之后、auth 之前调用。
   * 内部走 libssh2_userauth_list。
   ************************************************************************/
  std::vector<std::string> supportedAuthMethods(const std::string &username);

  // ---- 命令执行 ----

  using ExecCallback = std::function<void(SshExecResult)>;

  /************************************************************************
   * @brief   执行一条远端命令（同步阻塞）
   * @param   command 待执行的 shell 命令
   * @param   timeoutMs 总超时（毫秒），默认 30000：覆盖通道建立、
   *                    stdout/stderr 读取与通道收尾全过程
   * @return  SshExecResult（含 stdout / stderr / exitCode；ok 语义见
   *          SshExecResult remarks）
   * **********************************************************************
   * @remarks
   * 已认证后才能调用。命令执行完成后通道自动关闭，会话仍可用。
   * 修复 8.2 后 stdout/stderr 交替轮询读取，远端 stderr 大量输出
   * 不再造成管道死锁。
   ************************************************************************/
  SshExecResult exec(const std::string &command, int timeoutMs = 30000);

  /************************************************************************
   * @brief   异步执行一条远端命令，不阻塞当前线程
   * @param   command 待执行的 shell 命令
   * @param   cb 完成后触发的回调，在内部工作线程上执行
   * @param   timeoutMs 总超时（毫秒），默认 30000
   * **********************************************************************
   * @remarks
   * 修复 5.1 后的生命周期语义：
   * - 内部线程持有会话状态快照（shared_ptr），不捕获裸 this；
   *   对象析构或 disconnect() 后在途异步操作仍安全完成或被取消
   *   标志提前终止，不会访问悬空对象或悬空 session。
   * - 回调在工作线程上触发，触发时 SshClient 本体可能已析构，
   *   回调中不得解引用发起本次调用的 SshClient 对象。
   * - 内部操作与会话上的其它阻塞接口共用一把互斥锁，并发调用
   *   同步接口不会竞争 session。
   ************************************************************************/
  void execAsync(const std::string &command, ExecCallback cb,
                 int timeoutMs = 30000);

  // ---- 主机密钥校验 ----

  /************************************************************************
   * @brief   设置主机密钥校验回调
   * @param   cb 回调函数；返回 true 表示接受该主机密钥，false 表示拒绝
   * **********************************************************************
   * @remarks
   * 回调签名：
   *   bool cb(host, port, keyType, fingerprint)
   * 设置后由回调全权决定是否接受（优先级高于
   * setAcceptUnknownHostKey / setKnownHostsFile）。
   * 典型做法：把 fingerprint 与 known_hosts 比对后返回 true/false。
   * 未设置回调时走默认策略：默认拒绝未校验密钥（见 connect 的
   * BREAKING CHANGE 说明）。
   ************************************************************************/
  void setHostKeyCallback(HostKeyCallback cb) { hostKeyCb_ = std::move(cb); }

  /************************************************************************
   * @brief   是否接受"未校验"的主机密钥（默认 false）
   * @param   accept true 表示接受 known_hosts 中未收录的主机密钥
   * **********************************************************************
   * @remarks
   * 默认 false（修复 8.1：默认拒绝未校验主机密钥，防 MITM）。
   * 仅影响"未收录/未校验"的密钥：若配置了 known_hosts 且密钥与
   * 记录不一致，无论本开关如何都会拒绝。
   * 仅建议在可信内网或首次连接引导场景显式开启。
   ************************************************************************/
  void setAcceptUnknownHostKey(bool accept) { acceptUnknownHostKey_ = accept; }

  /************************************************************************
   * @brief   查询当前是否接受未校验的主机密钥
   * @return  true 表示接受未收录密钥；false 表示默认拒绝
   * **********************************************************************
   * @remarks
   * ************************************************************************/
  bool acceptUnknownHostKey() const { return acceptUnknownHostKey_; }

  /************************************************************************
   * @brief   设置 known_hosts 文件路径（OpenSSH 格式）
   * @param   path 文件路径，如 "/home/user/.ssh/known_hosts"；
   *          空字符串表示不使用 known_hosts
   * **********************************************************************
   * @remarks
   * 设置后 connect 时将远端主机密钥与该文件比对（host:port 粒度）：
   * - 匹配 → 接受；
   * - 不匹配 → 无条件拒绝（疑似 MITM）；
   * - 未收录 → 由 setAcceptUnknownHostKey 决定（默认拒绝）。
   * 文件不存在或解析失败时按"校验失败"拒绝。
   ************************************************************************/
  void setKnownHostsFile(const std::string &path) { knownHostsFile_ = path; }

  /************************************************************************
   * @brief   查询当前配置的 known_hosts 文件路径
   * @return  路径字符串；空表示未配置
   * **********************************************************************
   * @remarks
   * ************************************************************************/
  const std::string &knownHostsFile() const { return knownHostsFile_; }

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
  const std::string &lastErrorText() const { return lastErrText_; }

private:
  // PIMPL：隐藏 libssh2 具体类型（struct 内部声明）
  struct Impl;
  // shared_ptr 而非 unique_ptr：execAsync 的内部线程持有快照，
  // 对象析构后线程仍可安全完成在途操作（修复 5.1）。
  std::shared_ptr<Impl> impl_;

  HostKeyCallback hostKeyCb_;
  bool acceptUnknownHostKey_{false};
  std::string knownHostsFile_;
  int lastErr_{0};
  std::string lastErrText_;

  // 通道执行核心（连接已建立前提），同步 exec 与异步线程共用；
  // 错误只写入返回值，不触碰 SshClient 成员（异步线程无法安全访问）。
  static SshExecResult execOnImpl(Impl &impl, const std::string &command,
                                  int timeoutMs);
};

} // namespace yynet
