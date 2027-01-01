cmake_minimum_required(VERSION 3.20)
project(SpeedBustersNative C CXX)

# Ninja learns each file's headers from cl's /showIncludes lines, translated
# in a Visual Studio of another language: take the prefix from cl itself, in
# UTF-8 (build.bat runs with chcp 65001). As in Sega Rally 2 Native.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
  file(WRITE "${CMAKE_BINARY_DIR}/showincludes.c" "#include <stddef.h>\n")
  execute_process(COMMAND "${CMAKE_C_COMPILER}" /nologo /showIncludes /Zs showincludes.c
                  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" OUTPUT_VARIABLE _incl ERROR_VARIABLE _incl ENCODING UTF8)
  if(_incl MATCHES "\n([^\n]*[^ \n]) *[A-Za-z]:\\\\[^\n]*stddef\\.h")
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_1} ")
  endif()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
endif()
if(WIN32 AND NOT MSVC)
    # llvm-mingw (NicoLauncher's builds): its C++ runtime inside each program
    add_link_options(-static)
    # Windows 10's API (SetProcessDpiAwarenessContext...), as the Windows SDK gives MSVC
    add_compile_definitions(_WIN32_WINNT=0x0A00 WINVER=0x0A00)
endif()

# The libraries in third_party/deps.txt (name, file, URL, SHA256): build.bat
# downloads them into third_party/downloads first (tools/get_deps.bat), and a
# copy there is used instead of the URL
include(FetchContent)
function(spb_dep name)
    file(STRINGS ${CMAKE_SOURCE_DIR}/third_party/deps.txt line REGEX "^${name} ")
    string(STRIP "${line}" line)
    string(REGEX REPLACE "[ \t]+" ";" line "${line}")
    list(GET line 1 file)
    list(GET line 2 url)
    list(GET line 3 hash)
    if(EXISTS ${CMAKE_SOURCE_DIR}/third_party/downloads/${file})
        set(url ${CMAKE_SOURCE_DIR}/third_party/downloads/${file})
    endif()
    set(${name}_URL ${url} PARENT_SCOPE)
    set(${name}_HASH SHA256=${hash} PARENT_SCOPE)
endfunction()

# SDL3 for the gamepads and wheels only, as in Sega Rally 2 Native: the
# window, the sound and the rendering are our own
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
foreach(sub AUDIO VIDEO GPU RENDER CAMERA POWER DIALOG TRAY)
    set(SDL_${sub} OFF CACHE BOOL "" FORCE)
endforeach()
# DirectInput for the wheels that only speak it (Sega Rally 2 issue #33)
if(WIN32 AND NOT MSVC)
    set(HAVE_DINPUT_H 1 CACHE INTERNAL "Have include dinput.h")
