cmake_minimum_required(VERSION 3.16)
project(7zip-gui VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt5 REQUIRED COMPONENTS Widgets)

add_executable(7zip-gui
    src/i18n.cpp
    src/i18n.h
    src/main.cpp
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

install(TARGETS 7zip-gui RUNTIME DESTINATION bin)
install(FILES deploy/7zip-gui.desktop DESTINATION share/applications)
install(DIRECTORY fonts/ DESTINATION share/fonts/7zip-gui)
install(FILES resources/icon/7zip-gui-32.png DESTINATION share/icons/hicolor/32x32/apps RENAME 7zip-gui.png)
install(FILES resources/icon/7zip-gui-48.png DESTINATION share/icons/hicolor/48x48/apps RENAME 7zip-gui.png)
install(DIRECTORY analysis/chm/ DESTINATION share/7zip-gui/chm)
