# The third-party libraries unitron uses (zlib, libpng, and nlohmann/json for unitron lsp), declared with `FetchContent`.
# Pinned release tarballs (version and SHA256), static builds, no tests or tools.
# https://cmake.org/cmake/help/latest/guide/using-dependencies/index.html#downloading-and-building-from-source-with-fetchcontent
#
# The pinned sources are always built by default (OVERRIDE_FIND_PACKAGE also makes
# libpng's own find_package(ZLIB) use them), so the binary does not depend on shared libz/libpng.
# Configure with -DUNITRON_SYSTEM_DEPS=ON to use installed copies when found (FIND_PACKAGE_ARGS).
option(UNITRON_SYSTEM_DEPS "Use installed zlib and libpng when found instead of building them" OFF)
if(UNITRON_SYSTEM_DEPS)
  set(PNG_FIND FIND_PACKAGE_ARGS 1.5.4)
  # libpng documents requiring "zlib 1.0.4 or later (1.2.13 or later recommended for performance and security reasons)".
  set(ZLIB_FIND FIND_PACKAGE_ARGS 1.0.4)
else()
  set(PNG_FIND OVERRIDE_FIND_PACKAGE)
  set(ZLIB_FIND OVERRIDE_FIND_PACKAGE)
endif()

FetchContent_Declare(PNG
                     URL https://downloads.sourceforge.net/project/libpng/libpng16/1.6.59/libpng-1.6.59.tar.xz
                     URL_HASH SHA256=d80dd2a38a37f803cb9b6ac7b14bd6e74ddc3b654780a8380bdf93523fdb4389
                     EXCLUDE_FROM_ALL
                     ${PNG_FIND})

set(PNG_TESTS OFF CACHE INTERNAL "") # We do not need libpng's tests or tools
set(PNG_TOOLS OFF CACHE INTERNAL "") # (and they can even cause compile errors!)
set(PNG_SHARED OFF CACHE INTERNAL "")
set(PNG_STATIC ON CACHE INTERNAL "")

FetchContent_Declare(ZLIB
                     # GitHub first: zlib.net does not serve the tarball to CI runners
                     URL https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.xz
                         https://www.zlib.net/zlib-1.4.tar.xz
                     URL_HASH SHA256=4f11c512053d7bab8d9e9b89bde3575add3e4c50a383b42ef6cb837035fc5a7c
                     EXCLUDE_FROM_ALL
                     ${ZLIB_FIND})

set(ZLIB_BUILD_SHARED OFF CACHE INTERNAL "")
set(ZLIB_BUILD_STATIC ON CACHE INTERNAL "")

# nlohmann/json (header-only, MIT): JSON-RPC for unitron lsp.
FetchContent_Declare(json
                     URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
                     URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
                     EXCLUDE_FROM_ALL)

# NgpCraft (MIT, by tixul): the NGPC emulator core behind `unitron play` (docs/play.md).
# Only its C++ core (cpp/) is built, statically, plus its high-level BIOS image
# (hle_bios/bios_hle.bin), which unitron embeds. Pinned commit, with three local patches:
# cmake/patches/ngpcraft-rld-rrd.patch (the RLD/RRD instructions, until it is upstream),
# cmake/patches/ngpcraft-record-regs.patch (registers before/after in each record, for the trace) and
# cmake/patches/ngpcraft-dac-log.patch (the main CPU's DAC writes in the APU write log, kind 2).
# The patch step first restores the pinned files, so it can run again on a tree patched before.
FetchContent_Declare(ngpcraft
                     GIT_REPOSITORY https://github.com/Tixul/Ngpcraft_emulator.git
                     GIT_TAG 93b1fd6
                     GIT_SHALLOW FALSE
                     PATCH_COMMAND git checkout -- .
                     COMMAND git apply --whitespace=nowarn ${CMAKE_CURRENT_LIST_DIR}/patches/ngpcraft-rld-rrd.patch ${CMAKE_CURRENT_LIST_DIR}/patches/ngpcraft-record-regs.patch ${CMAKE_CURRENT_LIST_DIR}/patches/ngpcraft-dac-log.patch
                     UPDATE_DISCONNECTED TRUE
                     SOURCE_SUBDIR do-not-add   # we build its sources ourselves (CMakeLists.txt)
                     EXCLUDE_FROM_ALL)
