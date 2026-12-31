/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   SMTP 客户端实现（RFC 5321）
 * @file    smtp_client.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 1.2.0
 * @date    2026-12-31
 * **********************************************************************
 * @remarks
 ************************************************************************/
#include "yynet/smtp_client.h"
#include "yynet/email_message.h"

#include <cctype>
#include <set>
#include <vector>

#include "mail_net_util.h"

namespace yynet {

namespace {

using maildetail::recvSome;
using maildetail::sendAll;

// Base64 编码
std::string base64Encode(const std::string &input) {
  static const char tbl[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((input.size() + 2) / 3 * 4);
  size_t i = 0;
  while (i + 2 < input.size()) {
    uint32_t val =
        (static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16) |
        (static_cast<uint32_t>(static_cast<unsigned char>(input[i + 1])) << 8) |
        static_cast<uint32_t>(static_cast<unsigned char>(input[i + 2]));
    out.push_back(tbl[(val >> 18) & 0x3F]);
    out.push_back(tbl[(val >> 12) & 0x3F]);
    out.push_back(tbl[(val >> 6) & 0x3F]);
    out.push_back(tbl[val & 0x3F]);
    i += 3;
  }
  if (i < input.size()) {
    uint32_t val = static_cast<uint32_t>(static_cast<unsigned char>(input[i]))
                   << 16;
    if (i + 1 < input.size()) {
      val |= static_cast<uint32_t>(static_cast<unsigned char>(input[i + 1]))
             << 8;
    }
    out.push_back(tbl[(val >> 18) & 0x3F]);
    out.push_back(tbl[(val >> 12) & 0x3F]);
    out.push_back(i + 1 < input.size() ? tbl[(val >> 6) & 0x3F] : '=');
    out.push_back('=');
  }
  return out;
}

std::string trimCopy(const std::string &s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) {
    ++b;
  }
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
    --e;
  }
  return s.substr(b, e - b);
}

std::string lowerCopy(const std::string &s) {
  std::string r = s;
  for (char &c : r) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return r;
}

int responseCode(const std::string &lineOrResp) {
  if (lineOrResp.size() < 3 ||
      !std::isdigit(static_cast<unsigned char>(lineOrResp[0])) ||
      !std::isdigit(static_cast<unsigned char>(lineOrResp[1])) ||
      !std::isdigit(static_cast<unsigned char>(lineOrResp[2]))) {
    return -1;
  }
  return (lineOrResp[0] - '0') * 100 + (lineOrResp[1] - '0') * 10 +
         (lineOrResp[2] - '0');
}

// 规范化所有换行为 CRLF
std::string normalizeCrlf(const std::string &in) {
  std::string out;
  out.reserve(in.size() + 16);
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '\r') {
      if (i + 1 < in.size() && in[i + 1] == '\n') {
        ++i;
      }
      out += "\r\n";
    } else if (in[i] == '\n') {
      out += "\r\n";
    } else {
      out.push_back(in[i]);
    }
  }
  return out;
}

// SMTP 地址（MAIL FROM / RCPT TO 用）合法性检查：防命令注入
bool isSafeMailAddress(const std::string &addr) {
  if (addr.empty() || addr.find('@') == std::string::npos) {
    return false;
  }
  for (char c : addr) {
    unsigned char uc = static_cast<unsigned char>(c);
    if (uc <= 32 || c == '<' || c == '>' || c == ',' || c == '(' || c == ')') {
      return false;
    }
  }
  return true;
}

