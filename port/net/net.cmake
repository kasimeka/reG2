# The network game (port/docs/netcode.md): the netcode's packages (port/reg2net: common, client, server, with ENet),
# reG2's glue for them here (the command line, the lobby page, the evaluation), and the netcode's tests (ctest -L net).
# Included before the game's compile options: the tests are plain C and C++.
set(NET ${CMAKE_CURRENT_LIST_DIR})
set(REG2NET ${CMAKE_CURRENT_LIST_DIR}/../reg2net)

# reG2's compat defines the engine's platform functions itself (port_NowNs, port_TypedChar...)
set(REG2NET_PLATFORM_FUNCTIONS OFF CACHE BOOL "" FORCE)
add_subdirectory(${REG2NET}/client ${CMAKE_BINARY_DIR}/reg2net/client)
add_subdirectory(${REG2NET}/server ${CMAKE_BINARY_DIR}/reg2net/server)
target_compile_options(reg2net_enet PRIVATE ${arch_flags})
# Built into the game, they share its ABI (CMakeLists.txt's compile options): a 2-byte wchar_t, a signed char, VC6's
# record layouts
foreach(t reg2net_common reg2client reg2server)
    target_compile_options(${t} PRIVATE ${arch_flags} -fms-extensions -fshort-wchar -fsigned-char -fno-autolink
        -include ${NET}/reg2net_files.hpp)
    if(NOT WIN32)
        # As the game's: LLVM turns wide string loops into calls to the C library, whose wchar_t is 4 bytes
        target_compile_options(${t} PRIVATE -fno-builtin-wcslen -fno-builtin-wcscpy -fno-builtin-wcscmp
            -fno-builtin-wcsncmp -fno-builtin-wcschr -fno-builtin-wmemcpy -fno-builtin-wmemset -fno-builtin-wmemcmp)
    endif()
endforeach()

set(REG2NET_NET ${REG2NET}/common/net)
file(GLOB net_core_src ${REG2NET_NET}/core/*.cpp)
file(GLOB net_transport_src ${REG2NET_NET}/transport/*.cpp)
find_package(Threads REQUIRED)

# The netcode's tests: no game, no SDL3 (GTA2_GAME=OFF configures only these). The packages' own tests and reG2's
# (port/net/tests), whose relative includes reach the packages' files through their directories
add_executable(test_core ${NET}/tests/test_core.cpp ${net_core_src} ${NET}/../src/cd_scripts.cpp ${NET}/../src/script_versions.cpp
    ${NET}/../src/script_versions_data.cpp)
add_executable(test_encoder ${REG2NET_NET}/tests/test_encoder.cpp ${net_core_src})
add_executable(test_transport ${NET}/tests/test_transport.cpp ${net_transport_src} ${net_core_src})
target_link_libraries(test_transport PRIVATE reg2net_enet Threads::Threads)
add_executable(test_bot ${NET}/tests/test_bot.cpp ${REG2NET_NET}/session/bot_nav.cpp)
add_executable(test_rounds ${REG2NET_NET}/tests/test_rounds.cpp ${REG2NET_NET}/session/round_flow.cpp)
add_executable(test_link_warning ${REG2NET}/client/net/tests/test_link_warning.cpp
    ${REG2NET}/client/net/session/link_warning.cpp)
add_executable(test_pacing ${REG2NET}/client/net/tests/test_pacing.cpp ${REG2NET}/client/net/session/pacing.cpp)
add_executable(test_link_state ${REG2NET}/client/net/tests/test_link_state.cpp
    ${REG2NET}/client/net/session/link_state.cpp)
add_executable(test_fixed ${REG2NET_NET}/tests/test_fixed.cpp)
target_compile_definitions(test_core PRIVATE NET_TESTDATA="${NET}/testdata")
set(net_tests test_core test_encoder test_transport test_bot test_rounds test_link_warning test_pacing test_link_state
    test_fixed)
foreach(t ${net_tests})
    target_include_directories(${t} PRIVATE ${REG2NET_COMMON_NET_DIRS})
    target_compile_options(${t} PRIVATE ${arch_flags})
    target_link_options(${t} PRIVATE ${arch_flags})
    add_test(NAME ${t} COMMAND ${t})
    set_tests_properties(${t} PROPERTIES LABELS net)
    if(WIN32)
        target_link_options(${t} PRIVATE -static)
    endif()
endforeach()

# The test map's script compiler (scripts/mis2scr.py), if there is a Python
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME test_mis2scr COMMAND Python3::Interpreter ${NET}/tests/test_mis2scr.py)
    set_tests_properties(test_mis2scr PROPERTIES LABELS net)
endif()

# Stack canaries wherever the toolchain links them (Linux, MinGW's libmingwex, macOS): a network game feeds the game's
# code what a server sends
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "${arch_flags} -fstack-protector-strong")
check_cxx_source_compiles("#include <string.h>
int f(const char* s) { char b[64]; strcpy(b, s); return b[1]; }
int main(int argc, char** argv) { return f(argv[0]); }" GTA2_STACK_PROTECTOR)
unset(CMAKE_REQUIRED_FLAGS)
if(GTA2_STACK_PROTECTOR)
    add_compile_options(-fstack-protector-strong)
    foreach(t reg2net_enet reg2net_common reg2client reg2server)
        target_compile_options(${t} PRIVATE -fstack-protector-strong)
    endforeach()
endif()

# reG2's glue, built into the game with the game's flags (CMakeLists.txt): the command line and the netcode's start
# (net_main.cpp, cmdline.cpp), the lobby page (menu.cpp), the evaluation (eval/). The netcode's own sources are the
# packages' (linked: reg2client, reg2server); the glue reaches their files through their directories.
set(net_game_src ${NET}/net_main.cpp ${NET}/cmdline.cpp ${NET}/server_maps.cpp ${NET}/menu.cpp)
file(GLOB net_eval_src ${NET}/eval/*.cpp)
list(APPEND net_game_src ${net_eval_src})
set_source_files_properties(${net_game_src} PROPERTIES INCLUDE_DIRECTORIES
    "${REG2NET}/client/net;${REG2NET}/server/net;${REG2NET_COMMON_NET_DIRS}")
