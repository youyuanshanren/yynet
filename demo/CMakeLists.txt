set(YYNET_DEMO_SOURCES
    demo_tcp_echo.cpp
    demo_udp_chat.cpp
    demo_multicast.cpp
    demo_broadcast.cpp
    demo_unix_socket.cpp
    demo_tcp_heartbeat.cpp
    demo_event_loop.cpp
    demo_network_information.cpp
    demo_email.cpp)

foreach(src ${YYNET_DEMO_SOURCES})
    get_filename_component(name ${src} NAME_WE)
    add_executable(${name} ${src})
    target_link_libraries(${name} PRIVATE yynet::yynet)
endforeach()
