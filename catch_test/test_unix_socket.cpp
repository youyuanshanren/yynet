/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：UnixSocket
 * @file    test_unix_socket.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *   由 test_yynet.cpp 拆分而来；公共断言辅助见 test_helpers.h。
 * ************************************************************************/

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "yynet/compat.h"
#include "yynet/buffer.h"
#include "yynet/epoll_loop.h"
#include "yynet/event_loop.h"
#include "yynet/heartbeat.h"
#include "yynet/iface_info.h"
#include "yynet/net_util.h"
#include "yynet/ping.h"
#include "yynet/poll_loop.h"
#include "yynet/select_loop.h"
#include "yynet/sntp.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"
#include "yynet/tcp_client.h"
#include "yynet/tcp_server.h"
#include "yynet/udp_broadcast.h"
#include "yynet/udp_client.h"
#include "yynet/udp_multicast.h"
#include "yynet/udp_server.h"
#include "yynet/unix_socket.h"
#include "yynet/websocket.h"

#include "test_helpers.h"

using namespace yynet;

// ---------------- UnixSocket ----------------
static std::string udsPath()
{
    return yynettest::tempPath( "yynet_selftest.sock" );
}

static void testUnixSocket()
{
    section( "UnixSocket" );

    std::string path = udsPath();
    yynettest::fdUnlink( path );

    UnixSocket server;
    check( "server.listen", server.listen( path ), path );

    std::atomic<bool> serverDone { false };
    std::string serverRecv;
    std::thread th(
        [ & ]()
        {
            UnixSocket conn;
            if ( !server.accept( conn ) )
            {
                return;
            }
            char buf[ 128 ] = {};
            ssize_t n       = conn.recv( buf, sizeof( buf ) );
            if ( n> 0 )
            {
                serverRecv.assign( buf, static_cast<size_t>( n ) );
                conn.send( "echo:", 5 );
                conn.send( buf, static_cast<size_t>( n ) );
            }
            serverDone = true;
        } );

    UnixSocket client;
    check( "client.connect", client.connect( path ), path );
    if ( client.isConnected() )
    {
        client.send( "uds-hi", 6 );
        std::string all;
        char buf[ 128 ];
        while ( all.size() < 11 )
        {
            ssize_t n = client.recv( buf, sizeof( buf ) );
            if ( n <= 0 )
            {
                break;
            }
            all.append( buf, static_cast<size_t>( n ) );
        }
        check( "uds echo", all == "echo:uds-hi", "got=[" + all + "]" );
    }
    th.join();
    check( "server handled", serverDone.load() && serverRecv == "uds-hi" );

    client.close();
    server.close();
    yynettest::fdUnlink( path );

    // ---- 3.11 不得无条件 unlink：已有普通文件不被误删 ----
    section( "UnixSocket safe unlink" );
    std::string plain = yynettest::tempPath( "yynet_plain_file.txt" );
    {
        FILE* f = fopen( plain.c_str(), "w" );
        if ( f )
        {
            fputs( "keep me", f );
            fclose( f );
        }
    }
    UnixSocket s2;
#if defined( _WIN32 )
    // Windows AF_UNIX 要求 bind 前路径不存在，实现按设计先删除旧路径，
    // 因此 listen 会成功且原文件被替换（3.11 的"不误删"语义仅适用于 POSIX）
    check( "listen over plain file replaces it (win behavior)",
           s2.listen( plain ) );
    s2.close();
    yynettest::fdUnlink( plain );
#else
    check( "listen on existing plain file fails",
          !s2.listen( plain ) );
    // 文件必须仍然存在且内容未被破坏
    {
        FILE* f = fopen( plain.c_str(), "r" );
        bool kept = false;
        if ( f )
        {
            char buf[ 16 ] = {};
            kept = fgets( buf, sizeof( buf ), f ) != nullptr &&
                   std::string( buf ) == "keep me";
            fclose( f );
        }
        check( "plain file survived listen attempt", kept );
    }
    yynettest::fdUnlink( plain );
#endif

    // ---- 3.11 close 只清理自己创建的 socket 文件 ----
    UnixSocket s3;
    std::string own = yynettest::tempPath( "yynet_own.sock" );
    yynettest::fdUnlink( own );
    check( "own listen", s3.listen( own ) );
    s3.close();
    {
        struct stat st {};
        check( "own socket file removed on close",
               stat( own.c_str(), &st ) != 0 );
    }
    yynettest::fdUnlink( own );

    // ---- 3.11 超长路径 listen 失败（拒绝静默截断）----
    UnixSocket s4;
    std::string tooLong = yynettest::tempPath(
        std::string( 200, 'L' ) );
    check( "overlong path listen fails", !s4.listen( tooLong ) );
}


TEST_CASE( "UnixSocket" )
{
    testUnixSocket();
}
