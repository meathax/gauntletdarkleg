# M0 pilot (docs/decomp_link.md): gdl_port_decomp.exe = gdl_port.exe + the readable
# C of src/ + the harness call thunks + runtime/decomp_link/decomp_link.cpp.
# Included from the root CMakeLists.txt only when GDL_DECOMP_LINK is ON; gdl_port
# itself is not changed by this file.
set(GDL_DECOMP_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src" CACHE PATH "readable C tree linked into gdl_port_decomp (a frozen copy is fine)")
set(GDL_DECOMP_DV_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tools/decomp_verify" CACHE PATH "folder with dv.h, mips_interp.h and tests/ (the harness call thunks)")
file(GLOB_RECURSE GDL_DECOMP_C CONFIGURE_DEPENDS "${GDL_DECOMP_SRC_DIR}/*.c")
file(GLOB GDL_DECOMP_THUNKS CONFIGURE_DEPENDS "${GDL_DECOMP_DV_DIR}/tests/*.c")
list(FILTER GDL_DECOMP_THUNKS EXCLUDE REGEX "harness_gates\\.c$")
add_library(gdl_decomp_c OBJECT ${GDL_DECOMP_C} ${GDL_DECOMP_THUNKS})
target_compile_definitions(gdl_decomp_c PRIVATE GDL_DECOMP_LIVE_STACK=1 GDL_NATIVE_FILE_SERVICE=1
  GDL_NATIVE_SAVE_KERNEL=1 GDL_NATIVE_AUDIO_INPUT=1 GDL_NATIVE_RENDERER=1)
if(GDL_FILE_SERVICE_ORACLE)
  target_compile_definitions(gdl_decomp_c PRIVATE GDL_FILE_SERVICE_ORACLE=1)
endif()
target_include_directories(gdl_decomp_c PRIVATE runtime "${GDL_DECOMP_DV_DIR}" "${GDL_DECOMP_SRC_DIR}/include" "${GDL_DECOMP_SRC_DIR}")
# Same FP model as the verification harness; unwind tables so a runtime stop can leave through C frames.
target_compile_options(gdl_decomp_c PRIVATE -O2 -w -fno-strict-aliasing -fno-fast-math -ffp-contract=off -frounding-math
  -fno-math-errno -fwrapv -fexceptions -funwind-tables -fno-lto)
set_target_properties(gdl_decomp_c PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
add_library(gdl_decomp_link OBJECT runtime/decomp_link/decomp_link.cpp runtime/decomp_link/cp0_bridge.cpp
  runtime/decomp_link/guts_core_bridge.cpp runtime/native_save_kernel.cpp)
target_compile_definitions(gdl_decomp_link PRIVATE GDL_DECOMP_LIVE_STACK=1 GDL_NATIVE_SAVE_KERNEL=1)
target_include_directories(gdl_decomp_link PRIVATE runtime "${GDL_DECOMP_DV_DIR}" "${GDL_DECOMP_SRC_DIR}/include"
  "${GDL_DECOMP_SRC_DIR}")
set_target_properties(gdl_decomp_link PROPERTIES CXX_STANDARD 17 INTERPROCEDURAL_OPTIMIZATION OFF)
target_compile_options(gdl_decomp_link PRIVATE -fno-lto)

get_target_property(_gp_sources gdl_port SOURCES)
get_target_property(_gp_libs gdl_port LINK_LIBRARIES)
get_target_property(_gp_defs gdl_port COMPILE_DEFINITIONS)
get_target_property(_gp_incs gdl_port INCLUDE_DIRECTORIES)
get_target_property(_gp_opts gdl_port COMPILE_OPTIONS)
add_executable(gdl_port_decomp ${_gp_sources} $<TARGET_OBJECTS:gdl_decomp_c> $<TARGET_OBJECTS:gdl_decomp_link>)
if(_gp_libs)
  target_link_libraries(gdl_port_decomp PRIVATE ${_gp_libs})
endif()
if(_gp_defs)
  target_compile_definitions(gdl_port_decomp PRIVATE ${_gp_defs})
endif()
if(_gp_incs)
  target_include_directories(gdl_port_decomp PRIVATE ${_gp_incs})
endif()
if(_gp_opts)
  target_compile_options(gdl_port_decomp PRIVATE ${_gp_opts})
endif()
get_target_property(_gp_std gdl_port CXX_STANDARD)
if(NOT _gp_std OR _gp_std LESS 20)
  set(_gp_std 20) # sources of gdl_port need C++20 (std::span, u8string); gdl_port gets it from its libraries' usage
endif()
set_target_properties(gdl_port_decomp PROPERTIES CXX_STANDARD ${_gp_std} CXX_STANDARD_REQUIRED ON)
get_target_property(_gp_ipo gdl_port INTERPROCEDURAL_OPTIMIZATION)
if(_gp_ipo)
  set_property(TARGET gdl_port_decomp PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
  set_property(TARGET gdl_port_decomp PROPERTY JOB_POOL_LINK gdl_thinlto_link)
endif()
message(STATUS "GDL_DECOMP_LINK: gdl_port_decomp with C from ${GDL_DECOMP_SRC_DIR}")
if(TARGET gdl_runtime_tests)
  add_executable(gdl_decomp_bridge_unwind_tests tests/decomp_bridge_unwind_tests.cpp
    tests/host_fp_environment_tests.cpp runtime/decomp_link/cp0_bridge.cpp
    runtime/decomp_link/guts_core_bridge.cpp
    "${GDL_DECOMP_SRC_DIR}/audio/dcs_ui.c" "${GDL_DECOMP_SRC_DIR}/fsys/ide.c")
  target_compile_definitions(gdl_decomp_bridge_unwind_tests PRIVATE GDL_DECOMP_LIVE_STACK=1)
  target_include_directories(gdl_decomp_bridge_unwind_tests PRIVATE runtime
    "${GDL_DECOMP_DV_DIR}" "${GDL_DECOMP_SRC_DIR}/include" "${GDL_DECOMP_SRC_DIR}")
  target_link_libraries(gdl_decomp_bridge_unwind_tests PRIVATE gdl_runtime)
  target_compile_options(gdl_decomp_bridge_unwind_tests PRIVATE -fno-fast-math -ffp-contract=off
    -frounding-math -fno-strict-aliasing -fwrapv)
  add_test(NAME decomp_bridge_unwind COMMAND gdl_decomp_bridge_unwind_tests)
endif()
