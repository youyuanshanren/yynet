/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   Unix Domain Socket demo：一个线程做 server，一个线程做 client。
 * @file    demo_unix_socket.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          POSIX 用 fork() 起子进程；Windows 没有 fork，且 AF_UNIX
 *          从 Windows 10 1803 起才支持，所以这里统一改用线程实现，
 *          一份代码在 Linux / Android / QNX / Windows 上都能跑。
 ************************************************************************/

#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

#include "yynet/unix_socket.h"

#if defined( _WIN32 )
#include <windows.h>
#endif

#if defined( _WIN32 )
// Windows 的 AF_UNIX 只接受绝对路径，且会在磁盘上创建套接字文件。
// 放在用户临时目录下：C 盘根目录普通用户没有写权限。
static std::string defaultUdsPath()
{
    char buf[ MAX_PATH ] = {};
    DWORD n = ::GetTempPathA( sizeof( buf ), buf );
    std::string dir = ( n > 0 ) ? std::string( buf, n ) : std::string( ".\\" );
    return dir + "yynet_uds_demo.sock";
}
#else
static std::string defaultUdsPath()
{
    return "/tmp/yynet_uds_demo.sock";
}
#endif

int main( int argc, char** argv )
{
    const std::string kPath = ( argc > 1 ) ? argv[ 1 ] : defaultUdsPath();

    std::atomic<bool> serverReady { false };

    // ---- server 线程 ----
    std::thread serverThread(
        [ &kPath, &serverReady ]()
        {
            yynet::UnixSocket srv;
            if ( !srv.listen( kPath ) )
            {
                std::cerr << "[server] listen failed on " << kPath << "\n";
                return;
            }
            std::cout << "[server] listening on " << kPath << "\n" << std::flush;
            serverReady.store( true );

            auto conn = srv.accept();
            if ( !conn.isValid() )
            {
                std::cerr << "[server] accept failed\n";
                return;
            }
            std::cout << "[server] accepted\n" << std::flush;

            char buf[ 1024 ] = {};
            ssize_t n        = conn.recv( buf, sizeof( buf ) );
            if ( n > 0 )
            {
                std::cout << "[server] recv: " << buf << "\n" << std::flush;
                conn.send( buf, static_cast<size_t>( n ) );
            }
        } );

    // 等 server 起来
    for ( int i = 0; i < 100 && !serverReady.load(); ++i )
    {
        std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
    }
    if ( !serverReady.load() )
    {
        std::cerr << "server start timeout\n";
        serverThread.join();
        return 1;
    }

    // ---- client ----
    yynet::UnixSocket cli;
    if ( !cli.connect( kPath ) )
    {
        std::cerr << "[client] connect failed\n";
        serverThread.join();
        return 1;
    }
    std::cout << "[client] connected\n" << std::flush;

    cli.send( "uds hello", 9 );

    char buf[ 1024 ] = {};
    ssize_t n        = cli.recv( buf, sizeof( buf ) );
    std::cout << "[client] recv echo: " << buf << " (" << n << " bytes)\n"
              << std::flush;

    serverThread.join();
#if defined( _WIN32 )
    // Windows 的 AF_UNIX 会在磁盘上创建套接字文件
    ::DeleteFileA( kPath.c_str() );
#else
    ::unlink( kPath.c_str() );
#endif
    std::cout << "done\n";
    return 0;
}
