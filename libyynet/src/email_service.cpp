/************************************************************************
* @copyright Copyright (c) 2026
*            All rights reserved.
* **********************************************************************
* @brief   通用邮件服务实现
* @file    email_service.cpp
* @author  yongliang.wang (youyuanshanren@163.com)
* @version 0.0.1
* @date    2026-12-10
* **********************************************************************
* @remarks
************************************************************************/
#include "yynet/email_service.h"
#include "yynet/email_message.h"
#include "yynet/smtp_client.h"
#include "yynet/imap_client.h"

namespace yynet {

void EmailService::setAccount( const std::string& smtpHost,
                               const std::string& imapHost,
                               uint16_t smtpPort,
                               uint16_t imapPort,
                               const std::string& username,
                               const std::string& password,
                               bool useSsl )
{
    smtpHost_  = smtpHost;
    imapHost_  = imapHost;
    smtpPort_  = smtpPort;
    imapPort_  = imapPort;
    username_  = username;
    password_  = password;
    useSsl_    = useSsl;
}

bool EmailService::login()
{
    error_.clear();

    // SMTP 连接 + 认证
    smtp_ = new SmtpClient( smtpHost_, smtpPort_, useSsl_ );
    if ( !smtp_->connect() )
    {
        error_ = "SMTP connect: " + smtp_->error();
        delete smtp_;
        smtp_ = nullptr;
        return false;
    }
    if ( !smtp_->login( username_, password_ ) )
    {
        error_ = "SMTP login: " + smtp_->error();
        delete smtp_;
        smtp_ = nullptr;
        return false;
    }

    // IMAP 连接 + 认证
    imap_ = new ImapClient( imapHost_, imapPort_, useSsl_ );
    if ( !imap_->connect() )
    {
        error_ = "IMAP connect: " + imap_->error();
        delete smtp_;
        smtp_ = nullptr;
        delete imap_;
        imap_ = nullptr;
        return false;
    }
    if ( !imap_->login( username_, password_ ) )
    {
        error_ = "IMAP login: " + imap_->error();
        delete smtp_;
        smtp_ = nullptr;
        delete imap_;
        imap_ = nullptr;
        return false;
    }

    return true;
}

bool EmailService::sendMail( const std::string& recipientEmail,
                             const std::string& recipientName,
                             const std::string& subject,
                             const std::string& htmlBody,
                             const std::vector<std::pair<std::string, std::vector<uint8_t>>>& attachments )
{
    error_.clear();

    if ( !smtp_ )
    {
        error_ = "not logged in";
        return false;
    }

    EmailMessage msg;
    msg.setSender( username_ );
    msg.addRecipient( recipientEmail, recipientName );
    msg.setSubject( subject );
    msg.setHtmlBody( htmlBody );

    for ( auto& att : attachments )
    {
        msg.addAttachment( att.first, att.second );
    }

    if ( !smtp_->sendMail( msg ) )
    {
        error_ = smtp_->error();
        return false;
    }

    return true;
}

bool EmailService::sendTextMail( const std::string& recipientEmail,
                                  const std::string& recipientName,
                                  const std::string& subject,
                                  const std::string& textBody )
{
    error_.clear();

    if ( !smtp_ )
    {
        error_ = "not logged in";
        return false;
    }

    EmailMessage msg;
    msg.setSender( username_ );
    msg.addRecipient( recipientEmail, recipientName );
    msg.setSubject( subject );
    msg.setTextBody( textBody );

    if ( !smtp_->sendMail( msg ) )
    {
        error_ = smtp_->error();
        return false;
    }

    return true;
}

bool EmailService::listInbox( std::vector<EmailSummary>& out )
{
    error_.clear();

    if ( !imap_ )
    {
        error_ = "not logged in";
        return false;
    }

    // 搜索所有邮件
    auto seqNums = imap_->searchAll();
    if ( seqNums.empty() )
    {
        out.clear();
        return true;
    }

    // 获取摘要
    if ( !imap_->fetchSummaries( seqNums, out ) )
    {
        error_ = imap_->error();
        return false;
    }

    return true;
}

bool EmailService::searchBySubject( const std::string& keyword, std::vector<uint32_t>& out )
{
    error_.clear();

    if ( !imap_ )
    {
        error_ = "not logged in";
        return false;
    }

    out = imap_->searchBySubject( keyword );
    return true;
}

bool EmailService::searchByFrom( const std::string& keyword, std::vector<uint32_t>& out )
{
    error_.clear();

    if ( !imap_ )
    {
        error_ = "not logged in";
        return false;
    }

    out = imap_->searchByFrom( keyword );
    return true;
}

bool EmailService::readMail( uint32_t seqNum, std::string& out )
{
    error_.clear();

    if ( !imap_ )
    {
        error_ = "not logged in";
        return false;
    }

    if ( !imap_->fetchMail( seqNum, out ) )
    {
        error_ = imap_->error();
        return false;
    }

    return true;
}

bool EmailService::getMailboxStatus( uint32_t& total, uint32_t& recent )
{
    error_.clear();

    if ( !imap_ )
    {
        error_ = "not logged in";
        return false;
    }

    if ( !imap_->getMailboxStatus( total, recent ) )
    {
        error_ = imap_->error();
        return false;
    }

    return true;
}

void EmailService::logout()
{
    if ( smtp_ )
    {
        smtp_->quit();
        delete smtp_;
        smtp_ = nullptr;
    }
    if ( imap_ )
    {
        imap_->logout();
        delete imap_;
        imap_ = nullptr;
    }
}

const std::string& EmailService::error() const
{
    return error_;
}

}  // namespace yynet
