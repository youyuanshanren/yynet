/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：EventLoop（Epoll/Poll/Select）
 * @file    test_event_loop.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *   由 test_yynet.cpp 拆分而来；公共断言辅助见 test_helpers.h。
 *   含 known_issues 第 4 节（4.1/4.2/4.3/4.5/4.7/4.9）修复回归用例，
 *   全部用例均有固定短超时/看门狗保护，缺陷回归时失败而非挂死。
 * ************************************************************************/

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <mutex>
#include <set>
#include <stdexcept>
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
// 通用：注册 pipe 读 + 跨线程 addHandler + 定时器（可选）
static bool runLoopCase( EventLoopBase& loop,
                         const std::string& name,
                         bool testTimer )
{
    section( "EventLoop: " + name );

    if ( !loop.init() )
    {
        skip( name + " init", "platform not supported" );
        return false;
    }

    Socket::FdType p1[ 2 ], p2[ 2 ];
    if ( !yynettest::makePipe( p1[ 0 ], p1[ 1 ] ) || !yynettest::makePipe( p2[ 0 ], p2[ 1 ] ) )
    {
        check( name + " pipe", false );
        return false;
    }

    // 事件循环要求 fd 非阻塞，否则回调里循环 read 会卡死
    for ( Socket::FdType fd : { p1[ 0 ], p2[ 0 ] } )
    {
        yynettest::setFdNonBlocking( fd );
    }

    std::atomic<int> r1 { 0 };
    std::atomic<int> r2 { 0 };
    std::atomic<int> timerFired { 0 };
    std::atomic<bool> timerCancelFired { false };

    PollHandler h1;
    h1.fd     = p1[ 0 ];
    h1.events = PollEvent::kRead;
    h1.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( p1[ 0 ], &c, 1 ) > 0 )
        {
            ++r1;
        }
    };
    check( name + " addHandler", loop.addHandler( h1 ) );

    std::thread runner( [ & ]() { loop.run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );

    yynettest::fdWrite( p1[ 1 ], "ab", 2 );
    bool okRead = waitFor( [ & ]() { return r1.load()>= 2; }, 2000 );
    check(
        name + " read callback", okRead, "r1=" + std::to_string( r1.load() ) );

    // 跨线程 addHandler（run 进行中），验证 wakeup
    PollHandler h2;
    h2.fd     = p2[ 0 ];
    h2.events = PollEvent::kRead;
    h2.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( p2[ 0 ], &c, 1 ) > 0 )
        {
            ++r2;
        }
    };
    check( name + " addHandler (cross-thread)", loop.addHandler( h2 ) );
    std::this_thread::sleep_for( std::chrono::milliseconds( 80 ) );
    yynettest::fdWrite( p2[ 1 ], "z", 1 );
    bool okRead2 = waitFor( [ & ]() { return r2.load()>= 1; }, 2000 );
    check( name + " cross-thread read",
           okRead2,
           "r2=" + std::to_string( r2.load() ) );

    if ( testTimer )
    {
        // 三个实现均支持定时器（基类统一实现，4.7/4.8）
        loop.addTimer( 100, [ & ]() { ++timerFired; } );
        auto id = loop.addTimer( 100, [ & ]() { timerCancelFired = true; } );
        check( name + " cancelTimer", loop.cancelTimer( id ) );
        bool okTimer =
            waitFor( [ & ]() { return timerFired.load()>= 1; }, 2000 );
        check( name + " timer fired", okTimer );
        check( name + " timer cancelled", !timerCancelFired.load() );
    }

    // updateHandler 切到可写后立即触发
    std::atomic<int> writes { 0 };
    PollHandler h3;
    h3.fd      = p1[ 1 ];
    h3.events  = 0;
    h3.onWrite = [ & ]() { ++writes; };
    loop.addHandler( h3 );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );
    check( name + " updateHandler",
           loop.updateHandler( p1[ 1 ], PollEvent::kWrite ) );
    bool okWrite = waitFor( [ & ]() { return writes.load()> 0; }, 2000 );
    check( name + " write callback", okWrite );

    loop.removeHandler( p1[ 0 ] );
    loop.removeHandler( p1[ 1 ] );
    loop.removeHandler( p2[ 0 ] );

    loop.stop();
    runner.join();
    check( name + " stop", !loop.isRunning() );

    yynettest::fdClose( p1[ 0 ] );
    yynettest::fdClose( p1[ 1 ] );
    yynettest::fdClose( p2[ 0 ] );
    yynettest::fdClose( p2[ 1 ] );
    return true;
}

