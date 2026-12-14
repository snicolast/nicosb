# The oracle (docs/ARCHITECTURE.md, phase 1): small 32-bit programs that run
# inside the original SpeedBusters.exe, which is 32-bit, to measure what it does.
# A separate project from the game's (which is 64-bit): tools/build_oracle.bat
# configures it with the x86 compiler.
#
#   spbloader.exe           starts the game with spbhook.dll injected
#   spbhook.dll             logs the game's LoadLibrary/GetProcAddress, reports
#                           crashes, and redirects RenderD3D5.dll (SPB_RENDER_DLL)
#   spb_render_proxy.dll    forwards the 46 renderer exports to the original and
#                           records every call; with --bridge and --own3d, draws
#                           the game with src/video's renderer
#   ddprobe.exe             prints what Windows' DirectDraw and Direct3D say of the card
cmake_minimum_required(VERSION 3.20)
project(SpeedBustersOracle C)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The oracle must be 32-bit, like SpeedBusters.exe: build it with tools\\build_oracle.bat")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "The oracle needs MSVC (its renderer stubs are x86 inline assembly)")
endif()

# A static CRT: a DLL injected into a 1999 program must need no redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
add_compile_options(/utf-8 /W3)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

add_executable(spbloader spbloader.c)

add_library(spbhook SHARED spbhook.c)
set_target_properties(spbhook PROPERTIES PREFIX "")
target_link_libraries(spbhook PRIVATE psapi)

# (the folder comes from build_oracle.bat with backslashes: as a CMake path, or
# "\b" in it is read as an escape)
file(TO_CMAKE_PATH "${SPB_ABI_DIR}" SPB_GEN_DIR)

# Translated functions of SpeedBusters.exe (tools/x86recomp.py), put in place inside
# the running game (phase B, docs/recomp_plan.md)
add_library(spb_recomp SHARED recomp_rt.c ${SPB_GEN_DIR}/recomp_gen.c)
set_target_properties(spb_recomp PROPERTIES PREFIX "")
target_include_directories(spb_recomp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src/recomp)

# The renderer's (RenderD3D5.dll) the same way, put in place by spb_render_proxy.dll
# once it has loaded the original (phase B, step 4)
add_library(spb_recomp_render SHARED recomp_rt.c ${SPB_GEN_DIR}/recomp_renderd3d5_gen.c)
set_target_properties(spb_recomp_render PROPERTIES PREFIX "")
target_compile_definitions(spb_recomp_render PRIVATE "SPB_RECOMP_MODULE=\"RenderD3D5.dll\"")
target_include_directories(spb_recomp_render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src/recomp)
target_link_options(spb_recomp_render PRIVATE /MAP)

# The 46 names come from the player's RenderD3D5.dll (tools/gen_abi.py), never
# from the repository
set(SPB_ABI_DIR "" CACHE PATH "folder with abi_table.h and abi.def from tools/gen_abi.py")
if(NOT EXISTS "${SPB_ABI_DIR}/abi_table.h")
    message(FATAL_ERROR "Run python tools/gen_abi.py first (tools\\build_oracle.bat does)")
endif()
# The 3D path's shaders (src/video/shaders/tl.*) as SPIR-V in C headers. The oracle is a
# developer's tool: it uses the Vulkan SDK's glslangValidator (the game's own
# build compiles its shaders with glslang from source, as Sega Rally 2 Native's)
find_program(GLSLANG glslangValidator HINTS "$ENV{VULKAN_SDK}/Bin" C:/VulkanSDK/1.3.296.0/Bin REQUIRED)
set(SPB_VIDEO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../src/video)
set(SPB_SHADER_OUT ${CMAKE_BINARY_DIR}/shaders)
set(SPB_SHADER_HEADERS)
foreach(stage vert frag)
    set(out ${SPB_SHADER_OUT}/tl_${stage}.h)
    add_custom_command(OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SPB_SHADER_OUT}
        COMMAND ${GLSLANG} -V --target-env vulkan1.1 --vn spv_tl_${stage} -o ${out} ${SPB_VIDEO_DIR}/shaders/tl.${stage}
        DEPENDS ${SPB_VIDEO_DIR}/shaders/tl.${stage}
        COMMENT "Shader tl.${stage}")
    list(APPEND SPB_SHADER_HEADERS ${out})
endforeach()

add_library(spb_render_proxy SHARED render_proxy.c display_bridge.c tl_capture.c
            ${SPB_VIDEO_DIR}/vk_present.c ${SPB_VIDEO_DIR}/tl_frame.c
            ${SPB_SHADER_HEADERS} ${SPB_ABI_DIR}/abi.def)
set_target_properties(spb_render_proxy PROPERTIES PREFIX "")
target_include_directories(spb_render_proxy PRIVATE ${SPB_ABI_DIR} ${SPB_SHADER_OUT} ${SPB_VIDEO_DIR}
                           ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/vulkan-headers/include)
target_link_libraries(spb_render_proxy PRIVATE user32)
# no SAFESEH table for naked stubs is fine, but keep the linker from complaining
target_link_options(spb_render_proxy PRIVATE /SAFESEH:NO)

# a map of the translated functions, to name an address in a crash report
target_link_options(spb_recomp PRIVATE /MAP)

# what Windows' own DirectDraw and Direct3D answer, to compare the host's with
add_executable(ddprobe ddprobe.c)
target_link_libraries(ddprobe PRIVATE user32)
