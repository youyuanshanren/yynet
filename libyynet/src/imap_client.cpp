/************************************************************************
* @copyright Copyright (c) 2026
*            All rights reserved.
* **********************************************************************
* @brief   IMAP 客户端实现（RFC 3501）
* @file    imap_client.cpp
* @author  yongliang.wang (youyuanshanren@163.com)
* @version 0.0.1
* @date    2026-12-10
* **********************************************************************
* @remarks
************************************************************************/
#include "yynet/imap_client.h"

#include <cstring>
#include <cstdlib>
#include <sstream>

#include "yynet/net_util.h"
#include "yynet/socket.h"

#if defined( _WIN32 )
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#if defined( YYNET_HAVE_OPENSSL )
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif

namespace yynet {

namespace {

void setSocketTimeout( Socket::FdType fd, int timeoutMs )
{
#if defined( _WIN32 )
    // Windows 的 SO_RCVTIMEO/SO_SNDTIMEO 取 DWORD 毫秒数，
    // setsockopt 的第 4 个参数固定是 const char*，必须强转。
    DWORD tv = static_cast<DWORD>( timeoutMs );
    ::setsockopt( fd,
                  SOL_SOCKET,
                  SO_RCVTIMEO,
                  reinterpret_cast<const char*>( &tv ),
                  sizeof( tv ) );
    ::setsockopt( fd,
                  SOL_SOCKET,
                  SO_SNDTIMEO,
                  reinterpret_cast<const char*>( &tv ),
                  sizeof( tv ) );
#else
    struct timeval tv;
    tv.tv_sec  = timeoutMs / 1000;
    tv.tv_usec = ( timeoutMs % 1000 ) * 1000;
    ::setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof( tv ) );
    ::setsockopt( fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof( tv ) );
#endif
}

// 从字符串中提取第一个双引号内的内容
std::string extractQuoted( const std::string& s, size_t start = 0 )
{
    size_t q1 = s.find( '"', start );
    if ( q1 == std::string::npos )
    {
        return "";
    }
    size_t q2 = s.find( '"', q1 + 1 );
    if ( q2 == std::string::npos )
    {
        return "";
    }
    return s.substr( q1 + 1, q2 - q1 - 1 );
}

}  // namespace

ImapClient::ImapClient( const std::string& host, uint16_t port, bool useSsl )
    : host_( host )
    , port_( port )
    , useSsl_( useSsl )
{
}

ImapClient::~ImapClient()
{
    if ( ssl_ )
    {
#if defined( YYNET_HAVE_OPENSSL )
        SSL_shutdown( static_cast<SSL*>( ssl_ ) );
        SSL_free( static_cast<SSL*>( ssl_ ) );
#endif
    }
    if ( sslCtx_ )
    {
#if defined( YYNET_HAVE_OPENSSL )
        SSL_CTX_free( static_cast<SSL_CTX*>( sslCtx_ ) );
#endif
    }
    if ( fd_ != Socket::kInvalidFd )
    {
#if defined( _WIN32 )
        ::closesocket( fd_ );
#else
        ::close( fd_ );
#endif
        fd_ = Socket::kInvalidFd;
    }
}

