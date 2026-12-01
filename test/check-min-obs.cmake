# The minimum OBS version is said the same way everywhere a streamer or a packager reads it:
# the code's gate (src/obs-version.h), README, PROTOCOL and both installers. No older minimum
# survives anywhere. Run: cmake -DROOT=<repo> -P test/check-min-obs.cmake
if(NOT ROOT)
  get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()
set(failures 0)
macro(fail msg)
  message("FAIL: ${msg}")
  math(EXPR failures "${failures} + 1")
endmacro()

set(header "${ROOT}/src/obs-version.h")
if(NOT EXISTS "${header}")
  fail("src/obs-version.h is missing: the plugin has no minimum OBS version check")
  set(min "")
else()
  file(STRINGS "${header}" line REGEX "#define FDR_OBS_MIN_STR")
  string(REGEX MATCH "\"([0-9]+\\.[0-9]+)\"" _ "${line}")
  set(min "${CMAKE_MATCH_1}")
  if(NOT min)
    fail("src/obs-version.h has no FDR_OBS_MIN_STR")
  endif()
endif()

# Each file must say "OBS <min> or newer".
foreach(rel README.md PROTOCOL.md installer/windows/faders.nsi installer/macos/welcome.html)
  file(READ "${ROOT}/${rel}" text)
  if(NOT min)
    fail("${rel}: nothing to check it against (no minimum in src/obs-version.h)")
  elseif(NOT text MATCHES "OBS ${min} or newer")
    fail("${rel} doesn't say \"OBS ${min} or newer\"")
  else()
    message("PASS: ${rel} says OBS ${min} or newer")
  endif()
  # Older minimums: "OBS 30+", "minimum OBS version becomes 30", "OBS 31.x or newer"...
  if(text MATCHES "OBS 3[01]\\+" OR text MATCHES "minimum OBS version becomes 3[01]" OR text MATCHES "OBS (30|31|32\\.[01])(\\.[0-9]+)? or (newer|later)")
    fail("${rel} still states an older minimum OBS version")
  endif()
endforeach()

if(failures GREATER 0)
  message(FATAL_ERROR "${failures} failed")
endif()
