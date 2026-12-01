# Qt tests for Tools → Faders' window (src/ui/), no OBS: Qt Test on Qt's offscreen platform.
#
# A project of its own because OBS's Qt (obs-deps, what the plugin links) has no QtTest: these
# build against the official Qt of the same version (.deps/qt6-test, scripts/fetch-deps.sh).
#   cmake -S test/qt -B build-qt -DCMAKE_PREFIX_PATH="$PWD/.deps/qt6-test" && cmake --build build-qt
#   ctest --test-dir build-qt --output-on-failure
cmake_minimum_required(VERSION 3.24)
project(faders-qt-tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
  set(CMAKE_OSX_ARCHITECTURES "arm64")
endif()
find_package(Qt6 6.11 REQUIRED COMPONENTS Core Gui Widgets Test)

set(SRC "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
# The window's own code: everything under src/ui that doesn't talk to OBS.
set(FADERS_UI_SOURCES "${SRC}/ui/window.cpp" "${SRC}/ui/window.hpp")

enable_testing()
# One screen of 1920×1080 (the offscreen platform's default is 800×600, smaller than the window).
set(OFFSCREEN "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/offscreen.json")
foreach(name window-shell)
  add_executable(faders-${name}-test ${name}-test.cpp ${FADERS_UI_SOURCES})
  target_include_directories(faders-${name}-test PRIVATE "${SRC}")
  target_link_libraries(faders-${name}-test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
  add_test(NAME qt-${name} COMMAND faders-${name}-test)
  set_tests_properties(qt-${name} PROPERTIES ENVIRONMENT "${OFFSCREEN}")
endforeach()
