# Standalone build of the post-processing chain and its offline test tool.
# Not part of the game build.
#   cmake -S runtime/post -B build/agent_crt/post -G Ninja -DCMAKE_BUILD_TYPE=Release
#
# librashader is used through its C API and loaded at run time from
# librashader.dll (MPL-2.0, built from the v0.12.0 source with only the Direct3D 12
# runtime, see third_party/PINS_crt.md).
# Only the MIT-licensed loader header is compiled in. The DLLs are copied next
# to the executable; shader presets stay as data files.
cmake_minimum_required(VERSION 3.20)
project(gdl_post CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(GDL_LIBRASHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/librashader" CACHE PATH "librashader binary + headers")

add_library(gdl_post STATIC post_chain.cpp)
target_include_directories(gdl_post PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(gdl_post PRIVATE "${GDL_LIBRASHADER_DIR}/include")
target_compile_options(gdl_post PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function)
target_link_libraries(gdl_post PUBLIC d3d12 dxgi dxguid d3dcompiler_47)

add_executable(gdl_post_test gdl_post_test.cpp)
target_compile_options(gdl_post_test PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(gdl_post_test PRIVATE gdl_post windowscodecs ole32 uuid -static)

add_custom_command(TARGET gdl_post_test POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${GDL_LIBRASHADER_DIR}/bin/librashader.dll"
        "${GDL_LIBRASHADER_DIR}/dxc/dxcompiler.dll"
        $<TARGET_FILE_DIR:gdl_post_test>)

# The post chain as the presenter's PostStage (runtime/gpu/presenter_stages.h),
# and its standalone driver that feeds it exactly as the presenter does.
add_library(gdl_post_stage STATIC post_stage.cpp)
target_include_directories(gdl_post_stage PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/../gpu")
target_compile_options(gdl_post_stage PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(gdl_post_stage PUBLIC gdl_post)

add_executable(post_stage_test post_stage_test.cpp)
target_compile_options(post_stage_test PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(post_stage_test PRIVATE gdl_post_stage windowscodecs ole32 uuid -static)
add_custom_command(TARGET post_stage_test POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${GDL_LIBRASHADER_DIR}/bin/librashader.dll"
        "${GDL_LIBRASHADER_DIR}/dxc/dxcompiler.dll"
        $<TARGET_FILE_DIR:post_stage_test>)
