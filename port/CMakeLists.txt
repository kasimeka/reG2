cmake_minimum_required(VERSION 3.20)
project(gta2_port C CXX)
if(ANDROID)
    # Reproducible: the build folder, named after a hash of the checkout's path by Gradle, mapped away for every target.
    add_compile_options(-ffile-prefix-map=${CMAKE_BINARY_DIR}=/build)
    # android/deps.sh's libraries, one prefix per ABI: Gradle passes the same arguments to every ABI's build.
    set(GTA2_ANDROID_DEPS "" CACHE PATH "android/deps.sh's prefix")
    if(GTA2_ANDROID_DEPS)
        set(SDL3_DIR ${GTA2_ANDROID_DEPS}/${ANDROID_ABI}/lib/cmake/SDL3)
        set(GTA2_SETUP_DEPS_DIR ${GTA2_ANDROID_DEPS}/${ANDROID_ABI} CACHE PATH "" FORCE)
    endif()
endif()

# Fork build: one executable from the game sources, clang, 32 or 64-bit.
#   Windows (MinGW): cmake -S port -B build_port -G Ninja -DCMAKE_TOOLCHAIN_FILE=port/toolchain-mingw32-clang.cmake -DSDL3_DIR=...
#   Linux:           cmake -S port -B build_linux -G Ninja -DCMAKE_TOOLCHAIN_FILE=port/toolchain-linux32-clang.cmake
#   Linux x86_64:    cmake -S port -B build_linux64 -G Ninja -DCMAKE_TOOLCHAIN_FILE=port/toolchain-linux64-clang.cmake

set(ROOT ${CMAKE_CURRENT_LIST_DIR}/..)

# x.y.z with an optional suffix; the release builds take it from the tag (v0.2.0: 0.2.0).
set(GTA2_VERSION "0.1.0-dev" CACHE STRING "reG2's version")
if(NOT GTA2_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
    message(FATAL_ERROR "GTA2_VERSION ${GTA2_VERSION} does not start with x.y.z")
endif()
set(version_base ${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3})
set(version_rc ${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3},0)
# The app id, shared with the packages: the Wayland app id and X11 class, which find the desktop file.
file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/packaging/app.sh app_id REGEX "^APP_ID=")
string(REPLACE "APP_ID=" "" app_id "${app_id}")
file(CONFIGURE OUTPUT reg2_version.h CONTENT "#define GTA2_VERSION \"${GTA2_VERSION}\"
#define GTA2_VERSION_RC ${version_rc}
#define GTA2_APP_ID \"${app_id}\"
")
include_directories(${CMAKE_CURRENT_BINARY_DIR})

# The game sources are the VC6 build's gta2_lib_src list, so upstream additions come along on merges.
file(READ ${ROOT}/CMakeLists.txt top)
string(REGEX MATCH "set\\(gta2_lib_src\n([^)]*)\\)" _ "${top}")
string(REGEX MATCHALL "Source/[^\n ]+\\.cpp" lib_src "${CMAKE_MATCH_1}")
list(REMOVE_ITEM lib_src Source/ImGuiDebug.cpp)
list(TRANSFORM lib_src PREPEND ${ROOT}/)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(CMAKE_SIZEOF_VOID_P EQUAL 4 AND NOT EMSCRIPTEN AND NOT ANDROID)
    set(arch_flags -m32)
endif()
# No warnings, or only the 64 to 32-bit integer truncations, which build.sh checks in the Windows x64 build.
option(GTA2_WARN_SHORTEN "Only clang's -Wshorten-64-to-32 warnings, instead of none" OFF)
set(warning_flags -w)
if(GTA2_WARN_SHORTEN)
    set(warning_flags -Wno-everything -Wshorten-64-to-32)
endif()

# Windows can also build with DMA's DLLs (DirectX renderer and video, Miles, Bink) next to the exe.
option(GTA2_PORT_DIRECTX "Windows: use the original DirectX, Miles and Bink DLLs instead of SDL3" OFF)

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
endif()

# The network game's ENet and the netcode's tests (ctest -L net); GTA2_GAME=OFF builds only those, without SDL3
option(GTA2_GAME "the game; OFF: only the netcode's tests" ON)
if(NOT (WIN32 AND GTA2_PORT_DIRECTX))
    enable_testing()
    include(net/net.cmake)
endif()
if(NOT GTA2_GAME)
    return()
endif()

# The game relies on what VC6 did with undefined behaviour (uninitialised locals returned on unused
# paths, null checks after use): clang must not optimise on it.
add_compile_options(
    ${arch_flags} -fms-extensions -fasm-blocks -fshort-wchar -fsigned-char
    -fno-strict-aliasing -fwrapv -ftrivial-auto-var-init=zero -fno-delete-null-pointer-checks -fno-autolink ${warning_flags}
    -Wno-address-of-temporary -Wno-c++11-narrowing)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NON_CONFORMING_SWPRINTFS GTA2_PORT)
