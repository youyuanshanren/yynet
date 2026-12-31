/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   工具：base64 / SHA1
 * @file    websocket.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          说明：Sec-WebSocket-Accept 计算使用文件内自带的独立 SHA-1 +
 *          base64 实现，不依赖 OpenSSL（有无 YYNET_HAVE_OPENSSL 均可编译）。
 *          不支持 wss://（无 TLS 层）与 permessage-deflate 等扩展。
 ************************************************************************/

#include "yynet/websocket.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yynet {

// ---- 工具：base64 / SHA1 ----
namespace {

static const char kBase64Chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// RFC 6455 §1.3 固定 GUID
const std::string kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

// 握手阶段 HTTP 头缓冲上限（防止客户端未发完整头时内存 DoS）
constexpr size_t kMaxHandshakeSize = 16 * 1024;
// 握手超时（毫秒）
constexpr int64_t kHandshakeTimeoutMs = 10000;
// 控制帧（Ping/Pong/Close）payload 上限（RFC 6455 §5.5）
constexpr size_t kMaxControlPayload = 125;

std::string base64Encode(const std::string &in) {
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  for (size_t i = 0; i < in.size(); i += 3) {
    uint32_t n = (static_cast<uint8_t>(in[i]) << 16);
    if (i + 1 < in.size()) {
      n |= (static_cast<uint8_t>(in[i + 1]) << 8);
    }
    if (i + 2 < in.size()) {
      n |= static_cast<uint8_t>(in[i + 2]);
    }

    out += kBase64Chars[(n >> 18) & 0x3F];
    out += kBase64Chars[(n >> 12) & 0x3F];
    out += (i + 1 < in.size()) ? kBase64Chars[(n >> 6) & 0x3F] : '=';
    out += (i + 2 < in.size()) ? kBase64Chars[n & 0x3F] : '=';
  }
  return out;
}

// 简易 SHA-1（20 字节）
std::array<uint8_t, 20> sha1(const std::string &input) {
  uint32_t h0 = 0x67452301;
  uint32_t h1 = 0xEFCDAB89;
  uint32_t h2 = 0x98BADCFE;
  uint32_t h3 = 0x10325476;
  uint32_t h4 = 0xC3D2E1F0;

  auto leftRotate = [](uint32_t v, int n) {
    return (v << n) | (v >> (32 - n));
  };

  size_t origLen = input.size();

  // 构造消息块：input + 0x80 + 补零 + 8 字节原始 bit 长度
  std::vector<uint8_t> msg(input.begin(), input.end());
  msg.push_back(0x80);
  while ((msg.size() + 8) % 64 != 0) {
    msg.push_back(0);
  }

  uint64_t bitLen = static_cast<uint64_t>(origLen) * 8;
  for (int i = 7; i >= 0; --i) {
    msg.push_back(static_cast<uint8_t>(bitLen >> (i * 8)));
  }

  for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      size_t j = chunk + i * 4;
      w[i] = (static_cast<uint32_t>(msg[j]) << 24) |
             (static_cast<uint32_t>(msg[j + 1]) << 16) |
             (static_cast<uint32_t>(msg[j + 2]) << 8) |
             (static_cast<uint32_t>(msg[j + 3]));
    }
    for (int i = 16; i < 80; ++i) {
      w[i] = leftRotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
    for (int i = 0; i < 80; ++i) {
      uint32_t f, k;
      if (i < 20) {
        f = (b & c) | ((~b) & d);
        k = 0x5A827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDC;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6;
      }

      uint32_t temp = leftRotate(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = leftRotate(b, 30);
      b = a;
      a = temp;
    }
    h0 += a;
    h1 += b;
    h2 += c;
    h3 += d;
    h4 += e;
  }

  std::array<uint8_t, 20> out;
  uint32_t hh[5] = {h0, h1, h2, h3, h4};
  for (int i = 0; i < 5; ++i) {
    out[i * 4 + 0] = (hh[i] >> 24) & 0xFF;
    out[i * 4 + 1] = (hh[i] >> 16) & 0xFF;
    out[i * 4 + 2] = (hh[i] >> 8) & 0xFF;
    out[i * 4 + 3] = (hh[i]) & 0xFF;
  }
  return out;
}

// Sec-WebSocket-Accept = base64( sha1(key + GUID) )
std::string computeAccept(const std::string &key) {
  auto digest = sha1(key + kWsGuid);
  return base64Encode(std::string(digest.begin(), digest.end()));
}

std::string generateKey16() {
  static thread_local std::mt19937 rng(std::random_device{}());
  static std::uniform_int_distribution<int> dist(0, 255);
  std::string out(16, '\0');
  for (auto &c : out) {
    c = static_cast<char>(dist(rng));
  }
  return out;
}

std::string generateSecWebSocketKey() { return base64Encode(generateKey16()); }

// ---- 帧结构辅助 ----
uint8_t makeMaskByte() {
  static thread_local std::mt19937 rng(std::random_device{}());
  static std::uniform_int_distribution<int> dist(0, 255);
  return static_cast<uint8_t>(dist(rng));
}

// ---- HTTP 头辅助（大小写不敏感） ----
std::string toLowerCopy(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s;
}

std::string trimCopy(const std::string &s) {
  size_t b = 0;
  size_t e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\t')) {
    ++b;
  }
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) {
    --e;
  }
  return s.substr(b, e - b);
}

