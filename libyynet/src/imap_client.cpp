/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   IMAP 客户端实现（RFC 3501）
 * @file    imap_client.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 1.2.0
 * @date    2026-12-31
 * **********************************************************************
 * @remarks
 ************************************************************************/
#include "yynet/imap_client.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#if defined(__linux__)
// 不引入 <iconv.h>，避免第三方 include 路径（如 conda）将其绑定到 libiconv_*
// 符号。 glibc 内置 iconv ABI（iconv_t 即 void*），链接 libc 即可，无需额外
// -liconv。
extern "C" {
void *iconv_open(const char *tocode, const char *fromcode);
size_t iconv(void *cd, char **inbuf, size_t *inbytesleft, char **outbuf,
             size_t *outbytesleft);
int iconv_close(void *cd);
}
using yynet_iconv_t = void *;
#endif

#include "mail_net_util.h"

namespace yynet {

namespace {

using maildetail::recvSome;
using maildetail::sendAll;

// IMAP quoted-string 转义：过滤 CR/LF 防命令注入，转义反斜杠和双引号
std::string quoteImap(const std::string &s) {
  std::string out = "\"";
  out.reserve(s.size() + 2);
  for (char c : s) {
    if (c == '\r' || c == '\n' || c == '\0') {
      continue;
    }
    if (c == '"' || c == '\\') {
      out.push_back('\\');
    }
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}

bool startsWith(const std::string &s, const std::string &prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool isTaggedLine(const std::string &line, const std::string &tag) {
  return line.size() > tag.size() && startsWith(line, tag) &&
         line[tag.size()] == ' ';
}

bool parseTaggedOkLine(const std::string &line, const std::string &tag) {
  if (!isTaggedLine(line, tag)) {
    return false;
  }
  std::string rest = line.substr(tag.size() + 1);
  if (rest.size() < 2) {
    return false;
  }
  return std::toupper(static_cast<unsigned char>(rest[0])) == 'O' &&
         std::toupper(static_cast<unsigned char>(rest[1])) == 'K' &&
         (rest.size() == 2 || rest[2] == ' ');
}

// 若行末存在 {size} literal 标记则返回字节数，否则返回 -1
int64_t lineLiteralSize(const std::string &line) {
  if (line.empty() || line.back() != '}') {
    return -1;
  }
  size_t lb = line.rfind('{');
  if (lb == std::string::npos || lb + 1 >= line.size() - 1) {
    return -1;
  }
  std::string numStr = line.substr(lb + 1, line.size() - lb - 2);
  for (char c : numStr) {
    if (!std::isdigit(static_cast<unsigned char>(c))) {
      return -1;
    }
  }
  // 限制单个 literal 最大 64MB，防止异常长度导致内存耗尽
  long long n = std::atoll(numStr.c_str());
  if (n < 0 || n > 64LL * 1024 * 1024) {
    return -1;
  }
  return static_cast<int64_t>(n);
}

// 简化 S-expression 解析器，用于解析 FETCH ( ... ENVELOPE (...) ... )
struct Sexp {
  bool isList = false;
  std::string atom;
  std::vector<Sexp> children;
};

class SexpParser {
public:
  explicit SexpParser(const std::string &s) : s_(s), pos_(0) {}

  bool parse(Sexp &out) {
    skipSpace();
    if (pos_ >= s_.size()) {
      return false;
    }
    if (s_[pos_] == '(') {
      ++pos_;
      out.isList = true;
      while (true) {
        skipSpace();
        if (pos_ >= s_.size()) {
          return false;
        }
        if (s_[pos_] == ')') {
          ++pos_;
          return true;
        }
        Sexp child;
        if (!parse(child)) {
          return false;
        }
        out.children.push_back(std::move(child));
      }
    }
    if (s_[pos_] == '"') {
      ++pos_;
      out.isList = false;
      while (pos_ < s_.size()) {
        char c = s_[pos_++];
        if (c == '\\' && pos_ < s_.size()) {
          out.atom.push_back(s_[pos_++]);
          continue;
        }
        if (c == '"') {
          return true;
        }
        out.atom.push_back(c);
      }
      return false;
    }
    // literal: {n}\r\n<n 字节>
    if (s_[pos_] == '{') {
      size_t close = s_.find('}', pos_ + 1);
      if (close == std::string::npos)
        return false;
      long n = std::strtol(s_.substr(pos_ + 1, close - pos_ - 1).c_str(),
                           nullptr, 10);
      size_t dataStart = close + 1;
      if (dataStart < s_.size() && s_[dataStart] == '\r')
        ++dataStart;
      if (dataStart < s_.size() && s_[dataStart] == '\n')
        ++dataStart;
      if (n < 0 || dataStart + static_cast<size_t>(n) > s_.size())
        return false;
      out.isList = false;
      out.atom.assign(s_.data() + dataStart, static_cast<size_t>(n));
      pos_ = dataStart + static_cast<size_t>(n);
      return true;
    }
    // atom（NIL 或裸 token）
    size_t start = pos_;
    while (pos_ < s_.size() && s_[pos_] != '(' && s_[pos_] != ')' &&
           s_[pos_] != '"' &&
           !std::isspace(static_cast<unsigned char>(s_[pos_]))) {
      ++pos_;
    }
    if (start == pos_) {
      return false;
    }
    out.isList = false;
    out.atom = s_.substr(start, pos_ - start);
    return true;
  }

private:
  void skipSpace() {
    while (pos_ < s_.size() &&
           std::isspace(static_cast<unsigned char>(s_[pos_]))) {
      ++pos_;
    }
  }

  const std::string &s_;
  size_t pos_;
};

// 解析 ENVELOPE 的 address-list，格式化为 "name <local@domain>" 或
// "local@domain"
std::string formatAddressList(const Sexp &list) {
  if (!list.isList || list.children.empty()) {
    return "";
  }
  std::string result;
  for (const Sexp &addr : list.children) {
    if (!addr.isList || addr.children.size() < 4) {
      continue;
    }
    const Sexp &nameNode = addr.children[0];
    const Sexp &mboxNode = addr.children[2];
    const Sexp &hostNode = addr.children[3];
    std::string name = (nameNode.atom == "NIL") ? "" : nameNode.atom;
    std::string mbox = (mboxNode.atom == "NIL") ? "" : mboxNode.atom;
    std::string host = (hostNode.atom == "NIL") ? "" : hostNode.atom;
    std::string full = mbox;
    if (!host.empty()) {
      full += "@" + host;
    }
    std::string formatted = name.empty() ? full : (name + " <" + full + ">");
    if (!formatted.empty()) {
      if (!result.empty()) {
        result += ", ";
      }
      result += formatted;
    }
  }
  return result;
}

std::string sexpAtomStr(const Sexp &node) {
  return (node.atom == "NIL") ? "" : node.atom;
}

// ---- RFC 2047 encoded-word 解码（用于邮件摘要主题/发件人友好显示） ----

int base64Val(char c) {
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  if (c == '+')
    return 62;
  if (c == '/')
    return 63;
  return -1;
}

std::string base64Decode(const std::string &in) {
  std::string out;
  out.reserve((in.size() / 4) * 3);
  uint32_t val = 0;
  int bits = 0; // 用无符号 uint32_t 累积低位，避免有符号左移 UB
  for (char c : in) {
    if (c == '=')
      break;
    int v = base64Val(c);
    if (v < 0)
      continue;
    val = (val << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((val >> bits) & 0xFFu));
    }
  }
  return out;
}

int hexVal(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

std::string decodeEncodedWords(const std::string &in) {
  std::string out;
  size_t pos = 0;
  while (pos < in.size()) {
    size_t start = in.find("=?", pos);
    if (start == std::string::npos) {
      out += in.substr(pos);
      break;
    }
    if (start > pos) {
      out += in.substr(pos, start - pos);
    }
    size_t q1 = in.find('?', start + 2);
    size_t q2 =
        (q1 == std::string::npos) ? std::string::npos : in.find('?', q1 + 1);
    size_t end =
        (q2 == std::string::npos) ? std::string::npos : in.find("?=", q2 + 1);
    if (end == std::string::npos) {
      out += in.substr(start);
      break;
    }
    char enc =
        static_cast<char>(std::toupper(static_cast<unsigned char>(in[q1 + 1])));
    std::string payload = in.substr(q2 + 1, end - q2 - 1);
    std::string charset = in.substr(start + 2, q1 - start - 2);
    std::string lowerCs = charset;
    for (char &c : lowerCs)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string decoded;
    if (enc == 'B') {
      decoded = base64Decode(payload);
    } else if (enc == 'Q') {
      for (size_t i = 0; i < payload.size(); ++i) {
        if (payload[i] == '_') {
          decoded.push_back(' ');
        } else if (payload[i] == '=' && i + 2 < payload.size() &&
                   hexVal(payload[i + 1]) >= 0 && hexVal(payload[i + 2]) >= 0) {
          decoded.push_back(static_cast<char>(hexVal(payload[i + 1]) * 16 +
                                              hexVal(payload[i + 2])));
          i += 2;
        } else {
          decoded.push_back(payload[i]);
        }
      }
    } else {
      out += in.substr(start, end + 2 - start);
      pos = end + 2;
      continue;
    }
#if defined(__linux__)
    if (lowerCs != "utf-8" && lowerCs != "utf8" && lowerCs != "us-ascii" &&
        lowerCs != "ascii" && !decoded.empty()) {
      std::string toCs = "UTF-8";
      yynet_iconv_t cd = iconv_open(toCs.c_str(), charset.c_str());
      if (cd != reinterpret_cast<yynet_iconv_t>(-1)) {
        size_t inLeft = decoded.size();
        size_t outCap = decoded.size() * 4 + 16;
        std::string conv(outCap, '\0');
        char *inBuf = const_cast<char *>(decoded.data());
        char *outBuf = conv.data();
        size_t outLeft = outCap;
        size_t rc = iconv(cd, &inBuf, &inLeft, &outBuf, &outLeft);
        iconv_close(cd);
        if (rc != static_cast<size_t>(-1) && inLeft == 0) {
          conv.resize(outCap - outLeft);
          decoded = conv;
        }
      }
    }
#else
    (void)charset;
#endif
    out += decoded;
    pos = end + 2;
    // 相邻 encoded-word 之间的空白按 RFC 2047 丢弃
    if (pos < in.size() && in.compare(pos, 2, " =") == 0) {
      pos += 1;
    }
  }
  return out;
}

} // namespace

ImapClient::ImapClient(const std::string &host, uint16_t port, bool useSsl)
    : host_(host), port_(port), useSsl_(useSsl) {}

ImapClient::~ImapClient() { closeConnection(); }

void ImapClient::closeConnection() {
#if defined(YYNET_HAVE_OPENSSL)
  if (ssl_) {
    SSL_shutdown(static_cast<SSL *>(ssl_));
  }
  maildetail::freeSsl(ssl_, sslCtx_);
#endif
  sock_.close();
  recvBuf_.clear();
  selectedMailbox_.clear();
}

bool ImapClient::connect(int timeoutMs) {
  closeConnection();
  error_.clear();
  timeoutMs_ = (timeoutMs > 0) ? timeoutMs : 10000;

  if (!maildetail::connectTcp(host_, port_, timeoutMs_, sock_, error_)) {
    closeConnection();
    return false;
  }

  if (useSsl_) {
#if defined(YYNET_HAVE_OPENSSL)
    if (!maildetail::tlsHandshake(sslCtx_, ssl_, sock_.fd(), host_, timeoutMs_,
                                  error_)) {
      closeConnection();
      return false;
    }
#else
    error_ = "SSL not supported (OpenSSL not available)";
    closeConnection();
    return false;
#endif
  }

  // 读取服务器问候：* OK ... 或 * PREAUTH ...
  std::string line;
  if (!readLine(line, timeoutMs_)) {
    error_ = "no server greeting" + (error_.empty() ? "" : (": " + error_));
    closeConnection();
    return false;
  }
  bool okGreeting = startsWith(line, "* OK") || startsWith(line, "* PREAUTH");
  if (!okGreeting) {
    error_ = "bad greeting: " + line;
    closeConnection();
    return false;
  }
  return true;
}

bool ImapClient::login(const std::string &username,
                       const std::string &password) {
  error_.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }
  std::string tag = "a" + std::to_string(nextTag_++);
  // displayCmd 不回显用户名和密码，防止凭据写入 error_ 或日志
  return sendCommand(tag,
                     "LOGIN " + quoteImap(username) + " " + quoteImap(password),
                     "LOGIN <credentials>");
}

bool ImapClient::selectMailbox(const std::string &mailbox) {
  error_.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }
  std::string tag = "a" + std::to_string(nextTag_++);
  if (!sendCommand(tag, "SELECT " + quoteImap(mailbox))) {
    return false;
  }
  selectedMailbox_ = mailbox;
  return true;
}

std::vector<uint32_t> ImapClient::searchAll() {
  error_.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return {};
  }
  std::string tag = "a" + std::to_string(nextTag_++);
  std::string resp;
  if (!sendCommandEx(tag, "SEARCH ALL", resp)) {
    return {};
  }
  return parseSearchResponse(resp);
}