if(ANDROID)
    # The NDK's _FORTIFY_SOURCE=2 ends the game where it copies past a field into the next one, as the original did.
    add_compile_options(-U_FORTIFY_SOURCE)
endif()

# languages.cpp embeds the translations (#embed, __has_embed): rebuilt when one changes or
# one is added or removed, even with an old date (a list file is rewritten only when its list changes).
file(GLOB PORT_TRANSLATIONS CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/resources/translations/*.txt)
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/translations.list CONTENT "${PORT_TRANSLATIONS}")
set_source_files_properties(src/languages.cpp PROPERTIES OBJECT_DEPENDS "${PORT_TRANSLATIONS};${CMAKE_BINARY_DIR}/translations.list")
# The port's menu texts in each language (<code>_ui.txt) checked against the buffers they go through: the build fails
# where one would be cut or would format other arguments than the English text (tools/ui_translations.py check).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/ui_translations.ok
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_LIST_DIR}/tools/ui_translations.py check
        COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/ui_translations.ok
        DEPENDS ${CMAKE_CURRENT_LIST_DIR}/tools/ui_translations.py ${PORT_TRANSLATIONS}
            ${CMAKE_CURRENT_LIST_DIR}/src/settings.cpp ${CMAKE_CURRENT_LIST_DIR}/src/touch_controls.cpp)
    add_custom_target(ui_translations_check ALL DEPENDS ${CMAKE_BINARY_DIR}/ui_translations.ok)
endif()

if(WIN32 AND GTA2_PORT_DIRECTX)
    include_directories(${CMAKE_CURRENT_LIST_DIR}/include ${ROOT}/Source ${ROOT})

    add_library(mss32 SHARED ${ROOT}/Source/3rdParty/mss.cpp)
    target_compile_definitions(mss32 PRIVATE BUILD_MSS)

    add_library(binkw32 SHARED ${ROOT}/Source/3rdParty/bink.cpp)
    target_compile_definitions(binkw32 PRIVATE BUILD_BINK)

    add_executable(gta2 WIN32 ${lib_src} ${ROOT}/test.cpp ${ROOT}/StdAfx.cpp
        src/debug_stubs.cpp src/menu.cpp src/options_menu.cpp src/pause_menu.cpp src/lights.cpp src/heat_haze.cpp src/fire_smoke.cpp src/shot_flash.cpp src/gun_fx.cpp src/blood_effects.cpp src/shadows.cpp src/settings.cpp src/languages.cpp src/glyph_compose.cpp src/glyphs.cpp src/game_hooks.cpp src/frame_loop.cpp src/interpolation.cpp src/hud_screen.cpp src/view.cpp src/day_night.cpp src/ambient_occlusion.cpp src/twin_stick.cpp src/rumble.cpp src/ptr_slot.cpp src/saves.cpp src/explored.cpp src/autosave.cpp src/retry.cpp src/minimap.cpp src/minimap_data.cpp src/minimap_look.cpp src/minimap_threats.cpp src/city_map.cpp src/png.cpp src/welcome.cpp src/prompts.cpp src/layout_checks.cpp src/port_globals.cpp src/rand/rand.cpp src/pool/guard.cpp src/reg2net_game.cpp src/player_names.cpp src/cd_scripts.cpp src/script_versions.cpp src/script_versions_data.cpp ${CMAKE_CURRENT_LIST_DIR}/resources.rc)
    # The netcode's hooks and the game's random draws are the common package's (port/reg2net), whatever the build
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/reg2net/common ${CMAKE_BINARY_DIR}/reg2net/common)
    target_link_libraries(gta2 PRIVATE reg2net_common)
    target_link_libraries(gta2 PRIVATE mss32 binkw32
        ddraw dinput dxguid dplayx winmm ole32 oleaut32 user32 gdi32 advapi32 version shell32 comdlg32)
    target_link_options(gta2 PRIVATE -static -static-libgcc -static-libstdc++ -lpthread)
    set_target_properties(mss32 binkw32 PROPERTIES PREFIX "")
else()
    # Windows: SDL3-devel-<version>-mingw, -DSDL3_DIR=<it>/i686-w64-mingw32/lib/cmake/SDL3, or a static SDL3
    # (packaging/deps.sh).
    find_package(SDL3 REQUIRED CONFIG)

    # The OpenGL ES renderer: portable, no Windows headers.
    file(GLOB renderer_src ${CMAKE_CURRENT_LIST_DIR}/renderer/*.cpp)
    add_library(gta2gl STATIC ${renderer_src})
    target_link_libraries(gta2gl PRIVATE SDL3::SDL3)

    # First-start setup (setup/): finds the game folder, or copies the game's data into the per-user
    # one. libarchive reads disc images and archives, unshield InstallShield cabinets: from the system,
    # or from GTA2_SETUP_DEPS_DIR (an install prefix with both built static, and zlib and xz, needed for MinGW).
    set(GTA2_SETUP_DEPS_DIR "" CACHE PATH "Install prefix of libarchive and unshield")
    file(GLOB setup_src ${CMAKE_CURRENT_LIST_DIR}/setup/*.cpp)
    if(EMSCRIPTEN)
        # The page imports the game's data with install.cpp alone (web/web.cmake's reg2_import).
        set(setup_src ${CMAKE_CURRENT_LIST_DIR}/setup/install.cpp)
    endif()
    add_library(gta2setup STATIC ${setup_src})
    target_link_libraries(gta2setup PRIVATE SDL3::SDL3)
    if(GTA2_SETUP_DEPS_DIR)
        target_include_directories(gta2setup PRIVATE ${GTA2_SETUP_DEPS_DIR}/include)
        target_compile_definitions(gta2setup PRIVATE LIBARCHIVE_STATIC)
        set(deps ${GTA2_SETUP_DEPS_DIR}/lib)
        target_link_libraries(gta2setup PRIVATE ${deps}/libarchive.a ${deps}/libunshield.a)
        if(WIN32)
            target_link_libraries(gta2setup PRIVATE ${deps}/liblzma.a ${deps}/libzs.a bcrypt)
        elseif(EXISTS ${deps}/libz.a AND EXISTS ${deps}/liblzma.a)
            target_link_libraries(gta2setup PRIVATE ${deps}/liblzma.a ${deps}/libz.a)
        else()
            target_link_libraries(gta2setup PRIVATE lzma z)
        endif()
    else()
        find_package(LibArchive REQUIRED)
        find_library(UNSHIELD_LIBRARY unshield REQUIRED)
        find_path(UNSHIELD_INCLUDE_DIR libunshield.h REQUIRED)
        target_include_directories(gta2setup PRIVATE ${UNSHIELD_INCLUDE_DIR})
        target_link_libraries(gta2setup PRIVATE LibArchive::LibArchive ${UNSHIELD_LIBRARY})
    endif()
    if(NOT WIN32)
        # The C++ library's wchar_t.
        target_compile_options(gta2setup PRIVATE -fno-short-wchar)
    endif()

    # The Bink 1 decoder for the movies (3rdParty/libbink/README.md), vendored unmodified: its warnings stay off.
    file(GLOB libbink_src ${CMAKE_CURRENT_LIST_DIR}/3rdParty/libbink/*.c)
    add_library(bink STATIC ${libbink_src})
    set_target_properties(bink PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_compile_options(bink PRIVATE -w)
    if(NOT WIN32)
        target_link_libraries(bink PRIVATE m)
    endif()

    set(compat ${CMAKE_CURRENT_LIST_DIR}/compat)
    set(compat_src bink crt cursor dinput dll guids kernel log main miles mouse pad miles3d registry test_input video_port window)
    if(WIN32)
        list(APPEND compat_src crash_win32)
    else()
        list(APPEND compat_src kernel_posix wstr)
    endif()
    list(TRANSFORM compat_src PREPEND ${compat}/src/)
    list(TRANSFORM compat_src APPEND .cpp)
    if(APPLE)
        # Mach-O ignores constructor priorities and runs initializers in link order: main.cpp's must come first.
        list(REMOVE_ITEM compat_src ${compat}/src/main.cpp)
        list(PREPEND lib_src ${compat}/src/main.cpp)
    endif()
    # Our Miles and Bink are defined here, not imported from their DLLs.
    set_source_files_properties(${compat}/src/miles.cpp ${compat}/src/miles3d.cpp PROPERTIES COMPILE_DEFINITIONS BUILD_MSS)
    # 3D sound: OpenAL Soft, loaded at run time from next to the exe. Without it the game has 2D sound only.
    set(GTA2_OPENAL_DIR "" CACHE PATH "OpenAL Soft install prefix: headers, and the library copied next to the exe")
    if(GTA2_OPENAL_DIR)
        set_source_files_properties(${compat}/src/miles3d.cpp PROPERTIES
            COMPILE_DEFINITIONS "BUILD_MSS;GTA2_HAVE_OPENAL" INCLUDE_DIRECTORIES ${GTA2_OPENAL_DIR}/include)
        if(WIN32)
            set(openal_runtime ${GTA2_OPENAL_DIR}/bin/OpenAL32.dll)
        elseif(APPLE)
            set(openal_runtime ${GTA2_OPENAL_DIR}/lib/libopenal.1.dylib)
        else()
            set(openal_runtime ${GTA2_OPENAL_DIR}/lib/libopenal.so.1)
        endif()
    elseif(NOT WIN32)
        # Without a prefix, the system's OpenAL Soft headers: the system's library is loaded at run time.
        find_path(GTA2_OPENAL_INCLUDE_DIR AL/efx-presets.h)
        if(GTA2_OPENAL_INCLUDE_DIR)
            set_source_files_properties(${compat}/src/miles3d.cpp PROPERTIES COMPILE_DEFINITIONS "BUILD_MSS;GTA2_HAVE_OPENAL")
            if(NOT GTA2_OPENAL_INCLUDE_DIR IN_LIST CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
                set_source_files_properties(${compat}/src/miles3d.cpp PROPERTIES INCLUDE_DIRECTORIES ${GTA2_OPENAL_INCLUDE_DIR})
            endif()
        endif()
    endif()
    set_source_files_properties(${compat}/src/bink.cpp PROPERTIES COMPILE_DEFINITIONS BUILD_BINK)

    list(FILTER lib_src EXCLUDE REGEX "/Source/(NetPlay|NetUi)\\.cpp$")
    set(gta2_src ${lib_src} ${net_game_src} ${ROOT}/test.cpp ${ROOT}/StdAfx.cpp
        src/debug_stubs.cpp src/menu.cpp src/options_menu.cpp src/pause_menu.cpp src/lights.cpp src/heat_haze.cpp src/fire_smoke.cpp src/shot_flash.cpp src/gun_fx.cpp src/blood_effects.cpp src/shadows.cpp src/settings.cpp src/languages.cpp src/glyph_compose.cpp src/glyphs.cpp src/game_hooks.cpp src/frame_loop.cpp src/interpolation.cpp src/hud_screen.cpp src/view.cpp src/day_night.cpp src/ambient_occlusion.cpp src/twin_stick.cpp src/rumble.cpp src/ptr_slot.cpp src/saves.cpp src/explored.cpp src/autosave.cpp src/retry.cpp src/minimap.cpp src/minimap_data.cpp src/minimap_look.cpp src/minimap_threats.cpp src/city_map.cpp src/png.cpp src/welcome.cpp src/prompts.cpp src/layout_checks.cpp src/port_globals.cpp src/rand/rand.cpp src/pool/guard.cpp src/reg2net_game.cpp src/net_classes.cpp src/player_names.cpp src/cd_scripts.cpp src/script_versions.cpp src/script_versions_data.cpp src/build_id.cpp ${compat_src})
    if(ANDROID)
        # libmain.so, whose SDL_main SDLActivity runs (android/README.md), with the touch controls.
        add_library(gta2 SHARED ${gta2_src} src/touch_controls.cpp)
    else()
        add_executable(gta2 ${gta2_src})
    endif()
    target_compile_definitions(gta2 PRIVATE GTA2_PORT_SDL)
    # A browser has no UDP sockets: no network play on the web.
    if(NOT EMSCRIPTEN)
        target_compile_definitions(gta2 PRIVATE GTA2_NET_PLAY)
    endif()
    # The git commit, looked up at every build (the network game's join compares it); GTA2_COMMIT where git can't see the
    # source tree (the packages' containers)
    set(GTA2_COMMIT "$ENV{GTA2_COMMIT}" CACHE STRING "The git commit when git can't find it")
    add_custom_target(reg2_commit BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/reg2_commit.h
        COMMAND ${CMAKE_COMMAND} -DSRC=${ROOT} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/reg2_commit.h -DFALLBACK=${GTA2_COMMIT}
            -P ${CMAKE_CURRENT_LIST_DIR}/git_commit.cmake)
    add_dependencies(gta2 reg2_commit)
    # Off in the Flatpak, which has no network access and updates itself, and on the web.
    if(EMSCRIPTEN)
        set(GTA2_UPDATE_CHECK OFF CACHE BOOL "" FORCE)
    endif()
    option(GTA2_UPDATE_CHECK "Look for a newer release on GitHub at start, through the system's HTTPS client" ON)
    if(GTA2_UPDATE_CHECK)
        # naett (3rdParty/naett/README.md), vendored: its warnings stay off.
        file(GLOB naett_src ${CMAKE_CURRENT_LIST_DIR}/3rdParty/naett/src/*.c)
        add_library(naett STATIC ${naett_src})
        set_target_properties(naett PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
        target_compile_options(naett PRIVATE -w)
        target_include_directories(naett PUBLIC ${CMAKE_CURRENT_LIST_DIR}/3rdParty/naett)
        if(WIN32)
            target_link_libraries(naett PRIVATE winhttp)
        elseif(APPLE)
            target_link_libraries(naett PRIVATE "-framework Foundation")
        elseif(ANDROID)
            target_link_libraries(naett PRIVATE log)
        else()
            # libcurl is loaded at run time, so that the game starts without it; its headers are needed to build.
            include(CheckIncludeFile)
            check_include_file(curl/curl.h GTA2_HAVE_CURL_H)
            if(NOT GTA2_HAVE_CURL_H)
                message(FATAL_ERROR "The update check needs libcurl's headers (libcurl4-openssl-dev, libcurl-devel, curl), "
                    "or -DGTA2_UPDATE_CHECK=OFF")
            endif()
            find_package(Threads REQUIRED)
            target_link_libraries(naett PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
        endif()
        target_compile_definitions(gta2 PRIVATE GTA2_UPDATE_CHECK)
        target_link_libraries(gta2 PRIVATE naett)
    endif()
    # reg2, not gta2: unpacked into a GTA2 folder, it must not replace the original's gta2.exe.
    set_target_properties(gta2 PROPERTIES OUTPUT_NAME reg2)
    if(ANDROID)
        set_target_properties(gta2 PROPERTIES OUTPUT_NAME main)
        target_link_libraries(gta2 PRIVATE android log)
        # The Khronos header the renderer declares its OpenGL entry points with; the NDK has the ES ones only.
        target_include_directories(gta2 PRIVATE ${CMAKE_CURRENT_LIST_DIR}/renderer/khronos)
        target_include_directories(gta2gl PRIVATE ${CMAKE_CURRENT_LIST_DIR}/renderer/khronos)
    endif()
    if(EMSCRIPTEN)
        include(${CMAKE_CURRENT_LIST_DIR}/web/web.cmake)
        target_link_libraries(gta2 PRIVATE reg2client reg2server)
    else()
        # dladdr: the network game's random draw log (net/engine/dev/compare.cpp); in libdl before glibc 2.34.
        # pthread_sigmask (the crash report, compat/src/main.cpp): in libpthread before glibc 2.34.
        find_package(Threads REQUIRED)
        set(setup_lib gta2setup)
        if(ANDROID)
            # libreg2start.so: SDL's main library, the setup before it loads the game (android/jni/start.cpp).
            add_library(reg2start SHARED ${CMAKE_CURRENT_LIST_DIR}/android/jni/start.cpp)
            target_include_directories(reg2start PRIVATE ${CMAKE_CURRENT_LIST_DIR}/setup)
            target_link_libraries(reg2start PRIVATE gta2setup SDL3::SDL3 log)
            set(setup_lib reg2start)
        endif()
        target_link_libraries(gta2 PRIVATE gta2gl ${setup_lib} bink SDL3::SDL3 reg2client reg2server ${CMAKE_DL_LIBS} Threads::Threads)
    endif()
    if(openal_runtime AND NOT APPLE)
        add_custom_command(TARGET gta2 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${openal_runtime} $<TARGET_FILE_DIR:gta2>)
    endif()

    if(WIN32)
        # MinGW's headers declare the Win32 API; win32_redirect.hpp sends the game's calls to compat/.
        target_sources(gta2 PRIVATE ${CMAKE_CURRENT_LIST_DIR}/resources.rc ${CMAKE_CURRENT_LIST_DIR}/setup/manifest.rc)
        set_target_properties(gta2 PROPERTIES WIN32_EXECUTABLE ON)
        target_compile_options(gta2 PRIVATE -include ${compat}/win32_redirect.hpp)
        target_include_directories(gta2 PRIVATE ${CMAKE_CURRENT_LIST_DIR}/include ${ROOT}/Source ${ROOT})
        target_link_libraries(gta2 PRIVATE user32 advapi32 version)
        target_link_options(gta2 PRIVATE -static -static-libgcc -static-libstdc++ -lpthread)
        # 8 MB as on Linux, for the main thread and the threads made with the default size: 1 MB is Windows' default, and
        # GL drivers (AMD's) and unshield (1 MB buffers on the stack, in the setup's thread) need more.
        target_link_options(gta2 PRIVATE -Wl,--stack,8388608)
        # SDL3.dll with a shared SDL3; none with the packages' static one.
        set(dlls $<TARGET_RUNTIME_DLLS:gta2>)
        add_custom_command(TARGET gta2 POST_BUILD
            COMMAND "$<$<BOOL:${dlls}>:${CMAKE_COMMAND};-E;copy_if_different;${dlls};$<TARGET_FILE_DIR:gta2>>"
            COMMAND_EXPAND_LISTS)
    else()
        # compat/include declares the Win32 and DirectX subset the game uses; compat/src implements it.
        target_compile_options(gta2 PRIVATE -include ${compat}/prelude.hpp)
        target_compile_definitions(gta2 PRIVATE __NT__)
        # LLVM turns wide string loops into calls to the C library, whose wchar_t is 4 bytes.
        target_compile_options(gta2 PRIVATE -fno-builtin-wcslen -fno-builtin-wcscpy -fno-builtin-wcscmp
            -fno-builtin-wcsncmp -fno-builtin-wcschr -fno-builtin-wmemcpy -fno-builtin-wmemset -fno-builtin-wmemcmp)
        target_include_directories(gta2 PRIVATE
            ${compat}/include ${CMAKE_CURRENT_LIST_DIR}/include ${ROOT}/Source ${ROOT})
        if(APPLE)
            # reg2.app (reG2.app in the .zip), with SDL3 and OpenAL Soft in Contents/Frameworks.
            set_target_properties(gta2 PROPERTIES MACOSX_BUNDLE ON
                MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_LIST_DIR}/packaging/macos/Info.plist.in
                MACOSX_BUNDLE_GUI_IDENTIFIER ${app_id} MACOSX_BUNDLE_BUNDLE_NAME reG2
                MACOSX_BUNDLE_ICON_FILE reG2.icns
                MACOSX_BUNDLE_SHORT_VERSION_STRING ${version_base} MACOSX_BUNDLE_BUNDLE_VERSION ${version_base}
                BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH @executable_path/../Frameworks)
            add_custom_command(TARGET gta2 POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:gta2>/Frameworks
                COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL3::SDL3> ${openal_runtime}
                    $<TARGET_BUNDLE_CONTENT_DIR:gta2>/Frameworks)
            # The Khronos header the renderer declares its OpenGL entry points with; macOS has none.
            target_include_directories(gta2 PRIVATE ${CMAKE_CURRENT_LIST_DIR}/renderer/khronos ${compat}/macos)
            target_include_directories(gta2gl PRIVATE ${CMAKE_CURRENT_LIST_DIR}/renderer/khronos)
        elseif(NOT EMSCRIPTEN)
            target_link_options(gta2 PRIVATE ${arch_flags} -Wl,--no-dependent-libraries -Wl,--error-limit=0)
        endif()
    endif()
endif()
