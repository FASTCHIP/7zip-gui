cmake_minimum_required(VERSION 3.16)
project(7zip-gui VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
add_compile_definitions(SEZ7_VERSION="${PROJECT_VERSION}-rc3.1")

find_package(Qt5 REQUIRED COMPONENTS Widgets)

add_executable(7zip-gui
    src/i18n.cpp
    src/i18n.h
    src/main.cpp
    src/jobs.cpp
    src/mainwindow.cpp
    src/mainwindow.h
    src/panel.cpp
    src/panel.h
    src/filemodel.cpp
    src/filemodel.h
    src/backend.cpp
    src/backend.h
    src/fonts.cpp
    src/fonts.h
    src/progressdlg.cpp
    src/progressdlg.h
    src/settings.cpp
    src/settings.h
    src/theme.cpp
    src/theme.h
)

target_link_libraries(7zip-gui PRIVATE Qt5::Widgets)

include(packaging/engine.cmake)
install(TARGETS 7zip-gui RUNTIME DESTINATION bin)
install(FILES deploy/7zip-gui.desktop DESTINATION share/applications)
install(DIRECTORY fonts/ DESTINATION share/7zip-gui/fonts)
install(FILES deploy/archive-32.png DESTINATION share/icons/hicolor/32x32/apps RENAME 7zip-gui.png)
install(FILES deploy/archive-48.png DESTINATION share/icons/hicolor/48x48/apps RENAME 7zip-gui.png)
install(FILES deploy/help-ru.txt deploy/help-en.txt DESTINATION share/7zip-gui)
option(NATIVE_MENUS "Build native FM extensions" ON)
if(NATIVE_MENUS)
find_path(GLIB_INCLUDE gio/gio.h PATH_SUFFIXES glib-2.0 REQUIRED)
find_path(GLIB_CONFIG glibconfig.h PATHS /usr/lib64/glib-2.0/include REQUIRED)
set(GIO_INCLUDE_DIRS ${GLIB_INCLUDE} ${GLIB_CONFIG})
set(extensions ".7z .zip .rar .tar .gz .tgz .bz2 .xz .zst .lzma .tbz2 .cpio .ar .deb .rpm .iso .fat .ntfs .ext4 .vhd .dmg .cab .nsis .chm .apm .wim .arj .lzh .lha .z .taz .txz .tzst .zstd .bzip2 .gzip .msi .msp .vhdx .avhdx .vdi .vmdk .qcow .qcow2 .ext .ext2 .ext3 .hfs .hfsx .apfs .squashfs .cramfs .udf .xar .pkg .xip .img .mbr .gpt .scap .uefif .001 .esd .swm .ova .br .lz4 .lz")
function(menu api directory)
    set(prefix ${api}_module)
    set(register g_type_module)
    set(window "gpointer window,")
    set(setter set_submenu)
    set(thunar 0)
    if(api STREQUAL "nautilus")
        set(window "")
    elseif(api STREQUAL "thunarx")
        set(prefix thunar_extension)
        set(register thunarx_provider_plugin)
        set(setter set_menu)
        set(thunar 1)
    endif()
    configure_file(packaging/context-menu/native.c.in ${api}-menu.c @ONLY)
    add_library(menu-${api} MODULE ${CMAKE_BINARY_DIR}/${api}-menu.c)
    target_include_directories(menu-${api} PRIVATE ${GIO_INCLUDE_DIRS})
    target_link_libraries(menu-${api} PRIVATE -l:libgio-2.0.so.0 -l:libgobject-2.0.so.0 -l:libglib-2.0.so.0)
    set_target_properties(menu-${api} PROPERTIES OUTPUT_NAME 7zip-gui-${api})
    install(TARGETS menu-${api} DESTINATION lib64/${directory})
endfunction()
menu(caja caja/extensions-2.0)
menu(nemo nemo/extensions-3.0)
menu(nautilus nautilus/extensions-4)
menu(thunarx thunarx-3)
endif()
install(FILES packaging/context-menu/7zip-parts.desktop packaging/context-menu/7zip-add.desktop packaging/context-menu/7zip-archive.desktop
        DESTINATION share/kio/servicemenus)

option(BUILD_TESTING "Build regression tests" OFF)
if(BUILD_TESTING)
    enable_testing()
    target_compile_definitions(7zip-gui PRIVATE SEZ7_TEST_HOOKS)
    get_target_property(gui_sources 7zip-gui SOURCES)
    list(REMOVE_ITEM gui_sources src/main.cpp)
    add_executable(regression tests/regression.cpp ${gui_sources})
    add_dependencies(regression worker)
    target_compile_definitions(regression PRIVATE SEZ7_TEST_HOOKS)
    target_include_directories(regression PRIVATE src)
    target_link_libraries(regression PRIVATE Qt5::Widgets)
    add_test(NAME operations COMMAND regression)
    set_tests_properties(operations PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    add_test(NAME jobs COMMAND python3 -B ${CMAKE_SOURCE_DIR}/tests/jobs.py $<TARGET_FILE:worker>)
    set_tests_properties(jobs PROPERTIES TIMEOUT 60)
    add_test(NAME integrity COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/integrity.py $<TARGET_FILE:worker>)
    set_tests_properties(integrity PROPERTIES TIMEOUT 30)
    if(NATIVE_MENUS)
        add_test(NAME menus COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/menus.py ${CMAKE_BINARY_DIR})
    endif()
endif()
