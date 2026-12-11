cmake_minimum_required(VERSION 3.16)
project(7zip-gui VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt5 REQUIRED COMPONENTS Widgets)

add_executable(7zip-gui
    src/main.cpp
    src/mainwindow.cpp
    src/mainwindow.h
)
target_link_libraries(7zip-gui PRIVATE Qt5::Widgets)

install(TARGETS 7zip-gui RUNTIME DESTINATION bin)
install(FILES deploy/7zip-gui.desktop DESTINATION share/applications)