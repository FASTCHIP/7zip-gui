# Offline builds. Pin both upstream source archives and use a private build tree.
function(unpack name digest sub)
  set(path "${CMAKE_SOURCE_DIR}/third_party/${name}")
  file(SHA256 "${path}" hash)
  if(NOT hash STREQUAL digest)
    message(FATAL_ERROR "Digest mismatch: ${name}")
  endif()
  file(MAKE_DIRECTORY "${deps}/${sub}")
  if(NOT EXISTS "${deps}/${sub}/.${hash}")
    execute_process(COMMAND ${CMAKE_COMMAND} -E tar xf "${path}" WORKING_DIRECTORY "${deps}/${sub}" RESULT_VARIABLE rc)
    if(rc)
      message(FATAL_ERROR "Could not unpack ${name}")
    endif()
    file(TOUCH "${deps}/${sub}/.${hash}")
  endif()
endfunction()
set(deps "${CMAKE_BINARY_DIR}/vendor")
unpack(7z2606-src.tar.xz a4e374c8f864f51df48c2cfd0e1413ec3b2ea030deae852d6a655402ebb61ac4 engine)
unpack(zstd-1.6.0.tar.gz 2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8 compression)
set(bundles ${deps}/engine/CPP/7zip/Bundles)
set(zstd ${deps}/compression/zstd-1.6.0)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/7zz ${CMAKE_BINARY_DIR}/7z.so ${zstd}/lib/libzstd.a
  COMMAND make -C ${bundles}/Alone2 -f makefile.gcc -j4
  COMMAND make -C ${bundles}/Format7zF -f makefile.gcc -j4
  COMMAND make -C ${zstd}/lib -j4 libzstd.a
  COMMAND ${CMAKE_COMMAND} -E copy ${bundles}/Alone2/_o/7zz ${CMAKE_BINARY_DIR}/7zz
  COMMAND ${CMAKE_COMMAND} -E copy ${bundles}/Format7zF/_o/7z.so ${CMAKE_BINARY_DIR}/7z.so
  VERBATIM)
add_custom_target(engine DEPENDS ${CMAKE_BINARY_DIR}/7zz ${CMAKE_BINARY_DIR}/7z.so ${zstd}/lib/libzstd.a)
# Standard console extractors, without installer actions or custom modules.
set(win_sfx "${CMAKE_SOURCE_DIR}/third_party/7zCon-26.06-x86.sfx")
file(SHA256 "${win_sfx}" win_sfx_digest)
if(NOT win_sfx_digest STREQUAL "0aee2fc9478ca520068fc758d6b21854fd9993034a045364a8991e068080706c")
    message(FATAL_ERROR "Unexpected Windows 7-Zip console SFX")
endif()
configure_file("${win_sfx}" "${CMAKE_BINARY_DIR}/7zCon-windows.sfx" COPYONLY)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/7zCon-linux.sfx
  COMMAND make -C ${bundles}/SFXCon -f makefile.gcc -j3
  COMMAND ${CMAKE_COMMAND} -E copy ${bundles}/SFXCon/_o/7zCon ${CMAKE_BINARY_DIR}/7zCon-linux.sfx
  DEPENDS ${CMAKE_SOURCE_DIR}/third_party/7z2606-src.tar.xz VERBATIM)
