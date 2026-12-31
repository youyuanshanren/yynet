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

# ssh.cpp 全平台编译（8.4）：无 libssh2 的平台（QNX 7.1 SDP / Android NDK / 交叉 编译未探测到第三方库）不会定义 YYNET_HAVE_SSH 宏，ssh.cpp 内部自动走 stub 分支
# （所有接口立即返回失败），保证 ssh.h 头文件承诺成立；只装头文件不装实现会让 QNX 消费方一调用 SshClient 就 undefined reference。
list(APPEND YYNET_SOURCES src/ssh.cpp)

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
yy_add_build_info(
    yynet
    SOURCE_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    HEADER
    yynet/version.h
    GEN_FILE
    yynet_build_info.cpp
    LABEL
    yynet
    NAMESPACE
    yynet
    VERSION
    ${PROJECT_VERSION}
    LOG_HEADER
    yynet/log.h
    LOG_MACRO
    YYNET_LOG_INFO)

# QNX 7.1 SDP + GNU libstdc++（gcc_ntoaarch64le_gpp）兼容： <yvals.h> 定义 _C2=1 破坏 libstdc++ <map>，用前缀头先展开再 undef。
if(QNX OR CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_compile_options(yynet PRIVATE "-include" "${CMAKE_CURRENT_SOURCE_DIR}/platform/qnx/qnx_gpp_fix.h")
    # 9.6：CMAKE_CXX_EXTENSIONS ON 写在 add_library 之后对已创建目标不生效 （目标属性在创建时已从目录变量快照），必须显式设置目标属性。
    set_target_properties(yynet PROPERTIES CXX_EXTENSIONS ON) # 严格 c++17 下 <chrono>/<mutex> 解析异常
endif()

if(YYNET_USE_SELECT)
    target_compile_definitions(yynet PUBLIC YYNET_USE_SELECT_FALLBACK)
endif()

# ---- 编译选项 ----
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(yynet PRIVATE -Wall -Wextra -Wpedantic)
    if(NOT APPLE AND NOT ANDROID)
        target_compile_options(yynet PRIVATE -ffunction-sections -fdata-sections)
        # 9.7：--gc-sections 此前只挂在 INTERFACE 上（仅传给下游，且对静态库自身 的 ar 打包无意义）。改为 PRIVATE 生效于自身链接（SHARED 构建时）； 并按链接器过滤——仅 GNU
        # ld / ld.gold / lld 支持，QNX qcc 自带链接器 不认识该参数，不加。
        if(NOT (QNX OR CMAKE_SYSTEM_NAME STREQUAL "QNX"))
            get_filename_component(_yy_linker_name "${CMAKE_LINKER}" NAME)
            if(_yy_linker_name MATCHES "^(ld|ld\\.bfd|ld\\.gold|ld\\.lld|lld)(-[0-9.]+)?$")
                target_link_options(yynet PRIVATE -Wl,--gc-sections)
            endif()
            unset(_yy_linker_name)
        endif()
    endif()
elseif(MSVC)
    # /utf-8 已由顶层 CMakeLists 统一添加（源码含中文注释，必须按 UTF-8 解码）
    target_compile_options(yynet PRIVATE /W3 /wd4819 /wd4251)
endif()

# ---- 平台依赖 ----
find_package(Threads QUIET)

# ======================================================================
# 第三方依赖探测（OpenSSL / libssh2 / zlib）
#
# 9.11：交叉编译（CMAKE_CROSSCOMPILING）时默认禁用宿主机 OpenSSL/libssh2 自动 探测——find_package(OpenSSL) 会命中宿主（构建机）的库，把 /usr/include 等
# include 路径传导给所有源文件，MinGW i686 交叉编译实测全库报 "bits/libc-header-start.h: No such file" 编译失败。此时 YYNET_HAVE_OPENSSL /
# YYNET_HAVE_SSH 宏不定义，ssh.cpp/email 走 stub，头文件承诺一致。 高级场景（目标机 ABI 与宿主库兼容）可用 -DYYNET_FORCE_HOST_OPENSSL=ON 覆盖。
# ======================================================================
option(YYNET_FORCE_HOST_OPENSSL "交叉编译时强制探测宿主机 OpenSSL/libssh2（仅限目标机 ABI 兼容宿主库的场景，默认关闭）" OFF)
set(_yy_detect_3rd TRUE)
if(CMAKE_CROSSCOMPILING)
    if(YYNET_FORCE_HOST_OPENSSL)
        message(WARNING "[yynet] 交叉编译下强制启用宿主 OpenSSL/libssh2 探测（YYNET_FORCE_HOST_OPENSSL=ON），" "请确认目标机 ABI 与所链接的宿主库兼容")
    else()
        set(_yy_detect_3rd FALSE)
        message(STATUS "[yynet] 交叉编译: 默认禁用宿主 OpenSSL/libssh2 探测" "（-DYYNET_FORCE_HOST_OPENSSL=ON 可覆盖）")
    endif()
endif()
if(QNX
   OR CMAKE_SYSTEM_NAME STREQUAL "QNX"
   OR ANDROID)
    # QNX 7.1 SDP 目标不带 OpenSSL/libssh2，且 pkg-config 会泄漏宿主机 x86 库 （link 报 "file in wrong format"）；Android NDK 也不带，直接禁用
    set(_yy_detect_3rd FALSE)
endif()

# ---- OpenSSL（用于 SMTP SSL/TLS、SSH（libssh2 依赖）） ----
set(_yy_have_openssl FALSE)
set(_yy_openssl_link "") # 链接项：优先 imported target（导出可重定位，9.1）
set(_yy_openssl_inc "")
set(_yy_openssl_via_targets FALSE)
if(_yy_detect_3rd)
    find_package(OpenSSL QUIET)
    if(OPENSSL_FOUND)
        set(_yy_have_openssl TRUE)
        set(_yy_openssl_via_targets TRUE)
        # 9.2：SSL 在前 Crypto 在后（libssl 依赖 libcrypto）
        set(_yy_openssl_link "OpenSSL::SSL;OpenSSL::Crypto")
    else()
        # 回退 pkg-config（裸库名兜底，仅在本机构建 tree 内可靠）
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(_yy_openssl_pc QUIET openssl)
            if(_yy_openssl_pc_FOUND)
                set(_yy_have_openssl TRUE)
                set(_yy_openssl_link "${_yy_openssl_pc_LIBRARIES}") # e.g. ssl;crypto
                set(_yy_openssl_inc "${_yy_openssl_pc_INCLUDE_DIRS}")
            endif()
        endif()
    endif()
endif()

# ---- ZLIB（libssh2 / 静态 OpenSSL 的传递依赖） ----
set(_yy_have_zlib FALSE)
if(_yy_detect_3rd)
    find_package(ZLIB QUIET)
    if(ZLIB_FOUND)
        set(_yy_have_zlib TRUE)
    endif()
endif()

# ---- libssh2（用于 SSH 客户端） ----
# 9.2：静态链接时 libssh2 在 libyynet 之后引用 SSL_*/z 符号，链接器不会回头 扫描先出现的 OpenSSL，因此链接顺序必须保证 libssh2 → OpenSSL::SSL →
# OpenSSL::Crypto → ZLIB（最终在本文件末尾统一按此顺序 target_link_libraries）。
set(_yy_have_libssh2 FALSE)
set(_yy_ssh_inc "")
set(_yy_ssh_main "") # libssh2 主库链接项（装入 yynet::libssh2 imported target）
set(_yy_ssh_private "") # 静态传递依赖（Libs.private / Requires.private）
if(_yy_detect_3rd)
    # 头文件探测（pkg-config 与 find_library 回退共用）
    set(_ssh_inc_hints "")
    if(EXISTS "$ENV{HOME}/local/libssh2-dev/usr/include")
        list(APPEND _ssh_inc_hints "$ENV{HOME}/local/libssh2-dev/usr/include")
    endif()
    find_path(_yy_ssh_INCLUDE_DIR libssh2.h HINTS ${CMAKE_PREFIX_PATH} ${_ssh_inc_hints})

    # 分支 1：pkg-config（优先动态库；静态传递依赖取 --static 的 Libs.private + Requires.private，即 crypto/z/dl 等）
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(_yy_ssh QUIET libssh2)
    endif()
    if(_yy_ssh_FOUND)
        set(_yy_have_libssh2 TRUE)
        # 9.5：此前变量名错乱——pkg-config 的 include 路径在 _yy_ssh_INCLUDE_DIRS， 旧代码判断/追加的都是从未被赋值的
        # _yy_ssh_inc/_yy_ssh_INCLUDE_DIR，导致 pkg-config 提供的头文件路径被忽略。
        if(_yy_ssh_INCLUDE_DIRS)
            set(_yy_ssh_inc "${_yy_ssh_INCLUDE_DIRS}")
        elseif(_yy_ssh_INCLUDE_DIR)
            set(_yy_ssh_inc "${_yy_ssh_INCLUDE_DIR}")
        endif()
        set(_yy_ssh_main "${_yy_ssh_LIBRARIES}") # 主库（如 ssh2）
        # 搜索目录：pkg-config 提供的 -L 只装进本机 yynet::libssh2 target （该 target 不被导出，路径不会进入 yynetTargets.cmake，9.1）
        set(_yy_ssh_dirs "${_yy_ssh_LIBRARY_DIRS}")
        # 静态传递依赖：过滤已被 imported target 覆盖的 ssl/crypto/z 与线程库/dl
        execute_process(
            COMMAND "${PKG_CONFIG_EXECUTABLE}" --static --libs libssh2
            RESULT_VARIABLE _yy_ssh_static_rc
            OUTPUT_VARIABLE _yy_ssh_static_out
            ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(_yy_ssh_static_rc EQUAL 0 AND _yy_ssh_static_out)
            separate_arguments(_yy_ssh_static_out UNIX_COMMAND "${_yy_ssh_static_out}")
            foreach(_tok IN LISTS _yy_ssh_static_out)
                if(NOT _tok MATCHES "^-l")
                    continue() # -L 搜索目录交由消费端 pkg-config 在其本机处理
                endif()
                string(SUBSTRING "${_tok}" 2 -1 _l)
                if(_l MATCHES "^(ssh2|pthread|c|dl)$")
                    continue() # 主库 / libc / 线程 / dl 单独处理
                endif()
                if(_yy_openssl_via_targets AND _l MATCHES "^(ssl|ssl3|crypto)$")
                    continue() # OpenSSL::SSL/OpenSSL::Crypto target 已覆盖
                endif()
                if(_yy_have_zlib AND _l MATCHES "^(z|zlib)$")
                    continue() # ZLIB::ZLIB target 已覆盖
                endif()
                list(APPEND _yy_ssh_private "${_l}")
            endforeach()
        endif()
    endif()

    # 分支 2：find_library 回退（绝对路径仅进本机 imported target，不导出，9.1）
    if(NOT _yy_have_libssh2)
        find_library(
            _yy_ssh_LIBRARY
            NAMES ssh2 libssh2
            HINTS ${CMAKE_PREFIX_PATH} ${CMAKE_PREFIX_PATH}/lib64)
        if(_yy_ssh_LIBRARY AND _yy_ssh_INCLUDE_DIR)
            set(_yy_have_libssh2 TRUE)
            set(_yy_ssh_inc "${_yy_ssh_INCLUDE_DIR}")
            set(_yy_ssh_main "${_yy_ssh_LIBRARY}")
            # 回退分支无 pkg-config 传递依赖信息，用 OpenSSL/ZLIB target 保证（9.2）
            if(_yy_openssl_via_targets)
                set(_yy_ssh_private "")
            endif()
        endif()
    endif()

    if(_yy_have_libssh2)
        # 封装成 yynet::libssh2 imported target：导出目标只引用该 target 名， 构建机的绝对路径/裸库名不进入 yynetTargets.cmake（9.1）；消费端由
        # yynetConfig.cmake 在其本机重新探测并创建同名 target。
        if(NOT TARGET yynet::libssh2)
            add_library(yynet::libssh2 INTERFACE IMPORTED)
        endif()
        set(_yy_ssh_items "")
        foreach(_d IN LISTS _yy_ssh_dirs)
            list(APPEND _yy_ssh_items "-L${_d}")
        endforeach()
        list(APPEND _yy_ssh_items "${_yy_ssh_main}")
        if(_yy_ssh_private)
            list(APPEND _yy_ssh_items ${_yy_ssh_private})
        endif()
        set_target_properties(yynet::libssh2 PROPERTIES INTERFACE_LINK_LIBRARIES "${_yy_ssh_items}")
    endif()
endif()

# ---- 编译定义 / include（第三方头仅库自身编译使用：公开头文件不包含 OpenSSL/libssh2 头，不做 PUBLIC include 传导，避免构建机绝对路径进入 导出目标——9.1） ----
if(_yy_have_openssl)
    target_compile_definitions(yynet PUBLIC YYNET_HAVE_OPENSSL)
    if(_yy_openssl_inc)
        target_include_directories(yynet PRIVATE ${_yy_openssl_inc})
    endif()
    message(STATUS "[yynet] OpenSSL enabled")
endif()
if(_yy_have_libssh2)
    target_compile_definitions(yynet PUBLIC YYNET_HAVE_SSH)
    if(_yy_ssh_inc)
        target_include_directories(yynet PRIVATE ${_yy_ssh_inc})
    endif()
    message(STATUS "[yynet] SSH enabled: inc=${_yy_ssh_inc} main=${_yy_ssh_main}")
else()
    message(STATUS "[yynet] libssh2 not found, SSH features disabled (stub)")
endif()

# ---- 统一链接（顺序敏感，9.2）：libssh2 → OpenSSL::SSL → OpenSSL::Crypto → ZLIB ----
set(_yy_link_items "")
if(_yy_have_libssh2)
    list(APPEND _yy_link_items yynet::libssh2)
endif()
if(_yy_have_openssl)
    list(APPEND _yy_link_items ${_yy_openssl_link})
endif()
if(_yy_have_libssh2 AND _yy_have_zlib)
    list(APPEND _yy_link_items ZLIB::ZLIB)
endif()
if(_yy_link_items)
    target_link_libraries(yynet PUBLIC ${_yy_link_items})
endif()
unset(_yy_link_items)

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
        if(Threads_FOUND) # 9.3：仅在线程库目标存在时链接
            target_link_libraries(yynet PUBLIC Threads::Threads)
        endif()
        # 9.3：静态 OpenSSL 依赖 dl（dlopen），Linux 上在 Threads 之后补链
        target_link_libraries(yynet PUBLIC ${CMAKE_DL_LIBS})
    endif()
endif()

# ======================================================================
# 包配置开关（供 cmake/yynetConfig.cmake.in 条件化 find_dependency，9.3/9.1）
# ======================================================================
set(YYNET_WITH_OPENSSL 0)
set(YYNET_WITH_ZLIB 0)
set(YYNET_WITH_SSH 0)
if(_yy_have_openssl)
    set(YYNET_WITH_OPENSSL 1)
endif()
if(_yy_have_zlib)
    set(YYNET_WITH_ZLIB 1)
endif()
if(_yy_have_libssh2)
    set(YYNET_WITH_SSH 1)
endif()

# 构建特性清单：scripts/package.sh 随预编译包分发，消费端据此按实际构建配置 链接第三方依赖并回填 PUBLIC 编译宏（9.4）。file(GENERATE) 内容不变不重写。
file(
    GENERATE
    OUTPUT "${CMAKE_BINARY_DIR}/yynet_features.cmake"
    CONTENT
        "set(YYNET_PKG_WITH_OPENSSL ${YYNET_WITH_OPENSSL})
set(YYNET_PKG_WITH_ZLIB ${YYNET_WITH_ZLIB})
set(YYNET_PKG_WITH_SSH ${YYNET_WITH_SSH})
set(YYNET_PKG_USE_SELECT_FALLBACK ${YYNET_USE_SELECT})
")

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
