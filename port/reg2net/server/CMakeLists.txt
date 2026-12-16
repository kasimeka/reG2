cmake_minimum_required(VERSION 3.22)
project(reg2server LANGUAGES C CXX)

# reG2's network server as a library: the server session, the arena its bots play in, and its probe. It brings in
# what it shares with the client (../common) itself.
if(NOT TARGET reg2net_common)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_CURRENT_BINARY_DIR}/reg2net_common)
endif()
set(NET ${CMAKE_CURRENT_SOURCE_DIR}/net)

file(GLOB reg2server_src ${NET}/session/*.cpp ${NET}/dev/*.cpp)
add_library(reg2server STATIC ${reg2server_src})
target_include_directories(reg2server PRIVATE ${NET} ${REG2NET_COMMON_NET_DIRS})
target_link_libraries(reg2server PUBLIC reg2net_common)
target_compile_options(reg2server PRIVATE -fwrapv -ftrivial-auto-var-init=zero -fno-delete-null-pointer-checks
    -Wno-everything)
