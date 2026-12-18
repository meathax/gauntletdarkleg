# Writes OUT (a header) with GDL_NET_SOURCE_ID, the source part of the network build ID that rooms and lobbies
# compare (runtime/multiplayer_service.h network_build_id). Runs at every build, so it never goes stale:
#   cmake -DSOURCE=<repo> -DGENERATED=<recompiled game dir> -DCOMPILER="<id> <version>" -DOUT=<header> -P net_source_id.cmake
# A clean git checkout gives "<commit>-<generated code hash>-<compiler>": two PCs that built the same commit from the
# same generated game code with the same compiler can play together. Uncommitted changes, or no git, give an empty
# header: the game then keeps its compile date and time (only the very same executable matches).
set(id "")
find_program(GIT git)
if(GIT)
  execute_process(COMMAND "${GIT}" rev-parse HEAD WORKING_DIRECTORY "${SOURCE}"
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE failed)
  execute_process(COMMAND "${GIT}" status --porcelain --untracked-files=no -- runtime src recomp/config CMakeLists.txt
    WORKING_DIRECTORY "${SOURCE}" OUTPUT_VARIABLE dirty ERROR_QUIET RESULT_VARIABLE dirty_failed)
  if(NOT failed AND NOT dirty_failed AND dirty STREQUAL "" AND commit MATCHES "^[0-9a-f]+$")
    file(GLOB chunks "${GENERATED}/funcs*.c" "${GENERATED}/funcs.h")
    list(SORT chunks)
    set(sums "")
    foreach(chunk IN LISTS chunks)
      file(SHA256 "${chunk}" sum)
      get_filename_component(name "${chunk}" NAME)
      string(APPEND sums "${name}:${sum};")
    endforeach()
    if(sums)
      string(SHA256 generated "${sums}")
      string(SUBSTRING "${generated}" 0 16 generated)
      string(SUBSTRING "${commit}" 0 16 commit)
      string(REGEX REPLACE "[^A-Za-z0-9.]" "" compiler "${COMPILER}")
      set(id "${commit}-${generated}-${compiler}")
    endif()
  endif()
endif()
if(id)
  set(text "#pragma once\n#define GDL_NET_SOURCE_ID \"${id}\"\n")
else()
  set(text "#pragma once\n")
endif()
if(EXISTS "${OUT}")
  file(READ "${OUT}" old)
else()
  set(old "")
endif()
if(NOT old STREQUAL text)
  file(WRITE "${OUT}" "${text}")
endif()
