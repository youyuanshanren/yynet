/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   源码文件：export.h
 * @file    export.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#if defined( _WIN32 ) || defined( __CYGWIN__ )
#ifdef YYNET_LIBRARY
#define YYNET_API __declspec( dllexport )
#elif defined( YYNET_STATIC )
#define YYNET_API
#else
#define YYNET_API __declspec( dllimport )
#endif
#else
#if defined( YYNET_LIBRARY )
#define YYNET_API __attribute__( ( visibility( "default" ) ) )
#else
#define YYNET_API
#endif
#endif
