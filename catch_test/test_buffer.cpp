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

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <netinet/in.h>
#include <set>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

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
}


TEST_CASE( "Buffer" )
{
    testBuffer();
}
