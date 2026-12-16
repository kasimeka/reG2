cmake_minimum_required(VERSION 3.22)
project(reg2client LANGUAGES C CXX)

# reG2's network client as a library (../common/docs/boundary.md): the client session, its pacing, link warning and
# probe, and the public interface (include/reg2client/session.hpp). It brings in what it shares with the server
# (../common) itself.
if(NOT TARGET reg2net_common)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_CURRENT_BINARY_DIR}/reg2net_common)
endif()
set(NET ${CMAKE_CURRENT_SOURCE_DIR}/net)

file(GLOB reg2client_src ${NET}/session/*.cpp ${NET}/dev/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
# The reG2 build this is (upstream.json): what a server compares, so it plays only with its own release
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/upstream.json upstream)
string(JSON reg2_tag GET ${upstream} tag)
string(JSON reg2_commit GET ${upstream} commit)
string(REGEX REPLACE "^v" "" reg2_version ${reg2_tag})
string(SUBSTRING ${reg2_commit} 0 10 reg2_commit)

add_library(reg2client STATIC ${reg2client_src})
target_compile_definitions(reg2client PRIVATE REG2CLIENT_BUILD="${reg2_version} ${reg2_commit}")
target_include_directories(reg2client PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include PRIVATE ${NET}
    ${REG2NET_COMMON_NET_DIRS})
target_link_libraries(reg2client PUBLIC reg2net_common)
target_compile_options(reg2client PRIVATE -fwrapv -ftrivial-auto-var-init=zero -fno-delete-null-pointer-checks
    -Wno-everything)
option(REG2CLIENT_ALLOC_CHECK "Count and log the client's heap allocations in its steady state (net/dev/alloc_check.hpp)" OFF)
if(REG2CLIENT_ALLOC_CHECK)
    target_compile_definitions(reg2client PRIVATE REG2CLIENT_ALLOC_CHECK)
endif()

if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    foreach(t pacing link_warning link_state)
        add_executable(test_${t} ${NET}/tests/test_${t}.cpp)
        target_link_libraries(test_${t} PRIVATE reg2client)
        target_include_directories(test_${t} PRIVATE ${NET} ${REG2NET_COMMON_NET_DIRS})
        add_test(NAME ${t} COMMAND test_${t})
    endforeach()

    add_executable(reg2client_probe tools/probe.cpp)
    target_link_libraries(reg2client_probe PRIVATE reg2client)
    target_include_directories(reg2client_probe PRIVATE ${NET} ${REG2NET_COMMON_NET_DIRS})
endif()
