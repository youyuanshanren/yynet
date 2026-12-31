/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 单元测试：Buffer
 * @file    test_buffer.cpp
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
// ---------------- Buffer ----------------
static void testBuffer()
{
    section( "Buffer" );
    Buffer b( 4 );
    b.append( std::string( "hello" ) );
    check( "append/readableBytes",
           b.readableBytes() == 5,
           "readable=" + std::to_string( b.readableBytes() ) );
    check( "peek", std::string( b.peek(), 5 ) == "hello" );
    check( "totalCapacity", b.totalCapacity()>= 5 );
    check( "writableBytes",
           b.writableBytes() == b.totalCapacity() - b.readableBytes() );
    b.append( std::string( "\r\nworld" ) );
    check( "findCRLF",
           b.findCRLF() == 5,
           "pos=" + std::to_string( b.findCRLF() ) );
    check( "findNewline",
           b.findNewline() == 6,
           "pos=" + std::to_string( b.findNewline() ) );
    std::string line = b.readAsString( 7 );
    check( "readAsString", line == "hello\r\n", "got=[" + line + "]" );
    b.retrieveAll();
    check( "retrieveAll", b.readableBytes() == 0 );

    // 扩容
    std::string big( 8192, 'x' );
    b.append( big );
    check( "grow", b.readableBytes() == big.size() );
    std::string back = b.readAsString();
    check( "grow content", back == big );

    // reserve / hasWritten / read / retrieve / swap
    Buffer c( 8 );
    c.reserve( 4096 );
    check( "reserve",
           c.totalCapacity()>= 4096,
           "cap=" + std::to_string( c.totalCapacity() ) );

    char* w = c.writable();
    std::memcpy( w, "abcd", 4 );
    c.hasWritten( 4 );
    check( "hasWritten", c.readableBytes() == 4 );

    char out[ 8 ] = {};
    size_t n      = c.read( out, 2 );
    check( "read(void*)", n == 2 && std::string( out, 2 ) == "ab" );
    check( "readable after read", c.readableBytes() == 2 );

    c.append( "WXYZ" );
    c.retrieve( 2 );  // 丢掉 "cd"
    check( "retrieve",
           std::string( c.peek(), c.readableBytes() ) == "WXYZ",
           "left=[" + std::string( c.peek(), c.readableBytes() ) + "]" );

    Buffer e;
    e.append( "22" );
    c.swap( e );
    check( "swap",
           std::string( c.peek(), c.readableBytes() ) == "22"
               && std::string( e.peek(), e.readableBytes() ) == "WXYZ" );

    check( "npos", Buffer::npos == std::string::npos );

    // ---- 3.9 自追加 UAF：append 自身内存后内容必须正确 ----
    section( "Buffer self-append / extreme retrieve / reserve" );
    {
        Buffer s( 4 );
        s.append( "abcdef" );
        // 触发扩容：源指针在自身缓冲区内，扩容/搬移后不得使用失效指针
        s.append( s.peek(), s.readableBytes() );
        check( "self-append doubles content",
               s.readableBytes() == 12 &&
                   std::string( s.peek(), 12 ) == "abcdefabcdef",
               "got=[" + std::string( s.peek(), s.readableBytes() ) + "]" );

        // 从缓冲区中部自追加
        Buffer m( 4 );
        m.append( "0123456789" );
        m.retrieve( 2 ); // 可读 "23456789"
        m.append( m.peek() + 1, 3 ); // 追加 "345"，仍可能触发搬移/扩容
        check( "mid-buffer self-append",
               std::string( m.peek(), m.readableBytes() ) == "23456789345",
               "got=[" + std::string( m.peek(), m.readableBytes() ) + "]" );

        // 越界 retrieve：不超过可读字节数，索引归零
        Buffer r;
        r.append( "hi" );
        r.retrieve( 1000 );
        check( "retrieve beyond readable clamps",
               r.readableBytes() == 0 && r.totalCapacity()>= 2 );
        r.retrieve( 5 ); // 空缓冲 retrieve 不崩
        check( "retrieve on empty", r.readableBytes() == 0 );

        // reserve(0) / hasWritten 截断
        Buffer z( 8 );
        z.reserve( 0 );
        check( "reserve(0)", z.totalCapacity() == 8 );
        z.reserve( z.totalCapacity() * 4 );
        check( "reserve grow", z.totalCapacity()>= 32 );
        char* w2 = z.writable();
        std::memset( w2, 'q', z.writableBytes() );
        z.hasWritten( z.totalCapacity() + 100 ); // 超写索引截断到容量
        check( "hasWritten clamps to capacity",
               z.readableBytes() == z.totalCapacity(),
               "readable=" + std::to_string( z.readableBytes() ) +
                   " cap=" + std::to_string( z.totalCapacity() ) );

        // 全部读空后 reserve 再写：索引复位路径
        z.retrieveAll();
        z.reserve( 1024 );
        z.append( "again" );
        check( "write after retrieveAll+reserve",
               std::string( z.peek(), 5 ) == "again" );

        // 大数据自追加（跨扩容多轮）
        Buffer big( 8 );
        std::string payload( 3000, 'y' );
        big.append( payload );
        big.append( big.peek(), big.readableBytes() );
        bool okBig = big.readableBytes() == 6000;
        for ( size_t i = 0; okBig && i< 6000; ++i )
        {
            okBig = big.peek()[ i ] == 'y';
        }
        check( "big self-append", okBig );
    }
}


TEST_CASE( "Buffer" )
{
    testBuffer();
}
