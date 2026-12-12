# Faders wire protocol (v1)

All binary fields little-endian. One binary WebSocket message = one chunk (500 ms of every stem).

```
offset size field
0      1    version      (1)
1      1    stemCount    number of stems in this chunk
2      4    seq          u32, increments by 1 per chunk
6      8    tsMs         f64, stream clock of the chunk's first sample
14     2    frameMs      u16, Opus frame duration (20)
16     ...  per stem:    u8 stemId
                         u16 nFrames (0 = this stem is silent for the whole chunk; nothing follows)
                         nFrames × (u16 len, len bytes raw Opus packet)
```

Opus packets are 48 kHz stereo.

Stems are identified by `stemId`. The plugin tells the hub what they are with a `stems` message before its first
chunk. A connection that sends audio without ever sending `stems` is taken for a plugin before 0.4.0 (below); one whose `stems` message was invalid has its chunks dropped until it sends a valid one. For plain layouts, names must differ ignoring case after removing C0 controls, trimming whitespace and limiting to 24 UTF-16 units. See [per-platform faders](PROTOCOL-SPLIT.md) for the tagged layout and audience rules. A stem with `nFrames = 0` counts as present and silent, so
a player never waits for it (the plugin skips encoding any stem whose chunk peaks below −60 dBFS).

Text (JSON) control messages:

