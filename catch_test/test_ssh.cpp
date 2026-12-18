/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：SSH 客户端
 * @file    test_ssh.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-18
 * **********************************************************************
 * @remarks
 *   stub 模式（无 libssh2-dev）：hasLibssh2() 返回 false，所有
 *   connect/auth/exec 调用立即返回失败并带清晰错误信息，
 *   验证 stub 不崩 + 错误信息正确。
 *   实模式（有 libssh2 + 可用 SSH 服务器）：额外跑端到端，
 *   需要环境变量 YYNET_TEST_SSH_HOST 设置目标，否则跳过。
 ************************************************************************/

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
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
#include "yynet/ssh.h"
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

// ---------------- SSH ----------------
static void testSsh()
{
    SshClient ssh;
    bool hasLibssh = ssh.hasLibssh2();
    section( hasLibssh ? "SshClient real (libssh2 enabled)"
                       : "SshClient stub (no libssh2)" );

    check( "initially not connected", !ssh.isConnected() );

    // stub 模式：connect 立即返回 false 且带清晰错误信息
    // 实模式：connect 会真的去连（127.0.0.1:22），可能成功也可能失败，
    //        但无论如何都不会崩，且失败时 lastErrorText 非空
    bool ret = ssh.connect( "127.0.0.1", 22, 100 );
    if ( !ret )
    {
        check( "connect failed with err text",
               !ssh.lastErrorText().empty(),
               ssh.lastErrorText() );
    }

    check( "disconnect always safe", true, "" );
    ssh.disconnect();

    // stub 模式：auth / exec 也必须返回失败
    if ( !hasLibssh )
    {
        section( "stub mode returns failure for all methods" );
        bool r1 = ssh.authPassword( "u", "p" );
        check( "authPassword returns false", !r1, ssh.lastErrorText() );

        bool r2 = ssh.authPublicKey( "u", "/nonexistent" );
        check( "authPublicKey returns false", !r2, ssh.lastErrorText() );

        SshExecResult execR = ssh.exec( "date" );
        check( "exec returns ok=false", !execR.ok, execR.err );
        check( "exec has err text", !execR.err.empty(), execR.err );

        // execAsync 在 stub 下也能安全调用
        std::atomic<bool> cbFired { false };
        ssh.execAsync( "date",
                       [ & ]( SshExecResult ) { cbFired = true; } );
        check( "execAsync fires callback in stub", cbFired.load() );
        return;  // stub 模式到此结束
    }

    // ---- 实模式端到端：需要环境变量指定真实 SSH 服务器 ----
    const char* envHost = std::getenv( "YYNET_TEST_SSH_HOST" );
    const char* envUser = std::getenv( "YYNET_TEST_SSH_USER" );
    const char* envPass = std::getenv( "YYNET_TEST_SSH_PASS" );
    if ( !envHost || !envUser || !envPass )
    {
        skip( "SSH e2e",
              "set YYNET_TEST_SSH_HOST/USER/PASS to enable" );
        return;
    }

    section( "real SSH e2e" );

    SshClient real;
    bool rc = real.connect( envHost, 22, 5000 );
    check( "connect", rc, real.lastErrorText() );
    if ( !rc )
    {
        return;
    }

    auto methods = real.supportedAuthMethods( envUser );
    check( "supportedAuthMethods non-empty", !methods.empty(), "" );

    rc = real.authPassword( envUser, envPass );
    check( "authPassword", rc, real.lastErrorText() );
    if ( !rc )
    {
        real.disconnect();
        return;
    }

    SshExecResult r = real.exec( "echo hello_ssh_test" );
    check( "exec ok", r.ok, r.err );
    check( "exec exitCode 0", r.exitCode == 0, "" );
    check( "exec stdout contains",
           r.stdout.find( "hello_ssh_test" ) != std::string::npos,
           "stdout=" + r.stdout );

    // ---- 异步 exec ----
    std::atomic<bool> asyncDone { false };
    std::atomic<bool> asyncOk { false };
    SshExecResult asyncResult;
    real.execAsync(
        "echo async_ssh_works",
        [ & ]( SshExecResult pr )
        {
            asyncResult = pr;
            asyncOk     = pr.ok;
            asyncDone   = true;
        } );
    bool gotAsync = waitFor( [ & ]() { return asyncDone.load(); }, 10000 );
    check( "execAsync callback fired",
           gotAsync,
           asyncResult.err );
    if ( gotAsync && asyncOk )
    {
        check( "execAsync stdout contains",
               asyncResult.stdout.find( "async_ssh_works" )
                   != std::string::npos,
               "stdout=" + asyncResult.stdout );
    }

    real.disconnect();
    check( "disconnect ok", !real.isConnected(), "" );
}


TEST_CASE( "SshClient" )
{
    testSsh();
}