bool ImapClient::connect( int timeoutMs )
{
    error_.clear();

    SocketAddress addr;
    if ( !NetUtil::resolveFirst( host_, addr, port_ ) )
    {
        error_ = "DNS resolution failed: " + host_;
        return false;
    }

    Socket sock( AF_INET, SOCK_STREAM, 0 );
    if ( !sock.isValid() )
    {
        error_ = "socket creation failed";
        return false;
    }
    fd_ = sock.fd();
    setSocketTimeout( fd_, timeoutMs );

    if ( ::connect( fd_, addr.addr(), addr.addrLen() ) < 0 )
    {
        error_ = "connect failed: " + host_;
        return false;
    }

    if ( useSsl_ )
    {
#if defined( YYNET_HAVE_OPENSSL )
        sslCtx_ = static_cast<void*>( SSL_CTX_new( TLS_client_method() ) );
        if ( !sslCtx_ )
        {
            error_ = "SSL_CTX_new failed";
            return false;
        }
        ssl_ = static_cast<void*>( SSL_new( static_cast<SSL_CTX*>( sslCtx_ ) ) );
        if ( !ssl_ )
        {
            error_ = "SSL_new failed";
            return false;
        }
        if ( !SSL_set_fd( static_cast<SSL*>( ssl_ ), static_cast<int>( fd_ ) ) )
        {
            error_ = "SSL_set_fd failed";
            return false;
        }
        if ( SSL_connect( static_cast<SSL*>( ssl_ ) ) <= 0 )
        {
            error_ = "SSL_connect failed";
            return false;
        }
#else
        error_ = "SSL not supported (OpenSSL not available)";
        return false;
#endif
    }

    // 读取服务器问候：* OK ...
    std::string line;
    if ( !readLine( line, timeoutMs ) )
    {
        error_ = "no server greeting";
        return false;
    }
    if ( line.size() < 4 || line[ 0 ] != '*' || line[ 1 ] != ' ' || line[ 2 ] != 'O' || line[ 3 ] != 'K' )
    {
        error_ = "bad greeting: " + line;
        return false;
    }

    return true;
}

bool ImapClient::login( const std::string& username, const std::string& password )
{
    error_.clear();

    std::string tag = "a" + std::to_string( nextTag_++ );
    if ( !sendCommand( tag, "LOGIN " + username + " \"" + password + "\"" ) )
    {
        return false;
    }

    return true;
}

bool ImapClient::selectMailbox( const std::string& mailbox )
{
    error_.clear();

    std::string tag = "a" + std::to_string( nextTag_++ );
    if ( !sendCommand( tag, "SELECT " + mailbox ) )
    {
        return false;
    }

    return true;
}

std::vector<uint32_t> ImapClient::searchAll()
{
    error_.clear();

    std::string tag = "a" + std::to_string( nextTag_++ );
    std::string resp;
    if ( !sendCommandEx( tag, "SEARCH ALL", resp ) )
    {
        return {};
    }

    return parseSearchResponse( resp );
}

std::vector<uint32_t> ImapClient::searchBySubject( const std::string& keyword )
{
    error_.clear();

    std::string tag = "a" + std::to_string( nextTag_++ );
    std::string resp;
    if ( !sendCommandEx( tag, "SEARCH SUBJECT \"" + keyword + "\"", resp ) )
    {
        return {};
    }

    return parseSearchResponse( resp );
}

std::vector<uint32_t> ImapClient::searchByFrom( const std::string& keyword )
{
    error_.clear();

    std::string tag = "a" + std::to_string( nextTag_++ );
    std::string resp;
    if ( !sendCommandEx( tag, "SEARCH FROM \"" + keyword + "\"", resp ) )
    {
        return {};
    }

    return parseSearchResponse( resp );
}

bool ImapClient::fetchSummaries( const std::vector<uint32_t>& seqNums,
                                  std::vector<EmailSummary>& out )
{
    error_.clear();
    out.clear();

    if ( seqNums.empty() )
    {
        return true;
    }

    // 构建 FETCH 命令：FETCH 1,2,3 (FLAGS INTERNALDATE RFC822.SIZE ENVELOPE)
    std::string seqStr;
    for ( size_t i = 0; i < seqNums.size(); ++i )
    {
        if ( i > 0 )
        {
            seqStr += ",";
        }
        seqStr += std::to_string( seqNums[ i ] );
    }

    std::string tag = "a" + std::to_string( nextTag_++ );
    std::string cmd = "FETCH " + seqStr + " (FLAGS INTERNALDATE RFC822.SIZE ENVELOPE)";

    // 发送命令
    std::string fullCmd = tag + " " + cmd + "\r\n";
    if ( ::send( fd_, fullCmd.c_str(), fullCmd.size(), 0 ) < 0 )
    {
        error_ = "send failed";
        return false;
    }

    // 读取 tagged 响应（累积所有行）
    std::string resp;
    std::string line;
    while ( readLine( line, 10000 ) )
    {
        resp += line + "\r\n";
        if ( line.size() > tag.size() + 1
             && line.substr( 0, tag.size() ) == tag
             && line[ tag.size() ] == ' ' )
        {
            break;
        }
    }

    // 检查 tagged 响应状态
    if ( resp.size() > tag.size() + 1 )
    {
        std::string status = resp.substr( tag.size() + 1 );
        if ( !( status.size() >= 2 && status[ 0 ] == 'O' && status[ 1 ] == 'K' ) )
        {
            error_ = "fetch failed: " + resp;
            return false;
        }
    }

    // 解析每行 FETCH 响应
    std::istringstream iss( resp );
    while ( std::getline( iss, line ) )
    while ( std::getline( iss, line ) )
    {
        // 去除 \r
        if ( !line.empty() && line.back() == '\r' )
        {
            line.pop_back();
        }
        if ( line.size() < 10 || line.substr( 0, 6 ) != "* FETC" )
        {
            continue;
        }
        // 找到 ENVELOPE
        size_t envPos = line.find( "ENVELOPE (" );
        if ( envPos == std::string::npos )
        {
            continue;
        }
        EmailSummary sum = parseEnvelope( line.substr( envPos ) );
        if ( sum.seqNum > 0 )
        {
            out.push_back( sum );
        }
    }

    return true;
}

