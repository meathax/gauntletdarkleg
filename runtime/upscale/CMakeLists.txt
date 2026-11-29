# Upscaler module (library gdl_upscale) and its test harness (gdl_upscale_test). Not part of the game build.
#   cmake -S runtime/upscale -B build/agent_upscale/harness -G Ninja -DCMAKE_BUILD_TYPE=Release
# The SDK headers are taken from third_party/{streamline,fidelityfx,xess} (see third_party/PINS_upscale.md).
# No SDK import library is linked: every SDK DLL is loaded at run time from the folder "runtime_dlls"
# beside the executable (filled by tools/upscale/stage_dlls.py, run as a post-build step here).
#
# To use the module from another target: compile the four GDL_UPSCALE_SOURCES files with the three SDK
# include folders as private include paths, and link d3d12 dxgi dxguid d3dcompiler_47 wintrust crypt32 version.
# Callers include only upscaler.h, sl_device.h and fsr_framegen.h.
cmake_minimum_required(VERSION 3.20)
project(gdl_upscale_test CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(GDL_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party" CACHE PATH "folder with streamline, fidelityfx, xess")
find_package(Python3 COMPONENTS Interpreter)

set(GDL_UPSCALE_SOURCES upscaler.cpp sl_device.cpp up_fsr.cpp up_xess.cpp)
add_library(gdl_upscale STATIC ${GDL_UPSCALE_SOURCES})
target_include_directories(gdl_upscale PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(gdl_upscale SYSTEM PRIVATE
    "${GDL_THIRD_PARTY}/streamline/include"
    "${GDL_THIRD_PARTY}/fidelityfx/ffx-api/include"
    "${GDL_THIRD_PARTY}/xess/inc")
target_compile_definitions(gdl_upscale PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(gdl_upscale PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(gdl_upscale PUBLIC d3d12 dxgi dxguid d3dcompiler_47 wintrust crypt32 version)

add_executable(gdl_upscale_test main.cpp util.cpp harness_glue.cpp)
target_compile_definitions(gdl_upscale_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(gdl_upscale_test PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_options(gdl_upscale_test PRIVATE -municode)
target_link_libraries(gdl_upscale_test PRIVATE gdl_upscale windowscodecs ole32 -static)

if(Python3_FOUND)
    add_custom_command(TARGET gdl_upscale_test POST_BUILD
        COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/upscale/stage_dlls.py"
                "${GDL_THIRD_PARTY}" "$<TARGET_FILE_DIR:gdl_upscale_test>/runtime_dlls"
        COMMENT "Staging vendor DLLs into runtime_dlls")
endif()

# The module as the presenter's UpscaleStage / DeviceProvider (upscale_stage.h, docs/upscalers.md 16).
# It includes runtime/gpu/presenter_stages.h and gpu_context.h; presenter_stages.h needs the additions of
# docs/upscalers.md 16.2 (tools/upscale/patch_presenter_stages.py). GDL_PRESENTER_INCLUDE may point at a
# patched copy until runtime/gpu has them.
set(GDL_PRESENTER_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/../gpu" CACHE PATH "folder with presenter_stages.h and gpu_context.h")
add_library(gdl_upscale_stage STATIC upscale_stage.cpp)
target_include_directories(gdl_upscale_stage PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} "${GDL_PRESENTER_INCLUDE}")
target_compile_definitions(gdl_upscale_stage PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(gdl_upscale_stage PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(gdl_upscale_stage PUBLIC gdl_upscale)

# Stage test: exported scene sets through the stage, in the presenter's order of calls.
add_executable(gdl_upscale_stage_test stage_test.cpp util.cpp)
target_compile_definitions(gdl_upscale_stage_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(gdl_upscale_stage_test PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_options(gdl_upscale_stage_test PRIVATE -municode)
target_link_libraries(gdl_upscale_stage_test PRIVATE gdl_upscale_stage windowscodecs ole32 -static)
if(Python3_FOUND)
    add_custom_command(TARGET gdl_upscale_stage_test POST_BUILD
        COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/upscale/stage_dlls.py"
                "${GDL_THIRD_PARTY}" "$<TARGET_FILE_DIR:gdl_upscale_stage_test>/runtime_dlls"
        COMMENT "Staging vendor DLLs into runtime_dlls")
endif()

# Motion blur (motion_blur.h) and the stage's history rules on synthetic frames: no game, no SDK DLL needed.
add_executable(gdl_motion_blur_test motion_blur_test.cpp util.cpp)
target_compile_definitions(gdl_motion_blur_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(gdl_motion_blur_test PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_options(gdl_motion_blur_test PRIVATE -municode)
target_link_libraries(gdl_motion_blur_test PRIVATE gdl_upscale_stage windowscodecs ole32 -static)