// 解析出的 HTTP 头：请求/状态行 + 小写化头名到头值的映射
struct HttpHead {
  std::string requestLine;
  std::unordered_map<std::string, std::string> headers;
};

// 解析 HTTP 头块（不含结尾空行），头名统一小写；失败返回 false
bool parseHttpHead(const std::string &head, HttpHead &out) {
  size_t start = 0;
  bool first = true;
  while (start < head.size()) {
    size_t eol = head.find("\r\n", start);
    size_t lineEnd = (eol == std::string::npos) ? head.size() : eol;
    std::string line = head.substr(start, lineEnd - start);
    start = (eol == std::string::npos) ? head.size() : eol + 2;
    if (line.empty()) {
      continue;
    }
    if (first) {
      out.requestLine = line;
      first = false;
      continue;
    }
    auto pos = line.find(':');
    if (pos == std::string::npos) {
      continue; // 非头行（折行等），跳过
    }
    std::string h = toLowerCopy(trimCopy(line.substr(0, pos)));
    std::string v = trimCopy(line.substr(pos + 1));
    if (!h.empty()) {
      out.headers.emplace(std::move(h), std::move(v)); // 重复头保留第一个
    }
  }
  return !out.requestLine.empty();
}

std::string headerGet(const HttpHead &h, const std::string &lowerName) {
  auto it = h.headers.find(lowerName);
  return it == h.headers.end() ? std::string() : it->second;
}

// 头值按逗号分词（大小写不敏感）后是否包含指定 token
bool headerHasToken(const HttpHead &h, const std::string &lowerName,
                    const std::string &tokenLower) {
  std::string v = toLowerCopy(headerGet(h, lowerName));
  size_t s = 0;
  while (s <= v.size()) {
    size_t e = v.find(',', s);
    std::string tok =
        trimCopy(v.substr(s, (e == std::string::npos ? v.size() : e) - s));
    if (tok == tokenLower) {
      return true;
    }
    if (e == std::string::npos) {
      break;
    }
    s = e + 1;
  }
  return false;
}

// 严格校验 UTF-8（RFC 3629：拒绝越界码点、代理区、超长编码）
bool utf8Valid(const std::string &s) {
  size_t i = 0;
  const size_t n = s.size();
  while (i < n) {
    uint8_t c = static_cast<uint8_t>(s[i]);
    if (c < 0x80) {
      ++i;
      continue;
    }
    size_t len = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) {
      len = 2;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      len = 3;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      len = 4;
      cp = c & 0x07;
    } else {
      return false;
    }
    if (i + len > n) {
      return false;
    }
    for (size_t j = 1; j < len; ++j) {
      uint8_t cc = static_cast<uint8_t>(s[i + j]);
      if ((cc & 0xC0) != 0x80) {
        return false;
      }
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (len == 2 && cp < 0x80) {
      return false;
    }
    if (len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) {
      return false;
    }
    if (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) {
      return false;
    }
    i += len;
  }
  return true;
}

} // namespace

