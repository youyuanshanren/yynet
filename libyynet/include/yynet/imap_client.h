/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   IMAP 客户端（RFC 3501）：读取邮件。
 * @file    imap_client.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-10
 * **********************************************************************
 * @remarks
 *          IMAP 协议客户端，支持：
 *            - SSL/TLS 连接（端口 993，隐式 TLS，校验证书链与主机名/SNI）
 *            - 明文连接（端口 143 配合 useSsl=false；部分服务器如 139 的 143
 * 不支持 STARTTLS）
 *            - LOGIN 认证（quoted-string 转义，错误信息不回显密码）
 *            - SELECT INBOX
 *            - SEARCH 搜索邮件
 *            - FETCH 读取邮件
 *          用法：
 *            yynet::ImapClient imap("imap.example.com", 993, true);
 *            imap.connect();
 *            imap.login("user@example.com", "password");
 *            auto ids = imap.searchAll();
 *            auto mail = imap.fetch(ids[0]);
 *            imap.logout();
 ************************************************************************/
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"

namespace yynet {

/************************************************************************
 * @brief   IMAP 邮件摘要（SEARCH/FETCH 结果）
 * @date    2026-12-10
 * **********************************************************************
 * @remarks
 *          包含邮件序号、UID、主题、发件人、收件人、日期、大小。
 ************************************************************************/
struct EmailSummary {
  uint32_t seqNum = 0; // 邮件序号（IMAP 内部序号）
  uint32_t uid = 0;    // 邮件 UID
  std::string subject; // 主题
  std::string from;    // 发件人
  std::string to;      // 收件人
  std::string date;    // 日期
  uint32_t size = 0;   // 邮件大小（字节）
};

/************************************************************************
 * @brief   IMAP 客户端（RFC 3501）
 * @date    2026-12-10
 * **********************************************************************
 * @remarks
 *          同步阻塞式 IMAP 客户端。
 *          SSL/TLS 通过 OpenSSL 实现。
 ************************************************************************/
class YYNET_API ImapClient {
  DELETE_COPY_MOVE(ImapClient)

public:
  /************************************************************************
   * @brief   构造 IMAP 客户端
   * @param   host IMAP 服务器地址
   * @param   port IMAP 服务器端口，993（SSL）或 143（明文）
   * @param   useSsl 是否使用 SSL/TLS，默认 true
   * **********************************************************************
   * @remarks
   ************************************************************************/
  ImapClient(const std::string &host, uint16_t port, bool useSsl = true);

  /************************************************************************
   * @brief   销毁 IMAP 客户端，断开连接
   * **********************************************************************
   * @remarks
   ************************************************************************/
  ~ImapClient();

  /************************************************************************
   * @brief   连接到 IMAP 服务器
   * @param   timeoutMs 连接超时，默认 10000 毫秒
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 连接后等待服务器问候（* OK）。
   * SSL 模式下自动完成 SSL 握手。
   ************************************************************************/
  bool connect(int timeoutMs = 10000);

  /************************************************************************
   * @brief   IMAP 认证登录
   * @param   username 用户名（通常为邮箱地址）
   * @param   password 密码或授权码
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   ************************************************************************/
  bool login(const std::string &username, const std::string &password);

  /************************************************************************
   * @brief   选择邮箱文件夹（默认 INBOX）
   * @param   mailbox 邮箱文件夹名，默认 "INBOX"
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 选择后返回邮件总数、最近邮件数等。
   ************************************************************************/
  bool selectMailbox(const std::string &mailbox = "INBOX");

  /************************************************************************
   * @brief   搜索所有邮件
   * @return  邮件序号列表，失败返回空
   * **********************************************************************
   * @remarks
   * 等价于 SEARCH ALL。
   ************************************************************************/
  std::vector<uint32_t> searchAll();

  /************************************************************************
   * @brief   按主题搜索邮件
   * @param   keyword 主题关键词
   * @return  邮件序号列表，失败返回空
   * **********************************************************************
   * @remarks
   * 等价于 SEARCH SUBJECT "keyword"。
   ************************************************************************/
  std::vector<uint32_t> searchBySubject(const std::string &keyword);