// 从 From/To/Cc 字段值提取邮箱地址列表（支持尖括号地址、裸地址、逗号分隔）
std::vector<std::string> extractAddresses(const std::string &value) {
  std::vector<std::string> out;
  size_t pos = 0;
  bool foundBracket = false;
  while (true) {
    size_t lt = value.find('<', pos);
    if (lt == std::string::npos) {
      break;
    }
    size_t gt = value.find('>', lt + 1);
    if (gt == std::string::npos) {
      break;
    }
    std::string a = trimCopy(value.substr(lt + 1, gt - lt - 1));
    if (!a.empty()) {
      out.push_back(a);
    }
    foundBracket = true;
    pos = gt + 1;
  }
  if (!foundBracket) {
    size_t start = 0;
    while (start <= value.size()) {
      size_t comma = value.find(',', start);
      std::string seg = (comma == std::string::npos)
                            ? value.substr(start)
                            : value.substr(start, comma - start);
      seg = trimCopy(seg);
      // 形如 Name <addr> 已被上面覆盖；裸地址可能写成 "Name" addr@dom
      if (seg.find(' ') != std::string::npos) {
        size_t sp = seg.find_last_of(" \t");
        seg = trimCopy(seg.substr(sp + 1));
      }
      if (seg.size() >= 2 && seg.front() == '"' && seg.back() == '"') {
        seg = seg.substr(1, seg.size() - 2);
      }
      if (!seg.empty()) {
        out.push_back(seg);
      }
      if (comma == std::string::npos) {
        break;
      }
      start = comma + 1;
    }
  }
  return out;
}

// 解析邮件头部（处理折行与大小写），提取 From / To / Cc
void extractEnvelopeHeaders(const std::string &rawMessage,
                            std::vector<std::string> &froms,
                            std::vector<std::string> &rcpts) {
  std::string norm = normalizeCrlf(rawMessage);
  size_t hdrEnd = norm.find("\r\n\r\n");
  std::string hdr =
      (hdrEnd == std::string::npos) ? norm : norm.substr(0, hdrEnd);

  std::vector<std::pair<std::string, std::string>> unfolded;
  size_t pos = 0;
  while (pos <= hdr.size()) {
    size_t eol = hdr.find("\r\n", pos);
    std::string line = (eol == std::string::npos) ? hdr.substr(pos)
                                                  : hdr.substr(pos, eol - pos);
    if (!line.empty() && (line[0] == ' ' || line[0] == '\t') &&
        !unfolded.empty()) {
      unfolded.back().second += " " + trimCopy(line);
    } else {
      size_t colon = line.find(':');
      if (colon != std::string::npos) {
        unfolded.emplace_back(lowerCopy(trimCopy(line.substr(0, colon))),
                              trimCopy(line.substr(colon + 1)));
      }
    }
    if (eol == std::string::npos) {
      break;
    }
    pos = eol + 2;
  }

  for (const auto &kv : unfolded) {
    if (kv.first == "from") {
      auto v = extractAddresses(kv.second);
      for (const auto &a : v) {
        froms.push_back(a);
      }
    } else if (kv.first == "to" || kv.first == "cc") {
      auto v = extractAddresses(kv.second);
      for (const auto &a : v) {
        rcpts.push_back(a);
      }
    }
  }
}

// SMTP DATA dot-stuffing（RFC 5321 4.5.2）：行首 '.' 双写，结尾 \r\n.\r\n
std::string dotStuff(const std::string &normMsg) {
  std::string out;
  out.reserve(normMsg.size() + 16);
  size_t pos = 0;
  bool atLineStart = true;
  while (pos < normMsg.size()) {
    if (atLineStart && normMsg[pos] == '.') {
      out.push_back('.');
    }
    char c = normMsg[pos++];
    out.push_back(c);
    atLineStart = (c == '\n');
  }
  if (out.size() < 2 || out.compare(out.size() - 2, 2, "\r\n") != 0) {
    out += "\r\n";
  }
  out += ".\r\n";
  return out;
}

} // namespace

SmtpClient::SmtpClient(const std::string &host, uint16_t port, bool useSsl)
    : host_(host), port_(port) {
  if (useSsl) {
    mode_ = (port == 465) ? ConnectionMode::SslConnection
                          : ConnectionMode::StartTlsConnection;
  } else {
    mode_ = ConnectionMode::TcpConnection;
  }
}

SmtpClient::~SmtpClient() { closeConnection(); }

void SmtpClient::closeConnection() {
#if defined(YYNET_HAVE_OPENSSL)
  if (ssl_) {
    SSL *ssl = static_cast<SSL *>(ssl_);
    // 若对端未正常关闭则 SSL_shutdown 可能返回 <=0，这里仅尽力通知后直接释放
    SSL_shutdown(ssl);
  }
  maildetail::freeSsl(ssl_, sslCtx_);
#endif
  sock_.close();
  recvBuf_.clear();
  ehloResp_.clear();
}