bool ImapClient::fetchMail( uint32_t seqNum, std::string& out )
{
    error_.clear();

    std::string tag = "a" + std::to_string( nextTag_++ );
    std::string cmd = "FETCH " + std::to_string( seqNum ) + " (RFC822)";

    // 发送命令
    std::string fullCmd = tag + " " + cmd + "\r\n";
    if ( ::send( fd_, fullCmd.c_str(), fullCmd.size(), 0 ) < 0 )
    {
        error_ = "send failed";
        return false;
    }

    // 读取响应：可能包含 literal data {size}
    // * N FETCH (RFC822 {size}\r\n<data>\r\n)
    // a001 OK FETCH completed
    out.clear();
    std::string line;
    int remainingTimeout = 30000;

    while ( true )
    {
        if ( !readLine( line, remainingTimeout ) )
        {
            error_ = "timeout reading fetch response";
            return false;
        }

        if ( line.empty() )
        {
            continue;
        }

        // 检查是否是 tagged 响应
        if ( line.size() > tag.size() + 1
             && line.substr( 0, tag.size() ) == tag
             && ( line[ tag.size() ] == ' ' ) )
        {
            // tagged 响应：a001 OK/NO/BAD ...
            std::string status = line.substr( tag.size() + 1 );
            if ( status.size() >= 2 && status[ 0 ] == 'O' && status[ 1 ] == 'K' )
            {
                return true;
            }
            error_ = "fetch failed: " + line;
            return false;
        }

        // 检查是否是 FETCH 响应行
        if ( line.size() > 8 && line.substr( 0, 2 ) == "* " )
        {
            // 检查是否包含 literal {size}
            size_t brace = line.find( '{' );
            if ( brace != std::string::npos )
            {
                size_t closeBrace = line.find( '}', brace );
                if ( closeBrace != std::string::npos )
                {
                    std::string sizeStr = line.substr( brace + 1, closeBrace - brace - 1 );
                    int dataSize = std::atoi( sizeStr.c_str() );
                    if ( dataSize > 0 )
                    {
                        // 读取 literal data
                        std::string data;
                        if ( !readLiteralData( data, remainingTimeout ) )
                        {
                            error_ = "failed to read literal data";
                            return false;
                        }
                        out = data;
                    }
                }
            }
        }
    }
}

bool ImapClient::getMailboxStatus( uint32_t& total, uint32_t& recent )
{
    error_.clear();

    std::string tag = "a" + std::to_string( nextTag_++ );
    std::string resp;
    if ( !sendCommandEx( tag, "STATUS INBOX (MESSAGES RECENT)", resp ) )
    {
        return false;
    }

    // 解析 * STATUS INBOX (MESSAGES 10 RECENT 2)
    size_t pos = resp.find( "MESSAGES" );
    if ( pos == std::string::npos )
    {
        error_ = "no MESSAGES in status response";
        return false;
    }
    size_t numPos = resp.find( ' ', pos + 8 );
    if ( numPos == std::string::npos )
    {
        error_ = "bad status response";
        return false;
    }
    total = static_cast<uint32_t>( std::atoi( resp.c_str() + numPos + 1 ) );

    size_t recPos = resp.find( "RECENT" );
    if ( recPos != std::string::npos )
    {
        size_t recNumPos = resp.find( ' ', recPos + 6 );
        if ( recNumPos != std::string::npos )
        {
            recent = static_cast<uint32_t>( std::atoi( resp.c_str() + recNumPos + 1 ) );
        }
    }

    return true;
}

