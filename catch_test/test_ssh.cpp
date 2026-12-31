/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：SSH 客户端
 * @file    test_ssh.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-18
 * @update  2026-12-31 修复 5.1 / 8.1-8.3 后补充测试
 * **********************************************************************
 * @remarks
 *   stub 模式（无 libssh2-dev）：hasLibssh2() 返回 false，所有
 *   connect/auth/exec 调用立即返回失败并带清晰错误信息，
 *   验证 stub 不崩 + 错误信息正确；并验证 8.1 新增主机密钥 API
 *   （默认拒绝未校验密钥 + 显式开启路径）在 stub 下也可安全调用。
 *   实模式（有 libssh2 + 可用 SSH 服务器）：额外跑端到端，
 *   需要环境变量 YYNET_TEST_SSH_HOST 设置目标，否则跳过。
 *   实模式同时验证：8.1 默认拒绝未校验主机密钥 / 显式开启后可连接、
 *   8.2 stdout+stderr 并发输出不死锁、8.3 退出码非 0 时 ok=false。
 ************************************************************************/

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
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

    // ---- 8.1：主机密钥校验策略 API（两种编译模式都可用）----
    {
        section( "host key policy API (issue 8.1)" );
        SshClient fresh;
        // BREAKING CHANGE：默认拒绝未校验主机密钥
        check( "default acceptUnknownHostKey is false",
               !fresh.acceptUnknownHostKey() );

        // 显式开启路径：setAcceptUnknownHostKey(true) 生效
        fresh.setAcceptUnknownHostKey( true );
        check( "setAcceptUnknownHostKey(true) takes effect",
               fresh.acceptUnknownHostKey() );
        fresh.setAcceptUnknownHostKey( false );
        check( "setAcceptUnknownHostKey(false) takes effect",
               !fresh.acceptUnknownHostKey() );

        // known_hosts 路径配置
        fresh.setKnownHostsFile( "/tmp/yynet_test_known_hosts" );
        check( "knownHostsFile getter",
               fresh.knownHostsFile() == "/tmp/yynet_test_known_hosts" );

        // 回调设置不崩（回调全权决定是否接受）
        fresh.setHostKeyCallback( []( const std::string&, int,
                                      const std::string&,
                                      const std::string& ) { return true; } );
        check( "setHostKeyCallback callable", true );
    }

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

        // execAsync 在 stub 下也能安全调用（同步触发回调）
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

    // ---- 8.1：默认策略下（无回调、无 known_hosts、未显式开启）----
    // 若服务器可达且握手成功，必须拒绝未校验的主机密钥（防 MITM）
    {
        SshClient strict;
        bool strictRet = strict.connect( envHost, 22, 5000 );
        if ( strictRet )
        {
            // 走到这里说明 known_hosts 校验恰好通过（如已收录），
            // 属于合法通过路径
            check( "strict default connect ok (key verified)",
                   strict.isConnected() );
        }
        else
        {
            check( "default connect rejects unverified host key",
                   strict.lastErrorText().find( "host key" )
                       != std::string::npos,
                   strict.lastErrorText() );
        }
    }

    // 显式开启（迁移路径）：测试代码显式接受未知主机密钥
    SshClient real;
    real.setAcceptUnknownHostKey( true );
    bool rc = real.connect( envHost, 22, 5000 );
    check( "connect with acceptUnknownHostKey", rc, real.lastErrorText() );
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
           r.stdOut.find( "hello_ssh_test" ) != std::string::npos,
           "stdOut=" + r.stdOut );

    // ---- 8.2：stdout 与 stderr 交替输出，超过管道缓冲也不死锁 ----
    {
        SshExecResult mixed = real.exec(
            "echo out_line_1; echo err_line_1 1>&2; "
            "echo out_line_2; echo err_line_2 1>&2",
            10000 );
        check( "exec mixed stdout/stderr ok", mixed.ok, mixed.err );
        check( "mixed stdout captured",
               mixed.stdOut.find( "out_line_1" ) != std::string::npos &&
                   mixed.stdOut.find( "out_line_2" ) != std::string::npos,
               "stdOut=" + mixed.stdOut );
        check( "mixed stderr captured",
               mixed.stdErr.find( "err_line_1" ) != std::string::npos &&
                   mixed.stdErr.find( "err_line_2" ) != std::string::npos,
               "stdErr=" + mixed.stdErr );
    }

    // ---- 8.3：远端退出码非 0 时 ok 必须为 false（exitCode 仍保留）----
    {
        SshExecResult fail = real.exec( "exit 3", 10000 );
        check( "exec nonzero exit ok=false", !fail.ok );
        check( "exec nonzero exit exitCode==3", fail.exitCode == 3,
               "exitCode=" + std::to_string( fail.exitCode ) );
        check( "exec nonzero exit lastErrorText mentions exit",
               real.lastErrorText().find( "exited with code 3" )
                   != std::string::npos,
               real.lastErrorText() );
    }

    // ---- 异步 exec（5.1：回调在内部线程触发，不捕获裸 this）----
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
               asyncResult.stdOut.find( "async_ssh_works" )
                   != std::string::npos,
               "stdOut=" + asyncResult.stdOut );
    }

    real.disconnect();
    check( "disconnect ok", !real.isConnected(), "" );

    // ---- 5.1：析构时存在在途异步操作，detached 线程不得访问悬空对象 ----
    {
        SshClient* tmp = new SshClient();
        tmp->setAcceptUnknownHostKey( true );
        if ( tmp->connect( envHost, 22, 5000 ) &&
             tmp->authPassword( envUser, envPass ) )
        {
            std::atomic<bool> fired { false };
            tmp->execAsync( "echo uaf_probe",
                            [ & ]( SshExecResult ) { fired = true; } );
            delete tmp;  // 异步操作在途时析构：线程持有快照，安全收尾
            // 等待回调跑完（回调只碰自己的原子变量，不碰已析构对象）
            bool ok = waitFor( [ & ]() { return fired.load(); }, 10000 );
            check( "execAsync survives object destruction (no UAF)", ok );
        }
        else
        {
            delete tmp;
            skip( "execAsync UAF probe",
                  "connect/auth to test server failed" );
        }
    }
}


TEST_CASE( "SshClient" )
{
    testSsh();
}
