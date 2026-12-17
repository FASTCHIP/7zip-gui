# Private Windows x64 engine copied from the locally built 7-Zip 26.06 tree.
# No system 7-Zip is used.
set(SEZ7_ENGINE_DIR "" CACHE PATH "Directory with the private Windows x64 7zz.exe, 7z.dll and 7z.lib")
if(NOT SEZ7_ENGINE_DIR OR NOT EXISTS "${SEZ7_ENGINE_DIR}/7zz.exe" OR
   NOT EXISTS "${SEZ7_ENGINE_DIR}/7z.dll" OR NOT EXISTS "${SEZ7_ENGINE_DIR}/7z.lib")
    message(FATAL_ERROR "Missing private Windows engine. Set SEZ7_ENGINE_DIR to the built x64 bin directory")
endif()
set(SEZ7_7ZIP_SRC_DIR "${SEZ7_ENGINE_DIR}/../source" CACHE PATH "Source tree of 7-Zip 26.06 used for the worker headers")
if(NOT EXISTS "${SEZ7_7ZIP_SRC_DIR}/CPP/7zip/Archive/IArchive.h")
    message(FATAL_ERROR "Missing 7-Zip headers: ${SEZ7_7ZIP_SRC_DIR}")
endif()

# Build the pinned zstd 1.6.0 static library from third_party.
set(zstd_archive "${CMAKE_SOURCE_DIR}/third_party/zstd-1.6.0.tar.gz")
file(SHA256 "${zstd_archive}" zstd_hash)
if(NOT zstd_hash STREQUAL "2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8")
    message(FATAL_ERROR "Digest mismatch: zstd-1.6.0.tar.gz")
endif()
set(zstd_root "${CMAKE_BINARY_DIR}/vendor/zstd")
file(MAKE_DIRECTORY "${zstd_root}")
if(NOT EXISTS "${zstd_root}/zstd-1.6.0/lib/zstd.h")
    execute_process(COMMAND ${CMAKE_COMMAND} -E tar xf "${zstd_archive}"
                    WORKING_DIRECTORY "${zstd_root}" RESULT_VARIABLE zstd_rc)
    if(zstd_rc)
        message(FATAL_ERROR "Could not unpack zstd")
    endif()
endif()
set(zstd_dir "${zstd_root}/zstd-1.6.0")
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_COMPRESSION ON CACHE BOOL "" FORCE)
set(ZSTD_BUILD_DECOMPRESSION ON CACHE BOOL "" FORCE)
set(ZSTD_BUILD_DICTBUILDER ON CACHE BOOL "" FORCE)
add_subdirectory("${zstd_dir}/build/cmake" "${CMAKE_BINARY_DIR}/zstd-build" EXCLUDE_FROM_ALL)

add_executable(worker src/native.cpp)
target_include_directories(worker PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${SEZ7_7ZIP_SRC_DIR}/CPP"
    "${zstd_dir}/lib")
target_compile_definitions(worker PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(worker PRIVATE /utf-8)
if(SEZ7_WINDOWS_TEST_HOOKS)
    target_compile_definitions(worker PRIVATE SEZ7_TEST_HOOKS)
endif()
target_link_libraries(worker PRIVATE Qt5::Gui Qt5::Core "${SEZ7_ENGINE_DIR}/7z.lib" libzstd_static)
add_dependencies(7zip-gui worker)

add_custom_command(TARGET 7zip-gui POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SEZ7_ENGINE_DIR}/7zz.exe" "$<TARGET_FILE_DIR:7zip-gui>/7zz.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SEZ7_ENGINE_DIR}/7z.dll" "$<TARGET_FILE_DIR:7zip-gui>/7z.dll"
    VERBATIM)

install(TARGETS worker RUNTIME DESTINATION bin)
install(PROGRAMS "${SEZ7_ENGINE_DIR}/7zz.exe" DESTINATION bin)
install(FILES "${SEZ7_ENGINE_DIR}/7z.dll" DESTINATION bin)
install(FILES
    "${SEZ7_7ZIP_SRC_DIR}/DOC/License.txt"
    "${SEZ7_7ZIP_SRC_DIR}/DOC/copying.txt"
    "${SEZ7_7ZIP_SRC_DIR}/DOC/unRarLicense.txt"
    DESTINATION share/7zip-gui/licenses/7zip)
install(FILES "${zstd_dir}/LICENSE" "${zstd_dir}/COPYING"
        DESTINATION share/7zip-gui/licenses/zstd)

# The external filters of the worker (brotli, lz4, lzip) are built from the same
# pinned archives as on Linux and staged next to worker.exe and 7zip-gui.exe.
include(packaging/windows/codecs_win.cmake)
