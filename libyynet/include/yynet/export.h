#pragma once

#if defined(_WIN32) || defined(__CYGWIN__)
    #ifdef YYNET_LIBRARY
        #define YYNET_API __declspec(dllexport)
    #elif defined(YYNET_STATIC)
        #define YYNET_API
    #else
        #define YYNET_API __declspec(dllimport)
    #endif
#else
    #if defined(YYNET_LIBRARY)
        #define YYNET_API __attribute__((visibility("default")))
    #else
        #define YYNET_API
    #endif
#endif
