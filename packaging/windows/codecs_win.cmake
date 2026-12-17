# Stand-alone CLI codecs for the Windows x64 port: lz4, brotli, lzip.
#
# worker.exe never links these libraries. It runs them as child processes and
# pipes a tar stream through stdin/stdout (src/native.cpp, filterTar/filter):
#   program -c -<level>    compress
#   program -d -c          decompress
# so the programs must live next to worker.exe. The same three pinned archives
# are used by the Linux build (packaging/engine.cmake), with the same digest.
#
# lz4 and brotli ship CMake support and are built with the MSVC toolchain of the
# main project. lzip is a POSIX-only C++ program (unistd.h, utime.h) and is
# compiled statically with MinGW g++ in a separate process; its C++ ABI is
# irrelevant because it never shares objects with the worker.
include_guard(GLOBAL)

set(SEZ7_CODECS_DIR "${CMAKE_BINARY_DIR}/vendor/codecs")
set(SEZ7_CODECS_BIN_DIR "${SEZ7_CODECS_DIR}/bin")

function(sez7_unpack_codec name digest sub)
    set(archive "${CMAKE_SOURCE_DIR}/third_party/${name}")
    if(NOT EXISTS "${archive}")
        message(FATAL_ERROR "Missing pinned codec archive: ${archive}")
    endif()
    file(SHA256 "${archive}" hash)
    if(NOT hash STREQUAL digest)
        message(FATAL_ERROR "Digest mismatch: ${name}")
    endif()
    set(root "${SEZ7_CODECS_DIR}/${sub}")
    file(MAKE_DIRECTORY "${root}")
    if(NOT EXISTS "${root}/.${hash}")
        execute_process(COMMAND ${CMAKE_COMMAND} -E tar xf "${archive}"
                        WORKING_DIRECTORY "${root}" RESULT_VARIABLE rc)
        if(rc)
            message(FATAL_ERROR "Could not unpack ${name}")
        endif()
        file(TOUCH "${root}/.${hash}")
    endif()
endfunction()

sez7_unpack_codec(lz4.tar.gz 537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b lz4)
sez7_unpack_codec(brotli.tar.gz 816c96e8e8f193b40151dad7e8ff37b1221d019dbcb9c35cd3fadbfe6477dfec brotli)
sez7_unpack_codec(lzip.tar.gz 09418a6d8fb83f5113f5bd856e09703df5d37bae0308c668d0f346e3d3f0a56f lzip)

# --- lz4 1.10.0: static library plus the CLI (target lz4cli -> lz4.exe) ------
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared libraries" FORCE)
set(BUILD_STATIC_LIBS ON CACHE BOOL "Build static libraries" FORCE)
set(LZ4_BUILD_CLI ON CACHE BOOL "Build lz4 program" FORCE)
set(LZ4_BUILD_LEGACY_LZ4C OFF CACHE BOOL "Build legacy lz4c" FORCE)
add_subdirectory("${SEZ7_CODECS_DIR}/lz4/lz4-1.10.0/build/cmake"
                 "${CMAKE_BINARY_DIR}/codecs-build/lz4" EXCLUDE_FROM_ALL)
if(NOT TARGET lz4cli)
    message(FATAL_ERROR "lz4 CLI target was not created")
endif()

# --- brotli 1.2.0: static libraries plus the CLI (target brotli) -------------
set(BROTLI_BUILD_TOOLS ON CACHE BOOL "Build the brotli CLI" FORCE)
set(BROTLI_DISABLE_TESTS ON CACHE BOOL "Skip brotli tests" FORCE)
add_subdirectory("${SEZ7_CODECS_DIR}/brotli/brotli-1.2.0"
                 "${CMAKE_BINARY_DIR}/codecs-build/brotli" EXCLUDE_FROM_ALL)
if(NOT TARGET brotli)
    message(FATAL_ERROR "brotli CLI target was not created")
endif()

# --- lzip 1.25: one static MinGW g++ invocation --------------------------------
set(SEZ7_MINGW_GXX "" CACHE FILEPATH "MinGW g++ used to build the lzip CLI")
if(NOT SEZ7_MINGW_GXX)
    # find_program() will not touch a cache entry that already exists, so the
    # search result is stored under a scratch name first.
    find_program(sez7_mingw_gxx_found NAMES g++ g++.exe
        HINTS "$ENV{MINGW_PREFIX}/bin" "$ENV{MSYS2_ROOT}/mingw64/bin"
              "C:/msys64/mingw64/bin" "C:/msys64/ucrt64/bin" "C:/mingw64/bin")
    if(sez7_mingw_gxx_found)
        set(SEZ7_MINGW_GXX "${sez7_mingw_gxx_found}" CACHE FILEPATH
            "MinGW g++ used to build the lzip CLI" FORCE)
    endif()
