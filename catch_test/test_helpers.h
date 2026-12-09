/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试公共辅助：PASS/SKIP 记录、轮询等待、时间戳
 * @file    test_helpers.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *   由 test_yynet.cpp 顶层 static 函数抽出，供拆分后的各测试 TU 共享。
 *   改为 inline：多 TU 包含时语义与 static 等价，且不会重复定义。
 *   注意本文件不定义任何 CATCH_CONFIG_* 宏 —— 宏集合必须与 catch_pch.cpp
 *   及各测试 TU 保持一致，否则预编译头会被编译器判定不匹配而丢弃。
 * ************************************************************************/
#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

#include "catch.hpp"

// 断言结果统计（沿用旧 selftest 的 PASS/SKIP 输出语义）
inline void check( const std::string& name,
                   bool ok,
                   const std::string& detail = "" )
{
    std::string msg = name;
    if ( !detail.empty() )
    {
        msg += "  -> " + detail;
    }
    if ( ok )
    {
        INFO( "  [PASS] " << msg );
    }
    else
    {
        FAIL( msg );
    }
}

inline void skip( const std::string& name, const std::string& why )
{
    INFO( "  [SKIP] " << name << "  -> " << why );
}

inline void section( const std::string& s )
{
    INFO( "== " << s << " ==" );
}

inline int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch() )
        .count();
}

// 轮询等待条件成立，最多 timeoutMs
template <typename Fn>
inline bool waitFor( Fn fn, int timeoutMs = 3000, int stepMs = 10 )
{
    int64_t deadline = nowMs() + timeoutMs;
    while ( nowMs() < deadline )
    {
        if ( fn() )
        {
            return true;
        }
        std::this_thread::sleep_for( std::chrono::milliseconds( stepMs ) );
    }
    return fn();
}
