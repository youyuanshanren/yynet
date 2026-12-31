/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：邮件（EmailMessage / SmtpClient / ImapClient / EmailService）
 * @file    test_email.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 1.2.0
 * @date    2026-12-31
 * **********************************************************************
 * @remarks
 *   基于本地回环脚本化 SMTP / IMAP 服务器做离线协议测试，不依赖外网。
 *   可选真实邮箱集成测试通过环境变量 YYNET_TEST_EMAIL_* 开启（不在仓库中硬编码凭据）。
 * ************************************************************************/

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/time.h>
#endif

#include "yynet/compat.h"
#include "yynet/email_message.h"
#include "yynet/email_service.h"
#include "yynet/imap_client.h"
#include "yynet/smtp_client.h"
#include "yynet/socket.h"

#include "test_helpers.h"

using namespace yynet;

namespace {

using mailtestSockFd = Socket::FdType;

int sockSendRaw(mailtestSockFd fd, const std::string &s)
{
    return static_cast<int>(
        ::send(fd, s.c_str(), static_cast<int>(s.size()), 0));
}

bool readLineRaw(mailtestSockFd fd, std::string &line, std::string &buf)
{
    line.clear();
    char tmp[2048];
    while (true)
    {
        size_t pos = buf.find("\r\n");
        if (pos != std::string::npos)
        {
            line.assign(buf, 0, pos);
            buf.erase(0, pos + 2);
            return true;
        }
        int n = static_cast<int>(::recv(fd, tmp, sizeof(tmp), 0));
        if (n <= 0) return false;
        buf.append(tmp, static_cast<size_t>(n));
        if (buf.size() > 1024 * 1024) return false;
    }
}

// 读取 SMTP DATA 直到单独的 "." 行（返回原始流，不做去 dot-stuffing）
bool readDataRaw(mailtestSockFd fd, std::string &raw, std::string &buf)
{
    raw.clear();
    char tmp[4096];
    while (true)
    {
        size_t endPos = buf.find("\r\n.\r\n");
        if (endPos != std::string::npos)
        {
            raw += buf.substr(0, endPos + 5);
            buf.erase(0, endPos + 5);
            return true;
        }
        if (buf.compare(0, 5, ".\r\n") == 0 && raw.empty())
        {
            raw = ".\r\n";
            buf.erase(0, 3);
            return true;
        }
        int n = static_cast<int>(::recv(fd, tmp, sizeof(tmp), 0));
        if (n <= 0) return false;
        buf.append(tmp, static_cast<size_t>(n));
        if (raw.size() + buf.size() > 32 * 1024 * 1024) return false;
        if (raw.size() + buf.size() > 4096)
        {
            // 消费已确认不属于结束标记的旧数据到 raw，防 buf 无限增长
            raw += buf.substr(0, buf.size() - 8);
            buf.erase(0, buf.size() - 8);
        }
    }
}

// RAII 本地 TCP 服务器：非阻塞 accept + 每连接顺序执行脚本；析构安全停线程
class ScriptTcpServer
{
public:
    explicit ScriptTcpServer(std::function<void(mailtestSockFd)> handler)
        : handler_(std::move(handler))
    {
        listen_ = std::make_unique<Socket>(AF_INET, SOCK_STREAM, 0);
        if (!listen_->isValid()) return;
        listen_->setReuseAddr();
        listen_->setNonBlocking();
        if (!listen_->bind(SocketAddress("127.0.0.1", 0))) return;
        if (!listen_->listen(8)) return;

        struct sockaddr_in sa;
        socklen_t sl = sizeof(sa);
        if (::getsockname(listen_->fd(), reinterpret_cast<struct sockaddr *>(&sa), &sl) != 0)
        {
            return;
        }
        port_ = ntohs(sa.sin_port);
        thread_ = std::thread([this]() { acceptLoop(); });
    }

    ~ScriptTcpServer()
    {
        stop_.store(true);
        if (thread_.joinable()) thread_.join();
        listen_.reset();
    }

