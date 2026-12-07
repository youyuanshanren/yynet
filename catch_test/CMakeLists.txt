cmake_minimum_required(VERSION 3.10)

include_directories(../libyynet/include ./catch)

set(EXECUTABLE_OUTPUT_PATH ${CMAKE_BINARY_DIR}/bin/catch_test)

if(MSVC)
  # /utf-8：源码为 UTF-8 无 BOM 注释，否则 MSVC 按系统代码页解码会解析出错
  set(COMMON_COMPILE_OPTIONS /utf-8 /Zc:preprocessor /wd4819 /wd4251)
endif()

if(WIN32)
  # 与库保持一致：测试里直接用 CRT 函数，不报弃用警告
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

set(CATCH_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/catch)
add_library(Catch INTERFACE)
target_include_directories(Catch INTERFACE ${CATCH_INCLUDE_DIR})

file(GLOB _src "./*.cpp")

foreach(_var ${_src})
  get_filename_component(_file_name ${_var} NAME_WE)
  add_executable(${_file_name} ${_var})
  target_link_libraries(${_file_name} yynet::yynet)
  if(MSVC)
    target_compile_options(${_file_name} PRIVATE ${COMMON_COMPILE_OPTIONS})
  endif()
  # Catch2 在 Android 上会调用 __android_log_write，需要链接 -llog
  if(ANDROID)
    target_link_libraries(${_file_name} log)
  endif()
  add_test(NAME ${_file_name} COMMAND $<TARGET_FILE:${_file_name}> -s -r
                       compact)
endforeach()
