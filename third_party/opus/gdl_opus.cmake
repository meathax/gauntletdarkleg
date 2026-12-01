# libopus 1.4 (third_party/PINS.md) as a portable static library for the HD sound pack (version 3 clips are Opus,
# runtime/sound_engine.cpp). Sources come from the release's own lists (celt_sources.mk, silk_sources.mk,
# opus_sources.mk); only the generic C and float paths are built: no SIMD, no assembly, no run-time CPU detection,
# so every platform and both slices of a universal macOS build compile the same files.
set(GDL_OPUS_DIR "${CMAKE_CURRENT_LIST_DIR}")
function(gdl_opus_list mk var out)
  file(READ "${GDL_OPUS_DIR}/${mk}" text)
  string(REGEX MATCH "${var} =[^\n]*\n(([^\n]*\\\\\n)*[^\n]*)" block "${text}")
  string(REGEX MATCHALL "[a-z_/]+[a-zA-Z0-9_]*\\.c" files "${block}")
  list(TRANSFORM files PREPEND "${GDL_OPUS_DIR}/")
  set(${out} ${files} PARENT_SCOPE)
endfunction()
gdl_opus_list(celt_sources.mk CELT_SOURCES celt)
gdl_opus_list(silk_sources.mk SILK_SOURCES silk)
gdl_opus_list(silk_sources.mk SILK_SOURCES_FLOAT silk_float)
gdl_opus_list(opus_sources.mk OPUS_SOURCES opus)
gdl_opus_list(opus_sources.mk OPUS_SOURCES_FLOAT opus_float)
add_library(gdl_opus STATIC ${celt} ${silk} ${silk_float} ${opus} ${opus_float})
target_include_directories(gdl_opus PUBLIC "${GDL_OPUS_DIR}/include"
  PRIVATE "${GDL_OPUS_DIR}" "${GDL_OPUS_DIR}/celt" "${GDL_OPUS_DIR}/silk" "${GDL_OPUS_DIR}/silk/float")
target_compile_definitions(gdl_opus PRIVATE OPUS_BUILD USE_ALLOCA HAVE_LRINTF HAVE_LRINT PACKAGE_VERSION="1.4")
if(MSVC)
  target_compile_options(gdl_opus PRIVATE /w)
else()
  target_compile_options(gdl_opus PRIVATE -w)
endif()
