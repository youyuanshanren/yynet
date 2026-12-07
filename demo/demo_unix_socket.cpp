/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   Unix Domain Socket demo：子进程做 server，父进程做 client。
 * @file    demo_unix_socket.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

/************************************************************************
 * @brief   Unix Domain Socket demo：子进程做 server，父进程做 client。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
#include <cstring>
#include <iostream>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#include "yynet/unix_socket.h"

int main()
{
    const std::string kPath = "/tmp/nb_uds_demo.sock";
    ::unlink( kPath.c_str() );

    pid_t pid = ::fork();

    if ( pid == 0 )
    {
        // 子进程：server
        yynet::UnixSocket srv;
        if ( !srv.listen( kPath ) )
        {
            std::cerr << "server listen failed\n";
            _exit( 1 );
        }
        std::cout << "[server] listening on " << kPath << "\n";

        auto conn = srv.accept();
        std::cout << "[server] accepted\n";

        char buf[ 1024 ] = {};
        ssize_t n        = conn.recv( buf, sizeof( buf ) );
        if ( n > 0 )
        {
            std::cout << "[server] recv: " << buf << "\n";
            conn.send( buf, static_cast<size_t>( n ) );
        }
        _exit( 0 );
    }

    // 父进程：client
    std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );

    yynet::UnixSocket cli;
    if ( !cli.connect( kPath ) )
    {
        std::cerr << "client connect failed\n";
        return 1;
    }
    std::cout << "[client] connected\n";

    cli.send( "uds hello", 9 );

    char buf[ 1024 ] = {};
    ssize_t n        = cli.recv( buf, sizeof( buf ) );
    std::cout << "[client] recv echo: " << buf << " (" << n << " bytes)\n";

    int status = 0;
    ::waitpid( pid, &status, 0 );
    ::unlink( kPath.c_str() );
    std::cout << "done\n";
    return 0;
}
