cmake_minimum_required(VERSION 3.16)
project(7zip-gui VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
add_compile_definitions(SEZ7_VERSION="${PROJECT_VERSION}")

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

configure_file(src/worker.py worker.py COPYONLY)
install(FILES src/worker.py DESTINATION share/7zip-gui)
install(TARGETS 7zip-gui RUNTIME DESTINATION bin)
install(FILES deploy/7zip-gui.desktop DESTINATION share/applications)
install(DIRECTORY fonts/ DESTINATION share/fonts/7zip-gui)
install(FILES resources/icon/7zip-gui-32.png DESTINATION share/icons/hicolor/32x32/apps RENAME 7zip-gui.png)
install(FILES resources/icon/7zip-gui-48.png DESTINATION share/icons/hicolor/48x48/apps RENAME 7zip-gui.png)
install(DIRECTORY analysis/chm/ DESTINATION share/7zip-gui/chm)
function(menu api abi directory callback params tooltip setter)
    configure_file(packaging/context-menu/menu.py.in ${directory}/init_7zip.py @ONLY)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/${directory}/init_7zip.py
            DESTINATION share/${directory}/extensions)
endfunction()
menu(Caja 2.0 caja-python get_file_items "window, files" tip set_submenu)
menu(Nemo 3.0 nemo-python get_file_items "window, files" tip set_submenu)
menu(Nautilus 4.0 nautilus-python get_file_items "files" tip set_submenu)
menu(Thunarx 3.0 thunarx-python get_file_menu_items "window, files" tooltip set_menu)
install(FILES packaging/context-menu/7zip-add.desktop packaging/context-menu/7zip-archive.desktop
        DESTINATION share/kio/servicemenus)

option(BUILD_TESTING "Build regression tests" OFF)
if(BUILD_TESTING)
    enable_testing()
    target_compile_definitions(7zip-gui PRIVATE SEZ7_TEST_HOOKS)
    get_target_property(gui_sources 7zip-gui SOURCES)
    list(REMOVE_ITEM gui_sources src/main.cpp)
    add_executable(regression tests/regression.cpp ${gui_sources})
    target_compile_definitions(regression PRIVATE SEZ7_TEST_HOOKS)
    target_include_directories(regression PRIVATE src)
    target_link_libraries(regression PRIVATE Qt5::Widgets)
    add_test(NAME operations COMMAND regression)
    set_tests_properties(operations PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    add_test(NAME jobs COMMAND python3 -B ${CMAKE_SOURCE_DIR}/tests/jobs.py)
    set_tests_properties(jobs PROPERTIES TIMEOUT 60)
    add_test(NAME caja COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/caja.py ${CMAKE_BINARY_DIR}/caja-python/init_7zip.py Caja)
    set_tests_properties(caja PROPERTIES TIMEOUT 10)
endif()