bool SmtpClient::connect(int timeoutMs) {
  closeConnection();
  error_.clear();
  timeoutMs_ = (timeoutMs > 0) ? timeoutMs : 10000;

  if (!maildetail::connectTcp(host_, port_, timeoutMs_, sock_, error_)) {
    closeConnection();
    return false;
  }

  if (mode_ == ConnectionMode::SslConnection) {
    if (!sslHandshake()) {
      closeConnection();
      return false;
    }
  }

  std::string resp;
  if (!readResponse(resp, timeoutMs_)) {
    error_ = "no server greeting" + (error_.empty() ? "" : (": " + error_));
    closeConnection();
    return false;
  }
  if (responseCode(resp) != 220) {
    error_ = "bad greeting: " + resp;
    closeConnection();
    return false;
  }

  if (!sendCommand("EHLO localhost", 250, &ehloResp_)) {
    closeConnection();
    return false;
  }

  if (mode_ == ConnectionMode::StartTlsConnection) {
    if (!sendCommand("STARTTLS", 220)) {
      closeConnection();
      return false;
    }
    if (!sslHandshake()) {
      closeConnection();
      return false;
    }
    // TLS 握手后需重新 EHLO 获取加密通道下的扩展能力
    if (!sendCommand("EHLO localhost", 250, &ehloResp_)) {
      closeConnection();
      return false;
    }
  }

  return true;
}

bool SmtpClient::login(const std::string &username,
                       const std::string &password) {
  error_.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }

  // 内部步骤：错误信息不回显 cmd 内容，避免 base64 凭据进入日志/error_
  auto step = [&](const std::string &wireData, int expected,
                  const std::string &label, std::string *respOut = nullptr) {
    if (!writeRaw(wireData + "\r\n", timeoutMs_)) {
      error_ = label + " send failed: " + error_;
      return false;
    }
    std::string resp;
    if (!readResponse(resp, timeoutMs_)) {
      error_ =
          label + " response failed: " + (error_.empty() ? "timeout" : error_);
      return false;
    }
    int code = responseCode(resp);
    bool match = (code == expected) || (expected == 250 && code == 251);
    if (respOut) {
      *respOut = resp;
    }
    if (!match) {
      error_ = label + " rejected (" + std::to_string(code) + "): " + resp;
      return false;
    }
    return true;
  };

  // 优先 AUTH LOGIN
  std::string loginResp;
  if (!step("AUTH LOGIN", 334, "AUTH LOGIN", &loginResp)) {
    // 若服务器不支持 LOGIN 且声明支持 PLAIN，回退 AUTH PLAIN
    if (ehloResp_.find("PLAIN") != std::string::npos) {
      std::string plainToken;
      plainToken.push_back('\0');
      plainToken += username;
      plainToken.push_back('\0');
      plainToken += password;
      std::string b64 = base64Encode(plainToken);
      std::string plResp;
      // 尝试 SASL 初始响应方式；若返回 334 则补发 token
      if (!step("AUTH PLAIN " + b64, 235, "AUTH PLAIN", &plResp)) {
        if (responseCode(plResp) == 334) {
          return step(b64, 235, "AUTH PLAIN token");
        }
        return false;
      }
      return true;
    }
    return false;
  }

  if (!step(base64Encode(username), 334, "AUTH username")) {
    return false;
  }
  if (!step(base64Encode(password), 235, "AUTH password")) {
    return false;
  }
  return true;
}

bool SmtpClient::sendMail(const std::string &message) {
  error_.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }

  std::vector<std::string> froms, rcpts;
  extractEnvelopeHeaders(message, froms, rcpts);

  if (froms.empty() || !isSafeMailAddress(froms.front())) {
    error_ = "invalid or missing From address in message";
    return false;
  }

  // 去重并过滤收件人
  std::vector<std::string> validRcpts;
  std::set<std::string> seen;
  for (const auto &r : rcpts) {
    if (isSafeMailAddress(r) && seen.insert(r).second) {
      validRcpts.push_back(r);
    }
  }
  if (validRcpts.empty()) {
    error_ = "no valid recipient (To/Cc) address in message";
    return false;
  }

  if (!sendCommand("MAIL FROM:<" + froms.front() + ">", 250)) {
    return false;
  }

  for (const auto &email : validRcpts) {
    if (!sendCommand("RCPT TO:<" + email + ">", 250)) {
      return false;
    }
  }

  if (!sendCommand("DATA", 354)) {
    return false;
  }

  std::string data = dotStuff(normalizeCrlf(message));
  int dataTimeout = timeoutMs_ > 30000 ? timeoutMs_ : 30000;
  if (!writeRaw(data, dataTimeout)) {
    error_ = "send data failed: " + error_;
    return false;
  }

  std::string resp;
  if (!readResponse(resp, dataTimeout)) {
    error_ = "data confirm timeout: " + (error_.empty() ? "timeout" : error_);
    return false;
  }
  if (responseCode(resp) != 250) {
    error_ = "data rejected: " + resp;
    return false;
  }

  return true;
}

