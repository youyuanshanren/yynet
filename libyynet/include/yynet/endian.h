/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   简单的主机字节序 <-> 网络字节序工具。
 * @file    endian.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <cstdint>

// 简单的主机字节序 <-> 网络字节序工具。
// 仅靠编译器内置 + C++17 constexpr，无外部依赖。

#if defined( __linux__ ) || defined( __APPLE__ ) || defined( __ANDROID__ )
#include <arpa/inet.h>
#define YYNET_HAVE_HTONS 1
#endif

namespace yynet {

inline uint16_t htons( uint16_t v )
{
#if defined( YYNET_HAVE_HTONS )
    return ::htons( v );
#else
    return ( v << 8 ) | ( v >> 8 );
#endif
}

inline uint16_t ntohs( uint16_t v )
{
    return htons( v );
}

inline uint32_t htonl( uint32_t v )
{
#if defined( YYNET_HAVE_HTONS )
    return ::htonl( v );
#else
    return ( ( v & 0x000000FFu ) << 24 ) | ( ( v & 0x0000FF00u ) << 8 )
           | ( ( v & 0x00FF0000u ) >> 8 ) | ( ( v & 0xFF000000u ) >> 24 );
#endif
}

inline uint32_t ntohl( uint32_t v )
{
    return htonl( v );
}

}  // namespace yynet