// ===== WsConnection =====

WsConnection::WsConnection(TcpConnection::Ptr tcp) : tcp_(std::move(tcp)) {
  // 原始 TCP 的 message 回调被我们抢走；握手未完成前数据暂存 handshakeBuf_
  if (tcp_) {
    tcp_->setMessageCallback(
        [this](TcpConnection::Ptr /*c*/, const Buffer &buf) {
          this->onTcpMessage_(nullptr, buf);
        });
  }
}

WsConnection::~WsConnection() {
  // 防止本对象析构后底层 TCP 仍派发数据回调访问悬空 this
  if (tcp_) {
    tcp_->setMessageCallback(nullptr);
  }
}

// ---- 握手：服务端 ----

bool WsConnection::doServerHandshake() {
  // 必须拿到完整的 HTTP 头（以空行 \r\n\r\n 结束）
  size_t avail = handshakeBuf_.readableBytes();
  if (avail == 0) {
    return false;
  }

  std::string data(handshakeBuf_.peek(), avail);
  size_t hdrEnd = data.find("\r\n\r\n");
  if (hdrEnd == std::string::npos) {
    return false; // 头还没收全
  }

  HttpHead req;
  if (!parseHttpHead(data.substr(0, hdrEnd), req)) {
    failHandshake_();
    return false;
  }

  // RFC 6455 §4.2.1：GET 方法 / Upgrade: websocket / Connection 含 upgrade /
  // Sec-WebSocket-Version: 13 / 非空 Sec-WebSocket-Key
  if (req.requestLine.compare(0, 4, "GET ") != 0 ||
      !headerHasToken(req, "upgrade", "websocket") ||
      !headerHasToken(req, "connection", "upgrade") ||
      headerGet(req, "sec-websocket-version") != "13" ||
      headerGet(req, "sec-websocket-key").empty()) {
    failHandshake_();
    return false;
  }

  handshakeBuf_.retrieve(hdrEnd + 4);
  const std::string key = headerGet(req, "sec-websocket-key");

  std::stringstream ss;
  ss << "HTTP/1.1 101 Switching Protocols\r\n"
     << "Upgrade: websocket\r\n"
     << "Connection: Upgrade\r\n"
     << "Sec-WebSocket-Accept: " << computeAccept(key) << "\r\n"
     << "\r\n";
  tcp_->send(ss.str());

  handshaked_ = true;
  return true;
}

// ---- 握手：客户端（解析 101 响应）----

bool WsConnection::doClientHandshakeResponse_() {
  size_t avail = handshakeBuf_.readableBytes();
  if (avail == 0) {
    return false;
  }

  std::string data(handshakeBuf_.peek(), avail);
  size_t hdrEnd = data.find("\r\n\r\n");
  if (hdrEnd == std::string::npos) {
    return false;
  }

  HttpHead resp;
  if (!parseHttpHead(data.substr(0, hdrEnd), resp)) {
    failHandshake_();
    return false;
  }

  // 严格状态行匹配：HTTP/1.x 101（不再是子串 find("101")）
  std::istringstream rl(resp.requestLine);
  std::string httpTag;
  std::string code;
  rl >> httpTag >> code;
  const bool statusOk = httpTag.compare(0, 7, "HTTP/1.") == 0 && code == "101";

  // RFC 6455 §4.2.2：校验 Upgrade/Connection 以及 Sec-WebSocket-Accept
  const std::string accept = headerGet(resp, "sec-websocket-accept");
  const bool acceptOk = !accept.empty() && accept == computeAccept(wsKey_);

  if (!statusOk || !headerHasToken(resp, "upgrade", "websocket") ||
      !headerHasToken(resp, "connection", "upgrade") || !acceptOk) {
    failHandshake_();
    return false;
  }

  handshakeBuf_.retrieve(hdrEnd + 4);
  handshaked_ = true;
  return true;
}

// ---- 握手：客户端 ----

