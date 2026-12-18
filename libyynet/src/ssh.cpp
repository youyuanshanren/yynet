/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   SSH 客户端实现（基于 libssh2）。
 * @file    ssh.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-18
 * **********************************************************************
 * @remarks
 *   若编译时未找到 libssh2，所有接口立即返回失败，hasLibssh2() 返回
 *   false。实现中通过 YYNET_HAVE_SSH 宏统一门控。
 ************************************************************************/

#include "yynet/ssh.h"

#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "yynet/compat.h"

// ---- 无 libssh2 时走 stub ----
#if defined( YYNET_HAVE_SSH )
#  include <libssh2.h>
#  include <libssh2_sftp.h>
#endif

namespace yynet {

#if defined( YYNET_HAVE_SSH )

// ---- libssh2 Impl ----

struct SshClient::Impl
{
    LIBSSH2_SESSION* session { nullptr };
    int fd { -1 };
    bool connected { false };

    ~Impl()
    {
        if ( session )
        {
            ::libssh2_session_disconnect_ex(
                session, SSH_DISCONNECT_BY_APPLICATION, "by client", "" );
            ::libssh2_session_free( session );
            session = nullptr;
        }
        if ( fd >= 0 )
        {
#if defined( _WIN32 )
            ::closesocket( fd );
#else
            ::close( fd );
#endif
            fd = -1;
        }
    }
};

// ---- libssh2 字符串错误 ----
static std::string sshErrorText( LIBSSH2_SESSION* s, int rc )
{
    if ( !s )
    {
        return "not connected";
    }
    char* msg = nullptr;
    int err   = ::libssh2_session_last_error( s, &msg, nullptr, 0 );
    if ( msg && *msg )
    {
        return std::string( msg ) + " (" + std::to_string( rc ) + ")";
    }
    return "libssh2 error " + std::to_string( rc );
}

bool SshClient::hasLibssh2()
{
    return true;
}

bool SshClient::isConnected() const
{
    return impl_ && impl_->connected;
}

bool SshClient::connect( const std::string& host, int port, int timeoutMs )
{
    disconnect();
    impl_ = std::make_unique<Impl>();

    // 1. 创建 libssh2 session
    impl_->session = ::libssh2_session_init_ex( nullptr, nullptr, nullptr, this );
    if ( !impl_->session )
    {
        lastErr_ = 0;
        lastErrText_ = "libssh2_session_init failed";
        impl_.reset();
        return false;
    }
    ::libssh2_session_set_timeout( impl_->session, timeoutMs );

    // 2. TCP 连接
    //    先尝试 getaddrinfo，再逐一 connect
    struct addrinfo hints {};
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags    = AI_NUMERICSERV;

    std::string portStr = std::to_string( port );
    addrinfo* res       = nullptr;
    if ( ::getaddrinfo( host.c_str(), portStr.c_str(), &hints, &res ) != 0
         || !res )
    {
        lastErr_     = 0;
        lastErrText_ = "getaddrinfo failed: " + host;
        impl_.reset();
        return false;
    }

    bool tcpOk = false;
    for ( addrinfo* p = res; p; p = p->ai_next )
    {
        impl_->fd = ::socket( p->ai_family, p->ai_socktype, p->ai_protocol );
        if ( impl_->fd < 0 )
        {
            continue;
        }

#if defined( _WIN32 )
        // 用非阻塞 connect + select 实现超时
        u_long nonBlock = 1;
        ::ioctlsocket( impl_->fd, FIONBIO, &nonBlock );
        int rc = ::connect( impl_->fd,
                            reinterpret_cast<sockaddr*>( p->ai_addr ),
                            static_cast<int>( p->ai_addrlen ) );
        if ( rc != 0 && ::WSAGetLastError() != WSAEWOULDBLOCK )
        {
            ::closesocket( impl_->fd );
            impl_->fd = -1;
            continue;
        }
        fd_set wfds;
        FD_ZERO( &wfds );
        FD_SET( impl_->fd, &wfds );
        struct timeval tv { timeoutMs / 1000, ( timeoutMs % 1000 ) * 1000 };
        rc = ::select( 0, nullptr, &wfds, nullptr, &tv );
        nonBlock = 0;
        ::ioctlsocket( impl_->fd, FIONBIO, &nonBlock );
        if ( rc <= 0 )
        {
            ::closesocket( impl_->fd );
            impl_->fd = -1;
            continue;
        }
        socklen_t errLen = sizeof( rc );
        ::getsockopt( impl_->fd,
                      SOL_SOCKET,
                      SO_ERROR,
                      reinterpret_cast<char*>( &rc ),
                      &errLen );
        if ( rc != 0 )
        {
            ::closesocket( impl_->fd );
            impl_->fd = -1;
            continue;
        }
#else
        // 非阻塞 connect
        int flags = ::fcntl( impl_->fd, F_GETFL, 0 );
        ::fcntl( impl_->fd, F_SETFL, flags | O_NONBLOCK );
        int rc = ::connect( impl_->fd,
                            p->ai_addr,
                            p->ai_addrlen );
        if ( rc != 0 && errno != EINPROGRESS )
        {
            ::close( impl_->fd );
            impl_->fd = -1;
            continue;
        }
        fd_set wfds;
        FD_ZERO( &wfds );
        FD_SET( impl_->fd, &wfds );
        struct timeval tv { timeoutMs / 1000, ( timeoutMs % 1000 ) * 1000 };
        rc = ::select( impl_->fd + 1, nullptr, &wfds, nullptr, &tv );
        ::fcntl( impl_->fd, F_SETFL, flags );  // 恢复阻塞
        if ( rc <= 0 )
        {
            ::close( impl_->fd );
            impl_->fd = -1;
            continue;
        }
        int err = 0;
        socklen_t errLen = sizeof( err );
        ::getsockopt( impl_->fd, SOL_SOCKET, SO_ERROR, &err, &errLen );
        if ( err != 0 )
        {
            ::close( impl_->fd );
            impl_->fd = -1;
            continue;
        }
#endif
        tcpOk = true;
        break;
    }
    ::freeaddrinfo( res );

    if ( !tcpOk )
    {
        lastErr_     = 0;
        lastErrText_ = "tcp connect failed: " + host + ":" + portStr;
        impl_.reset();
        return false;
    }

    // 3. libssh2 握手
    int rc = ::libssh2_session_handshake( impl_->session, impl_->fd );
    if ( rc != 0 )
    {
        lastErr_     = rc;
        lastErrText_ = sshErrorText( impl_->session, rc );
        impl_.reset();
        return false;
    }

    // 4. 主机密钥校验（libssh2 1.11+ 现代 API）
    size_t hkLen   = 0;
    int hkType     = 0;
    const char* hk = ::libssh2_session_hostkey( impl_->session,
                                                 &hkLen,
                                                 &hkType );

    const char* ktStr = "unknown";
    switch ( hkType )
    {
        case LIBSSH2_HOSTKEY_TYPE_RSA :
            ktStr = "ssh-rsa";
            break;
        case LIBSSH2_HOSTKEY_TYPE_DSS :
            ktStr = "ssh-dss";
            break;
        case LIBSSH2_HOSTKEY_TYPE_ECDSA_256 :
            ktStr = "ecdsa-sha2-nistp256";
            break;
        case LIBSSH2_HOSTKEY_TYPE_ECDSA_384 :
            ktStr = "ecdsa-sha2-nistp384";
            break;
        case LIBSSH2_HOSTKEY_TYPE_ECDSA_521 :
            ktStr = "ecdsa-sha2-nistp521";
            break;
        case LIBSSH2_HOSTKEY_TYPE_ED25519 :
            ktStr = "ssh-ed25519";
            break;
        default :
            break;
    }

    // SHA256 fingerprint（标准 SSH 客户端显示的形式）
    std::string fingerprintHex;
    const char* hash = ::libssh2_hostkey_hash(
        impl_->session, LIBSSH2_HOSTKEY_HASH_SHA256 );
    if ( hash )
    {
        fingerprintHex = "SHA256:";
        static const char kB64[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        // SHA256 是 32 字节，base64 编码后 ~44 字符
        fingerprintHex.reserve( fingerprintHex.size() + 64 );
        const uint8_t* b = reinterpret_cast<const uint8_t*>( hash );
        for ( int i = 0; i < 32; i += 3 )
        {
            uint32_t triple = b[ i ] << 16;
            if ( i + 1 < 32 ) triple |= b[ i + 1 ] << 8;
            if ( i + 2 < 32 ) triple |= b[ i + 2 ];
            fingerprintHex += kB64[ ( triple >> 18 ) & 0x3F ];
            fingerprintHex += kB64[ ( triple >> 12 ) & 0x3F ];
            fingerprintHex += ( i + 1 < 32 ) ? kB64[ ( triple >> 6 ) & 0x3F ] : '=';
            fingerprintHex += ( i + 2 < 32 ) ? kB64[ triple & 0x3F ] : '=';
        }
        fingerprintHex.erase( fingerprintHex.rfind( '=' ) );
    }

    bool accept = true;
    if ( hostKeyCb_ )
    {
        accept = hostKeyCb_( host, port, ktStr, fingerprintHex );
    }
    if ( !accept )
    {
        lastErr_     = LIBSSH2_ERROR_PROTO;
        lastErrText_ = "host key rejected";
        impl_.reset();
        return false;
    }

    impl_->connected = true;
    lastErr_         = 0;
    lastErrText_.clear();
    return true;
}

bool SshClient::connect( const SocketAddress& addr, int timeoutMs )
{
    return connect( addr.ip(), addr.port(), timeoutMs );
}

void SshClient::disconnect()
{
    if ( impl_ )
    {
        impl_.reset();
    }
    lastErr_     = 0;
    lastErrText_.clear();
}

bool SshClient::authPassword( const std::string& username,
                              const std::string& password )
{
    if ( !impl_ || !impl_->session )
    {
        lastErr_     = 0;
        lastErrText_ = "not connected";
        return false;
    }
    int rc = ::libssh2_userauth_password( impl_->session,
                                          username.c_str(),
                                          password.c_str() );
    if ( rc != 0 )
    {
        lastErr_     = rc;
        lastErrText_ = sshErrorText( impl_->session, rc );
        return false;
    }
    lastErr_     = 0;
    lastErrText_.clear();
    return true;
}

bool SshClient::authPublicKey( const std::string& username,
                               const std::string& privKeyPath,
                               const std::string& privKeyPassphrase,
                               const std::string& pubKeyPath )
{
    if ( !impl_ || !impl_->session )
    {
        lastErr_     = 0;
        lastErrText_ = "not connected";
        return false;
    }

    std::string pub = pubKeyPath;
    if ( pub.empty() )
    {
        pub = privKeyPath + ".pub";
    }

    int rc = ::libssh2_userauth_publickey_fromfile_ex(
        impl_->session,
        username.c_str(),
        static_cast<unsigned>( username.size() ),
        pub.c_str(),
        privKeyPath.c_str(),
        privKeyPassphrase.c_str() );

    if ( rc != 0 )
    {
        lastErr_     = rc;
        lastErrText_ = sshErrorText( impl_->session, rc );
        return false;
    }
    lastErr_     = 0;
    lastErrText_.clear();
    return true;
}

std::vector<std::string> SshClient::supportedAuthMethods(
    const std::string& username )
{
    std::vector<std::string> out;
    if ( !impl_ || !impl_->session )
    {
        lastErr_     = 0;
        lastErrText_ = "not connected";
        return out;
    }
    char* list = ::libssh2_userauth_list( impl_->session,
                                          username.c_str(),
                                          static_cast<unsigned>(
                                              username.size() ) );
    if ( !list )
    {
        lastErr_     = ::libssh2_session_last_errno( impl_->session );
        lastErrText_ = sshErrorText( impl_->session, lastErr_ );
        return out;
    }
    // list 是逗号分隔
    std::string s( list );
    ::libssh2_free( impl_->session, list );
    size_t pos = 0;
    while ( pos <= s.size() )
    {
        size_t next = s.find( ',', pos );
        if ( next == std::string::npos )
        {
            out.emplace_back( s.substr( pos ) );
            break;
        }
        out.emplace_back( s.substr( pos, next - pos ) );
        pos = next + 1;
    }
    lastErr_     = 0;
    lastErrText_.clear();
    return out;
}

SshExecResult SshClient::exec( const std::string& command, int timeoutMs )
{
    SshExecResult r;
    if ( !impl_ || !impl_->session )
    {
        lastErr_     = 0;
        lastErrText_ = "not connected";
        r.err        = lastErrText_;
        return r;
    }

    // 设置超时
    ::libssh2_session_set_timeout( impl_->session, timeoutMs );

    // 打开通道
    LIBSSH2_CHANNEL* ch = ::libssh2_channel_open_session( impl_->session );
    if ( !ch )
    {
        lastErr_     = ::libssh2_session_last_errno( impl_->session );
        lastErrText_ = sshErrorText( impl_->session, lastErr_ );
        r.err        = lastErrText_;
        return r;
    }

    // 执行命令
    int rc = ::libssh2_channel_exec( ch, command.c_str() );
    if ( rc != 0 )
    {
        lastErr_     = rc;
        lastErrText_ = sshErrorText( impl_->session, rc );
        r.err        = lastErrText_;
        ::libssh2_channel_free( ch );
        return r;
    }

    // 读 stdout
    char buf[ 4096 ];
    while ( true )
    {
        ssize_t n = ::libssh2_channel_read( ch, buf, sizeof( buf ) );
        if ( n > 0 )
        {
            r.stdout.append( buf, static_cast<size_t>( n ) );
        }
        else if ( n == 0 )
        {
            break;  // EOF
        }
        else
        {
            // EAGAIN 时继续（非阻塞模式下），其他错误 break
            if ( n != (ssize_t)LIBSSH2_ERROR_EAGAIN )
            {
                break;
            }
        }
    }

    // 读 stderr
    while ( true )
    {
        ssize_t n = ::libssh2_channel_read_stderr( ch, buf, sizeof( buf ) );
        if ( n > 0 )
        {
            r.stderr.append( buf, static_cast<size_t>( n ) );
        }
        else if ( n == 0 )
        {
            break;
        }
        else
        {
            if ( n != (ssize_t)LIBSSH2_ERROR_EAGAIN )
            {
                break;
            }
        }
    }

    // 等待退出 & 取退出码
    ::libssh2_channel_wait_eof( ch );
    ::libssh2_channel_wait_closed( ch );
    r.exitCode = ::libssh2_channel_get_exit_status( ch );
    ::libssh2_channel_free( ch );

    r.ok         = true;
    lastErr_     = 0;
    lastErrText_.clear();
    return r;
}

void SshClient::execAsync( const std::string& command,
                           ExecCallback cb,
                           int timeoutMs )
{
    std::thread(
        [ this, command, cb = std::move( cb ), timeoutMs ]()
        {
            SshExecResult r = exec( command, timeoutMs );
            if ( cb )
            {
                cb( r );
            }
        } )
        .detach();
}

SshClient::SshClient() = default;
SshClient::~SshClient() = default;

#else  // !YYNET_HAVE_SSH

// ---- stub：所有方法立即返回失败 ----

struct SshClient::Impl
{
    // 空 stub
};

bool SshClient::hasLibssh2()
{
    return false;
}

bool SshClient::isConnected() const { return false; }

bool SshClient::connect( const std::string&, int, int )
{
    lastErr_     = 0;
    lastErrText_ = "yynet built without libssh2 support";
    return false;
}

bool SshClient::connect( const SocketAddress&, int )
{
    lastErr_     = 0;
    lastErrText_ = "yynet built without libssh2 support";
    return false;
}

void SshClient::disconnect()
{
    lastErr_     = 0;
    lastErrText_.clear();
}

bool SshClient::authPassword( const std::string&, const std::string& )
{
    lastErr_     = 0;
    lastErrText_ = "yynet built without libssh2 support";
    return false;
}

bool SshClient::authPublicKey( const std::string&,
                               const std::string&,
                               const std::string&,
                               const std::string& )
{
    lastErr_     = 0;
    lastErrText_ = "yynet built without libssh2 support";
    return false;
}

std::vector<std::string> SshClient::supportedAuthMethods( const std::string& )
{
    lastErr_     = 0;
    lastErrText_ = "yynet built without libssh2 support";
    return {};
}

SshExecResult SshClient::exec( const std::string&, int )
{
    SshExecResult r;
    r.err = "yynet built without libssh2 support";
    lastErr_     = 0;
    lastErrText_ = r.err;
    return r;
}

void SshClient::execAsync( const std::string&, ExecCallback cb, int )
{
    SshExecResult r;
    r.err = "yynet built without libssh2 support";
    lastErr_     = 0;
    lastErrText_ = r.err;
    if ( cb )
    {
        cb( r );  // stub 下直接在当前线程回 callback，省得起线程
    }
}

SshClient::SshClient()  = default;
SshClient::~SshClient() = default;

#endif  // YYNET_HAVE_SSH

}  // namespace yynet
