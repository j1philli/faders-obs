# Qt tests for Tools → Faders' window (src/ui/), no OBS: Qt Test on Qt's offscreen platform.
#
# A project of its own because OBS's Qt (obs-deps, what the plugin links) has no QtTest: these
# build against the official Qt of the same version (.deps/qt6-test, scripts/fetch-deps.sh).
#   cmake -S test/qt -B build-qt -DCMAKE_PREFIX_PATH="$PWD/.deps/qt6-test" && cmake --build build-qt
#   ctest --test-dir build-qt --output-on-failure
cmake_minimum_required(VERSION 3.24)
project(faders-qt-tests LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
  set(CMAKE_OSX_ARCHITECTURES "arm64")
endif()
find_package(Qt6 6.11 REQUIRED COMPONENTS Core Gui Widgets Test)

set(SRC "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
# The window's own code: everything under src/ui that doesn't talk to OBS.
file(GLOB FADERS_UI_SOURCES CONFIGURE_DEPENDS "${SRC}/ui/*.cpp" "${SRC}/ui/*.hpp")
list(FILTER FADERS_UI_SOURCES EXCLUDE REGEX "/(frontend|obs-backend)\\.(cpp|h|hpp)$")
# The plugin's own rules, plain C: the stand-in backend checks moves with them.
set(FADERS_RULES "${SRC}/placement.c" "${SRC}/split.c" "${SRC}/names.c")
enable_language(C)
set(CMAKE_C_STANDARD 17)
add_library(faders-rules STATIC ${FADERS_RULES})
target_include_directories(faders-rules PUBLIC "${SRC}")

enable_testing()
# One screen of 1920×1080 (the offscreen platform's default is 800×600, smaller than the window).
# Qt splits plugin options at colons, including a Windows drive letter.
configure_file(offscreen.json offscreen.json COPYONLY)
set(OFFSCREEN "QT_QPA_PLATFORM=offscreen:configfile=offscreen.json")
if(WIN32)
  # The offscreen plugin does not discover Windows fonts on its own.
  file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" font_dir)
  list(APPEND OFFSCREEN "QT_QPA_FONTDIR=${font_dir}"
       "QT_QPA_PLATFORM_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins/platforms")
endif()
foreach(name window-shell lanes interaction meters debug a11y theme hidpi sources-show track-fader split-upgrade not-in-stream track-box)
  add_executable(faders-${name}-test ${name}-test.cpp fake-backend.cpp fake-backend.hpp ${FADERS_UI_SOURCES})
  target_include_directories(faders-${name}-test PRIVATE "${SRC}" "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(faders-${name}-test PRIVATE faders-rules Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
  add_test(NAME qt-${name} COMMAND faders-${name}-test)
  set_tests_properties(qt-${name} PROPERTIES ENVIRONMENT "${OFFSCREEN}")
  if(WIN32)
    set_tests_properties(qt-${name} PROPERTIES ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
  endif()
endforeach()