  /************************************************************************
   * @brief   按发件人搜索邮件
   * @param   keyword 发件人关键词
   * @return  邮件序号列表，失败返回空
   * **********************************************************************
   * @remarks
   * 等价于 SEARCH FROM "keyword"。
   ************************************************************************/
  std::vector<uint32_t> searchByFrom(const std::string &keyword);

  /************************************************************************
   * @brief   获取邮件列表（摘要）
   * @param   seqNums 邮件序号列表
   * @param   out 存放邮件摘要结果
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 使用 FETCH ... (FLAGS INTERNALDATE RFC822.SIZE ENVELOPE) 获取摘要。
   ************************************************************************/
  bool fetchSummaries(const std::vector<uint32_t> &seqNums,
                      std::vector<EmailSummary> &out);

  /************************************************************************
   * @brief   读取完整邮件（RFC822）
   * @param   seqNum 邮件序号
   * @param   out 存放完整邮件原始内容（含 MIME 头部和正文）
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 使用 FETCH seqNum (RFC822) 获取完整邮件。
   ************************************************************************/
  bool fetchMail(uint32_t seqNum, std::string &out);

  /************************************************************************
   * @brief   获取收件箱邮件数量
   * @param   total 邮件总数
   * @param   recent 最近邮件数
   * @return  成功返回 true
   * **********************************************************************
   * @remarks
   * 需要在 selectMailbox 之后调用。
   ************************************************************************/
  bool getMailboxStatus(uint32_t &total, uint32_t &recent);

  /************************************************************************
   * @brief   退出 IMAP 会话
   * **********************************************************************
   * @remarks
   * 发送 LOGOUT 命令并关闭连接。
   ************************************************************************/
  void logout();

  /************************************************************************
   * @brief   获取最后一次操作的错误信息
   * @return  错误描述字符串
   * **********************************************************************
   * @remarks
   * 成功时为空字符串。
   ************************************************************************/
  const std::string &error() const;

private:
  // 关闭连接并释放 SSL 资源（幂等）
  void closeConnection();

  // 发送 IMAP 命令并等待 tagged OK，失败时 error_ 使用
  // displayCmd（避免泄露密码）
  bool sendCommand(const std::string &tag, const std::string &cmd,
                   const std::string &displayCmd = "");

  // 发送 IMAP 命令并返回完整响应（含未标记行，literal 以占位符替代），并校验
  // tagged OK
  bool sendCommandEx(const std::string &tag, const std::string &cmd,
                     std::string &resp,
                     std::vector<std::string> *literals = nullptr);

  bool writeRaw(const std::string &data, int timeoutMs);
  bool readExact(size_t n, std::string &data, int timeoutMs);

  // 读取一行响应（去除 \r\n，保留跨 recv 缓冲）
  bool readLine(std::string &line, int timeoutMs);

  // 读取直到 tagged 响应（tag + 空格开头的一行），正确处理响应内 {size} literal
  bool readTaggedResponse(const std::string &tag, std::string &response,
                          std::vector<std::string> *literals = nullptr);

  // 解析响应中的 tagged 行是否为 OK，找不到返回 false
  static bool isTaggedOk(const std::string &tag, const std::string &response);

  // 解析 SEARCH 响应
  static std::vector<uint32_t> parseSearchResponse(const std::string &resp);

  // 从一条完整的 "* N FETCH (...)" 文本解析摘要
  static bool parseFetchSummary(const std::string &fetchBlock,
                                EmailSummary &sum);

  std::string host_;
  uint16_t port_;
  bool useSsl_;

  Socket sock_; // RAII 拥有 fd 所有权
  void *sslCtx_ = nullptr;
  void *ssl_ = nullptr;

  std::string recvBuf_;         // 跨 recv 保留字节（含 literal 后续字节）
  std::string selectedMailbox_; // 最近 select 成功的邮箱名
  int timeoutMs_ = 10000;       // connect 指定的默认读写超时
  uint32_t nextTag_ = 1;
  std::string error_;
};

} // namespace yynet