void WsConnection::doClientHandshake(const std::string &host,
                                     const std::string &path) {
  clientMode_ = true;

  std::string key = generateSecWebSocketKey();
  std::string h = host.empty() ? tcp_->peerAddress().toString() : host;

  std::stringstream ss;
  ss << "GET " << path << " HTTP/1.1\r\n"
     << "Host: " << h << "\r\n"
     << "Upgrade: websocket\r\n"
     << "Connection: Upgrade\r\n"
     << "Sec-WebSocket-Key: " << key << "\r\n"
     << "Sec-WebSocket-Version: 13\r\n"
     << "\r\n";

  // 保存 key，收到 101 响应后校验 Sec-WebSocket-Accept（防跨协议攻击）
  wsKey_ = key;
  tcp_->send(ss.str());
}

// ---- 帧编码 ----

std::string WsConnection::encodeFrame_(Opcode op, const std::string &payload) {
  std::string out;
  uint8_t first = 0x80 | (static_cast<uint8_t>(op) & 0x0F); // FIN=1

  size_t plen = payload.size();
  if (plen < 126) {
    out.push_back(first);
    out.push_back(static_cast<char>(plen)); // mask bit = 0
  } else if (plen <= 0xFFFF) {
    out.push_back(first);
    out.push_back(static_cast<char>(126));
    out.push_back(static_cast<char>((plen >> 8) & 0xFF));
    out.push_back(static_cast<char>(plen & 0xFF));
  } else {
    out.push_back(first);
    out.push_back(static_cast<char>(127));
    for (int i = 7; i >= 0; --i) {
      out.push_back(static_cast<char>((plen >> (i * 8)) & 0xFF));
    }
  }
  out += payload;
  return out;
}

std::string WsConnection::encodeFrameMasked_(Opcode op,
                                             const std::string &payload) {
  std::string out;
  uint8_t first = 0x80 | (static_cast<uint8_t>(op) & 0x0F);

  size_t plen = payload.size();
  if (plen < 126) {
    out.push_back(first);
    out.push_back(static_cast<char>(plen | 0x80)); // MASK=1
  } else if (plen <= 0xFFFF) {
    out.push_back(first);
    out.push_back(static_cast<char>(126 | 0x80));
    out.push_back(static_cast<char>((plen >> 8) & 0xFF));
    out.push_back(static_cast<char>(plen & 0xFF));
  } else {
    out.push_back(first);
    out.push_back(static_cast<char>(127 | 0x80));
    for (int i = 7; i >= 0; --i) {
      out.push_back(static_cast<char>((plen >> (i * 8)) & 0xFF));
    }
  }

  uint8_t mask[4];
  for (auto &b : mask) {
    b = makeMaskByte();
  }
  out.push_back(static_cast<char>(mask[0]));
  out.push_back(static_cast<char>(mask[1]));
  out.push_back(static_cast<char>(mask[2]));
  out.push_back(static_cast<char>(mask[3]));

  for (size_t i = 0; i < plen; ++i) {
    out.push_back(static_cast<char>(payload[i] ^ mask[i % 4]));
  }

  return out;
}

// ---- 帧解析 ----

