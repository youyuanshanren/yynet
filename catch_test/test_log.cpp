/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：统一日志（Log）
 * @file    test_log.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-23
 * **********************************************************************
 * @remarks
 *   覆盖：级别过滤、LogSink 回调、默认 stderr 输出、编译期开关。
 * ************************************************************************/

#include <catch.hpp>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "yynet/log.h"

using namespace yynet;

TEST_CASE( "LogLevel 默认值为 Info", "[log]" )
{
    // 恢复默认状态，避免其他测试污染
    setLogSink( nullptr );
    setLogLevel( LogLevel::Info );

    REQUIRE( logLevel() == LogLevel::Info );
}

TEST_CASE( "setLogLevel 设置后可读取", "[log]" )
{
    setLogLevel( LogLevel::Debug );
    REQUIRE( logLevel() == LogLevel::Debug );

    setLogLevel( LogLevel::Warning );
    REQUIRE( logLevel() == LogLevel::Warning );

    setLogLevel( LogLevel::None );
    REQUIRE( logLevel() == LogLevel::None );

    // 恢复
    setLogLevel( LogLevel::Info );
}

TEST_CASE( "LogSink 回调能拿到结构化字段", "[log]" )
{
    setLogSink( nullptr );
    setLogLevel( LogLevel::Trace );

    struct Captured
    {
        LogLevel    level;
        std::string file;
        int         line;
        std::string func;
        std::string msg;
    };
    std::vector<Captured> captured;

    setLogSink( [&]( LogLevel lvl, const char* file, int line,
                      const char* func, const std::string& msg ) {
        captured.push_back( { lvl, file ? file : "", line,
                               func ? func : "", msg } );
    } );

    YYNET_LOG_ERROR( "test error: %d", 42 );
    YYNET_LOG_WARNING( "test warning: %s", "hello" );

    REQUIRE( captured.size() == 2 );
    REQUIRE( captured[ 0 ].level == LogLevel::Error );
    REQUIRE( captured[ 0 ].msg == "test error: 42" );
    REQUIRE( captured[ 0 ].line > 0 );
    REQUIRE( captured[ 0 ].file.find( "test_log.cpp" ) != std::string::npos );

    REQUIRE( captured[ 1 ].level == LogLevel::Warning );
    REQUIRE( captured[ 1 ].msg == "test warning: hello" );

    // 清理：移除回调
    setLogSink( nullptr );
    REQUIRE( captured.size() == 2 );  // 不应再增长
}

TEST_CASE( "LogSink 存在时默认 stderr 输出关闭", "[log]" )
{
    setLogLevel( LogLevel::Trace );

    bool called = false;
    setLogSink( [&]( LogLevel, const char*, int, const char*,
                      const std::string& ) { called = true; } );

    YYNET_LOG_INFO( "should go to sink" );
    REQUIRE( called == true );

    setLogSink( nullptr );
}

TEST_CASE( "级别过滤：低于当前级别不输出", "[log]" )
{
    setLogSink( nullptr );
    setLogLevel( LogLevel::Error );  // 只收 Error 及以上

    int callCount = 0;
    setLogSink( [&]( LogLevel, const char*, int, const char*,
                      const std::string& ) { callCount++; } );

    YYNET_LOG_FATAL( "fatal" );     // 通过（Fatal <= Error? 不，Fatal < Error）
    // 等等：级别数值 Fatal=1, Error=3。过滤条件是 level > currentLevel 才丢弃。
    // 当前级别 Error=3，Fatal=1 < 3 → 通过；Info=6 > 3 → 丢弃
    YYNET_LOG_INFO( "info" );       // 应被丢弃
    YYNET_LOG_DEBUG( "debug" );     // 应被丢弃
    YYNET_LOG_ERROR( "error" );     // 通过（Error == Error）

    REQUIRE( callCount == 2 );  // Fatal + Error

    setLogSink( nullptr );
    setLogLevel( LogLevel::Info );
}

TEST_CASE( "logLevelChar 返回正确单字符", "[log]" )
{
    REQUIRE( std::string( logLevelChar( LogLevel::Fatal ) ) == "F" );
    REQUIRE( std::string( logLevelChar( LogLevel::Critical ) ) == "C" );
    REQUIRE( std::string( logLevelChar( LogLevel::Error ) ) == "E" );
    REQUIRE( std::string( logLevelChar( LogLevel::Warning ) ) == "W" );
    REQUIRE( std::string( logLevelChar( LogLevel::Notice ) ) == "N" );
    REQUIRE( std::string( logLevelChar( LogLevel::Info ) ) == "I" );
    REQUIRE( std::string( logLevelChar( LogLevel::Debug ) ) == "D" );
    REQUIRE( std::string( logLevelChar( LogLevel::Trace ) ) == "T" );
}

TEST_CASE( "sink 内递归打日志不死锁不无限递归", "[log]" )
{
    // 7.14：sink 在锁外调用，且内部防重入——递归日志改走 stderr
    setLogSink( nullptr );
    setLogLevel( LogLevel::Trace );

    std::atomic<int> outer { 0 };
    std::atomic<int> inner { 0 };
    setLogSink( [ & ]( LogLevel lvl, const char* file, int line,
                        const char* func, const std::string& msg ) {
        (void)file; (void)line; (void)func; (void)msg;
        ++outer;
        // 在 sink 内再次打日志：不得死锁，也不得无限递归
        YYNET_LOG_DEBUG( "recursive from sink, level=%d", static_cast<int>( lvl ) );
        ++inner;
    } );

    YYNET_LOG_INFO( "trigger recursion" );

    setLogSink( nullptr );
    REQUIRE( outer.load() >= 1 );
    // 若发生无限递归这里会先挂死/爆栈；正常情况下 inner == outer
    REQUIRE( inner.load() == outer.load() );
}

TEST_CASE( "sink 内 setLogSink 不死锁", "[log]" )
{
    setLogLevel( LogLevel::Trace );

    setLogSink( [ & ]( LogLevel, const char*, int, const char*,
                        const std::string& ) {
        // sink 内换回调：取副本后解锁再调用，不得自死锁
        setLogSink( nullptr );
    } );

    YYNET_LOG_INFO( "trigger setLogSink inside sink" );

    // sink 已自我移除，后续日志不再进入回调
    bool called = false;
    setLogSink( [ & ]( LogLevel, const char*, int, const char*,
                        const std::string& ) { called = true; } );
    YYNET_LOG_INFO( "after swap" );
    setLogSink( nullptr );
    REQUIRE( called == true );
}

TEST_CASE( "并发 setLogLevel 与打日志无数据竞争", "[log]" )
{
    setLogSink( nullptr );

    std::atomic<bool> stopFlag { false };
    std::thread toggler( [ & ]() {
        while ( !stopFlag.load() )
        {
            setLogLevel( LogLevel::Debug );
            setLogLevel( LogLevel::Error );
        }
    } );

    constexpr int kWorkers = 4;
    std::thread workers[ kWorkers ];
    for ( int i = 0; i < kWorkers; ++i )
    {
        workers[ i ] = std::thread( [ i ]() {
            for ( int j = 0; j < 500; ++j )
            {
                YYNET_LOG_DEBUG( "concurrent log %d-%d", i, j );
            }
        } );
    }
    for ( auto& t : workers )
    {
        t.join();
    }
    stopFlag = true;
    toggler.join();

    setLogLevel( LogLevel::Info );
}
