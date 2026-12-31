# =============================================================================
# yynetConfig.cmake — find_package(yynet) 支持（预编译包）
#
# 用法（消费方，任选其一）： find_package(yynet REQUIRED HINTS ${CMAKE_SOURCE_DIR}/3rd/yynet/cmake/yynet NO_CMAKE_FIND_ROOT_PATH)
# target_link_libraries(<tgt> PRIVATE yynet::yynet)
#
# 提供目标： yynet::yynet        —— 按 YYNET_USE_SHARED 指向下面两者之一（默认静态） yynet::yynet_static —— libyynet.a yynet::yynet_shared
# —— libyynet.so
#
# 输出变量： YYNET_FOUND / YYNET_VERSION / YYNET_INCLUDE_DIR / YYNET_LIBRARY YYNET_RUNTIME_LIBS —— 选择动态链接时需要随可执行文件部署的 .so 列表
#
# 选项： YYNET_USE_SHARED  ON=动态链接 libyynet.so，OFF=静态链接 libyynet.a（默认 OFF）
#
# 平台目录（lib/<dir>）由工具链自动选择： Android(NDK arm64) → android-arm64；QNX → qnx-aarch64；Linux x86_64 → linux-x64
#
# 注意：imported 库目标是 GLOBAL 的，但 ALIAS（yynet::yynet）只有目录作用域； 同一工程多处 find_package 时对"目标已存在"的情形只做补建 ALIAS。
# =============================================================================

