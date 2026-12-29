// Tests of the backend's web page server (src/web.c).
//   node web.mjs <port> <file with the code>
// Prints a line for each check. The queue must be empty at the start.
import fs from "node:fs";
import net from "node:net";
const [port, login] = process.argv.slice(2);
const url = `http://127.0.0.1:${port}`;
const code = fs.readFileSync(login, "utf8").split("\n")[0];
let failed = 0, cookie = "";
function check(what, good) { console.log(`${good ? "PASS" : "FAIL"}  web: ${what}`); if (!good) failed++; }
async function call(path, body, headers = {}) {
  const r = await fetch(url + path, body === undefined ? { headers: { cookie, ...headers } } :
    { method: "POST", headers: { cookie, "X-P5F": "1", ...headers }, body: typeof body === "string" ? body : JSON.stringify(body) });
  const text = await r.text();
  return { status: r.status, headers: r.headers, text, json: (() => { try { return JSON.parse(text); } catch { return null; } })() };
}
const raw = (text, half) => new Promise((resolve) => {
  let got = "";
  const s = net.connect(port, "127.0.0.1", () => { s.write(text); if (half) s.end(); });
  s.on("data", (d) => got += d).on("error", () => resolve(got)).on("close", () => resolve(got));
});
const push = (remote, install = 0) => call("/api/do", { cmd: "push", remote, size: 6, install });
async function until(what) {
  for (let i = 0; i < 100; i++) {
    const s = (await call("/api/state")).json;
    if (what(s)) return s;
    await new Promise((r) => setTimeout(r, 100));
  }
  return null;
}

check("the page", (await call("/")).text.includes("<title>P5F</title>"));
check("other sites cannot frame it", (await call("/")).headers.get("x-frame-options") === "DENY");
check("an unknown page", (await call("/../config.ini")).status === 404);
for (const p of ["/api/state", "/api/list?path=", "/api/apps", "/api/mounts"]) check(`${p} needs a login`, (await call(p)).status === 401);
check("a change needs a login", (await push("zz.txt")).status === 401);
check("a wrong cookie", (await call("/api/state", undefined, { cookie: "p5f=" + "0".repeat(32) })).status === 401);
check("an empty cookie", (await call("/api/state", undefined, { cookie: "p5f=" })).status === 401);
check("a wrong code", (await call("/api/login", { code: "x" })).status === 403);
check("a login from another site", (await call("/api/login", { code }, { "X-P5F": "" })).status === 400);
let r = await call("/api/login", { code: code.slice(0, 4) + " " + code.slice(4) });
check("the code as it is on the screen", r.status === 200);
check("the cookie is safe", /HttpOnly; SameSite=Strict/.test(r.headers.get("set-cookie")));
cookie = r.headers.get("set-cookie").split(";")[0];

r = await call("/api/state");
check("the state", r.json?.items.length === 0 && r.json.server.startsWith("127.0.0.1"));
check("it does not tell the token or the code", !r.text.includes("p2f_") && !r.text.includes(code.slice(0, 4) + " "));
r = await call("/api/list?path=");
check("the list of files", r.json?.entries.some((e) => e.name === "pkgs" && e.dir) && r.json.entries.some((e) => e.name === "zz.txt" && e.size === 6));
check("a folder", (await call("/api/list?path=pkgs")).json?.entries[0].name === "game.pkg");
check("a folder that is not there", (await call("/api/list?path=nope")).status === 502);
for (const p of ["", "..", "../x", "a/../../x", "/etc/passwd", "a//b", "a\nW\t1\tb", "a/.", "x".repeat(1100)])
  check(`refuse the path ${JSON.stringify(p.slice(0, 20))}`, (await push(p)).status === 400);
r = await call("/api/mounts");
check("the mounts", JSON.stringify(r.json?.mounts) === JSON.stringify([{ name: "default", path: "", start: true },
  { name: "Games SSD", path: "mount://Games SSD", start: false }]));
