// Plays the console's package installer: reads a package over HTTP with byte
// ranges and writes it to a file. It asks like the real one: the size, some
// small reads at the start and the end, then the file from front to back in
// long ranges, with small reads elsewhere in between.
//   node installer.mjs <url> <out>
// INSTALL_KEEPS=1: when the server is gone it asks for the same part again
// for a while, and logs from where it went on to <out>.again.
import http from "node:http";
import fs from "node:fs";
const [url, out] = process.argv.slice(2);
const agent = new http.Agent({ keepAlive: true, maxSockets: 3 });

function get(range, method = "GET", to = url) {
  return new Promise((resolve, reject) => {
    const req = http.request(to, { agent, method, headers: range ? { Range: `bytes=${range}` } : {} }, (res) => {
      const parts = [];
      res.on("data", (d) => parts.push(d));
      res.on("end", () => resolve({ status: res.statusCode, headers: res.headers, body: Buffer.concat(parts) }));
      res.on("error", reject);
    });
    req.on("error", reject);
    req.end();
  });
}
function must(ok, what) { if (!ok) { console.error(`installer: ${what}`); process.exit(1); } }

const head = await get(null, "HEAD");
const size = Number(head.headers["content-length"]);
must(head.status === 200 && head.headers["accept-ranges"] === "bytes" && size > 0, "HEAD");
must((await get(null, "GET", new URL("/other", url))).status === 404, "a wrong path must be refused");
must((await get(`${size}-`)).status === 416, "a range past the end must be refused");

const fd = fs.openSync(`${out}.tmp`, "w");
async function keep(asked) {
  for (let tries = 0; ; tries++) {
    try {
      const r = await get(asked);
      if (tries) fs.appendFileSync(`${out}.again`, `${asked}\n`);
      return r;
    } catch (e) {
      if (process.env.INSTALL_KEEPS !== "1" || tries > 300) throw e;
      await new Promise((done) => setTimeout(done, 100));
    }
  }
}
async function part(a, b, asked = `${a}-${b}`) {
  const r = await keep(asked);
  must(r.status === 206 && r.headers["content-range"] === `bytes ${a}-${b}/${size}` && r.body.length === b - a + 1, `range ${asked}: ${r.status}`);
  fs.writeSync(fd, r.body, 0, r.body.length, a);
  return r.body;
}
await part(0, 4095);
await part(size - 100, size - 1, "-100");
const STEP = 5_000_001;
for (let a = 0; a < size; a += STEP) {
  const b = Math.min(a + STEP, size) - 1;
  const look = Math.floor(Math.random() * (size - 5000));
  const [, small] = await Promise.all([part(a, b), part(look, look + 4999)]);
  must(small.length === 5000, "small read");
}
fs.closeSync(fd);
fs.renameSync(`${out}.tmp`, out);
process.exit(0);