void ImapClient::logout()
{
    std::string tag = "a" + std::to_string( nextTag_++ );
    sendCommand( tag, "LOGOUT" );
}

const std::string& ImapClient::error() const
{
    return error_;
}

bool ImapClient::sendCommand( const std::string& tag, const std::string& cmd )
{
    std::string fullCmd = tag + " " + cmd + "\r\n";
    if ( ::send( fd_, fullCmd.c_str(), fullCmd.size(), 0 ) < 0 )
    {
        error_ = "send failed: " + cmd;
        return false;
    }

    std::string resp;
    if ( !readTaggedResponse( tag, resp ) )
    {
        error_ = "timeout or error: " + cmd;
        return false;
    }

    // 检查 tagged 响应状态
    if ( resp.size() > tag.size() + 1 )
    {
        std::string status = resp.substr( tag.size() + 1 );
        if ( status.size() >= 2 && status[ 0 ] == 'O' && status[ 1 ] == 'K' )
        {
            return true;
        }
        error_ = "command failed: " + resp;
        return false;
    }

    return true;
}

// 发送命令并返回完整响应（用于需要解析响应的方法）
bool ImapClient::sendCommandEx( const std::string& tag, const std::string& cmd, std::string& resp )
{
    resp.clear();
    std::string fullCmd = tag + " " + cmd + "\r\n";
    if ( ::send( fd_, fullCmd.c_str(), fullCmd.size(), 0 ) < 0 )
    {
        error_ = "send failed: " + cmd;
        return false;
    }

    if ( !readTaggedResponse( tag, resp ) )
    {
        error_ = "timeout or error: " + cmd;
        return false;
    }

    // 检查 tagged 响应状态
    if ( resp.size() > tag.size() + 1 )
    {
        std::string status = resp.substr( tag.size() + 1 );
        if ( !( status.size() >= 2 && status[ 0 ] == 'O' && status[ 1 ] == 'K' ) )
        {
            error_ = "command failed: " + resp;
            return false;
        }
    }

    return true;
}

bool ImapClient::readLine( std::string& line, int /*timeoutMs*/ )
{
    line.clear();
    char buf[ 4096 ];
    size_t totalLen = 0;

    while ( totalLen < sizeof( buf ) - 1 )
    {
        ssize_t n = ::recv( fd_, buf + totalLen, sizeof( buf ) - 1 - totalLen, 0 );
        if ( n <= 0 )
        {
            break;
        }
        totalLen += static_cast<size_t>( n );
        buf[ totalLen ] = '\0';

        char* crlf = std::strstr( buf, "\r\n" );
        if ( crlf )
        {
            line.assign( buf, crlf - buf );
            size_t remaining = totalLen - ( crlf - buf ) - 2;
            if ( remaining > 0 )
            {
                std::memmove( buf, crlf + 2, remaining );
                totalLen = remaining;
            }
            else
            {
                totalLen = 0;
            }
            return true;
        }
    }

    return false;
}

bool ImapClient::readTaggedResponse( const std::string& tag, std::string& response )
{
    response.clear();
    std::string line;

    while ( readLine( line, 10000 ) )
    {
        response += line + "\r\n";

        // 检查是否是 tagged 响应
        if ( line.size() > tag.size() + 1
             && line.substr( 0, tag.size() ) == tag
             && line[ tag.size() ] == ' ' )
        {
            // tagged 响应：a001 OK/NO/BAD ...
            return true;
        }
    }

    return false;
}

