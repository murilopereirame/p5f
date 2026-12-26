// Makes a file with the header of a console package and random data.
//   node make_pkg.mjs <out> <bytes> <content id> game|patch|dlc|part|ps5 [<name> <version> [<icon.png>]]
// With a name it also has the table of files, with a param.sfo (PS5:
// param.json) and the icon.
import fs from "node:fs";
import crypto from "node:crypto";
const [out, bytes, id, kind, name, version, icon] = process.argv.slice(2);
const b = crypto.randomBytes(Number(bytes));
const inner = kind === "ps5" ? b.length - (icon ? 1048576 : 65536) : 0;
if (kind === "ps5") {
  b.write("\x7fFIH", 0, "latin1");
  b.writeBigUInt64LE(BigInt(inner), 0x58);
}
b.write("\x7fCNT", inner, "latin1");
b.write(id.padEnd(36, "0"), inner + 0x40, "latin1");
b.writeUInt32BE(kind === "dlc" ? 0x1b : 0x1a, inner + 0x74);
b.writeUInt32BE(kind === "patch" ? 0x40000000 : 0, inner + 0x78);
b.writeBigUInt64BE(BigInt(kind === "part" ? b.length * 2 : b.length), inner + 0x430);

function sfo(values) {
  const keys = Object.keys(values).sort();
  const head = Buffer.alloc(20 + keys.length * 16);
  const names = [], data = [];
  let k = 0, d = 0;
  keys.forEach((key, i) => {
    const text = Buffer.from(values[key] + "\0"), room = Math.ceil((text.length + 8) / 4) * 4;
    head.writeUInt16LE(k, 20 + i * 16);
    head.writeUInt16LE(0x0204, 22 + i * 16);
    head.writeUInt32LE(text.length, 24 + i * 16);
    head.writeUInt32LE(room, 28 + i * 16);
    head.writeUInt32LE(d, 32 + i * 16);
    names.push(Buffer.from(key + "\0"));
    data.push(text, Buffer.alloc(room - text.length));
    k += key.length + 1;
    d += room;
  });
  const pad = Buffer.alloc((4 - (k % 4)) % 4);
  head.write("\0PSF", 0, "latin1");
  head.writeUInt32LE(0x101, 4);
  head.writeUInt32LE(head.length, 8);
  head.writeUInt32LE(head.length + k + pad.length, 12);
  head.writeUInt32LE(keys.length, 16);
  return Buffer.concat([head, ...names, pad, ...data]);
}

if (name) {
  const files = [[0x0001, Buffer.alloc(64)]];
  if (kind === "ps5") {
    files.push([0x2000, Buffer.from(JSON.stringify({
      contentVersion: version,
      localizedParameters: { defaultLanguage: "en-US", "en-US": { titleName: name } },
    }))]);
  } else {
    files.push([0x1000, sfo({ APP_VER: version, CATEGORY: "gd", TITLE: name, VERSION: "01.00" })]);
  }
  if (icon) files.push([0x1200, fs.readFileSync(icon)]);
  let at = 0x2000;
  b.writeUInt32BE(files.length, inner + 0x10);
  b.writeUInt32BE(0x1000, inner + 0x18);
  files.forEach(([fileId, data], i) => {
    const e = inner + 0x1000 + i * 32;
    b.fill(0, e, e + 32);
    b.writeUInt32BE(fileId, e);
    b.writeUInt32BE(at, e + 16);
    b.writeUInt32BE(data.length, e + 20);
    data.copy(b, inner + at);
    at += Math.ceil(data.length / 16) * 16;
  });
}
fs.writeFileSync(out, b);
