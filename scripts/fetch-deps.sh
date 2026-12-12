#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Fetches everything the macOS build links against into .deps/ (not committed):
#   OBS.app (libobs + frontend API, official release) · obs-studio headers (same tag)
#   SIMDe (header-only, needed by libobs headers on arm64) · libopus (static, macOS 13 target)
#   OBS's Qt (obs-deps, for the window) · the official Qt base of the same version (its tests)
# Apple Silicon deps go in OBS.app / opus; with FADERS_INTEL=1 (default) also the Intel release
# in OBS-x86_64.app / opus-x86_64, for the universal plugin (scripts/build-macos.sh).
set -euo pipefail
OBS_VERSION="${OBS_VERSION:-32.2.2}"
# Every download is pinned: release files by SHA-256 (GitHub's published asset digests), source
# checkouts by commit. Overriding OBS_VERSION means overriding the matching pins too.
OBS_COMMIT="${OBS_COMMIT:-ba2f32bdf791005443988a4955e963663e16b1ed}"
SIMDE_COMMIT="71fd833d9666141edcd1d3c109a80e228303d8d7"
OBS_APPLE_SHA256="${OBS_APPLE_SHA256:-920d6f26703d2df6e4085bd3c1cbed30488325084136c7a6e9e37021fbd6aaf7}"
OBS_INTEL_SHA256="${OBS_INTEL_SHA256:-f8d8afe3dffdc86efa0698c02ff0c997866bac3e6208ddaf56d37108baacf197}"
OPUS_VERSION="1.5.2"
OPUS_SHA256="65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1"
cd "$(dirname "$0")/.."
bash scripts/ci/sync-protocol.sh --ensure
mkdir -p .deps && cd .deps

fetch_obs() { # <dmg flavour> <destination> <sha256>
  [ -d "$2" ] && return
  curl -fSL -o obs.dmg "https://github.com/obsproject/obs-studio/releases/download/${OBS_VERSION}/OBS-Studio-${OBS_VERSION}-macOS-$1.dmg"
  echo "$3  obs.dmg" | shasum -a 256 -c -
  mnt=$(hdiutil attach -nobrowse -readonly obs.dmg | tail -1 | awk -F'\t' '{print $NF}')
  cp -R "$mnt/OBS.app" "$2"
  hdiutil detach "$mnt" >/dev/null
  rm obs.dmg
}
fetch_obs Apple OBS.app "$OBS_APPLE_SHA256"
[ "${FADERS_INTEL:-1}" = 1 ] && fetch_obs Intel OBS-x86_64.app "$OBS_INTEL_SHA256"
[ -d obs-studio-src ] || git clone --depth 1 --branch "$OBS_VERSION" https://github.com/obsproject/obs-studio.git obs-studio-src
[ -d simde ] || git clone --depth 1 --branch v0.8.2 https://github.com/simd-everywhere/simde.git simde
pinned() { # <checkout> <commit>
  [ "$(git -c safe.directory="*" -C "$1" rev-parse HEAD)" = "$2" ] || { echo "$1 is not at pinned commit $2" >&2; exit 1; }
}
pinned obs-studio-src "$OBS_COMMIT"
pinned simde "$SIMDE_COMMIT"

build_opus() { # <arch> <prefix>
  [ -f "$2/lib/libopus.a" ] && return
  if [ ! -d "opus-${OPUS_VERSION}" ]; then
    curl -fSL -o opus.tar.gz "https://downloads.xiph.org/releases/opus/opus-${OPUS_VERSION}.tar.gz"
    echo "${OPUS_SHA256}  opus.tar.gz" | shasum -a 256 -c -
    tar xzf opus.tar.gz
  fi
  cmake -S "opus-${OPUS_VERSION}" -B "opus-build-$1" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
    -DCMAKE_OSX_ARCHITECTURES="$1" -DOPUS_BUILD_SHARED_LIBRARY=OFF -DOPUS_BUILD_TESTING=OFF -DOPUS_BUILD_PROGRAMS=OFF \
    -DCMAKE_INSTALL_PREFIX="$PWD/$2" >/dev/null
  cmake --build "opus-build-$1" -j 8 >/dev/null && cmake --install "opus-build-$1" >/dev/null
}
build_opus arm64 opus
[ "${FADERS_INTEL:-1}" = 1 ] && build_opus x86_64 opus-x86_64

# OBS's own Qt, for Tools → Faders' window: obs-deps 2026-07-15 = Qt 6.11.1, the Qt OBS 32.2.2's
# CMakePresets pins and OBS 32.2+ ships. Universal; the plugin links it but never ships it.
QT_DEPS="2026-07-15"
QT_MAC_SHA256="d4b8058612a7067e44b2205fe7925ee24e9ec6b15ac8c29d3e6230c70030b102"
if [ ! -f qt6-mac/lib/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake ]; then
  curl -fSL -o qt6-mac.tar.xz "https://github.com/obsproject/obs-deps/releases/download/$QT_DEPS/macos-deps-qt6-$QT_DEPS-universal.tar.xz"
  echo "$QT_MAC_SHA256  qt6-mac.tar.xz" | shasum -a 256 -c -
  rm -rf qt6-mac && mkdir qt6-mac && tar xf qt6-mac.tar.xz -C qt6-mac && rm qt6-mac.tar.xz
fi

# Qt for the window's tests (test/qt): the official Qt 6.11.1 base (OBS's Qt has no QtTest), same
# version as OBS's. Qt's .7z archives unpack with macOS's own tar (libarchive).
QT_TEST_ARCHIVE="6.11.1-0-202605090526qtbase-MacOS-MacOS_15-Clang-MacOS-MacOS_15-X86_64-ARM64.7z"
QT_TEST_SHA256="a116552ad5b6660562308e8341ce25f3c81b857ca293fb67727a9f1fcfb1fded"
if [ ! -f qt6-test/lib/cmake/Qt6Test/Qt6TestConfig.cmake ]; then
  curl -fSL -o qt6-test.7z "https://download.qt.io/online/qtsdkrepository/mac_x64/desktop/qt6_6111/qt6_6111/qt.qt6.6111.clang_64/$QT_TEST_ARCHIVE"
  echo "$QT_TEST_SHA256  qt6-test.7z" | shasum -a 256 -c -
  rm -rf qt6-test && mkdir qt6-test && tar xf qt6-test.7z -C qt6-test && rm qt6-test.7z
fi
echo "deps ready in $(pwd)"
