cmake_minimum_required(VERSION 3.10)

include_directories(../libyynet/include ./catch)

set(EXECUTABLE_OUTPUT_PATH ${CMAKE_BINARY_DIR}/bin/catch_test)

if(MSVC)
    # /utf-8：源码为 UTF-8 无 BOM 注释，否则 MSVC 按系统代码页解码会解析出错 /Zc:preprocessor：启用 conforming 预处理器，行为与 GCC 下的宏展开一致
    set(COMMON_COMPILE_OPTIONS /utf-8 /Zc:preprocessor /wd4819 /wd4251)
endif()

if(WIN32)
    # 与库保持一致：测试里直接用 CRT 函数，不报弃用警告
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

if(QNX OR CMAKE_SYSTEM_NAME STREQUAL "QNX")
    # 与 libyynet 同款 QNX 兼容：yvals.h 的 _C2=1 会破坏 libstdc++ <map>， CatchMain/CatchPch/各测试目标都要带前缀头，且选项须与 PCH 一致
    set(QNX_GPP_FIX_HEADER ${CMAKE_SOURCE_DIR}/libyynet/platform/qnx/qnx_gpp_fix.h)
endif()

# =============================================================================
# Catch2 编译性能约定（改动本文件前请先读） 1) 测试按 API 模块拆成多个 TU（原 test_yynet.cpp 单文件已拆开），每个模块 一个可执行文件，失败时能直接定位到模块，也便于只编单个目标。 2) Catch2
# v2 实现体只在 catch_main.cpp 中展开 —— 它是本目录唯一 #define CATCH_CONFIG_MAIN 的 TU。其余测试源文件只包含声明头。此前单文件测试 把实现体编进唯一 TU，-O3 下单 TU 约
# 21s；拆分后每个 TU 约 2s。 3) catch.hpp 由 CatchPch 预编译一次，各测试目标 REUSE_FROM 复用同一份 .gch （约 90MB）；若改为每个目标各自生成，磁盘占用会涨到约 1.4GB。 4)
# 任何 CATCH_CONFIG_* 宏都必须在 CatchMain / CatchPch / 各测试目标三处保持一致。 编译器会比对宏集合，不一致时 PCH 直接失效并静默回退全量解析（等于白做）。 5) MSVC 下 PCH
# 的命令行选项也必须与使用方一致，否则报 "C2855: command-line option inconsistent with precompiled header"。 所以 COMMON_COMPILE_OPTIONS 要同时给到
# CatchMain / CatchPch / 各测试目标。
# =============================================================================
set(CATCH_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/catch)
set(CATCH_HEADER ${CATCH_INCLUDE_DIR}/catch.hpp)
set(CATCH_HAVE_PCH FALSE)
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.16)
    set(CATCH_HAVE_PCH TRUE)
endif()

# ---- Catch2 实现体：全工程只编译一次 ----
add_library(CatchMain STATIC catch_main.cpp)
target_include_directories(CatchMain PUBLIC ${CATCH_INCLUDE_DIR})
if(MSVC)
    target_compile_options(CatchMain PRIVATE ${COMMON_COMPILE_OPTIONS})
endif()
if(QNX_GPP_FIX_HEADER)
    target_compile_options(CatchMain PRIVATE "-include" ${QNX_GPP_FIX_HEADER})
endif()

# ---- 预编译头载体：仅为生成唯一一份 catch.hpp 的 PCH，不链接进测试 ----
if(CATCH_HAVE_PCH)
    add_library(CatchPch STATIC catch_pch.cpp)
    target_include_directories(CatchPch PUBLIC ${CATCH_INCLUDE_DIR})
    if(MSVC)
        target_compile_options(CatchPch PRIVATE ${COMMON_COMPILE_OPTIONS})
    endif()
    if(QNX_GPP_FIX_HEADER)
        target_compile_options(CatchPch PRIVATE "-include" ${QNX_GPP_FIX_HEADER})
    endif()
    target_precompile_headers(CatchPch PRIVATE ${CATCH_HEADER})
    # PCH 的编译选项必须与使用方逐一相同，否则编译器会静默丢弃 PCH： 可执行目标拿到的是 PIE 选项（通常是 -fPIE），而静态库的 POSITION_INDEPENDENT_CODE 给的是
    # -fPIC，二者不兼容，这里显式对齐。
    if(CMAKE_CXX_COMPILE_OPTIONS_PIE)
        set_target_properties(CatchPch PROPERTIES POSITION_INDEPENDENT_CODE OFF)
        target_compile_options(CatchPch PRIVATE ${CMAKE_CXX_COMPILE_OPTIONS_PIE})
    endif()
endif()

file(GLOB _src "./test_*.cpp")

foreach(_var ${_src})
    get_filename_component(_file_name ${_var} NAME_WE)
    add_executable(${_file_name} ${_var})
    target_link_libraries(${_file_name} yynet::yynet CatchMain)
    if(MSVC)
        target_compile_options(${_file_name} PRIVATE ${COMMON_COMPILE_OPTIONS})
    endif()
    if(QNX_GPP_FIX_HEADER)
        target_compile_options(${_file_name} PRIVATE "-include" ${QNX_GPP_FIX_HEADER})
    endif()
    if(CATCH_HAVE_PCH)
        target_precompile_headers(${_file_name} REUSE_FROM CatchPch)
    endif()
    # Catch2 在 Android 上会调用 __android_log_write，需要链接 -llog
    if(ANDROID)
        target_link_libraries(${_file_name} log)
    endif()
    add_test(NAME ${_file_name} COMMAND $<TARGET_FILE:${_file_name}> -s -r compact)
endforeach()