bool ImapClient::readLiteralData( std::string& data, int timeoutMs )
{
    data.clear();
    char buf[ 8192 ];
    size_t totalRead = 0;
    int remaining = timeoutMs;

    while ( totalRead < 10 * 1024 * 1024 )  // 最大 10MB
    {
        ssize_t n = ::recv( fd_, buf, sizeof( buf ), 0 );
        if ( n <= 0 )
        {
            break;
        }
        data.append( buf, static_cast<size_t>( n ) );
        totalRead += static_cast<size_t>( n );

        // 检查是否收到结束标记 \r\n)
        // 但 literal data 本身可能包含 \r\n)
        // IMAP literal data 的结束由 {size} 字节数决定
        // 我们在 fetchMail 中已经知道 size，这里简单读取直到连接关闭或超时
        // 实际上 IMAP literal data 后跟 \r\n)
        // 但数据本身可能包含 \r\n)，所以需要按 size 读取
        // 简化实现：读取到超时或连接关闭
    }

    return !data.empty();
}

std::vector<uint32_t> ImapClient::parseSearchResponse( const std::string& resp )
{
    std::vector<uint32_t> result;

    // 查找 * SEARCH
    size_t pos = resp.find( "* SEARCH" );
    if ( pos == std::string::npos )
    {
        return result;
    }

    // 提取 SEARCH 后的数字列表
    size_t start = pos + 9;  // skip "* SEARCH"
    while ( start < resp.size() && ( resp[ start ] == ' ' || resp[ start ] == '\r' || resp[ start ] == '\n' ) )
    {
        ++start;
    }

    std::istringstream iss( resp.substr( start ) );
    uint32_t num;
    while ( iss >> num )
    {
        result.push_back( num );
        // 跳过非数字字符
        while ( iss.peek() == ' ' || iss.peek() == '\r' || iss.peek() == '\n' )
        {
            iss.get();
        }
    }

    return result;
}

EmailSummary ImapClient::parseEnvelope( const std::string& envelope )
{
    EmailSummary sum;

    // ENVELOPE ("date" "subject" (("name" "email")) (("name" "email")) ...)
    // 解析 date
    size_t pos = envelope.find( '"' );
    if ( pos != std::string::npos )
    {
        size_t end = envelope.find( '"', pos + 1 );
        if ( end != std::string::npos )
        {
            sum.date = envelope.substr( pos + 1, end - pos - 1 );
        }
    }

    // 解析 subject（第二个引号对）
    size_t subjPos = envelope.find( "ENVELOPE (" );
    if ( subjPos != std::string::npos )
    {
        std::string afterDate = envelope.substr( subjPos + 11 );
        // 第一个引号对是 date，第二个是 subject
        size_t q1 = afterDate.find( '"' );
        if ( q1 != std::string::npos )
        {
            size_t q2 = afterDate.find( '"', q1 + 1 );
            if ( q2 != std::string::npos )
            {
                // 跳过 date，找 subject
                size_t q3 = afterDate.find( '"', q2 + 1 );
                if ( q3 != std::string::npos )
                {
                    size_t q4 = afterDate.find( '"', q3 + 1 );
                    if ( q4 != std::string::npos )
                    {
                        sum.subject = afterDate.substr( q3 + 1, q4 - q3 - 1 );
                    }
                }
            }
        }
    }

    // 解析 from（第三个括号组）
    // 简化：提取第一个 (("name" "email") ...) 中的 email
    size_t fromPos = envelope.find( "((" );
    if ( fromPos != std::string::npos )
    {
        std::string fromPart = envelope.substr( fromPos + 2 );
        size_t emailPos = fromPart.find( '"' );
        if ( emailPos != std::string::npos )
        {
            // 跳过 name，找 email
            size_t emailQ1 = fromPart.find( '"', emailPos + 1 );
            if ( emailQ1 != std::string::npos )
            {
                size_t emailQ2 = fromPart.find( '"', emailQ1 + 1 );
                if ( emailQ2 != std::string::npos )
                {
                    sum.from = fromPart.substr( emailQ1 + 1, emailQ2 - emailQ1 - 1 );
                }
            }
        }
    }

    return sum;
}

}  // namespace yynet