static void testEpollLoop()
{
#if defined( __linux__ )
    EpollLoop loop;
    runLoopCase( loop, "EpollLoop", true );
#else
    section( "EventLoop: EpollLoop" );
    skip( "EpollLoop", "not Linux" );
#endif
}

static void testPollLoop()
{
    PollLoop loop;
    runLoopCase( loop, "PollLoop", true );
}

static void testSelectLoop()
{
    SelectLoop loop;
    runLoopCase( loop, "SelectLoop", true ); // 4.8：SelectLoop 现已支持定时器
}

// ---------------- known_issues 4.x 回归用例 ----------------

// 依次跑三个事件循环实现（epoll 仅 Linux）
template <typename Fn>
static void forEachLoop( const char* label, Fn&& fn )
{
#if defined( __linux__ )
    {
        EpollLoop loop;
        section( std::string( label ) + ": EpollLoop" );
        fn( loop, "EpollLoop" );
    }
#endif
    {
        PollLoop loop;
        section( std::string( label ) + ": PollLoop" );
        fn( loop, "PollLoop" );
    }
    {
        SelectLoop loop;
        section( std::string( label ) + ": SelectLoop" );
        fn( loop, "SelectLoop" );
    }
}

// 4.1：未显式 init() 时直接 addHandler + run()（修复前会永久挂死）。
// 循环内 300ms 看门狗定时器兜底：若唤醒失效挂死，测试失败而非挂死。
static void noInitRunCase( EventLoopBase& loop, const std::string& name )
{
    section( "EventLoop no-init run: " + name );

    Socket::FdType pr, pw;
    if ( !yynettest::makePipe( pr, pw ) )
    {
        check( name + " pipe", false );
        return;
    }
    yynettest::setFdNonBlocking( pr );

    std::atomic<int> reads { 0 };
    std::atomic<bool> watchdogFired { false };

    PollHandler h;
    h.fd     = pr;
    h.events = PollEvent::kRead;
    h.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( pr, &c, 1 ) > 0 )
        {
            ++reads;
        }
    };

    // 关键：不调用 init()，直接 addHandler 后 run()
    check( name + " addHandler without init", loop.addHandler( h ) );

    auto wd = loop.addTimer( 300, [ & ]()
    {
        watchdogFired = true;
        loop.stop(); // 看门狗：唤醒失效导致的挂死在这里被强制打断
    } );

    std::thread runner( [ & ]() { loop.run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );
    yynettest::fdWrite( pw, "x", 1 );

    bool ok = waitFor( [ & ]() { return reads.load()>= 1; }, 2000 );
    check( name + " roundtrip without init",
           ok,
           "reads=" + std::to_string( reads.load() ) );
    check( name + " watchdog not fired", !watchdogFired.load() );
    loop.cancelTimer( wd );

    loop.stop();
    runner.join();
    check( name + " stop", !loop.isRunning() );

    yynettest::fdClose( pr );
    yynettest::fdClose( pw );
}

// 4.2：与 run() 并发调 stop()，停止请求不被覆盖吞掉。
// 2s 看门狗定时器兜底，防止缺陷回归时测试挂死。
static void concurrentStopCase( EventLoopBase& loop, const std::string& name )
{
    section( "EventLoop concurrent stop: " + name );

    std::atomic<bool> watchdogFired { false };
    auto wd = loop.addTimer( 2000, [ & ]()
    {
        watchdogFired = true;
        loop.stop();
    } );

    std::thread runner( [ & ]() { loop.run(); } );
    std::thread stopper( [ & ]()
    {
        for ( int i = 0; i < 64; ++i )
        {
            loop.stop();
        }
    } );
    stopper.join();
    loop.stop(); // 再补一刀，覆盖 stop 与 run 入口的各种交错时序
    runner.join();

    check( name + " concurrent stop effective",
           !loop.isRunning() && !watchdogFired.load() );
    loop.cancelTimer( wd );
}

