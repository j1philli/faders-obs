#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Cross-compiles the Windows x64 plugin from macOS or Linux with clang-cl + lld-link against the
# MSVC CRT and Windows SDK (xwin), so faders.dll is MSVC-ABI and links the Qt OBS ships (built
# with MSVC; MinGW can't link it). Releases are built this way on the Linux CI agent
# (scripts/ci/teamcity-linux-cross.sh). Needs: clang 19+, lld, llvm (clang-cl, lld-link, llvm-lib,
# llvm-rc, llvm-mt, llvm-readobj), cmake, curl, unzip, and bsdtar (or macOS's tar) for Qt's .7z.
#
# xwin downloads Microsoft's CRT and SDK under Microsoft's license (--accept-license); Josh
# approved that for CI. Everything else is pinned below.
set -euo pipefail
OBS_VERSION="${OBS_VERSION:-32.2.2}"
# Every download is pinned: release files by SHA-256 (GitHub's published asset digests), source
# checkouts by commit. Overriding OBS_VERSION means overriding the matching pins too.
OBS_COMMIT="${OBS_COMMIT:-ba2f32bdf791005443988a4955e963663e16b1ed}"
SIMDE_COMMIT="71fd833d9666141edcd1d3c109a80e228303d8d7"
OBS_WIN_SHA256="${OBS_WIN_SHA256:-4d6e40e3ab155f56b30de517380566a206d74b63cdf5ad49aa596924768f97e1}"
OPUS_VERSION="1.5.2"
OPUS_SHA256="65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1"
# OBS's own Qt for Windows: obs-deps 2026-07-15 = Qt 6.11.1, what OBS 32.2.2's CMakePresets pins.
QT_DEPS="2026-07-15"
QT_WIN_SHA256="7c7f985711d80467bdc1795b6592275a27d5b0e5a2c7a61db1f2c1d08d6a5579"
# moc and friends run on the build machine: the official Qt 6.11.1 base for it (same version).
QT_HOST_MAC_ARCHIVE="6.11.1-0-202605090526qtbase-MacOS-MacOS_15-Clang-MacOS-MacOS_15-X86_64-ARM64.7z"
QT_HOST_MAC_SHA256="a116552ad5b6660562308e8341ce25f3c81b857ca293fb67727a9f1fcfb1fded"
QT_HOST_LINUX_ARCHIVE="6.11.1-0-202605090529qtbase-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z"
QT_HOST_LINUX_SHA256="1d6d82d765987d657d0df136fb347e98d6e29e99ef8d1cb433abf9f15c86ab6f"
# The MSVC 2022 17.14 CRT (the toolset OBS's Qt was built with) and Windows SDK 10.0.26100.
XWIN_VERSION="0.10.0"
XWIN_LINUX_SHA256="d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88"
CRT_VERSION="14.44.17.14"
SDK_VERSION="10.0.26100"

cd "$(dirname "$0")/.."
ROOT="$PWD"
OS="$(uname -s)"
sha256() { if command -v sha256sum >/dev/null; then sha256sum -c -; else shasum -a 256 -c -; fi; }
pinned() { # <checkout> <commit>
  [ "$(git -c safe.directory="*" -C "$1" rev-parse HEAD)" = "$2" ] || { echo "$1 is not at pinned commit $2" >&2; exit 1; }
}
untar7z() { if command -v bsdtar >/dev/null; then bsdtar xf "$1" -C "$2"; else tar xf "$1" -C "$2"; fi; }

# LLVM: clang-cl is clang in its MSVC driver mode, picked by the program's name.
if [ -z "${LLVM_BIN:-}" ]; then
  # clang 19 or newer: MSVC 14.44's STL headers refuse older ones.
  for d in /opt/homebrew/opt/llvm/bin /usr/lib/llvm-21/bin /usr/lib/llvm-20/bin /usr/lib/llvm-19/bin; do
    [ -x "$d/clang" ] && LLVM_BIN="$d" && break
  done
fi
mkdir -p .deps/llvm-bin
for tool in clang lld-link llvm-lib llvm-rc llvm-mt llvm-readobj; do
  src="$LLVM_BIN/$tool"
  [ -x "$src" ] || src="$(command -v "$tool" || true)"
  [ -x "$src" ] || [ "$tool" != lld-link ] || src="/opt/homebrew/opt/lld/bin/lld-link"
  [ -x "$src" ] || { echo "missing $tool (looked in $LLVM_BIN and PATH)" >&2; exit 1; }
  ln -sf "$src" ".deps/llvm-bin/$tool"
done
ln -sf "$(readlink .deps/llvm-bin/clang)" .deps/llvm-bin/clang-cl
export LLVM_BIN="$ROOT/.deps/llvm-bin"
export PATH="$LLVM_BIN:$PATH"

mkdir -p .deps
[ -d .deps/obs-studio-src ] || git clone -q --depth 1 --branch "$OBS_VERSION" https://github.com/obsproject/obs-studio.git .deps/obs-studio-src
[ -d .deps/simde ] || git clone -q --depth 1 --branch v0.8.2 https://github.com/simd-everywhere/simde.git .deps/simde
pinned .deps/obs-studio-src "$OBS_COMMIT"
pinned .deps/simde "$SIMDE_COMMIT"
mkdir -p .deps/win/lib && cd .deps/win

