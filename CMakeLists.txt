cmake_minimum_required(VERSION 3.16)
project(7zip-gui VERSION 1.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Explicit test-only configuration: no Qt, archiver or installer is built.
function(sez7_portable_tests)
    foreach(name IN ITEMS archivemask contentcompare nested_keys sfx_paths sfx_charset)
        add_executable(${name}_test tests/${name}.cpp)
        set_target_properties(${name}_test PROPERTIES AUTOMOC OFF)
        if(MSVC)
            target_compile_options(${name}_test PRIVATE /utf-8)
        endif()
        add_test(NAME ${name} COMMAND ${name}_test)
    endforeach()
endfunction()
option(SEZ7_PORTABLE_TESTS_ONLY "Only build platform-independent C++ tests" OFF)
if(SEZ7_PORTABLE_TESTS_ONLY)
    enable_testing()
    sez7_portable_tests()
    return()
endif()

set(CMAKE_AUTOMOC ON)
add_compile_definitions(SEZ7_VERSION="${PROJECT_VERSION}")

set(SEZ7_QT_ROOT "" CACHE PATH "Private Qt 5.15.18 SDK from packaging/qt.py")
if(NOT SEZ7_QT_ROOT OR NOT EXISTS "${SEZ7_QT_ROOT}/lib/cmake/Qt5/Qt5Config.cmake")
    message(FATAL_ERROR "Missing private Qt SDK. Run packaging/qt.py build and set SEZ7_QT_ROOT")
endif()
get_filename_component(_qt "${SEZ7_QT_ROOT}" REALPATH)
foreach(module Qt5 Qt5Widgets Qt5Core Qt5Gui)
    set(${module}_DIR "${_qt}/lib/cmake/${module}")
endforeach()
find_package(Qt5 5.15.18 EXACT CONFIG REQUIRED COMPONENTS Widgets NO_DEFAULT_PATH)
foreach(module Core Gui Widgets qmake moc)
    get_target_property(binary Qt5::${module} IMPORTED_LOCATION_RELEASE)
    if(NOT binary)
        get_target_property(binary Qt5::${module} IMPORTED_LOCATION)
    endif()
    get_filename_component(binary "${binary}" REALPATH)
    string(FIND "${binary}" "${_qt}/" prefix_at)
    if(NOT prefix_at EQUAL 0 OR NOT EXISTS "${binary}")
        message(FATAL_ERROR "Non-private Qt component ${module}: ${binary}")
    endif()
endforeach()
file(WRITE "${CMAKE_BINARY_DIR}/private-qt.txt" "${_qt}")
set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")

add_executable(7zip-gui
    src/i18n.cpp
    src/i18n.h
    src/main.cpp
    src/jobs.cpp
    src/measure.cpp
    src/archivesearch.h
    src/archivesearch.cpp
    src/integration.cpp
    src/desktopqt.h
    src/mainwindow.cpp
    src/mainwindow.h
    src/panel.cpp
    src/foldercompare.cpp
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
find_path(GLIB_INCLUDE gio/gio.h PATH_SUFFIXES glib-2.0 REQUIRED)
find_path(GLIB_CONFIG glibconfig.h PATHS /usr/lib64/glib-2.0/include REQUIRED)
set(GIO_INCLUDE_DIRS ${GLIB_INCLUDE} ${GLIB_CONFIG})
set(extensions ".7z .zip .rar .tar .gz .tgz .bz2 .xz .zst .lzma .tbz2 .cpio .ar .deb .rpm .iso .fat .ntfs .ext4 .vhd .dmg .cab .nsis .chm .apm .wim .arj .lzh .lha .z .taz .txz .tzst .zstd .bzip2 .gzip .msi .msp .vhdx .avhdx .vdi .vmdk .qcow .qcow2 .ext .ext2 .ext3 .hfs .hfsx .apfs .squashfs .cramfs .udf .xar .pkg .xip .img .mbr .gpt .scap .uefif .001 .esd .swm .ova .br .lz4 .lz")
set(SEZ7_MENU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/packaging/context-menu")
configure_file(packaging/context-menu/desktop.c.in desktop.c @ONLY)
add_library(sez7desktop STATIC ${CMAKE_BINARY_DIR}/desktop.c)
set_target_properties(sez7desktop PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF C_VISIBILITY_PRESET hidden)
target_include_directories(sez7desktop PUBLIC ${SEZ7_MENU_DIR} PRIVATE ${GIO_INCLUDE_DIRS})
target_link_libraries(sez7desktop PUBLIC -l:libglib-2.0.so.0)
target_link_libraries(7zip-gui PRIVATE sez7desktop)
option(KF5_MENU "Install dynamic Dolphin/KIO 5 module instead of static service actions" OFF)
if(NATIVE_MENUS)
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
    target_link_libraries(menu-${api} PRIVATE sez7desktop -l:libgio-2.0.so.0 -l:libgobject-2.0.so.0 -l:libglib-2.0.so.0)
    set_target_properties(menu-${api} PROPERTIES OUTPUT_NAME 7zip-gui-${api})
    install(TARGETS menu-${api} DESTINATION lib64/${directory})
endfunction()
menu(caja caja/extensions-2.0)
menu(nemo nemo/extensions-3.0)
menu(nautilus nautilus/extensions-4)
menu(thunarx thunarx-3)
endif()
if(KF5_MENU)
    find_path(KF5_HEADERS KIOWidgets/KAbstractFileItemActionPlugin PATH_SUFFIXES KF5 REQUIRED)
    add_library(7zip-gui-kio MODULE packaging/context-menu/dolphin.cpp)
    set_target_properties(7zip-gui-kio PROPERTIES PREFIX "" SKIP_BUILD_RPATH TRUE INSTALL_RPATH "" INSTALL_RPATH_USE_LINK_PATH FALSE)
    foreach(part KIOCore KIOWidgets KCoreAddons KConfigCore KService KIO)
        target_include_directories(7zip-gui-kio PRIVATE "${KF5_HEADERS}/${part}")
    endforeach()
    target_link_libraries(7zip-gui-kio PRIVATE sez7desktop Qt5::Widgets -l:libKF5KIOWidgets.so.5 -l:libKF5KIOCore.so.5 -l:libKF5CoreAddons.so.5)
    install(TARGETS 7zip-gui-kio DESTINATION lib64/qt5/plugins/kf5/kfileitemaction)
else()
install(FILES packaging/context-menu/7zip-parts.desktop packaging/context-menu/7zip-add.desktop packaging/context-menu/7zip-archive.desktop
        DESTINATION share/kio/servicemenus)

endif()

option(SEZ7_PROFILE_UI "Instrument GUI model update phases in test builds" OFF)
option(BUILD_TESTING "Build regression tests" OFF)
if(BUILD_TESTING)
    enable_testing()
    target_compile_definitions(7zip-gui PRIVATE SEZ7_TEST_HOOKS)
    target_compile_definitions(worker PRIVATE SEZ7_TEST_HOOKS)
    get_target_property(gui_sources 7zip-gui SOURCES)
    list(REMOVE_ITEM gui_sources src/main.cpp)
    add_executable(regression tests/regression.cpp ${gui_sources})
    add_dependencies(regression worker)
    target_compile_definitions(regression PRIVATE SEZ7_TEST_HOOKS)
    target_include_directories(regression PRIVATE src)
    target_link_libraries(regression PRIVATE Qt5::Widgets sez7desktop)
    add_test(NAME release_identity COMMAND python3 -B ${CMAKE_SOURCE_DIR}/tests/release_identity.py)
    sez7_portable_tests()
    # Measurement helper for long-operation responsiveness; run by hand, not part of ctest.
    add_executable(responsiveness tests/responsiveness.cpp ${gui_sources})
    add_dependencies(responsiveness worker)
    target_compile_definitions(responsiveness PRIVATE SEZ7_TEST_HOOKS)
    target_include_directories(responsiveness PRIVATE src)
    target_link_libraries(responsiveness PRIVATE Qt5::Widgets sez7desktop)
    if(SEZ7_PROFILE_UI)
        # Diagnostics stay in test builds only; the release package has none.
        target_compile_definitions(7zip-gui PRIVATE SEZ7_PROFILE_UI)
        target_compile_definitions(regression PRIVATE SEZ7_PROFILE_UI)
        target_compile_definitions(responsiveness PRIVATE SEZ7_PROFILE_UI)
    endif()
    add_test(NAME operations COMMAND regression)
    set_tests_properties(operations PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 95)
    add_test(NAME jobs COMMAND python3 -B ${CMAKE_SOURCE_DIR}/tests/jobs.py $<TARGET_FILE:worker>)
    set_tests_properties(jobs PROPERTIES TIMEOUT 60)
    add_test(NAME updates COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/updates.py $<TARGET_FILE:worker>)
    set_tests_properties(updates PROPERTIES TIMEOUT 90)
    add_test(NAME integrity COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/integrity.py $<TARGET_FILE:worker>)
    set_tests_properties(integrity PROPERTIES TIMEOUT 30)
    foreach(suite search_archive secure_changes recover_zip tar_update nested_update compression_tools update_modes volume_sets volume_publish cleanup tar_stream)
        add_test(NAME ${suite} COMMAND python3 -B ${CMAKE_SOURCE_DIR}/tests/${suite}.py $<TARGET_FILE:worker>)
        set_tests_properties(${suite} PROPERTIES TIMEOUT 150)
    endforeach()
    add_executable(menu_logic tests/menu_logic.cpp)
    target_include_directories(menu_logic PRIVATE src)
    target_link_libraries(menu_logic PRIVATE Qt5::Core sez7desktop)
    add_test(NAME menu_logic COMMAND menu_logic)
    if(NATIVE_MENUS)
        add_test(NAME menus COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/menus.py ${CMAKE_BINARY_DIR})
    endif()
endif()