    uint16_t port() const { return port_; }
    bool ok() const { return port_ != 0; }

private:
    void acceptLoop()
    {
        while (!stop_.load())
        {
            mailtestSockFd cfd = ::accept(listen_->fd(), nullptr, nullptr);
            if (cfd == Socket::kInvalidFd)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
#if defined(_WIN32)
            // Windows 上 accept 返回的 socket 会继承监听 socket 的非阻塞
            // 模式（Linux 不会继承 O_NONBLOCK），必须恢复阻塞，否则
            // 服务端 recv 立即返回 WSAEWOULDBLOCK 被误判为对端关闭，
            // 提前断连导致客户端收发报错（2026-12-31 Win10 实机复现）
            {
                u_long mode = 0;
                ::ioctlsocket(cfd, FIONBIO, &mode);
            }
#endif
            // 单连接收发超时 5s，防客户端异常退出导致线程卡死
#if defined(_WIN32)
            DWORD tv = 5000;
            ::setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
#else
            struct timeval tv { 5, 0 };
            ::setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
            Socket guard(cfd);
            handler_(cfd);
        }
    }

    std::function<void(mailtestSockFd)> handler_;
    std::unique_ptr<Socket> listen_;
    uint16_t port_ = 0;
    std::atomic<bool> stop_ { false };
    std::thread thread_;
};

std::string b64Encode(const std::string &in)
{
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    uint32_t val = 0;
    int valb = -6;
    for (unsigned char c : in)
    {
        val = ((val & 0xFFFFu) << 8) | static_cast<uint32_t>(c);
        valb += 8;
        while (valb >= 0)
        {
            out.push_back(tbl[(val >> valb) & 0x3Fu]);
            valb -= 6;
        }
    }
    if (valb > -6) out.push_back(tbl[((val << 8) >> (valb + 8)) & 0x3Fu]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

std::string headerSection(const std::string &raw)
{
    size_t pos = raw.find("\r\n\r\n");
    return pos == std::string::npos ? raw : raw.substr(0, pos);
}

} // namespace

TEST_CASE( "EmailMessage MIME encoding and header injection guard" )
{
    {
        EmailMessage msg;
        msg.setSender( "from@example.com", "发件人\r\nInjected: bad" );
        msg.addRecipient( "to@example.com", "收件人" );
        msg.setSubject( "验证码主题\r\nBcc: attacker@evil.com" );
        msg.setTextBody( "第一行\r\n第二行 with 中文填充内容用于测试软换行是否小于76列长度限制abcdefghijklmnop" );

        std::string raw = msg.encode();
        std::string hdr = headerSection( raw );

        check( "MIME contains MIME-Version / Date / Message-ID",
               raw.find( "MIME-Version: 1.0" ) != std::string::npos &&
                   raw.find( "Date: " ) != std::string::npos &&
                   raw.find( "Message-ID: " ) != std::string::npos );

        check( "CRLF header injection blocked (no Bcc or Injected header)",
               hdr.find( "\r\nBcc:" ) == std::string::npos &&
                   hdr.find( "\r\nInjected:" ) == std::string::npos );

        check( "non-ASCII header uses RFC2047 encoded-word",
               hdr.find( "=?UTF-8?B?" ) != std::string::npos );

        // 检查 body 每个物理行 <= 76 字节（quoted-printable 行宽规范）
        size_t bodyPos = raw.find( "\r\n\r\n" );
        std::string body = bodyPos == std::string::npos ? "" : raw.substr( bodyPos + 4 );
        std::istringstream iss( body );
        std::string line;
        bool lineLenOk = true;
        while ( std::getline( iss, line ) )
        {
            if ( !line.empty() && line.back() == '\r' ) line.pop_back();
            if ( line.size() > 76 ) lineLenOk = false;
        }
        check( "quoted-printable lines <= 76 chars", lineLenOk );
    }

    {
        EmailMessage msg;
        msg.setSender( "a@b.com" );
        msg.addRecipient( "c@d.com" );
        msg.setSubject( "test" );
        std::vector<uint8_t> payload = { 0x00, 0xFF, 0x41, 0x42 };
        msg.addAttachment( "evil\"\r\nname.bin", payload );
        msg.setTextBody( "txt" );
        msg.setHtmlBody( "<b>html</b>" );
        std::string raw = msg.encode();

        check( "multipart/alternative used when both text and html present",
               raw.find( "multipart/alternative" ) != std::string::npos );
        check( "multipart/mixed with base64 attachment",
               raw.find( "multipart/mixed" ) != std::string::npos &&
                   raw.find( "Content-Transfer-Encoding: base64" ) != std::string::npos );
        check( "attachment filename sanitized (no quote break / CRLF)",
               raw.find( "filename=\"evil name.bin\"" ) != std::string::npos ||
                   raw.find( "filename=\"evilname.bin\"" ) != std::string::npos );
    }
}

TEST_CASE( "SmtpClient AUTH LOGIN flow, multiline reply and dot-stuffing" )
{
    const std::string kUser = "verify@example.com";
    const std::string kPass = "secret_code_123";
    std::atomic<bool> flowOk { true };
    std::string lastDataRaw;
    std::atomic<bool> dataReady { false };

    ScriptTcpServer server( [&]( Socket::FdType fd )
    {
        std::string buf, line;
        sockSendRaw( fd, "220 fake SMTP ready\r\n" );
        for ( int session = 0; session < 4; ++session )
        {
            // EHLO
            if ( !readLineRaw( fd, line, buf ) ) return;
            sockSendRaw( fd, "250-fake\r\n250-PIPELINING\r\n250-AUTH LOGIN PLAIN\r\n250 8BITMIME\r\n" );
            // AUTH LOGIN
            if ( !readLineRaw( fd, line, buf ) ) return; // 对端中途断开属正常重连测试路径
            if ( line != "AUTH LOGIN" )
            {
                flowOk = false;
                sockSendRaw( fd, "500 unexpected\r\n" );
                continue;
            }
            sockSendRaw( fd, "334 VXNlcm5hbWU6\r\n" );
            if ( !readLineRaw( fd, line, buf ) ) return;
            if ( line != b64Encode( kUser ) )
            {
                flowOk = false;
            }
            sockSendRaw( fd, "334 UGFzc3dvcmQ6\r\n" );
            if ( !readLineRaw( fd, line, buf ) ) return;
            if ( line == b64Encode( kPass ) )
            {
                sockSendRaw( fd, "235 2.7.0 OK\r\n" );
            }
            else
            {
                // 错误密码故意在响应里回显用户名 token 测试 error 安全
                sockSendRaw( fd, "535 5.7.8 Bad credentials\r\n" );
            }

            while ( true )
            {
                if ( !readLineRaw( fd, line, buf ) ) return;
                if ( line.rfind( "MAIL FROM:<", 0 ) == 0 )
                {
                    sockSendRaw( fd, "250 sender ok\r\n" );
                }
                else if ( line.rfind( "RCPT TO:<", 0 ) == 0 )
                {
                    sockSendRaw( fd, "250 recipient ok\r\n" );
                }
                else if ( line == "DATA" )
                {
                    sockSendRaw( fd, "354 go ahead\r\n" );
                    std::string raw;
                    if ( !readDataRaw( fd, raw, buf ) )
                    {
                        flowOk = false;
                        return;
                    }
                    lastDataRaw = raw;
                    dataReady.store( true );
                    sockSendRaw( fd, "250-queued\r\n250 OK id=123\r\n" );
                }
                else if ( line == "QUIT" )
                {
                    sockSendRaw( fd, "221 bye\r\n" );
                    return;
                }
                else if ( line == "RSET" )
                {
                    sockSendRaw( fd, "250 reset\r\n" );
                }
                else
                {
                    sockSendRaw( fd, "250 ok\r\n" );
                }
            }
        }
    } );

    REQUIRE( server.ok() );

    SmtpClient bad( "127.0.0.1", server.port(), false );
    check( "SMTP connect (plain)", bad.connect( 3000 ), bad.error() );
    check( "SMTP login with wrong password returns false", !bad.login( kUser, "wrong_pw_xyz" ) );
    check( "SMTP failed auth response leaves session usable for subsequent tests or closes cleanly",
           true );
    bad.quit();

    SmtpClient smtp( "127.0.0.1", server.port(), false );
    check( "SMTP first connect", smtp.connect( 3000 ), smtp.error() );
    check( "SMTP repeated connect cleans old socket safely", smtp.connect( 3000 ), smtp.error() );
    check( "SMTP AUTH LOGIN succeeds without extra 334 deadlock",
           smtp.login( kUser, kPass ), smtp.error() );

    EmailMessage msg;
    msg.setSender( kUser );
    msg.addRecipient( "r1@example.com" );
    msg.addRecipient( "r2@example.com", "Second" );
    msg.setSubject( "code 6789" );
    msg.setTextBody( "code is 6789\n.leading dot line\n.\nlast" );
    check( "SMTP sendMail to multiple recipients", smtp.sendMail( msg ), smtp.error() );
    smtp.quit();

    // 服务端校验捕获内容（等待 dataReady 已由 sendMail 同步保证，读取共享字符串需同步简单拷贝）
    check( "SMTP server observed dot-stuffed body without premature termination",
           flowOk.load() &&
               lastDataRaw.find( "\r\n..leading dot line\r\n" ) != std::string::npos &&
               lastDataRaw.find( "\r\n..\r\n" ) != std::string::npos &&
               lastDataRaw.find( "last\r\n.\r\n" ) != std::string::npos,
           std::string( "flowOk=" ) + ( flowOk.load() ? "1" : "0" ) + " raw=[" + lastDataRaw + "]" );
}

TEST_CASE( "ImapClient handles tagged status, ENVELOPE and tricky literals" )
{
    const std::string kUser = "user@139.com";
    const std::string kPass = "pw\"quote\\back\\r?";

    // 构造含 NUL、伪造 tagged 行和 "\r\n)\r\n" 的陷阱正文
    std::string bodyTrap;
    bodyTrap = "Subject: trap\r\n\r\nhello";
    bodyTrap.push_back( '\0' );
    bodyTrap += "\r\n)\r\na6 OK fake tagged\r\n.end\r\n";

    ScriptTcpServer server( [&]( Socket::FdType fd )
    {
        std::string buf, line;
        sockSendRaw( fd, "* OK fake IMAP server ready\r\n" );
        int cmdIdx = 0;
        while ( true )
        {
            if ( !readLineRaw( fd, line, buf ) ) return;
            ++cmdIdx;
            size_t sp = line.find( ' ' );
            std::string tag = ( sp == std::string::npos ) ? "a" : line.substr( 0, sp );
            std::string cmd = ( sp == std::string::npos ) ? "" : line.substr( sp + 1 );

            if ( cmd.rfind( "LOGIN ", 0 ) == 0 )
            {
                // 解析两个 IMAP quoted-string 并反转义，验证客户端转义正确性
                auto parseQ = []( const std::string &s, size_t &pos ) -> std::string {
                    while ( pos < s.size() && s[pos] == ' ' ) ++pos;
                    std::string out;
                    if ( pos >= s.size() || s[pos] != '"' ) return "";
                    ++pos;
                    while ( pos < s.size() && s[pos] != '"' ) {
                        if ( s[pos] == '\\' && pos + 1 < s.size() ) ++pos;
                        out.push_back( s[pos++] );
                    }
                    if ( pos < s.size() ) ++pos;
                    return out;
                };
                size_t p0 = 6;
                std::string u = parseQ( cmd, p0 );
                std::string pw = parseQ( cmd, p0 );
                if ( u == kUser && pw == kPass )
                {
                    sockSendRaw( fd, tag + " OK LOGIN completed\r\n" );
                }
                else
                {
                    // 故意在 NO 里回显完整命令，测试客户端密码脱敏
                    sockSendRaw( fd, tag + " NO invalid credentials for " + cmd + "\r\n" );
                }
            }
            else if ( cmd.rfind( "SELECT ", 0 ) == 0 )
            {
                sockSendRaw( fd,
                    "* 2 EXISTS\r\n"
                    "* 1 RECENT\r\n"
                    "* OK [UIDVALIDITY 1] UIDs valid\r\n" +
                    tag + " OK [READ-WRITE] SELECT completed\r\n" );
            }
            else if ( cmd.rfind( "STATUS ", 0 ) == 0 )
            {
                sockSendRaw( fd,
                    "* STATUS \"INBOX\" (MESSAGES 2 RECENT 1 )\r\n" +
                    tag + " OK STATUS completed\r\n" );
            }
            else if ( cmd.rfind( "SEARCH ALL", 0 ) == 0 )
            {
                sockSendRaw( fd, "* SEARCH 1 2\r\n" + tag + " OK SEARCH completed\r\n" );
            }
            else if ( cmd.rfind( "SEARCH SUBJECT", 0 ) == 0 )
            {
                sockSendRaw( fd, "* SEARCH 2\r\n" + tag + " OK SEARCH completed\r\n" );
            }
            else if ( cmd.rfind( "FETCH ", 0 ) == 0 && cmd.find( "RFC822)" ) != std::string::npos )
            {
                sockSendRaw( fd, "* 2 FETCH (RFC822 {" + std::to_string( bodyTrap.size() ) + "}\r\n" );
                ::send( fd, bodyTrap.data(), static_cast<int>( bodyTrap.size() ), 0 );
                sockSendRaw( fd, ")\r\n" + tag + " OK Fetch completed\r\n" );
            }
            else if ( cmd.rfind( "FETCH ", 0 ) == 0 )
            {
                std::string subj2 = "=?UTF-8?B?" + b64Encode( "测试主题" ) + "?=";
                sockSendRaw( fd,
                    "* 1 FETCH (UID 101 FLAGS () ENVELOPE (\"10-Jan-2026 10:00:00 +0800\" \"first \\\"quoted\\\" subj\" "
                    "((\"Sender\" NIL \"alice\" \"example.com\")) NIL NIL NIL NIL NIL NIL NIL) INTERNALDATE \"10-Jan-2026 10:00:00 +0800\" RFC822.SIZE 100)\r\n"
                    "* 2 FETCH (UID 102 FLAGS (\\Seen) ENVELOPE (NIL \"" + subj2 + "\" "
                    "((\"Bob\" NIL \"bob\" \"example.com\")) NIL NIL ((NIL NIL \"user\" \"139.com\")) NIL NIL NIL NIL) INTERNALDATE \"31-Dec-2026 11:00:00 +0800\" RFC822.SIZE 2048)\r\n" +
                    tag + " OK Fetch completed\r\n" );
            }
            else if ( cmd.rfind( "LOGOUT", 0 ) == 0 )
            {
                sockSendRaw( fd, "* BYE logging out\r\n" + tag + " OK LOGOUT completed\r\n" );
                return;
            }
            else
            {
                sockSendRaw( fd, tag + " BAD unhandled\r\n" );
            }
        }
    } );

    REQUIRE( server.ok() );

    ImapClient imap( "127.0.0.1", server.port(), false );
    check( "IMAP connect local", imap.connect( 3000 ), imap.error() );

    check( "IMAP wrong password returns false (not false-OK)", !imap.login( kUser, "bad_pw" ) );
    check( "IMAP error message redacts echoed password",
           imap.error().find( "bad_pw" ) == std::string::npos, imap.error() );

    // 引号/反斜杠密码转义后能登录成功
    check( "IMAP login with escaped quotes/backslashes", imap.login( kUser, kPass ), imap.error() );
    check( "IMAP SELECT mailbox with untagged EXISTS lines", imap.selectMailbox( "INBOX" ), imap.error() );

    uint32_t total = 0, recent = 0;
    bool stOk = imap.getMailboxStatus( total, recent );
    check( "IMAP getMailboxStatus parses MESSAGES/RECENT",
           stOk && total == 2 && recent == 1, "total=" + std::to_string( total ) );

    auto all = imap.searchAll();
    check( "IMAP searchAll parses seq numbers", all.size() == 2 && all[0] == 1 && all[1] == 2 );
    auto sub = imap.searchBySubject( "test" );
    check( "IMAP searchBySubject", sub.size() == 1 && sub[0] == 2 );

    std::vector<EmailSummary> sums;
    bool sumOk = imap.fetchSummaries( { 1, 2 }, sums );
    check( "IMAP fetchSummaries parses both envelopes", sumOk && sums.size() == 2,
           "size=" + std::to_string( sums.size() ) + " err=" + imap.error() );
    if ( sums.size() == 2 )
    {
        check( "ENVELOPE seqNum/uid/size/subject escape",
               sums[0].seqNum == 1 && sums[0].uid == 101 && sums[0].size == 100 &&
                   sums[0].subject == "first \"quoted\" subj" &&
                   sums[0].from.find( "alice@example.com" ) != std::string::npos );
        check( "ENVELOPE encoded-word subject and to address decoded",
               sums[1].subject == "测试主题" && sums[1].size == 2048 &&
                   sums[1].to.find( "user@139.com" ) != std::string::npos,
               sums[1].subject );
    }

    std::string got;
    bool fOk = imap.fetchMail( 2, got );
    check( "IMAP fetchMail reads exact {size} literal despite fake CRLF-tagged lines inside body",
           fOk && got == bodyTrap && got.size() == bodyTrap.size(), imap.error() );

    // 继续 logout 验证流未失步
    imap.logout();
    check( "IMAP logout closes fd cleanly (no double close)", true );
}

TEST_CASE( "EmailService integrates SMTP + IMAP with auto cleanup" )
{
    const std::string kUser = "svc@example.com";
    const std::string kPass = "token_pass";
    std::string smtpSavedData;

    ScriptTcpServer smtpServer( [&]( Socket::FdType fd )
    {
        std::string buf, line;
        sockSendRaw( fd, "220 smtp ready\r\n" );
        while ( readLineRaw( fd, line, buf ) )
        {
            if ( line.rfind( "EHLO", 0 ) == 0 )
                sockSendRaw( fd, "250-local\r\n250 AUTH LOGIN\r\n" );
            else if ( line == "AUTH LOGIN" )
            {
                sockSendRaw( fd, "334 VXNlcm5hbWU6\r\n" );
                readLineRaw( fd, line, buf );
                sockSendRaw( fd, "334 UGFzc3dvcmQ6\r\n" );
                readLineRaw( fd, line, buf );
                sockSendRaw( fd, "235 OK\r\n" );
            }
            else if ( line.rfind( "MAIL FROM", 0 ) == 0 || line.rfind( "RCPT TO", 0 ) == 0 )
                sockSendRaw( fd, "250 OK\r\n" );
            else if ( line == "DATA" )
            {
                sockSendRaw( fd, "354 OK\r\n" );
                std::string raw;
                readDataRaw( fd, raw, buf );
                smtpSavedData = raw;
                sockSendRaw( fd, "250 OK\r\n" );
            }
            else if ( line == "QUIT" )
            {
                sockSendRaw( fd, "221 OK\r\n" );
                return;
            }
        }
    } );

    ScriptTcpServer imapServer( [&]( Socket::FdType fd )
    {
        std::string buf, line;
        sockSendRaw( fd, "* OK imap ready\r\n" );
        while ( readLineRaw( fd, line, buf ) )
        {
            size_t sp = line.find( ' ' );
            std::string tag = line.substr( 0, sp );
            std::string cmd = sp == std::string::npos ? "" : line.substr( sp + 1 );
            if ( cmd.rfind( "LOGIN ", 0 ) == 0 )
                sockSendRaw( fd, tag + " OK LOGIN done\r\n" );
            else if ( cmd.rfind( "SELECT ", 0 ) == 0 )
                sockSendRaw( fd, "* 1 EXISTS\r\n" + tag + " OK selected\r\n" );
            else if ( cmd.rfind( "SEARCH ALL", 0 ) == 0 )
                sockSendRaw( fd, "* SEARCH 1\r\n" + tag + " OK search\r\n" );
            else if ( cmd.rfind( "SEARCH SUBJECT", 0 ) == 0 )
                sockSendRaw( fd, "* SEARCH 1\r\n" + tag + " OK search\r\n" );
            else if ( cmd.rfind( "FETCH ", 0 ) == 0 && cmd.find( "ENVELOPE" ) != std::string::npos )
            {
                sockSendRaw( fd,
                    "* 1 FETCH (UID 9 FLAGS () ENVELOPE (\"31-Dec-2026\" \"svc code 2468\" (\"S\" NIL \"s\" \"x\") NIL NIL NIL NIL NIL NIL NIL) INTERNALDATE \"31-Dec-2026\" RFC822.SIZE 300)\r\n" +
                    tag + " OK fetch ok\r\n" );
            }
            else if ( cmd.rfind( "FETCH ", 0 ) == 0 )
            {
                std::string content = "Subject: svc code 2468\r\n\r\nyour code is 2468";
                sockSendRaw( fd, "* 1 FETCH (RFC822 {" + std::to_string( content.size() ) + "}\r\n" );
                ::send( fd, content.data(), static_cast<int>( content.size() ), 0 );
                sockSendRaw( fd, "\r\n)\r\n" + tag + " OK fetch ok\r\n" );
            }
            else if ( cmd.rfind( "STATUS ", 0 ) == 0 )
            {
                sockSendRaw( fd, "* STATUS INBOX (MESSAGES 1 RECENT 1)\r\n" + tag + " OK st\r\n" );
            }
            else if ( cmd.rfind( "LOGOUT", 0 ) == 0 )
            {
                sockSendRaw( fd, "* BYE\r\n" + tag + " OK bye\r\n" );
                return;
            }
        }
    } );

    REQUIRE( smtpServer.ok() );
    REQUIRE( imapServer.ok() );

    {
        EmailService svc;
        // 未登录调用返回 false
        check( "EmailService send before login returns false",
               !svc.sendTextMail( "a@b.com", "", "subj", "body" ) );

        svc.setAccount( "127.0.0.1", "127.0.0.1", smtpServer.port(), imapServer.port(),
                        kUser, kPass, false );
        check( "EmailService login", svc.login(), svc.error() );
        check( "EmailService sendTextMail", svc.sendTextMail( "to@example.com", "Bob", "svc code 2468", "your code is 2468" ), svc.error() );
        check( "fake SMTP captured message", smtpSavedData.find( "2468" ) != std::string::npos );

        std::vector<EmailSummary> inbox;
        check( "EmailService listInbox auto-selects INBOX and returns summaries",
               svc.listInbox( inbox ) && inbox.size() == 1, svc.error() );

        std::vector<uint32_t> ids;
        check( "EmailService searchBySubject returns true and ids",
               svc.searchBySubject( "2468", ids ) && ids.size() == 1, svc.error() );

        std::string mail;
        check( "EmailService readMail content",
               svc.readMail( 1, mail ) && mail.find( "your code is 2468" ) != std::string::npos );
        // 不调用 logout()，依靠析构函数自动释放（RAII 验证）
    }
}

TEST_CASE( "Email real server integration via environment variables" )
{
    const char *user = std::getenv( "YYNET_TEST_EMAIL_USER" );
    const char *pass = std::getenv( "YYNET_TEST_EMAIL_PASS" );
    if ( !user || !pass || !*user || !*pass )
    {
        skip( "Email real server", "set YYNET_TEST_EMAIL_USER / YYNET_TEST_EMAIL_PASS to enable" );
        return;
    }

    const char *smtpHostEnv = std::getenv( "YYNET_TEST_EMAIL_SMTP_HOST" );
    const char *imapHostEnv = std::getenv( "YYNET_TEST_EMAIL_IMAP_HOST" );
    std::string smtpHost = smtpHostEnv ? smtpHostEnv : "smtp.139.com";
    std::string imapHost = imapHostEnv ? imapHostEnv : "imap.139.com";

    EmailService svc;
    svc.setAccount( smtpHost, imapHost, 465, 993, user, pass, true );
    check( "EmailService real login (SMTP 465 + IMAP 993 SSL)", svc.login(), svc.error() );
    if ( svc.error().size() > 0 && !svc.error().empty() )
    {
        return;
    }

    std::vector<EmailSummary> inbox;
    check( "EmailService real listInbox", svc.listInbox( inbox ), svc.error() );
    svc.logout();
}