// 4.9：queueInLoop / runInLoop 跨线程任务投递
static void crossThreadTaskCase( EventLoopBase& loop, const std::string& name )
{
    section( "EventLoop cross-thread tasks: " + name );

    std::atomic<int> queuedRuns { 0 };
    std::atomic<bool> ranInLoop { false };
    std::atomic<std::thread::id> taskTid { std::thread::id{} };

    // loop 未运行时投递：run() 启动后执行
    loop.queueInLoop( [ & ]() { ++queuedRuns; } );

    std::thread runner( [ & ]() { loop.run(); } );

    check( name + " queued task runs after run() starts",
           waitFor( [ & ]() { return queuedRuns.load()>= 1; }, 2000 ) );

    // 运行中跨线程投递
    loop.queueInLoop( [ & ]()
    {
        ++queuedRuns;
        taskTid = std::this_thread::get_id();
    } );
    check( name + " queueInLoop while running",
           waitFor( [ & ]() { return queuedRuns.load()>= 2; }, 2000 ) );
    check( name + " task runs on loop thread",
           taskTid.load() != std::this_thread::get_id() );

    // runInLoop：阻塞直到任务在 loop 线程执行完毕
    loop.runInLoop( [ & ]()
    {
        ranInLoop = true;
        taskTid   = std::this_thread::get_id();
    } );
    check( name + " runInLoop",
           ranInLoop.load() && taskTid.load() != std::this_thread::get_id() );

    loop.stop();
    runner.join();
    check( name + " stop", !loop.isRunning() );
}

// 4.7：定时器边界——回调内增删定时器（迭代安全）、大延迟窄化、真正移除
static void timerEdgeCase( EventLoopBase& loop, const std::string& name )
{
    section( "EventLoop timer edge: " + name );

    std::atomic<int> fired { 0 };
    std::atomic<bool> bFired { false };
    std::atomic<bool> cFired { false };

    loop.init();
    std::thread runner( [ & ]() { loop.run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );

    // 1. 定时器回调内删除其他定时器并新增定时器（迭代安全）
    auto b = loop.addTimer( 150, [ & ]() { bFired = true; } );
    loop.addTimer( 60, [ & ]()
    {
        ++fired;
        loop.cancelTimer( b );                           // 删除其他定时器
        loop.addTimer( 60, [ & ]() { cFired = true; } ); // 新增定时器
    } );

    // 2. 大延迟（40 天 > 24.8 天 int 上限）：不窄化溢出，可正常取消
    int64_t hugeDelay = 40LL * 24 * 3600 * 1000;
    auto huge         = loop.addTimer( hugeDelay, [ & ]() { bFired = true; } );
    check( name + " cancel huge (40-day) timer", loop.cancelTimer( huge ) );

    // 3. 未知 id 取消返回 false
    check( name + " cancel unknown timer", !loop.cancelTimer( 999999 ) );

    check( name + " timer A fired",
           waitFor( [ & ]() { return fired.load()>= 1; }, 2000 ) );
    check( name + " cancelled-in-callback stays cancelled", !bFired.load() );
    check( name + " timer added in callback fires",
           waitFor( [ & ]() { return cFired.load(); }, 2000 ) );

    loop.stop();
    runner.join();
}

// 4.5：用户回调抛异常被捕获，loop 不退出、继续派发、状态一致
static void exceptionCase( EventLoopBase& loop, const std::string& name )
{
    section( "EventLoop callback exception: " + name );

    Socket::FdType pr, pw;
    if ( !yynettest::makePipe( pr, pw ) )
    {
        check( name + " pipe", false );
        return;
    }
    yynettest::setFdNonBlocking( pr );

    std::atomic<int> calls { 0 };

    PollHandler h;
    h.fd     = pr;
    h.events = PollEvent::kRead;
    h.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( pr, &c, 1 ) > 0 )
        {
            ++calls;
        }
        throw std::runtime_error( "boom" );
    };

    loop.init();
    loop.addHandler( h );
    std::thread runner( [ & ]() { loop.run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 60 ) );

    yynettest::fdWrite( pw, "a", 1 );
    check( name + " first call",
           waitFor( [ & ]() { return calls.load()>= 1; }, 2000 ) );

    // 异常后循环仍存活并继续派发
    yynettest::fdWrite( pw, "b", 1 );
    check( name + " loop survives exception",
           waitFor( [ & ]() { return calls.load()>= 2; }, 2000 ) );
    check( name + " still running", loop.isRunning() );

    loop.stop();
    runner.join();
    check( name + " stop clean", !loop.isRunning() );

    yynettest::fdClose( pr );
    yynettest::fdClose( pw );
}

