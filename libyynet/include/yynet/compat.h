/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   跨平台类型/系统头文件兼容层（Windows / POSIX）
 * @file    compat.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          统一收敛各平台差异，避免每个源文件重复写 #if defined(_WIN32)：
 *            - socket 相关系统头文件
 *            - socklen_t / ssize_t 类型
 *            - sockaddr_un（Windows 从 Win10 1803 起支持 AF_UNIX）
 *            - 特性宏 YYNET_HAS_*
 ************************************************************************/

#pragma once

#include <cstddef>

#if defined( _WIN32 )

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

// winsock2.h 必须在 windows.h 之前包含
#include <winsock2.h>
#include <ws2tcpip.h>
#include <basetsd.h>

// Windows SDK 把 sockaddr_un / UNIX_PATH_MAX 放在 afunix.h（共享头）。
// 需要 Windows 10 1803 及以上才真正支持 AF_UNIX 套接字。
#if defined( __has_include )
#if __has_include( <afunix.h> )
#include <afunix.h>
#define YYNET_HAS_AFUNIX_HEADER 1
#endif
#else
#include <afunix.h>
#define YYNET_HAS_AFUNIX_HEADER 1
#endif

// Windows 没有 socklen_t / ssize_t，统一补齐
typedef int socklen_t;

// MinGW 的 corecrt.h 已定义 ssize_t 并置 _SSIZE_T_DEFINED，
// 重复定义会与 SSIZE_T（带 __w64 修饰）冲突
#if !defined( YYNET_SSIZE_T_DEFINED ) && !defined( _SSIZE_T_DEFINED )
#define YYNET_SSIZE_T_DEFINED
typedef SSIZE_T ssize_t;
#endif

// ---- 特性宏 ----
#if defined( YYNET_HAS_AFUNIX_HEADER )
#define YYNET_HAS_UNIX_SOCKET 1
#else
#define YYNET_HAS_UNIX_SOCKET 0
#endif

// Windows 没有 poll(2)/epoll(7)，只有 WSAPoll（Vista 起）
#define YYNET_HAS_POLL 0
#define YYNET_HAS_SELECT 1
#define YYNET_HAS_EPOLL 0

#else  // POSIX (Linux / Android / QNX / macOS)

// ---- 特性宏 ----
#define YYNET_HAS_UNIX_SOCKET 1
#define YYNET_HAS_POLL 1
#define YYNET_HAS_SELECT 1

#if defined( __linux__ )
#define YYNET_HAS_EPOLL 1
#else
#define YYNET_HAS_EPOLL 0
#endif

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#endif  // _WIN32

// ---- 紧凑对齐 ----
// MSVC 用 __pragma，GCC/Clang 不支持 __pragma，用等价的 _Pragma。
// 用法：
//   YYNET_PACK_BEGIN
//   struct X { ... } YYNET_PACKED;
//   YYNET_PACK_END
#if defined( _MSC_VER )
#define YYNET_PACK_BEGIN __pragma( pack( push, 1 ) )
#define YYNET_PACK_END __pragma( pack( pop ) )
#define YYNET_PACKED
#else
#define YYNET_PACK_BEGIN _Pragma( "pack(push, 1)" )
#define YYNET_PACK_END _Pragma( "pack(pop)" )
#define YYNET_PACKED __attribute__( ( packed ) )
#endif
