/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   SMTP 客户端（RFC 5321）：支持 SSL/TLS 和明文连接。
 * @file    smtp_client.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-10
 * **********************************************************************
 * @remarks
 *          SMTP 协议客户端，支持：
 *            - SSL/TLS 连接（端口 465，隐式 TLS）
 *            - STARTTLS（端口 587 / 25 配合 useSsl=true，先明文再升级 TLS）
 *            - 明文连接（端口 25 配合 useSsl=false）
 *            - SMTP AUTH LOGIN / PLAIN 认证（TLS 下校验证书链与主机名）
 *          用法：
 *            yynet::SmtpClient smtp("smtp.example.com", 465, true);
 *            smtp.connect();
 *            smtp.login("user@example.com", "password");
 *            smtp.sendMail(msg);
 *            smtp.quit();
 ************************************************************************/
#pragma once

#include <cstdint>
#include <string>

#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"

namespace yynet {

class EmailMessage;

/************************************************************************
 * @brief   SMTP 客户端（RFC 5321）
 * @date    2026-12-10
 * **********************************************************************
 * @remarks
 *          同步阻塞式 SMTP 客户端。
 *          SSL/TLS 通过 OpenSSL 实现（编译时需链接 -lssl -lcrypto），
 *          默认校验服务器证书链与主机名/SNI。
 *          未编译 OpenSSL 时若 useSsl=true 将明确报错返回
 * false（不静默降级明文，避免凭据泄露）。
 ************************************************************************/
class YYNET_API SmtpClient {
  DELETE_COPY_MOVE(SmtpClient)

public:
  /************************************************************************
   * @brief   SMTP 连接模式
   * **********************************************************************
   * @remarks
   *          SslConnection：连接后立即 SSL/TLS 握手（端口 465）
   *          TcpConnection：明文连接（端口 25）
   *          StartTlsConnection：先明文连接，STARTTLS 后升级 TLS（端口 587）
   ************************************************************************/
  enum class ConnectionMode {
    SslConnection,
    TcpConnection,
    StartTlsConnection,
  };

  /************************************************************************
   * @brief   构造 SMTP 客户端
   * @param   host SMTP 服务器地址
   * @param   port SMTP 服务器端口（465/587/25）
   * @param   useSsl true=SSL/TLS，false=明文
   * **********************************************************************
   * @remarks
   * useSsl=true 时根据端口自动选择 SslConnection（465）或
   * StartTlsConnection（587）。
   ************************************************************************/
  SmtpClient(const std::string &host, uint16_t port, bool useSsl = true);

  /************************************************************************
   * @brief   销毁 SMTP 客户端，断开连接
   * **********************************************************************
   * @remarks
   ************************************************************************/
  ~SmtpClient();

  /************************************************************************
   * @brief   连接到 SMTP 服务器
   * @param   timeoutMs 连接超时，默认 10000 毫秒（约束建连、TLS
   * 握手及后续默认读写超时）
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 连接后等待服务器问候（220）并执行 EHLO（STARTTLS 模式握手后重新 EHLO）。
   * SSL 模式下自动完成 SSL 握手。重复调用会先关闭旧连接。
   ************************************************************************/
  bool connect(int timeoutMs = 10000);

  /************************************************************************
   * @brief   SMTP 认证登录
   * @param   username 用户名（通常为邮箱地址）
   * @param   password 密码或授权码
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 使用 AUTH LOGIN 方式认证。
   ************************************************************************/
  bool login(const std::string &username, const std::string &password);

  /************************************************************************
   * @brief   发送邮件
   * @param   message 已构建的 MIME 邮件消息
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 执行 MAIL FROM -> RCPT TO -> DATA 流程。
   * message 需已通过 EmailMessage::encode() 编码。
   ************************************************************************/
  bool sendMail(const std::string &message);

  /************************************************************************
   * @brief   发送邮件（便捷重载）
   * @param   message EmailMessage 对象
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 自动调用 message.encode()。
   ************************************************************************/
  bool sendMail(const EmailMessage &message);

  /************************************************************************
   * @brief   退出 SMTP 会话
   * **********************************************************************
   * @remarks
   * 发送 QUIT 命令并关闭连接。
   ************************************************************************/
  void quit();

  /************************************************************************
   * @brief   获取最后一次操作的错误信息
   * @return  错误描述字符串
   * **********************************************************************
   * @remarks
   * 成功时为空字符串。
   ************************************************************************/
  const std::string &error() const;

private:
  // 关闭当前连接并释放 SSL 资源（幂等）
  void closeConnection();

  // 发送 SMTP 命令并等待完整响应，校验响应码为 expectedCode
  bool sendCommand(const std::string &cmd, int expectedCode,
                   std::string *fullResp = nullptr);

  // 发送原始字节（处理部分写与 SSL 层）
  bool writeRaw(const std::string &data, int timeoutMs);

  // 读取一行响应（去除 \r\n，支持跨 recv 缓冲与超时控制）
  bool readLine(std::string &line, int timeoutMs);

  // 读取完整响应（含多行 xxx-... / xxx ...，行之间以 '\n'
  // 拼接，末尾带最后响应码行）
  bool readResponse(std::string &response, int timeoutMs);

  // SSL 握手
  bool sslHandshake();

  std::string host_;
  uint16_t port_;
  ConnectionMode mode_;

  // 底层 socket（RAII 拥有所有权，杜绝提前关闭与二次 close）
  Socket sock_;

  // SSL 上下文
  void *sslCtx_ = nullptr; // SSL_CTX*
  void *ssl_ = nullptr;    // SSL*

  std::string recvBuf_;   // 跨 recv 保留的未消费字节
  std::string ehloResp_;  // 最近一次 EHLO 完整响应（含支持的 AUTH 机制）
  int timeoutMs_ = 10000; // connect 传入的默认超时
  std::string error_;
};

} // namespace yynet
