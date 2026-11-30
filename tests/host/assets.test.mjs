import test from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { mkdtemp, readFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { buildAssets } from "../../webui/build.mjs";

test("CDN release bytes match the pinned paths and SRI in firmware", async t => {
  const dir = await mkdtemp(join(tmpdir(), "wifi4g-assets-"));
  t.after(() => rm(dir, { recursive: true, force: true }));
  const { manifest, header } = await buildAssets(dir);
  const pinned = await readFile(new URL("../../firmware/components/web/ui_manifest.h", import.meta.url), "utf8");
  assert.equal(pinned.replaceAll("\r\n", "\n"), header);
  for (const item of [manifest.css, manifest.js]) {
    const bytes = await readFile(join(dir, item.path));
    assert.equal("sha384-" + createHash("sha384").update(bytes).digest("base64"), item.integrity);
    assert.match(item.path, /^releases\/0\.1\.0\//);
  }
});