size_t
WsConnection::parseFrames_(const Buffer &buf,
                           std::vector<std::pair<Opcode, std::string>> &out,
                           size_t &consumed) {
  consumed = 0;
  parseError_ = false;
  const char *p = buf.peek();
  size_t avail = buf.readableBytes();
  size_t parsed = 0;

  // RFC 6455 §5.1：客户端发给服务端的帧必须带掩码，服务端发回的帧必须不带
  const bool expectMask = !clientMode_;

  auto fail = [this](uint16_t code) {
    parseError_ = true;
    parseErrorCode_ = code;
  };

  while (!parseError_ && consumed < avail) {
    // 至少需要 2 字节头
    if (avail - consumed < 2) {
      break;
    }

    uint8_t b0 = static_cast<uint8_t>(p[consumed + 0]);
    uint8_t b1 = static_cast<uint8_t>(p[consumed + 1]);

    bool fin = (b0 & 0x80) != 0;
    uint8_t rsv = static_cast<uint8_t>(b0 & 0x70);
    uint8_t opc = static_cast<uint8_t>(b0 & 0x0F);
    bool mask = (b1 & 0x80) != 0;
    uint8_t len7 = static_cast<uint8_t>(b1 & 0x7F);
    bool isControl = (opc & 0x08) != 0;
    Opcode op = static_cast<Opcode>(opc);

    // 不支持扩展（permessage-deflate 等），RSV 必须为 0（RFC 6455 §5.2）
    if (rsv != 0) {
      fail(1002);
      break;
    }
    // 未知 opcode（0x3-0x7、0xB-0xF）
    if ((opc > 0x2 && opc < 0x8) || opc > 0xA) {
      fail(1002);
      break;
    }
    // 掩码状态必须与角色匹配：客户端帧必须 mask，服务端帧必须不 mask
    if (mask != expectMask) {
      fail(1002);
      break;
    }
    // 控制帧不得分片（RFC 6455 §5.5.1）
    if (isControl && !fin) {
      fail(1002);
      break;
    }

    // 解析 payload 长度
    uint64_t plen = len7;
    size_t headerLen = 2;
    if (len7 == 126) {
      if (avail - consumed < 4) {
        break; // 长度字段未到齐
      }
      plen =
          (static_cast<uint64_t>(static_cast<uint8_t>(p[consumed + 2])) << 8) |
          static_cast<uint8_t>(p[consumed + 3]);
      headerLen = 4;
    } else if (len7 == 127) {
      if (avail - consumed < 10) {
        break;
      }
      // RFC 6455 §5.2：64 位长度最高位必须为 0，否则整数回绕攻击
      if (static_cast<uint8_t>(p[consumed + 2]) & 0x80) {
        fail(1002);
        break;
      }
      plen = 0;
      for (int i = 0; i < 8; ++i) {
        plen = (plen << 8) | static_cast<uint8_t>(p[consumed + 2 + i]);
      }
      headerLen = 10;
    }

    // 控制帧 payload 上限（禁止收到超大 Ping 回超大 Pong 等）
    if (isControl && plen > kMaxControlPayload) {
      fail(1002);
      break;
    }
    // 最大消息上限：超限直接报错断开，绝不进行大内存分配
    if (maxMessageSize_ > 0 && plen > maxMessageSize_) {
      fail(1009);
      break;
    }

    size_t maskLen = mask ? 4 : 0;
    if (avail - consumed < headerLen + maskLen) {
      break; // 掩码字段未到齐
    }

    // 溢出防护：各分量均不超过 avail 且 plen 已受上限约束，
    // 用 64 位累加避免 size_t 回绕使长度校验失效
    uint64_t total64 =
        static_cast<uint64_t>(consumed) + headerLen + maskLen + plen;
    if (total64 > avail) {
      break; // payload 未到齐
    }
    size_t total = static_cast<size_t>(total64);
    size_t maskOff = consumed + headerLen;
    size_t dataOff = maskOff + maskLen;

    // 解出（必要时解掩码）payload；长度已受控，分配不会抛 length_error
    std::string chunk(static_cast<size_t>(plen), '\0');
    if (mask) {
      uint8_t m[4];
      for (int i = 0; i < 4; ++i) {
        m[i] = static_cast<uint8_t>(p[maskOff + static_cast<size_t>(i)]);
      }
      for (uint64_t i = 0; i < plen; ++i) {
        chunk[static_cast<size_t>(i)] = static_cast<char>(
            static_cast<uint8_t>(p[dataOff + static_cast<size_t>(i)]) ^
            m[i % 4]);
      }
    } else {
      std::memcpy(&chunk[0], p + dataOff, static_cast<size_t>(plen));
    }

    consumed = total;

    if (isControl) {
      out.emplace_back(op, std::move(chunk));
      ++parsed;
      continue;
    }

    // 数据帧：分片重组（RFC 6455 §5.4）
    if (op == Opcode::Continuation && !fragActive_) {
      fail(1002); // 没有未完成分片却收到 Continuation
      break;
    }
    if (op != Opcode::Continuation && fragActive_) {
      fail(1002); // 分片未结束又收到新的数据帧
      break;
    }
    if (maxMessageSize_ > 0 && fragPayload_.size() + plen > maxMessageSize_) {
      fail(1009); // 重组后消息超限
      break;
    }

    fragPayload_ += chunk;
    if (fin) {
      Opcode msgOp = fragActive_ ? fragOpcode_ : op;
      out.emplace_back(msgOp, std::move(fragPayload_));
      fragPayload_.clear();
      fragActive_ = false;
      fragOpcode_ = Opcode::Continuation;
      ++parsed;
    } else if (!fragActive_) {
      fragActive_ = true;
      fragOpcode_ = op;
    }
  }

  return parsed;
}

