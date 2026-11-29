# Standalone build of the Phase 2 offline GPU prototype. Not part of the game build.
#   cmake -S runtime/gpu -B build/agent_gpu/gpu -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.20)
project(gdl_gpu_replay CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_executable(gdl_gpu_replay
    main.cpp
    voodoo_state.cpp
    d3d12_backend.cpp
    ../glide_bridge.cpp)
target_include_directories(gdl_gpu_replay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(gdl_gpu_replay PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(gdl_gpu_replay PRIVATE d3d12 dxgi dxguid d3dcompiler_47 -static)