# 本文件位于 3rd/yynet/cmake/yynet/
get_filename_component(_YYNET_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

# 版本由 scripts/package.sh 按工程版本（根 CMakeLists.txt project(VERSION)）sed 注入；占位 0.0.0 便于替换失败时被 package.sh 校验发现（9.4，不再写死
# 1.0.0）
set(YYNET_VERSION "0.0.0")
set(YYNET_INCLUDE_DIR "${_YYNET_ROOT}/include")

option(YYNET_USE_SHARED "Link yynet as a shared library (default: static)" OFF)

if(NOT TARGET yynet::yynet_static AND NOT TARGET yynet::yynet_shared)
    # ---- 平台目录判定 ----
    if(ANDROID)
        set(_YYNET_PLATFORM "android-arm64")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "QNX")
        set(_YYNET_PLATFORM "qnx-aarch64")
    elseif(
        CMAKE_SYSTEM_NAME STREQUAL "Linux"
        AND CMAKE_SIZEOF_VOID_P EQUAL 8
        AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$"
        AND NOT CMAKE_CROSSCOMPILING)
        set(_YYNET_PLATFORM "linux-x64")
    else()
        message(FATAL_ERROR "yynet: 无匹配的预编译平台目录（当前 ${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}）。"
                            "已提供：linux-x64 / android-arm64 / qnx-aarch64。")
    endif()

    set(_YYNET_LIBDIR "${_YYNET_ROOT}/lib/${_YYNET_PLATFORM}")
    if(NOT EXISTS "${_YYNET_LIBDIR}/libyynet.a" AND NOT EXISTS "${_YYNET_LIBDIR}/libyynet.so")
        message(FATAL_ERROR "yynet: ${_YYNET_LIBDIR} 下没有 libyynet.a / libyynet.so")
    endif()

    include(FindPackageHandleStandardArgs)
    find_package(Threads)

    # ---- 构建特性（package.sh 随包分发的 yynet_features.cmake，9.4）----
    # 记录预编译库实际启用的特性：OpenSSL / libssh2 / select 回退。缺省值为空 （=未知），此时按消费机探测结果尽力推断。
    set(YYNET_PKG_WITH_OPENSSL "")
    set(YYNET_PKG_WITH_ZLIB "")
    set(YYNET_PKG_WITH_SSH "")
    set(YYNET_PKG_USE_SELECT_FALLBACK "")
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/yynet_features.cmake")
        include("${CMAKE_CURRENT_LIST_DIR}/yynet_features.cmake")
    endif()

    # ---- 第三方依赖探测（消费机就地探测，路径不进入本配置的硬编码）----
    find_package(OpenSSL QUIET)
    find_package(ZLIB QUIET)
    # libssh2：pkg-config 优先，其次 find_library
    set(_YYNET_SSH2_ITEMS "")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(_YYNET_SSH2_PC QUIET libssh2)
    endif()
    if(_YYNET_SSH2_PC_FOUND)
        foreach(_d IN LISTS _YYNET_SSH2_PC_LIBRARY_DIRS)
            list(APPEND _YYNET_SSH2_ITEMS "-L${_d}")
        endforeach()
        list(APPEND _YYNET_SSH2_ITEMS "${_YYNET_SSH2_PC_LIBRARIES}")
    else()
        find_library(_YYNET_SSH2_LIB NAMES ssh2 libssh2)
        if(_YYNET_SSH2_LIB)
            set(_YYNET_SSH2_ITEMS "${_YYNET_SSH2_LIB}")
        endif()
    endif()

    # 特性推断：包内未带 yynet_features.cmake 时按消费机探测结果推断
    if(YYNET_PKG_WITH_OPENSSL STREQUAL "")
        if(OPENSSL_FOUND)
            set(YYNET_PKG_WITH_OPENSSL 1)
        else()
            set(YYNET_PKG_WITH_OPENSSL 0)
        endif()
    endif()
    if(YYNET_PKG_WITH_SSH STREQUAL "")
        if(_YYNET_SSH2_ITEMS)
            set(YYNET_PKG_WITH_SSH 1)
        else()
            set(YYNET_PKG_WITH_SSH 0)
        endif()
    endif()

    # ---- 静态库目标 ----
    if(EXISTS "${_YYNET_LIBDIR}/libyynet.a")
        # 9.4：回填 PUBLIC 编译宏，保证头文件宏状态与预编译库 ABI 一致
        set(_YYNET_DEFS "YYNET_STATIC")
        if(YYNET_PKG_WITH_OPENSSL)
            list(APPEND _YYNET_DEFS YYNET_HAVE_OPENSSL)
        endif()
        if(YYNET_PKG_WITH_SSH)
            list(APPEND _YYNET_DEFS YYNET_HAVE_SSH)
        endif()
        if(YYNET_PKG_USE_SELECT_FALLBACK)
            list(APPEND _YYNET_DEFS YYNET_USE_SELECT_FALLBACK)
        endif()
        add_library(yynet::yynet_static STATIC IMPORTED GLOBAL)
        set_target_properties(
            yynet::yynet_static
            PROPERTIES IMPORTED_LOCATION "${_YYNET_LIBDIR}/libyynet.a"
                       INTERFACE_INCLUDE_DIRECTORIES "${YYNET_INCLUDE_DIR}"
                       INTERFACE_COMPILE_DEFINITIONS "${_YYNET_DEFS}")
        # 9.4：静态库必须显式链接全部第三方传递依赖，否则消费方链接 libyynet.a 时大量 undefined reference。顺序：libssh2 → OpenSSL::SSL → OpenSSL::Crypto
        # → ZLIB → dl → Threads（链接器从左 到右解析，依赖方在先、被依赖方在后）。
        set(_YYNET_LINK "")
        if(YYNET_PKG_WITH_SSH AND _YYNET_SSH2_ITEMS)
            if(NOT TARGET yynet::libssh2)
                add_library(yynet::libssh2 INTERFACE IMPORTED GLOBAL)
                set_target_properties(yynet::libssh2 PROPERTIES INTERFACE_LINK_LIBRARIES "${_YYNET_SSH2_ITEMS}")
            endif()
            list(APPEND _YYNET_LINK yynet::libssh2)
        endif()
        if(YYNET_PKG_WITH_OPENSSL
           AND TARGET OpenSSL::SSL
           AND TARGET OpenSSL::Crypto)
            list(APPEND _YYNET_LINK OpenSSL::SSL OpenSSL::Crypto)
        elseif(YYNET_PKG_WITH_OPENSSL)
            message(WARNING "yynet: 预编译库启用了 OpenSSL，但消费机未找到 OpenSSL 开发包，" "静态链接将出现 undefined reference")
        endif()
        if(YYNET_PKG_WITH_SSH AND TARGET ZLIB::ZLIB)
            list(APPEND _YYNET_LINK ZLIB::ZLIB)
        endif()
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            list(APPEND _YYNET_LINK ${CMAKE_DL_LIBS}) # 静态 OpenSSL 需要 dl
            if(TARGET Threads::Threads) # 9.3 同源：仅在目标存在时链
                list(APPEND _YYNET_LINK Threads::Threads)
            endif()
        elseif(CMAKE_SYSTEM_NAME STREQUAL "QNX")
            list(APPEND _YYNET_LINK socket)
        endif()
        if(_YYNET_LINK)
            target_link_libraries(yynet::yynet_static INTERFACE ${_YYNET_LINK})
        endif()
        unset(_YYNET_LINK)
        unset(_YYNET_DEFS)
        # Android：bionic 自带 pthread，无需补链 依赖此传导在最终链接期剔除未用函数控体积
        if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT APPLE)
            target_link_options(yynet::yynet_static INTERFACE -Wl,--gc-sections)
        endif()
    endif()

    # ---- 动态库目标 ----
    if(EXISTS "${_YYNET_LIBDIR}/libyynet.so")
        add_library(yynet::yynet_shared SHARED IMPORTED GLOBAL)
        set_target_properties(
            yynet::yynet_shared
            PROPERTIES IMPORTED_LOCATION "${_YYNET_LIBDIR}/libyynet.so"
                       IMPORTED_SONAME "libyynet.so"
                       INTERFACE_INCLUDE_DIRECTORIES "${YYNET_INCLUDE_DIR}")
        if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
            target_link_libraries(yynet::yynet_shared INTERFACE socket)
        endif()
    endif()