// ---- 帧分发 ----

void WsConnection::processFrames_() {
  // 持 self：消息/关闭回调里对端库可能 erase 掉本连接（防 UAF）
  auto self = shared_from_this();

  while (!closed_ && handshakeBuf_.readableBytes() > 0) {
    std::vector<std::pair<Opcode, std::string>> frames;
    size_t consumed = 0;
    parseFrames_(handshakeBuf_, frames, consumed);
    handshakeBuf_.retrieve(consumed);
    if (parseError_ || frames.empty()) {
      break;
    }

    for (auto &f : frames) {
      if (closed_ || parseError_) {
        break;
      }
      Opcode op = f.first;
      const std::string &payload = f.second;
      switch (op) {
      case Opcode::Text:
        // RFC 6455 §5.6：文本帧必须是合法 UTF-8
        if (!utf8Valid(payload)) {
          terminate_(1007);
          break;
        }
        if (msgCb_) {
          msgCb_(self, op, payload);
        }
        break;
      case Opcode::Binary:
        if (msgCb_) {
          msgCb_(self, op, payload);
        }
        break;
      case Opcode::Ping:
        // 自动回 Pong，回显 payload（≤125 已在解析时校验）
        sendPong(payload);
        break;
      case Opcode::Pong:
        break;
      case Opcode::Close: {
        // 回显对端状态码；载荷违规（1 字节/非法状态码/非 UTF-8）以 1002 断开
        uint16_t code = 1000;
        std::string reason;
        if (!parseClosePayload_(payload, code, reason)) {
          terminate_(1002);
        } else {
          terminate_(code);
        }
        break;
      }
      default:
        break;
      }
    }
  }

  if (!closed_ && parseError_) {
    terminate_(parseErrorCode_);
  }
}

bool WsConnection::parseClosePayload_(const std::string &payload,
                                      uint16_t &code, std::string &reason) {
  if (payload.empty()) {
    code = 1000;
    reason.clear();
    return true;
  }
  if (payload.size() < 2) {
    return false; // 1 字节 payload 违规（RFC 6455 §7.1.5 / §5.5.1）
  }
  // 状态码为 2 字节网络序（大端）
  code = static_cast<uint16_t>(
      (static_cast<uint16_t>(static_cast<uint8_t>(payload[0])) << 8) |
      static_cast<uint8_t>(payload[1]));
  reason = payload.substr(2);

  // RFC 6455 §7.4 合法可接收状态码
  const bool codeOk = (code >= 1000 && code <= 1003) || code == 1007 ||
                      code == 1008 || code == 1009 || code == 1010 ||
                      code == 1011 || (code >= 3000 && code <= 4999);
  if (!codeOk) {
    return false;
  }
  // reason 必须是合法 UTF-8
  return utf8Valid(reason);
}

void WsConnection::sendFrame_(Opcode op, const std::string &payload) {
  // 握手未完成或已关闭时丢弃，避免污染 HTTP 握手字节流
  if (!tcp_ || !handshaked_ || closed_) {
    return;
  }
  // RFC 6455 §5.1：客户端发出的帧必须带掩码，服务端发出的帧不带掩码
  std::string frame =
      clientMode_ ? encodeFrameMasked_(op, payload) : encodeFrame_(op, payload);
  tcp_->send(frame);
}

void WsConnection::fireCloseCallbacks_() {
  if (closeCbs_.empty()) {
    return;
  }
  auto self = weak_from_this().lock();
  if (!self) {
    return;
  }
  auto cbs = closeCbs_;
  for (auto &cb : cbs) {
    if (cb) {
      cb(self);
    }
  }
}

void WsConnection::terminate_(uint16_t code, const std::string &reason) {
  if (closed_) {
    return;
  }
  // 优雅回一个 Close 帧（对端发起关闭时回显状态码，RFC 6455 §5.5.1）
  if (tcp_ && handshaked_ && tcp_->isConnected()) {
    sendClose(code, reason);
  }
  closed_ = true;
  // 先在持 self 的栈帧里触发 close 回调（WsServer 在回调里 erase 本连接，
  // 若是最后一个 shared_ptr 也不至于析构悬空），再关闭底层 TCP
  fireCloseCallbacks_();
  if (tcp_) {
    tcp_->close();
  }
}