check("the list of a mount", (await call("/api/list?path=" + encodeURIComponent("mount://Games SSD"))).json?.entries[0].name === "ssd.txt");
for (const p of ["mount://", "mount://Games SSD", "mount://Games SSD/", "mount:///x", "mount://../x", "mount://a/../x"])
  check(`refuse the path ${JSON.stringify(p)}`, (await push(p)).status === 400);
check("download from a mount", (await push("mount://Games SSD/ssd.txt")).json?.ok === 1 && !!await until((s) => s.items[0]?.state === 3));
await call("/api/do", { cmd: "clear" });
check("only packages are installed", (await push("zz.txt", 1)).status === 400);
check("an unknown command", (await call("/api/do", { cmd: "quit" })).status === 400);
check("not JSON", (await call("/api/do", "{")).status === 400);

check("download a file", (await push("zz.txt")).json?.ok === 1 && !!await until((s) => s.items[0]?.state === 3));
await call("/api/do", { cmd: "clear" });
await push("big.bin"); await push("zz.txt");
let s = await until((s) => s.active);
await call("/api/do", { cmd: "toggle", id: s.items[0].id });
s = await until((s) => s.items[0].state === 2);
check("pause", !!s);
await call("/api/do", { cmd: "shift", id: s.items[0].id, dir: 1 });
check("move", (await until((s) => s.items[1]?.remote === "big.bin")) !== null);
await call("/api/do", { cmd: "cancel", id: s.items[0].id });
check("cancel", (await until((s) => s.items.length === 1)) !== null);

const after = (more) => call("/api/do", { cmd: "after", ...more });
r = await call("/api/apps");
check("the installed apps, by name", JSON.stringify(r.json?.apps) ===
  JSON.stringify([{ id: "PPSA00002", name: "Astro" }, { id: "CUSA00009", name: "CUSA00009" }, { id: "CUSA00001", name: "First Game" }]));
check("when finished: launch an app", (await after({ action: 5, title: "CUSA00001", name: "First\tGame" })).json?.ok === 1);
s = (await call("/api/state")).json;
check("the choice is in the state", s.after.action === 5 && s.after.title === "CUSA00001" && s.after.name === "First Game" && s.after_in === 0);
for (const bad of [{ action: 7 }, { action: -1 }, { action: 5, title: "../../x" }, { action: 5 }, { action: 6, item: 999 },
  { action: 6, item: s.items[0]?.id }])
  check(`refuse ${JSON.stringify(bad)}`, (await after(bad)).json?.ok === 0);
await after({ action: 0 });
check("when finished: nothing again", (await call("/api/state")).json.after.action === 0);

check("a broken request", (await raw("\r\n\r\n\r\n", true)).length === 0);
check("a request without an end", (await raw("GET / HTTP/1.1\r\nHost", true)).length === 0);
check("a head that is too long", (await raw("GET / HTTP/1.1\r\nA: " + "a".repeat(20000) + "\r\n\r\n", true)).length === 0);
check("a body that is too long", (await raw("POST /api/do HTTP/1.1\r\nX-P5F: 1\r\nContent-Length: 99999999\r\n\r\n", true)).length === 0);
check("a negative body", (await raw("POST /api/do HTTP/1.1\r\nContent-Length: -5\r\n\r\n", true)).length === 0);
check("another method", (await raw("DELETE / HTTP/1.1\r\n\r\n", true)).includes(" 405 "));
check("it still works", (await call("/api/state")).status === 200);

const old = cookie;
cookie = "";
for (let i = 0; i < 5; i++) r = await call("/api/login", { code: "00" });
r = await call("/api/login", { code });
check("many wrong codes: wait, also with the right one", r.status === 429);
check("who is logged in does not notice", (await call("/api/state", undefined, { cookie: old })).status === 200);
process.exit(failed ? 1 : 0);
