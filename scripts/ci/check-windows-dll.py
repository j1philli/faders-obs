#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Static checks for faders.dll: exports exactly what libobs looks up, and every symbol it imports
# from OBS's own DLLs exists in the real OBS release: obs.dll, obs-frontend-api.dll,
# w32-pthreads.dll and, for Tools → Faders' window, Qt6Core/Qt6Gui/Qt6Widgets.dll.
#
# The window is Qt, linked against the Qt OBS ships (MSVC-built), so the DLL must be MSVC-ABI:
# it imports the MSVC runtime OBS itself uses (vcruntime140.dll) and nothing from MinGW. Its Qt
# imports are checked against OBS 32.2's Qt 6.11 DLLs, the oldest OBS the plugin supports.
#   check-windows-dll.py <faders.dll> <dir with obs.def, …, Qt6Widgets.def>
import glob, re, shutil, subprocess, sys

dll, libdir = sys.argv[1], sys.argv[2]
readobj = (shutil.which("llvm-readobj") or next(iter(sorted(glob.glob("/usr/lib/llvm-*/bin/llvm-readobj"), reverse=True)), None)
           or "/opt/homebrew/opt/llvm/bin/llvm-readobj")
run = lambda *a: subprocess.run([readobj, *a, dll], capture_output=True, text=True, check=True).stdout

exports = sorted(re.findall(r"Name: (\S+)", run("--coff-exports")))
expected = sorted(["obs_module_load", "obs_module_unload", "obs_module_set_pointer", "obs_module_ver",
                   "obs_module_set_locale", "obs_module_free_locale", "obs_module_get_string", "obs_module_description"])
problems = [] if exports == expected else [f"exports {exports}, expected {expected}"]

machine = re.search(r"Arch: (\S+)", run("--file-headers"))
if not machine or machine.group(1) != "x86_64":
    problems.append(f"not an x64 DLL ({machine.group(1) if machine else 'unknown'})")

imports, current = {}, None
for line in run("--coff-imports").splitlines():
    m = re.match(r"\s*Name: (\S+\.dll)", line, re.I)
    if m:
        current = m.group(1).lower(); imports.setdefault(current, set()); continue
    m = re.match(r"\s*Symbol: (\S+)", line)
    if m and current:
        imports[current].add(m.group(1))

def available(name):
    try:
        have = {l.strip() for l in open(f"{libdir}/{name}.def") if l.startswith("  ")}
    except FileNotFoundError:
        problems.append(f"{libdir}/{name}.def is missing: can't check {name}.dll imports against OBS's release")
        return set()
    if not have:
        problems.append(f"{libdir}/{name}.def lists no exports: can't check {name}.dll imports against OBS's release")
    return have

qt = ("Qt6Core", "Qt6Gui", "Qt6Widgets")
for name in ("obs", "obs-frontend-api", "w32-pthreads") + qt:
    have = available(name)
    used = imports.get(f"{name.lower()}.dll", set())
    missing = sorted(used - have)
    print(f"{name}.dll: {len(used)} symbols used, missing: {missing or 'none'}")
    if missing: problems.append(f"{name}.dll lacks {missing}")

# The window: Qt Widgets, from OBS's own Qt.
if "qt6widgets.dll" not in imports:
    problems.append("doesn't import Qt6Widgets.dll: Tools → Faders' window isn't in this build")
# MSVC ABI: the C++ runtime OBS ships (obs64.exe imports vcruntime140.dll itself), never MinGW's.
if "vcruntime140.dll" not in imports:
    problems.append("doesn't import vcruntime140.dll: not an MSVC-ABI build, so it can't use OBS's Qt")
mingw = sorted(d for d in imports if d.startswith(("libgcc", "libstdc++", "libwinpthread")) or d == "msvcrt.dll")
if mingw:
    problems.append(f"MinGW runtime imports {mingw}: OBS's Qt is MSVC-built")

# advapi32: Windows's registry API (the debug report reads the OS display version and CPU name); a
# system DLL on every Windows, like kernel32 and winhttp, and the others here that Qt's headers can
# pull in. The MSVC runtime: vcruntime140(_1) and msvcp140 come with OBS (its own Qt needs them).
allowed = {"kernel32.dll", "advapi32.dll", "winhttp.dll", "user32.dll", "gdi32.dll", "shell32.dll", "ole32.dll", "oleaut32.dll",
           "dwmapi.dll", "uxtheme.dll", "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll",
           "obs.dll", "obs-frontend-api.dll", "w32-pthreads.dll"} | {f"{q.lower()}.dll" for q in qt}
extra = sorted(d for d in imports if d not in allowed and not d.startswith("api-ms-win-crt-") and d not in mingw)
if extra: problems.append(f"unexpected DLL dependencies (would need shipping): {extra}")
print("imports:", ", ".join(sorted(imports)))
print("exports:", ", ".join(exports))
if problems:
    print("FAIL:", *problems, sep="\n  "); sys.exit(1)
print("PASS")