std::vector<uint32_t> ImapClient::searchBySubject(const std::string &keyword) {
  error_.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return {};
  }
  std::string tag = "a" + std::to_string(nextTag_++);
  std::string resp;
  if (!sendCommandEx(tag, "SEARCH SUBJECT " + quoteImap(keyword), resp)) {
    return {};
  }
  return parseSearchResponse(resp);
}

std::vector<uint32_t> ImapClient::searchByFrom(const std::string &keyword) {
  error_.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return {};
  }
  std::string tag = "a" + std::to_string(nextTag_++);
  std::string resp;
  if (!sendCommandEx(tag, "SEARCH FROM " + quoteImap(keyword), resp)) {
    return {};
  }
  return parseSearchResponse(resp);
}

bool ImapClient::fetchSummaries(const std::vector<uint32_t> &seqNums,
                                std::vector<EmailSummary> &out) {
  error_.clear();
  out.clear();

  if (seqNums.empty()) {
    return true;
  }
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }

  // 分批发送，避免 seqNums 很大时命令行过长（每批最多 200 个）
  const size_t kBatch = 200;
  for (size_t base = 0; base < seqNums.size(); base += kBatch) {
    std::string seqStr;
    size_t end =
        (base + kBatch < seqNums.size()) ? base + kBatch : seqNums.size();
    for (size_t i = base; i < end; ++i) {
      if (!seqStr.empty()) {
        seqStr += ",";
      }
      seqStr += std::to_string(seqNums[i]);
    }

    std::string tag = "a" + std::to_string(nextTag_++);
    std::string cmd =
        "FETCH " + seqStr + " (UID FLAGS INTERNALDATE RFC822.SIZE ENVELOPE)";
    std::string resp;
    if (!sendCommandEx(tag, cmd, resp)) {
      return false;
    }

    // 在原始响应字节流中切出每个 "* <seq> FETCH (...)" 完整块：
    // 从 FETCH 后第一个 '(' 开始配对括号，跳过 quoted-string 与 {n}
    // literal，避免折行/literal 干扰。
    std::vector<std::string> blocks;
    size_t scan = 0;
    while (scan < resp.size()) {
      size_t star = resp.find("* ", scan);
      if (star == std::string::npos)
        break;
      // 确认在行首（或 resp 开头）
      if (star != 0 && resp[star - 1] != '\n') {
        scan = star + 2;
        continue;
      }
      size_t fetchKw = resp.find(" FETCH", star + 2);
      if (fetchKw == std::string::npos) {
        // 跳到下一行
        size_t nl = resp.find('\n', star);
        if (nl == std::string::npos)
          break;
        scan = nl + 1;
        continue;
      }
      size_t lineNl = resp.find('\n', star);
      if (lineNl != std::string::npos && fetchKw > lineNl) {
        // " FETCH" 不在当前行，跳过该行
        scan = lineNl + 1;
        continue;
      }
      size_t lp = resp.find('(', fetchKw + 6);
      if (lp == std::string::npos)
        break;
      size_t p = lp;
      int d = 0;
      bool blockDone = false;
      while (p < resp.size()) {
        char c = resp[p];
        if (c == '"') {
          ++p;
          while (p < resp.size()) {
            if (resp[p] == '\\' && p + 1 < resp.size()) {
              p += 2;
              continue;
            }
            if (resp[p] == '"') {
              ++p;
              break;
            }
            ++p;
          }
          continue;
        }
        if (c == '{') {
          size_t cb = resp.find('}', p + 1);
          if (cb == std::string::npos)
            break;
          long litN = std::strtol(resp.c_str() + p + 1, nullptr, 10);
          if (litN < 0)
            break;
          size_t after = cb + 1;
          if (after < resp.size() && resp[after] == '\r')
            ++after;
          if (after < resp.size() && resp[after] == '\n')
            ++after;
          p = after + static_cast<size_t>(litN);
          continue;
        }
        if (c == '(')
          ++d;
        else if (c == ')') {
          --d;
          if (d == 0) {
            ++p;
            blockDone = true;
            break;
          }
        }
        ++p;
      }
      if (blockDone) {
        blocks.push_back(resp.substr(star, p - star));
        scan = p;
      } else {
        break;
      }
    }

    for (const auto &blk : blocks) {
      EmailSummary sum;
      if (parseFetchSummary(blk, sum) && sum.seqNum > 0) {
        out.push_back(sum);
      }
    }
  }

  return true;
}

