#!/usr/bin/env node
// SPDX-License-Identifier: GPL-2.0-or-later
// A WebSocket server that sends every client a text message as fast as it can take them, so a
// client always has a message callback in flight (test/wstest.c).
//   node test/ws-flood.mjs --port 18797
import { spawn } from "node:child_process";
import { once } from "node:events";
import { createServer } from "node:http";
import { WebSocketServer } from "ws";

const test = process.argv.includes("--test") && process.argv[process.argv.indexOf("--test") + 1];
const port = test ? 0 : Number(process.argv[process.argv.indexOf("--port") + 1]) || 18797;
const http = createServer((req, res) => res.end(req.url === "/health" ? "ok" : ""));
const wss = new WebSocketServer({ server: http });
wss.on("connection", (ws, req) => {
  ws.on("error", () => {});
  if (req.url === "/idle") {
    ws.on("message", () => ws.send("pong"));
    return;
  }
  if (req.url === "/stall") {
    ws.pause();
    return;
  }
  let n = 0;
  // A bounded batch per turn, so one slow or vanished client never holds up the others.
  const pump = () => {
    if (ws.readyState !== ws.OPEN) return;
    for (let i = 0; i < 20 && ws.bufferedAmount < 1 << 16; i++) ws.send(`{"type":"listeners","n":${n++ % 100}}`);
    setTimeout(pump, 2);
  };
  pump();
});
http.listen(port, "127.0.0.1");
await once(http, "listening");
const url = `ws://127.0.0.1:${http.address().port}`;
console.log(`ws-flood on ${url}`);
if (test) {
  try {
    const modes = ["100"];
    if (process.platform === "win32" || process.argv.includes("--idle")) modes.push("idle");
    if (process.platform === "win32") modes.push("stall");
    for (const mode of modes) {
      const target = mode === "100" ? url : url + "/" + mode;
      const child = spawn(test, [target, mode], { stdio: "inherit", timeout: mode === "stall" ? 12000 : 90000 });
      const [code] = await once(child, "exit");
      if (code !== 0) throw new Error(`WebSocket ${mode} test failed (${code ?? "timeout"})`);
    }
  } finally {
    for (const ws of wss.clients) ws.terminate();
    wss.close();
    http.close();
  }
}
