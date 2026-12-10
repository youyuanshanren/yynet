/************************************************************************
* @copyright Copyright (c) 2026
*            All rights reserved.
* **********************************************************************
* @brief   MIME 邮件消息构建器：支持纯文本/HTML 正文与附件。
* @file    email_message.h
* @author  yongliang.wang (youyuanshanren@163.com)
* @version 0.0.1
* @date    2026-12-10
* **********************************************************************
* @remarks
*          构建 RFC 2045 MIME 消息：头部 + 正文 + 附件。
*          用法：
*            yynet::EmailMessage msg;
*            msg.setSender("from@example.com", "Sender Name");
*            msg.addRecipient("to@example.com", "Recipient Name");
*            msg.setSubject("Hello");
*            msg.setHtmlBody("<h1>Hello</h1>");
*            msg.addAttachment("file.txt", fileData);
*            std::string raw = msg.encode();
************************************************************************/
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "yynet/export.h"
#include "yynet/global_macro.h"

namespace yynet {

/************************************************************************
* @brief   MIME 附件：文件名 + 二进制数据 + MIME 类型
* @date    2026-12-10
* **********************************************************************
* @remarks
*          文件名和 MIME 类型用于 Content-Type 头部；
*          data 为附件文件的完整二进制内容。
************************************************************************/
struct YYNET_API EmailAttachment
{
    std::string filename;    // 附件文件名
    std::string mimeType;    // MIME 类型，如 "text/plain"、"application/pdf"
    std::vector<uint8_t> data; // 附件二进制内容
};

/************************************************************************
* @brief   MIME 邮件消息构建器
* @date    2026-12-10
* **********************************************************************
* @remarks
*          构建 RFC 2045 MIME 消息：头部 + 正文 + 附件。
*          支持纯文本（text/plain）和 HTML（text/html）两种正文。
*          附件以 multipart/mixed 方式附加。
*          encode() 返回完整 MIME 消息字符串（含头部和正文）。
************************************************************************/
class YYNET_API EmailMessage
{
    DELETE_COPY_MOVE( EmailMessage )

public:
    /************************************************************************
     * @brief   构造空邮件消息
     * **********************************************************************
     * @remarks
     ************************************************************************/
    EmailMessage() = default;

    /************************************************************************
     * @brief   设置发件人
     * @param   email 发件人邮箱地址
     * @param   name 发件人显示名（可为空）
     * **********************************************************************
     * @remarks
     ************************************************************************/
    void setSender( const std::string& email, const std::string& name = "" );

    /************************************************************************
     * @brief   添加收件人
     * @param   email 收件人邮箱地址
     * @param   name 收件人显示名（可为空）
     * **********************************************************************
     * @remarks
     * 可多次调用添加多个收件人。
     ************************************************************************/
    void addRecipient( const std::string& email, const std::string& name = "" );

    /************************************************************************
     * @brief   设置邮件主题
     * @param   subject 邮件主题
     * **********************************************************************
     * @remarks
     ************************************************************************/
    void setSubject( const std::string& subject );

    /************************************************************************
     * @brief   设置纯文本正文
     * @param   body 纯文本正文内容
     * **********************************************************************
     * @remarks
     * 设置纯文本正文后，HTML 正文被清除。
     ************************************************************************/
    void setTextBody( const std::string& body );

    /************************************************************************
     * @brief   设置 HTML 正文
     * @param   body HTML 正文内容
     * **********************************************************************
     * @remarks
     * 设置 HTML 正文后，纯文本正文被清除。
     * 如果同时需要纯文本和 HTML（multipart/alternative），
     * 先调用 setTextBody 再调用 setHtmlBody。
     ************************************************************************/
    void setHtmlBody( const std::string& body );

    /************************************************************************
     * @brief   添加附件
     * @param   filename 附件文件名
     * @param   data 附件二进制内容
     * @param   mimeType 附件 MIME 类型（默认 application/octet-stream）
     * **********************************************************************
     * @remarks
     * 可多次调用添加多个附件。
     ************************************************************************/
    void addAttachment( const std::string& filename,
                        const std::vector<uint8_t>& data,
                        const std::string& mimeType = "application/octet-stream" );

    /************************************************************************
     * @brief   编码为完整 MIME 消息字符串
     * @return  MIME 消息字符串（含头部 + 正文 + 附件）
     * **********************************************************************
     * @remarks
     * 生成的字符串可直接通过 SMTP DATA 命令发送。
     ************************************************************************/
    std::string encode() const;

private:
    std::string senderEmail_;
    std::string senderName_;
    std::vector<std::pair<std::string, std::string>> recipients_;
    std::string subject_;
    std::string textBody_;
    std::string htmlBody_;
    std::vector<EmailAttachment> attachments_;
};

}  // namespace yynet