bool ImapClient::fetchMail(uint32_t seqNum, std::string &out) {
  error_.clear();
  out.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }

  std::string tag = "a" + std::to_string(nextTag_++);
  std::string cmd = "FETCH " + std::to_string(seqNum) + " (RFC822)";
  std::string resp;
  std::vector<std::string> literals;
  if (!sendCommandEx(tag, cmd, resp, &literals)) {
    return false;
  }

  // 服务器对每个 FETCH RFC822 返回一个 literal（正文原文字节，可含任意 CRLF
  // 与伪造行）
  size_t bestIdx = 0;
  for (size_t i = 1; i < literals.size(); ++i) {
    if (literals[i].size() > literals[bestIdx].size()) {
      bestIdx = i;
    }
  }
  if (!literals.empty()) {
    out = literals[bestIdx];
    return true;
  }

  error_ = "fetch response contained no literal body";
  return false;
}

bool ImapClient::getMailboxStatus(uint32_t &total, uint32_t &recent) {
  error_.clear();
  total = 0;
  recent = 0;
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }

  std::string mailbox = selectedMailbox_.empty() ? "INBOX" : selectedMailbox_;
  std::string tag = "a" + std::to_string(nextTag_++);
  std::string resp;
  if (!sendCommandEx(tag, "STATUS " + quoteImap(mailbox) + " (MESSAGES RECENT)",
                     resp)) {
    return false;
  }

  // 在 * STATUS 行里解析 MESSAGES / RECENT 对应数值
  size_t pos = 0;
  while (pos < resp.size()) {
    size_t eol = resp.find('\n', pos);
    std::string line = (eol == std::string::npos) ? resp.substr(pos)
                                                  : resp.substr(pos, eol - pos);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (startsWith(line, "* STATUS")) {
      size_t mPos = line.find("MESSAGES");
      if (mPos != std::string::npos) {
        total = static_cast<uint32_t>(
            std::strtoul(line.c_str() + mPos + 8, nullptr, 10));
      }
      size_t rPos = line.find("RECENT");
      if (rPos != std::string::npos) {
        recent = static_cast<uint32_t>(
            std::strtoul(line.c_str() + rPos + 6, nullptr, 10));
      }
      return true;
    }
    if (eol == std::string::npos)
      break;
    pos = eol + 1;
  }

  error_ = "no STATUS line in response";
  return false;
}

