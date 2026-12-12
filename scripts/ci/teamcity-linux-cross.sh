#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# TeamCity (Linux agent, Docker ubuntu:24.04): cross-compile faders.dll with clang-cl + xwin
# (MSVC ABI, so it links the Qt OBS ships; scripts/cross-windows.sh) and check it statically
# (exports, MSVC runtime, every OBS and Qt import exists in OBS 32.2.2's DLLs), and build the NSIS
# installer plus a zip of the plugin folder for installing by hand. This is the release build.
# With the AZURE_* signing variables set (main only, see scripts/sign-windows.sh) the DLL,
# installer and uninstaller are signed with Azure Trusted Signing.
set -euo pipefail
cd "$(dirname "$0")/../.."
# The checkout persists between builds: drop earlier versions' installers so only this one is an artifact.
rm -f faders-obs-*-windows.exe faders-obs-*-windows.zip
export DEBIAN_FRONTEND=noninteractive
# LLVM 20: the MSVC 14.44 STL headers (xwin) need clang 19 or newer; Ubuntu 24.04's default is 18.
if [ ! -x /usr/lib/llvm-20/bin/lld-link ] || ! command -v bsdtar >/dev/null; then
  apt-get update -qq
  apt-get install -y -qq --no-install-recommends clang-20 lld-20 llvm-20 cmake ninja-build git curl unzip libarchive-tools ca-certificates python3 nsis >/dev/null
fi
bash scripts/ci/sync-protocol.sh
export LLVM_BIN=/usr/lib/llvm-20/bin
sign=()
if [ -n "${AZURE_SIGNING_ACCOUNT:-}" ]; then
  command -v java >/dev/null || apt-get install -y -qq --no-install-recommends default-jre-headless >/dev/null
  sign=(-DSIGN="$PWD/scripts/sign-windows.sh")
fi
./scripts/cross-windows.sh
python3 scripts/ci/check-windows-dll.py build-win/faders.dll .deps/win/lib || { echo "##teamcity[buildProblem description='faders.dll: an export, the MSVC runtime, or an OBS or Qt import is wrong']"; exit 1; }
[ ${#sign[@]} -eq 0 ] || ./scripts/sign-windows.sh build-win/faders.dll
VERSION="${FADERS_VERSION:-$(sed -n 's/^project(faders VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)}"
# Extracted into a plugins folder (e.g. %ProgramData%\obs-studio\plugins), the zip gives the
# same layout the installer makes.
ZIP="faders-obs-$VERSION-windows.zip" python3 - <<'PY'
import os, zipfile, pathlib
with zipfile.ZipFile(os.environ["ZIP"], "w", zipfile.ZIP_DEFLATED) as z:
    z.write("build-win/faders.dll", "faders/faders.dll")  # OBS 33+
    z.write("build-win/faders.dll", "faders/bin/64bit/faders.dll")  # OBS 32
    for p in pathlib.Path("data").rglob("*"):
        if p.is_file():
            z.write(p, f"faders/data/{p.relative_to('data')}")
PY

makensis -V2 ${sign[@]+"${sign[@]}"} -DVERSION="$VERSION" -DDLL="$PWD/build-win/faders.dll" -DOUTFILE="$PWD/faders-obs-$VERSION-windows.exe" installer/windows/faders.nsi
echo "built faders-obs-$VERSION-windows.exe ($([ ${#sign[@]} -gt 0 ] && echo signed || echo unsigned))"