# xwin: the MSVC CRT and the Windows SDK.
if [ ! -d xwin/crt/include ]; then
  XWIN_BIN="$(command -v xwin || true)"
  if [ -z "$XWIN_BIN" ]; then
    [ "$OS" = Linux ] || { echo "install xwin (brew install xwin)" >&2; exit 1; }
    curl -fSL -o xwin.tar.gz "https://github.com/Jake-Shadle/xwin/releases/download/$XWIN_VERSION/xwin-$XWIN_VERSION-x86_64-unknown-linux-musl.tar.gz"
    echo "$XWIN_LINUX_SHA256  xwin.tar.gz" | sha256
    tar xzf xwin.tar.gz && rm xwin.tar.gz
    XWIN_BIN="$PWD/xwin-$XWIN_VERSION-x86_64-unknown-linux-musl/xwin"
  fi
  "$XWIN_BIN" --accept-license --cache-dir xwin-cache --arch x86_64 --crt-version "$CRT_VERSION" --sdk-version "$SDK_VERSION" --http-retry 3 \
    splat --output xwin
  rm -rf xwin-cache
fi
export XWIN="$PWD/xwin"

# OBS's release DLLs: import libraries for the plugin, and export lists for check-windows-dll.py.
if [ ! -f obs/bin/64bit/Qt6Widgets.dll ]; then
  curl -fSL -o obs-win.zip "https://github.com/obsproject/obs-studio/releases/download/${OBS_VERSION}/OBS-Studio-${OBS_VERSION}-Windows-x64.zip"
  echo "${OBS_WIN_SHA256}  obs-win.zip" | sha256
  unzip -q -o obs-win.zip 'bin/64bit/obs.dll' 'bin/64bit/obs-frontend-api.dll' 'bin/64bit/w32-pthreads.dll' \
    'bin/64bit/Qt6Core.dll' 'bin/64bit/Qt6Gui.dll' 'bin/64bit/Qt6Widgets.dll' -d obs
  rm obs-win.zip
fi
for d in obs obs-frontend-api w32-pthreads Qt6Core Qt6Gui Qt6Widgets; do
  { echo "LIBRARY $d.dll"; echo "EXPORTS"; llvm-readobj --coff-exports "obs/bin/64bit/$d.dll" | awk '/Name: /{print "  "$2}'; } > "lib/$d.def"
done
for d in obs obs-frontend-api w32-pthreads; do
  llvm-lib /nologo /machine:x64 /def:"lib/$d.def" /out:"lib/$d.lib" >/dev/null
done

# OBS's Qt (headers, import libraries, CMake packages).
if [ ! -f qt6/lib/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake ]; then
  curl -fSL -o qt6-win.zip "https://github.com/obsproject/obs-deps/releases/download/$QT_DEPS/windows-deps-qt6-$QT_DEPS-x64.zip"
  echo "${QT_WIN_SHA256}  qt6-win.zip" | sha256
  rm -rf qt6 && unzip -q -o qt6-win.zip -d qt6 -x '*.pdb' && rm qt6-win.zip
fi
# The build machine's own Qt tools (moc), same version.
if [ ! -x qt6-host/libexec/moc ]; then
  if [ "$OS" = Darwin ]; then
    archive="$QT_HOST_MAC_ARCHIVE" sum="$QT_HOST_MAC_SHA256" repo="mac_x64/desktop/qt6_6111/qt6_6111/qt.qt6.6111.clang_64"
  else
    archive="$QT_HOST_LINUX_ARCHIVE" sum="$QT_HOST_LINUX_SHA256" repo="linux_x64/desktop/qt6_6111/qt6_6111/qt.qt6.6111.linux_gcc_64"
  fi
  curl -fSL -o qt6-host.7z "https://download.qt.io/online/qtsdkrepository/$repo/$archive"
  echo "$sum  qt6-host.7z" | sha256
  rm -rf qt6-host && mkdir qt6-host && untar7z qt6-host.7z qt6-host && rm qt6-host.7z
fi

# Static libopus, built with clang-cl. Its CMake doesn't give clang-cl the per-file SSE4.1/AVX2
# flags MSVC doesn't need, so those optional paths are off (Opus picks its paths at run time).
if [ ! -f opus/lib/opus.lib ]; then
  rm -rf opus-build # a MinGW (or other generator's) build of an older checkout
  curl -fSL -o opus.tar.gz "https://downloads.xiph.org/releases/opus/opus-${OPUS_VERSION}.tar.gz"
  echo "${OPUS_SHA256}  opus.tar.gz" | sha256
  tar xzf opus.tar.gz
  cmake -S "opus-${OPUS_VERSION}" -B opus-build -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/clang-cl-xwin.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DOPUS_BUILD_SHARED_LIBRARY=OFF -DOPUS_BUILD_TESTING=OFF -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_STACK_PROTECTOR=OFF -DOPUS_FORTIFY_SOURCE=OFF \
    -DOPUS_X86_MAY_HAVE_SSE4_1=OFF -DOPUS_X86_MAY_HAVE_AVX2=OFF -DCMAKE_INSTALL_PREFIX="$PWD/opus" >/dev/null
  cmake --build opus-build >/dev/null && cmake --install opus-build >/dev/null
fi
cd "$ROOT"
# A build-win configured by an older checkout (MinGW, Makefiles) can't be reconfigured for clang-cl.
grep -qs "CMAKE_TOOLCHAIN_FILE:.*clang-cl-xwin.cmake" build-win/CMakeCache.txt || rm -rf build-win
cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/clang-cl-xwin.cmake -DCMAKE_BUILD_TYPE=Release \
  -DQT_HOST_PATH="$ROOT/.deps/win/qt6-host" -DQt6_DIR="$ROOT/.deps/win/qt6/lib/cmake/Qt6" >/dev/null
cmake --build build-win --target faders
echo "built build-win/faders.dll (+ build-win/data/obs-plugins/faders)"