void WsConnection::failHandshake_() {
  if (closed_) {
    return;
  }
  closed_ = true;
  if (tcp_) {
    if (!clientMode_) {
      tcp_->send("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n");
    }
    tcp_->close();
  }
}

void WsConnection::handleTcpClosed() {
  if (closed_) {
    return;
  }
  closed_ = true;
  fragActive_ = false;
  fragPayload_.clear();
  // 底层 TCP 断开同步触发 close 回调（WsServer 借此清理 conns_）
  fireCloseCallbacks_();
}

// ---- TCP 消息回调 ----

void WsConnection::onTcpMessage_(TcpConnection::Ptr /*c*/, const Buffer &buf) {
  (void)buf;

  // 本文件不得向外抛出未处理异常（事件循环层未捕获会 terminate 进程）；
  // 任何异常都转为优雅断开
  try {
    auto self = shared_from_this();

    // TcpConnection 已把数据放进自己的 inputBuffer_，整体搬到本地缓冲
    if (tcp_) {
      std::string all = tcp_->inputBuffer().readAsString();
      if (!all.empty()) {
        handshakeBuf_.append(all);
      }
    }

    if (!handshaked_) {
      // 握手头缓冲上限：防止客户端永远不发完整头导致内存无限增长
      if (handshakeBuf_.readableBytes() > kMaxHandshakeSize) {
        failHandshake_();
        return;
      }
      bool ok =
          clientMode_ ? doClientHandshakeResponse_() : doServerHandshake();
      if (!ok) {
        return; // 头还没收全，或握手失败（失败时已断开）
      }
      // 握手完成后才回调用户连接事件，之后才开始处理帧
      if (handshakeCb_ && !closed_) {
        handshakeCb_(self);
      }
    }

    processFrames_();
  } catch (const std::exception &) {
    terminate_(1011, "internal error");
  } catch (...) {
    terminate_(1011);
  }
}

// ---- 发送 ----

void WsConnection::sendText(const std::string &s) {
  sendFrame_(Opcode::Text, s);
}

void WsConnection::sendBinary(const void *data, size_t len) {
  std::string s(reinterpret_cast<const char *>(data), len);
  sendFrame_(Opcode::Binary, s);
}

void WsConnection::sendClose(uint16_t code, const std::string &reason) {
  // RFC 6455 §7.4.1：1005/1006/1015 仅用于本地表示，禁止出现在帧里
  if (code == 1005 || code == 1006 || code == 1015) {
    code = 1000;
  }
  // reason 上限 123 字节（payload ≤ 125 且状态码占 2 字节）
  std::string r = reason.size() > 123 ? reason.substr(0, 123) : reason;
  std::string payload;
  payload.push_back(static_cast<char>((code >> 8) & 0xFF)); // 大端 2 字节
  payload.push_back(static_cast<char>(code & 0xFF));
  payload += r;
  sendFrame_(Opcode::Close, payload);
}

void WsConnection::sendPing(const std::string &payload) {
  // RFC 6455 §5.5.2：控制帧 payload ≤ 125，超限截断
  sendFrame_(Opcode::Ping, payload.size() > kMaxControlPayload
                               ? payload.substr(0, kMaxControlPayload)
                               : payload);
}

void WsConnection::sendPong(const std::string &payload) {
  sendFrame_(Opcode::Pong, payload.size() > kMaxControlPayload
                               ? payload.substr(0, kMaxControlPayload)
                               : payload);
}

// ===== WsServer =====

