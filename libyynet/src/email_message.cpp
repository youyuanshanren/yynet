/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   MIME 邮件消息构建器实现
 * @file    email_message.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 1.2.0
 * @date    2026-12-31
 * **********************************************************************
 * @remarks
 ************************************************************************/
#include "yynet/email_message.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <random>
#include <sstream>

namespace yynet {

namespace {

// 清理头部字段值中的 CR/LF/NUL，防止邮件头注入（RFC 5322）
std::string sanitizeHeaderValue(const std::string &value) {
  std::string out;
  out.reserve(value.size());
  for (char c : value) {
    if (c == '\r' || c == '\n' || c == '\0') {
      if (!out.empty() && out.back() != ' ') {
        out.push_back(' ');
      }
      continue;
    }
    out.push_back(c);
  }
  // 去掉首尾空白
  size_t b = 0, e = out.size();
  while (b < e && out[b] == ' ')
    ++b;
  while (e > b && out[e - 1] == ' ')
    --e;
  return out.substr(b, e - b);
}

// 清理地址中的危险字符（尖括号保留由外层拼接）
std::string sanitizeEmailAddr(const std::string &addr) {
  std::string out = sanitizeHeaderValue(addr);
  std::string clean;
  for (char c : out) {
    if (c != '<' && c != '>' && c != ',') {
      clean.push_back(c);
    }
  }
  return clean;
}

std::string base64Encode(const uint8_t *data, size_t len) {
  static const char tbl[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((len + 2) / 3 * 4);
  for (size_t i = 0; i < len; i += 3) {
    uint32_t val = static_cast<uint32_t>(data[i]) << 16;
    if (i + 1 < len) {
      val |= static_cast<uint32_t>(data[i + 1]) << 8;
    }
    if (i + 2 < len) {
      val |= static_cast<uint32_t>(data[i + 2]);
    }
    out.push_back(tbl[(val >> 18) & 0x3F]);
    out.push_back(tbl[(val >> 12) & 0x3F]);
    out.push_back(i + 1 < len ? tbl[(val >> 6) & 0x3F] : '=');
    out.push_back(i + 2 < len ? tbl[val & 0x3F] : '=');
  }
  return out;
}

// RFC 2047 encoded-word 编码：按 UTF-8 字符边界分片，保证每片 <=75 字符
std::string encodeHeader(const std::string &rawValue) {
  std::string value = sanitizeHeaderValue(rawValue);
  bool allAscii = true;
  for (unsigned char c : value) {
    if (c > 127) {
      allAscii = false;
      break;
    }
  }
  if (allAscii) {
    return value;
  }

  std::string result;
  const size_t kChunkBytes =
      36; // base64 后 48 字符，连同 =?UTF-8?B??= 共 60 < 75
  size_t pos = 0;
  while (pos < value.size()) {
    size_t end = std::min(value.size(), pos + kChunkBytes);
    // 避免在多字节 UTF-8 字符中间截断：end 指向非续字节才安全
    while (end < value.size() && end > pos &&
           (static_cast<unsigned char>(value[end]) & 0xC0) == 0x80) {
      --end;
    }
    if (end == pos) {
      end = std::min(value.size(), pos + kChunkBytes);
    }
    std::string b64 = base64Encode(
        reinterpret_cast<const uint8_t *>(value.data() + pos), end - pos);
    if (!result.empty()) {
      result += " ";
    }
    result += "=?UTF-8?B?" + b64 + "?=";
    pos = end;
  }
  return result;
}

// RFC 2045 Quoted-Printable 编码（76 列软换行、行尾空格编码、CRLF 规范化）
std::string encodeQuotedPrintable(const std::string &text) {
  // 先规范化换行为 CRLF
  std::string norm;
  norm.reserve(text.size() + 16);
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\r') {
      if (i + 1 < text.size() && text[i + 1] == '\n')
        ++i;
      norm += "\r\n";
    } else if (text[i] == '\n') {
      norm += "\r\n";
    } else {
      norm.push_back(text[i]);
    }
  }

  std::string out;
  out.reserve(norm.size() * 2);
  size_t col = 0;
  size_t lineStart = 0;
  auto emitToken = [&](const std::string &tok) {
    if (col + tok.size() > 75) {
      out += "=\r\n";
      col = 0;
    }
    out += tok;
    col += tok.size();
  };