else()
    # 目标已由其它目录的 find_package 创建：仅回填本次调用需要的变量
    if(TARGET yynet::yynet_shared)
        get_target_property(_yynet_so_path yynet::yynet_shared IMPORTED_LOCATION)
        get_filename_component(_YYNET_LIBDIR "${_yynet_so_path}" DIRECTORY)
    elseif(TARGET yynet::yynet_static)
        get_target_property(_yynet_a_path yynet::yynet_static IMPORTED_LOCATION)
        get_filename_component(_YYNET_LIBDIR "${_yynet_a_path}" DIRECTORY)
    endif()
endif()

# ---- 默认目标选择（ALIAS 只有目录作用域，每次 include 都补建）----
if(NOT TARGET yynet::yynet)
    if(YYNET_USE_SHARED)
        if(NOT TARGET yynet::yynet_shared)
            message(FATAL_ERROR "yynet: YYNET_USE_SHARED=ON，但当前平台没有 libyynet.so")
        endif()
        add_library(yynet::yynet ALIAS yynet::yynet_shared)
    else()
        if(NOT TARGET yynet::yynet_static)
            message(FATAL_ERROR "yynet: YYNET_USE_SHARED=OFF，但当前平台没有 libyynet.a")
        endif()
        add_library(yynet::yynet ALIAS yynet::yynet_static)
    endif()
endif()
if(YYNET_USE_SHARED)
    set(YYNET_LIBRARY yynet::yynet_shared)
else()
    set(YYNET_LIBRARY yynet::yynet_static)
endif()

# 裸名兼容：源码集成时代目标名就是 yynet，链接行无需改动。
if(NOT TARGET yynet)
    if(YYNET_USE_SHARED)
        add_library(yynet ALIAS yynet::yynet_shared)
    else()
        add_library(yynet ALIAS yynet::yynet_static)
    endif()
endif()

# ---- 运行期需随可执行文件部署的 .so ----
set(YYNET_RUNTIME_LIBS "")
if(YYNET_USE_SHARED AND TARGET yynet::yynet_shared)
    get_target_property(_yynet_so yynet::yynet_shared IMPORTED_LOCATION)
    list(APPEND YYNET_RUNTIME_LIBS "${_yynet_so}")
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(
    yynet
    REQUIRED_VARS YYNET_INCLUDE_DIR YYNET_LIBRARY
    VERSION_VAR YYNET_VERSION)

if(NOT yynet_FIND_QUIETLY)
    message(STATUS "yynet ${YYNET_VERSION}: static/shared 均在 ${_YYNET_LIBDIR}, "
                   "默认 ${YYNET_LIBRARY}, runtime-so: ${YYNET_RUNTIME_LIBS}")
endif()
