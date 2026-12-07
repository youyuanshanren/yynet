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
#include <vector>

namespace yynet {

// ---- 工具：base64 / SHA1 ----
namespace {

static const char kBase64Chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64Encode( const std::string& in )
{
    std::string out;
    out.reserve( ( in.size() + 2 ) / 3 * 4 );
    for ( size_t i = 0; i < in.size(); i += 3 )
    {
        uint32_t n = ( static_cast<uint8_t>( in[ i ] ) << 16 );
        if ( i + 1 < in.size() )
        {
            n |= ( static_cast<uint8_t>( in[ i + 1 ] ) << 8 );
        }
        if ( i + 2 < in.size() )
        {
            n |= static_cast<uint8_t>( in[ i + 2 ] );
        }

        out += kBase64Chars[ ( n >> 18 ) & 0x3F ];
        out += kBase64Chars[ ( n >> 12 ) & 0x3F ];
        out += ( i + 1 < in.size() ) ? kBase64Chars[ ( n >> 6 ) & 0x3F ] : '=';
        out += ( i + 2 < in.size() ) ? kBase64Chars[ n & 0x3F ] : '=';
    }
    return out;
}

// 简易 SHA-1（20 字节）
std::array<uint8_t, 20> sha1( const std::string& input )
{
    uint32_t h0 = 0x67452301;
    uint32_t h1 = 0xEFCDAB89;
    uint32_t h2 = 0x98BADCFE;
    uint32_t h3 = 0x10325476;
    uint32_t h4 = 0xC3D2E1F0;

    auto leftRotate = []( uint32_t v, int n )
    { return ( v << n ) | ( v >> ( 32 - n ) ); };

    size_t origLen = input.size();

    // 构造消息块：input + 0x80 + 补零 + 8 字节原始 bit 长度
    std::vector<uint8_t> msg( input.begin(), input.end() );
    msg.push_back( 0x80 );
    while ( ( msg.size() + 8 ) % 64 != 0 )
    {
        msg.push_back( 0 );
    }

    uint64_t bitLen = static_cast<uint64_t>( origLen ) * 8;
    for ( int i = 7; i >= 0; --i )
    {
        msg.push_back( static_cast<uint8_t>( bitLen >> ( i * 8 ) ) );
    }

    for ( size_t chunk = 0; chunk < msg.size(); chunk += 64 )
    {
        uint32_t w[ 80 ];
        for ( int i = 0; i < 16; ++i )
        {
            size_t j = chunk + i * 4;
            w[ i ]   = ( static_cast<uint32_t>( msg[ j ] ) << 24 )
                       | ( static_cast<uint32_t>( msg[ j + 1 ] ) << 16 )
                       | ( static_cast<uint32_t>( msg[ j + 2 ] ) << 8 )
                       | ( static_cast<uint32_t>( msg[ j + 3 ] ) );
        }
        for ( int i = 16; i < 80; ++i )
        {
            w[ i ] = leftRotate(
                w[ i - 3 ] ^ w[ i - 8 ] ^ w[ i - 14 ] ^ w[ i - 16 ], 1 );
        }

        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for ( int i = 0; i < 80; ++i )
        {
            uint32_t f, k;
            if ( i < 20 )
            {
                f = ( b & c ) | ( ( ~b ) & d );
                k = 0x5A827999;
            }
            else if ( i < 40 )
            {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            }
            else if ( i < 60 )
            {
                f = ( b & c ) | ( b & d ) | ( c & d );
                k = 0x8F1BBCDC;
            }
            else
            {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }

            uint32_t temp = leftRotate( a, 5 ) + f + e + k + w[ i ];
            e             = d;
            d             = c;
            c             = leftRotate( b, 30 );
            b             = a;
            a             = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::array<uint8_t, 20> out;
    uint32_t hh[ 5 ] = { h0, h1, h2, h3, h4 };
    for ( int i = 0; i < 5; ++i )
    {
        out[ i * 4 + 0 ] = ( hh[ i ] >> 24 ) & 0xFF;
        out[ i * 4 + 1 ] = ( hh[ i ] >> 16 ) & 0xFF;
        out[ i * 4 + 2 ] = ( hh[ i ] >> 8 ) & 0xFF;
        out[ i * 4 + 3 ] = ( hh[ i ] ) & 0xFF;
    }
    return out;
}

std::string generateKey16()
{
    static thread_local std::mt19937 rng( std::random_device {}() );
    static std::uniform_int_distribution<int> dist( 0, 255 );
    std::string out( 16, '\0' );
    for ( auto& c : out )
    {
        c = static_cast<char>( dist( rng ) );
    }
    return out;
}

std::string generateSecWebSocketKey()
{
    return base64Encode( generateKey16() );
}

// ---- 帧结构辅助 ----
uint8_t makeMaskByte()
{
    static thread_local std::mt19937 rng( std::random_device {}() );
    static std::uniform_int_distribution<int> dist( 0, 255 );
    return static_cast<uint8_t>( dist( rng ) );
}

}  // namespace

// ===== WsConnection =====

WsConnection::WsConnection( TcpConnection::Ptr tcp )
    : tcp_( std::move( tcp ) )
{
    // 原始 TCP 的 message 回调被我们抢走；握手未完成前数据暂存 handshakeBuf_
    if ( tcp_ )
    {
        tcp_->setMessageCallback(
            [ this ]( TcpConnection::Ptr /*c*/, const Buffer& buf )
            {
                this->onTcpMessage_( nullptr, buf );  // 走自己的缓冲处理
            } );
    }
}

WsConnection::~WsConnection() = default;

// ---- 握手：服务端 ----

bool WsConnection::doServerHandshake()
{
    // 必须拿到完整的 HTTP 头（以空行 \r\n\r\n 结束）
    size_t avail = handshakeBuf_.readableBytes();
    if ( avail == 0 )
    {
        return false;
    }

    std::string data( handshakeBuf_.peek(), avail );
    size_t hdrEnd = data.find( "\r\n\r\n" );
    if ( hdrEnd == std::string::npos )
    {
        return false;  // 头还没收全
    }

    std::string head = data.substr( 0, hdrEnd );
    handshakeBuf_.retrieve( hdrEnd + 4 );

    std::string key;
    bool isUpgrade = false;
    std::istringstream iss( head );
    std::string line;
    auto toLower = []( std::string s )
    {
        std::transform( s.begin(),
                        s.end(),
                        s.begin(),
                        []( unsigned char c )
                        { return static_cast<char>( std::tolower( c ) ); } );
        return s;
    };

    while ( std::getline( iss, line ) )
    {
        if ( !line.empty() && line.back() == '\r' )
        {
            line.pop_back();
        }
        if ( line.empty() )
        {
            break;
        }

        auto pos = line.find( ':' );
        if ( pos == std::string::npos )
        {
            continue;  // 请求行跳过
        }

        std::string h = toLower( line.substr( 0, pos ) );
        std::string v = line.substr( pos + 1 );
        while ( !v.empty() && v[ 0 ] == ' ' )
        {
            v.erase( 0, 1 );
        }

        if ( h == "upgrade" )
        {
            if ( toLower( v ).find( "websocket" ) != std::string::npos )
            {
                isUpgrade = true;
            }
        }
        else if ( h == "sec-websocket-key" )
        {
            key = v;
        }
    }

    if ( !isUpgrade || key.empty() )
    {
        tcp_->send( "HTTP/1.1 400 Bad Request\r\n\r\n" );
        tcp_->close();
        return false;
    }

    // Sec-WebSocket-Accept = base64( sha1(key + GUID) )
    static const std::string kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    auto digest                    = sha1( key + kGuid );
    std::string acceptB64 =
        base64Encode( std::string( digest.begin(), digest.end() ) );

    std::stringstream ss;
    ss << "HTTP/1.1 101 Switching Protocols\r\n"
       << "Upgrade: websocket\r\n"
       << "Connection: Upgrade\r\n"
       << "Sec-WebSocket-Accept: " << acceptB64 << "\r\n"
       << "\r\n";
    tcp_->send( ss.str() );

    handshaked_ = true;

    // 握手包里可能已经带上了帧数据，继续交给帧解析
    while ( handshakeBuf_.readableBytes() > 0 )
    {
        std::vector<std::pair<Opcode, std::string>> frames;
        size_t consumed = 0;
        size_t n        = parseFrames_( handshakeBuf_, frames, consumed );
        handshakeBuf_.retrieve( consumed );
        for ( auto& [ op, payload ] : frames )
        {
            if ( ( op == Opcode::Text || op == Opcode::Binary ) && msgCb_ )
            {
                msgCb_( shared_from_this(), op, payload );
            }
        }
        if ( n == 0 )
        {
            break;
        }
    }
    return true;
}

// ---- 握手：客户端（解析 101 响应）----

bool WsConnection::doClientHandshakeResponse_()
{
    size_t avail = handshakeBuf_.readableBytes();
    if ( avail == 0 )
    {
        return false;
    }

    std::string data( handshakeBuf_.peek(), avail );
    size_t hdrEnd = data.find( "\r\n\r\n" );
    if ( hdrEnd == std::string::npos )
    {
        return false;
    }

    std::string head = data.substr( 0, hdrEnd );
    handshakeBuf_.retrieve( hdrEnd + 4 );

    // 第一行应为 HTTP/1.1 101 Switching Protocols
    size_t eol         = head.find( "\r\n" );
    std::string status = ( eol == std::string::npos ) ? head
                                                      : head.substr( 0, eol );
    if ( status.find( "101" ) == std::string::npos )
    {
        return false;  // 握手失败
    }

    handshaked_ = true;
    return true;
}

// ---- 握手：客户端 ----

void WsConnection::doClientHandshake( const std::string& host,
                                      const std::string& path )
{
    clientMode_ = true;

    std::string key = generateSecWebSocketKey();
    std::string h   = host.empty() ? tcp_->peerAddress().toString() : host;

    std::stringstream ss;
    ss << "GET " << path << " HTTP/1.1\r\n"
       << "Host: " << h << "\r\n"
       << "Upgrade: websocket\r\n"
       << "Connection: Upgrade\r\n"
       << "Sec-WebSocket-Key: " << key << "\r\n"
       << "Sec-WebSocket-Version: 13\r\n"
       << "\r\n";

    // 客户端需要保存 key，服务端回应后校验 Sec-WebSocket-Accept
    // 简化版：客户端直接发，不做严格校验（但握手阶段会等 101 响应）
    tcp_->send( ss.str() );
}

// ---- 帧编码 ----

std::string WsConnection::encodeFrame_( Opcode op, const std::string& payload )
{
    std::string out;
    uint8_t first = 0x80 | ( static_cast<uint8_t>( op ) & 0x0F );  // FIN=1

    size_t plen = payload.size();
    if ( plen < 126 )
    {
        out.push_back( first );
        out.push_back( static_cast<char>( plen ) );  // mask bit = 0
    }
    else if ( plen <= 0xFFFF )
    {
        out.push_back( first );
        out.push_back( static_cast<char>( 126 ) );
        out.push_back( static_cast<char>( ( plen >> 8 ) & 0xFF ) );
        out.push_back( static_cast<char>( plen & 0xFF ) );
    }
    else
    {
        out.push_back( first );
        out.push_back( static_cast<char>( 127 ) );
        for ( int i = 7; i >= 0; --i )
        {
            out.push_back( static_cast<char>( ( plen >> ( i * 8 ) ) & 0xFF ) );
        }
    }
    out += payload;
    return out;
}

std::string WsConnection::encodeFrameMasked_( Opcode op,
                                              const std::string& payload )
{
    std::string out;
    uint8_t first = 0x80 | ( static_cast<uint8_t>( op ) & 0x0F );

    size_t plen = payload.size();
    if ( plen < 126 )
    {
        out.push_back( first );
        out.push_back( static_cast<char>( plen | 0x80 ) );  // MASK=1
    }
    else if ( plen <= 0xFFFF )
    {
        out.push_back( first );
        out.push_back( static_cast<char>( 126 | 0x80 ) );
        out.push_back( static_cast<char>( ( plen >> 8 ) & 0xFF ) );
        out.push_back( static_cast<char>( plen & 0xFF ) );
    }
    else
    {
        out.push_back( first );
        out.push_back( static_cast<char>( 127 | 0x80 ) );
        for ( int i = 7; i >= 0; --i )
        {
            out.push_back( static_cast<char>( ( plen >> ( i * 8 ) ) & 0xFF ) );
        }
    }

    uint8_t mask[ 4 ];
    for ( auto& b : mask )
    {
        b = makeMaskByte();
    }
    out.push_back( static_cast<char>( mask[ 0 ] ) );
    out.push_back( static_cast<char>( mask[ 1 ] ) );
    out.push_back( static_cast<char>( mask[ 2 ] ) );
    out.push_back( static_cast<char>( mask[ 3 ] ) );

    for ( size_t i = 0; i < plen; ++i )
    {
        out.push_back( static_cast<char>( payload[ i ] ^ mask[ i % 4 ] ) );
    }

    return out;
}

// ---- 帧解析 ----

size_t WsConnection::parseFrames_(
    const Buffer& buf,
    std::vector<std::pair<Opcode, std::string>>& out,
    size_t& consumed )
{
    consumed          = 0;
    const char* p     = buf.peek();
    size_t avail      = buf.readableBytes();
    size_t totalAvail = avail;

    size_t parsed = 0;
    while ( consumed < avail )
    {
        // 至少需要 2 字节头
        if ( totalAvail - consumed < 2 )
        {
            break;
        }

        uint8_t first  = static_cast<uint8_t>( p[ consumed + 0 ] );
        uint8_t second = static_cast<uint8_t>( p[ consumed + 1 ] );

        // FIN 检查（分片暂不支持：FIN 必须为 1）
        bool fin = ( first & 0x80 ) != 0;
        if ( !fin )
        {
            // 简化版：直接跳过，继续找下一帧
            consumed++;
            continue;
        }
        Opcode op = static_cast<Opcode>( first & 0x0F );
        bool mask = ( second & 0x80 ) != 0;

        // 算 payload 长度
        size_t plen        = second & 0x7F;
        size_t headerExtra = 0;
        if ( plen == 126 )
        {
            headerExtra = 2;
        }
        else if ( plen == 127 )
        {
            headerExtra = 8;
        }

        size_t headerEnd = 2 + headerExtra + ( mask ? 4 : 0 );
        if ( totalAvail - consumed < headerEnd )
        {
            break;  // 数据不够
        }

        if ( plen == 126 )
        {
            plen = ( static_cast<uint8_t>( p[ consumed + 2 ] ) << 8 )
                   | static_cast<uint8_t>( p[ consumed + 3 ] );
        }
        else if ( plen == 127 )
        {
            plen = 0;
            for ( int i = 0; i < 8; ++i )
            {
                plen = ( plen << 8 )
                       | static_cast<uint8_t>( p[ consumed + 2 + i ] );
            }
        }

        size_t total = consumed + headerEnd + plen;
        if ( totalAvail < total )
        {
            break;  // payload 没到齐
        }

        std::string payload;
        payload.reserve( plen );
        if ( mask )
        {
            uint8_t m[ 4 ];
            for ( int i = 0; i < 4; ++i )
            {
                m[ i ] =
                    static_cast<uint8_t>( p[ consumed + 2 + headerExtra + i ] );
            }
            size_t dataOff = consumed + headerEnd;
            for ( size_t i = 0; i < plen; ++i )
            {
                payload.push_back( static_cast<char>(
                    static_cast<uint8_t>( p[ dataOff + i ] ) ^ m[ i % 4 ] ) );
            }
        }
        else
        {
            size_t dataOff = consumed + headerEnd;
            payload.assign( p + dataOff, plen );
        }

        out.emplace_back( op, std::move( payload ) );
        consumed = total;
        parsed++;

        // 控制帧：Close / Ping / Pong 特殊处理
        if ( op == Opcode::Close )
        {
            if ( !closeCbs_.empty() )
            {
                auto cbs  = closeCbs_;
                auto self = shared_from_this();
                for ( auto& cb : cbs )
                {
                    if ( cb )
                    {
                        cb( self );
                    }
                }
            }
            break;
        }
        else if ( op == Opcode::Ping )
        {
            // 自动回 pong
            tcp_->send( encodeFrame_( Opcode::Pong, out.back().second ) );
        }
    }

    return parsed;
}

// ---- TCP 消息回调 ----

void WsConnection::onTcpMessage_( TcpConnection::Ptr /*c*/, const Buffer& buf )
{
    (void)buf;

    // TcpConnection 已把数据放进自己的 inputBuffer_，整体搬到本地缓冲
    if ( tcp_ )
    {
        std::string all = tcp_->inputBuffer().readAsString();
        if ( !all.empty() )
        {
            handshakeBuf_.append( all );
        }
    }

    if ( !handshaked_ )
    {
        bool ok = clientMode_ ? doClientHandshakeResponse_()
                              : doServerHandshake();
        if ( !ok )
        {
            return;
        }
        // 握手成功，继续解析剩余帧
    }

    std::vector<std::pair<Opcode, std::string>> frames;
    size_t consumed = 0;
    parseFrames_( handshakeBuf_, frames, consumed );
    handshakeBuf_.retrieve( consumed );

    for ( auto& [ op, payload ] : frames )
    {
        if ( op == Opcode::Text || op == Opcode::Binary )
        {
            if ( msgCb_ )
            {
                msgCb_( shared_from_this(), op, payload );
            }
        }
    }
}

// ---- 发送 ----

void WsConnection::sendText( const std::string& s )
{
    tcp_->send( encodeFrame_( Opcode::Text, s ) );
}

void WsConnection::sendBinary( const void* data, size_t len )
{
    std::string s( reinterpret_cast<const char*>( data ), len );
    tcp_->send( encodeFrame_( Opcode::Binary, s ) );
}

void WsConnection::sendClose( uint16_t code, const std::string& reason )
{
    std::string payload;
    payload.push_back( static_cast<char>( ( code >> 8 ) & 0xFF ) );
    payload.push_back( static_cast<char>( code & 0xFF ) );
    payload += reason;
    tcp_->send( encodeFrame_( Opcode::Close, payload ) );
}

void WsConnection::sendPing( const std::string& payload )
{
    tcp_->send( encodeFrame_( Opcode::Ping, payload ) );
}

void WsConnection::sendPong( const std::string& payload )
{
    tcp_->send( encodeFrame_( Opcode::Pong, payload ) );
}

// ===== WsServer =====

WsServer::WsServer( EventLoopBase* loop )
    : loop_( loop )
    , tcp_( loop )
{
    tcp_.setConnectionCallback(
        [ this ]( TcpConnection::Ptr c )
        {
            auto ws = std::make_shared<WsConnection>( c );
            if ( msgCb_ )
            {
                ws->setMessageCallback( [ this ]( WsConnection::Ptr wc,
                                                  WsConnection::Opcode op,
                                                  const std::string& msg )
                                        { msgCb_( wc, op, msg ); } );
            }
            ws->doServerHandshake();
            if ( connCb_ )
            {
                connCb_( ws );
            }

            // 放在用户回调之后追加，避免被用户的 setCloseCallback 覆盖
            ws->addCloseCallback(
                [ this ]( WsConnection::Ptr wc )
                {
                    std::lock_guard<std::mutex> lk( mtx_ );
                    conns_.erase( wc );
                } );
            {
                std::lock_guard<std::mutex> lk( mtx_ );
                conns_.insert( ws );
            }
        } );
}

WsServer::~WsServer()
{
    stop();
}

bool WsServer::listen( const std::string& ip, int port )
{
    return tcp_.listen( ip, port );
}

bool WsServer::listen( int port )
{
    return tcp_.listen( "0.0.0.0", port );
}

void WsServer::stop()
{
    tcp_.stop();
}

// ===== WsClient =====

WsClient::WsClient( EventLoopBase* loop )
    : loop_( loop )
    , tcp_( loop )
{
    tcp_.setConnectionCallback(
        [ this ]( TcpConnection::Ptr c )
        {
            auto ws = std::make_shared<WsConnection>( c );
            if ( msgCb_ )
            {
                ws->setMessageCallback( [ this ]( WsConnection::Ptr wc,
                                                  WsConnection::Opcode op,
                                                  const std::string& msg )
                                        { msgCb_( wc, op, msg ); } );
            }
            ws->doClientHandshake( "", lastPath_ );
            ws_ = ws;
            if ( connectedCb_ )
            {
                connectedCb_( ws );
            }
        } );
}

WsClient::~WsClient()
{
    disconnect();
}

bool WsClient::connect( const std::string& host,
                        int port,
                        const std::string& path )
{
    lastPath_ = path;
    return tcp_.connect( host, port );
}

void WsClient::disconnect()
{
    if ( ws_ )
    {
        ws_->sendClose();
        ws_.reset();
    }
    tcp_.disconnect();
}

}  // namespace yynet