  for (size_t i = 0; i < norm.size(); ++i) {
    if (norm[i] == '\r' && i + 1 < norm.size() && norm[i + 1] == '\n') {
      out += "\r\n";
      col = 0;
      ++i;
      lineStart = i + 1;
      continue;
    }
    unsigned char c = static_cast<unsigned char>(norm[i]);
    bool isLastOfLine = (i + 1 >= norm.size() || norm[i + 1] == '\r');
    (void)lineStart;

    if (c == 32 || c == 9) {
      if (isLastOfLine) {
        char buf[4];
        std::snprintf(buf, sizeof(buf), "=%02X", c);
        emitToken(buf);
      } else {
        emitToken(std::string(1, static_cast<char>(c)));
      }
    } else if (c < 33 || c > 126 || c == '=') {
      char buf[4];
      std::snprintf(buf, sizeof(buf), "=%02X", c);
      emitToken(buf);
    } else {
      emitToken(std::string(1, static_cast<char>(c)));
    }
  }
  return out;
}

// 生成随机不可预测 boundary（使用 random_device，多线程独立实例）
std::string generateBoundary() {
  thread_local std::random_device rd;
  static constexpr char hex[] = "0123456789ABCDEF";
  std::string s = "=_yynet_boundary_";
  for (int i = 0; i < 32; ++i) {
    s.push_back(hex[rd() % 16]);
  }
  return s;
}

std::string formatDateHeader() {
  std::time_t now = std::time(nullptr);
  std::tm tmLocal;
#if defined(_WIN32)
  localtime_s(&tmLocal, &now);
#else
  localtime_r(&now, &tmLocal);
#endif
  char dateBuf[64];
  std::strftime(dateBuf, sizeof(dateBuf), "%a, %d %b %Y %H:%M:%S", &tmLocal);

  // 计算本地时区相对 UTC 的偏移
  std::tm tmUtc;
#if defined(_WIN32)
  gmtime_s(&tmUtc, &now);
#else
  gmtime_r(&now, &tmUtc);
#endif
  time_t localEpoch = mktime(&tmLocal);
  time_t utcAsLocal = mktime(&tmUtc);
  long offsetSec = static_cast<long>(std::difftime(localEpoch, utcAsLocal));
  char sign = offsetSec >= 0 ? '+' : '-';
  long absMin = (offsetSec >= 0 ? offsetSec : -offsetSec) / 60 % (24 * 60);
  char tzBuf[24];
  std::snprintf(tzBuf, sizeof(tzBuf), " %c%02d%02d", sign,
                static_cast<int>(absMin / 60), static_cast<int>(absMin % 60));
  return std::string(dateBuf) + tzBuf;
}

std::string multipartHeader(const std::string &boundary,
                            const std::string &subType) {
  std::ostringstream os;
  os << "Content-Type: multipart/" << subType << "; boundary=\"" << boundary
     << "\"\r\n";
  return os.str();
}

std::string headerLine(const std::string &name, const std::string &value) {
  return name + ": " + value + "\r\n";
}

std::string encodeBase64WithCrlf(const std::vector<uint8_t> &data) {
  std::string b64 = base64Encode(data.data(), data.size());
  std::ostringstream os;
  for (size_t j = 0; j < b64.size(); j += 76) {
    os << b64.substr(j, 76) << "\r\n";
  }
  return os.str();
}

// 清理附件文件名/Content-Type 中的引号与特殊分隔符
std::string sanitizeParam(const std::string &s) {
  std::string v = sanitizeHeaderValue(s);
  std::string out;
  for (char c : v) {
    if (c != '"' && c != ';' && c != '\r' && c != '\n') {
      out.push_back(c);
    }
  }
  return out;
}

} // namespace

void EmailMessage::setSender(const std::string &email,
                             const std::string &name) {
  senderEmail_ = email;
  senderName_ = name;
}

void EmailMessage::addRecipient(const std::string &email,
                                const std::string &name) {
  recipients_.emplace_back(email, name);
}

void EmailMessage::setSubject(const std::string &subject) {
  subject_ = subject;
}

void EmailMessage::setTextBody(const std::string &body) {
  textBody_ = body;
  htmlBody_.clear();
}

void EmailMessage::setHtmlBody(const std::string &body) {
  htmlBody_ = body;
  // 保留 textBody_ 用于 multipart/alternative（若先前设置过 textBody）
}

void EmailMessage::addAttachment(const std::string &filename,
                                 const std::vector<uint8_t> &data,
                                 const std::string &mimeType) {
  EmailAttachment att;
  att.filename = filename;
  att.mimeType = mimeType;
  att.data = data;
  attachments_.push_back(std::move(att));
}

