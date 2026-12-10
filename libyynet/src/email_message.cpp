/************************************************************************
* @copyright Copyright (c) 2026
*            All rights reserved.
* **********************************************************************
* @brief   MIME 邮件消息构建器实现
* @file    email_message.cpp
* @author  yongliang.wang (youyuanshanren@163.com)
* @version 0.0.1
* @date    2026-12-10
* **********************************************************************
* @remarks
************************************************************************/
#include "yynet/email_message.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace yynet {

namespace {

// RFC 2045 编码头字段（显示名含非 ASCII 时用 encoded-word）
std::string encodeHeader( const std::string& value )
{
    // 纯 ASCII 直接返回
    bool allAscii = true;
    for ( unsigned char c : value )
    {
        if ( c > 127 )
        {
            allAscii = false;
            break;
        }
    }
    if ( allAscii )
    {
        return value;
    }
    // 含非 ASCII：用 UTF-8 Base64 编码为 encoded-word
    // =?UTF-8?B?<base64>?=
    // 简化实现：直接用 UTF-8 字节做 Base64
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string b64;
    int val = 0, valb = -6;
    for ( unsigned char c : value )
    {
        val = ( val << 8 ) + c;
        valb += 8;
        while ( valb >= 0 )
        {
            b64.push_back( tbl[( val >> valb ) & 0x3F] );
            valb -= 6;
        }
    }
    if ( valb > -6 )
    {
        b64.push_back( tbl[( ( val << 8 ) >> ( valb + 8 ) ) & 0x3F] );
    }
    while ( b64.size() % 4 )
    {
        b64.push_back( '=' );
    }
    return "=?UTF-8?B?" + b64 + "?=";
}

// RFC 2045 编码正文（Quoted-Printable 简化版：仅对非 ASCII 做 =XX 编码）
std::string encodeQuotedPrintable( const std::string& text )
{
    std::string out;
    out.reserve( text.size() );
    for ( unsigned char c : text )
    {
        if ( c == '\r' || c == '\n' )
        {
            out.push_back( static_cast<char>( c ) );
        }
        else if ( c < 32 || c > 126 || c == '=' )
        {
            char buf[ 4 ];
            std::snprintf( buf, sizeof( buf ), "=%02X", c );
            out += buf;
        }
        else
        {
            out.push_back( static_cast<char>( c ) );
        }
    }
    return out;
}

// 生成 boundary 字符串
std::string generateBoundary()
{
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string s;
    s.reserve( 40 );
    for ( int i = 0; i < 32; ++i )
    {
        s.push_back( hex[ static_cast<unsigned>( std::rand() ) % 16 ] );
    }
    return s;
}

// 生成 MIME 多部分头部
std::string multipartHeader( const std::string& boundary, const std::string& subType )
{
    std::ostringstream os;
    os << "Content-Type: multipart/" << subType << "; boundary=\"" << boundary << "\"\r\n";
    return os.str();
}

// 生成 MIME 头部行
std::string headerLine( const std::string& name, const std::string& value )
{
    return name + ": " + value + "\r\n";
}

}  // namespace

void EmailMessage::setSender( const std::string& email, const std::string& name )
{
    senderEmail_ = email;
    senderName_  = name;
}

void EmailMessage::addRecipient( const std::string& email, const std::string& name )
{
    recipients_.emplace_back( email, name );
}

void EmailMessage::setSubject( const std::string& subject )
{
    subject_ = subject;
}

void EmailMessage::setTextBody( const std::string& body )
{
    textBody_ = body;
    htmlBody_.clear();
}

void EmailMessage::setHtmlBody( const std::string& body )
{
    htmlBody_ = body;
    // 保留 textBody_ 用于 multipart/alternative
}

void EmailMessage::addAttachment( const std::string& filename,
                                  const std::vector<uint8_t>& data,
                                  const std::string& mimeType )
{
    EmailAttachment att;
    att.filename = filename;
    att.mimeType = mimeType;
    att.data     = data;
    attachments_.push_back( std::move( att ) );
}

