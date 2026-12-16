cmake_minimum_required(VERSION 3.22)
project(reg2net_common LANGUAGES C CXX)

# What reG2's network client and server share (docs/boundary.md): the protocol, the transport, ENet, the sync engine
# on the game boundary, and the session parts both run. Built with reG2's own flags for its netcode
# (port/CMakeLists.txt): C++20, no strict aliasing, wrapping overflow, zeroed locals, warnings off.
set(NET ${CMAKE_CURRENT_SOURCE_DIR}/net)

file(GLOB enet_src ${NET}/enet/*.c)
add_library(reg2net_enet STATIC ${enet_src})
target_include_directories(reg2net_enet PUBLIC ${NET}/enet/include)
target_compile_options(reg2net_enet PRIVATE -w)
target_compile_definitions(reg2net_enet PRIVATE HAS_OFFSETOF=1)
if(WIN32)
    target_link_libraries(reg2net_enet PUBLIC ws2_32 winmm)
else()
    target_compile_definitions(reg2net_enet PRIVATE HAS_SOCKLEN_T=1 HAS_POLL=1 HAS_FCNTL=1 HAS_MSGHDR_FLAGS=1
        HAS_GETADDRINFO=1 HAS_GETNAMEINFO=1 HAS_INET_PTON=1 HAS_INET_NTOP=1)
endif()

file(GLOB reg2net_common_src
    ${NET}/core/*.cpp
    ${NET}/transport/*.cpp
    ${NET}/session/*.cpp
    ${NET}/engine/*.cpp
    ${NET}/engine/dev/*.cpp
    ${NET}/maps.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
# The platform functions the engine calls (port_NowNs, port_TypedChar...), which src/host.cpp forwards to the Host's
# services: OFF for a host whose own platform layer defines them, as reG2's compat does
option(REG2NET_PLATFORM_FUNCTIONS "the engine's platform functions, forwarded to the Host" ON)
if(NOT REG2NET_PLATFORM_FUNCTIONS)
    list(FILTER reg2net_common_src EXCLUDE REGEX "/src/host\\.cpp$")
endif()

add_library(reg2net_common STATIC ${reg2net_common_src})
target_include_directories(reg2net_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include PRIVATE ${NET} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(reg2net_common PUBLIC reg2net_enet)
target_compile_features(reg2net_common PUBLIC cxx_std_20)
target_compile_options(reg2net_common
    PUBLIC -fno-strict-aliasing
    PRIVATE -fwrapv -ftrivial-auto-var-init=zero -fno-delete-null-pointer-checks -Wno-everything)

# The client and the server build on these sources by their relative includes ("../engine/engine.hpp", "env.hpp"):
# a package's own net/session, net/dev and net/tests reach common's through these directories
set(REG2NET_COMMON_NET_DIRS ${NET} ${NET}/session ${NET}/dev ${NET}/tests CACHE INTERNAL "")

if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    foreach(t encoder rounds fixed)
        add_executable(test_${t} ${NET}/tests/test_${t}.cpp)
        target_link_libraries(test_${t} PRIVATE reg2net_common)
        target_include_directories(test_${t} PRIVATE ${NET})
        add_test(NAME ${t} COMMAND test_${t})
    endforeach()
endif()
