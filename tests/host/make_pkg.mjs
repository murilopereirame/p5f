// Makes a file with the header of a console package and random data.
//   node make_pkg.mjs <out> <bytes> <content id> game|patch|dlc|part|ps5
import fs from "node:fs";
import crypto from "node:crypto";
const [out, bytes, id, kind] = process.argv.slice(2);
const b = crypto.randomBytes(Number(bytes));
const inner = kind === "ps5" ? b.length - 65536 : 0;
if (kind === "ps5") {
  b.write("\x7fFIH", 0, "latin1");
  b.writeBigUInt64LE(BigInt(inner), 0x58);
}
b.write("\x7fCNT", inner, "latin1");
b.write(id.padEnd(36, "0"), inner + 0x40, "latin1");
b.writeUInt32BE(kind === "dlc" ? 0x1b : 0x1a, inner + 0x74);
b.writeUInt32BE(kind === "patch" ? 0x40000000 : 0, inner + 0x78);
b.writeBigUInt64BE(BigInt(kind === "part" ? b.length * 2 : b.length), inner + 0x430);
fs.writeFileSync(out, b);
