# Writes BuildInfo.h: the version and the git commit the build was made from, and whether the plugin's
# files had changes not committed yet. Run at every build (cmake -P), so the stamp is never stale; the
# header is only replaced when its text changes, so an unchanged commit rebuilds nothing.
#   cmake -DOUT=<header> -DREPO=<repo root> -DVERSION=<x.y.z> -P BuildInfo.cmake
execute_process(COMMAND git -C "${REPO}" rev-parse --short HEAD
                OUTPUT_VARIABLE COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE GIT_FAILED)
if(GIT_FAILED OR NOT COMMIT)
    set(COMMIT "unknown")
endif()
execute_process(COMMAND git -C "${REPO}" status --porcelain -- plugin/Source plugin/CMakeLists.txt plugin/Resources plugin/cmake
                OUTPUT_VARIABLE CHANGES OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(CHANGES)
    set(LOCAL 1)
else()
    set(LOCAL 0)
endif()
file(WRITE "${OUT}.tmp" "// Written by plugin/cmake/BuildInfo.cmake at build time. Do not edit.\n#pragma once\n#define SECTOR9_VERSION \"${VERSION}\"\n#define SECTOR9_COMMIT \"${COMMIT}\"\n#define SECTOR9_LOCAL_CHANGES ${LOCAL}\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OUT}.tmp" "${OUT}")
file(REMOVE "${OUT}.tmp")
