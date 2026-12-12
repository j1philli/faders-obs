# Per-platform faders · v1

## 1. Compatibility

This extends [the v1 protocol](PROTOCOL.md). No binary fields change. A plugin
without a split sends the original untagged list. Clients ignore unknown control
messages and fields. The Faders repository maintains the common protocol and the
OBS repository generates the wire examples in its split unit test.

## 2. Plugin announcement

A split replaces one fader with two stems of the same name and replaces the
residual with two residuals. All IDs are distinct unsigned bytes. Shared stems
have neither tag. Each split stem has the same nonempty `fader` identifier
(matching `^[a-z0-9_-]{1,16}$`) and one `platform`, either `twitch` or
`youtube`. Each residual has `rest: true` and a platform, without a fader ID.
Exactly one pair and one residual per platform are required.

```json
{"type":"stems","stems":[{"id":0,"name":"Voice"},{"id":1,"name":"Game"},{"id":2,"name":"Music","fader":"f2","platform":"twitch"},{"id":3,"name":"Music","fader":"f2","platform":"youtube"},{"id":4,"name":"Everything else","rest":true,"platform":"twitch"},{"id":5,"name":"Everything else","rest":true,"platform":"youtube"}]}
```

The hub drops stems for unknown platforms before checking the group. A malformed
group rejects the entire announcement. A rejected connection cannot publish audio
until it supplies a valid list. A previously buffered chunk retains its own list.
A rename follows its source immediately and takes effect on the wire at a chunk
boundary.

## 3. Plugin status

While split, `status.split` contains `youtubeTrack` (integer 1 through 6) and
`warnings`. Recognized codes are `twitch-source-not-on-track`,
`youtube-source-not-on-track`, `twitch-source-on-youtube-track`,
`youtube-source-on-twitch-track` and `youtube-track-silent`. The hub removes
unknown and duplicate codes. Omitting the split clears it.

## 4. Hub distribution

The plugin requires both accounts and a Pro or Studio plan to enable a split.
The hub counts a pair as one fader against `maxStems`. The hub collapses a split
on Free, when the fader falls outside the allowance or when catch-up would be
too short. Collapse uses the Twitch mix without tags, then applies the cap.

Listeners choose `?platform=twitch` or `?platform=youtube`. Both receive the
shared stems, both split stems and only their own residual. An omitted or unknown
platform receives the untagged Twitch mix with no YouTube stems. The same rules
apply to live and buffered chunks, including across a change of layout. Filtering
preserves original IDs and Opus packets. IDs may have gaps.

## 5. Player

Show the two sliders together, local platform first. Its default is 100%, the
other platform defaults to 0%. Both play at their chosen levels. Exclude the
other platform from the signal used to match broadcast audio. Keep wire identity
separate from saved levels. A literal name ending in a platform suffix must
remain independently adjustable.

## 6. Capacity

The plugin sends the number of faders plus three stems while split. At most 16
stems fit. The hub advertises `quality.splitMaxFaders` for the current bitrate
so the estimated per-channel buffer covers at least 45 seconds. Zero disables
splitting. Older hubs omit this field. Actual catch-up also depends on the
object's total memory budget.
