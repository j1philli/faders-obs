# Cross-compile the Windows x64 plugin from macOS or Linux with clang-cl + lld-link, against the
# MSVC CRT and Windows SDK that xwin (https://github.com/Jake-Shadle/xwin) fetches under
# Microsoft's license (Josh approved it for CI). The result is MSVC-ABI, like OBS and its Qt, so
# it can link OBS's Qt; MinGW can't. scripts/cross-windows.sh sets LLVM_BIN and XWIN.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_VERSION 10.0)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(LLVM_BIN "$ENV{LLVM_BIN}" CACHE PATH "Directory with clang-cl, lld-link, llvm-lib, llvm-rc, llvm-mt")
set(XWIN "$ENV{XWIN}" CACHE PATH "xwin splat output (crt/, sdk/)")
if(NOT LLVM_BIN OR NOT XWIN)
  message(FATAL_ERROR "Set LLVM_BIN and XWIN (scripts/cross-windows.sh does)")
endif()
set(CMAKE_C_COMPILER "${LLVM_BIN}/clang-cl")
set(CMAKE_CXX_COMPILER "${LLVM_BIN}/clang-cl")
set(CMAKE_LINKER "${LLVM_BIN}/lld-link" CACHE FILEPATH "lld-link")
set(CMAKE_AR "${LLVM_BIN}/llvm-lib")
set(CMAKE_RC_COMPILER "${LLVM_BIN}/llvm-rc")
set(CMAKE_MT "${LLVM_BIN}/llvm-mt")
set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)
# MSVC 2022 17.14 (the toolset OBS's Qt was built with): Qt's headers check _MSC_VER.
set(_inc "-fms-compatibility-version=19.44 /imsvc ${XWIN}/crt/include /imsvc ${XWIN}/sdk/include/ucrt /imsvc ${XWIN}/sdk/include/um /imsvc ${XWIN}/sdk/include/shared")
set(CMAKE_C_FLAGS_INIT "${_inc}")
set(CMAKE_CXX_FLAGS_INIT "${_inc} /EHsc")
set(_lib "/libpath:${XWIN}/crt/lib/x86_64 /libpath:${XWIN}/sdk/lib/um/x86_64 /libpath:${XWIN}/sdk/lib/ucrt/x86_64")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_lib}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_lib}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_lib}")
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL) # /MD: the runtime OBS uses
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
