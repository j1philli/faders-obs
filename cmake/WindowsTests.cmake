# SPDX-License-Identifier: GPL-2.0-or-later
# libobs loads libobs-d3d11 beside the test executable and looks up data/libobs
# relative to the working directory. Stage a private runtime without OBS.exe,
# scene collections, installed plugins or any changes to the distribution.
set(OBS_WIN_ROOT "${CMAKE_SOURCE_DIR}/.deps/win/obs" CACHE PATH "Extracted OBS Windows x64 release for native tests")
if(NOT EXISTS "${OBS_WIN_ROOT}/bin/64bit/libobs-d3d11.dll" OR NOT IS_DIRECTORY "${OBS_WIN_ROOT}/data/libobs")
  message(FATAL_ERROR "OBS_WIN_ROOT must contain the full OBS release. Run scripts/fetch-deps-windows.ps1 or disable tests with -DBUILD_TESTING=OFF.")
endif()

set(runtime "${CMAKE_BINARY_DIR}/test-runtime/$<CONFIG>")
set(test_bin "${runtime}/bin/64bit")
file(GLOB obs_dlls CONFIGURE_DEPENDS "${OBS_WIN_ROOT}/bin/64bit/*.dll")
add_custom_target(faders-test-runtime
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${test_bin}" "${runtime}/tmp" "${runtime}/appdata" "${runtime}/localappdata"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${obs_dlls} "${test_bin}"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${OBS_WIN_ROOT}/data/libobs" "${runtime}/data/libobs"
  VERBATIM)

get_property(targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target IN LISTS targets)
  get_target_property(kind "${target}" TYPE)
  if(kind STREQUAL "EXECUTABLE" AND NOT target STREQUAL "faders-wstest")
    set_target_properties("${target}" PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${test_bin}")
    add_dependencies("${target}" faders-test-runtime)
  endif()
endforeach()

get_property(tests DIRECTORY PROPERTY TESTS)
set_tests_properties(${tests} PROPERTIES
  WORKING_DIRECTORY "${test_bin}"
  ENVIRONMENT "TMPDIR=${runtime}/tmp;TMP=${runtime}/tmp;TEMP=${runtime}/tmp;APPDATA=${runtime}/appdata;LOCALAPPDATA=${runtime}/localappdata")