void ImapClient::logout() {
  if (sock_.isValid()) {
    std::string tag = "a" + std::to_string(nextTag_++);
    sendCommand(tag, "LOGOUT");
  }
  closeConnection();
}

const std::string &ImapClient::error() const { return error_; }

bool ImapClient::sendCommand(const std::string &tag, const std::string &cmd,
                             const std::string &displayCmd) {
  std::string resp;
  if (!sendCommandEx(tag, cmd, resp)) {
    if (!displayCmd.empty()) {
      // 敏感命令（如 LOGIN）：擦除 error_ 中任何回显的完整命令或密码片段
      size_t pos = 0;
      while ((pos = error_.find(cmd, pos)) != std::string::npos) {
        error_.replace(pos, cmd.size(), displayCmd);
        pos += displayCmd.size();
      }
      error_ = displayCmd + " failed: " + error_;
    }
    return false;
  }
  return true;
}

bool ImapClient::sendCommandEx(const std::string &tag, const std::string &cmd,
                               std::string &resp,
                               std::vector<std::string> *literals) {
  resp.clear();
  if (!sock_.isValid()) {
    error_ = "not connected";
    return false;
  }

  std::string fullCmd = tag + " " + cmd + "\r\n";
  if (!writeRaw(fullCmd, timeoutMs_)) {
    error_ = "send failed (" + error_ + ")";
    return false;
  }

  std::vector<std::string> localLits;
  if (!readTaggedResponse(tag, resp, literals ? literals : &localLits)) {
    // readTaggedResponse 已填 error_
    return false;
  }

  if (std::getenv("YYNET_MAIL_DEBUG")) {
    std::fprintf(stderr, "[yynet-imap] tag=%s resp size=%zu:\n%s\n",
                 tag.c_str(), resp.size(), resp.c_str());
  }
  if (!isTaggedOk(tag, resp)) {
    // 提取最后一个非空行（tagged 行）作为原因，避免把整封邮件内容塞进 error_
    std::string lastLine;
    size_t pos = 0;
    while (pos < resp.size()) {
      size_t nl = resp.find('\n', pos);
      std::string ln = (nl == std::string::npos) ? resp.substr(pos)
                                                 : resp.substr(pos, nl - pos);
      if (!ln.empty())
        lastLine = ln;
      if (nl == std::string::npos)
        break;
      pos = nl + 1;
    }
    error_ = "command failed: " + lastLine;
    return false;
  }
  return true;
}

