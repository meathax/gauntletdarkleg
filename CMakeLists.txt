cmake_minimum_required(VERSION 3.20)
project(GDLNative VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(GDL_BUILD_GAME "Build the generated arcade program and diagnostic host" ON)
option(GDL_ENABLE_SDL "Build the SDL3 presentation/input/audio backend" ON)
# The public source tree ships without tests/ (tools/publish_public.py): the tests are then off by default.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime_tests.cpp")
  set(GDL_TESTS_DEFAULT ON)
else()
  set(GDL_TESTS_DEFAULT OFF)
endif()
option(GDL_BUILD_TESTS "Build targeted CPU/memory/device/filesystem tests" ${GDL_TESTS_DEFAULT})
option(GDL_FILE_SERVICE_ORACLE "Keep guest/recompiled file paths in the decomp oracle build" OFF)
option(GDL_ENABLE_THINLTO "Opt-in Clang/LLD ThinLTO performance experiment" OFF)
option(GDL_ENABLE_RASTER_THINLTO "Opt-in Clang/LLD ThinLTO for the Voodoo rasterizer" OFF)
# Profile-guided optimisation (Clang): an .profdata from tools/pgo/build_pgo.py. Empty = off. Compiler flags
# only; a stale profile still builds (out-of-date functions are optimised without it).
set(GDL_PGO_PROFILE "" CACHE FILEPATH "Clang .profdata for -fprofile-use (empty: no PGO)")
if(GDL_PGO_PROFILE)
  if(NOT EXISTS "${GDL_PGO_PROFILE}")
    message(FATAL_ERROR "GDL_PGO_PROFILE ${GDL_PGO_PROFILE} does not exist")
  endif()
  # A function whose code changed after training loses its profile ("function control flow change detected
  # (hash mismatch)", -Wbackend-plugin). GDL_PGO_STALE_POLICY: ignore (default), warn, or error. The Linux release
  # recipe uses error: one hot runtime function losing its profile cost ~20 % on 2026-12-09. The generated
  # recompiler code (gdl_game) is always exempt: retrain after regenerating it (tools/pgo/build_pgo.py).
  set(GDL_PGO_STALE_POLICY "ignore" CACHE STRING "Stale PGO profile in hand-written code: ignore, warn or error")
  if(GDL_PGO_STALE_POLICY STREQUAL "error")
    set(GDL_PGO_STALE_FLAG -Werror=backend-plugin)
  elseif(GDL_PGO_STALE_POLICY STREQUAL "warn")
    set(GDL_PGO_STALE_FLAG -Wbackend-plugin)
  elseif(GDL_PGO_STALE_POLICY STREQUAL "ignore")
    set(GDL_PGO_STALE_FLAG -Wno-backend-plugin)
  else()
    message(FATAL_ERROR "GDL_PGO_STALE_POLICY must be ignore, warn or error (got ${GDL_PGO_STALE_POLICY})")
  endif()
  # Clang keys the counters of a file-local function (static, anonymous namespace, lambda) by the path its source
  # file was compiled from, so a profile trained in another checkout silently misses every such function when this
  # tree is built (2026-12-11: 784 hand-written functions holding 26 % of all counts, the board clock and bus
  # hooks among them). tools/pgo/rekey_profile.py rewrites those paths to this source tree (counters and hashes
  # untouched; a plain copy when they already match). GDL_PGO_REKEY=OFF uses the profile exactly as trained.
  option(GDL_PGO_REKEY "Re-key file-local PGO records to this source tree" ON)
  set(GDL_PGO_PROFILE_USE "${GDL_PGO_PROFILE}")
  if(GDL_PGO_REKEY AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/pgo/rekey_profile.py")
    find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
    get_filename_component(GDL_COMPILER_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    find_program(GDL_LLVM_PROFDATA NAMES llvm-profdata HINTS "${GDL_COMPILER_DIR}" /usr/lib/llvm-22/bin)
    if(GDL_LLVM_PROFDATA)
      if(GDL_GENERATED_DIR)
        set(GDL_PGO_GENERATED_DIR "${GDL_GENERATED_DIR}")
      else()
        set(GDL_PGO_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/recomp/generated")
      endif()
      execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/pgo/rekey_profile.py"
          --profile "${GDL_PGO_PROFILE}" --source-root "${CMAKE_CURRENT_SOURCE_DIR}" --generated-dir "${GDL_PGO_GENERATED_DIR}"
          --out "${CMAKE_CURRENT_BINARY_DIR}/pgo/rekeyed.profdata" --llvm-profdata "${GDL_LLVM_PROFDATA}"
        RESULT_VARIABLE GDL_PGO_REKEY_RESULT OUTPUT_VARIABLE GDL_PGO_REKEY_OUTPUT ERROR_VARIABLE GDL_PGO_REKEY_ERROR
        OUTPUT_STRIP_TRAILING_WHITESPACE)
      if(GDL_PGO_REKEY_RESULT EQUAL 0)
        set(GDL_PGO_PROFILE_USE "${CMAKE_CURRENT_BINARY_DIR}/pgo/rekeyed.profdata")
        message(STATUS "GDL PGO ${GDL_PGO_REKEY_OUTPUT}")
      else()
        message(WARNING "GDL PGO re-key failed; using the profile as trained: ${GDL_PGO_REKEY_ERROR}")
      endif()
    else()
      message(WARNING "GDL PGO re-key skipped (llvm-profdata not found); file-local functions trained in another checkout lose their profile")
    endif()
  endif()
  add_compile_options("-fprofile-use=${GDL_PGO_PROFILE_USE}" -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date ${GDL_PGO_STALE_FLAG})
  message(STATUS "GDL PGO profile: ${GDL_PGO_PROFILE} (stale functions: ${GDL_PGO_STALE_POLICY})")
endif()
# x86-64 microarchitecture level for the second player binary (Linux: tools/package/build_linux_player.sh;
# Windows: tools/package/make_play_build.py --v3). Empty = baseline x86-64. "x86-64-v3" builds the AVX2/FMA/BMI2
# variant that the baseline player hands over to on CPUs that support it (runtime/isa_variant.h: exec on Linux,
# a waited-for child process on Windows). Floating-point contraction stays off everywhere so the variant
# computes bit-identical results (FMA would change rounding: replays, saves and online sessions must agree).
set(GDL_X86_64_LEVEL "" CACHE STRING "x86-64 microarchitecture level of this player (empty or x86-64-v3)")
if(GDL_X86_64_LEVEL)
  if(NOT GDL_X86_64_LEVEL STREQUAL "x86-64-v3")
    message(FATAL_ERROR "GDL_X86_64_LEVEL must be empty or x86-64-v3 (got ${GDL_X86_64_LEVEL})")
  endif()
  add_compile_options(-march=${GDL_X86_64_LEVEL} -mtune=generic -ffp-contract=off)
  add_compile_definitions(GDL_ISA_VARIANT_BUILD=1)
  message(STATUS "GDL x86-64 level: ${GDL_X86_64_LEVEL}")
endif()
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
set(GDL_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/recomp/generated" CACHE PATH "Directory containing translated funcs_*.c and funcs.h")
set(GDL_RECOMPILER_BUILD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/n64recomp" CACHE PATH "Configured and built N64Recomp tool directory")
set(GDL_DCS_SOURCES runtime/adsp2104.cpp runtime/dcs2.cpp runtime/dcs_stems.cpp)
set(GDL_HARDWARE_SOURCES runtime/hardware.cpp runtime/ide.cpp runtime/ide_overlay.cpp runtime/fsys.cpp runtime/file_service.cpp runtime/vegas_io.cpp runtime/ioasic.cpp runtime/uart16550.cpp ${GDL_DCS_SOURCES})
# Linux IR PGO trains FsysDisk::open_shared in the C++20 game. The C++17
# menu also compiles fsys.cpp, where path::u8string() otherwise produces a
# different function under the same profile key. Keep both copies identical.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  set_property(SOURCE runtime/fsys.cpp APPEND PROPERTY COMPILE_OPTIONS -std=gnu++20)
endif()

add_library(gdl_output_paths STATIC runtime/output_paths.cpp)
target_include_directories(gdl_output_paths PUBLIC runtime)
target_compile_definitions(gdl_output_paths PUBLIC GDL_PROJECT_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
add_library(gdl_audio_output STATIC runtime/audio_output.cpp runtime/audio_enhance.cpp runtime/audio_remaster.cpp runtime/sound_events.cpp
  runtime/sound_engine.cpp runtime/audio_decode.cpp runtime/stb_vorbis_impl.c)
# HD sound packer (tools/audio/build_sound_pack.py): sound map -> hd_sound/sound_design.gdlsnd.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/audio/sound_pack.cpp")
  add_executable(gdl_sound_pack tools/audio/sound_pack.cpp)
  target_link_libraries(gdl_sound_pack PRIVATE gdl_audio_output)
endif()
# Per-level ambience preview (docs/audio/AMBIENCE.md): engine output for one level, beds and spots only, as a WAV.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/audio/ambience_preview.cpp")
  add_executable(gdl_ambience_preview tools/audio/ambience_preview.cpp)
  target_link_libraries(gdl_ambience_preview PRIVATE gdl_audio_output)
endif()
# Kill, hit and gib cues through the game's sound engine, as a WAV to listen to.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/audio/cue_preview.cpp")
  add_executable(gdl_cue_preview EXCLUDE_FROM_ALL tools/audio/cue_preview.cpp)
  target_link_libraries(gdl_cue_preview PRIVATE gdl_audio_output)
endif()
target_include_directories(gdl_audio_output PUBLIC runtime)
target_link_libraries(gdl_audio_output PUBLIC gdl_output_paths)
# libopus 1.4 (portable C, third_party/PINS.md): HD sound pack version 3 clips and streamed ambience beds are Opus.
include(third_party/opus/gdl_opus.cmake)
target_link_libraries(gdl_audio_output PRIVATE gdl_opus)
add_library(gdl_video_output STATIC runtime/video_output.cpp)
target_include_directories(gdl_video_output PUBLIC runtime)
target_link_libraries(gdl_video_output PUBLIC gdl_output_paths)
add_library(gdl_analog_movement STATIC runtime/analog_movement.cpp)
target_include_directories(gdl_analog_movement PUBLIC runtime)
# The single save (runtime/save_profile.*, docs/save_game.md): heroes, names, seat tables. Shared by the runtime, the UI and the party service.
add_library(gdl_save_profile STATIC runtime/save_profile.cpp)
target_include_directories(gdl_save_profile PUBLIC runtime)
set_target_properties(gdl_save_profile PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
add_library(gdl_runtime STATIC runtime/runtime.cpp runtime/console_play.cpp runtime/profile_play.cpp runtime/elf.cpp runtime/state_io.cpp runtime/mame_hotspots.cpp runtime/guest_interp.cpp runtime/splitscreen.cpp)
target_link_libraries(gdl_runtime PUBLIC gdl_analog_movement gdl_save_profile)
set_target_properties(gdl_runtime PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_include_directories(gdl_runtime PUBLIC runtime)
target_link_libraries(gdl_runtime PUBLIC gdl_output_paths)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(gdl_runtime PRIVATE -fno-strict-aliasing -fno-fast-math -ffp-contract=off -frounding-math)
endif()
# Achievements (docs/achievements.md): tracker, saves and the RecompLauncher event channel.
add_library(gdl_achievements STATIC runtime/achievements/achievements.cpp runtime/achievements/rl_client.cpp)
target_include_directories(gdl_achievements PUBLIC runtime)
add_library(gdl_settings STATIC runtime/settings.cpp)
target_include_directories(gdl_settings PUBLIC runtime)
target_link_libraries(gdl_settings PUBLIC gdl_output_paths)
# select3d: 3D heroes on the character-select screen (runtime/select3d). Stage geometry, timeline and the hand-over
# between the overlay (UI thread) and the hero renderer (presenter thread, Windows: gdl_scene_source).
add_library(gdl_select3d_core STATIC runtime/select3d/select3d_bridge.cpp runtime/select3d/select_stage.cpp)
target_include_directories(gdl_select3d_core PUBLIC runtime runtime/scene runtime/select3d)
set_target_properties(gdl_select3d_core PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
add_library(gdl_presentation_effects STATIC runtime/presentation_effects.cpp)
set_target_properties(gdl_presentation_effects PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)   # std::binary_semaphore (row-band workers)
target_include_directories(gdl_presentation_effects PUBLIC runtime)
add_library(gdl_data_pack STATIC runtime/data_pack.cpp runtime/import/hashes.cpp)
target_include_directories(gdl_data_pack PUBLIC runtime PRIVATE runtime/import)
add_library(gdl_native_renderer STATIC runtime/native_renderer.cpp)
target_include_directories(gdl_native_renderer PUBLIC runtime)
target_link_libraries(gdl_native_renderer PUBLIC gdl_data_pack)
add_library(gdl_settings_transaction STATIC runtime/settings_transaction.cpp)
target_include_directories(gdl_settings_transaction PUBLIC runtime)
target_link_libraries(gdl_settings_transaction PUBLIC gdl_settings)
add_library(gdl_input_adapter STATIC runtime/input_adapter.cpp)
target_link_libraries(gdl_input_adapter PUBLIC gdl_analog_movement)
target_include_directories(gdl_input_adapter PUBLIC runtime)
add_library(gdl_input_replay STATIC runtime/input_replay.cpp)
target_include_directories(gdl_input_replay PUBLIC runtime)
target_link_libraries(gdl_input_replay PUBLIC gdl_input_adapter)
add_library(gdl_netplay STATIC runtime/netplay.cpp runtime/network_session.cpp runtime/multiplayer_runtime.cpp)
target_include_directories(gdl_netplay PUBLIC runtime)
add_library(gdl_lan_multiplayer STATIC runtime/lan_multiplayer.cpp)
target_include_directories(gdl_lan_multiplayer PUBLIC runtime)
if(WIN32)
  target_link_libraries(gdl_lan_multiplayer PUBLIC ws2_32)
endif()
if(WIN32 OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$"))
  set(GDL_EOS_SDK "$ENV{GDL_EOS_SDK}" CACHE PATH "Epic Online Services C SDK")
  set(GDL_EOS_CONFIG_FILE "$ENV{GDL_EOS_CONFIG_FILE}" CACHE FILEPATH
    "EOS Game Client configuration to embed in the executable")
  if(WIN32)
    set(GDL_EOS_RUNTIME "${GDL_EOS_SDK}/Bin/EOSSDK-Win64-Shipping.dll")
  else()
    set(GDL_EOS_RUNTIME "${GDL_EOS_SDK}/Bin/libEOSSDK-Linux-Shipping.so")
  endif()
  if(GDL_EOS_SDK AND EXISTS "${GDL_EOS_SDK}/Include/eos_sdk.h")
    add_library(gdl_eos_multiplayer STATIC runtime/eos_multiplayer.cpp)
    target_include_directories(gdl_eos_multiplayer PUBLIC runtime PRIVATE "${GDL_EOS_SDK}/Include")
    if(NOT WIN32)
      # The library is shipped beside the player, which finds it there from any working folder.
      target_link_libraries(gdl_eos_multiplayer PRIVATE "${GDL_EOS_RUNTIME}")
      target_link_options(gdl_eos_multiplayer INTERFACE "LINKER:-rpath,$ORIGIN")
    else()
      target_link_libraries(gdl_eos_multiplayer PRIVATE "${GDL_EOS_SDK}/Lib/EOSSDK-Win64-Shipping.lib")
      if(MSVC)
        target_link_libraries(gdl_eos_multiplayer INTERFACE delayimp.lib)
        target_link_options(gdl_eos_multiplayer INTERFACE /DELAYLOAD:EOSSDK-Win64-Shipping.dll)
      elseif(CMAKE_CXX_COMPILER_LINKER_ID STREQUAL "LLD")
        target_link_libraries(gdl_eos_multiplayer INTERFACE delayimp)
        target_link_options(gdl_eos_multiplayer INTERFACE "LINKER:--delayload=EOSSDK-Win64-Shipping.dll")
      endif()
    endif()
    target_compile_definitions(gdl_eos_multiplayer PUBLIC GDL_HAS_EOS=1)
    add_custom_command(TARGET gdl_eos_multiplayer POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${GDL_EOS_RUNTIME}" "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  if(GDL_EOS_CONFIG_FILE)
    if(NOT EXISTS "${GDL_EOS_CONFIG_FILE}")
      message(FATAL_ERROR "GDL_EOS_CONFIG_FILE does not exist: ${GDL_EOS_CONFIG_FILE}")
    endif()
    if(NOT TARGET gdl_eos_multiplayer)
      message(FATAL_ERROR "GDL_EOS_CONFIG_FILE requires the Epic Online Services SDK")
    endif()
    # Embed the public Game Client policy so every player's build can reach the shared deployment.
    file(READ "${GDL_EOS_CONFIG_FILE}" gdl_eos_config_text)
    string(REPLACE "\\" "\\\\" gdl_eos_config_text "${gdl_eos_config_text}")
    string(REPLACE "\"" "\\\"" gdl_eos_config_text "${gdl_eos_config_text}")
    string(REPLACE "\r" "" gdl_eos_config_text "${gdl_eos_config_text}")
    string(REPLACE "\n" "\\n\" \\\n  \"" gdl_eos_config_text "${gdl_eos_config_text}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/gdl_eos_embedded.h.tmp"
      "#pragma once\n#define GDL_EOS_EMBEDDED_CONFIG \\\n  \"${gdl_eos_config_text}\"\n")
    file(COPY_FILE "${CMAKE_CURRENT_BINARY_DIR}/gdl_eos_embedded.h.tmp"
      "${CMAKE_CURRENT_BINARY_DIR}/gdl_eos_embedded.h" ONLY_IF_DIFFERENT)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GDL_EOS_CONFIG_FILE}")
    target_include_directories(gdl_eos_multiplayer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(gdl_eos_multiplayer PRIVATE GDL_EOS_EMBEDDED=1)
  endif()
endif()
add_library(gdl_multiplayer_service STATIC runtime/multiplayer_service.cpp)
target_include_directories(gdl_multiplayer_service PUBLIC runtime)
# Network build ID (runtime/multiplayer_service.h network_build_id): written at every build, so it never goes stale.
add_custom_target(gdl_net_source_id
  COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${CMAKE_SOURCE_DIR}" "-DGENERATED=${GDL_GENERATED_DIR}"
    "-DCOMPILER=${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
    "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/net/gdl_net_source_id.h" -P "${CMAKE_SOURCE_DIR}/runtime/net_source_id.cmake"
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/net/gdl_net_source_id.h"
  VERBATIM)
add_dependencies(gdl_multiplayer_service gdl_net_source_id)
target_include_directories(gdl_multiplayer_service PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/net")
target_link_libraries(gdl_multiplayer_service PUBLIC gdl_netplay gdl_lan_multiplayer gdl_save_profile)
if(TARGET gdl_eos_multiplayer)
  target_link_libraries(gdl_multiplayer_service PUBLIC gdl_eos_multiplayer)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/runtime/glide_bridge.cpp")
  add_library(gdl_glide_bridge STATIC runtime/glide_bridge.cpp)
  target_include_directories(gdl_glide_bridge PUBLIC runtime)
endif()
set(GDL_VOODOO_VENDOR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mame_voodoo")
set(GDL_VOODOO_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/voodoo_generated")
set(GDL_VOODOO_OUTPUTS)
foreach(name voodoo_tables.h voodoo_tables.inc voodoo_methods.inc voodoo_declarations.h voodoo_readers.h voodoo_excerpts.json voodoo_render_portable.cpp voodoo_render_portable.h voodoo_portability.json)
  list(APPEND GDL_VOODOO_OUTPUTS "${GDL_VOODOO_GENERATED}/${name}")
endforeach()
file(GLOB_RECURSE GDL_VOODOO_INPUTS CONFIGURE_DEPENDS "${GDL_VOODOO_VENDOR}/upstream/*" "${GDL_VOODOO_VENDOR}/reference/*")
add_custom_command(OUTPUT ${GDL_VOODOO_OUTPUTS}
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_voodoo_sources.py"
    --vendor "${GDL_VOODOO_VENDOR}" --output "${GDL_VOODOO_GENERATED}"
  DEPENDS tools/prepare_voodoo_sources.py runtime/voodoo_compat/anisotropic.inc runtime/voodoo_compat/anisotropic.h "${GDL_VOODOO_VENDOR}/manifest.json" ${GDL_VOODOO_INPUTS}
  VERBATIM)
add_custom_target(gdl_voodoo_prepare DEPENDS ${GDL_VOODOO_OUTPUTS})
add_library(gdl_voodoo_fifo STATIC runtime/voodoo_fifo.cpp)
target_include_directories(gdl_voodoo_fifo PUBLIC runtime)
set_target_properties(gdl_voodoo_fifo PROPERTIES CXX_STANDARD 20)
add_library(gdl_voodoo_raster STATIC runtime/voodoo_raster.cpp runtime/voodoo_compat/work_queue.cpp
  "${GDL_VOODOO_GENERATED}/voodoo_render_portable.cpp" "${GDL_VOODOO_VENDOR}/upstream/video/rgbutil.cpp")
add_dependencies(gdl_voodoo_raster gdl_voodoo_prepare)
target_include_directories(gdl_voodoo_raster PUBLIC runtime PRIVATE runtime/voodoo_compat "${GDL_VOODOO_VENDOR}/upstream" "${GDL_VOODOO_GENERATED}")
target_link_libraries(gdl_voodoo_raster PUBLIC gdl_glide_bridge Threads::Threads)
set_target_properties(gdl_voodoo_raster PROPERTIES CXX_STANDARD 20)
add_library(gdl_voodoo_device STATIC runtime/voodoo_device.cpp)
add_dependencies(gdl_voodoo_device gdl_voodoo_prepare)
target_include_directories(gdl_voodoo_device PUBLIC runtime PRIVATE runtime/voodoo_compat "${GDL_VOODOO_VENDOR}/upstream" "${GDL_VOODOO_GENERATED}")
target_link_libraries(gdl_voodoo_device PUBLIC gdl_voodoo_fifo gdl_voodoo_raster)
set_target_properties(gdl_voodoo_device PROPERTIES CXX_STANDARD 20)
if(WIN32) # Direct3D 12 Voodoo2 renderer (GDL_RENDERER=both|gpu), docs/gpu_live.md
  target_sources(gdl_voodoo_device PRIVATE runtime/gpu/voodoo_state.cpp runtime/gpu/d3d12_backend.cpp runtime/gpu/live_renderer.cpp)
  target_link_libraries(gdl_voodoo_device PUBLIC d3d12 dxgi dxguid d3dcompiler_47)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(gdl_voodoo_raster PRIVATE -fno-strict-aliasing -fno-fast-math -ffp-contract=off -frounding-math)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    target_compile_options(gdl_voodoo_raster PRIVATE -ffp-exception-behavior=strict)
  endif()
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/runtime/frame_clock.cpp")
  add_library(gdl_frame_clock STATIC runtime/frame_clock.cpp)
  target_include_directories(gdl_frame_clock PUBLIC runtime)
endif()

if(GDL_BUILD_GAME)
  file(GLOB GDL_GENERATED CONFIGURE_DEPENDS "${GDL_GENERATED_DIR}/funcs_*.c")
  if(NOT GDL_GENERATED)
    message(FATAL_ERROR "No recompiled game chunks. Run N64Recomp with recomp/config/gdl.toml first.")
  endif()
  set(GDL_TABLE "${CMAKE_CURRENT_BINARY_DIR}/generated/function_table.c")
  add_custom_command(OUTPUT "${GDL_TABLE}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_dispatch.py"
      --symbols "${CMAKE_CURRENT_SOURCE_DIR}/recomp/config/gdl_syms.toml"
      --header "${GDL_GENERATED_DIR}/funcs.h"
      --output "${GDL_TABLE}"
    DEPENDS tools/generate_dispatch.py recomp/config/gdl_syms.toml "${GDL_GENERATED_DIR}/funcs.h"
    VERBATIM)
  add_library(gdl_game OBJECT ${GDL_GENERATED} "${GDL_TABLE}" runtime/fast_support.cpp)
  target_include_directories(gdl_game PRIVATE runtime "${GDL_GENERATED_DIR}")
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gdl_game PRIVATE -O3 -fno-strict-aliasing -fno-fast-math -ffp-contract=off -frounding-math -fexceptions -funwind-tables -Wno-unused-variable -Wno-unused-label
      -Wno-backend-plugin)  # generated code: exempt from GDL_PGO_STALE_POLICY
  endif()
  add_executable(gdl_port runtime/main.cpp runtime/native_boot.cpp runtime/castle_refresh.cpp runtime/network_machine_state.cpp ${GDL_HARDWARE_SOURCES} $<TARGET_OBJECTS:gdl_game>)
  if(WIN32)
    # Explorer launches the game without allocating a console. Keep the normal
    # CRT main entry so arguments, exit codes and redirected diagnostics work.
    set_target_properties(gdl_port PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC)
      target_link_options(gdl_port PRIVATE /ENTRY:mainCRTStartup)
    else()
      target_link_options(gdl_port PRIVATE -Wl,--entry,mainCRTStartup)
    endif()
    enable_language(RC)
    target_sources(gdl_port PRIVATE runtime/widescreen_gameplay.cpp runtime/game_icon.rc)
    target_include_directories(gdl_port PRIVATE runtime)
    set_property(SOURCE runtime/game_icon.rc APPEND PROPERTY OBJECT_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/runtime/game_icon.ico" "${CMAKE_CURRENT_SOURCE_DIR}/runtime/gdl_port.manifest")
  endif()
  target_link_libraries(gdl_port PRIVATE gdl_runtime gdl_settings gdl_audio_output gdl_video_output gdl_input_replay gdl_native_renderer)
  target_sources(gdl_port PRIVATE runtime/autoplay.cpp) # opt-in diagnostic auto-player (GDL_AUTOPLAY)
  # The companion tests include autoplay.cpp without the split-screen hooks.
  set_source_files_properties(runtime/autoplay.cpp PROPERTIES COMPILE_DEFINITIONS GDL_COMPANION_CAMERA)
  # HD HUD textures over the arcade (Voodoo) picture in the SDL presenter (Linux): runtime/hud_overlay.h.
  target_sources(gdl_port PRIVATE runtime/hud_overlay.cpp runtime/arcade_outfits.cpp)
  # Live scene capture and recorder (GDL_SCENE_RECORD=<file>). Linked as objects: scene_record.cpp registers itself from a static object.
  add_library(gdl_scene_record OBJECT runtime/scene/scene_capture.cpp runtime/scene/scene_geometry.cpp runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp runtime/scene/scene_live.cpp runtime/scene/scene_stream.cpp runtime/scene/scene_record.cpp runtime/scene/ram_tape.cpp)
  set_target_properties(gdl_scene_record PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gdl_scene_record PRIVATE -fno-math-errno)
  endif()
  target_sources(gdl_port PRIVATE $<TARGET_OBJECTS:gdl_scene_record>)
  if(WIN32) # source B live (GDL_SCENE_SOURCE=1), docs/gpu_live.md
      add_library(gdl_scene_source OBJECT runtime/gpu/scene_source.cpp runtime/gpu/scene_preview_capture.cpp runtime/scene_render/scene_driver.cpp runtime/scene_render/scene_renderer.cpp runtime/scene_render/scene_material.cpp runtime/scene_render/scene_state.cpp runtime/scene/scene_interp.cpp runtime/scene/mesh_round.cpp)
    target_include_directories(gdl_scene_source PRIVATE runtime runtime/gpu runtime/scene runtime/scene_render)
    target_sources(gdl_scene_source PRIVATE runtime/scene/hero_perform.cpp)   # the heroes' own performances
    set_target_properties(gdl_scene_source PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
      target_compile_options(gdl_scene_source PRIVATE -fno-math-errno)
    endif()
    target_sources(gdl_port PRIVATE $<TARGET_OBJECTS:gdl_scene_source>)
    # select3d: the hero renderer registers itself with the presenter from a static object (linked as objects)
    add_library(gdl_select3d_renderer OBJECT runtime/select3d/select3d_renderer.cpp runtime/select3d/hero_rig.cpp runtime/select3d/hero_rig_perform.cpp runtime/select3d/select3d_scene.cpp)
    target_include_directories(gdl_select3d_renderer PRIVATE runtime runtime/gpu runtime/scene runtime/scene_render runtime/select3d)
    set_target_properties(gdl_select3d_renderer PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_sources(gdl_port PRIVATE $<TARGET_OBJECTS:gdl_select3d_renderer>)
    target_link_libraries(gdl_port PRIVATE gdl_select3d_core)
    target_link_libraries(gdl_port PRIVATE d3d12 dxgi dxguid d3dcompiler_47 windowscodecs ole32)
  endif()
  if(WIN32) # presenter stages: upscaler (docs/upscalers.md 16) and CRT post chain (docs/post_chain.md "Presenter stage")
    set(GDL_THIRD_PARTY "${CMAKE_SOURCE_DIR}/third_party")
    set(GDL_LIBRASHADER_DIR "${GDL_THIRD_PARTY}/librashader")
    add_library(gdl_presenter_stages OBJECT runtime/gpu/stage_glue.cpp)
    target_include_directories(gdl_presenter_stages PRIVATE runtime/gpu runtime/upscale runtime/post)
    set_target_properties(gdl_presenter_stages PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_compile_definitions(gdl_presenter_stages PRIVATE NOMINMAX)
    if(EXISTS "${GDL_THIRD_PARTY}/streamline/include/sl.h" AND EXISTS "${GDL_THIRD_PARTY}/fidelityfx/ffx-api/include" AND EXISTS "${GDL_THIRD_PARTY}/xess/inc")
      add_library(gdl_upscale_stage OBJECT runtime/upscale/upscale_stage.cpp runtime/upscale/upscaler.cpp runtime/upscale/sl_device.cpp runtime/upscale/up_fsr.cpp runtime/upscale/up_xess.cpp)
      target_include_directories(gdl_upscale_stage PRIVATE runtime/upscale runtime/gpu)
      target_include_directories(gdl_upscale_stage SYSTEM PRIVATE "${GDL_THIRD_PARTY}/streamline/include" "${GDL_THIRD_PARTY}/fidelityfx/ffx-api/include" "${GDL_THIRD_PARTY}/xess/inc")
      target_compile_definitions(gdl_upscale_stage PRIVATE UNICODE _UNICODE NOMINMAX)
      set_target_properties(gdl_upscale_stage PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
      target_sources(gdl_port PRIVATE $<TARGET_OBJECTS:gdl_upscale_stage>)
      target_link_libraries(gdl_port PRIVATE wintrust crypt32 version)
      target_compile_definitions(gdl_presenter_stages PRIVATE GDL_HAVE_UPSCALE UNICODE _UNICODE)
    endif()
    # Run even when the executable is current so an incomplete runtime folder is repaired.
    add_custom_target(gdl_upscale_runtime
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_SOURCE_DIR}/tools/upscale/stage_dlls.py" "${GDL_THIRD_PARTY}" "$<TARGET_FILE_DIR:gdl_port>/runtime_dlls"
      COMMENT "Staging vendor DLLs into runtime_dlls"
      VERBATIM)
    add_dependencies(gdl_port gdl_upscale_runtime)
    if(EXISTS "${GDL_LIBRASHADER_DIR}/bin/librashader.dll")
      add_library(gdl_post_stage OBJECT runtime/post/post_chain.cpp runtime/post/post_stage.cpp)
      target_include_directories(gdl_post_stage PRIVATE runtime/post runtime/gpu "${GDL_LIBRASHADER_DIR}/include")
      set_target_properties(gdl_post_stage PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
      target_sources(gdl_port PRIVATE $<TARGET_OBJECTS:gdl_post_stage>)
      target_compile_definitions(gdl_presenter_stages PRIVATE GDL_HAVE_POST)
      target_include_directories(gdl_presenter_stages PRIVATE "${GDL_LIBRASHADER_DIR}/include")
      add_custom_command(TARGET gdl_port POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${GDL_LIBRASHADER_DIR}/bin/librashader.dll" "${GDL_LIBRASHADER_DIR}/dxc/dxcompiler.dll" "${GDL_LIBRASHADER_DIR}/dxc/dxil.dll" $<TARGET_FILE_DIR:gdl_port>)
    endif()
    target_sources(gdl_port PRIVATE $<TARGET_OBJECTS:gdl_presenter_stages>)
    target_link_libraries(gdl_port PRIVATE d3d12 dxgi dxguid d3dcompiler_47 windowscodecs ole32)
  endif()
endif()

if(GDL_ENABLE_SDL)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/SDL3 build_sdl EXCLUDE_FROM_ALL)
    # Dependencies are vendored at reviewed commits. Normal builds verify them
    # without downloading or changing the user's SDL 3.2.24 checkout.
    set(GDL_IMGUI_VENDOR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
    set(GDL_COMMON_UI_VENDOR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/recomp_common_ui")
    add_custom_target(gdl_pc_ui_verify
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_pc_ui_dependencies.py" --verify
      COMMENT "Verifying pinned PC menu source dependencies"
      VERBATIM)
    add_library(gdl_imgui STATIC
      "${GDL_IMGUI_VENDOR}/imgui.cpp"
      "${GDL_IMGUI_VENDOR}/imgui_draw.cpp"
      "${GDL_IMGUI_VENDOR}/imgui_tables.cpp"
      "${GDL_IMGUI_VENDOR}/imgui_widgets.cpp"
      "${GDL_IMGUI_VENDOR}/backends/imgui_impl_sdl3.cpp"
      "${GDL_IMGUI_VENDOR}/backends/imgui_impl_sdlrenderer3.cpp")
    add_dependencies(gdl_imgui gdl_pc_ui_verify)
    target_include_directories(gdl_imgui PUBLIC "${GDL_IMGUI_VENDOR}" "${GDL_IMGUI_VENDOR}/backends")
    target_compile_definitions(gdl_imgui PUBLIC
      IMGUI_DEFINE_MATH_OPERATORS IMGUI_DISABLE_OBSOLETE_FUNCTIONS
      IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS)
    target_link_libraries(gdl_imgui PUBLIC SDL3::SDL3-static)
    # The menu's OFL fonts (Alegreya text, Cinzel labels, New Rocker headings and choices, Grenze Gotisch for the
    # achievement pop-up), embedded so the
    # program needs no font files beside it. Game art and the game's own font
    # are read from the user's disk image at run time (runtime/menu_theme.cpp).
    set(GDL_MENU_FONTS_CPP "${CMAKE_CURRENT_BINARY_DIR}/gdl_menu_fonts.cpp")
    set(GDL_MENU_EMBED_ITEMS
      "gdl_font_body=${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/alegreya/Alegreya-Variable.ttf"
      "gdl_font_label=${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/cinzel/Cinzel-Variable.ttf"
      "gdl_font_gothic=${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/grenze_gotisch/GrenzeGotisch-Bold.ttf"
      "gdl_font_title=${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/new_rocker/NewRocker-Regular.ttf"
      "gdl_achievement_emblems=${CMAKE_CURRENT_SOURCE_DIR}/assets/achievement_emblems/menu.rgba"
      "gdl_companion_book=${CMAKE_CURRENT_SOURCE_DIR}/assets/companions/book.rgba"
      "gdl_companion_chapel=${CMAKE_CURRENT_SOURCE_DIR}/assets/companions/chapel.rgba"
      "gdl_hud_items=${CMAKE_CURRENT_SOURCE_DIR}/assets/hud/minimal_items.rgba")
    set(GDL_MENU_EMBED_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_files.py")
    set(GDL_MENU_EMBED_MISSING "")
    foreach(_item IN LISTS GDL_MENU_EMBED_ITEMS)
      string(REGEX REPLACE "^[^=]*=" "" _path "${_item}")
      if(EXISTS "${_path}")
        list(APPEND GDL_MENU_EMBED_DEPENDS "${_path}")
      else()
        file(RELATIVE_PATH _rel "${CMAKE_CURRENT_SOURCE_DIR}" "${_path}")
        list(APPEND GDL_MENU_EMBED_MISSING "${_rel}")
      endif()
    endforeach()
    if(GDL_MENU_EMBED_MISSING)
      string(JOIN ", " _missing_str ${GDL_MENU_EMBED_MISSING})
      message(STATUS "Optional embedded menu assets not found (${_missing_str}); runtime fallbacks will be used")
    endif()
    add_custom_command(OUTPUT "${GDL_MENU_FONTS_CPP}"
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_files.py" --optional "${GDL_MENU_FONTS_CPP}"
        ${GDL_MENU_EMBED_ITEMS}
      DEPENDS ${GDL_MENU_EMBED_DEPENDS}
      COMMENT "Embedding the PC menu fonts and interface artwork"
      VERBATIM)
    add_library(gdl_pc_menu STATIC runtime/pc_menu.cpp runtime/ui/option_previews.cpp runtime/gpu/scene_preview_capture.cpp runtime/quality_detect.cpp runtime/settings_profiles.cpp runtime/front_end.cpp runtime/menu_theme.cpp runtime/fsys.cpp runtime/ui/multiplayer_screen.cpp runtime/ui/health_hint.cpp "${GDL_COMMON_UI_VENDOR}/ui.cpp" "${GDL_MENU_FONTS_CPP}")
    add_dependencies(gdl_pc_menu gdl_pc_ui_verify)
    target_include_directories(gdl_pc_menu PUBLIC runtime "${GDL_COMMON_UI_VENDOR}")
    target_link_libraries(gdl_pc_menu PUBLIC gdl_settings_transaction gdl_imgui)
    add_library(gdl_platform STATIC runtime/platform.cpp runtime/ui/perf_overlay.cpp runtime/ui_sounds.cpp runtime/ui/achievements_screen.cpp runtime/ui/hall_of_heroes_screen.cpp runtime/ui/profile_screen.cpp runtime/update_check.cpp)
    # Title update check (runtime/update_check.h): the release this source is, read from the committed
    # RELEASE_VERSION file (bumped in the release commit). Never `git describe`: the release tags live on the
    # public branch, are not ancestors of this history and do not exist in a source archive, so it answered
    # v1.2 for every build and each one announced an update. -DGDL_RELEASE_VERSION=vX.Y overrides.
    if(NOT DEFINED GDL_RELEASE_VERSION)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/RELEASE_VERSION")
      file(STRINGS "${CMAKE_SOURCE_DIR}/RELEASE_VERSION" GDL_RELEASE_VERSION LIMIT_COUNT 1)
      string(STRIP "${GDL_RELEASE_VERSION}" GDL_RELEASE_VERSION)
    endif()
    if(NOT GDL_RELEASE_VERSION MATCHES "^v[0-9]+([.][0-9]+)+$")
      message(FATAL_ERROR "RELEASE_VERSION must hold one line such as v1.5 (got '${GDL_RELEASE_VERSION}')")
    endif()
    message(STATUS "Release version: ${GDL_RELEASE_VERSION}")
    set_source_files_properties(runtime/update_check.cpp PROPERTIES COMPILE_DEFINITIONS "GDL_RELEASE_VERSION=\"${GDL_RELEASE_VERSION}\"")
    if(WIN32)
      target_link_libraries(gdl_platform PRIVATE winhttp)
    endif()
    # Hero panels on the select screen and the title's saved-hero cards (display only; docs/pc_front_end.md).
    target_sources(gdl_platform PRIVATE runtime/hero_roster.cpp runtime/code_char_art.cpp runtime/ui/hero_overlay.cpp)
    target_sources(gdl_platform PRIVATE runtime/select3d/select3d_overlay.cpp)   # select3d: 3D heroes on the select screen
    add_library(gdl_bestiary STATIC runtime/bestiary/enemy_model.cpp runtime/bestiary/preview.cpp
        runtime/select3d/hero_rig.cpp runtime/scene/scene_capture.cpp runtime/scene/scene_geometry.cpp
        runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp)
    target_compile_features(gdl_bestiary PRIVATE cxx_std_20)
    target_include_directories(gdl_bestiary PRIVATE runtime runtime/scene)
    target_link_libraries(gdl_platform PUBLIC gdl_bestiary)
    target_sources(gdl_platform PRIVATE runtime/ui/bestiary_screen.cpp runtime/ui/bestiary_plate.cpp)
    # These sources use the scene geometry types (std::span). The other
    # UI sources still rely on the C++17 filesystem::path::u8string API.
    set_property(SOURCE runtime/platform.cpp runtime/ui/bestiary_screen.cpp runtime/ui/bestiary_plate.cpp APPEND
        PROPERTY COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/std:c++20,-std=c++20>")
    target_link_libraries(gdl_platform PUBLIC gdl_select3d_core)
    target_include_directories(gdl_platform PUBLIC runtime)
    target_link_libraries(gdl_platform PUBLIC SDL3::SDL3-static gdl_settings gdl_achievements gdl_audio_output gdl_pc_menu gdl_input_adapter gdl_presentation_effects gdl_multiplayer_service)
    if(TARGET gdl_port)
      target_compile_definitions(gdl_port PRIVATE GDL_HAS_SDL=1)
      target_link_libraries(gdl_port PRIVATE gdl_platform gdl_input_adapter)
      if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Keep the Linux player portable across distros (including SteamOS) with no libstdc++/libgcc version coupling.
        target_link_options(gdl_port PRIVATE -static-libstdc++ -static-libgcc)
      endif()
      if((APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux") AND EXISTS "${CMAKE_SOURCE_DIR}/tools/package/native_archive.py")
        add_custom_target(gdl_native_archive
          COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/package/native_archive.py"
                  "$<TARGET_FILE:gdl_port>" "${CMAKE_BINARY_DIR}/packages"
          DEPENDS gdl_port
          VERBATIM)
      endif()
    endif()
endif()
if(TARGET gdl_port AND TARGET gdl_eos_multiplayer)
  add_custom_command(TARGET gdl_port POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${GDL_EOS_RUNTIME}" "$<TARGET_FILE_DIR:gdl_port>"
    COMMENT "Staging the EOS runtime beside gdl_port")
  # Only $ORIGIN: no search path to the build machine's SDK folder in the shipped player.
  set_target_properties(gdl_port PROPERTIES SKIP_BUILD_RPATH ON)
endif()
if(TARGET gdl_port OR TARGET gdl_platform)
  include(runtime/import/import.cmake) # first-run import, libchdr (agent r8_frontend)
endif()

if(GDL_BUILD_TESTS)
  enable_testing()
  if(NOT WIN32 AND TARGET gdl_import)
    add_executable(gdl_linux_import_tests tests/linux_import_tests.cpp runtime/fsys.cpp)
    target_link_libraries(gdl_linux_import_tests PRIVATE gdl_import)
    add_test(NAME linux_import_paths COMMAND gdl_linux_import_tests)
  endif()
  # First-boot import SHA-1: SHA-NI and portable paths against FIPS vectors and each other.
  add_executable(gdl_import_sha1_tests tests/import_sha1_tests.cpp runtime/import/hashes.cpp)
  target_include_directories(gdl_import_sha1_tests PRIVATE runtime)
  add_test(NAME import_sha1 COMMAND gdl_import_sha1_tests)
  add_test(NAME import_sha1_portable COMMAND gdl_import_sha1_tests)
  set_tests_properties(import_sha1_portable PROPERTIES ENVIRONMENT "GDL_SHA1_PORTABLE=1")
  # Castle checkpoint / start-up SHA-256 (runtime/sha256_fast.h): SHA-NI and portable paths.
  add_executable(gdl_sha256_tests tests/sha256_tests.cpp)
  target_include_directories(gdl_sha256_tests PRIVATE runtime)
  add_test(NAME sha256_fast COMMAND gdl_sha256_tests)
  add_test(NAME sha256_portable COMMAND gdl_sha256_tests)
  set_tests_properties(sha256_portable PROPERTIES ENVIRONMENT "GDL_SHA256_PORTABLE=1")
  # Boot checkpoint files (runtime/castle_boot_cache.h): damaged, cut, empty and earlier-layout files read as absent.
  add_executable(gdl_castle_boot_cache_tests tests/castle_boot_cache_tests.cpp)
  target_include_directories(gdl_castle_boot_cache_tests PRIVATE runtime)
  add_test(NAME castle_boot_cache COMMAND gdl_castle_boot_cache_tests)
  if(TARGET gdl_import)
    # Audit N4: a non-ASCII profile / data folder in the environment must resolve exactly (wide getenv on Windows).
    add_executable(gdl_user_data_path_tests tests/user_data_path_tests.cpp runtime/fsys.cpp)
    target_link_libraries(gdl_user_data_path_tests PRIVATE gdl_import)
    add_test(NAME user_data_path_non_ascii COMMAND gdl_user_data_path_tests)
  endif()
  add_executable(gdl_native_save_kernel_tests tests/native_save_kernel_tests.cpp
    runtime/native_save_kernel.cpp runtime/vegas_io.cpp runtime/ioasic.cpp)
  target_compile_definitions(gdl_native_save_kernel_tests PRIVATE GDL_NATIVE_SAVE_KERNEL=1)
  target_include_directories(gdl_native_save_kernel_tests PRIVATE runtime src/include)
  add_test(NAME native_save_kernel_services COMMAND gdl_native_save_kernel_tests)
  add_test(NAME package_release_acceptance COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/package_acceptance_tests.py")
  add_executable(gdl_presentation_effects_tests tests/presentation_effects_tests.cpp)
  add_executable(gdl_attract_boot_tests tests/attract_boot_tests.cpp)
  target_include_directories(gdl_attract_boot_tests PRIVATE runtime)
  add_test(NAME attract_boot_transition COMMAND gdl_attract_boot_tests)
  target_link_libraries(gdl_presentation_effects_tests PRIVATE gdl_presentation_effects)
  add_test(NAME presentation_image_effects COMMAND gdl_presentation_effects_tests)
  add_executable(gdl_native_renderer_tests tests/native_renderer_tests.cpp)
  target_link_libraries(gdl_native_renderer_tests PRIVATE gdl_native_renderer)
  add_test(NAME native_renderer_contract COMMAND gdl_native_renderer_tests)
  add_executable(gdl_voodoo_parallel_tests tests/voodoo_parallel_tests.cpp)
  target_link_libraries(gdl_voodoo_parallel_tests PRIVATE gdl_voodoo_raster)
  set_target_properties(gdl_voodoo_parallel_tests PROPERTIES CXX_STANDARD 20)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gdl_voodoo_parallel_tests PRIVATE -fno-strict-aliasing -fno-fast-math -ffp-contract=off -frounding-math)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
      target_compile_options(gdl_voodoo_parallel_tests PRIVATE -ffp-exception-behavior=strict)
    endif()
  endif()
  add_test(NAME voodoo_parallel_and_anisotropic COMMAND gdl_voodoo_parallel_tests)
  add_test(NAME voodoo_parallel_exit_lifetime COMMAND gdl_voodoo_parallel_tests --exit-lifetime)
  set_tests_properties(voodoo_parallel_and_anisotropic PROPERTIES TIMEOUT 60 ENVIRONMENT "GDL_RASTER_MIN_UNITS=8")
  set_tests_properties(voodoo_parallel_exit_lifetime PROPERTIES TIMEOUT 30 ENVIRONMENT "GDL_RASTER_MIN_UNITS=8")
  add_executable(gdl_input_replay_tests tests/input_replay_tests.cpp runtime/ioasic.cpp)
  target_link_libraries(gdl_input_replay_tests PRIVATE gdl_input_replay)
  add_test(NAME input_replay COMMAND gdl_input_replay_tests)
  add_executable(gdl_network_analog_tests tests/network_analog_tests.cpp)
  target_include_directories(gdl_network_analog_tests PRIVATE runtime)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gdl_network_analog_tests PRIVATE -frounding-math)   # the test changes the FPU rounding mode
  endif()
  add_test(NAME network_analog_rounding COMMAND gdl_network_analog_tests)
  add_executable(gdl_netplay_tests tests/netplay_tests.cpp)
  target_link_libraries(gdl_netplay_tests PRIVATE gdl_netplay)
  add_test(NAME four_player_netplay_protocol COMMAND gdl_netplay_tests)
  add_executable(gdl_lan_multiplayer_tests tests/lan_multiplayer_tests.cpp)
  target_link_libraries(gdl_lan_multiplayer_tests PRIVATE gdl_lan_multiplayer)
  add_test(NAME lan_multiplayer_transport COMMAND gdl_lan_multiplayer_tests)
  add_executable(gdl_multiplayer_service_tests tests/multiplayer_service_tests.cpp)
  target_link_libraries(gdl_multiplayer_service_tests PRIVATE gdl_multiplayer_service)
  add_test(NAME multiplayer_service_lan_launch COMMAND gdl_multiplayer_service_tests)
  add_executable(gdl_multiplayer_guest_tests tests/multiplayer_guest_tests.cpp)
  target_link_libraries(gdl_multiplayer_guest_tests PRIVATE gdl_multiplayer_service)
  add_test(NAME multiplayer_guest_seats COMMAND gdl_multiplayer_guest_tests)
  set_tests_properties(multiplayer_guest_seats PROPERTIES TIMEOUT 60)
  if(TARGET gdl_eos_multiplayer)
    add_executable(gdl_eos_multiplayer_smoke tests/eos_multiplayer_smoke.cpp)
    target_link_libraries(gdl_eos_multiplayer_smoke PRIVATE gdl_eos_multiplayer)
  endif()
  if(TARGET gdl_pc_menu)
    add_executable(gdl_front_end_tests tests/front_end_tests.cpp)
    target_link_libraries(gdl_front_end_tests PRIVATE gdl_pc_menu)
    add_test(NAME front_end_multiplayer_action COMMAND gdl_front_end_tests)
    add_executable(gdl_multiplayer_screen_tests tests/multiplayer_screen_tests.cpp)
    target_link_libraries(gdl_multiplayer_screen_tests PRIVATE gdl_pc_menu)
    add_test(NAME multiplayer_screen COMMAND gdl_multiplayer_screen_tests)
  endif()
  # Saved-hero (NVRAM passport) parser, select-screen state and statistics reader (runtime/hero_roster.*).
  add_executable(gdl_hero_roster_tests tests/hero_roster_tests.cpp runtime/hero_roster.cpp)
  target_include_directories(gdl_hero_roster_tests PRIVATE runtime)
  add_test(NAME hero_roster COMMAND gdl_hero_roster_tests)
  add_executable(gdl_hero_workers_tests tests/hero_workers_tests.cpp)
  target_include_directories(gdl_hero_workers_tests PRIVATE runtime)
  target_link_libraries(gdl_hero_workers_tests PRIVATE Threads::Threads)
  set_target_properties(gdl_hero_workers_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
  add_test(NAME hero_vertex_workers COMMAND gdl_hero_workers_tests)
  set_tests_properties(hero_vertex_workers PROPERTIES TIMEOUT 30)
  # Code characters' HD select columns (runtime/code_char_art.*): PlayerLoad's passport-model test and the pack alias table.
  add_executable(gdl_code_char_art_tests tests/code_char_art_tests.cpp runtime/code_char_art.cpp runtime/hero_roster.cpp)
  target_include_directories(gdl_code_char_art_tests PRIVATE runtime)
  add_test(NAME code_char_art COMMAND gdl_code_char_art_tests)
  # Console-style play (runtime/console_play.*): save injection, gold-priced health, holds, hero registry and entry fill.
  add_executable(gdl_console_play_tests tests/console_play_tests.cpp runtime/console_play.cpp)
  target_include_directories(gdl_console_play_tests PRIVATE runtime)
  set_target_properties(gdl_console_play_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
  add_test(NAME console_play COMMAND gdl_console_play_tests)
  # Named heroes and the single save (runtime/save_profile.*, runtime/profile_play.*): names, keys, the save file,
  # seat tables, and the entry fill / name / timer hooks on synthetic guest RAM.
  add_executable(gdl_save_profile_tests tests/save_profile_tests.cpp runtime/console_play.cpp runtime/profile_play.cpp)
  target_link_libraries(gdl_save_profile_tests PRIVATE gdl_save_profile)
  set_target_properties(gdl_save_profile_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
  add_test(NAME save_profile COMMAND gdl_save_profile_tests)
  add_test(NAME check_passports COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_check_passports.py")
  # select3d: hero files, the hero cache from a synthetic disk, key frames, select-screen columns and timeline.
  add_executable(gdl_select3d_tests tests/select3d_tests.cpp runtime/select3d/hero_rig.cpp
      runtime/select3d/select3d_scene.cpp runtime/select3d/hero_rig_perform.cpp runtime/scene/hero_perform.cpp
      runtime/scene/scene_capture.cpp runtime/scene/scene_geometry.cpp runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp)
  set_target_properties(gdl_select3d_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
  target_link_libraries(gdl_select3d_tests PRIVATE gdl_select3d_core)
  add_test(NAME select3d COMMAND gdl_select3d_tests)
  add_executable(gdl_bestiary_tests tests/bestiary_tests.cpp runtime/bestiary/enemy_model.cpp runtime/bestiary/preview.cpp
      runtime/fsys.cpp runtime/select3d/hero_rig.cpp runtime/scene/scene_capture.cpp
      runtime/scene/scene_geometry.cpp runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp)
  target_compile_features(gdl_bestiary_tests PRIVATE cxx_std_20)
  target_sources(gdl_bestiary_tests PRIVATE runtime/console_play.cpp)
  target_link_libraries(gdl_bestiary_tests PRIVATE gdl_select3d_core)
  add_test(NAME bestiary COMMAND gdl_bestiary_tests)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/roms/gauntdl.img")
    add_test(NAME bestiary_models COMMAND gdl_bestiary_tests "${CMAKE_CURRENT_SOURCE_DIR}/roms/gauntdl.img")
  endif()
  if(WIN32 AND TARGET gdl_voodoo_device)
    # select3d through the offscreen Direct3D 12 presenter: the OverlayTextureSource hook and, given the disk image, the
    # hero renderer itself (gdl_select3d_presenter_tests roms/gauntdl.img). Skips without a Direct3D 12 device.
    add_executable(gdl_select3d_presenter_tests tests/select3d_presenter_tests.cpp runtime/select3d/select3d_renderer.cpp
        runtime/select3d/hero_rig.cpp runtime/select3d/hero_rig_perform.cpp runtime/scene/hero_perform.cpp runtime/select3d/select3d_scene.cpp runtime/scene_render/scene_renderer.cpp
        runtime/scene_render/scene_material.cpp runtime/scene_render/scene_state.cpp runtime/scene/scene_capture.cpp
        runtime/scene/scene_geometry.cpp runtime/scene/mesh_round.cpp runtime/scene/scene_interp.cpp runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp
        runtime/fsys.cpp)
    target_include_directories(gdl_select3d_presenter_tests PRIVATE runtime runtime/gpu runtime/scene runtime/scene_render runtime/select3d)
    set_target_properties(gdl_select3d_presenter_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_link_libraries(gdl_select3d_presenter_tests PRIVATE gdl_voodoo_device gdl_select3d_core d3d12 dxgi dxguid d3dcompiler_47)
    if(TARGET gdl_texture_webp)
      target_link_libraries(gdl_select3d_presenter_tests PRIVATE gdl_texture_webp)
    endif()
    add_test(NAME select3d_presenter COMMAND gdl_select3d_presenter_tests)
    # The presenter's swap chain (made again when frame generation is switched, display found behind a proxy chain) on a
    # hidden window, and colour assist in the ambient light. Skips without a Direct3D 12 device.
    add_executable(gdl_presenter_tests tests/presenter_tests.cpp)
    target_include_directories(gdl_presenter_tests PRIVATE runtime runtime/gpu)
    set_target_properties(gdl_presenter_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_link_libraries(gdl_presenter_tests PRIVATE gdl_voodoo_device d3d12 dxgi dxguid d3dcompiler_47 user32)
    add_test(NAME presenter COMMAND gdl_presenter_tests)
  endif()
  if(TARGET gdl_texture_webp)
    # HD texture packs naming .webp images (texture_cache.h): exact lossless round trip, 8x HUD lettering, size gate.
    add_executable(gdl_hd_texture_webp_tests tests/hd_texture_webp_tests.cpp)
    set_target_properties(gdl_hd_texture_webp_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_include_directories(gdl_hd_texture_webp_tests PRIVATE runtime)
    target_link_libraries(gdl_hd_texture_webp_tests PRIVATE gdl_texture_webp)
    target_compile_definitions(gdl_hd_texture_webp_tests PRIVATE GDL_PROPS_PACK="${CMAKE_CURRENT_SOURCE_DIR}/assets/props3d/props3d")
    if(WIN32)
      target_link_libraries(gdl_hd_texture_webp_tests PRIVATE windowscodecs ole32)
    endif()
    add_test(NAME hd_texture_webp COMMAND gdl_hd_texture_webp_tests)
    add_executable(gdl_arcade_outfits_tests tests/arcade_outfits_tests.cpp runtime/arcade_outfits.cpp runtime/scene/scene_geometry.cpp)
    target_compile_features(gdl_arcade_outfits_tests PRIVATE cxx_std_20)
    target_link_libraries(gdl_arcade_outfits_tests PRIVATE gdl_voodoo_raster gdl_texture_webp)
    add_test(NAME arcade_outfits COMMAND gdl_arcade_outfits_tests)
  endif()
  find_package(Threads REQUIRED)
  add_executable(gdl_mame_hotspot_tests tests/mame_hotspot_tests.cpp runtime/mame_hotspots.cpp)
  target_include_directories(gdl_mame_hotspot_tests PRIVATE runtime)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/extract/gauntdl_text.bin")
    add_test(NAME mame_drc_hotspot_exact_lookup COMMAND gdl_mame_hotspot_tests "${CMAKE_CURRENT_SOURCE_DIR}/extract/gauntdl_text.bin")
  else()
    add_test(NAME mame_drc_hotspot_exact_lookup COMMAND gdl_mame_hotspot_tests)
  endif()
  add_executable(gdl_uart16550_tests tests/uart16550_tests.cpp runtime/uart16550.cpp)
  add_executable(gdl_uart16550_fixture_replay tests/uart16550_fixture_replay.cpp runtime/uart16550.cpp)
  foreach(target gdl_uart16550_tests gdl_uart16550_fixture_replay)
    target_include_directories(${target} PRIVATE runtime)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 20)
  endforeach()
  set(GDL_UART_SEED "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/uart_rtc_dcs_audit_01/launch_uart_state.txt")
  if(EXISTS "${GDL_UART_SEED}")
    add_test(NAME uart16550 COMMAND gdl_uart16550_tests "${GDL_UART_SEED}")
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_uart_fixture.py")
      message(STATUS "uart16550_mame_timing_replay skipped: tools/replay_uart_fixture.py is missing (tools/ is largely untracked; copy it from the main checkout)")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/uart16550_timing_v2/uart_events.tsv")
      add_test(NAME uart16550_mame_timing_replay COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_uart_fixture.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/uart16550_timing_v2/uart_events.tsv"
        "${GDL_UART_SEED}" $<TARGET_FILE:gdl_uart16550_fixture_replay>)
    endif()
  else()
    add_test(NAME uart16550 COMMAND gdl_uart16550_tests)
  endif()
  add_executable(gdl_hardware_uart_tests tests/hardware_uart_tests.cpp ${GDL_HARDWARE_SOURCES})
  target_include_directories(gdl_hardware_uart_tests PRIVATE runtime)
  if(EXISTS "${GDL_UART_SEED}")
    add_test(NAME uart16550_nile_bridge COMMAND gdl_hardware_uart_tests "${GDL_UART_SEED}")
  else()
    add_test(NAME uart16550_nile_bridge COMMAND gdl_hardware_uart_tests)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/output_paths_tests.cpp")
    add_executable(gdl_output_paths_tests tests/output_paths_tests.cpp)
    target_link_libraries(gdl_output_paths_tests PRIVATE gdl_output_paths)
    add_test(NAME host_output_file_protection COMMAND gdl_output_paths_tests)
  endif()
  add_executable(gdl_runtime_tests tests/runtime_tests.cpp tests/host_fp_environment_tests.cpp runtime/decomp_link/cp0_bridge.cpp)
  target_include_directories(gdl_runtime_tests PRIVATE src/include)
  target_link_libraries(gdl_runtime_tests PRIVATE gdl_runtime)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gdl_runtime_tests PRIVATE -fno-fast-math -ffp-contract=off -frounding-math -fno-strict-aliasing)
  endif()
  add_test(NAME runtime_memory_fpu_cp0 COMMAND gdl_runtime_tests)
  add_executable(gdl_ioasic_diagnostic_wait_tests
    tests/ioasic_diagnostic_wait_tests.c src/input/ioasic_18.c)
  target_include_directories(gdl_ioasic_diagnostic_wait_tests PRIVATE src src/include)
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gdl_ioasic_diagnostic_wait_tests PRIVATE -O2)
  endif()
  add_test(NAME ioasic_diagnostic_delayed_completion COMMAND gdl_ioasic_diagnostic_wait_tests)
  set_tests_properties(ioasic_diagnostic_delayed_completion PROPERTIES TIMEOUT 5)
  add_executable(gdl_audio_output_tests tests/audio_output_tests.cpp)
  target_link_libraries(gdl_audio_output_tests PRIVATE gdl_audio_output)
  add_test(NAME dcs_pcm_capture_and_host_routing COMMAND gdl_audio_output_tests)
  add_executable(gdl_audio_pacing_tests tests/audio_pacing_tests.cpp)
  target_include_directories(gdl_audio_pacing_tests PRIVATE runtime)
  add_test(NAME audio_pacing_and_recovery COMMAND gdl_audio_pacing_tests)
  add_executable(gdl_sound_events_tests tests/sound_events_tests.cpp)
  target_link_libraries(gdl_sound_events_tests PRIVATE gdl_audio_output)
  add_test(NAME sound_event_tap COMMAND gdl_sound_events_tests)
  add_executable(gdl_audio_stems_tests tests/audio_stems_tests.cpp runtime/ioasic.cpp ${GDL_DCS_SOURCES})
  target_link_libraries(gdl_audio_stems_tests PRIVATE gdl_audio_output)
  add_test(NAME audio_stems COMMAND gdl_audio_stems_tests)
  add_executable(gdl_audio_remaster_tests tests/audio_remaster_tests.cpp)
  target_link_libraries(gdl_audio_remaster_tests PRIVATE gdl_audio_output)
  add_test(NAME audio_remaster COMMAND gdl_audio_remaster_tests)
  add_executable(gdl_sound_engine_tests tests/sound_engine_tests.cpp)
  target_link_libraries(gdl_sound_engine_tests PRIVATE gdl_audio_output)
  add_test(NAME sound_engine COMMAND gdl_sound_engine_tests)
  add_executable(gdl_sound_boss_tap_tests tests/sound_boss_tap_tests.cpp)
  target_link_libraries(gdl_sound_boss_tap_tests PRIVATE gdl_audio_output)
  add_test(NAME sound_boss_tap COMMAND gdl_sound_boss_tap_tests)
  add_executable(gdl_boss_fx_tests tests/boss_fx_tests.cpp)
  target_include_directories(gdl_boss_fx_tests PRIVATE runtime/scene_render)
  target_compile_features(gdl_boss_fx_tests PRIVATE cxx_std_20)
  add_test(NAME boss_fx COMMAND gdl_boss_fx_tests ${CMAKE_SOURCE_DIR}/assets/fx/tune)
  # Final output limiter: nothing may leave the port above -1 dBFS true peak.
  add_executable(gdl_audio_final_limiter_tests tests/audio_final_limiter_tests.cpp runtime/dcs_stems.cpp)
  target_link_libraries(gdl_audio_final_limiter_tests PRIVATE gdl_audio_output)
  if(EXISTS ${CMAKE_SOURCE_DIR}/build/rtgi-evidence/live-gameplay/audio.gdlpcm)
    add_test(NAME audio_final_limiter COMMAND gdl_audio_final_limiter_tests
      ${CMAKE_SOURCE_DIR}/build/rtgi-evidence/live-gameplay/audio.gdlpcm)
  else()
    add_test(NAME audio_final_limiter COMMAND gdl_audio_final_limiter_tests)
  endif()
  set_tests_properties(audio_final_limiter PROPERTIES TIMEOUT 600)
  if(TARGET SDL3::SDL3-static)
    # Every sound source through the one master bus (SDL dummy audio driver, no device).
    add_executable(gdl_audio_master_bus_tests tests/audio_master_bus_tests.cpp)
    target_include_directories(gdl_audio_master_bus_tests PRIVATE runtime)
    target_link_libraries(gdl_audio_master_bus_tests PRIVATE SDL3::SDL3-static)
    add_test(NAME audio_master_bus COMMAND gdl_audio_master_bus_tests)
    set_tests_properties(audio_master_bus PROPERTIES TIMEOUT 120)
    add_executable(gdl_audio_device_tests tests/audio_device_tests.cpp)
    target_include_directories(gdl_audio_device_tests PRIVATE runtime)
    target_link_libraries(gdl_audio_device_tests PRIVATE SDL3::SDL3-static)
    add_test(NAME audio_device_switch COMMAND gdl_audio_device_tests)
    set_tests_properties(audio_device_switch PROPERTIES TIMEOUT 60)
    # Offline render/measurement of the host audio path (docs/AUDIO_ENHANCEMENTS.md).
    add_executable(gdl_audio_render tools/audio/gdl_audio_render.cpp)
    target_link_libraries(gdl_audio_render PRIVATE gdl_audio_output SDL3::SDL3-static)
  endif()
  add_executable(gdl_video_output_tests tests/video_output_tests.cpp)
  target_link_libraries(gdl_video_output_tests PRIVATE gdl_video_output)
  add_test(NAME real_frame_handoff_capture COMMAND gdl_video_output_tests)
  add_executable(gdl_strip_compare_tests tests/strip_compare_tests.cpp)
  target_include_directories(gdl_strip_compare_tests PRIVATE runtime)
  add_test(NAME present_pixel_strip_compare COMMAND gdl_strip_compare_tests)
  add_executable(gdl_voodoo_fifo_tests tests/voodoo_fifo_tests.cpp)
  target_link_libraries(gdl_voodoo_fifo_tests PRIVATE gdl_voodoo_fifo)
  set_target_properties(gdl_voodoo_fifo_tests PROPERTIES CXX_STANDARD 20)
  add_test(NAME voodoo_command_legacy_fifos COMMAND gdl_voodoo_fifo_tests)
  add_executable(gdl_voodoo_raster_tests tests/voodoo_raster_tests.cpp)
  target_link_libraries(gdl_voodoo_raster_tests PRIVATE gdl_voodoo_raster gdl_output_paths)
  set_target_properties(gdl_voodoo_raster_tests PROPERTIES CXX_STANDARD 20)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gdl_voodoo_raster_tests PRIVATE -fno-strict-aliasing -fno-fast-math -ffp-contract=off -frounding-math)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
      target_compile_options(gdl_voodoo_raster_tests PRIVATE -ffp-exception-behavior=strict)
    endif()
  endif()
  add_test(NAME voodoo_pixel_raster COMMAND gdl_voodoo_raster_tests)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/voodoo_setup_fixture_replay.cpp" AND
     EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_voodoo_setup_overflow.py" AND
     EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_voodoo_setup_fixture.py")
    add_executable(gdl_voodoo_setup_fixture_replay tests/voodoo_setup_fixture_replay.cpp)
    target_link_libraries(gdl_voodoo_setup_fixture_replay PRIVATE gdl_voodoo_raster)
    set_target_properties(gdl_voodoo_setup_fixture_replay PROPERTIES CXX_STANDARD 20)
    add_test(NAME voodoo_finite_setup_overflow_replay COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_voodoo_setup_overflow.py"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/voodoo_setup_overflow_20261109"
      $<TARGET_FILE:gdl_voodoo_setup_fixture_replay>)
    add_test(NAME voodoo_general_empty_span_replay COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_voodoo_setup_overflow.py"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/voodoo_setup_general_overflow_20261109"
      $<TARGET_FILE:gdl_voodoo_setup_fixture_replay>)
    add_test(NAME voodoo_drawn_setup_overflow_replay COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_voodoo_setup_overflow.py" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/voodoo_setup_drawn_overflow_20261111" $<TARGET_FILE:gdl_voodoo_setup_fixture_replay>)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/voodoo_degenerate_v2")
      add_test(NAME voodoo_degenerate_setup_replay COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_voodoo_setup_fixture.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/voodoo_degenerate_v2"
        $<TARGET_FILE:gdl_voodoo_setup_fixture_replay>)
    endif()
  else()
    message(STATUS "voodoo setup/overflow replay tests skipped: tests/voodoo_setup_fixture_replay.cpp or tools/replay_voodoo_setup_*.py is missing (tools/ and tests/ are largely untracked; copy them from the main checkout)")
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/voodoo_pixels/clear_color.bin")
    add_test(NAME voodoo_mame_pixel_readbacks COMMAND gdl_voodoo_raster_tests --reference "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/voodoo_pixels")
  endif()
  add_test(NAME voodoo_prepare_paths COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/voodoo_prepare_tests.py")
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/voodoo_device_tests.cpp")
    add_executable(gdl_voodoo_device_tests tests/voodoo_device_tests.cpp)
    target_link_libraries(gdl_voodoo_device_tests PRIVATE gdl_voodoo_device)
    set_target_properties(gdl_voodoo_device_tests PROPERTIES CXX_STANDARD 20)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/voodoo_pixels/clear_color.bin")
      add_test(NAME voodoo_clocked_device COMMAND gdl_voodoo_device_tests "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/voodoo_pixels")
    else()
      add_test(NAME voodoo_clocked_device COMMAND gdl_voodoo_device_tests)
    endif()
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/voodoo_fixture_replay.cpp")
    add_executable(gdl_voodoo_fixture_replay tests/voodoo_fixture_replay.cpp)
    target_link_libraries(gdl_voodoo_fixture_replay PRIVATE gdl_voodoo_device)
    set_target_properties(gdl_voodoo_fixture_replay PROPERTIES CXX_STANDARD 20)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_voodoo_fixture.py")
      message(STATUS "voodoo_mame_timing_replay skipped: tools/replay_voodoo_fixture.py is missing (tools/ is largely untracked; copy it from the main checkout)")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/voodoo_fifo_timing_v1")
      add_test(NAME voodoo_mame_timing_replay COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/replay_voodoo_fixture.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/voodoo_fifo_timing_v1"
        $<TARGET_FILE:gdl_voodoo_fixture_replay>)
    endif()
  endif()
  add_executable(gdl_hardware_voodoo_tests tests/hardware_voodoo_tests.cpp ${GDL_HARDWARE_SOURCES})
  target_include_directories(gdl_hardware_voodoo_tests PRIVATE runtime)
  add_test(NAME voodoo_pci_memory_bridge COMMAND gdl_hardware_voodoo_tests)
  add_executable(gdl_adsp_idle_tests tests/adsp_idle_tests.cpp runtime/adsp2104.cpp)
  target_include_directories(gdl_adsp_idle_tests PRIVATE runtime)
  add_test(NAME adsp_exact_self_jump COMMAND gdl_adsp_idle_tests)
  add_executable(gdl_adsp_quiet_prefix_tests tests/adsp_quiet_prefix_tests.cpp runtime/adsp2104.cpp)
  target_include_directories(gdl_adsp_quiet_prefix_tests PRIVATE runtime)
  add_test(NAME adsp_register_prefix_proof COMMAND gdl_adsp_quiet_prefix_tests)
  add_executable(gdl_dcs_quiet_prefix_tests tests/dcs_quiet_prefix_tests.cpp runtime/ioasic.cpp ${GDL_DCS_SOURCES})
  target_include_directories(gdl_dcs_quiet_prefix_tests PRIVATE runtime)
  add_test(NAME dcs_exact_register_prefix COMMAND gdl_dcs_quiet_prefix_tests)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dcs2.cpp")
    add_executable(gdl_dcs2_tests tests/test_dcs2.cpp runtime/ioasic.cpp ${GDL_DCS_SOURCES})
    target_include_directories(gdl_dcs2_tests PRIVATE runtime)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/extract/vegassio_boot.bin")
      add_test(NAME dcs2_adsp_board COMMAND gdl_dcs2_tests "${CMAKE_CURRENT_SOURCE_DIR}/extract/vegassio_boot.bin")
    else()
      message(STATUS "DCS board test not registered: extract/vegassio_boot.bin is required")
    endif()
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_hardware_dcs.cpp")
    add_executable(gdl_hardware_dcs_tests tests/test_hardware_dcs.cpp ${GDL_HARDWARE_SOURCES})
    target_include_directories(gdl_hardware_dcs_tests PRIVATE runtime)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/extract/vegassio_boot.bin")
      add_test(NAME dcs2_vegas_bus_bridge COMMAND gdl_hardware_dcs_tests "${CMAKE_CURRENT_SOURCE_DIR}/extract/vegassio_boot.bin")
    else()
      message(STATUS "DCS bus-bridge test not registered: extract/vegassio_boot.bin is required")
    endif()
  endif()
  foreach(tool dcs_trace dcs_boot_probe)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/${tool}.cpp")
      add_executable(gdl_${tool} tools/${tool}.cpp runtime/ioasic.cpp ${GDL_DCS_SOURCES})
      target_include_directories(gdl_${tool} PRIVATE runtime)
      target_link_libraries(gdl_${tool} PRIVATE gdl_output_paths)
    endif()
  endforeach()
  if(Python3_EXECUTABLE AND TARGET gdl_dcs_trace AND TARGET gdl_dcs_boot_probe AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dcs_diagnostic_outputs.py")
    add_test(NAME dcs_diagnostic_output_protection COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dcs_diagnostic_outputs.py"
      "$<TARGET_FILE:gdl_dcs_trace>" "$<TARGET_FILE:gdl_dcs_boot_probe>")
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/hardware_test.cpp")
    add_executable(gdl_hardware_tests tests/hardware_test.cpp ${GDL_HARDWARE_SOURCES})
    target_include_directories(gdl_hardware_tests PRIVATE runtime)
    add_test(NAME vegas_controller COMMAND gdl_hardware_tests)
  endif()
  add_executable(gdl_cp0_derived_tests tests/cp0_derived_tests.cpp)
  target_include_directories(gdl_cp0_derived_tests PRIVATE runtime)
  set_target_properties(gdl_cp0_derived_tests PROPERTIES CXX_STANDARD 20)
  add_test(NAME cp0_random_publication COMMAND gdl_cp0_derived_tests)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fsys.cpp")
    add_executable(gdl_fsys_tests tests/test_fsys.cpp runtime/fsys.cpp)
    target_include_directories(gdl_fsys_tests PRIVATE runtime)
    add_test(NAME fsys_reader COMMAND gdl_fsys_tests)
  endif()
  add_library(gdl_native_game_services OBJECT src/os/game_services.c)
  target_compile_definitions(gdl_native_game_services PRIVATE GDL_NATIVE_FILE_SERVICE=1)
  target_include_directories(gdl_native_game_services PRIVATE runtime src/include src)
  target_compile_options(gdl_native_game_services PRIVATE -ffunction-sections)
  add_executable(gdl_native_file_service_tests tests/test_file_service.cpp
    runtime/file_service.cpp runtime/fsys.cpp runtime/ide.cpp runtime/ide_overlay.cpp
    src/os/game_file_read_start.c
    $<TARGET_OBJECTS:gdl_native_game_services>)
  target_compile_definitions(gdl_native_file_service_tests PRIVATE GDL_NATIVE_FILE_SERVICE=1)
  target_include_directories(gdl_native_file_service_tests PRIVATE runtime src/include src)
  target_compile_options(gdl_native_file_service_tests PRIVATE -ffunction-sections)
  if(APPLE)
    # Apple's linker has no --gc-sections; -dead_strip is its equivalent.
    target_link_options(gdl_native_file_service_tests PRIVATE -Wl,-dead_strip)
  else()
    target_link_options(gdl_native_file_service_tests PRIVATE -Wl,--gc-sections)
  endif()
  add_test(NAME native_file_service COMMAND gdl_native_file_service_tests)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ide.cpp")
    add_executable(gdl_ide_tests tests/test_ide.cpp runtime/ide.cpp runtime/ide_overlay.cpp
      runtime/fsys.cpp runtime/file_service.cpp)
    target_include_directories(gdl_ide_tests PRIVATE runtime)
    add_test(NAME ata_ide COMMAND gdl_ide_tests)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ide_overlay.cpp")
    add_executable(gdl_ide_overlay_tests tests/test_ide_overlay.cpp runtime/ide.cpp runtime/ide_overlay.cpp
      runtime/fsys.cpp runtime/file_service.cpp)
    target_include_directories(gdl_ide_overlay_tests PRIVATE runtime)
    add_test(NAME persistent_disk_overlay COMMAND gdl_ide_overlay_tests)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_hardware_pci_review.cpp")
    add_executable(gdl_pci_review_tests tests/test_hardware_pci_review.cpp ${GDL_HARDWARE_SOURCES})
    target_include_directories(gdl_pci_review_tests PRIVATE runtime)
    add_test(NAME pci_ide_bridge_edges COMMAND gdl_pci_review_tests)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_nile_state.cpp")
    add_executable(gdl_nile_state_tests tests/test_nile_state.cpp ${GDL_HARDWARE_SOURCES})
    target_include_directories(gdl_nile_state_tests PRIVATE runtime)
    add_test(NAME nile_state_import COMMAND gdl_nile_state_tests)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vegas_io.cpp")
    add_executable(gdl_vegas_io_tests tests/test_vegas_io.cpp runtime/vegas_io.cpp)
    target_include_directories(gdl_vegas_io_tests PRIVATE runtime)
    add_test(NAME vegas_fpga_rtc_cmos COMMAND gdl_vegas_io_tests)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vegas_io_rtc_state.cpp")
    add_executable(gdl_rtc_state_tests tests/test_vegas_io_rtc_state.cpp runtime/vegas_io.cpp)
    target_include_directories(gdl_rtc_state_tests PRIVATE runtime)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/rtc_launch_audit_01/launch_rtc_state.bin")
      add_test(NAME captured_rtc_phase_state COMMAND gdl_rtc_state_tests
        "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/rtc_launch_audit_01/launch_rtc_state.bin")
    else()
      add_test(NAME captured_rtc_phase_state COMMAND gdl_rtc_state_tests)
    endif()
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_hardware_vegas_io.cpp")
    add_executable(gdl_hardware_vegas_io_tests tests/test_hardware_vegas_io.cpp ${GDL_HARDWARE_SOURCES})
    target_include_directories(gdl_hardware_vegas_io_tests PRIVATE runtime)
    add_test(NAME vegas_io_bus_bridge COMMAND gdl_hardware_vegas_io_tests)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ioasic.cpp")
    add_executable(gdl_ioasic_tests tests/test_ioasic.cpp runtime/ioasic.cpp)
    target_include_directories(gdl_ioasic_tests PRIVATE runtime)
    add_test(NAME ioasic_pic2_protocol COMMAND gdl_ioasic_tests)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/pic_protocol/pic_protocol.tsv")
      add_test(NAME ioasic_mame_protocol_replay COMMAND gdl_ioasic_tests "${CMAKE_CURRENT_SOURCE_DIR}/build/reference/pic_protocol/pic_protocol.tsv")
    endif()
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_hardware_ioasic.cpp")
    add_executable(gdl_hardware_ioasic_tests tests/test_hardware_ioasic.cpp ${GDL_HARDWARE_SOURCES})
    target_include_directories(gdl_hardware_ioasic_tests PRIVATE runtime)
    add_test(NAME ioasic_nile_bus_bridge COMMAND gdl_hardware_ioasic_tests)
  endif()
    add_executable(gdl_native_audio_input_tests tests/native_audio_input_tests.cpp ${GDL_HARDWARE_SOURCES})
    target_include_directories(gdl_native_audio_input_tests PRIVATE runtime)
    set_target_properties(gdl_native_audio_input_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_link_libraries(gdl_native_audio_input_tests PRIVATE gdl_voodoo_device)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/extract/vegassio_boot.bin")
      add_test(NAME native_audio_input_service_boundary COMMAND gdl_native_audio_input_tests
        "${CMAKE_CURRENT_SOURCE_DIR}/extract/vegassio_boot.bin")
    else()
      add_test(NAME native_audio_input_service_boundary COMMAND gdl_native_audio_input_tests)
    endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/achievements_tests.cpp")
    add_executable(gdl_achievements_tests tests/achievements_tests.cpp)
    target_link_libraries(gdl_achievements_tests PRIVATE gdl_achievements)
    add_test(NAME achievements COMMAND gdl_achievements_tests)
  endif()
  add_executable(gdl_settings_tests tests/settings_tests.cpp)
  target_link_libraries(gdl_settings_tests PRIVATE gdl_settings)
  add_test(NAME pc_settings COMMAND gdl_settings_tests)
  add_executable(gdl_update_check_tests tests/update_check_tests.cpp runtime/update_check.cpp)
  if(DEFINED GDL_RELEASE_VERSION)
    target_compile_definitions(gdl_update_check_tests PRIVATE "GDL_RELEASE_VERSION=\"${GDL_RELEASE_VERSION}\"")
  endif()
  target_include_directories(gdl_update_check_tests PRIVATE runtime)
  if(WIN32)
    target_link_libraries(gdl_update_check_tests PRIVATE winhttp)
  endif()
  add_test(NAME update_check COMMAND gdl_update_check_tests)
  # HUD centring matrix over the presenter's layout arithmetic (runtime/gpu/hud_layout.h)
  add_executable(gdl_hud_layout_tests tests/hud_layout_tests.cpp)
  target_compile_features(gdl_hud_layout_tests PRIVATE cxx_std_20)
  target_include_directories(gdl_hud_layout_tests PRIVATE runtime/gpu)
  add_test(NAME hud_layout COMMAND gdl_hud_layout_tests)
  add_executable(gdl_scene_material_tests tests/scene_material_tests.cpp runtime/scene_render/scene_material.cpp runtime/scene_render/scene_state.cpp)
  target_compile_features(gdl_scene_material_tests PRIVATE cxx_std_20)
  target_include_directories(gdl_scene_material_tests PRIVATE runtime runtime/scene runtime/scene_render)
  add_test(NAME scene_material COMMAND gdl_scene_material_tests)
  # De-lit albedo estimator (runtime/scene_render/scene_delit.h); also the batch tool of tools/materials/delit_sheet.py
  add_executable(gdl_scene_delit_tests tests/scene_delit_tests.cpp)
  target_compile_features(gdl_scene_delit_tests PRIVATE cxx_std_20)
  target_include_directories(gdl_scene_delit_tests PRIVATE runtime/scene_render)
  add_test(NAME scene_delit COMMAND gdl_scene_delit_tests)
  add_executable(gdl_scene_gore_tests
    tests/scene_gore_tests.cpp
    runtime/scene/scene_capture.cpp
    runtime/scene/scene_geometry.cpp
    runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp)
  target_include_directories(gdl_scene_gore_tests PRIVATE runtime)
  target_compile_features(gdl_scene_gore_tests PRIVATE cxx_std_20)
  add_test(NAME scene_gore COMMAND gdl_scene_gore_tests)
  add_executable(gdl_destruction_tests
    runtime/scene/destruction_tests.cpp
    runtime/scene/scene_capture.cpp
    runtime/scene/scene_geometry.cpp
    runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp)
  target_include_directories(gdl_destruction_tests PRIVATE runtime)
  target_compile_features(gdl_destruction_tests PRIVATE cxx_std_20)
  add_test(NAME destruction COMMAND gdl_destruction_tests)
  add_executable(gdl_mesh_round_tests runtime/scene/mesh_round_tests.cpp runtime/scene/mesh_round.cpp)
  target_include_directories(gdl_mesh_round_tests PRIVATE runtime/scene)
  target_compile_features(gdl_mesh_round_tests PRIVATE cxx_std_20)
  add_test(NAME mesh_round COMMAND gdl_mesh_round_tests)
  add_executable(gdl_scene_interpolation_tests
    tests/scene_interpolation_tests.cpp
    runtime/scene/scene_capture.cpp
    runtime/scene/scene_geometry.cpp
    runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp
    runtime/scene/scene_interp.cpp)
  target_include_directories(gdl_scene_interpolation_tests PRIVATE runtime runtime/scene)
  target_compile_features(gdl_scene_interpolation_tests PRIVATE cxx_std_20)
  add_test(NAME scene_interpolation COMMAND gdl_scene_interpolation_tests)
  add_executable(gdl_scene_resolution_tests tests/scene_resolution_tests.cpp)
  target_include_directories(gdl_scene_resolution_tests PRIVATE runtime runtime/gpu)
  add_test(NAME scene_internal_resolution COMMAND gdl_scene_resolution_tests)
  add_executable(gdl_particle_effects_tests tests/particle_effects_tests.cpp)
  target_include_directories(gdl_particle_effects_tests PRIVATE runtime runtime/scene runtime/scene_render)
  # scene_gore.h (included through the particle headers) uses std::span.
  target_compile_features(gdl_particle_effects_tests PRIVATE cxx_std_20)
  add_test(NAME scene_particle_effects COMMAND gdl_particle_effects_tests)
  if(WIN32)
    add_executable(gdl_particle_shader_tests tests/particle_shader_tests.cpp)
    target_include_directories(gdl_particle_shader_tests PRIVATE runtime runtime/scene runtime/scene_render)
    target_link_libraries(gdl_particle_shader_tests PRIVATE d3dcompiler_47)
    add_test(NAME scene_particle_shader COMMAND gdl_particle_shader_tests)
    # the debris of the filmed explosions lies on the level's real floor (scene/gore_ground.h)
    add_executable(gdl_scene_fx_tests tests/scene_fx_tests.cpp runtime/scene/scene_capture.cpp runtime/scene/scene_geometry.cpp
        runtime/scene/scene_gore.cpp runtime/scene/scene_limbs.cpp)
    target_include_directories(gdl_scene_fx_tests PRIVATE runtime runtime/scene runtime/scene_render)
    target_compile_features(gdl_scene_fx_tests PRIVATE cxx_std_20)
    target_link_libraries(gdl_scene_fx_tests PRIVATE d3d12 dxgi dxguid d3dcompiler_47)
    add_test(NAME scene_fx COMMAND gdl_scene_fx_tests)
  endif()
  add_executable(gdl_settings_transaction_tests tests/settings_transaction_tests.cpp)
  target_link_libraries(gdl_settings_transaction_tests PRIVATE gdl_settings_transaction)
  add_test(NAME pc_settings_transaction COMMAND gdl_settings_transaction_tests)
  set_tests_properties(pc_settings_transaction PROPERTIES TIMEOUT 10)
  add_executable(gdl_host_pause_tests tests/host_pause_tests.cpp)
  target_include_directories(gdl_host_pause_tests PRIVATE runtime)
  target_link_libraries(gdl_host_pause_tests PRIVATE Threads::Threads)
  add_test(NAME pc_menu_guest_pause COMMAND gdl_host_pause_tests)
  set_tests_properties(pc_menu_guest_pause PROPERTIES TIMEOUT 10)
  add_executable(gdl_input_adapter_tests tests/input_adapter_tests.cpp runtime/ioasic.cpp)
  add_executable(gdl_analog_movement_tests tests/analog_movement_tests.cpp)
  target_link_libraries(gdl_analog_movement_tests PRIVATE gdl_analog_movement gdl_input_adapter)
  add_test(NAME smooth_analog_movement COMMAND gdl_analog_movement_tests)
  add_executable(gdl_companion_camera_tests tests/companion_camera_tests.cpp runtime/splitscreen.cpp src/game/camera_track.c)
  target_include_directories(gdl_companion_camera_tests PRIVATE runtime src src/include)
  add_test(NAME companion_camera COMMAND gdl_companion_camera_tests)
  add_executable(gdl_companion_sight_tests tests/companion_sight_tests.cpp runtime/splitscreen.cpp)
  target_include_directories(gdl_companion_sight_tests PRIVATE runtime)
  add_test(NAME companion_sight COMMAND gdl_companion_sight_tests)
  add_test(NAME companion_sight_off COMMAND gdl_companion_sight_tests)
  set_tests_properties(companion_sight_off PROPERTIES ENVIRONMENT "GDL_COMPANION_OFFSCREEN=0")
  foreach(suite join movement squad archetype credit command direction net_orders brain scout teleport formation)
    add_executable(gdl_companion_${suite}_tests tools/companion/${suite}_tests.cpp)
    target_include_directories(gdl_companion_${suite}_tests PRIVATE runtime)
    # These standalone drivers use assert even in Release test runs.
    if(MSVC)
      target_compile_options(gdl_companion_${suite}_tests PRIVATE /UNDEBUG)
    else()
      target_compile_options(gdl_companion_${suite}_tests PRIVATE -UNDEBUG)
    endif()
    add_test(NAME companion_${suite} COMMAND gdl_companion_${suite}_tests)
  endforeach()
  set_target_properties(gdl_companion_brain_tests gdl_companion_teleport_tests PROPERTIES CXX_STANDARD 20)
  if(NOT MSVC)
    foreach(suite route decision resume)
      add_executable(gdl_companion_${suite}_tests tools/companion/${suite}_tests.cpp)
      target_include_directories(gdl_companion_${suite}_tests PRIVATE runtime)
      target_compile_options(gdl_companion_${suite}_tests PRIVATE -UNDEBUG -fno-access-control)
      add_test(NAME companion_${suite} COMMAND gdl_companion_${suite}_tests)
    endforeach()
    set_target_properties(gdl_companion_route_tests PROPERTIES CXX_STANDARD 17)
    set_target_properties(gdl_companion_decision_tests gdl_companion_resume_tests PROPERTIES CXX_STANDARD 20)
  endif()
  add_test(NAME companion_formation_analog COMMAND gdl_companion_formation_tests --analog)
  add_test(NAME companion_monster_formation COMMAND gdl_companion_formation_tests --monsters)
  add_test(NAME companion_monster_formation_analog COMMAND gdl_companion_formation_tests --analog --monsters)
  target_link_libraries(gdl_companion_credit_tests PRIVATE gdl_achievements)
  target_link_libraries(gdl_companion_net_orders_tests PRIVATE gdl_netplay gdl_input_adapter)
  set_tests_properties(companion_credit PROPERTIES ENVIRONMENT "RL_SESSION=")
  add_executable(gdl_boss_pace_tests tests/boss_pace_tests.cpp)
  target_include_directories(gdl_boss_pace_tests PRIVATE runtime)
  set_target_properties(gdl_boss_pace_tests PROPERTIES CXX_STANDARD 20)
  add_test(NAME boss_pace COMMAND gdl_boss_pace_tests)
  add_executable(gdl_enemy_contact_tests tests/enemy_contact_tests.cpp)
  target_include_directories(gdl_enemy_contact_tests PRIVATE runtime)
  set_target_properties(gdl_enemy_contact_tests PROPERTIES CXX_STANDARD 20)
  add_test(NAME enemy_contact COMMAND gdl_enemy_contact_tests)
  # Every hooked guest instruction against the fast blocks of this translation.
  add_executable(gdl_hook_coverage_tests tests/hook_coverage_tests.cpp)
  target_include_directories(gdl_hook_coverage_tests PRIVATE runtime)
  set_target_properties(gdl_hook_coverage_tests PROPERTIES CXX_STANDARD 20)
  add_test(NAME hook_coverage COMMAND gdl_hook_coverage_tests "${GDL_GENERATED_DIR}")
  add_executable(gdl_cheats_tests tests/cheats_tests.cpp)
  target_link_libraries(gdl_cheats_tests PRIVATE gdl_settings)
  set_target_properties(gdl_cheats_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
  add_test(NAME cheats_unlock_characters COMMAND gdl_cheats_tests)
  target_link_libraries(gdl_input_adapter_tests PRIVATE gdl_input_adapter)
  add_test(NAME pc_arcade_input_mapping COMMAND gdl_input_adapter_tests)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/input_bus_wiring_tests.cpp")
    add_executable(gdl_input_bus_wiring_tests tests/input_bus_wiring_tests.cpp runtime/ioasic.cpp runtime/vegas_io.cpp)
    target_link_libraries(gdl_input_bus_wiring_tests PRIVATE gdl_input_adapter)
    add_test(NAME input_bus_wiring COMMAND gdl_input_bus_wiring_tests)
  endif()
  if(TARGET gdl_platform)
    add_executable(gdl_platform_tests tests/platform_test.cpp)
    target_link_libraries(gdl_platform_tests PRIVATE gdl_platform)
    add_test(NAME sdl_backend COMMAND gdl_platform_tests)
    set_tests_properties(sdl_backend PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    add_executable(gdl_pc_menu_platform_tests tests/pc_menu_platform_tests.cpp)
    target_link_libraries(gdl_pc_menu_platform_tests PRIVATE gdl_platform)
    add_test(NAME pc_menu_platform COMMAND gdl_pc_menu_platform_tests)
    add_test(NAME pc_import_files_layout_1080 COMMAND gdl_pc_menu_platform_tests
      --import-layout setup_files 1920 1080)
    add_test(NAME pc_import_files_layout_4x3 COMMAND gdl_pc_menu_platform_tests
      --import-layout setup_files 1024 768)
    set_tests_properties(pc_menu_platform pc_import_files_layout_1080 pc_import_files_layout_4x3 PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy;SDL_RENDER_DRIVER=software"
      TIMEOUT 30)
  endif()
  if(TARGET gdl_pc_menu)
    add_executable(gdl_pc_ui_widget_tests tests/pc_ui_widget_tests.cpp)
    target_link_libraries(gdl_pc_ui_widget_tests PRIVATE gdl_pc_menu)
    add_test(NAME pc_ui_widgets COMMAND gdl_pc_ui_widget_tests)
    # Headless pictures of the menu (no test; docs/pc_settings_menu.md).
    add_executable(gdl_pc_menu_capture EXCLUDE_FROM_ALL tests/pc_menu_capture.cpp runtime/ui/achievements_screen.cpp
                   runtime/ui/hall_of_heroes_screen.cpp runtime/hero_roster.cpp runtime/code_char_art.cpp)
    target_link_libraries(gdl_pc_menu_capture PRIVATE gdl_pc_menu gdl_achievements gdl_save_profile $<$<TARGET_EXISTS:gdl_texture_webp>:gdl_texture_webp>)
    add_executable(gdl_pc_menu_layout_tests tests/pc_menu_layout_tests.cpp)
    target_link_libraries(gdl_pc_menu_layout_tests PRIVATE gdl_pc_menu)
    add_test(NAME pc_menu_layout COMMAND gdl_pc_menu_layout_tests)
    set_tests_properties(pc_menu_layout PROPERTIES TIMEOUT 10)
    # Options extras (agent options_extras): quality detection, profiles, revert tab, colour assist; headless pictures.
    add_executable(gdl_options_extras_tests tests/options_extras_tests.cpp)
    target_link_libraries(gdl_options_extras_tests PRIVATE gdl_pc_menu)
    add_test(NAME pc_options_extras COMMAND gdl_options_extras_tests)
    set_tests_properties(pc_options_extras PROPERTIES TIMEOUT 30)
    add_executable(gdl_options_extras_capture EXCLUDE_FROM_ALL tests/options_extras_capture.cpp)
    target_link_libraries(gdl_options_extras_capture PRIVATE gdl_pc_menu)
    # Option preview thumbnails: plan, cache keys, skip rules, manifest, resume and cancel of the job, capture director.
    add_executable(gdl_option_previews_tests tests/option_previews_tests.cpp)
    target_link_libraries(gdl_option_previews_tests PRIVATE gdl_pc_menu)
    add_test(NAME option_previews COMMAND gdl_option_previews_tests)
    set_tests_properties(option_previews PROPERTIES TIMEOUT 60)
  endif()
  if(TARGET gdl_frame_clock AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/frame_clock_test.cpp")
    add_executable(gdl_frame_clock_tests tests/frame_clock_test.cpp)
    target_link_libraries(gdl_frame_clock_tests PRIVATE gdl_frame_clock)
    add_test(NAME fixed_logic_clock COMMAND gdl_frame_clock_tests)
  endif()
  if(GDL_BUILD_GAME AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_codegen_tests.py")
    set(GDL_CODEGEN_LTO_ARGS)
    if(GDL_ENABLE_THINLTO)
      list(APPEND GDL_CODEGEN_LTO_ARGS --thinlto)
    endif()
    add_test(NAME generated_mips_semantics COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_codegen_tests.py" --root "${CMAKE_CURRENT_SOURCE_DIR}" --recompiler-build "${GDL_RECOMPILER_BUILD_DIR}" --native-build "${CMAKE_CURRENT_BINARY_DIR}" ${GDL_CODEGEN_LTO_ARGS})
    set_tests_properties(generated_mips_semantics PROPERTIES TIMEOUT 900)
  endif()
  if(Python3_EXECUTABLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gdl_disk.py")
    add_test(NAME python_fsys_tools COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gdl_disk.py")
  endif()
  if(TARGET gdl_glide_bridge AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/glide_bridge_tests.cpp")
    add_executable(gdl_glide_bridge_tests tests/glide_bridge_tests.cpp)
    target_link_libraries(gdl_glide_bridge_tests PRIVATE gdl_glide_bridge)
    add_test(NAME voodoo_fifo_decoder COMMAND gdl_glide_bridge_tests)
  endif()
  if(GDL_BUILD_GAME AND TARGET gdl_glide_bridge AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/glide_game_fixture.cpp")
    add_executable(gdl_glide_game_fixture tests/glide_game_fixture.cpp $<TARGET_OBJECTS:gdl_game>)
    target_link_libraries(gdl_glide_game_fixture PRIVATE gdl_runtime gdl_glide_bridge)
    add_test(NAME translated_glide_commands COMMAND gdl_glide_game_fixture
      "${CMAKE_CURRENT_SOURCE_DIR}/extract/gauntdl_game_complete.elf" "${CMAKE_CURRENT_BINARY_DIR}/glide_tests")
    add_test(NAME translated_glide_pixels COMMAND gdl_voodoo_raster_tests --game-packets "${CMAKE_CURRENT_BINARY_DIR}/glide_tests/game_packets.bin")
    set_tests_properties(translated_glide_pixels PROPERTIES DEPENDS translated_glide_commands)
  endif()

  # Explicit host-portability boundary: no generated game, SDL, D3D12,
  # physical device, ROM or disk image is required to build and run these
  # checks. This target is intentionally opt-in and never changes gdl_port.
  set(GDL_PORTABLE_HEADLESS_TARGETS
    gdl_native_save_kernel_tests
    gdl_presentation_effects_tests
    gdl_native_renderer_tests
    gdl_voodoo_parallel_tests
    gdl_input_replay_tests
    gdl_netplay_tests
    gdl_lan_multiplayer_tests
    gdl_output_paths_tests
    gdl_runtime_tests
    gdl_audio_output_tests
    gdl_audio_pacing_tests
    gdl_sound_events_tests
    gdl_sound_engine_tests
    gdl_audio_stems_tests
    gdl_video_output_tests
    gdl_strip_compare_tests
    gdl_voodoo_fifo_tests
    gdl_voodoo_raster_tests
    gdl_voodoo_device_tests
    gdl_settings_tests
    gdl_cheats_tests
    gdl_settings_transaction_tests)
  add_custom_target(gdl_portable_headless_tests)
  foreach(portable_target IN LISTS GDL_PORTABLE_HEADLESS_TARGETS)
    if(TARGET ${portable_target})
      add_dependencies(gdl_portable_headless_tests ${portable_target})
    endif()
  endforeach()
  set_tests_properties(
    native_save_kernel_services
    presentation_image_effects
    native_renderer_contract
    voodoo_parallel_and_anisotropic
    input_replay
    four_player_netplay_protocol
    lan_multiplayer_transport
    runtime_memory_fpu_cp0
    dcs_pcm_capture_and_host_routing
    audio_pacing_and_recovery
    real_frame_handoff_capture
    voodoo_command_legacy_fifos
    voodoo_pixel_raster
    voodoo_clocked_device
    pc_settings
    pc_settings_transaction
    cheats_unlock_characters
    PROPERTIES LABELS portable-headless)
  if(TEST host_output_file_protection)  # tests/output_paths_tests.cpp is optional
    set_tests_properties(host_output_file_protection PROPERTIES LABELS portable-headless)
  endif()
endif()

foreach(target gdl_port gdl_hardware_tests gdl_pci_review_tests gdl_nile_state_tests gdl_hardware_vegas_io_tests gdl_hardware_ioasic_tests gdl_hardware_dcs_tests gdl_hardware_voodoo_tests gdl_hardware_uart_tests)
  if(TARGET ${target})
    target_link_libraries(${target} PRIVATE gdl_voodoo_device)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 20)
  endif()
endforeach()

if(GDL_ENABLE_THINLTO OR GDL_ENABLE_RASTER_THINLTO)
  # Keep the experiments target-local and preserve all existing FP/unwind flags.
  # SDL and UI archives retain their ordinary compilation.
  if(CMAKE_VERSION VERSION_LESS "3.29")
    message(FATAL_ERROR "GDL ThinLTO requires CMake 3.29 or newer to identify the configured linker.")
  endif()
  if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" OR
     NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
     NOT CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "GNU" OR
     NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU" OR
     NOT CMAKE_CXX_COMPILER_LINKER_ID STREQUAL "LLD" OR
     NOT CMAKE_GENERATOR STREQUAL "Ninja")
    message(FATAL_ERROR "GDL ThinLTO requires GNU-driver Clang, LLD and single-config Ninja (use the reviewed toolchain and a separate build directory).")
  endif()
  include(CheckIPOSupported)
  cmake_policy(PUSH)
  if(POLICY CMP0138)
    cmake_policy(SET CMP0138 NEW)
  endif()
  check_ipo_supported(RESULT GDL_IPO_SUPPORTED OUTPUT GDL_IPO_ERROR LANGUAGES C CXX)
  cmake_policy(POP)
  if(NOT GDL_IPO_SUPPORTED)
    message(FATAL_ERROR "Requested GDL ThinLTO is unavailable: ${GDL_IPO_ERROR}")
  endif()
  set(GDL_THINLTO_IPO_TARGETS "")
  set(GDL_THINLTO_ARCHIVES "")
  set(GDL_THINLTO_LINK_TARGETS "")
  if(GDL_ENABLE_THINLTO)
    list(APPEND GDL_THINLTO_IPO_TARGETS
      gdl_game gdl_runtime gdl_port gdl_runtime_tests gdl_glide_game_fixture
      gdl_scene_source gdl_scene_record gdl_presentation_effects gdl_upscale_stage gdl_post_stage)
    list(APPEND GDL_THINLTO_ARCHIVES gdl_runtime gdl_presentation_effects)
    list(APPEND GDL_THINLTO_LINK_TARGETS
      gdl_port gdl_runtime_tests gdl_glide_game_fixture gdl_presentation_effects_tests)
  endif()
  if(GDL_ENABLE_RASTER_THINLTO)
    # The device model, command FIFO and Glide decoder run on the simulation thread for every MMIO write (about a fifth
    # of that thread, 2026-12-08 profile): without bitcode their small accessors stay calls across archive boundaries.
    list(APPEND GDL_THINLTO_IPO_TARGETS gdl_voodoo_raster gdl_voodoo_device gdl_voodoo_fifo gdl_glide_bridge)
    list(APPEND GDL_THINLTO_ARCHIVES gdl_voodoo_raster gdl_voodoo_device gdl_voodoo_fifo gdl_glide_bridge)
    list(APPEND GDL_THINLTO_LINK_TARGETS
      gdl_voodoo_parallel_tests gdl_voodoo_raster_tests
      gdl_voodoo_setup_fixture_replay gdl_voodoo_device_tests gdl_voodoo_fixture_replay
      gdl_port gdl_hardware_tests gdl_pci_review_tests gdl_nile_state_tests
      gdl_hardware_vegas_io_tests gdl_hardware_ioasic_tests gdl_hardware_dcs_tests
      gdl_hardware_voodoo_tests gdl_hardware_uart_tests)
  endif()
  foreach(target IN LISTS GDL_THINLTO_IPO_TARGETS)
    if(TARGET ${target})
      set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
  endforeach()
  # Propagate final-link requirements through every enabled bitcode archive.
  foreach(target IN LISTS GDL_THINLTO_ARCHIVES)
    target_link_options(${target} INTERFACE
      -flto=thin -fuse-ld=lld
      "LINKER:--thinlto-jobs=4"
      "LINKER:--thinlto-cache-dir=${CMAKE_CURRENT_BINARY_DIR}/thinlto-cache")
  endforeach()
  set_property(GLOBAL APPEND PROPERTY JOB_POOLS gdl_thinlto_link=1)
  list(REMOVE_DUPLICATES GDL_THINLTO_LINK_TARGETS)
  foreach(target IN LISTS GDL_THINLTO_LINK_TARGETS)
    if(TARGET ${target})
      set_property(TARGET ${target} PROPERTY JOB_POOL_LINK gdl_thinlto_link)
    endif()
  endforeach()
  message(STATUS "GDL ThinLTO CPU/game/board=${GDL_ENABLE_THINLTO}, raster=${GDL_ENABLE_RASTER_THINLTO}; one link at a time, four LLD backends; cache=${CMAKE_CURRENT_BINARY_DIR}/thinlto-cache")
endif()

# M0 decompilation pilot (docs/decomp_link.md): an extra executable gdl_port_decomp
# that can run verified C from src/ in place of recompiled functions. OFF: nothing changes.
option(GDL_DECOMP_LINK "Also build gdl_port_decomp (decomp link pilot, lockstep tool)" OFF)
if(GDL_DECOMP_LINK AND GDL_BUILD_GAME)
  include(runtime/decomp_link/decomp_link.cmake)
endif()