bool SmtpClient::sendMail(const EmailMessage &message) {
  return sendMail(message.encode());
}

void SmtpClient::quit() {
  if (sock_.isValid()) {
    // 尽力优雅退出，失败也强制关闭底层资源
    sendCommand("QUIT", 221);
  }
  closeConnection();
}

const std::string &SmtpClient::error() const { return error_; }

bool SmtpClient::sendCommand(const std::string &cmd, int expectedCode,
                             std::string *fullResp) {
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }
  if (!writeRaw(cmd + "\r\n", timeoutMs_)) {
    error_ = "send failed: " + cmd + " (" + error_ + ")";
    return false;
  }
  std::string resp;
  if (!readResponse(resp, timeoutMs_)) {
    error_ = "response timeout or error for " + cmd +
             (error_.empty() ? "" : (": " + error_));
    return false;
  }
  if (fullResp) {
    *fullResp = resp;
  }
  int code = responseCode(resp);
  if (code != expectedCode && !(expectedCode == 250 && code == 251)) {
    error_ = "unexpected response to " + cmd + ": " + resp;
    return false;
  }
  return true;
}

bool SmtpClient::writeRaw(const std::string &data, int timeoutMs) {
  std::string err;
  bool ok = sendAll(sock_.fd(), ssl_, data.data(), data.size(), timeoutMs, err);
  if (!ok) {
    error_ = err;
  }
  return ok;
}

bool SmtpClient::readLine(std::string &line, int timeoutMs) {
  line.clear();
  int timeout = (timeoutMs > 0) ? timeoutMs : timeoutMs_;
  int64_t deadline = maildetail::steadyNowMs() + timeout;

  char buf[4096];
  while (true) {
    size_t pos = recvBuf_.find("\r\n");
    if (pos != std::string::npos) {
      line.assign(recvBuf_, 0, pos);
      recvBuf_.erase(0, pos + 2);
      return true;
    }
    // 单行长度上限保护（防止无限流撑爆内存）
    if (recvBuf_.size() > 256 * 1024) {
      error_ = "SMTP line too long";
      return false;
    }
    int64_t remain = deadline - maildetail::steadyNowMs();
    if (remain <= 0) {
      error_ = "read line timeout";
      return false;
    }
    std::string err;
    int n = recvSome(sock_.fd(), ssl_, buf, sizeof(buf),
                     static_cast<int>(remain), err);
    if (n <= 0) {
      error_ = err.empty() ? "connection closed by peer" : err;
      return false;
    }
    recvBuf_.append(buf, static_cast<size_t>(n));
  }
}

bool SmtpClient::readResponse(std::string &response, int timeoutMs) {
  response.clear();
  std::string line;
  while (readLine(line, timeoutMs)) {
    if (!response.empty()) {
      response.push_back('\n');
    }
    response += line;
    if (responseCode(line) >= 0) {
      // 第 4 个字符为 '-' 表示多行继续；空格或无第 4 字符表示最后一行
      if (line.size() < 4 || line[3] != '-') {
        return true;
      }
    } else {
      // 非标准数字前缀行：直接返回交由上层判错，避免死等
      return true;
    }
  }
  return false;
}

bool SmtpClient::sslHandshake() {
#if defined(YYNET_HAVE_OPENSSL)
  return maildetail::tlsHandshake(sslCtx_, ssl_, sock_.fd(), host_, timeoutMs_,
                                  error_);
#else
  error_ = "SSL not supported (OpenSSL not available)";
  return false;
#endif
}

} // namespace yynet