| Direction        | Message                                                          | Meaning                                                       |
|------------------|------------------------------------------------------------------|---------------------------------------------------------------|
| plugin → hub     | `{"type":"stems","stems":[{"id":0,"name":"Voice"},…,{"id":3,"name":"Everything else","rest":true}]}` | The stem list: sent on connect and whenever it changes. Ids are stable while the config is unchanged; `rest` marks the residual ("everything not in another stem"). ≤ 16 stems, names ≤ 24 chars, at most one untagged `rest`. |
| plugin → hub     | `{"type":"status","streamAudio":"ok","track":1,"mixMismatch":"Mic"}` | Plugin self-checks: the track OBS streams is silent (`"silent"`), or a source is sent to Faders but isn't in the stream (`mixMismatch`, the source name; absent when fine). |
| hub → plugin     | `{"type":"listeners","n":3,"lastSeq":3592561728}` | listener count; plugin pauses uplink at 0. `lastSeq`: the newest chunk the hub holds (-1: none, e.g. its object hibernated while nobody listened). Resuming after a pause, the plugin sends the chunks after it (all it holds when -1, absent, or not one of its own) |
| hub → plugin     | `{"type":"quality","kbps":192,"maxStems":4}`                     | kbps per stem and how many stems the plan allows (not counting the `rest` stem); plan-capped. Default 128 / 3. The hub enforces `maxStems` itself (below). |
| hub → plugin     | `{"type":"update","latest":"0.3.0"}`                             | a newer plugin release is published                           |
| hub → plugin     | `{"type":"hello","channel":"Josh","plan":"free","limit":25,"twitch":true,"youtube":false}` | on connect and when plan, limit or linked platforms change. Reports who the key belongs to (display name, ≤ 60 chars), the plan (`free`, `pro` or `studio`), how many listeners it allows (`null`: no limit; otherwise the plan's: 25, 1,000 or 1,500) and which platforms are linked. Tools → Faders shows "Connected as …"; plugins before 0.4.0 ignore it |
| hub → listener   | `{"type":"stems","stems":[…],"seq":412}`                         | the channel's stem list, for chunks from `seq` on: before `backlog`, and again whenever it changes |
| hub → plugin     | `{"type":"fader-names","names":{"voice":"Mic","game":"Game","music":"Music"}}` | the portal's track names; plugins before 0.4.0 show them in OBS, 0.4.0+ ignore them |
| hub → listener   | `{"type":"fader-names","names":{…}}`                             | the first three stems by position, for extensions before 0.3 (they only know ids 0-2); before `backlog` and whenever the stems change An extension that has had no `stems` message on its connection (a hub from before it) uses this instead: the three tracks, labelled with these names, with levels saved as voice/game/music. |
| hub → listener   | `{"type":"backlog","count":120}`                                 | next `count` binary chunks are history                        |
| hub → listener   | `{"type":"live"}`                                                | following chunks are live                                     |
| hub → plugin | `{"type":"stems-result","accepted":false}` | Sent on rejection and again with `true` on recovery. A plugin may continue after a valid announcement without waiting for a response. |

**The stem allowance is enforced by the hub.** The plugin is told `maxStems` and keeps to it, but the hub does not rely on that: the list listeners get is the announced one cut to the first `maxStems` stems plus the `rest` stem, and every chunk is checked (well-formed, see Chunks) and forwarded with only the stems in that list. A chunk that is malformed, or carries nothing in the list, is dropped. When the allowance changes mid-stream (a plan change, pushed by faders-web) the list is cut, or grows back to what the plugin announced, at once.

**Every chunk keeps the list it was sent under.** Listeners play seconds behind what they receive (the sync delay, up to 45 s), so a `stems` message says which chunk it starts at (`seq`), and a listener joining gets each list still in use by the backlog just ahead of its first chunk, in order. A player ties each chunk to its list on arrival: levels are applied by the name the audio was sent under, and the panel shows the list of what is playing. A `stems` message with a `seq` at or below an earlier one replaces everything from there (a new stream clock).

**Plugins before 0.4.0** never send `stems`: they send ids 0, 1 and 2 (voice, game, music). The hub notices a connection whose first chunk arrives without an announcement and derives the list itself, `[{id:0,name:<voice>},{id:1,name:<game>},{id:2,name:<music>}]` from the portal's track names (`channels.fader_names`, default Voice/Game/Music), so current extensions see named faders. Renaming in the portal relabels them live. A 0.4.0+ plugin always announces before its first chunk on the same socket, so it is never mistaken for one.

Plugins ignore fields they don't know (they look for `"kbps"`, `"latest"`, `"n"` by name), so new fields
are safe to add.

The hub validates chunk framing and retains up to 60 seconds per channel subject to byte budgets. It filters stems by allowance and audience without decoding or changing the retained Opus packets. A backward sequence jump of more than 240 chunks starts a new clock. Overlapping reconnect backlogs keep the current clock.

**Dedicated capacity (Studio) changes nothing on the wire.** A Studio channel's plugin connects to the same `/ingest`, and its listeners to the same `/listen/<channel>`: the Worker sends them to the channel's origin and relay objects, and every message above is the same. When a plan change moves a live stream onto or off dedicated capacity, the hub closes the plugin's socket with **4012** and its listeners' with **4013** ("stream moved"); both reconnect, as they do after any close they don't know, and land where the stream now runs.

## Everything else

The plugin taps the streamed track unclamped (`allow_clipping`) and sends `track − Σ faders` as
the last stem, "Everything else": alerts, transitions, anything in no fader. With every source
in a fader it is silent and costs nothing on the wire (`nFrames = 0`). The sum of all stems is
the streamed track, sample for sample.

The residual is also an oracle: per window, the plugin correlates it with every included source.
|r| > 0.5 three windows in a row means that source's audio is in the residual. Negative: the
streamed track lacks audio the fader carries (muted or off the track for Twitch, monitor-only).
The plugin moves the source to Everything else for the session, logs it, shows it in Tools →
Faders, and reports it in the `status` message (`mixMismatch`). Positive: the stream has more of
that audio than the fader carries (captured twice, or another source plays the same sound). The
fader is right as it is, so nothing moves: the plugin logs it and warns in Tools → Faders until
the source has played without it for 3 s. That warning is not sent to the hub.

No evidence is taken while the program transition runs, nor for 1.5 s after it ends. The mixer
models a transition as a linear crossfade of the frontend's duration; where the real one differs
(Fade to Color, Slide, Swipe, a per-scene duration, the T-bar) the difference is the sources' own
audio in the remainder, which is not a mismatch. The mix stays exact throughout: that audio is in
Everything else for the length of the transition.

## Virtual mixer: libobs facts (verified with `faders-mixcheck` against libobs 32.2.2)

The plugin consumes no OBS tracks: it builds each Faders layer itself from per-source audio,
plus a residual "Everything else" layer so that Σ layers == the streamed track exactly.
`test/mixcheck.c` (CI target `faders-mixcheck`) proves the libobs behaviour this relies on; it
runs headless with synthetic tone sources and fails the build if any check fails. Findings:

- **Unclamped track.** A raw audio callback (`obs_add_raw_audio_callback`) registered with
  `audio_convert_info.allow_clipping = true` receives the track before clamping (peak 1.6 with
  two 0.8 tones), so `track − Σ layers` is exact. Needs libobs ≥ 30.0 (`allow_clipping` was
  added for OBS 30). The plugin needs OBS 32.2 or newer anyway: Tools → Faders is a Qt window built
  against the Qt 6.11 OBS 32.2 ships (`src/obs-version.h`; older OBS ships Qt 6.8 and won't load it).
- **Per-source buffers from the raw callback.** `obs_source_get_audio_mix()` returns a source's
  `audio_output_buf` pointers; inside a track-1 raw callback the buffers hold exactly what the
  mixer just summed (volume, mute, push-to-talk, sync offset, balance, track bits already
  applied: an off-track source's buffer for that track is zero). Residual over 2 tones + a
  0.5 volume: 0.0 (bit-exact). The callback runs on the audio thread right after mixing, in
  the same tick, so the buffers are stable until the next tick; hold a strong reference
  (`obs_weak_source_get_source`) per tick so a source can't be destroyed meanwhile.
- **Alignment.** Request `AUDIO_FORMAT_FLOAT_PLANAR`, 48 kHz, stereo so the callback gets the
  mixer's own buffers (no resampler). By the time raw callbacks run, libobs has already
  advanced a consumed source's `audio_ts` to the tick's end (`discard_audio`) and reset a
  scene's to 0. "Mixed from frame 0 of this tick" is therefore: `obs_source_get_audio_timestamp()`
  ≈ tick end **now** and ≈ tick start **at the previous tick** (compare with a few ns of
  tolerance: libobs computes tick times as start + frames_to_ns(total), which rounds
  differently from start-of-tick + frames_to_ns(1024)). A source's very first tick, or the tick
  after a timestamp resync, is left to the residual (≤ 21 ms). Also skip sources for which
  `obs_source_audio_pending()` is true (libobs did not mix them; their buffers are stale).
- **Gating.** `obs_source_active()` is false for a source only in a non-program scene (and for
  one in studio-mode preview: `showing` true, `active` false), yet its buffers still carry audio
  every tick (`render_order` includes every audio source), so the gate is required. Nested
  scenes need no special handling: a child's buffer is what the scene mixed, at the same
  offset. A source that appears twice in the tree is mixed once by libobs
  (`audio_is_duplicated`): count it once.
- **Transitions.** Per-source buffers do not include the crossfade; the transition applies it
  when mixing children. Model it per sample with libobs's own formula
  (`t = (sample_ts − start) / duration`, start = `os_gettime_ns()` when the transition starts,
  fade: A × (1 − t), B × t): residual −113…−119 dBFS during a 300 ms fade. Per-tick
  `obs_transition_get_time()` (video clock) gives only −34 dBFS; no model −11 dBFS. The tick in
  which `obs_transition_start()` runs can be mixed with a half-applied state: up to one tick
  (21 ms) of error, carried by the residual. Stingers: the stinger's audio is a private media
  source mixed inside the transition (`transition-stinger.c`), so it lands in Everything else by
  design (not testable headless; by code reading).
- **Mute / push-to-talk.** `obs_source_set_muted` zeroes the buffers within the tick that
  contains the mute time (all-zero from the next tick, ≤ 21 ms); push-to-talk release delay of
  200 ms shows up as silence 195–206 ms after release. The capture callback's `muted` flag
  (`obs_source_add_audio_capture_callback`) agrees to within a few ms. The plugin needs
  neither: the buffers already carry it.
- **Sync offset** (+200 ms on a source): residual stays 0; the offset is applied inside the
  source's buffering before the buffers are filled.
- **CPU.** Gating + per-sample transition gains + summing 20 sources: p50 5–14 µs, p99 33 µs,
  max 53 µs per 21 ms tick (budget 200 µs).
- **Monitor Only** sources never reach `audio_output_buf` (libobs skips them in
  `source_output_audio_data`), so they are absent from both the track and the buffers.

The mixer therefore uses `obs_source_get_audio_mix()` from the track raw callback (not the
capture-callback fallback), with the timestamp rule above for alignment and `obs_source_active`
+ track bits + `audio_pending` as the gate.

## How the mixer works

`src/mixer.c`. One raw audio callback on the track OBS streams (float planar, 48 kHz stereo,
`allow_clipping`). Per tick, for every audio input source in the collection (a snapshot the main
thread rebuilds on source create/destroy/rename/load, output-channel changes and frontend
events; the audio thread takes a strong reference per source per tick):

1. Gate: `obs_source_active()`, the source's track bits include the streamed track, not
   Monitor Only, not `obs_source_audio_pending()`, `obs_source_get_audio_timestamp()` ≈ tick end
   now and ≈ tick start at the previous tick. Anything gated out contributes nothing (if the
   stream has it, the residual carries it).
2. Gain: 1, or during a transition the per-sample crossfade (A × (1 − t), B × t with
   t = (sample_ts − start) / duration; start from the transition's `transition_start` signal,
   duration from the frontend's setting, `faders_transition_duration` headless, or learned from
   the last fade). The end of a fade is racy to observe: once the audio side reaches t ≥ 1,
   libobs copies whichever scene sits in slot A (the old one, in full, until the video thread
   swaps the slots), the swap deactivates and reactivates the new scene within one call, and
   `transition_stop` can land between the transition's audio render and our callback. So for
   ticks past the fade end, until the old scene's sources are inactive, both candidates (old
   scene in full, new scene in full) are held back and the one closer to the transition
   source's own `obs_source_get_audio_mix()` output that tick is used. That includes the tick
   on which they go inactive: the swap can land after libobs mixed the old scene in full and
   before our callback, so an old-scene source that was active the tick before stays a
   candidate for that one tick (otherwise the whole tick, ~1 fade in 40, went to Everything
   else; `faders-mixtest` case 7a forces that ordering). A source's first active tick goes to
   Everything else, except at the start of a modelled fade: libobs activates the incoming
   scene just before `transition_start`, and its sources are rendered every tick, active or
   not, so their buffers on their first active tick are that tick's. libobs may or may not
   have mixed them into it (at B × t): that depends on where the start fell, and a scene that
   has never been in the program is left out of its first tick. So their per-sample
   contribution is held back and kept when the transition's output, less the rest of the
   model, correlates with it (⟨r, c⟩ > |c|² / 2); same tick, no delay. Left to Everything
   else, that tick put up to −44 dBFS of B there (`faders-mixtest … fade-start`, case 7c,
   starts each fade just after a tick, with libobs's audio buffering off, where it is largest).
   Fixed-length transitions (stingers) are not modelled:
   their audio is the transition's own and lands in Everything else. A source on both sides, or
   appearing twice in the tree, gets gain 1 (libobs mixes it once). `faders-mixtest` case 7
   holds < −40 dBFS during a 300 ms fade.
3. Sum into its fader (`faders_fader` private setting by name; absent or "" = Everything else;
   a name that is no longer a fader = Everything else; faders past the plan's `maxStems` fold
   into Everything else). Nothing is placed by kind of source; an OBS track counts only where the
   streamer put it on a fader (every source ticked for that track plays there: see "Tracks on
   faders" below).
4. Everything else = unclamped track − Σ faders. Σ(all stems) == the streamed track exactly.
5. Oracle: per ~0.5 s window, the residual correlated with each included source's
   contribution; |r| > 0.5 three windows in a row. r < 0: the source isn't in the stream the
   way it was included (gating bug, off the track…): it is moved to Everything else for the
   session, logged, shown in Tools → Faders and reported as `mixMismatch` with the source name.
   r > 0: the stream has that audio more than once (double capture, a second source with the
   same sound): a warning in the log and in Tools → Faders, nothing moved.

Measured (test/mixtest.c, CI target `faders-mixtest`, libobs 32.2.2, Apple M3 Pro): every
fader exact and Everything else == the unassigned source (±3 %); mute and a 200 ms push-to-talk
release land on the tick; hidden / preview-only / Monitor Only / off-track sources excluded with
nothing leaking; 300 ms fade residual −72 dBFS during the fade (−154 after); sync offset +200 ms
aligned; a duplicated source counted once; two dozen sources p50 42–52 µs, p99 230–320 µs per 21 ms tick;
plan cap folds faders (hub `maxStems` 2 → 2 + Everything else on the wire); an injected
mismatch dropped after 1.3 s; a 2.5 s Fade to Color to a silent scene and back drops nothing; the same audio from a second source warned about and left on its fader.

Placement (`src/placement.c`): sources start in Everything else until placed. Nothing is
guessed: only the streamer places a source, or puts a track on a fader (below). A move is checked
against the faders as they are then: one to a fader that is gone or past the plan is refused and
changes nothing. The window's placement values (`f:<fader>`, `x:rest`, `tw:`/`yt:<fader>`) are
the ones `faders_place` takes.

Tracks on faders (`placement.h`, `track_faders` in the plugin's settings): the streamer can put
an OBS audio track (1–6) on a fader (`faders_panel_move("track:3", "f:Music")`; `x:rest` takes
it off). It's a box on that fader: every source ticked for the track plays there (state `track`,
`via_track` in the snapshot). Joining a track clears each member’s individual fader and
platform tag, including when OBS ticks a source later. Removing the whole track sends its
members to Everything else. Undo restores only the assignments changed by the original move.
A later tick in OBS is separate and has no entry in that move’s temporary journal.
Loading a collection leaves its individual assignments untouched. Explicitly removing
a track also clears any older assignments still present for its current members.

A track label requires the whole track. Moving a member out, unticking it or removing it
from OBS dissolves the group. The other members stay on that fader as individual sources.
The window asks before taking sources from other faders and excludes Everything else from
both the warning and its count. Selecting an unassigned track places the entire OBS track.

When tracks overlap, the latest placement or OBS tick determines which track gets the
shared source. The planner retires every incomplete group before saving the map. The clock
uses the largest saved stamp as a lower bound across restarts (`faders_placed_at`,
`faders_ticked_at_<t>` and `track_faders[].at`). Membership is tracked per collection.
Collection switches and shutdown do not count as removals. A split slot keeps its source.
A track containing a split source or a source beyond the mixer limit cannot be placed.

The mixer, window and debug report resolve placement with the same function
(`fdr_place_resolve`). A locked or split fader cannot take a track. A fader carrying a track
cannot be split. Tracks follow renames and retain a removed fader’s name (`deleted`).

The mixer reads placement fields together during a rebuild. If an edit is underway it
keeps the last complete snapshot and retries after the edit. Fader names and the plan
limit take effect with their matching source assignments under the mixer lock. Audio
callbacks never acquire the placement lock.

Undo (`faders_panel_move` and `faders_panel_restore`) records each changed source and
track with its previous placement, platform tag and timestamp. The journal also records
the members of any group it would restore. If a member has left the track, restore refuses
before changing any source. An individual source removed from OBS is skipped and restore
returns false. The window keeps the journals and restores the
last move's in reverse. Renaming a fader (from the window or a script) rewrites them; removing one,
or splitting one, forgets a move that would put something back on it. `faders_place` and
`faders_assign` run on the UI thread, like the window's moves.
