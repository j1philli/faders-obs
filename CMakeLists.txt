# Faders OBS plugin — one codebase for macOS and Windows. Only the WebSocket transport differs
# (src/ws-apple.m vs src/ws-win.c); capture, encoding and protocol are shared C, and Tools →
# Faders' window is shared Qt/C++ (src/ui/), built against the Qt OBS ships.
#
# Dependencies live in .deps/ (scripts/fetch-deps.sh on macOS, scripts/fetch-deps-windows.ps1 on
# Windows, scripts/cross-windows.sh to cross-compile the Windows DLL with clang-cl from macOS or
# Linux).
cmake_minimum_required(VERSION 3.24)
project(faders VERSION 0.6.0 LANGUAGES C CXX)
# Plugin Manager metadata (OBS 32+ reads data/manifest.json): written from the project version so
# it can't drift; committed so the installers, which package data/, always include it.
configure_file("${CMAKE_SOURCE_DIR}/cmake/manifest.json.in" "${CMAKE_SOURCE_DIR}/data/manifest.json" @ONLY NEWLINE_STYLE UNIX)

set(OBS_VERSION "32.2.2" CACHE STRING "OBS Studio version to build against")
set(OBS_SRC "${CMAKE_SOURCE_DIR}/.deps/obs-studio-src" CACHE PATH "obs-studio source (headers)")
# libobs headers use SIMDe on non-x86 (header-only).
set(SIMDE_INCLUDE "${CMAKE_SOURCE_DIR}/.deps/simde" CACHE PATH "SIMDe headers")
set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# libobs headers include obsconfig.h, which OBS generates at build time.
set(GEN "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GEN}")
file(WRITE "${GEN}/obsconfig.h" "#pragma once\n#define OBS_RELEASE_CANDIDATE 0\n#define OBS_BETA 0\n")

