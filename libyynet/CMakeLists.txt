# yynet 库目标：构建 + 安装 + 导出（用法与 yytools 一致）

# ---- 源文件 ----
set(YYNET_SOURCES
    src/buffer.cpp
    src/socket_address.cpp
    src/socket.cpp
    src/epoll_loop.cpp
    src/select_loop.cpp
    src/poll_loop.cpp
    src/tcp_connection.cpp
    src/tcp_server.cpp
    src/tcp_client.cpp
    src/udp_server.cpp
    src/udp_client.cpp
    src/udp_multicast.cpp
    src/udp_broadcast.cpp
    src/unix_socket.cpp
    src/heartbeat.cpp
    src/websocket.cpp
    src/iface_info.cpp
    src/net_util.cpp
    src/network_information.cpp
    src/ping.cpp
    src/sntp.cpp
    src/email_message.cpp
    src/smtp_client.cpp
    src/imap_client.cpp
    src/email_service.cpp
    src/log.cpp)

# SSH 仅在非 QNX 平台编译（QNX 7.1 SDP 不带 libssh2，ssh.cpp 的 GCC 8.3 兼容性问题也无法解决）
if(NOT (QNX OR CMAKE_SYSTEM_NAME STREQUAL "QNX"))
    list(APPEND YYNET_SOURCES src/ssh.cpp)
endif()

set(YYNET_HEADERS
    include/yynet/export.h
    include/yynet/global_macro.h
    include/yynet/endian.h
    include/yynet/buffer.h
    include/yynet/socket_address.h
    include/yynet/socket.h
    include/yynet/event_loop.h
    include/yynet/epoll_loop.h
    include/yynet/select_loop.h
    include/yynet/poll_loop.h
    include/yynet/tcp_connection.h
    include/yynet/tcp_server.h
    include/yynet/tcp_client.h
    include/yynet/udp_server.h
    include/yynet/udp_client.h
    include/yynet/udp_multicast.h
    include/yynet/udp_broadcast.h
    include/yynet/unix_socket.h
    include/yynet/heartbeat.h
    include/yynet/websocket.h
    include/yynet/iface_info.h
    include/yynet/net_util.h
    include/yynet/network_information.h
    include/yynet/ping.h
    include/yynet/sntp.h
    include/yynet/email_message.h
    include/yynet/smtp_client.h
    include/yynet/imap_client.h
    include/yynet/email_service.h
    include/yynet/ssh.h
    include/yynet/log.h
    include/yynet/version.h)

# ---- 库目标 ----
if(YYNET_BUILD_SHARED)
    add_library(yynet SHARED ${YYNET_SOURCES} ${YYNET_HEADERS})
    target_compile_definitions(yynet PRIVATE YYNET_LIBRARY)
else()
    add_library(yynet STATIC ${YYNET_SOURCES} ${YYNET_HEADERS})
    target_compile_definitions(yynet PUBLIC YYNET_STATIC)
endif()
add_library(yynet::yynet ALIAS yynet)

target_include_directories(
    yynet
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_compile_features(yynet PUBLIC cxx_std_17)

# ---- 版本与构建信息：git 短码 + __DATE__/__TIME__，每次构建刷新 ----
include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/YyBuildInfo.cmake)
yy_add_build_info(yynet
    SOURCE_DIR  ${CMAKE_CURRENT_SOURCE_DIR}/..
    HEADER      yynet/version.h
    GEN_FILE    yynet_build_info.cpp
    LABEL       yynet
    NAMESPACE   yynet
    VERSION     ${PROJECT_VERSION}
    LOG_HEADER  yynet/log.h
    LOG_MACRO   YYNET_LOG_INFO)

