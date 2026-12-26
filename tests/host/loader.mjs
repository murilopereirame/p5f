// Plays the console's payload loaders for the tests.
//   node loader.mjs elfldr <port> <dir>   takes a program and runs it
//   node loader.mjs websrv <port> <dir>   runs /hbldr?daemon=1&path=<program>
// What it started writes to <dir>/background.log, its pid is in <dir>/pids.
import net from "node:net";
import http from "node:http";
import fs from "node:fs";
import { spawn } from "node:child_process";
const [kind, port, dir] = process.argv.slice(2);
let count = 0;

function run(path) {
  const out = fs.openSync(`${dir}/background.log`, "a");
  const child = spawn(path, [], { detached: true, stdio: ["ignore", out, out] });
  fs.closeSync(out);
  fs.appendFileSync(`${dir}/pids`, `${child.pid}\n`);
  child.unref();
}

if (kind === "elfldr") {
  net.createServer({ allowHalfOpen: true }, (s) => {
    const parts = [];
    s.on("data", (d) => parts.push(d));
    s.on("error", () => {});
    s.on("end", () => {
      const path = `${dir}/payload${process.pid}-${count++}`;
      s.end();
      if (!parts.length) return;
      fs.writeFileSync(path, Buffer.concat(parts), { mode: 0o755 });
      run(path);
    });
  }).listen(port, "127.0.0.1");
} else {
  http.createServer((req, res) => {
    const u = new URL(req.url, "http://x"), ok = u.pathname === "/hbldr" && u.searchParams.get("daemon") === "1";
    if (ok) run(u.searchParams.get("path"));
    res.writeHead(ok ? 200 : 404).end();
  }).listen(port, "127.0.0.1");
}
