import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { DatabaseSync } from "node:sqlite";
import worker from "../../cloud/worker/index.mjs";
import { contentFields, contentHash } from "../../cloud/worker/codec.mjs";

const fixture = JSON.parse(await readFile(new URL("../fixtures/inbox.json", import.meta.url)));
const migration1 = await readFile(new URL("../../cloud/migrations/0001_inbox.sql", import.meta.url), "utf8");

const migration = migration1 + await readFile(new URL("../../cloud/migrations/0002_carrier_time.sql", import.meta.url), "utf8");
// Mirror D1's numbered parameters and atomic batch on a fresh SQLite database per test.
function session(t) {
  const sql = new DatabaseSync(":memory:");
  t.after(() => sql.close());
  sql.exec(migration);
  const db = {
    prepare(query) { return { bind(...args) { return { query, args }; } }; },
    async batch(statements) {
      sql.exec("BEGIN");
      try {
        const result = statements.map(({ query, args }) => {
          const bindings = Object.fromEntries(args.map((v, n) => [String(n + 1), v]));
          return { results: sql.prepare(query).all(bindings) };
        });
        sql.exec("COMMIT");
        return result;
      } catch (err) { sql.exec("ROLLBACK"); throw err; }
    },
  };
  const env = { DB: db, DEVICE_ID: fixture.device, DEVICE_TOKEN: "simulated-test-token" };
  async function post(payload, route = "", token = env.DEVICE_TOKEN, custom = {}) {
    const request = new Request("https://gateway.test/device/v1/inbox" + route, {
      method: "POST", headers: { Authorization: "Bearer " + token, "Content-Type": "application/json" },
      body: JSON.stringify(payload),
    });
    const res = await worker.fetch(request, { ...env, ...custom });
    assert.equal(res.headers.get("cache-control"), "no-store");
    return [res.status, await res.json()];
  }
  return { sql, post };
}

test("canonical content hash agrees with the architecture fixture", async () => {
  assert.equal(await contentHash(contentFields(fixture.device, fixture.message)), fixture.sha256);
});

test("device authentication, field validation and database failures", async t => {
  const { post } = session(t);
  assert.equal((await post(fixture.message, "", "another-token"))[0], 401);
  assert.equal((await post({ ...fixture.message, device_id: "another-board" }))[0], 403);
  assert.equal((await post({ ...fixture.message, received_at: "2026-02-30T00:00:00Z", time_source: "ntp" }))[0], 422);
  assert.equal((await post({ ...fixture.message, parts_received: 2 }))[0], 422);
  assert.equal((await post({ body: "a".repeat(66000) }))[0], 413);
  assert.equal((await post(fixture.message, "", "simulated-test-token", { DB: {} }))[0], 503);
});

test("lost ACK, higher version, version conflict and unchanged read status", async t => {
  const { post, sql } = session(t);
  const original = fixture.message;
  const first = await post(original);
  assert.equal(first[0], 200); assert.equal(first[1].content_hash, fixture.sha256);
  assert.deepEqual(await post(original), first);
  assert.equal((await post({ ...original, body: "different" }))[0], 409);
  const state = { message_id: original.message_id, action: "read", read: true, base_state_version: 0 };
  assert.equal((await post(state, "/state"))[1].state_version, 1);
  assert.equal((await post({ ...state, read: false }, "/state"))[0], 409);
  const higher = await post({ ...original, body: "late part", content_version: 2 });
  assert.equal(higher[1].content_version, 2);
  assert.equal((await post(original))[1].status, "stale");
  assert.equal(sql.prepare("SELECT read_state FROM inbox_messages").get().read_state, 1);
  assert.equal(sql.prepare("SELECT COUNT(*) AS n FROM inbox_messages").get().n, 1);
});

test("carrier time is independent of device time, covered by the receipt, and erased on delete", async t => {
  const { post, sql } = session(t);
  const first = { ...fixture.message, carrier_at: "2024-02-29T16:05:00Z" };
  const [status, ack] = await post(first);
  assert.equal(status, 200);
  assert.notEqual(ack.content_hash, fixture.sha256);
  assert.deepEqual(await post(first), [200, ack]);
  assert.equal(sql.prepare("SELECT received_at FROM inbox_messages").get().received_at, null);
  assert.equal(sql.prepare("SELECT carrier_at FROM inbox_messages").get().carrier_at, first.carrier_at);
  assert.equal((await post({ ...first, carrier_at: "2024-02-30T00:00:00Z" }))[0], 422);
  assert.equal((await post({ ...first, carrier_at: "2024-03-01T00:00:00Z" }))[0], 409);
  await post({ message_id: first.message_id, action: "delete" }, "/state");
  assert.equal(sql.prepare("SELECT carrier_at FROM inbox_messages").get().carrier_at, null);
});

test("migration preserves existing archives and leaves unknown carrier time empty", t => {
  const db = new DatabaseSync(":memory:");
  t.after(() => db.close());
  db.exec(migration1);
  db.prepare("INSERT INTO inbox_messages(device_id,message_id,received_at,body) VALUES(?,?,?,?)")
    .run("old", fixture.message.message_id, "2026-01-01T00:00:00Z", "old content");
  db.exec(migration.slice(migration1.length));
  assert.deepEqual({ ...db.prepare("SELECT body,received_at,carrier_at FROM inbox_messages").get() },
    { body: "old content", received_at: "2026-01-01T00:00:00Z", carrier_at: null });
});

test("a deletion received before content prevents resurrection and is idempotent", async t => {
  const { post, sql } = session(t);
  const id = fixture.message.message_id, del = { action: "delete", message_id: id };
  assert.equal((await post({ message_id: id, action: "read", read: true, base_state_version: 0 }, "/state"))[0], 409);
  const first = await post(del, "/state");
  assert.equal(first[1].status, "deleted");
  assert.deepEqual(await post(del, "/state"), first);
  assert.equal((await post(fixture.message))[1].status, "deleted");
  assert.equal(sql.prepare("SELECT body FROM inbox_messages").get().body, null);
});
