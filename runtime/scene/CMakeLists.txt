# Standalone build of the scene capture / geometry / interpolation library and its test tool.
# Not part of the game build.
#   cmake -S runtime/scene -B build/agent_decomp/scene -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.20)
project(gdl_scene CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(gdl_scene STATIC
    scene_capture.cpp
    scene_geometry.cpp
    hero_perform.cpp
    mesh_round.cpp
    scene_gore.cpp
    scene_limbs.cpp
    scene_interp.cpp
    scene_live.cpp
    scene_stream.cpp)
target_include_directories(gdl_scene PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(gdl_scene PRIVATE -Wall -Wextra)

add_executable(gdl_scene_test
    gdl_scene_test.cpp
    ../fsys.cpp)
target_include_directories(gdl_scene_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(gdl_scene_test PRIVATE -Wall -Wextra)
target_link_libraries(gdl_scene_test PRIVATE gdl_scene -static)

add_executable(gdl_scene_live_test scene_live_test.cpp)
target_compile_options(gdl_scene_live_test PRIVATE -Wall -Wextra)
target_link_libraries(gdl_scene_live_test PRIVATE gdl_scene -static)

add_executable(gdl_scene_attach_test scene_attach_test.cpp)
target_compile_options(gdl_scene_attach_test PRIVATE -Wall -Wextra)
target_link_libraries(gdl_scene_attach_test PRIVATE gdl_scene -static)

add_executable(gdl_scene_model_signature_test model_signature_test.cpp)
target_compile_options(gdl_scene_model_signature_test PRIVATE -Wall -Wextra)
target_link_libraries(gdl_scene_model_signature_test PRIVATE gdl_scene -static)