set(FADERS_SOURCES src/plugin-main.c src/fader-settings.c src/uplink.c src/mixer.c src/placement.c src/split.c src/splitmix.c src/logring.c src/redact.c src/report.c src/sysinfo.c src/names.c src/meters.c)
# Tools → Faders' window (Qt Widgets). The Qt is OBS's own: obs-deps 2026-07-15, Qt 6.11.1, what
# OBS 32.2 and newer ship (src/obs-version.h). The plugin never ships Qt; it uses the one in OBS.
file(GLOB FADERS_UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/ui/*.cpp" "${CMAKE_SOURCE_DIR}/src/ui/*.hpp" "${CMAKE_SOURCE_DIR}/src/ui/*.h")
set(OBS_INCLUDES "${GEN}" "${OBS_SRC}/libobs" "${OBS_SRC}/frontend/api" "${SIMDE_INCLUDE}")

if(APPLE)
  enable_language(OBJC)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0") # OBS 32 requires macOS 13
  if(NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "arm64")
  endif()
  set(OBS_APP "${CMAKE_SOURCE_DIR}/.deps/OBS.app" CACHE PATH "OBS.app providing libobs")
  set(QT_ROOT "${CMAKE_SOURCE_DIR}/.deps/qt6-mac" CACHE PATH "OBS's Qt (obs-deps qt6, universal)")
  set(OPUS_ROOT "${CMAKE_SOURCE_DIR}/.deps/opus" CACHE PATH "Static libopus (macOS 13 target)")
  set(FRAMEWORKS "${OBS_APP}/Contents/Frameworks")

  add_library(faders MODULE ${FADERS_SOURCES} ${FADERS_UI_SOURCES} src/ws-apple.m)
  set_source_files_properties(src/ws-apple.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  target_link_options(faders PRIVATE "-F${FRAMEWORKS}")
  target_link_libraries(faders PRIVATE "-framework libobs" "${FRAMEWORKS}/obs-frontend-api.dylib" "${OPUS_ROOT}/lib/libopus.a" "-framework Foundation")
  set_target_properties(faders PROPERTIES
    BUNDLE TRUE
    BUNDLE_EXTENSION plugin
    MACOSX_BUNDLE_GUI_IDENTIFIER tv.faders.obs-plugin
    MACOSX_BUNDLE_BUNDLE_NAME faders
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    # Qt resolves to the frameworks inside OBS.app (same @rpath install names, already loaded).
    INSTALL_RPATH "@executable_path/../Frameworks"
    BUILD_WITH_INSTALL_RPATH ON)
  # Locale data lives in the bundle's Resources, where OBS looks for module data on macOS.
  add_custom_command(TARGET faders POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data" "$<TARGET_BUNDLE_CONTENT_DIR:faders>/Resources"
    COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:faders>"
    COMMENT "Copying data and ad-hoc signing faders.plugin")
  set(PLUGIN_BIN "$<TARGET_BUNDLE_DIR:faders>/Contents/MacOS/faders")
  set(PLUGIN_DATA "$<TARGET_BUNDLE_DIR:faders>/Contents/Resources")
  set(GRAPHICS_MODULE "${FRAMEWORKS}/libobs-opengl.dylib")
  set(OBS_TRANSITIONS_BIN "${OBS_APP}/Contents/PlugIns/obs-transitions.plugin/Contents/MacOS/obs-transitions")
  set(OBS_TRANSITIONS_DATA "${OBS_APP}/Contents/PlugIns/obs-transitions.plugin/Contents/Resources")

elseif(WIN32)
  # Import libraries generated from the official OBS release DLLs (no libobs build needed).
  set(OBS_WIN_LIBDIR "${CMAKE_SOURCE_DIR}/.deps/win/lib" CACHE PATH "obs/obs-frontend-api/w32-pthreads import libs")
  set(OPUS_ROOT "${CMAKE_SOURCE_DIR}/.deps/win/opus" CACHE PATH "Static libopus for Windows")
  set(QT_ROOT "${CMAKE_SOURCE_DIR}/.deps/win/qt6" CACHE PATH "OBS's Qt (obs-deps qt6, x64, MSVC-built)")
  list(APPEND OBS_INCLUDES "${OBS_SRC}/deps/w32-pthreads")
  # OBS's Qt is built with MSVC, so the plugin must be MSVC-ABI: MSVC itself, or clang-cl
  # (cmake/clang-cl-xwin.cmake). MinGW can't link it.
  if(NOT MSVC)
    message(FATAL_ERROR "Windows builds need MSVC or clang-cl (cmake/clang-cl-xwin.cmake): OBS's Qt is MSVC-built")
  endif()

  add_library(faders MODULE ${FADERS_SOURCES} ${FADERS_UI_SOURCES} src/ws-win.c)
  # _CRT_SECURE_NO_WARNINGS: the portable C calls (snprintf, getenv…) are used on purpose.
  target_compile_definitions(faders PRIVATE _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  set(OBS_IMPORT_LIBS "${OBS_WIN_LIBDIR}/obs.lib" "${OBS_WIN_LIBDIR}/obs-frontend-api.lib" "${OBS_WIN_LIBDIR}/w32-pthreads.lib")
  set(OPUS_LIB "${OPUS_ROOT}/lib/opus.lib")
  if(CMAKE_C_COMPILER_ID MATCHES "Clang")
    # libobs's util_uint64.h calls MSVC's _udiv128, which clang-cl lacks.
    set(CLANG_CL_SHIM "/FI${CMAKE_SOURCE_DIR}/compat/clang-cl-intrinsics.h")
    target_compile_options(faders PRIVATE ${CLANG_CL_SHIM})
  endif()
  target_link_libraries(faders PRIVATE ${OBS_IMPORT_LIBS} "${OPUS_LIB}" winhttp advapi32)
  # OBS layout: obs-plugins/64bit/faders.dll + data/obs-plugins/faders/locale/*.ini
  set_target_properties(faders PROPERTIES PREFIX "" OUTPUT_NAME faders)
  add_custom_command(TARGET faders POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data" "${CMAKE_BINARY_DIR}/data/obs-plugins/faders"
    COMMENT "Staging plugin data")
  set(PLUGIN_BIN "$<TARGET_FILE:faders>")
  set(PLUGIN_DATA "${CMAKE_BINARY_DIR}/data/obs-plugins/faders")
  set(GRAPHICS_MODULE "libobs-d3d11")
  set(OBS_TRANSITIONS_BIN "")
  set(OBS_TRANSITIONS_DATA "")
else()
  message(FATAL_ERROR "Linux is not supported yet (needs a libcurl WebSocket transport in src/ws-curl.c)")
endif()

target_compile_definitions(faders PRIVATE FDR_VERSION_STR="${PROJECT_VERSION}")
# Every clang and GCC build takes the mixer's vector sums (src/mixer.c), clang-cl included.
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_definitions(faders PRIVATE FDR_REQUIRE_VECTOR_SUMS)
endif()
target_include_directories(faders PRIVATE ${OBS_INCLUDES} "${OPUS_ROOT}/include")
if(NOT MSVC)
  target_compile_options(faders PRIVATE -Wall -Wno-unused-parameter $<$<COMPILE_LANGUAGE:C>:-Wno-deprecated-declarations>)
endif()

# Exactly OBS 32.2's Qt, from QT_ROOT: a newer 6.11.x could add symbols OBS's Qt doesn't export.
list(PREPEND CMAKE_PREFIX_PATH "${QT_ROOT}")
find_package(Qt6 6.11.1 EXACT REQUIRED COMPONENTS Core Gui Widgets)
get_filename_component(_qt_dir "${Qt6_DIR}" REALPATH)
get_filename_component(_qt_root "${QT_ROOT}" REALPATH)
string(FIND "${_qt_dir}" "${_qt_root}/" _qt_in_root)
if(NOT _qt_in_root EQUAL 0)
  message(FATAL_ERROR "Qt6_DIR=${Qt6_DIR} isn't OBS's Qt in QT_ROOT=${QT_ROOT} (obs-deps 2026-07-15)")
endif()
set_target_properties(faders PROPERTIES AUTOMOC ON)
target_link_libraries(faders PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)

# Build the suites on both native hosts. Release cross-builds only need the DLL.
set(native_tests ON)
if(WIN32 AND NOT CMAKE_HOST_WIN32)
  set(native_tests OFF)
endif()
option(BUILD_TESTING "Build Faders test hosts" ${native_tests})
if(NOT BUILD_TESTING)
  return()
endif()
enable_testing()
find_package(Threads REQUIRED)

# Headless test host: real libobs, no GUI; plays WAVs as sources on the streamed track and loads the plugin.
add_executable(faders-headless test/headless.c)
target_include_directories(faders-headless PRIVATE ${OBS_INCLUDES})
target_compile_definitions(faders-headless PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
if(APPLE)
  target_link_options(faders-headless PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-headless PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-headless PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-headless PRIVATE ${CLANG_CL_SHIM})
endif()
add_dependencies(faders-headless faders)

# Transport shutdown: no callback after fdr_ws_destroy() returns (test/wstest.c, with test/ws-flood.mjs).
if(APPLE)
  add_executable(faders-wstest test/wstest.c test/ws-apple-counted.m)
  set_source_files_properties(test/ws-apple-counted.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  target_compile_definitions(faders-wstest PRIVATE FDR_VERSION_STR="${PROJECT_VERSION}")
  target_link_libraries(faders-wstest PRIVATE "-framework Foundation")
elseif(WIN32)
  add_executable(faders-wstest test/wstest.c src/ws-win.c)
  target_compile_definitions(faders-wstest PRIVATE _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN FDR_VERSION_STR="${PROJECT_VERSION}")
  target_link_libraries(faders-wstest PRIVATE winhttp)
  if(NOT MSVC)
    target_link_options(faders-wstest PRIVATE -static-libgcc -static)
  endif()
endif()

# Mixer check: proves the libobs behaviour the virtual mixer relies on (test/mixcheck.c), no plugin.
add_executable(faders-mixcheck test/mixcheck.c)
target_include_directories(faders-mixcheck PRIVATE ${OBS_INCLUDES})
target_compile_definitions(faders-mixcheck PRIVATE FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}" FADERS_OBS_TRANSITIONS_BIN="${OBS_TRANSITIONS_BIN}" FADERS_OBS_TRANSITIONS_DATA="${OBS_TRANSITIONS_DATA}")
if(APPLE)
  target_link_options(faders-mixcheck PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-mixcheck PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-mixcheck PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-mixcheck PRIVATE ${CLANG_CL_SHIM})
endif()

# Mixer test: the virtual mixer through the real plugin (test/mixtest.c).
add_executable(faders-mixtest test/mixtest.c test/panel-enumeration.c test/panel-migration.c)
target_include_directories(faders-mixtest PRIVATE ${OBS_INCLUDES})
target_compile_definitions(faders-mixtest PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}" FADERS_OBS_TRANSITIONS_BIN="${OBS_TRANSITIONS_BIN}" FADERS_OBS_TRANSITIONS_DATA="${OBS_TRANSITIONS_DATA}")
if(APPLE)
  target_link_options(faders-mixtest PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-mixtest PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-mixtest PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-mixtest PRIVATE ${CLANG_CL_SHIM})
endif()
add_dependencies(faders-mixtest faders)

# The duplicate warning's three-window rule, tick by tick: src/mixer.c compiled into the test,
# driven without an audio thread or a clock (test/oracle-streak.c).
# src/mixer.c places through src/placement.c, parks a split fader's sources through src/split.c and
# src/splitmix.c, and logs through src/logring.c.
add_executable(faders-oracle-streak test/oracle-streak.c src/placement.c src/split.c src/splitmix.c src/logring.c)
target_include_directories(faders-oracle-streak PRIVATE ${OBS_INCLUDES} "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(faders-oracle-streak PRIVATE Threads::Threads)
target_compile_definitions(faders-oracle-streak PRIVATE FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
if(APPLE)
  target_link_options(faders-oracle-streak PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-oracle-streak PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-oracle-streak PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-oracle-streak PRIVATE ${CLANG_CL_SHIM})
endif()

# The mixer never reads half of a placement write (test/place-race.c): src/mixer.c compiled in, a
# write landed halfway through a rebuild's read, rebuilds asked for halfway through a batch.
add_executable(faders-place-race test/place-race.c src/placement.c src/split.c src/splitmix.c src/logring.c)
target_include_directories(faders-place-race PRIVATE ${OBS_INCLUDES} "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(faders-place-race PRIVATE Threads::Threads)
target_compile_definitions(faders-place-race PRIVATE FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
if(APPLE)
  target_link_options(faders-place-race PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-place-race PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-place-race PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-place-race PRIVATE ${CLANG_CL_SHIM})
endif()
add_test(NAME place-race COMMAND faders-place-race)
set_tests_properties(place-race PROPERTIES TIMEOUT 30)

# A stem layout change keeps every stem on the same timeline (test/uplink-timeline.c): the real
# uplink compiled in, no thread, no clock, no network; chunks decoded with libopus.
add_executable(faders-uplink-timeline test/uplink-timeline.c src/fader-settings.c src/names.c src/split.c src/placement.c src/logring.c)
target_include_directories(faders-uplink-timeline PRIVATE ${OBS_INCLUDES} "${CMAKE_SOURCE_DIR}/src" "${OPUS_ROOT}/include")
target_link_libraries(faders-uplink-timeline PRIVATE Threads::Threads)
target_compile_definitions(faders-uplink-timeline PRIVATE
    FDR_CHUNK_FIXTURE="${CMAKE_SOURCE_DIR}/.protocol/fixtures/chunk-v1.bin"
    FDR_NAME_FIXTURE="${CMAKE_SOURCE_DIR}/.protocol/fixtures/name-pairs.tsv" FDR_VERSION_STR="${PROJECT_VERSION}")
if(APPLE)
  target_link_options(faders-uplink-timeline PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-uplink-timeline PRIVATE "-framework libobs" "${OPUS_ROOT}/lib/libopus.a")
else()
  target_link_libraries(faders-uplink-timeline PRIVATE ${OBS_IMPORT_LIBS} "${OPUS_LIB}")
  target_compile_options(faders-uplink-timeline PRIVATE ${CLANG_CL_SHIM})
endif()
add_test(NAME uplink-timeline COMMAND faders-uplink-timeline)

# Panel listing tests: "What's on each fader" when a fader has 2+ sources, one executable per
# test/panel-listing-*.c (shared harness: test/panel-listing.h).
file(GLOB PANEL_LISTING_TESTS CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/test/panel-listing-*.c")
foreach(test_src ${PANEL_LISTING_TESTS})
  get_filename_component(test_name "${test_src}" NAME_WE)
  add_executable(faders-${test_name} "${test_src}")
  target_include_directories(faders-${test_name} PRIVATE ${OBS_INCLUDES})
  target_compile_definitions(faders-${test_name} PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
  if(APPLE)
    target_link_options(faders-${test_name} PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
    target_link_libraries(faders-${test_name} PRIVATE "-framework libobs")
  else()
    target_link_libraries(faders-${test_name} PRIVATE ${OBS_IMPORT_LIBS})
    target_compile_options(faders-${test_name} PRIVATE ${CLANG_CL_SHIM})
  endif()
  add_dependencies(faders-${test_name} faders)
  add_test(NAME ${test_name} COMMAND faders-${test_name})
endforeach()

add_test(NAME panel-enumeration COMMAND faders-mixtest enumeration)
add_test(NAME oracle-streak COMMAND faders-oracle-streak)
foreach(scenario IN ITEMS legacy track-only map-and-track)
  add_test(NAME panel-migration-${scenario}
    COMMAND faders-mixtest --panel-migration "${CMAKE_CURRENT_BINARY_DIR}/panel-migration-${scenario}" "${scenario}")
endforeach()

# Source identity: kinds, renames, duplicate/unicode/long names; the window and the mixer agree (test/identity.c).
add_executable(faders-identity test/identity.c)
target_include_directories(faders-identity PRIVATE ${OBS_INCLUDES})
target_compile_definitions(faders-identity PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
if(APPLE)
  target_link_options(faders-identity PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-identity PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-identity PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-identity PRIVATE ${CLANG_CL_SHIM})
endif()
add_dependencies(faders-identity faders)

# Fader names as a rename is checked, and the plan that opens a fader (src/names.c, no OBS).
add_executable(faders-names-test test/names-test.c src/names.c)
target_include_directories(faders-names-test PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(faders-names-test PRIVATE FDR_NAME_FIXTURE="${CMAKE_SOURCE_DIR}/.protocol/fixtures/name-pairs.tsv")
add_test(NAME names COMMAND faders-names-test)

# What Tools → Faders' window reads and does, through the real plugin (test/panel.c, headless).
add_executable(faders-panel test/panel.c)
target_include_directories(faders-panel PRIVATE ${OBS_INCLUDES})
target_compile_definitions(faders-panel PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
if(APPLE)
  target_link_options(faders-panel PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-panel PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-panel PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-panel PRIVATE ${CLANG_CL_SHIM})
endif()
add_dependencies(faders-panel faders)
foreach(scenario model locked lockedstudio moves faders split settings changes nodialog tracks trackfader tracklocked trackrules trackreload boxes)
  add_test(NAME panel-${scenario} COMMAND faders-panel ${scenario})
endforeach()

# What Tools → Faders' meters read, through the real plugin with tone sources (test/meters.c).
add_executable(faders-meters test/meters.c)
target_include_directories(faders-meters PRIVATE ${OBS_INCLUDES})
target_compile_definitions(faders-meters PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
if(APPLE)
  target_link_options(faders-meters PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-meters PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-meters PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-meters PRIVATE ${CLANG_CL_SHIM})
endif()
add_dependencies(faders-meters faders)
foreach(scenario lanes sources busy tracks)
  add_test(NAME meters-${scenario} COMMAND faders-meters ${scenario})
endforeach()

# The minimum OBS version (src/obs-version.h, no OBS), and every doc and installer saying it.
add_executable(faders-obs-version-test test/obs-version-test.c)
target_include_directories(faders-obs-version-test PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME obs-version COMMAND faders-obs-version-test)
add_test(NAME docs-min-obs COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_SOURCE_DIR} -P "${CMAKE_SOURCE_DIR}/test/check-min-obs.cmake")

# Placement model on its own (src/placement.c, no OBS): value codec, saved vs effective, checks.
add_executable(faders-placement-unit test/placement-unit.c)
add_test(NAME placement-unit COMMAND faders-placement-unit)
add_test(NAME identity COMMAND faders-identity)

# Placement through the real plugin: nothing is placed for you, moves are checked, the window
# follows the sources (test/placement.c). One process per scenario.
add_executable(faders-placement test/placement.c)
target_include_directories(faders-placement PRIVATE ${OBS_INCLUDES})
target_compile_definitions(faders-placement PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
if(APPLE)
  target_link_options(faders-placement PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-placement PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-placement PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-placement PRIVATE ${CLANG_CL_SHIM})
endif()
add_dependencies(faders-placement faders)
foreach(scenario model legacy duplicate validate capacity sharkey2 refresh cancel firstrun firstrun-placed)
  add_test(NAME placement-${scenario} COMMAND faders-placement ${scenario})
endforeach()

# The split fader ("Two sources: one per platform"), no OBS (src/split.c): who may tick it, what it
# holds, when it is on, the track warnings, and the stems/status JSON against .protocol/fixtures/ goldens.
add_executable(faders-split-unit test/split-unit.c)
add_test(NAME split-unit COMMAND faders-split-unit "${CMAKE_SOURCE_DIR}/.protocol/fixtures")

# The split fader through the real plugin: Tools → Faders' checkbox, lists, track and status lines,
# gating by plan and platforms, save/load/duplicate, downgrade and upgrade (test/split.c, no hub).
# And its mixing (test/split-mix.c), which needs a hub: run by test/split-mix.mjs.
foreach(split_test faders-split faders-split-mix)
  if(split_test STREQUAL "faders-split")
    add_executable(${split_test} test/split.c)
  else()
    add_executable(${split_test} test/split-mix.c)
  endif()
  target_include_directories(${split_test} PRIVATE ${OBS_INCLUDES})
  target_compile_definitions(${split_test} PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
  if(APPLE)
    target_link_options(${split_test} PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
    target_link_libraries(${split_test} PRIVATE "-framework libobs")
  else()
    target_link_libraries(${split_test} PRIVATE ${OBS_IMPORT_LIBS})
    target_compile_options(${split_test} PRIVATE ${CLANG_CL_SHIM})
  endif()
  add_dependencies(${split_test} faders)
endforeach()
foreach(scenario window free noyoutube onlytwo roundtrip reload downgrade counts report quality)
  add_test(NAME split-${scenario} COMMAND faders-split ${scenario})
endforeach()

# Debug report core, no OBS (src/redact.c, src/logring.c, src/report.c, src/sysinfo.c): the
# redaction table, the log ring under concurrent writers, the report against golden files.
add_executable(faders-redact-test test/redact-test.c)
add_executable(faders-logring-test test/logring-test.c)
target_link_libraries(faders-logring-test PRIVATE Threads::Threads)
add_executable(faders-report-test test/report-test.c)
target_link_libraries(faders-report-test PRIVATE Threads::Threads)
if(WIN32)
  # Threads::Threads denotes native Win32 threads here. The log ring uses
  # the pthread API supplied with OBS, including in the standalone tests.
  foreach(target faders-report-test faders-logring-test)
    target_include_directories(${target} PRIVATE "${OBS_SRC}/deps/w32-pthreads")
    target_link_libraries(${target} PRIVATE "${OBS_WIN_LIBDIR}/w32-pthreads.lib")
  endforeach()
  target_link_libraries(faders-report-test PRIVATE advapi32)
endif()
add_test(NAME debug-redact COMMAND faders-redact-test)
add_test(NAME debug-logring COMMAND faders-logring-test)
add_test(NAME debug-report-golden COMMAND faders-report-test "${CMAKE_SOURCE_DIR}/test/report")

# The debug report through the real plugin (test/debug-report.c).
add_executable(faders-debug-report test/debug-report.c)
target_include_directories(faders-debug-report PRIVATE ${OBS_INCLUDES})
target_compile_definitions(faders-debug-report PRIVATE FADERS_PLUGIN_BIN="${PLUGIN_BIN}" FADERS_PLUGIN_DATA="${PLUGIN_DATA}" FADERS_GRAPHICS_MODULE="${GRAPHICS_MODULE}")
if(APPLE)
  target_link_options(faders-debug-report PRIVATE "-F${FRAMEWORKS}" "-Wl,-rpath,${FRAMEWORKS}")
  target_link_libraries(faders-debug-report PRIVATE "-framework libobs")
else()
  target_link_libraries(faders-debug-report PRIVATE ${OBS_IMPORT_LIBS})
  target_compile_options(faders-debug-report PRIVATE ${CLANG_CL_SHIM})
endif()
add_dependencies(faders-debug-report faders)
add_test(NAME debug-report-plugin COMMAND faders-debug-report)

if(WIN32 AND CMAKE_HOST_WIN32)
  include(cmake/WindowsTests.cmake)
endif()
