cmake_minimum_required(VERSION 3.14)

project(yynet
    LANGUAGES CXX
    VERSION 1.0.0
    DESCRIPTION "Lightweight network primitives: socket / tcp / udp / epoll / websocket / uds / ping / sntp")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---- 构建开关 ----
option(YYNET_BUILD_SHARED "Build yynet as a shared library (default: static)" OFF)
option(BUILD_DEMO         "Build demo executables"                           OFF)
option(BUILD_TESTS        "Build Catch2 unit tests"                           OFF)
option(YYNET_USE_SELECT   "Force select() fallback even on Linux"            OFF)

# ---- 库 ----
add_subdirectory(libyynet)

# ---- Demo ----
if(BUILD_DEMO)
    add_subdirectory(demo)
endif()

# ---- Catch2 单元测试 ----
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(catch_test)
endif()
