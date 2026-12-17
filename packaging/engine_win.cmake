# Private Windows x64 engine copied from the locally built 7-Zip 26.06 tree.
# No system 7-Zip is used. The worker target is added once src/native.cpp is ported (W2).
set(SEZ7_ENGINE_DIR "" CACHE PATH "Directory with the private Windows x64 7zz.exe and 7z.dll")
if(NOT SEZ7_ENGINE_DIR OR NOT EXISTS "${SEZ7_ENGINE_DIR}/7zz.exe" OR
   NOT EXISTS "${SEZ7_ENGINE_DIR}/7z.dll")
    message(FATAL_ERROR "Missing private Windows engine. Set SEZ7_ENGINE_DIR to the built x64 bin directory")
endif()
add_custom_command(TARGET 7zip-gui POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SEZ7_ENGINE_DIR}/7zz.exe" "$<TARGET_FILE_DIR:7zip-gui>/7zz.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SEZ7_ENGINE_DIR}/7z.dll" "$<TARGET_FILE_DIR:7zip-gui>/7z.dll"
    VERBATIM)