endif()
spb_dep(SDL3)
FetchContent_Declare(SDL3
    URL ${SDL3_URL}
    URL_HASH ${SDL3_HASH}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(SDL3)

# The art: Nico HD Packs, nicosb/, copied into the game's folder (cmake/hd_pack.cmake)
include(cmake/hd_pack.cmake)

# What every program here shares: the runtime without the entry point
add_library(spb_runtime STATIC
    src/runtime/disk_writer.cpp
    src/runtime/game_dir.cpp
    src/runtime/game_files.cpp
    src/runtime/player_records.cpp
    src/runtime/stats.cpp)
target_include_directories(spb_runtime PUBLIC src/runtime src/common)
if(MSVC)
    target_compile_definitions(spb_runtime PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# glslang compiles the GLSL shaders to SPIR-V during the build (no SDK needed), as
# in Sega Rally 2 Native
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES ON CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(SKIP_GLSLANG_INSTALL ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/glslang EXCLUDE_FROM_ALL)
set(SHADER_DIR ${CMAKE_SOURCE_DIR}/src/video/shaders)
set(SHADER_OUT ${CMAKE_BINARY_DIR}/shaders)
set(SHADER_HEADERS)
foreach(shader tl.vert tl.frag shadow.frag compose.vert ui.frag backdrop.frag compose.frag bloom.frag depth.frag depth_ms.frag ao.frag ao_apply.frag)
    string(REPLACE "." "_" name ${shader})
    set(out ${SHADER_OUT}/${name}.h)
    add_custom_command(OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_OUT}
        COMMAND $<TARGET_FILE:glslang-standalone> -V --target-env vulkan1.1 --vn spv_${name} -o ${out} ${SHADER_DIR}/${shader}
        DEPENDS ${SHADER_DIR}/${shader} glslang-standalone
        COMMENT "Shader ${shader}")
    list(APPEND SHADER_HEADERS ${out})
endforeach()

# The window and what is drawn in it (the oracle builds vk_present.c and tl_frame.c too)
add_library(spb_video STATIC
    src/video/tl_frame.c
    src/video/video.cpp
    src/video/wait_picture.cpp
    src/video/vk_present.c
    src/video/window.cpp
    ${SHADER_HEADERS})
target_include_directories(spb_video PUBLIC src/video PRIVATE ${SHADER_OUT} third_party/vulkan-headers/include)
# (vk_ui.inc: not in the oracle's)
target_compile_definitions(spb_video PRIVATE SPB_VK_UI)
# (named here too: llvm-mingw's linker does not take #pragma comment(lib))
target_link_libraries(spb_video PUBLIC dwmapi)
if(MSVC)
    target_compile_definitions(spb_video PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# The menus: Sega Rally 2 Native's
add_library(spb_ui STATIC
    src/ui/achievement_toast.cpp
    src/ui/frontend.cpp
    src/ui/frontend_settings.cpp
    src/ui/splash_video.cpp
    src/ui/ui_draw.cpp)
target_include_directories(spb_ui PUBLIC src/ui PRIVATE src/common)
target_link_libraries(spb_ui PUBLIC spb_runtime windowscodecs ole32 oleaut32 mfplat mfuuid gdi32 shell32 user32 winmm)
if(MSVC)
    target_compile_definitions(spb_ui PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# The sound's way out: Sega Rally 2 Native's
add_library(spb_audio STATIC
    src/audio/audio_out.cpp
    src/audio/audio_stream.cpp
    src/audio/menu_music.cpp)
target_include_directories(spb_audio PUBLIC src/audio)
target_link_libraries(spb_audio PUBLIC ole32)

# The gamepads and wheels, apart from the game that takes them (Sega Rally 2 Native's)
add_library(spb_input STATIC
    src/runtime/bindings.cpp
    src/runtime/gamepad.cpp
    src/runtime/inputs.cpp
    src/runtime/ffb_model.cpp
    src/runtime/force_effects.cpp
    src/runtime/pad_rumble.cpp
    src/runtime/wheel.cpp)
target_include_directories(spb_input PUBLIC src/runtime)
target_link_libraries(spb_input PUBLIC SDL3::SDL3-static)
if(MSVC)
    target_compile_definitions(spb_input PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# WIN32: no console window behind the game (SDL_main.h gives it its WinMain); app.cpp finds
# one for its messages when there is one to find
add_executable(SpeedBusters WIN32 src/runtime/app.cpp)
target_link_libraries(SpeedBusters PRIVATE spb_runtime spb_input)
if(WIN32)
    # The icon (res/app.rc, made by tools/make_icon.py) is compiled in a target of
    # its own, so rc.exe gets none of the include folders and defines of the game:
    # with all of them (and a long folder path) the rc.exe of older Windows SDKs
    # (10.0.19041) stops with "fatal error RC1107: invalid usage" (Sega Rally 2's issue #9)
    add_library(SpeedBusters_res OBJECT res/app.rc)
    target_sources(SpeedBusters PRIVATE $<TARGET_OBJECTS:SpeedBusters_res>)
endif()

# The game's code, translated by tools/x86recomp.py from the player's
# SpeedBusters.exe and its DLLs (build.bat; derived from the game, never in the repository),
# and its host: the guest's memory and our Windows (docs/phase5_plan.md).
# Without the translation (no function list yet: tools/ghidra_functions.py) the
# program is the phase 0 skeleton.
set(GEN_DIR ${CMAKE_SOURCE_DIR}/build/gen)
if(EXISTS ${GEN_DIR}/recomp_files.cmake)
    include(${GEN_DIR}/recomp_files.cmake)
    include(${GEN_DIR}/recomp_menu_files.cmake)
    include(${GEN_DIR}/recomp_renderd3d5_files.cmake)
    include(${GEN_DIR}/recomp_wavx2bvr_files.cmake)
    include(${GEN_DIR}/recomp_apmp5bvr_files.cmake)
    add_library(spb_guest STATIC
        src/runtime/guest.cpp
        src/runtime/guest_modules.cpp
        src/runtime/menu_host.cpp
        src/runtime/stats_guest.cpp
        src/runtime/winapi_d3d.cpp
        src/runtime/texture_pack.cpp
        src/runtime/winapi_ddraw.cpp
        src/runtime/winapi_dinput.cpp
        src/runtime/winapi_dsound.cpp
        src/runtime/winapi_files.cpp
        src/runtime/winapi_kernel32.cpp
        src/runtime/winapi_misc.cpp
        src/runtime/winapi_msvcrt.cpp
        src/runtime/winapi_threads.cpp
        src/runtime/winapi_user32.cpp
        src/runtime/winapi_menu.cpp
        src/runtime/winapi_window.cpp
        ${RECOMP_SOURCES}
        ${RECOMP_MENU_SOURCES}
        ${RECOMP_RENDERD3D5_SOURCES}
        ${RECOMP_WAVX2BVR_SOURCES}
        ${RECOMP_APMP5BVR_SOURCES})
    target_include_directories(spb_guest PUBLIC src/runtime src/recomp src/video)
    # the guest's addresses are offsets into our region (src/recomp/x86_rt.h)
    target_compile_definitions(spb_guest PUBLIC SPB_GUEST_BASE SPB_HAVE_RECOMP)
    if(MSVC)
        # /bigobj: thousands of functions a file. /fp:strict: the game's floating
        # point as written, as Sega Rally 2 Native builds its translated code
        target_compile_options(spb_guest PRIVATE /bigobj /fp:strict)
        # /EHc-, not the usual /EHsc: rt_call and its kin are extern "C" and stop the guest by
        # throwing through the translated C (GuestStop)
        target_compile_options(spb_guest PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/EHc->)
        target_compile_definitions(spb_guest PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(spb_guest PRIVATE -ffp-contract=off -fno-strict-aliasing -fwrapv)
        # GuestStop is thrown through the translated C, as /EHc- allows it with MSVC
        target_compile_options(spb_guest PRIVATE $<$<COMPILE_LANGUAGE:C>:-fexceptions>)
    endif()
    target_link_libraries(spb_guest PUBLIC spb_runtime spb_input spb_video spb_ui spb_audio synchronization version winmm)
    target_link_libraries(SpeedBusters PRIVATE spb_guest)
    # the game's first thread is the program's: a C frame for each of its functions takes far more
    # than the 1 MB that was enough in 1999 (its other threads: guest_thread)
    if(MSVC)
        target_link_options(SpeedBusters PRIVATE /STACK:67108864)
    else()
        target_link_options(SpeedBusters PRIVATE -Wl,--stack,67108864)
    endif()
endif()

enable_testing()
add_executable(test_game_dir tests/test_game_dir.cpp)
target_link_libraries(test_game_dir PRIVATE spb_runtime)
add_test(NAME game_dir COMMAND test_game_dir)
# (the settings alone: the rest of spb_ui needs Windows)
add_executable(test_settings tests/test_settings.cpp src/ui/frontend_settings.cpp)
target_include_directories(test_settings PRIVATE src/ui)
if(MSVC)
    target_compile_definitions(test_settings PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME settings COMMAND test_settings WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_executable(test_stats tests/test_stats.cpp)
target_link_libraries(test_stats PRIVATE spb_runtime)
add_test(NAME stats COMMAND test_stats WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_executable(test_game_files tests/test_game_files.cpp)
target_link_libraries(test_game_files PRIVATE spb_runtime)
add_test(NAME game_files COMMAND test_game_files)
add_executable(test_force_effects tests/test_force_effects.cpp)
target_link_libraries(test_force_effects PRIVATE spb_input)
add_test(NAME force_effects COMMAND test_force_effects)
add_executable(test_ffb_model tests/test_ffb_model.cpp)
target_link_libraries(test_ffb_model PRIVATE spb_input)
add_test(NAME ffb_model COMMAND test_ffb_model)
add_executable(test_audio_stream tests/test_audio_stream.cpp)
target_link_libraries(test_audio_stream PRIVATE spb_audio)
add_test(NAME audio_stream COMMAND test_audio_stream)
add_executable(test_menu_music tests/test_menu_music.cpp)
target_link_libraries(test_menu_music PRIVATE spb_audio)
add_test(NAME menu_music COMMAND test_menu_music)
add_executable(test_tl_mips tests/test_tl_mips.cpp)
target_link_libraries(test_tl_mips PRIVATE spb_video)
add_test(NAME tl_mips COMMAND test_tl_mips)
if(TARGET spb_guest)
    add_executable(test_guest_threads tests/test_guest_threads.cpp)
    target_link_libraries(test_guest_threads PRIVATE spb_guest)
    add_test(NAME guest_threads COMMAND test_guest_threads)
endif()
# The translated C runtime starts in our own process and reaches WinMain
# (milestone 2), and the game goes on to its graphic options dialog and past it
# (milestone 3), and to the main menu in its window (milestone 4): needs the
# player's install, as build.bat recorded it
if(TARGET spb_guest AND EXISTS ${CMAKE_SOURCE_DIR}/game.path)
    file(STRINGS ${CMAKE_SOURCE_DIR}/game.path _game LIMIT_COUNT 1)
    add_test(NAME boot COMMAND SpeedBusters --boot-test)
    add_test(NAME dialog COMMAND SpeedBusters --dialog-test)
    add_test(NAME menu COMMAND SpeedBusters --menu-test)
    # (hidden: the main menu came up for a moment at the end of each build. The game still
    # waits to be told that it is in front)
    set_tests_properties(boot dialog menu PROPERTIES TIMEOUT 60
        ENVIRONMENT "SPB_GAME_DIR=${_game};SPB_SAVE_DIR=${CMAKE_BINARY_DIR}/test_save;SPB_HIDDEN=1;SPB_KEEP_ACTIVE=1")
endif()