bool ImapClient::writeRaw(const std::string &data, int timeoutMs) {
  std::string err;
  bool ok = sendAll(sock_.fd(), ssl_, data.data(), data.size(), timeoutMs, err);
  if (!ok) {
    error_ = err;
  }
  return ok;
}

bool ImapClient::readLine(std::string &line, int timeoutMs) {
  line.clear();
  int timeout = (timeoutMs > 0) ? timeoutMs : timeoutMs_;
  int64_t deadline = maildetail::steadyNowMs() + timeout;

  char buf[8192];
  while (true) {
    size_t pos = recvBuf_.find("\r\n");
    if (pos != std::string::npos) {
      line.assign(recvBuf_, 0, pos);
      recvBuf_.erase(0, pos + 2);
      return true;
    }
    // 非 literal 行长度保护（避免畸形服务器撑爆内存）
    if (recvBuf_.size() > 4 * 1024 * 1024) {
      error_ = "IMAP line exceeds 4MB limit";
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

bool ImapClient::readExact(size_t n, std::string &data, int timeoutMs) {
  data.clear();
  int timeout = (timeoutMs > 0) ? timeoutMs : timeoutMs_;
  int64_t deadline = maildetail::steadyNowMs() + timeout;

  char buf[16384];
  while (recvBuf_.size() < n) {
    int64_t remain = deadline - maildetail::steadyNowMs();
    if (remain <= 0) {
      error_ = "read literal timeout";
      return false;
    }
    std::string err;
    int got = recvSome(sock_.fd(), ssl_, buf, sizeof(buf),
                       static_cast<int>(remain), err);
    if (got <= 0) {
      error_ = err.empty() ? "connection closed during literal" : err;
      return false;
    }
    recvBuf_.append(buf, static_cast<size_t>(got));
  }
  data.assign(recvBuf_, 0, n);
  recvBuf_.erase(0, n);
  return true;
}

bool ImapClient::readTaggedResponse(const std::string &tag,
                                    std::string &response,
                                    std::vector<std::string> *literals) {
  response.clear();
  std::string line;
  while (readLine(line, timeoutMs_)) {
    response += line;
    response += "\r\n";
    if (isTaggedLine(line, tag)) {
      return true;
    }

    int64_t litSize = lineLiteralSize(line);
    if (litSize >= 0) {
      std::string lit;
      if (!readExact(static_cast<size_t>(litSize), lit, timeoutMs_)) {
        return false;
      }
      // 原样嵌入 literal 字节，并补回被 readLine 吃掉的结束
      // CRLF，完整还原协议字节流
      response += lit;
      response += "\r\n";
      if (literals) {
        literals->push_back(std::move(lit));
      }
    }
  }
  return false;
}

bool ImapClient::isTaggedOk(const std::string &tag,
                            const std::string &response) {
  bool ok = false;
  bool found = false;
  size_t pos = 0;
  while (pos <= response.size()) {
    size_t eol = response.find('\n', pos);
    std::string line = (eol == std::string::npos)
                           ? response.substr(pos)
                           : response.substr(pos, eol - pos);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (isTaggedLine(line, tag)) {
      found = true;
      ok = parseTaggedOkLine(line, tag);
    }
    if (eol == std::string::npos)
      break;
    pos = eol + 1;
  }
  return found && ok;
}

std::vector<uint32_t> ImapClient::parseSearchResponse(const std::string &resp) {
  std::vector<uint32_t> result;
  size_t pos = 0;
  while (pos <= resp.size()) {
    size_t eol = resp.find('\n', pos);
    std::string line = (eol == std::string::npos) ? resp.substr(pos)
                                                  : resp.substr(pos, eol - pos);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (startsWith(line, "* SEARCH")) {
      std::istringstream ls(line.substr(8));
      std::string tok;
      while (ls >> tok) {
        bool allDigit = !tok.empty();
        for (char c : tok) {
          if (!std::isdigit(static_cast<unsigned char>(c))) {
            allDigit = false;
            break;
          }
        }
        if (allDigit) {
          result.push_back(
              static_cast<uint32_t>(std::strtoul(tok.c_str(), nullptr, 10)));
        }
      }
    }
    if (eol == std::string::npos)
      break;
    pos = eol + 1;
  }
  return result;
}

bool ImapClient::parseFetchSummary(const std::string &fetchBlock,
                                   EmailSummary &sum) {
  // 提取 "* <seq> FETCH" 中的序号
  if (!startsWith(fetchBlock, "* ")) {
    return false;
  }
  const char *p = fetchBlock.c_str() + 2;
  char *endp = nullptr;
  unsigned long seq = std::strtoul(p, &endp, 10);
  if (endp == p || seq == 0) {
    return false;
  }
  sum.seqNum = static_cast<uint32_t>(seq);

  size_t lp =
      fetchBlock.find('(', static_cast<size_t>(endp - fetchBlock.c_str()));
  if (lp == std::string::npos) {
    return false;
  }
  Sexp root;
  std::string expr =
      fetchBlock.substr(lp); // 局部变量保证 SexpParser 引用生命周期
  SexpParser parser(expr);
  if (!parser.parse(root) || !root.isList) {
    return false;
  }

  const Sexp *env = nullptr;
  for (size_t i = 0; i + 1 < root.children.size(); ++i) {
    const Sexp &key = root.children[i];
    const Sexp &val = root.children[i + 1];
    if (key.atom == "RFC822.SIZE") {
      sum.size =
          static_cast<uint32_t>(std::strtoul(val.atom.c_str(), nullptr, 10));
    } else if (key.atom == "UID") {
      sum.uid =
          static_cast<uint32_t>(std::strtoul(val.atom.c_str(), nullptr, 10));
    } else if (key.atom == "ENVELOPE" && val.isList) {
      env = &val;
    }
  }

  if (env && env->children.size() >= 6) {
    sum.date = sexpAtomStr(env->children[0]);
    sum.subject = decodeEncodedWords(sexpAtomStr(env->children[1]));
    sum.from = decodeEncodedWords(formatAddressList(env->children[2]));
    sum.to = decodeEncodedWords(formatAddressList(env->children[5]));
  }
  return true;
}

} // namespace yynet
