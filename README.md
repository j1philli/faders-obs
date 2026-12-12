# Faders

A plugin for [OBS Studio](https://obsproject.com). Faders isn't affiliated with or endorsed by the OBS Project.

Sends your audio as separate layers (faders) to the Faders hub so viewers can mix them: by
default **Voice**, **Game** and **Music**, named and numbered as you like (your plan sets how
many), plus **Everything else** (whatever is on your stream but in no fader: alerts,
transitions). Your Twitch stream is not touched.

**Get it:** download the installer from [faders.tv/streamers](https://faders.tv/streamers/) or the
[latest release](https://github.com/j1philli/faders-obs/releases/latest), and get your key from the
[Faders portal](https://faders.tv/portal/). Setup guide: [faders.tv/docs/streamer-setup](https://faders.tv/docs/streamer-setup/).

- **Tools → Faders** opens the Faders window (Qt Widgets, `src/ui/`).
  - **The window:**
    - Its own window, not a dock. Parented to OBS's main window, never modal, with Close and no OK or Cancel: every change applies at once.
    - At least 880 × 600. It remembers where it was.
    - On the first start after installing it opens once, on the faders: every source starts in Everything else. Settings is open while there's no key.
  - **Top to bottom:**
    - A one-line status bar: connected as which channel, LIVE, how many viewers are mixing, the plan, faders used. Or what's wrong and how to fix it.
    - **Settings** opens **Send audio to Faders** (on/off), **Plugin key** (with a link to the portal) and **Only connect while I'm live**.
    - A thin callout for each problem with the stream, and for an available update.
  - **Sources and lanes:**
    - On the left, **Sources**: every audio source, searchable by name or scene. **Show** picks **Sources** (the default), **Tracks** (OBS's audio tracks 1–6; open one to see the sources ticked for it, with the stream's track marked, or Twitch's and YouTube's when a fader is split) or **All** (sources first, then the tracks), or narrows the sources to On faders or Everything else.
    - Move a whole track with a number key, **Move to…** or a drag. A border labelled **Track 3**, for example, groups its sources on the fader. Faders asks before moving sources from other faders. Sources in **Everything else** move without a warning. The ✕ on the track label moves all its sources to **Everything else**. Use **Undo** to recover the assignments changed by the original move. Sources added to the track later in OBS go to **Everything else** when you undo that move.
    - Move one source out, remove it from OBS or untick it for that track and the border disappears. The remaining sources stay on the same fader individually. The same thing happens if another track takes a shared source. **Undo** restores the group after a move. To group the whole track again, choose it from **Tracks**. Locked faders and faders split by platform can’t take a track. A source under a track moves like anywhere else. Sources, Tracks or All is kept with the window, across OBS restarts; a status filter is for now.
    - On the right, a lane per fader: number, name, how many sources, a live meter and a ⋯ menu (rename, reorder, clear, remove, two sources: one per platform). The lane's sources are chips, each with its own meter line. **Clear** moves all the fader’s sources to **Everything else** and takes its tracks off, keeping the fader and its settings. **Undo** restores them together.
    - **Everything else** sits below the faders.
    - Faders past the plan are grouped as locked, with the plan that opens them.
  - **Moving sources:**
    - Drag chips or Sources rows onto a lane.
    - Or select (click, Ctrl/⌘ or Shift click, Space, Ctrl/⌘+A) and press 1–9 for a fader, or 0 or Delete for Everything else. **Move to…** does the same.
    - Above the faders, **Move to…**, **To Everything else**, **Deselect** and **Undo** (Ctrl/⌘+Z) stay in place. **Deselect** leaves every source where it is. The line below the buttons shows the selection and the last move, or explains why a move was refused.
  - **The footer:** the version, links, **Debug info…** and **Close**.
  - **Debug info…:**
    - A preview of exactly what would be shared, with switches for source and channel names and for the recent plugin log (both on by default).
    - **Copy to clipboard**, **Save to file…**, or **Email hello@faders.tv…** (copies, then opens a draft to paste into). The same bytes every way.
    - Nothing is uploaded. If the plugin key or stream key would be in it, there is no report (fail closed).
  - **Keyboard and assistive tech:**
    - Everything works from the keyboard.
    - For screen readers, chips are selectable list items, lane headers are buttons that open and close, and every move is announced.
    - The window follows OBS's theme (Yami, Grey, Light) and keeps its colours readable in each. It works on HiDPI screens.
  - **Meters:** polled about 16 times a second while the window is visible and not minimized. A lane's meter shows what its layer sends; a chip's shows its source, for the chips on screen.
- **Placement** (`src/placement.h`):
  - Sources start in Everything else until placed. Nothing is guessed: only you place a source, or put an OBS track on a fader (below).
  - A move is checked against the faders as they are now: one to a fader that is gone or past the plan is refused, and the window says why.
  - A duplicated source keeps the original's fader (OBS copies its private settings).
  - The window reads the plugin again after each change (at most once a frame) and when audio inputs are created, renamed or removed (at most every 250 ms).
- **Scripting:**
  - Placement: `faders_assign`, `faders_place`, `faders_placement`.
  - The window's own model: `faders_panel` (a JSON snapshot), `faders_panel_move` (with a journal for Undo) and `faders_panel_restore`, `faders_panel_set_faders`, `faders_panel_set_split`, `faders_panel_set`, `faders_panel_levels` / `_watch` / `_source_levels`, and `faders_debug_report`. The headless tests drive the plugin through these.
- **The hub:** `wss://hub.faders.tv/ingest` (the key identifies the channel). Tests point the plugin elsewhere with the `faders_configure` procedure.
- **The virtual mixer** (`src/mixer.c`): the plugin mixes each fader
  itself from the sources' own audio (what OBS already applied: volume, mute, push-to-talk,
  sync offset, scene visibility, transitions) and sends Everything else = the streamed track
  minus the faders, so what viewers hear adds up to the stream exactly. Needs stereo 48 kHz
  OBS audio (else the plugin doesn't run and says so). Assignments live with each
  source (private setting `faders_fader`), so they travel with the scene collection. A source
  whose audio turns up in Everything else although it was included (an oracle on the residual)
  is moved there for the session and reported.
- **Tools → Faders** shows the installed version at the bottom. OBS 32+ also shows it in **Tools → Plugin Manager** (`data/manifest.json`,
  written from the project version by CMake).
- Stereo Opus at 128 kbps per layer (at least Twitch's ~160 kbps stereo AAC), 20 ms frames,
  500 ms chunks (`PROTOCOL.md`); a layer that is silent for a chunk costs nothing. About
  128 kbps per layer of upload (less for quiet layers),
  and **0 while nobody is listening**: the hub tells the plugin its listener count, the
  plugin keeps a 60 s backlog and replays it when the first listener arrives.
- The key goes in an `Authorization: Bearer` header. Reconnects back off 1 s → 30 s; a key the
  hub refuses (HTTP 401/403) is retried every 5 minutes, and the window says the key wasn't
  accepted. Pasting a new key reconnects straight away. Status shows in Tools → Faders and
  the OBS log (`[faders]`). The hub's `hello` names the channel and plan; the window remembers
  them for that key, so it can say "Connects as …" while offline.
- Heartbeat: pings the hub every 20 s and reconnects after 60 s without a reply, so a connection
  silently dropped by a router or proxy recovers on its own.
- When the hub reports a newer release, **Tools → Faders** shows "Faders X.Y.Z is available" with a link
  to the download page. The plugin never updates itself.
- Scriptable, on the global proc handler: `faders_configure(server, key, faders, only_live)`
  (`faders` = "Voice,Game,Music,Discord"), `faders_assign(source, fader, out ok, out error)`
  (a fader name or "" for Everything else; checked like a pick in the window),
  `faders_place(source, value, out ok, out error)` (`f:<fader>`, `x:rest`),
  `faders_placement(source, out saved, out effective, out state)`, `faders_watch_stream_track(track)`,
  `faders_transition_duration(ms)`, `faders_rebuild()`, `faders_status(out status)` and
  `faders_mixer_stats(out json)` (levels per fader and residual, gate decisions, timing).

## One plugin, two platforms

Everything is shared code except the WebSocket transport (`src/ws.h`): C for the plugin, and
Qt/C++ for Tools → Faders' window (`src/ui/`, against the Qt inside OBS):

| | macOS | Windows |
|---|---|---|
| Transport | `ws-apple.m` (NSURLSessionWebSocketTask) | `ws-win.c` (WinHTTP WebSocket API) |
| Shared | `plugin-main.c` (settings, Tools menu, events), `uplink.c` (capture, Opus, chunks, backlog, reconnect) | same |
| Output | `faders.plugin` bundle | `faders.dll` + `data/` |
| libobs | links OBS.app frameworks | import libs generated from the release DLLs |

## Install

Needs OBS 32.2 or newer (Tools → Faders is a Qt window built against the Qt 6.11 that OBS 32.2
ships). An older OBS can't load it: its log says the faders module failed to load (Qt 6.8 lacks
what the plugin uses), or, if it gets that far, the plugin logs that it needs OBS 32.2. Download the installer for your platform from the
[latest release](https://github.com/j1philli/faders-obs/releases/latest) and run it, then restart
OBS and open **Tools → Faders**:

- **macOS 13+** (Apple silicon and Intel): `faders-obs-<version>-macos.pkg`. Installs for your
  user into `~/Library/Application Support/obs-studio/plugins`. Signed with a Developer ID and
  notarized by Apple.
- **Windows 10/11 x64**: `faders-obs-<version>-windows.exe`. Installs into
  `%ProgramData%\obs-studio\plugins\faders` by default; for portable OBS 33, pick
  `<OBS folder>\plugins` on the folder page instead (an upgrade reuses the last folder, and moving
  removes the old copy). Setup and uninstall wait for OBS to close. Uninstall from Settings →
  Apps. The DLL is placed
  both where OBS 33 looks (`faders\faders.dll`) and where OBS 32 looks (`faders\bin\64bit\`), so
  one installer works with both and OBS 33 doesn't flag it as a legacy plugin. The plugin DLL,
  installer and uninstaller are code-signed (Azure Trusted Signing).
- **Zips**, to install by hand (portable OBS, scripted setups): `faders-obs-<version>-windows.zip`
  holds a `faders` folder to extract into `%ProgramData%\obs-studio\plugins` (or
  `<OBS folder>\plugins` for portable OBS 33); `faders-obs-<version>-macos.zip` holds
  `faders.plugin` (signed and notarized) for `~/Library/Application Support/obs-studio/plugins`.
  Close OBS first; remove the folder to uninstall.

## Build (macOS)

```sh
./scripts/fetch-deps.sh     # OBS 32.2.2 (Apple + Intel releases), matching headers, SIMDe, static libopus, OBS's Qt
./scripts/build-macos.sh    # universal build/faders.plugin (+ arm64 headless test host); FADERS_INTEL=0 for arm64 only
./scripts/install-macos.sh  # → ~/Library/Application Support/obs-studio/plugins
./scripts/package-macos.sh  # → faders-obs-<version>-macos.pkg (signs/notarizes when MACOS_* are set; see the script)
```

The window links OBS's own Qt (obs-deps `2026-07-15`, Qt 6.11.1, `.deps/qt6-mac`); the plugin
never ships Qt, it resolves to the copy inside OBS.app. Its tests (`test/qt`, Qt Test on the
offscreen platform) build against the official Qt 6.11.1 base in `.deps/qt6-test`, since OBS's
Qt has no QtTest:

```sh
cmake -S test/qt -B build-qt -DCMAKE_PREFIX_PATH="$PWD/.deps/qt6-test" && cmake --build build-qt
ctest --test-dir build-qt --output-on-failure
```

## Build (Windows x64)

OBS's Qt is built with MSVC, so the plugin must be MSVC-ABI: MinGW can't link it.

Cross-compiling from macOS or Linux (how releases are built): `./scripts/cross-windows.sh` builds
`build-win/faders.dll` with clang-cl and lld-link against the MSVC CRT and Windows SDK fetched by
[xwin](https://github.com/Jake-Shadle/xwin) (Microsoft's license, accepted by the script), OBS's
Qt for Windows, and the official Qt base for the build machine's `moc`. Needs clang, lld and llvm
(`brew install llvm lld xwin` on macOS). `scripts/ci/check-windows-dll.py` then checks its exports,
that it's MSVC-ABI, and that every OBS and Qt symbol it imports exists in OBS 32.2.2's DLLs.

Natively, from a "Developer PowerShell for VS 2022" (not run in CI):

```powershell
.\scripts\fetch-deps-windows.ps1              # OBS 32.2.2 DLLs → .lib, OBS's Qt, headers, static opus
cmake -S . -B build -A x64; cmake --build build --config Release --target faders
.\scripts\install-windows.ps1                 # (as admin) → %ProgramData%\obs-studio\plugins\faders
```

Installer: `makensis -DVERSION=0.6.0 -DDLL=<path>/faders.dll -DOUTFILE=<path>/faders-obs-0.6.0-windows.exe installer/windows/faders.nsi`
(NSIS 3, on Windows or Linux). The installer art in `installer/` is generated from the Faders
brand kit.

CI runs on TeamCity (`scripts/ci/`): `teamcity-macos.sh` builds natively, runs the end-to-end
test below against `test/mock-hub.mjs` and packages (`.pkg` + zip; on `main` also Developer ID
signed and notarized). `teamcity-linux-cross.sh` (in `ubuntu:24.04`) cross-builds the Windows
release with clang-cl and xwin, checks the DLL statically and builds the `.exe` installer and zip; on `main`
it signs the DLL, installer and uninstaller with Azure Trusted Signing (`scripts/sign-windows.sh`).
The signed `main` builds become a draft GitHub release, which is published by hand.

## Test without the OBS GUI

### Windows x64

From an x64 Developer PowerShell with Git for Windows, clang-cl, Ninja and CMake 3.24+ on PATH,
run the dependency step once. For the UI suite, point `-QtTestRoot` at an
official Qt 6.11.1 MSVC x64 installation with Qt Test and the offscreen plugin.
OBS's bundled Qt builds the plugin but does not include Qt Test.

```powershell
powershell -NoProfile -File .\scripts\fetch-deps-windows.ps1
.\scripts\test-windows.ps1 -QtTestRoot C:\Qt\6.11.1\msvc2022_64
```

The runner builds both suites in `build-win-tests`, fails if either suite has no
tests, and runs CTest with an isolated libobs runtime and offscreen Qt. No OBS
installation, admin rights or profile setup is needed for the tests. Git keeps the
byte-compared fixtures in LF format even with `core.autocrlf=true`.

For cached dependencies, pass `-Deps` with the same layout as `.deps` and optionally
`-ObsRoot` for the extracted OBS release. The default Qt Test root is `<Deps>\qt6-test`.
With a portable LLVM and xwin SDK, set `LLVM_BIN` and `XWIN` and pass
`-ToolchainFile .\cmake\clang-cl-xwin.cmake`. The release cross-build keeps tests off.
For a plugin-only native build use `-DBUILD_TESTING=OFF`.

### macOS

After the build, run `ctest --test-dir build --output-on-failure --no-tests=error`
for the registered tests, including the panel migrations and native wire examples.
Run the separate Qt suite as shown in the macOS build section.

### Additional transport checks

After `npm ci`, run `node test/ws-flood.mjs --test build/faders-wstest` for 100
connection and shutdown cycles. On Windows, pass the built
`build-win-tests/plugin/faders-wstest.exe` from the native runner instead. The transport test starts its own
loopback server and fails on a timeout or a callback that outlives the socket.
On Windows this same command also checks that a connection can sit idle for
60 seconds, receive an echo, and cancel pending reads and a blocked send.
Run it on Windows before releasing a transport change. To include the idle
check on macOS, append `--idle`.

The hub and plugin both read the name pairs in `.protocol/fixtures/name-pairs.tsv`.
When updating Unicode, regenerate the locale-independent lowercase table with
the hub's pinned Node version using `node scripts/lowercase.mjs > src/lowercase.inc`.
Run the timeline test and the cross-repository protocol check after an update.

The [wire protocol](PROTOCOL.md), [split rules](PROTOCOL-SPLIT.md) and test vectors live in
[faders-protocol](https://github.com/j1philli/faders-protocol). CI fetches the latest
`main` on every build and records the commit in `.protocol/REVISION`. Run
`bash scripts/ci/sync-protocol.sh` to refresh locally, or pass a full commit SHA
to replay a build. Local build helpers fetch missing files and reuse the snapshot.
Run sync before running CTest directly on a fresh checkout. The installed plugin
never downloads this data. The timeline test compares the production serializer's
output byte for byte with the shared audio chunk.

`test/mock-hub.mjs` is a small stand-in for the Faders hub (same protocol, see `PROTOCOL.md`):

```sh
npm ci && node test/mock-hub.mjs &                       # ws://127.0.0.1:8787, key "dev-token"
build/faders-headless ws://127.0.0.1:8787/ingest/ci_channel dev-token \
  test/media/voice.wav test/media/game.wav test/media/music.wav 40 &
node test/plugin-listener.mjs --channel ci_channel --seconds 20   # PASS/FAIL
```

### Headless host

`build/faders-headless` runs real libobs, plays three WAVs as sources on the streamed track,
loads the plugin and configures it through its procedures. `build/faders-mixtest <server> <key>`
does the same with tone sources and checks every mixing case (`PROTOCOL.md`, "How the mixer
works"); `build/faders-mixcheck` proves the libobs facts it relies on, without the plugin:

```sh
build/faders-headless ws://localhost:8787/ingest/<channel> <fdr_live_key> \
  test/media/voice.wav test/media/game.wav test/media/music.wav 60
```

Verified: wrong key → "server rejected connection (HTTP 401)" with backoff; correct key →
pauses at 0 listeners, resumes and replays backlog on the first listener; Chrome decodes every
frame and each decoded layer correlates 0.97–0.997 with its own source and ≤0.37 with the others.

## Tested

0.2.0 (the tracks version) was tested end to end by hand in the OBS app (installer, **Tools → Faders**,
streaming, listening on faders.tv) on:

- **macOS** on Apple silicon
- **Windows** x64

### Not tested yet

Bug reports are welcome (GitHub issues, or the Faders Discord: discord.gg/TA7Xd8CEAz).

- **0.4.0's mixer in the OBS app:** the virtual mixer passes its matrix in headless libobs
  (`faders-mixtest`) and cross-builds for Windows, but Tools → Faders, studio mode and
  stingers haven't been clicked through in the OBS app yet.

- **Intel Macs:** the universal build links each architecture against its own OBS release, but
  the x86_64 half hasn't been run yet (no Intel Mac / Rosetta in CI).
- **Linux:** not supported yet. It needs a libcurl transport (`src/ws-curl.c`); everything else
  is shared.

## License

GPL-2.0-or-later (see `LICENSE`), the same as OBS Studio, which this plugin links against.
Bundled: Opus (BSD-3-Clause). The Faders hub, website and browser extension are separate
programs that talk to this plugin over the network protocol in `PROTOCOL.md`.

Update notice regression test (after building): `node test/update-notice.mjs`. It checks that the hub's "newer release" notice is saved locally, so Tools → Faders shows it after the stream ends, and that a malformed version is ignored.

Resume regression test (after building): `node test/resume-backlog.mjs`. It pauses the uplink (no listeners) twice. With the hub's ring kept, the plugin must send only the chunks after the newest one the hub holds (`lastSeq` in its listeners message), with none re-sent and no gap. With the ring forgotten, as a hibernated hub object loses it, the next listener must get the plugin's whole backlog from before the pause, which auto-sync needs to find a YouTube stream's delay.