// 4.3②：同一轮派发中，先执行的回调 removeHandler(B) 后，B 不再被派发。
// 语义断言容忍派发顺序：B 回调只允许发生在 A 回调（含 removeHandler）之前。
static void sameRoundRemoveCase( EventLoopBase& loop, const std::string& name )
{
    section( "EventLoop same-round remove: " + name );

    Socket::FdType r1, w1, r2, w2;
    if ( !yynettest::makePipe( r1, w1 ) || !yynettest::makePipe( r2, w2 ) )
    {
        check( name + " pipe", false );
        return;
    }
    yynettest::setFdNonBlocking( r1 );
    yynettest::setFdNonBlocking( r2 );

    std::mutex orderMtx;
    std::vector<int> order; // 仅 loop 线程写入，保护性加锁
    auto record = [ & ]( int v )
    {
        std::lock_guard<std::mutex> lk( orderMtx );
        order.push_back( v );
    };

    PollHandler ha, hb;
    ha.fd     = r1;
    ha.events = PollEvent::kRead;
    ha.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( r1, &c, 1 ) > 0 )
        {
        }
        record( 1 );
        loop.removeHandler( r2 ); // 同轮移除 B
    };
    hb.fd     = r2;
    hb.events = PollEvent::kRead;
    hb.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( r2, &c, 1 ) > 0 )
        {
        }
        record( 2 );
    };

    loop.init();
    loop.addHandler( ha );
    loop.addHandler( hb );
    std::thread runner( [ & ]() { loop.run(); } );

    // 等 loop 空闲阻塞后再同时写两个管道：两个就绪事件落在同一轮
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
    yynettest::fdWrite( w1, "x", 1 );
    yynettest::fdWrite( w2, "y", 1 );
    std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) );

    bool ok;
    {
        std::lock_guard<std::mutex> lk( orderMtx );
        auto it1 = std::find( order.begin(), order.end(), 1 );
        auto it2 = std::find( order.begin(), order.end(), 2 );
        ok       = it1 != order.end() && ( it2 == order.end() || it2 < it1 );
    }
    check( name + " removed handler not dispatched in same round", ok );

    loop.stop();
    runner.join();

    yynettest::fdClose( r1 );
    yynettest::fdClose( w1 );
    yynettest::fdClose( r2 );
    yynettest::fdClose( w2 );
}

