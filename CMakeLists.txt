cmake_minimum_required(VERSION 3.14)

project(
    yynet
    LANGUAGES CXX
    VERSION 1.2.1
    DESCRIPTION "Lightweight network primitives: socket / tcp / udp / epoll / websocket / uds / ping / sntp")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---- 构建开关 ----
option(YYNET_BUILD_SHARED "Build yynet as a shared library (default: static)" OFF)
option(BUILD_DEMO "Build demo executables" OFF)
option(BUILD_TESTS "Build Catch2 unit tests" OFF)
option(YYNET_USE_SELECT "Force select() fallback even on Linux" OFF)
option(YYNET_BUILD_DOC "Build Doxygen documentation (requires Doxygen installed)" OFF)
option(YYNET_BUILD_DOC_PDF "Also generate PDF documentation (requires LaTeX)" OFF)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/YyBuildEnv.cmake")
yy_print_build_env(
    PREFIX
    "[yynet]"
    VARS
    YYNET_BUILD_SHARED
    BUILD_DEMO
    BUILD_TESTS
    YYNET_USE_SELECT)

# ---- MSVC 编译选项 ----
# 本工程源码统一为 UTF-8 无 BOM，且注释中含大量中文。MSVC 默认按系统 ANSI 代码页（本机为 936/GBK）解码源文件，会把中文注释里的字节误判成引号/反斜杠， 直接导致语法错误（常见表现为 "syntax
# error: '}'" 与 "unexpected end-of-file"）。 因此必须显式加 /utf-8，让编译器按 UTF-8 解码源码与字符串字面量。
if(MSVC)
    add_compile_options(/utf-8)
    # 直接调用 CRT 字符串/文件函数，不弹弃用警告
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    # 导出符号需要 dllexport，静态库下由 YYNET_STATIC 关闭
    add_compile_definitions(_WINSOCK_DEPRECATED_NO_WARNINGS)
    # 目标平台固定为 Windows 10：IP_ADAPTER_ADDRESSES_LH / WSAPoll / IcmpSendEcho 等 Vista+ 接口都依赖 _WIN32_WINNT >= 0x0600，
    # 不显式定义会退化到 XP 版结构体，缺 Speed / Prefix 字段。
    add_compile_definitions(_WIN32_WINNT=0x0A00 WINVER=0x0A00)
endif()

# ---- 库 ----
add_subdirectory(libyynet)

# ---- Doxygen 文档 ----
if(YYNET_BUILD_DOC)
    include("${CMAKE_CURRENT_SOURCE_DIR}/docs/doxygen/generate_docs.cmake")
endif()

# ---- Demo ----
if(BUILD_DEMO)
    add_subdirectory(demo)
endif()

# ---- Catch2 单元测试 ----
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(catch_test)
endif()