endif()
if(NOT SEZ7_MINGW_GXX OR NOT EXISTS "${SEZ7_MINGW_GXX}")
    message(FATAL_ERROR "lzip needs a MinGW g++ (POSIX-only sources). "
                        "Set -DSEZ7_MINGW_GXX=<path>/g++.exe")
endif()
get_filename_component(sez7_mingw_bin "${SEZ7_MINGW_GXX}" DIRECTORY)
message(STATUS "lzip will be built with ${SEZ7_MINGW_GXX}")

set(lzip_src "${SEZ7_CODECS_DIR}/lzip/lzip-1.25")
set(lzip_exe "${SEZ7_CODECS_BIN_DIR}/lzip.exe")
set(lzip_tmp "${SEZ7_CODECS_DIR}/tmp")
# The Makefile passes the version through CPPFLAGS; a generated header keeps the
# quoting intact no matter how the build tool splits the command line.
set(lzip_version_header "${SEZ7_CODECS_DIR}/lzip-version.h")
# Rewrite only on a real change, so a re-configure does not force a recompile.
set(lzip_version_text "#define PROGVERSION \"1.25\"\n")
if(EXISTS "${lzip_version_header}")
    file(READ "${lzip_version_header}" lzip_version_current)
else()
    set(lzip_version_current "")
endif()
if(NOT lzip_version_current STREQUAL lzip_version_text)
    file(WRITE "${lzip_version_header}" "${lzip_version_text}")
endif()
set(lzip_sources arg_parser.cc lzip_index.cc list.cc encoder_base.cc encoder.cc
                 fast_encoder.cc decoder.cc main.cc)
list(TRANSFORM lzip_sources PREPEND "${lzip_src}/")

add_custom_command(OUTPUT "${lzip_exe}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${SEZ7_CODECS_BIN_DIR}" "${lzip_tmp}"
    # The MinGW front end loads its own DLLs (libisl, libmpc, libzstd, ...) from
    # its bin directory, and needs a real Windows temp directory.
    COMMAND ${CMAKE_COMMAND} -E env
            "PATH=${sez7_mingw_bin};$ENV{PATH}"
            "TMP=${lzip_tmp}" "TEMP=${lzip_tmp}" "TMPDIR=${lzip_tmp}"
            "${SEZ7_MINGW_GXX}" -O2 -DNDEBUG -std=c++11
            -include "${lzip_version_header}" -static -s
            -o "${lzip_exe}" ${lzip_sources}
    WORKING_DIRECTORY "${lzip_src}"
    DEPENDS ${lzip_sources} "${lzip_version_header}"
    COMMENT "Building lzip.exe with MinGW g++ (static)"
    VERBATIM)
add_custom_target(sez7_lzip DEPENDS "${lzip_exe}")

# --- staging target -----------------------------------------------------------
# `codecs` builds all three programs and copies them next to worker.exe and
# 7zip-gui.exe. It is part of ALL and worker depends on it, so a plain build of
# either target leaves a complete, runnable directory. The destination is the
# generator's runtime directory; $<TARGET_FILE_DIR:worker> cannot be used here
# because it would create a dependency cycle (worker already depends on codecs).
if(CMAKE_CONFIGURATION_TYPES)
    set(sez7_codecs_stage "${CMAKE_BINARY_DIR}/$<CONFIG>")
else()
    set(sez7_codecs_stage "${CMAKE_BINARY_DIR}")
endif()
add_custom_target(codecs
    COMMAND ${CMAKE_COMMAND} -E make_directory "${sez7_codecs_stage}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:lz4cli>"
            "${sez7_codecs_stage}/lz4.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:brotli>"
            "${sez7_codecs_stage}/brotli.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${lzip_exe}"
            "${sez7_codecs_stage}/lzip.exe"
    DEPENDS lz4cli brotli sez7_lzip
    COMMENT "Staging lz4.exe, brotli.exe and lzip.exe next to worker.exe"
    VERBATIM)
add_dependencies(worker codecs)

install(TARGETS lz4cli brotli RUNTIME DESTINATION bin)
install(PROGRAMS "${lzip_exe}" DESTINATION bin)
install(FILES "${SEZ7_CODECS_DIR}/lz4/lz4-1.10.0/programs/COPYING"
              "${SEZ7_CODECS_DIR}/lz4/lz4-1.10.0/lib/LICENSE"
        DESTINATION share/7zip-gui/licenses/lz4)
install(FILES "${SEZ7_CODECS_DIR}/brotli/brotli-1.2.0/LICENSE"
        DESTINATION share/7zip-gui/licenses/brotli)
install(FILES "${SEZ7_CODECS_DIR}/lzip/lzip-1.25/COPYING"
        DESTINATION share/7zip-gui/licenses/lzip)