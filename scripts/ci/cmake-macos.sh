#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Bring our own CMake if the agent has none (pinned version, checksum-verified), so the build
# doesn't depend on what's installed on a shared Mac.
if ! command -v cmake >/dev/null; then
  CMAKE_VERSION=4.4.4
  CMAKE_SHA256=4b7b73704b1db9b374e5c9ab8e17ac6148b817b6396ee75cd94a852cbac9d305
  CMAKE_DIR="$PWD/.deps/cmake-$CMAKE_VERSION"
  if [ ! -x "$CMAKE_DIR/CMake.app/Contents/bin/cmake" ]; then
    mkdir -p .deps
    curl -fsSL -o .deps/cmake.tar.gz "https://github.com/Kitware/CMake/releases/download/v$CMAKE_VERSION/cmake-$CMAKE_VERSION-macos-universal.tar.gz"
    echo "$CMAKE_SHA256  .deps/cmake.tar.gz" | shasum -a 256 -c -
    mkdir -p "$CMAKE_DIR" && tar xzf .deps/cmake.tar.gz -C "$CMAKE_DIR" --strip-components 1 && rm .deps/cmake.tar.gz
  fi
  export PATH="$CMAKE_DIR/CMake.app/Contents/bin:$PATH"
fi
cmake --version | head -1