std::string EmailMessage::encode() const {
  std::ostringstream os;

  std::string fromEmail = sanitizeEmailAddr(senderEmail_);
  std::string fromName = sanitizeHeaderValue(senderName_);
  if (fromName.empty()) {
    os << headerLine("From", "<" + fromEmail + ">");
  } else {
    os << headerLine("From", encodeHeader(fromName) + " <" + fromEmail + ">");
  }

  std::string toStr;
  for (auto &r : recipients_) {
    std::string addr = sanitizeEmailAddr(r.first);
    std::string name = sanitizeHeaderValue(r.second);
    std::string item = name.empty() ? "<" + addr + ">"
                                    : (encodeHeader(name) + " <" + addr + ">");
    if (!toStr.empty()) {
      toStr += ", ";
    }
    toStr += item;
  }
  os << headerLine("To", toStr);

  os << headerLine("Subject", encodeHeader(subject_));
  os << headerLine("Date", formatDateHeader());
  thread_local std::mt19937_64 rng(std::random_device{}());
  std::ostringstream mid;
  mid << std::hex << rng() << "@yynet.local";
  os << headerLine("Message-ID", "<" + mid.str() + ">");
  os << headerLine("MIME-Version", "1.0");

  bool hasAttachments = !attachments_.empty();
  bool hasHtml = !htmlBody_.empty();
  bool hasText = !textBody_.empty();

  auto writeBodyPart = [&]() {
    if (hasHtml && !hasText) {
      os << headerLine("Content-Type", "text/html; charset=UTF-8");
      os << headerLine("Content-Transfer-Encoding", "quoted-printable");
      os << "\r\n";
      os << encodeQuotedPrintable(htmlBody_);
    } else if (hasText && !hasHtml) {
      os << headerLine("Content-Type", "text/plain; charset=UTF-8");
      os << headerLine("Content-Transfer-Encoding", "quoted-printable");
      os << "\r\n";
      os << encodeQuotedPrintable(textBody_);
    } else if (hasText && hasHtml) {
      std::string bnd = generateBoundary();
      os << multipartHeader(bnd, "alternative");
      os << "\r\n";
      os << "--" << bnd << "\r\n";
      os << headerLine("Content-Type", "text/plain; charset=UTF-8");
      os << headerLine("Content-Transfer-Encoding", "quoted-printable");
      os << "\r\n";
      os << encodeQuotedPrintable(textBody_) << "\r\n";
      os << "--" << bnd << "\r\n";
      os << headerLine("Content-Type", "text/html; charset=UTF-8");
      os << headerLine("Content-Transfer-Encoding", "quoted-printable");
      os << "\r\n";
      os << encodeQuotedPrintable(htmlBody_) << "\r\n";
      os << "--" << bnd << "--\r\n";
    } else {
      os << headerLine("Content-Type", "text/plain; charset=UTF-8");
      os << headerLine("Content-Transfer-Encoding", "quoted-printable");
      os << "\r\n";
    }
  };

  if (!hasAttachments) {
    writeBodyPart();
  } else {
    std::string mixedBnd = generateBoundary();
    os << multipartHeader(mixedBnd, "mixed");
    os << "\r\n";

    // 正文子部分（multipart/alternative 不能直接嵌套在 mixed 下作为唯一头而不带
    // Content-Type， 使用封装好的带 Content-Type 头子部分）
    if (hasText && hasHtml) {
      std::string altBnd = generateBoundary();
      os << "--" << mixedBnd << "\r\n";
      os << multipartHeader(altBnd, "alternative");
      os << "\r\n";
      os << "--" << altBnd << "\r\n";
      os << headerLine("Content-Type", "text/plain; charset=UTF-8");
      os << headerLine("Content-Transfer-Encoding", "quoted-printable");
      os << "\r\n";
      os << encodeQuotedPrintable(textBody_) << "\r\n";
      os << "--" << altBnd << "\r\n";
      os << headerLine("Content-Type", "text/html; charset=UTF-8");
      os << headerLine("Content-Transfer-Encoding", "quoted-printable");
      os << "\r\n";
      os << encodeQuotedPrintable(htmlBody_) << "\r\n";
      os << "--" << altBnd << "--\r\n";
    } else {
      os << "--" << mixedBnd << "\r\n";
      writeBodyPart();
      if (hasHtml || hasText) {
        os << "\r\n";
      }
    }

    for (auto &att : attachments_) {
      std::string fname = sanitizeParam(att.filename);
      std::string mtype = sanitizeParam(att.mimeType);
      if (fname.empty())
        fname = "attachment.bin";
      if (mtype.empty())
        mtype = "application/octet-stream";
      os << "--" << mixedBnd << "\r\n";
      os << headerLine("Content-Type", mtype + "; name=\"" + fname + "\"");
      os << headerLine("Content-Transfer-Encoding", "base64");
      os << headerLine("Content-Disposition",
                       "attachment; filename=\"" + fname + "\"");
      os << "\r\n";
      os << encodeBase64WithCrlf(att.data);
    }

    os << "--" << mixedBnd << "--\r\n";
  }

  return os.str();
}

} // namespace yynet
