# Flickerless for Linux (KDE Plasma). Needs Qt 6 (Widgets, DBus) and a C++17 compiler.
#   cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
cmake_minimum_required(VERSION 3.16)
project(flickerless LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
find_package(Qt6 REQUIRED COMPONENTS Widgets DBus)

add_executable(flickerless
    src/main.cpp src/app.cpp src/window.cpp src/focus.cpp src/vrr.cpp
    src/settings.cpp src/linux_games.cpp src/log.cpp
    res/resources.qrc)
target_compile_options(flickerless PRIVATE -Wall -Wextra)
target_link_libraries(flickerless PRIVATE Qt6::Widgets Qt6::DBus)
install(TARGETS flickerless RUNTIME DESTINATION bin)
install(FILES res/flickerless.png DESTINATION share/icons/hicolor/256x256/apps)
install(FILES flickerless.desktop DESTINATION share/applications)

# unit tests for the Linux parts (no desktop needed): ctest
enable_testing()
add_executable(linux_test tests/linux_test.cpp src/focus.cpp src/linux_games.cpp src/log.cpp src/vrr.cpp)
target_link_libraries(linux_test PRIVATE Qt6::Widgets Qt6::DBus)
add_test(NAME linux_test COMMAND linux_test)
