/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   邮件验证码发送与收件箱验证示例
 * @file    demo_email.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 1.2.0
 * @date    2026-12-31
 * **********************************************************************
 * @remarks
 *   用法（推荐通过环境变量传授权码，避免命令行历史泄露）：
 *     EMAIL_USER=xxx@139.com EMAIL_PASS=授权码 \
 *       ./demo_email smtp.139.com 465 imap.139.com 993 [收件人邮箱，默认同发件人]
 ************************************************************************/
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "yynet/email_service.h"

int main(int argc, char **argv) {
  if (argc < 5) {
    std::cerr << "Usage:\n"
              << "  EMAIL_USER=<邮箱> EMAIL_PASS=<授权码> " << argv[0]
              << " <smtp_host> <smtp_port> <imap_host> <imap_port> "
                 "[to_email] [use_ssl=0|1]\n\n"
              << "Example (139 mail verification code):\n"
              << "  EMAIL_USER=xxx@139.com EMAIL_PASS=authcode " << argv[0]
              << " smtp.139.com 465 imap.139.com 993\n";
    return 1;
  }

  const char *userEnv = std::getenv("EMAIL_USER");
  const char *passEnv = std::getenv("EMAIL_PASS");
  if (!userEnv || !passEnv) {
    std::cerr << "Please set EMAIL_USER and EMAIL_PASS env vars.\n";
    return 1;
  }

  std::string smtpHost = argv[1];
  uint16_t smtpPort = static_cast<uint16_t>(std::stoi(argv[2]));
  std::string imapHost = argv[3];
  uint16_t imapPort = static_cast<uint16_t>(std::stoi(argv[4]));
  std::string toEmail = (argc > 5) ? argv[5] : userEnv;
  bool useSsl = (argc > 6) ? (std::stoi(argv[6]) != 0) : true;

  // 生成 6 位随机验证码
  std::random_device rd;
  int codeNum = rd() % 1000000;
  std::string code = std::to_string(codeNum);
  if (code.size() < 6) code = std::string(6 - code.size(), '0') + code;

  std::string subject = "【yynet】您的验证码：" + code;

  yynet::EmailService svc;
  svc.setAccount(smtpHost, imapHost, smtpPort, imapPort, userEnv, passEnv, useSsl);

  if (!svc.login()) {
    std::cerr << "Email login failed: " << svc.error() << "\n";
    return 2;
  }
  std::cout << "Email login OK (SMTP " << smtpHost << ":" << smtpPort
            << ", IMAP " << imapHost << ":" << imapPort << ")\n";

  std::string htmlBody =
      "<p>您好，</p><p>本次验证码为：<b style=\"font-size:20px;color:#1a73e8\">" +
      code + "</b></p><p>5 分钟内有效，请勿泄露给他人。</p>";

  if (!svc.sendMail(toEmail, "", subject, htmlBody)) {
    std::cerr << "Send verification mail failed: " << svc.error() << "\n";
    return 3;
  }
  std::cout << "Verification code mail sent! code=" << code
            << " subject=" << subject << "\n";

  // 轮询收件箱搜索刚发的邮件并读取原文确认到达
  for (int i = 0; i < 10; ++i) {
    std::vector<uint32_t> ids;
    if (svc.searchBySubject(subject, ids) && !ids.empty()) {
      std::string raw;
      if (svc.readMail(ids.back(), raw)) {
        bool foundCode = raw.find(code) != std::string::npos;
        std::cout << "Mail arrived in INBOX (seq=" << ids.back()
                  << "), raw size=" << raw.size()
                  << ", contains code: " << (foundCode ? "yes" : "encoded") << "\n";
        svc.logout();
        return 0;
      }
    }
    std::this_thread::sleep_for(std::chrono::seconds(2));
  }

  std::cout << "Mail sent, not found in INBOX within 20s (check junk folder).\n";
  svc.logout();
  return 0;
}