add_custom_target(console_sfx DEPENDS ${CMAKE_BINARY_DIR}/7zCon-linux.sfx)
add_dependencies(console_sfx engine)
# Graphical self-extractor front-end: plain Xlib, no toolkit, built from src/sfxgui.
set(sfxgui_dir "${bundles}/SFXGui")
file(GLOB sfxgui_sources CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/sfxgui/*)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/7zGui-linux.sfx
  COMMAND ${CMAKE_COMMAND} -E make_directory ${sfxgui_dir}
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/src/sfxgui ${sfxgui_dir}
  COMMAND make -C ${sfxgui_dir} -f makefile.gcc -j3
  COMMAND ${CMAKE_COMMAND} -E copy ${sfxgui_dir}/_o/7zGui ${CMAKE_BINARY_DIR}/7zGui-linux.sfx
  DEPENDS ${CMAKE_SOURCE_DIR}/third_party/7z2606-src.tar.xz ${sfxgui_sources} VERBATIM)
add_custom_target(gui_sfx DEPENDS ${CMAKE_BINARY_DIR}/7zGui-linux.sfx)
add_dependencies(gui_sfx engine)
install(FILES ${CMAKE_BINARY_DIR}/7zCon-linux.sfx ${CMAKE_BINARY_DIR}/7zCon-windows.sfx
        ${CMAKE_BINARY_DIR}/7zGui-linux.sfx DESTINATION bin)
add_executable(worker src/native.cpp)
add_dependencies(worker console_sfx)
add_dependencies(worker gui_sfx)
add_dependencies(worker engine)
target_include_directories(worker PRIVATE ${deps}/engine/CPP ${zstd}/lib)
target_link_directories(worker PRIVATE ${CMAKE_BINARY_DIR})
target_link_libraries(worker PRIVATE Qt5::Gui Qt5::Core -l:7z.so ${zstd}/lib/libzstd.a)
set_target_properties(worker PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib")
set_target_properties(7zip-gui PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
add_dependencies(7zip-gui worker)
install(TARGETS worker RUNTIME DESTINATION bin)
install(PROGRAMS ${CMAKE_BINARY_DIR}/7zz ${CMAKE_BINARY_DIR}/7z.so DESTINATION bin)
install(FILES ${deps}/engine/DOC/License.txt ${deps}/engine/DOC/copying.txt DESTINATION share/7zip-gui/licenses/7zip)
install(FILES ${zstd}/LICENSE ${zstd}/COPYING DESTINATION share/7zip-gui/licenses/zstd)
unpack(lz4.tar.gz 537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b extras)
unpack(brotli.tar.gz 816c96e8e8f193b40151dad7e8ff37b1221d019dbcb9c35cd3fadbfe6477dfec extras)
unpack(lzip.tar.gz 09418a6d8fb83f5113f5bd856e09703df5d37bae0308c668d0f346e3d3f0a56f extras)
set(ex ${deps}/extras)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/lz4 ${CMAKE_BINARY_DIR}/brotli ${CMAKE_BINARY_DIR}/lzip
  COMMAND make -C ${ex}/lz4-1.10.0/programs -j3 lz4
  COMMAND ${CMAKE_COMMAND} -S ${ex}/brotli-1.2.0 -B ${ex}/br -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBROTLI_DISABLE_TESTS=ON
  COMMAND ${CMAKE_COMMAND} --build ${ex}/br --target brotli -j3
  COMMAND ${CMAKE_COMMAND} -E chdir ${ex}/lzip-1.25 ./configure
  COMMAND make -C ${ex}/lzip-1.25 -j3 lzip
  COMMAND ${CMAKE_COMMAND} -E copy ${ex}/lz4-1.10.0/programs/lz4 ${ex}/br/brotli ${ex}/lzip-1.25/lzip ${CMAKE_BINARY_DIR}
  VERBATIM)
add_custom_target(codecs DEPENDS ${CMAKE_BINARY_DIR}/lz4 ${CMAKE_BINARY_DIR}/brotli ${CMAKE_BINARY_DIR}/lzip)
add_dependencies(worker codecs)
install(PROGRAMS ${CMAKE_BINARY_DIR}/lz4 ${CMAKE_BINARY_DIR}/brotli ${CMAKE_BINARY_DIR}/lzip DESTINATION bin)
install(FILES ${ex}/lz4-1.10.0/programs/COPYING ${ex}/lz4-1.10.0/lib/LICENSE DESTINATION share/7zip-gui/licenses/lz4)
install(FILES ${ex}/brotli-1.2.0/LICENSE DESTINATION share/7zip-gui/licenses/brotli)
install(FILES ${ex}/lzip-1.25/COPYING DESTINATION share/7zip-gui/licenses/lzip)
install(FILES ${deps}/engine/DOC/unRarLicense.txt DESTINATION share/7zip-gui/licenses/7zip)
