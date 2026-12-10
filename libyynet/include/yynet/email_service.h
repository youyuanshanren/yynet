/************************************************************************
* @copyright Copyright (c) 2026
*            All rights reserved.
* **********************************************************************
* @brief   通用邮件服务：登录、发送、读取。
* @file    email_service.h
* @author  yongliang.wang (youyuanshanren@163.com)
* @version 0.0.1
* @date    2026-12-10
* **********************************************************************
* @remarks
*          封装 SMTP（发送）+ IMAP（读取），提供高层 API：
*            - setAccount：设置 SMTP + IMAP 服务器信息
*            - login：登录认证
*            - sendMail：发送邮件（支持附件）
*            - listInbox：列出收件箱邮件
*            - readMail：读取指定邮件
*          用法：
*            yynet::EmailService svc;
*            svc.setAccount("smtp.example.com", "imap.example.com",
*                           465, 993, "user@example.com", "password");
*            svc.login();
*            svc.sendMail("to@example.com", "Subject", "<h1>Hello</h1>");
*            auto mails = svc.listInbox();
*            auto body = svc.readMail(mails[0].seqNum);
************************************************************************/
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "yynet/export.h"
#include "yynet/global_macro.h"

namespace yynet {

struct EmailSummary;
class EmailMessage;

/************************************************************************
* @brief   通用邮件服务
* @date    2026-12-10
* **********************************************************************
* @remarks
*          封装 SmtpClient（发送）+ ImapClient（读取）。
*          同步阻塞式调用。
************************************************************************/
class YYNET_API EmailService
{
    DELETE_COPY_MOVE( EmailService )

public:
    /************************************************************************
     * @brief   构造邮件服务
     * **********************************************************************
     * @remarks
     ************************************************************************/
    EmailService() = default;

    /************************************************************************
     * @brief   设置邮件账户信息
     * @param   smtpHost SMTP 服务器地址（发送邮件用）
     * @param   imapHost IMAP 服务器地址（读取邮件用）
     * @param   smtpPort SMTP 端口，465（SSL）或 587（STARTTLS）或 25（明文）
     * @param   imapPort IMAP 端口，993（SSL）或 143（明文）
     * @param   username 用户名（通常为邮箱地址）
     * @param   password 密码或授权码
     * @param   useSsl 是否使用 SSL/TLS，默认 true
     * **********************************************************************
     * @remarks
     * SMTP 和 IMAP 共用同一组用户名和密码。
     ************************************************************************/
    void setAccount( const std::string& smtpHost,
                     const std::string& imapHost,
                     uint16_t smtpPort,
                     uint16_t imapPort,
                     const std::string& username,
                     const std::string& password,
                     bool useSsl = true );

    /************************************************************************
     * @brief   登录认证（SMTP + IMAP）
     * @return  成功返回 true
     * **********************************************************************
     * @remarks
     * 同时连接 SMTP 和 IMAP 服务器并认证。
     * 后续 sendMail / listInbox / readMail 无需再次登录。
     ************************************************************************/
    bool login();

    /************************************************************************
     * @brief   发送邮件
     * @param   recipientEmail 收件人邮箱地址
     * @param   recipientName 收件人显示名（可为空）
     * @param   subject 邮件主题
     * @param   htmlBody HTML 正文内容
     * @param   attachments 附件列表（文件名 + 二进制数据），可为空
     * @return  成功返回 true
     * **********************************************************************
     * @remarks
     * 通过 SMTP 发送邮件。
     ************************************************************************/
    bool sendMail( const std::string& recipientEmail,
                   const std::string& recipientName,
                   const std::string& subject,
                   const std::string& htmlBody,
                   const std::vector<std::pair<std::string, std::vector<uint8_t>>>& attachments = {} );

    /************************************************************************
     * @brief   发送纯文本邮件
     * @param   recipientEmail 收件人邮箱地址
     * @param   recipientName 收件人显示名（可为空）
     * @param   subject 邮件主题
     * @param   textBody 纯文本正文
     * @return  成功返回 true
     * **********************************************************************
     * @remarks
     ************************************************************************/
    bool sendTextMail( const std::string& recipientEmail,
                       const std::string& recipientName,
                       const std::string& subject,
                       const std::string& textBody );

    /************************************************************************
     * @brief   列出收件箱邮件摘要
     * @param   out 存放邮件摘要列表
     * @return  成功返回 true
     * **********************************************************************
     * @remarks
     * 通过 IMAP SEARCH ALL + FETCH 获取邮件列表。
     ************************************************************************/
    bool listInbox( std::vector<EmailSummary>& out );

    /************************************************************************
     * @brief   按主题搜索邮件
     * @param   keyword 主题关键词
     * @param   out 存放匹配的邮件序号列表
     * @return  成功返回 true
     * **********************************************************************
     * @remarks
     ************************************************************************/
    bool searchBySubject( const std::string& keyword, std::vector<uint32_t>& out );

    /************************************************************************
     * @brief   按发件人搜索邮件
     * @param   keyword 发件人关键词
     * @param   out 存放匹配的邮件序号列表
     * @return  成功返回 true
     * **********************************************************************
     * @remarks
     ************************************************************************/
    bool searchByFrom( const std::string& keyword, std::vector<uint32_t>& out );

    /************************************************************************
     * @brief   读取指定邮件的完整内容
     * @param   seqNum 邮件序号（来自 listInbox/search 结果）
     * @param   out 存放完整邮件原始内容（MIME 格式）
     * @return  成功返回 true
     * **********************************************************************
     * @remarks
     * 通过 IMAP FETCH 获取完整邮件。
     ************************************************************************/
    bool readMail( uint32_t seqNum, std::string& out );

    /************************************************************************
     * @brief   获取收件箱邮件数量
     * @param   total 邮件总数
     * @param   recent 最近邮件数
     * @return  成功返回 true
     * **********************************************************************
     * @remarks
     ************************************************************************/
    bool getMailboxStatus( uint32_t& total, uint32_t& recent );

    /************************************************************************
     * @brief   退出邮件会话，断开所有连接
     * **********************************************************************
     * @remarks
     ************************************************************************/
    void logout();

    /************************************************************************
     * @brief   获取最后一次操作的错误信息
     * @return  错误描述字符串
     * **********************************************************************
     * @remarks
     * 成功时为空字符串。
     ************************************************************************/
    const std::string& error() const;

private:
    std::string smtpHost_;
    std::string imapHost_;
    uint16_t smtpPort_ = 465;
    uint16_t imapPort_ = 993;
    std::string username_;
    std::string password_;
    bool useSsl_ = true;

    // SMTP / IMAP 客户端实例（login 后有效）
    class SmtpClient* smtp_ = nullptr;
    class ImapClient* imap_ = nullptr;

    std::string error_;
};

}  // namespace yynet