std::string EmailMessage::encode() const
{
    std::ostringstream os;

    // ---- 头部 ----
    // From
    if ( senderName_.empty() )
    {
        os << headerLine( "From", "<" + senderEmail_ + ">" );
    }
    else
    {
        os << headerLine( "From", encodeHeader( senderName_ ) + " <" + senderEmail_ + ">" );
    }

    // To
    std::string toStr;
    for ( auto& r : recipients_ )
    {
        if ( !toStr.empty() )
        {
            toStr += ", ";
        }
        if ( r.second.empty() )
        {
            toStr += "<" + r.first + ">";
        }
        else
        {
            toStr += encodeHeader( r.second ) + " <" + r.first + ">";
        }
    }
    os << headerLine( "To", toStr );

    // Subject
    os << headerLine( "Subject", encodeHeader( subject_ ) );

    // MIME-Version
    os << headerLine( "MIME-Version", "1.0" );

    // ---- 正文 ----
    bool hasAttachments = !attachments_.empty();
    bool hasHtml        = !htmlBody_.empty();
    bool hasText        = !textBody_.empty();

    if ( !hasAttachments )
    {
        // 无附件：简单正文
        if ( hasHtml && !hasText )
        {
            // 仅 HTML
            os << headerLine( "Content-Type", "text/html; charset=UTF-8" );
            os << headerLine( "Content-Transfer-Encoding", "quoted-printable" );
            os << "\r\n";
            os << encodeQuotedPrintable( htmlBody_ );
        }
        else if ( hasText && !hasHtml )
        {
            // 仅纯文本
            os << headerLine( "Content-Type", "text/plain; charset=UTF-8" );
            os << headerLine( "Content-Transfer-Encoding", "quoted-printable" );
            os << "\r\n";
            os << encodeQuotedPrintable( textBody_ );
        }
        else if ( hasText && hasHtml )
        {
            // 纯文本 + HTML：multipart/alternative
            std::string bnd = generateBoundary();
            os << multipartHeader( bnd, "alternative" );
            os << "\r\n";
            os << "--" << bnd << "\r\n";
            os << headerLine( "Content-Type", "text/plain; charset=UTF-8" );
            os << headerLine( "Content-Transfer-Encoding", "quoted-printable" );
            os << "\r\n";
            os << encodeQuotedPrintable( textBody_ ) << "\r\n";
            os << "--" << bnd << "\r\n";
            os << headerLine( "Content-Type", "text/html; charset=UTF-8" );
            os << headerLine( "Content-Transfer-Encoding", "quoted-printable" );
            os << "\r\n";
            os << encodeQuotedPrintable( htmlBody_ ) << "\r\n";
            os << "--" << bnd << "--\r\n";
        }
        else
        {
            os << "\r\n";
        }
    }
    else
    {
        // 有附件：multipart/mixed
        // 正文部分（multipart/alternative 或简单正文）
        std::string mixedBnd = generateBoundary();
        os << multipartHeader( mixedBnd, "mixed" );
        os << "\r\n";

        // 正文子部分
        std::string altBnd = generateBoundary();
        if ( hasText && hasHtml )
        {
            // 正文用 multipart/alternative
            os << "--" << mixedBnd << "\r\n";
            os << multipartHeader( altBnd, "alternative" );
            os << "\r\n";
            os << "--" << altBnd << "\r\n";
            os << headerLine( "Content-Type", "text/plain; charset=UTF-8" );
            os << headerLine( "Content-Transfer-Encoding", "quoted-printable" );
            os << "\r\n";
            os << encodeQuotedPrintable( textBody_ ) << "\r\n";
            os << "--" << altBnd << "\r\n";
            os << headerLine( "Content-Type", "text/html; charset=UTF-8" );
            os << headerLine( "Content-Transfer-Encoding", "quoted-printable" );
            os << "\r\n";
            os << encodeQuotedPrintable( htmlBody_ ) << "\r\n";
            os << "--" << altBnd << "--\r\n";
        }
        else if ( hasHtml )
        {
            os << "--" << mixedBnd << "\r\n";
            os << headerLine( "Content-Type", "text/html; charset=UTF-8" );
            os << headerLine( "Content-Transfer-Encoding", "quoted-printable" );
            os << "\r\n";
            os << encodeQuotedPrintable( htmlBody_ ) << "\r\n";
        }
        else
        {
            os << "--" << mixedBnd << "\r\n";
            os << headerLine( "Content-Type", "text/plain; charset=UTF-8" );
            os << headerLine( "Content-Transfer-Encoding", "quoted-printable" );
            os << "\r\n";
            os << encodeQuotedPrintable( textBody_ ) << "\r\n";
        }

        // 附件子部分
        for ( auto& att : attachments_ )
        {
            os << "--" << mixedBnd << "\r\n";
            os << headerLine( "Content-Type", att.mimeType + "; name=\"" + att.filename + "\"" );
            os << headerLine( "Content-Transfer-Encoding", "base64" );
            os << headerLine( "Content-Disposition", "attachment; filename=\"" + att.filename + "\"" );
            os << "\r\n";

            // Base64 编码附件数据
            static const char b64tbl[] =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string b64data;
            b64data.reserve( ( att.data.size() + 2 ) / 3 * 4 );
            size_t i = 0;
            while ( i + 2 < att.data.size() )
            {
                uint32_t val = ( static_cast<uint32_t>( att.data[ i ] ) << 16 )
                               | ( static_cast<uint32_t>( att.data[ i + 1 ] ) << 8 )
                               | static_cast<uint32_t>( att.data[ i + 2 ] );
                b64data.push_back( b64tbl[( val >> 18 ) & 0x3F] );
                b64data.push_back( b64tbl[( val >> 12 ) & 0x3F] );
                b64data.push_back( b64tbl[( val >> 6 ) & 0x3F] );
                b64data.push_back( b64tbl[ val & 0x3F] );
                i += 3;
            }
            if ( i < att.data.size() )
            {
                uint32_t val = static_cast<uint32_t>( att.data[ i ] ) << 16;
                if ( i + 1 < att.data.size() )
                {
                    val |= static_cast<uint32_t>( att.data[ i + 1 ] ) << 8;
                }
                b64data.push_back( b64tbl[( val >> 18 ) & 0x3F] );
                b64data.push_back( b64tbl[( val >> 12 ) & 0x3F] );
                b64data.push_back( i + 1 < att.data.size() ? b64tbl[( val >> 6 ) & 0x3F] : '=' );
                b64data.push_back( '=' );
            }

            // 76 字符换行
            for ( size_t j = 0; j < b64data.size(); j += 76 )
            {
                os << b64data.substr( j, 76 ) << "\r\n";
            }
        }

        os << "--" << mixedBnd << "--\r\n";
    }

    return os.str();
}

}  // namespace yynet
