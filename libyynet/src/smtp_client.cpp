/************************************************************************
* @copyright Copyright (c) 2026
*            All rights reserved.
* **********************************************************************
* @brief   SMTP 客户端实现（RFC 5321）
* @file    smtp_client.cpp
* @author  yongliang.wang (youyuanshanren@163.com)
* @version 0.0.1
* @date    2026-12-10
* **********************************************************************
* @remarks
************************************************************************/
#include "yynet/smtp_client.h"
#include "yynet/email_message.h"

#include <cstring>
#include <iostream>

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

// OpenSSL
#if defined( YYNET_HAVE_OPENSSL )
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif

namespace yynet {

namespace {

// Base64 编码
std::string base64Encode( const std::string& input )
{
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve( ( input.size() + 2 ) / 3 * 4 );
    size_t i = 0;
    while ( i + 2 < input.size() )
    {
        uint32_t val = ( static_cast<unsigned char>( input[ i ] ) << 16 )
                       | ( static_cast<unsigned char>( input[ i + 1 ] ) << 8 )
                       | static_cast<unsigned char>( input[ i + 2 ] );
        out.push_back( tbl[( val >> 18 ) & 0x3F] );
        out.push_back( tbl[( val >> 12 ) & 0x3F] );
        out.push_back( tbl[( val >> 6 ) & 0x3F] );
        out.push_back( tbl[ val & 0x3F] );
        i += 3;
    }
    if ( i < input.size() )
    {
        uint32_t val = static_cast<unsigned char>( input[ i ] ) << 16;
        if ( i + 1 < input.size() )
        {
            val |= static_cast<unsigned char>( input[ i + 1 ] ) << 8;
        }
        out.push_back( tbl[( val >> 18 ) & 0x3F] );
        out.push_back( tbl[( val >> 12 ) & 0x3F] );
        out.push_back( i + 1 < input.size() ? tbl[( val >> 6 ) & 0x3F] : '=' );
        out.push_back( '=' );
    }
    return out;
}

// 设置 socket 超时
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

}  // namespace

SmtpClient::SmtpClient( const std::string& host, uint16_t port, bool useSsl )
    : host_( host )
    , port_( port )
{
    if ( useSsl )
    {
        mode_ = ( port == 465 ) ? ConnectionMode::SslConnection
                                 : ConnectionMode::StartTlsConnection;
    }
    else
    {
        mode_ = ConnectionMode::TcpConnection;
    }
}

SmtpClient::~SmtpClient()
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

bool SmtpClient::connect( int timeoutMs )
{
    error_.clear();

    // DNS 解析
    SocketAddress addr;
    if ( !NetUtil::resolveFirst( host_, addr, port_ ) )
    {
        error_ = "DNS resolution failed: " + host_;
        return false;
    }

    // 创建 TCP socket
    Socket sock( AF_INET, SOCK_STREAM, 0 );
    if ( !sock.isValid() )
    {
        error_ = "socket creation failed";
        return false;
    }
    fd_ = sock.fd();
    setSocketTimeout( fd_, timeoutMs );

    // 连接
    if ( ::connect( fd_, addr.addr(), addr.addrLen() ) < 0 )
    {
        error_ = "connect failed: " + host_;
        return false;
    }

    // SSL 握手
    if ( mode_ == ConnectionMode::SslConnection )
    {
        if ( !sslHandshake() )
        {
            return false;
        }
    }

    // 读取服务器问候（220）
    std::string response;
    if ( !readResponse( response, timeoutMs ) )
    {
        error_ = "no server greeting";
        return false;
    }
    if ( response.size() < 3 || response[ 0 ] != '2' || response[ 1 ] != '2' || response[ 2 ] != '0' )
    {
        error_ = "bad greeting: " + response;
        return false;
    }

    // EHLO
    std::string localHost = "localhost";
    if ( !sendCommand( "EHLO " + localHost, 250 ) )
    {
        return false;
    }

    // STARTTLS
    if ( mode_ == ConnectionMode::StartTlsConnection )
    {
        if ( !sendCommand( "STARTTLS", 220 ) )
        {
            return false;
        }
        if ( !sslHandshake() )
        {
            return false;
        }
        // TLS 握手后需重新 EHLO
        if ( !sendCommand( "EHLO " + localHost, 250 ) )
        {
            return false;
        }
    }

    return true;
}

bool SmtpClient::login( const std::string& username, const std::string& password )
{
    error_.clear();

    // AUTH LOGIN
    if ( !sendCommand( "AUTH LOGIN", 334 ) )
    {
        return false;
    }

    // 发送 base64 用户名
    std::string b64User = base64Encode( username );
    std::string resp;
    if ( !readLine( resp, 10000 ) )
    {
        error_ = "auth username timeout";
        return false;
    }
    if ( resp.size() < 3 || resp[ 0 ] != '3' || resp[ 1 ] != '3' || resp[ 2 ] != '4' )
    {
        error_ = "auth username rejected: " + resp;
        return false;
    }
    std::string cmd = b64User + "\r\n";
    if ( ::send( fd_, cmd.c_str(), cmd.size(), 0 ) < 0 )
    {
        error_ = "send username failed";
        return false;
    }

    // 读取 334 响应
    if ( !readLine( resp, 10000 ) )
    {
        error_ = "auth password timeout";
        return false;
    }
    if ( resp.size() < 3 || resp[ 0 ] != '3' || resp[ 1 ] != '3' || resp[ 2 ] != '4' )
    {
        error_ = "auth password rejected: " + resp;
        return false;
    }

    // 发送 base64 密码
    std::string b64Pass = base64Encode( password );
    cmd = b64Pass + "\r\n";
    if ( ::send( fd_, cmd.c_str(), cmd.size(), 0 ) < 0 )
    {
        error_ = "send password failed";
        return false;
    }

    // 读取 235 响应
    if ( !readLine( resp, 10000 ) )
    {
        error_ = "auth confirm timeout";
        return false;
    }
    if ( resp.size() < 3 || resp[ 0 ] != '2' || resp[ 1 ] != '3' || resp[ 2 ] != '5' )
    {
        error_ = "auth failed: " + resp;
        return false;
    }

    return true;
}

bool SmtpClient::sendMail( const std::string& message )
{
    error_.clear();

    // 从消息中提取发件人（简化：调用方需先设置 MAIL FROM）
    // 这里直接用消息中的 From 头部
    // 实际 SMTP 协议需要 MAIL FROM 命令
    // 为简化实现，我们假设调用方已通过 login 后直接发 DATA
    // 但 RFC 5321 要求 MAIL FROM -> RCPT TO -> DATA

    // 解析 From 头部
    std::string fromLine = "From: ";
    size_t pos = message.find( "From: " );
    if ( pos != std::string::npos )
    {
        size_t end = message.find( "\r\n", pos );
        if ( end != std::string::npos )
        {
            fromLine = message.substr( pos + 6, end - pos - 6 );
            // 提取邮箱地址（尖括号内）
            size_t lt = fromLine.find( '<' );
            size_t gt = fromLine.find( '>' );
            if ( lt != std::string::npos && gt != std::string::npos )
            {
                fromLine = fromLine.substr( lt + 1, gt - lt - 1 );
            }
        }
    }

    // MAIL FROM
    if ( !sendCommand( "MAIL FROM:<" + fromLine + ">", 250 ) )
    {
        return false;
    }

    // 解析 To 头部，提取所有收件人
    std::string toLine;
    size_t toPos = message.find( "To: " );
    if ( toPos != std::string::npos )
    {
        size_t end = message.find( "\r\n", toPos );
        if ( end != std::string::npos )
        {
            toLine = message.substr( toPos + 4, end - toPos - 4 );
        }
    }

    // 提取尖括号内的邮箱地址
    size_t start = 0;
    while ( start < toLine.size() )
    {
        size_t lt = toLine.find( '<', start );
        if ( lt == std::string::npos )
        {
            break;
        }
        size_t gt = toLine.find( '>', lt );
        if ( gt == std::string::npos )
        {
            break;
        }
        std::string email = toLine.substr( lt + 1, gt - lt - 1 );

        if ( !sendCommand( "RCPT TO:<" + email + ">", 250 ) )
        {
            return false;
        }
        start = gt + 1;
    }

    // DATA
    if ( !sendCommand( "DATA", 354 ) )
    {
        return false;
    }

    // 发送消息内容
    // SMTP DATA 结束标记：单独一行 "."
    std::string data = message;
    // 确保以 \r\n.\r\n 结尾
    if ( data.size() >= 2 && data[ data.size() - 2 ] == '\r' && data[ data.size() - 1 ] == '\n' )
    {
        data += ".\r\n";
    }
    else
    {
        data += "\r\n.\r\n";
    }

    if ( ::send( fd_, data.c_str(), data.size(), 0 ) < 0 )
    {
        error_ = "send data failed";
        return false;
    }

    // 读取 250 响应
    std::string resp;
    if ( !readLine( resp, 30000 ) )
    {
        error_ = "data confirm timeout";
        return false;
    }
    if ( resp.size() < 3 || resp[ 0 ] != '2' || resp[ 1 ] != '5' || resp[ 2 ] != '0' )
    {
        error_ = "data rejected: " + resp;
        return false;
    }

    return true;
}

bool SmtpClient::sendMail( const EmailMessage& message )
{
    return sendMail( message.encode() );
}

void SmtpClient::quit()
{
    sendCommand( "QUIT", 221 );
}

const std::string& SmtpClient::error() const
{
    return error_;
}

bool SmtpClient::sendCommand( const std::string& cmd, int expectedCode )
{
    std::string fullCmd = cmd + "\r\n";
    if ( ::send( fd_, fullCmd.c_str(), fullCmd.size(), 0 ) < 0 )
    {
        error_ = "send failed: " + cmd;
        return false;
    }

    std::string resp;
    if ( !readLine( resp, 10000 ) )
    {
        error_ = "timeout: " + cmd;
        return false;
    }

    if ( resp.size() < 3 || resp[ 0 ] != static_cast<char>( '0' + expectedCode / 100 )
         || resp[ 1 ] != static_cast<char>( '0' + ( expectedCode / 10 ) % 10 )
         || resp[ 2 ] != static_cast<char>( '0' + expectedCode % 10 ) )
    {
        error_ = "unexpected response to " + cmd + ": " + resp;
        return false;
    }

    return true;
}

bool SmtpClient::readLine( std::string& line, int /*timeoutMs*/ )
{
    line.clear();
    char buf[ 1024 ];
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

        // 查找 \r\n
        char* crlf = std::strstr( buf, "\r\n" );
        if ( crlf )
        {
            line.assign( buf, crlf - buf );
            // 移动剩余数据到开头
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

bool SmtpClient::readResponse( std::string& response, int timeoutMs )
{
    response.clear();
    std::string line;
    while ( readLine( line, timeoutMs ) )
    {
        response += line + "\r\n";
        // 单行响应（3 位数字后跟空格）或多行响应（3 位数字后跟 '-'）
        if ( line.size() >= 4 && std::isdigit( line[ 0 ] ) && std::isdigit( line[ 1 ] )
             && std::isdigit( line[ 2 ] ) )
        {
            if ( line[ 3 ] == ' ' || line[ 3 ] == '\0' )
            {
                break;
            }
        }
    }
    return !response.empty();
}

bool SmtpClient::sslHandshake()
{
#if defined( YYNET_HAVE_OPENSSL )
    if ( !sslCtx_ )
    {
        sslCtx_ = static_cast<void*>( SSL_CTX_new( TLS_client_method() ) );
        if ( !sslCtx_ )
        {
            error_ = "SSL_CTX_new failed";
            return false;
        }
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

    return true;
#else
    error_ = "SSL not supported (OpenSSL not available)";
    return false;
#endif
}

}  // namespace yynet
