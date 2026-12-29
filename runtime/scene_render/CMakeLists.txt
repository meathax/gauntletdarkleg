# Standalone build of the Direct3D 12 scene renderer and its tool. Not part of the game build.
#   cmake -S runtime/scene_render -B build/agent_decomp/scene_render -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.20)
project(gdl_scene_render CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../scene ${CMAKE_CURRENT_BINARY_DIR}/scene)

add_executable(gdl_scene_render
    gdl_scene_render.cpp
    scene_driver.cpp
    scene_material.cpp
    scene_renderer.cpp
    scene_state.cpp
    ../fsys.cpp)
target_include_directories(gdl_scene_render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(gdl_scene_render PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_libraries(gdl_scene_render PRIVATE gdl_scene d3d12 dxgi dxguid d3dcompiler_47 windowscodecs ole32 -static)

# Offline player of a recorded scene stream through SceneDriver (docs/scene_render.md section 12).
add_executable(gdl_scene_play
    gdl_scene_play.cpp
    scene_driver.cpp
    scene_material.cpp
    scene_renderer.cpp
    scene_state.cpp
    ../fsys.cpp)
target_include_directories(gdl_scene_play PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(gdl_scene_play PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_libraries(gdl_scene_play PRIVATE gdl_scene d3d12 dxgi dxguid d3dcompiler_47 windowscodecs ole32 -static)

# Review bench of the gore and explosion effects: recorded fights (scene/ram_tape.h) and staged kills, frame by frame.
add_executable(gdl_fx_bench
    gdl_fx_bench.cpp
    scene_driver.cpp
    scene_material.cpp
    scene_renderer.cpp
    scene_state.cpp
    ../fsys.cpp)
target_include_directories(gdl_fx_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(gdl_fx_bench PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_libraries(gdl_fx_bench PRIVATE gdl_scene d3d12 dxgi dxguid d3dcompiler_47 windowscodecs ole32 -static)

# Close views of the fitted heroes, one figure per picture (tools/hero_studio/portrait_studio.cpp).
set(GDL_HERO_STUDIO ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/hero_studio)
add_executable(gdl_hero_portrait
    ${GDL_HERO_STUDIO}/portrait_studio.cpp
    ../select3d/hero_rig.cpp
    ../select3d/select_stage.cpp
    scene_material.cpp
    scene_renderer.cpp
    scene_state.cpp
    ../fsys.cpp)
target_include_directories(gdl_hero_portrait PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_CURRENT_SOURCE_DIR}/../select3d)
target_compile_options(gdl_hero_portrait PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_libraries(gdl_hero_portrait PRIVATE gdl_scene d3d12 dxgi dxguid d3dcompiler_47 windowscodecs ole32 -static)

# DLSS / DLSS Ray Reconstruction for gdl_scene_play --upscale (runtime/upscale, docs/raytracing.md)
set(GDL_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party" CACHE PATH "folder with streamline, fidelityfx, xess")
add_library(gdl_upscale_offline STATIC ../upscale/upscaler.cpp ../upscale/sl_device.cpp ../upscale/up_fsr.cpp ../upscale/up_xess.cpp)
target_include_directories(gdl_upscale_offline PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../upscale)
target_include_directories(gdl_upscale_offline SYSTEM PRIVATE "${GDL_THIRD_PARTY}/streamline/include" "${GDL_THIRD_PARTY}/fidelityfx/ffx-api/include" "${GDL_THIRD_PARTY}/xess/inc")
target_compile_definitions(gdl_upscale_offline PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(gdl_upscale_offline PRIVATE -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(gdl_upscale_offline PUBLIC d3d12 dxgi dxguid d3dcompiler_47 wintrust crypt32 version)
target_link_libraries(gdl_scene_play PRIVATE gdl_upscale_offline)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_custom_command(TARGET gdl_scene_play POST_BUILD
        COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/upscale/stage_dlls.py" "${GDL_THIRD_PARTY}" "$<TARGET_FILE_DIR:gdl_scene_play>/runtime_dlls" --techniques dlss
        COMMENT "Staging DLSS DLLs into runtime_dlls")
endif()

# Cinematic title camera (title_camera.h): deterministic path / containment / cut / ease tests. Exit code 0 = pass.
add_executable(gdl_title_camera_tests title_camera_tests.cpp)
target_include_directories(gdl_title_camera_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(gdl_title_camera_tests PRIVATE gdl_scene -static)

# Reflection-only capture, interpolation and mirrored camera visibility.
add_executable(gdl_water_mirror_tests water_mirror_tests.cpp)
target_include_directories(gdl_water_mirror_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../scene)
target_link_libraries(gdl_water_mirror_tests PRIVATE gdl_scene -static)

# Player camera (player_camera.h): smoothing, right-stick zoom / pan, cull need. Exit code 0 = pass; --trace prints the feel curves.
add_executable(gdl_player_camera_tests player_camera_tests.cpp)
target_include_directories(gdl_player_camera_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(gdl_player_camera_tests PRIVATE gdl_scene -static)

# HD texture packs naming .webp images (runtime/import/texture_cache.h): libwebp for the renderer tools.
include(${CMAKE_CURRENT_SOURCE_DIR}/../import/texture_webp.cmake)
if(TARGET gdl_texture_webp)
    target_link_libraries(gdl_scene_render PRIVATE gdl_texture_webp)
    target_link_libraries(gdl_scene_play PRIVATE gdl_texture_webp)
    target_link_libraries(gdl_fx_bench PRIVATE gdl_texture_webp)
    target_link_libraries(gdl_hero_portrait PRIVATE gdl_texture_webp)
endif()

# Realm selection, storm envelopes and conservative cover rasterization.
add_executable(gdl_weather_tests weather_tests.cpp)
target_link_libraries(gdl_weather_tests PRIVATE -static)

# Host check of the sky option's height fog contract (never touches the playfield, never exceeds the realm cap).
add_executable(gdl_sky_fog_tests sky_fog_tests.cpp)
target_include_directories(gdl_sky_fog_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(gdl_sky_fog_tests PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_libraries(gdl_sky_fog_tests PRIVATE d3d12 dxgi dxguid d3dcompiler_47 -static)

# Ray-traced world admission rule (rt_world_policy.h): deterministic CPU tests. Exit code 0 = pass.
add_executable(gdl_rt_world_tests rt_world_policy_tests.cpp)
target_include_directories(gdl_rt_world_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(gdl_rt_world_tests PRIVATE gdl_scene -static)

# Texture preparation helpers and the derived-texture disk cache (scene_textures_prep.h, scene_textures_cache.h). Exit code 0 = pass.
add_executable(gdl_scene_textures_tests scene_textures_tests.cpp)
target_include_directories(gdl_scene_textures_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(gdl_scene_textures_tests PRIVATE cxx_std_20)
target_link_libraries(gdl_scene_textures_tests PRIVATE -static)

# On-disk pipeline library (scene_pso.h) on a software device, skipped without one. Exit code 0 = pass.
add_executable(gdl_pipeline_library_tests pipeline_library_tests.cpp)
target_include_directories(gdl_pipeline_library_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(gdl_pipeline_library_tests PRIVATE cxx_std_20)
target_link_libraries(gdl_pipeline_library_tests PRIVATE d3d12 dxgi dxguid d3dcompiler_47 -static)

# Library pipelines keep their own static samplers when root signatures come in another order (pso_samplers.h), on the real
# GPU: only NVIDIA's driver fails without the fix. Exit code 0 = pass.
add_executable(gdl_pso_samplers_tests pso_samplers_tests.cpp)
target_include_directories(gdl_pso_samplers_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(gdl_pso_samplers_tests PRIVATE cxx_std_20)
target_link_libraries(gdl_pso_samplers_tests PRIVATE d3d12 dxgi dxguid d3dcompiler_47 -static)

add_executable(gdl_fx_history_tests fx_history_tests.cpp)
target_include_directories(gdl_fx_history_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_CURRENT_SOURCE_DIR}/../scene)
target_link_libraries(gdl_fx_history_tests PRIVATE d3d12 dxgi dxguid d3dcompiler_47 -static)
