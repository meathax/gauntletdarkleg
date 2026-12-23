# Standalone build of the select-screen hero tool. Not part of the game build.
#   cmake -S runtime/select3d -B build/agent_select3d/tool -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.20)
project(gdl_select3d CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../scene ${CMAKE_CURRENT_BINARY_DIR}/scene)
set(R ${CMAKE_CURRENT_SOURCE_DIR}/../scene_render)
add_executable(gdl_select3d_tool
    select3d_tool.cpp hero_rig.cpp hero_rig_perform.cpp select_stage.cpp select3d_scene.cpp select3d_bridge.cpp
    ${R}/scene_material.cpp ${R}/scene_renderer.cpp ${R}/scene_state.cpp
    ../fsys.cpp)
target_include_directories(gdl_select3d_tool PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${R} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(gdl_select3d_tool PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_libraries(gdl_select3d_tool PRIVATE gdl_scene d3d12 dxgi dxguid d3dcompiler_47 windowscodecs ole32 -static)
# HD texture packs naming .webp images (runtime/import/texture_cache.h).
include(${CMAKE_CURRENT_SOURCE_DIR}/../import/texture_webp.cmake)
if(TARGET gdl_texture_webp)
    target_link_libraries(gdl_select3d_tool PRIVATE gdl_texture_webp)
endif()