# QNX 7.1 SDP + GNU libstdc++（gcc_ntoaarch64le_gpp）兼容： <yvals.h> 定义 _C2=1 破坏 libstdc++ <map>，用前缀头先展开再 undef。
if(QNX OR CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_compile_options(yynet PRIVATE "-include" "${CMAKE_CURRENT_SOURCE_DIR}/platform/qnx/qnx_gpp_fix.h")
    set(CMAKE_CXX_EXTENSIONS ON) # 严格 c++17 下 <chrono>/<mutex> 解析异常
endif()

if(YYNET_USE_SELECT)
    target_compile_definitions(yynet PUBLIC YYNET_USE_SELECT_FALLBACK)
endif()

# ---- 编译选项 ----
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(yynet PRIVATE -Wall -Wextra -Wpedantic)
    if(NOT APPLE AND NOT ANDROID)
        target_compile_options(yynet PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(yynet INTERFACE -Wl,--gc-sections)
    endif()
elseif(MSVC)
    # /utf-8 已由顶层 CMakeLists 统一添加（源码含中文注释，必须按 UTF-8 解码）
    target_compile_options(yynet PRIVATE /W3 /wd4819 /wd4251)
endif()

# ---- 平台依赖 ----
find_package(Threads QUIET)

# OpenSSL（用于 SMTP SSL/TLS、SSH（libssh2 依赖）） QNX 交叉编译时 pkg-config 会泄漏宿主机 x86 的 OpenSSL（link 报 "file in wrong format"），且
# QNX 7.1 SDP 目标不带 OpenSSL，直接禁用；Android NDK 也不带 OpenSSL，同样禁用
set(_yy_have_openssl FALSE)
set(_yy_openssl_libs "")
set(_yy_openssl_inc "")
if(NOT (QNX OR CMAKE_SYSTEM_NAME STREQUAL "QNX") AND NOT ANDROID)
    find_package(OpenSSL QUIET)
    if(OPENSSL_FOUND)
        set(_yy_have_openssl TRUE)
        set(_yy_openssl_libs "OpenSSL::SSL;OpenSSL::Crypto")
    else()
        # 退回 pkg-config
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(_yy_openssl QUIET openssl)
            if(_yy_openssl_FOUND)
                set(_yy_have_openssl TRUE)
                set(_yy_openssl_libs "${_yy_openssl_LIBRARIES}")
                set(_yy_openssl_inc "${_yy_openssl_INCLUDE_DIRS}")
            endif()
        endif()
    endif()
endif()
if(_yy_have_openssl)
    target_compile_definitions(yynet PUBLIC YYNET_HAVE_OPENSSL)
    if(_yy_openssl_inc)
        target_include_directories(yynet PUBLIC ${_yy_openssl_inc})
    endif()
    target_link_libraries(yynet PUBLIC ${_yy_openssl_libs})
    message(STATUS "[yynet] OpenSSL enabled")
endif()

# libssh2（用于 SSH 客户端） QNX 7.1 SDP / Android NDK 不带 libssh2，直接禁用；其它平台自动探测，找不到则 保留 ssh.h/stub 编译（所有接口立即返回失败），由 YYNET_HAVE_SSH 门控
if(NOT (QNX OR CMAKE_SYSTEM_NAME STREQUAL "QNX") AND NOT ANDROID)
    set(_yy_have_libssh2 FALSE)
    set(_yy_ssh_libs "")
    set(_yy_ssh_inc "")

    # 头文件：手动 find_path（优先 CMAKE_PREFIX_PATH / ~/local）
    set(_ssh_inc_hints "")
    if(EXISTS "$ENV{HOME}/local/libssh2-dev/usr/include")
        list(APPEND _ssh_inc_hints "$ENV{HOME}/local/libssh2-dev/usr/include")
    endif()
    find_path(_yy_ssh_INCLUDE_DIR libssh2.h HINTS ${CMAKE_PREFIX_PATH} ${_ssh_inc_hints})

    # 库：优先 pkg-config（优先动态库，传递依赖由 .so 满足）
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(_yy_ssh QUIET libssh2)
        if(_yy_ssh_FOUND)
            set(_yy_ssh_libs "${_yy_ssh_LIBRARIES}")
            if(NOT _yy_ssh_inc AND _yy_ssh_INCLUDE_DIRS)
                set(_yy_ssh_inc "${_yy_ssh_INCLUDE_DIRS}")
            endif()
        endif()
    endif()

    if(NOT _yy_ssh_libs)
        find_library(
            _yy_ssh_LIBRARY
            NAMES ssh2 libssh2
            HINTS ${CMAKE_PREFIX_PATH} ${CMAKE_PREFIX_PATH}/lib64)
        if(_yy_ssh_LIBRARY)
            set(_yy_ssh_libs "${_yy_ssh_LIBRARY};crypto;ssl;z")
        endif()
    endif()

    if(_yy_ssh_INCLUDE_DIR AND _yy_ssh_libs)
        set(_yy_have_libssh2 TRUE)
        target_compile_definitions(yynet PUBLIC YYNET_HAVE_SSH)
        target_include_directories(yynet PUBLIC ${_yy_ssh_INCLUDE_DIR})
        target_link_libraries(yynet PUBLIC ${_yy_ssh_libs})
        message(STATUS "[yynet] SSH enabled: header=${_yy_ssh_INCLUDE_DIR} libs=${_yy_ssh_libs}")
    else()
        message(STATUS "[yynet] libssh2 not found, SSH features disabled")
    endif()
endif()

if(WIN32)
    # ws2_32 : Winsock2 套接字 iphlpapi: IcmpSendEcho（ping）、GetAdaptersAddresses（网卡枚举）
    target_link_libraries(yynet PUBLIC ws2_32 iphlpapi)
    target_compile_definitions(yynet PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
elseif(UNIX)
    if(QNX OR CMAKE_SYSTEM_NAME STREQUAL "QNX")
        # QNX 上 socket/inet 函数在 libsocket 里，必须显式链接
        target_link_libraries(yynet PUBLIC socket)
    elseif(NOT ANDROID)
        # Android bionic 把 pthread 合进 libc，不能显式链接
        target_link_libraries(yynet PUBLIC Threads::Threads)
    endif()
endif()

# ======================================================================
# 安装
# ======================================================================
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(
    TARGETS yynet
    EXPORT yynetTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(
    DIRECTORY include/yynet
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING
    PATTERN "*.h")

install(
    EXPORT yynetTargets
    FILE yynetTargets.cmake
    NAMESPACE yynet::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yynet)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/yynetConfig.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/yynetConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yynet)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/yynetConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/yynetConfig.cmake ${CMAKE_CURRENT_BINARY_DIR}/yynetConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yynet)