// 4.3③：数据与挂断同批到达时，先派发 onRead（尾部数据），后派发 onClose
static void hupOrderCase( EventLoopBase& loop, const std::string& name )
{
    section( "EventLoop hup order: " + name );

    Socket::FdType pr, pw;
    if ( !yynettest::makePipe( pr, pw ) )
    {
        check( name + " pipe", false );
        return;
    }
    yynettest::setFdNonBlocking( pr );

    std::mutex orderMtx;
    std::vector<char> order;
    std::atomic<int> reads { 0 };
    std::atomic<bool> closed { false };

    PollHandler h;
    h.fd     = pr;
    h.events = PollEvent::kRead;
    h.onRead = [ & ]()
    {
        char c;
        while ( yynettest::fdRead( pr, &c, 1 ) > 0 )
        {
            ++reads;
        }
        std::lock_guard<std::mutex> lk( orderMtx );
        order.push_back( 'r' );
    };
    h.onClose = [ & ]()
    {
        bool first = !closed.exchange( true );
        if ( first )
        {
            std::lock_guard<std::mutex> lk( orderMtx );
            order.push_back( 'c' );
        }
        loop.removeHandler( pr );
    };

    loop.init();
    loop.addHandler( h );
    std::thread runner( [ & ]() { loop.run(); } );
    std::this_thread::sleep_for( std::chrono::milliseconds( 80 ) );

    // 写入尾部数据后立即关闭写端：读端同轮收到 可读 + 挂断
    yynettest::fdWrite( pw, "tail", 4 );
    yynettest::fdClose( pw );
    pw = Socket::kInvalidFd;

    check( name + " tail data read",
           waitFor( [ & ]() { return reads.load()>= 4; }, 2000 ) );
#if defined( _WIN32 )
    // Windows 的 select/poll 无法在不消费数据的前提下探测对端 EOF
    // （POLLHUP 语义仅 POSIX 提供），EOF 关闭由 TCP 层 recv==0 路径
    // 处理（test_tcp 在 Win10 实机已覆盖），此处按平台跳过
    skip( name + " close delivered", "windows: loop-level HUP not detectable" );
    skip( name + " read before close", "windows: loop-level HUP not detectable" );
#else
    check( name + " close delivered",
           waitFor( [ & ]() { return closed.load(); }, 2000 ) );
    bool ok;
    {
        std::lock_guard<std::mutex> lk( orderMtx );
        auto itR = std::find( order.begin(), order.end(), 'r' );
        auto itC = std::find( order.begin(), order.end(), 'c' );
        ok       = itR != order.end() && itC != order.end() && itR < itC;
    }
    check( name + " read before close", ok );
#endif

    loop.stop();
    runner.join();

    yynettest::fdClose( pr );
    if ( pw != Socket::kInvalidFd )
    {
        yynettest::fdClose( pw );
    }
}

// ---------------- TCP ----------------

TEST_CASE( "EventLoop EpollLoop" )
{
    testEpollLoop();
}

TEST_CASE( "EventLoop PollLoop" )
{
    testPollLoop();
}

TEST_CASE( "EventLoop SelectLoop" )
{
    testSelectLoop();
}

TEST_CASE( "EventLoop no-init run (4.1)" )
{
    forEachLoop( "EventLoop no-init run",
                 []( EventLoopBase& loop, const std::string& name )
                 {
                     noInitRunCase( loop, name );
                 } );
}

TEST_CASE( "EventLoop concurrent stop (4.2)" )
{
    forEachLoop( "EventLoop concurrent stop",
                 []( EventLoopBase& loop, const std::string& name )
                 {
                     concurrentStopCase( loop, name );
                 } );
}

TEST_CASE( "EventLoop cross-thread tasks (4.9)" )
{
    forEachLoop( "EventLoop cross-thread tasks",
                 []( EventLoopBase& loop, const std::string& name )
                 {
                     crossThreadTaskCase( loop, name );
                 } );
}

TEST_CASE( "EventLoop timer edge (4.7)" )
{
    forEachLoop( "EventLoop timer edge",
                 []( EventLoopBase& loop, const std::string& name )
                 {
                     timerEdgeCase( loop, name );
                 } );
}

TEST_CASE( "EventLoop callback exception (4.5)" )
{
    forEachLoop( "EventLoop callback exception",
                 []( EventLoopBase& loop, const std::string& name )
                 {
                     exceptionCase( loop, name );
                 } );
}

TEST_CASE( "EventLoop dispatch semantics (4.3)" )
{
    forEachLoop( "EventLoop same-round remove",
                 []( EventLoopBase& loop, const std::string& name )
                 {
                     sameRoundRemoveCase( loop, name );
                 } );
    forEachLoop( "EventLoop hup order",
                 []( EventLoopBase& loop, const std::string& name )
                 {
                     hupOrderCase( loop, name );
                 } );
}
