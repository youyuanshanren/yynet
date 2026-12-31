/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   通用邮件服务实现
 * @file    email_service.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 1.2.0
 * @date    2026-12-31
 * **********************************************************************
 * @remarks
 ************************************************************************/
#include "yynet/email_service.h"
#include "yynet/email_message.h"
#include "yynet/imap_client.h"
#include "yynet/smtp_client.h"

namespace yynet {

EmailService::EmailService() = default;

EmailService::~EmailService() { logout(); }

void EmailService::setAccount(const std::string &smtpHost,
                              const std::string &imapHost, uint16_t smtpPort,
                              uint16_t imapPort, const std::string &username,
                              const std::string &password, bool useSsl) {
  smtpHost_ = smtpHost;
  imapHost_ = imapHost;
  smtpPort_ = smtpPort;
  imapPort_ = imapPort;
  username_ = username;
  password_ = password;
  useSsl_ = useSsl;
}

bool EmailService::login() {
  logout();
  error_.clear();

  // 使用 RAII 临时 unique_ptr，全部成功后再接管，异常/失败路径自动释放
  auto smtp = std::make_unique<SmtpClient>(smtpHost_, smtpPort_, useSsl_);
  if (!smtp->connect()) {
    error_ = "SMTP connect: " + smtp->error();
    return false;
  }
  if (!smtp->login(username_, password_)) {
    error_ = "SMTP login: " + smtp->error();
    smtp->quit();
    return false;
  }

  auto imap = std::make_unique<ImapClient>(imapHost_, imapPort_, useSsl_);
  if (!imap->connect()) {
    error_ = "IMAP connect: " + imap->error();
    smtp->quit();
    return false;
  }
  if (!imap->login(username_, password_)) {
    error_ = "IMAP login: " + imap->error();
    imap->logout();
    smtp->quit();
    return false;
  }

  smtp_ = std::move(smtp);
  imap_ = std::move(imap);
  return true;
}

bool EmailService::sendMail(
    const std::string &recipientEmail, const std::string &recipientName,
    const std::string &subject, const std::string &htmlBody,
    const std::vector<std::pair<std::string, std::vector<uint8_t>>>
        &attachments) {
  error_.clear();

  if (!smtp_) {
    error_ = "not logged in";
    return false;
  }

  EmailMessage msg;
  msg.setSender(username_);
  msg.addRecipient(recipientEmail, recipientName);
  msg.setSubject(subject);
  msg.setHtmlBody(htmlBody);

  for (auto &att : attachments) {
    msg.addAttachment(att.first, att.second);
  }

  if (!smtp_->sendMail(msg)) {
    error_ = smtp_->error();
    return false;
  }

  return true;
}

bool EmailService::sendTextMail(const std::string &recipientEmail,
                                const std::string &recipientName,
                                const std::string &subject,
                                const std::string &textBody) {
  error_.clear();

  if (!smtp_) {
    error_ = "not logged in";
    return false;
  }

  EmailMessage msg;
  msg.setSender(username_);
  msg.addRecipient(recipientEmail, recipientName);
  msg.setSubject(subject);
  msg.setTextBody(textBody);

  if (!smtp_->sendMail(msg)) {
    error_ = smtp_->error();
    return false;
  }

  return true;
}

bool EmailService::listInbox(std::vector<EmailSummary> &out) {
  error_.clear();
  out.clear();

  if (!imap_) {
    error_ = "not logged in";
    return false;
  }

  // 确保已选择邮箱（SEARCH/FETCH 需要已选邮箱状态）
  if (!imap_->selectMailbox("INBOX")) {
    error_ = imap_->error();
    return false;
  }

  auto seqNums = imap_->searchAll();
  if (!imap_->error().empty()) {
    error_ = imap_->error();
    return false;
  }
  if (seqNums.empty()) {
    return true;
  }

  if (!imap_->fetchSummaries(seqNums, out)) {
    error_ = imap_->error();
    return false;
  }

  return true;
}

bool EmailService::searchBySubject(const std::string &keyword,
                                   std::vector<uint32_t> &out) {
  error_.clear();
  out.clear();

  if (!imap_) {
    error_ = "not logged in";
    return false;
  }

  if (!imap_->selectMailbox("INBOX")) {
    error_ = imap_->error();
    return false;
  }
  out = imap_->searchBySubject(keyword);
  if (!imap_->error().empty()) {
    error_ = imap_->error();
    out.clear();
    return false;
  }
  return true;
}

bool EmailService::searchByFrom(const std::string &keyword,
                                std::vector<uint32_t> &out) {
  error_.clear();
  out.clear();

  if (!imap_) {
    error_ = "not logged in";
    return false;
  }

  if (!imap_->selectMailbox("INBOX")) {
    error_ = imap_->error();
    return false;
  }
  out = imap_->searchByFrom(keyword);
  if (!imap_->error().empty()) {
    error_ = imap_->error();
    out.clear();
    return false;
  }
  return true;
}

bool EmailService::readMail(uint32_t seqNum, std::string &out) {
  error_.clear();
  out.clear();

  if (!imap_) {
    error_ = "not logged in";
    return false;
  }

  if (!imap_->selectMailbox("INBOX")) {
    error_ = imap_->error();
    return false;
  }
  if (!imap_->fetchMail(seqNum, out)) {
    error_ = imap_->error();
    return false;
  }

  return true;
}

bool EmailService::getMailboxStatus(uint32_t &total, uint32_t &recent) {
  error_.clear();

  if (!imap_) {
    error_ = "not logged in";
    return false;
  }

  if (!imap_->getMailboxStatus(total, recent)) {
    error_ = imap_->error();
    return false;
  }

  return true;
}

void EmailService::logout() {
  if (smtp_) {
    smtp_->quit();
    smtp_.reset();
  }
  if (imap_) {
    imap_->logout();
    imap_.reset();
  }
}

const std::string &EmailService::error() const { return error_; }

} // namespace yynet
