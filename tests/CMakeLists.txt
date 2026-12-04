# 自测：逐类功能验证（Linux / Android 通用）
add_executable(yynet_selftest selftest.cpp)
target_link_libraries(yynet_selftest PRIVATE yynet::yynet)

add_test(NAME yynet_selftest COMMAND yynet_selftest)
set_tests_properties(yynet_selftest PROPERTIES TIMEOUT 300)
