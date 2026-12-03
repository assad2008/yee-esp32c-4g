import test from "node:test";
import assert from "node:assert/strict";
import { DatabaseSync } from "node:sqlite";
import { readFile } from "node:fs/promises";
import worker from "../../cloud/worker/index.mjs";
const path = new URL("../../cloud/migrations/0001_inbox.sql", import.meta.url);
const migration1 = await readFile(path, "utf8");
const migration = migration1 + await readFile(new URL("../../cloud/migrations/0002_carrier_time.sql", import.meta.url), "utf8");
const id = "1".repeat(32),
  other = "2".repeat(32);
test("Access identity, device isolation, pagination and history mutations", async (t) => {
  const db = new DatabaseSync(":memory:");
  db.exec(migration);
  t.after(() => db.close());
  const prepare = (q) => ({
    bind(...args) {
      const values = Object.fromEntries(args.map((v, i) => [String(i + 1), v]));
      const run = () => db.prepare(q).all(values);
      return {
        run,
        all: async () => ({ results: run() }),
        first: async () => run()[0],
      };
    },
  });
  const env = {
    DB: {
      prepare,
      batch: async (statements) =>
        statements.map((s) => ({ results: s.run() })),
    },
    DEVICE_ID: "mine",
    HISTORY_HOST: "history.test",
    INGEST_HOST: "ingest.test",
    ACCESS_ISSUER: "https://lab.cloudflareaccess.com",
    ACCESS_AUD: "history-aud",
    ADMIN_EMAILS: "me@example.com",
    ASSET_BASE_URL: "https://assets.test/",
  };
  const keys = await crypto.subtle.generateKey(
    {
      name: "RSASSA-PKCS1-v1_5",
      modulusLength: 2048,
      publicExponent: new Uint8Array([1, 0, 1]),
      hash: "SHA-256",
    },
    true,
    ["sign", "verify"],
  );
  const jwk = await crypto.subtle.exportKey("jwk", keys.publicKey);
  jwk.kid = "fixture";
  t.mock.method(globalThis, "fetch", async (url) => {
    assert.equal(url, env.ACCESS_ISSUER + "/cdn-cgi/access/certs");
    return Response.json({ keys: [jwk] });
  });
  const token = async (over = {}) => {
    const encode = (o) => Buffer.from(JSON.stringify(o)).toString("base64url");
    const data =
      encode({ alg: "RS256", kid: "fixture" }) +
      "." +
      encode({
        iss: env.ACCESS_ISSUER,
        aud: [env.ACCESS_AUD],
        email: "me@example.com",
        exp: Date.now() / 1000 + 120,
        ...over,
      });
    const sig = await crypto.subtle.sign(
      "RSASSA-PKCS1-v1_5",
      keys.privateKey,
      new TextEncoder().encode(data),
    );
    return data + "." + Buffer.from(sig).toString("base64url");
  };
  const jwt = await token();
  const get = (
    path,
    auth = jwt,
    method = "GET",
    body,
    origin = "https://history.test",
  ) =>
    worker.fetch(
      new Request("https://history.test" + path, {
        method,
        headers: {
          "Cf-Access-Jwt-Assertion": auth,
          Origin: origin,
          "X-Gateway-Action": "history",
          "Content-Type": "application/json",
        },
        body: body ? JSON.stringify(body) : undefined,
      }),
      env,
    );
  const put = db.prepare(
    "INSERT INTO inbox_messages(device_id,message_id,sender,body,content_version) VALUES(?,?,'10086','Hello',1)",
  );
  put.run("mine", id);
  put.run("other", other);
  put.run("mine", "a".repeat(32));
  assert.equal((await get("/", "")).status, 401);
  assert.equal(
    (await get("/", await token({ email: "unknown@example.com" }))).status,
    403,
  );
  assert.equal((await get("/", await token({ aud: ["other"] }))).status, 401);
  assert.equal((await get("/", await token({ exp: 1 }))).status, 401);
  assert.match(await (await get("/")).text(), /data-mode=history/);
  for (const path of ["/inbox", "/inbox/" + id]) {
    assert.equal((await get(path, "")).status, 401);
    assert.match(await (await get(path)).text(), /data-mode=history/);
  }
  assert.equal((await get("/inbox/unknown")).status, 404);
  const first = await (await get("/api/v1/inbox?limit=1&offset=0")).json();
  assert.equal(first.total, 2);
  const second = await (
    await get("/api/v1/inbox?limit=1&cursor=" + first.next_cursor)
  ).json();
  assert.equal(first.items[0].id, "a".repeat(32));
  assert.equal(second.items[0].id, id);
  assert.equal(second.next_cursor, null);
  assert.equal(second.total, undefined);
  const offset = await (await get("/api/v1/inbox?limit=1&offset=1")).json();
  assert.equal(offset.items[0].id, id);
  assert.equal(offset.total, 2);
  assert.equal((await get("/api/v1/inbox/" + other)).status, 404);
  assert.equal(
    (
      await get(
        "/api/v1/inbox/" + id,
        jwt,
        "PATCH",
        { read: true, base_state_version: 0 },
        "https://elsewhere.test",
      )
    ).status,
    403,
  );
  assert.equal(
    (
      await get("/api/v1/inbox/" + id, jwt, "PATCH", {
        read: true,
        base_state_version: 0,
      })
    ).status,
    200,
  );
  assert.equal(
    (
      await get("/api/v1/inbox/" + id, jwt, "PATCH", {
        read: false,
        base_state_version: 0,
      })
    ).status,
    409,
  );
  assert.equal((await get("/api/v1/inbox/" + id, jwt, "DELETE")).status, 200);
  assert.equal((await get("/api/v1/inbox/" + id)).status, 404);
  assert.equal((await get("/device/v1/inbox")).status, 404);
});
