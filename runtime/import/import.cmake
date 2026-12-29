# First-run import of the player's game files (docs/pc_front_end.md, "First-run import").
# Included after the independently buildable PC front-end targets are defined.
# libchdr (BSD-3-Clause, third_party/libchdr, pinned in third_party/PINS.md) is compiled as its own
# single-file unity build: LZMA, zlib (miniz), Huffman, FLAC (dr_flac) and zstd codecs, block CRC checks on.
set(GDL_LIBCHDR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libchdr")
if(EXISTS "${GDL_LIBCHDR_DIR}/unity.c")
  # unity.c leaves out the A/V Huffman codec that the codec table still names.
  add_library(gdl_chdr STATIC "${GDL_LIBCHDR_DIR}/unity.c" "${GDL_LIBCHDR_DIR}/src/libchdr_codec_avhuff.c")
  target_include_directories(gdl_chdr PRIVATE "${GDL_LIBCHDR_DIR}/deps/lzma-26.02/include" "${GDL_LIBCHDR_DIR}/deps/zstd-1.5.7" "${GDL_LIBCHDR_DIR}/deps/miniz-3.1.2")
  target_include_directories(gdl_chdr INTERFACE "${GDL_LIBCHDR_DIR}/include")
  target_compile_definitions(gdl_chdr PRIVATE WANT_RAW_DATA_SECTOR=1 WANT_SUBCODE=1 VERIFY_BLOCK_CRC=1 LOWRAM_TARGET=0 _CRT_SECURE_NO_WARNINGS)
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(gdl_chdr PRIVATE -O2 -w)
  endif()
  # HD movies pack reader (docs/HD_MOVIES.md): libwebp (BSD-3-Clause, third_party/libwebp, pinned in
  # third_party/PINS.md) decodes the per-movie packs of the optional hd_movies folder.
  set(GDL_LIBWEBP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libwebp")
  foreach(opt ANIM_UTILS CWEBP DWEBP GIF2WEBP IMG2WEBP VWEBP WEBPINFO LIBWEBPMUX WEBPMUX EXTRAS WEBP_JS FUZZTEST)
    set(WEBP_BUILD_${opt} OFF CACHE BOOL "" FORCE)
  endforeach()
  # One build for several Mac processors: libwebp finds no SIMD that suits them all and would then pass -mno-sse2, which
  # Apple's headers refuse on x86_64. These answers to its checks leave those flags out; it uses its plain C code.
  list(LENGTH CMAKE_OSX_ARCHITECTURES GDL_MAC_ARCHITECTURES)
  if(APPLE AND GDL_MAC_ARCHITECTURES GREATER 1)
    foreach(flag -mno-avx2 -mno-sse4.1 -mno-sse2)
      set("FLAG_${flag}" OFF CACHE INTERNAL "")
    endforeach()
  endif()
  add_subdirectory("${GDL_LIBWEBP_DIR}" "${CMAKE_BINARY_DIR}/libwebp" EXCLUDE_FROM_ALL)
  add_library(gdl_import STATIC runtime/import/game_data.cpp runtime/import/chd_image.cpp runtime/import/hashes.cpp
    runtime/import/movie_pack.cpp)
  target_include_directories(gdl_import PUBLIC runtime runtime/import "${GDL_LIBWEBP_DIR}/src")
  target_link_libraries(gdl_import PRIVATE gdl_chdr PUBLIC webp)
  # AV1 HD movie packs (docs/HD_MOVIES.md): dav1d 1.5.1 (BSD-2-Clause, third_party/dav1d, PINS.md), a static library
  # built by tools/hd_movies/build_dav1d.py per platform. Without it the AV1 packs are refused and the arcade frames show.
  if(WIN32)
    set(GDL_DAV1D_LIB "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dav1d/lib/windows-x64/libdav1d.a")
  elseif(APPLE)
    # The Linux ELF archive must not be linked into a Mach-O build (undefined dav1d_* symbols at link time).
    set(GDL_DAV1D_LIB "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dav1d/lib/macos-universal/libdav1d.a")
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    # The x86-64 archive must not be linked into an arm64 build; without this archive the packs are refused (below).
    set(GDL_DAV1D_LIB "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dav1d/lib/linux-arm64/libdav1d.a")
  else()
    set(GDL_DAV1D_LIB "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dav1d/lib/linux-x64/libdav1d.a")
  endif()
  if(EXISTS "${GDL_DAV1D_LIB}")
    target_include_directories(gdl_import PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dav1d/include")
    target_compile_definitions(gdl_import PRIVATE GDL_HAVE_DAV1D=1)
    target_link_libraries(gdl_import PUBLIC "${GDL_DAV1D_LIB}")
  else()
    message(STATUS "third_party/dav1d library not found: AV1 HD movie packs are not decoded (tools/hd_movies/build_dav1d.py)")
  endif()
  target_compile_definitions(gdl_import PUBLIC GDL_HAVE_IMPORT=1)
  if(WIN32)
    target_compile_definitions(gdl_import PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  endif()
  # HD world / HUD texture packs may name .webp images (runtime/import/texture_cache.h, tools/textures/webp_pack.py).
  # Every target compiling a texture_cache.h user links gdl_texture_webp; without it .webp entries are skipped.
  include("${CMAKE_CURRENT_LIST_DIR}/texture_webp.cmake")
  foreach(t gdl_scene_source gdl_pc_menu gdl_platform gdl_port)
    if(TARGET ${t})
      target_link_libraries(${t} PRIVATE gdl_texture_webp)
    endif()
  endforeach()
  if(TARGET gdl_port)
    target_link_libraries(gdl_port PRIVATE gdl_import)
  endif()
  if(TARGET gdl_platform)
    # The first-run import and players screens (runtime/ui), drawn by the platform layer.
    target_sources(gdl_platform PRIVATE runtime/ui/import_screen.cpp runtime/ui/players_screen.cpp runtime/movie_playback.cpp)
    target_link_libraries(gdl_platform PUBLIC gdl_import)
  endif()
else()
  message(STATUS "third_party/libchdr not found: the first-run import is not built (see third_party/PINS.md)")
endif()