WsServer::WsServer(EventLoopBase *loop) : loop_(loop), tcp_(loop) {
  tcp_.setConnectionCallback([this](TcpConnection::Ptr c) {
    auto ws = std::make_shared<WsConnection>(c);
    ws->setMaxMessageSize(maxMessageSize_);
    if (msgCb_) {
      ws->setMessageCallback(
          [this](WsConnection::Ptr wc, WsConnection::Opcode op,
                 const std::string &msg) { msgCb_(wc, op, msg); });
    }
    std::weak_ptr<WsConnection> weak = ws;

    // 连接关闭清理：conns_ 移除（多次注册幂等）
    auto eraseFromConns = [this](WsConnection::Ptr wc) {
      std::lock_guard<std::mutex> lk(mtx_);
      conns_.erase(wc);
    };

    // 握手成功后才回调用户 connCb_（避免用户在回调里发的帧污染 HTTP 握手）；
    // 回调后追加 close 清理回调，防止用户的 setCloseCallback 覆盖掉清理逻辑
    ws->setHandshakeCallback([this, eraseFromConns](WsConnection::Ptr wc) {
      if (connCb_) {
        connCb_(wc);
      }
      wc->addCloseCallback(eraseFromConns);
    });
    // 握手未完成就断开的连接也要清理
    ws->addCloseCallback(eraseFromConns);

    // 监听底层 TCP close：对端直接断 TCP / RST 时同步清理 conns_ 并触发
    // WsConnection 的 close 回调
    c->addCloseCallback([weak](TcpConnection::Ptr) {
      if (auto w = weak.lock()) {
        w->handleTcpClosed();
      }
    });

    // 握手超时：迟迟收不到完整 Upgrade 请求则断开
    if (loop_) {
      loop_->addTimer(kHandshakeTimeoutMs, [weak]() {
        auto w = weak.lock();
        if (w && !w->isHandshaked() && w->tcp() && w->tcp()->isConnected()) {
          w->tcp()->close();
        }
      });
    }

    {
      std::lock_guard<std::mutex> lk(mtx_);
      conns_.insert(ws);
    }
  });
}

WsServer::~WsServer() { stop(); }

bool WsServer::listen(const std::string &ip, int port) {
  return tcp_.listen(ip, port);
}

bool WsServer::listen(int port) { return tcp_.listen("0.0.0.0", port); }

void WsServer::stop() {
  // 先把已升级的连接挪出来，再在锁外关闭（close 回调里会再次加锁）
  std::vector<WsConnection::Ptr> conns;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    conns.assign(conns_.begin(), conns_.end());
    conns_.clear();
  }
  for (auto &c : conns) {
    if (c->tcp()) {
      c->tcp()->close();
    }
  }
  tcp_.stop();
}

// ===== WsClient =====

WsClient::WsClient(EventLoopBase *loop) : loop_(loop), tcp_(loop) {
  tcp_.setConnectionCallback([this](TcpConnection::Ptr c) {
    auto ws = std::make_shared<WsConnection>(c);
    ws->setMaxMessageSize(maxMessageSize_);
    if (msgCb_) {
      ws->setMessageCallback(
          [this](WsConnection::Ptr wc, WsConnection::Opcode op,
                 const std::string &msg) { msgCb_(wc, op, msg); });
    }
    std::weak_ptr<WsConnection> weak = ws;

    // 握手完成（101 校验通过）后才回调用户 connectedCb_
    ws->setHandshakeCallback([this](WsConnection::Ptr wc) {
      if (connectedCb_) {
        connectedCb_(wc);
      }
    });

    // 底层 TCP 断开时同步触发 WsConnection 的 close 回调
    c->addCloseCallback([weak](TcpConnection::Ptr) {
      if (auto w = weak.lock()) {
        w->handleTcpClosed();
      }
    });

    // 握手超时
    if (loop_) {
      loop_->addTimer(kHandshakeTimeoutMs, [weak]() {
        auto w = weak.lock();
        if (w && !w->isHandshaked() && w->tcp() && w->tcp()->isConnected()) {
          w->tcp()->close();
        }
      });
    }

    ws_ = ws;
    ws_->doClientHandshake("", lastPath_);
  });
}

WsClient::~WsClient() { disconnect(); }

bool WsClient::connect(const std::string &host, int port,
                       const std::string &path) {
  lastPath_ = path;
  return tcp_.connect(host, port);
}

void WsClient::disconnect() {
  if (ws_) {
    if (ws_->isHandshaked()) {
      ws_->sendClose();
    }
    ws_.reset();
  }
  tcp_.disconnect();
}

} // namespace yynet
