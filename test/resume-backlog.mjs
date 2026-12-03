// SPDX-License-Identifier: GPL-2.0-or-later
// Real plugin/libobs test: when listeners come back after a pause, the plugin sends what the hub
// doesn't hold, which the hub's listeners message says (lastSeq, the newest chunk it has):
//   - the hub kept its ring: only the pause's chunks, none it already has, and no gap
//   - the hub object hibernated while nobody listened and lost its ring (lastSeq -1): the whole
//     60 s backlog again, which a viewer joining then needs for auto-sync (a YouTube stream runs
//     ~20 s behind the plugin)
// Run after building: node test/resume-backlog.mjs
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { resolve } from "node:path";
import WebSocket from "ws";

const root = resolve(import.meta.dirname, "..");
const temp = await mkdtemp(`${tmpdir()}/faders-plugin-resume-`);
const port = Number(process.env.FADERS_RESUME_TEST_PORT || 18791);
const channel = "resume";
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const children = [];
let output = "", errors = "";
function start(command, args) {
  const child = spawn(command, args, { cwd: root, env: { ...process.env, TMPDIR: temp, TEMP: temp }, stdio: ["ignore", "pipe", "pipe"] });
  children.push(child);
  child.stdout.on("data", (data) => output += data);
  child.stderr.on("data", (data) => errors += data);
  return child;
}
async function waitFor(text, after = 0) {
  for (let i = 0; i < 300; i++) {
    if (output.indexOf(text, after) >= 0) return;
    await sleep(100);
  }
  assert.fail(`Missing ${text}\n${output}\n${errors}`);
}
async function stop(child) {
  if (child.exitCode === null && child.signalCode === null) {
    child.kill("SIGTERM");
    await once(child, "exit");
  }
}
// Listens for `ms` and returns the seqs of the chunks received (backlog and live).
async function listen(ms) {
  const ws = new WebSocket(`ws://127.0.0.1:${port}/listen/${channel}`);
  const seqs = [];
  ws.on("message", (data, isBinary) => isBinary && seqs.push(data.readUInt32LE(2)));
  await once(ws, "open");
  await sleep(ms);
  ws.close();
  await once(ws, "close");
  return seqs;
}
try {
  start(process.execPath, ["test/mock-hub.mjs", "--port", String(port)]);
  await waitFor("mock hub on");
  start(resolve(root, "build/faders-headless"), [`ws://127.0.0.1:${port}/ingest/${channel}`, "dev-token", ...["voice", "game", "music"].map((name) => `${root}/test/media/${name}.wav`), "70"]);
  await waitFor("connected to");
  await sleep(2000);

  const dupes = async () => (await (await fetch(`http://127.0.0.1:${port}/stats?channel=${channel}`)).json()).dupes;
  // Waits for the plugin to pause (nobody listening), then `ms` more.
  async function pause(ms) {
    const from = output.lastIndexOf("resuming");
    await waitFor("pausing uplink", from);
    await sleep(ms); // paused: the hub sees nothing, the plugin keeps its backlog
  }

  const first = await listen(4000);
  assert.ok(first.length > 0, `first listener got audio\n${output}`);
  const firstHeard = Math.min(...first);

  // 1. A 10 s pause, the hub keeps its ring: only the pause's chunks come up, and nothing is missing.
  await pause(10_000);
  const before = await dupes();
  const second = await listen(3000);
  const resent = (await dupes()) - before;
  assert.equal(resent, 0, `the plugin re-sent ${resent} chunks the hub already held`);
  const heard = [...new Set(second)].sort((a, b) => a - b);
  const gaps = heard.filter((s, i) => i && s !== heard[i - 1] + 1);
  assert.deepEqual(gaps, [], `the second listener is missing chunks before ${gaps.join(", ")}`);
  assert.ok(heard[0] <= firstHeard, `the hub's ring reaches back to the first listener's audio (from ${heard[0]})`);

  // 2. Another pause, and the hub object forgets (hibernated): the plugin's whole backlog again.
  await pause(10_000);
  await fetch(`http://127.0.0.1:${port}/forget`, { method: "POST", body: JSON.stringify({ channel }) });
  const third = await listen(2000);
  const oldest = Math.min(...third);
  assert.ok(third.length > 0, "third listener got audio");
  assert.ok(oldest <= firstHeard, `after the hub forgot, the plugin re-sent its whole backlog (oldest seq ${oldest}, first heard ${firstHeard})`);
  console.log(`resume-backlog: ring kept → ${second.length} chunks, 0 re-sent; ring lost → ${third.length} chunks from seq ${oldest} (first heard ${firstHeard})`);
} finally {
  await Promise.all(children.map(stop));
  await rm(temp, { recursive: true, force: true });
}
