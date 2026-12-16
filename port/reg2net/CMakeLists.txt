cmake_minimum_required(VERSION 3.22)
project(reg2client LANGUAGES C CXX)

# reG2's network client as a library (docs/boundary.md). net/ is reG2's port/net (upstream.json), built with reG2's
# own flags for it (port/CMakeLists.txt): C++20, no strict aliasing, wrapping overflow, zeroed locals, warnings off.
set(NET ${CMAKE_CURRENT_SOURCE_DIR}/net)

file(GLOB enet_src ${NET}/enet/*.c)
add_library(reg2client_enet STATIC ${enet_src})
target_include_directories(reg2client_enet PUBLIC ${NET}/enet/include)
target_compile_options(reg2client_enet PRIVATE -w)
target_compile_definitions(reg2client_enet PRIVATE HAS_OFFSETOF=1)
if(WIN32)
    target_link_libraries(reg2client_enet PUBLIC ws2_32 winmm)
else()
    target_compile_definitions(reg2client_enet PRIVATE HAS_SOCKLEN_T=1 HAS_POLL=1 HAS_FCNTL=1 HAS_MSGHDR_FLAGS=1
        HAS_GETADDRINFO=1 HAS_GETNAMEINFO=1 HAS_INET_PTON=1 HAS_INET_NTOP=1)
endif()

file(GLOB reg2client_src
    ${NET}/core/*.cpp
    ${NET}/transport/*.cpp
    ${NET}/session/*.cpp
    ${NET}/engine/*.cpp
    ${NET}/engine/dev/*.cpp
    ${NET}/dev/*.cpp
    ${NET}/rand/*.cpp
    ${NET}/maps.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
# The reG2 build this is (upstream.json): what a server compares, so it plays only with its own release
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/upstream.json upstream)
string(JSON reg2_tag GET ${upstream} tag)
string(JSON reg2_commit GET ${upstream} commit)
string(REGEX REPLACE "^v" "" reg2_version ${reg2_tag})
string(SUBSTRING ${reg2_commit} 0 10 reg2_commit)

add_library(reg2client STATIC ${reg2client_src})
target_compile_definitions(reg2client PRIVATE REG2CLIENT_BUILD="${reg2_version} ${reg2_commit}")
target_include_directories(reg2client PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include PRIVATE ${NET} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(reg2client PUBLIC reg2client_enet)
target_compile_features(reg2client PUBLIC cxx_std_20)
target_compile_options(reg2client
    PUBLIC -fno-strict-aliasing
    PRIVATE -fwrapv -ftrivial-auto-var-init=zero -fno-delete-null-pointer-checks -Wno-everything)

if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    foreach(t encoder pacing rounds link_warning)
        add_executable(test_${t} ${NET}/tests/test_${t}.cpp)
        target_link_libraries(test_${t} PRIVATE reg2client)
        target_include_directories(test_${t} PRIVATE ${NET})
        add_test(NAME ${t} COMMAND test_${t})
    endforeach()
endif()

if(PROJECT_IS_TOP_LEVEL)
    add_executable(reg2client_probe tools/probe.cpp)
    target_link_libraries(reg2client_probe PRIVATE reg2client)
    target_include_directories(reg2client_probe PRIVATE ${NET})
endif()
