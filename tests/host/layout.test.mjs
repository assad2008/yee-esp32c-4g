import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";

test("4 MiB layout fits two aligned apps and reserves the full SMS data budget", async () => {
  const csv = await readFile(new URL("../../firmware/partitions/gateway_4m.csv", import.meta.url), "utf8");
  const entries = csv.split(/\r?\n/).filter(s => s.trim() && !s.startsWith("#")).map(line => {
    const [name, type, subtype, start, size] = line.split(",").map(v => v.trim());
    return { name, type, subtype, start: Number(start), size: Number(size) };
  });
  let end = 0x9000;
  for (const p of entries) {
    assert.equal(p.start, end);
    assert.equal(p.start % (p.type === "app" ? 0x10000 : 0x1000), 0);
    end += p.size;
  }
  assert.equal(end, 4 * 1024 * 1024);
  assert.deepEqual(entries.filter(p => p.type === "app").map(p => [p.subtype, p.size]),
    [["ota_0", 1664 * 1024], ["ota_1", 1664 * 1024]]);
  const data = entries.find(p => p.name === "smsfs");
  assert.equal(Number(data.subtype), 0x83);
  assert.equal(data.size, 640 * 1024);
});
