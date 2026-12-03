import { ApiError, validId } from "./codec.mjs";
import { updateInboxState } from "./inbox.mjs";
import manifest from "./ui-manifest.mjs";

let jwks = { issuer: "", until: 0, keys: [] };
function decode(part) {
  const bin = atob(part.replaceAll("-", "+").replaceAll("_", "/"));
  return Uint8Array.from(bin, (ch) => ch.charCodeAt(0));
}
export async function authorize(request, env) {
  const issuer = env.ACCESS_ISSUER,
    audience = env.ACCESS_AUD;
  if (
    !/^https:\/\/[a-z0-9-]+\.cloudflareaccess\.com$/.test(issuer || "") ||
    !audience ||
    !env.ADMIN_EMAILS ||
    !env.DEVICE_ID
  )
    throw new ApiError(503, "HISTORY_NOT_CONFIGURED");
  const token = request.headers.get("Cf-Access-Jwt-Assertion") || "";
  if (token.length > 16000) throw new ApiError(401, "INVALID_IDENTITY");
  try {
    const parts = token.split(".");
    if (parts.length !== 3) throw Error();
    const json = (part) => JSON.parse(new TextDecoder().decode(decode(part)));
    const head = json(parts[0]),
      claims = json(parts[1]),
      now = Date.now() / 1000;
    if (
      head.alg !== "RS256" ||
      typeof head.kid !== "string" ||
      claims.iss !== issuer ||
      ![].concat(claims.aud || []).includes(audience) ||
      !Number.isFinite(claims.exp) ||
      claims.exp <= now ||
      (claims.nbf !== undefined &&
        (!Number.isFinite(claims.nbf) || claims.nbf > now)) ||
      typeof claims.email !== "string"
    )
      throw Error();
    if (jwks.issuer !== issuer || jwks.until < now) {
      const res = await fetch(issuer + "/cdn-cgi/access/certs", {
        redirect: "manual",
      });
      if (!res.ok) throw Error();
      jwks = { issuer, until: now + 300, keys: (await res.json()).keys };
    }
    const jwk = jwks.keys.find((k) => k.kid === head.kid && k.kty === "RSA");
    if (!jwk) throw Error();
    const key = await crypto.subtle.importKey(
      "jwk",
      jwk,
      { name: "RSASSA-PKCS1-v1_5", hash: "SHA-256" },
      false,
      ["verify"],
    );
    if (
      !(await crypto.subtle.verify(
        "RSASSA-PKCS1-v1_5",
        key,
        decode(parts[2]),
        new TextEncoder().encode(parts.slice(0, 2).join(".")),
      ))
    )
      throw Error();
    if (
      !env.ADMIN_EMAILS.toLowerCase()
        .split(",")
        .map((v) => v.trim())
        .includes(claims.email.toLowerCase())
    )
      throw new ApiError(403, "DEVICE_FORBIDDEN");
  } catch (err) {
    if (err instanceof ApiError) throw err;
    throw new ApiError(401, "INVALID_IDENTITY");
  }
}
function assets(base) {
  let u;
  try {
    u = new URL(base);
  } catch {
    throw new ApiError(503, "HISTORY_ASSETS_REQUIRED");
  }
  if (
    u.protocol !== "https:" ||
    u.username ||
    u.password ||
    u.search ||
    u.hash ||
    !/^https:\/\/[a-z0-9.-]+(?::\d+)?\/[a-z0-9._/-]*$/i.test(base) ||
    !base.endsWith("/")
  )
    throw new ApiError(503, "HISTORY_ASSETS_REQUIRED");
  return base;
}
export async function history(request, env, readJson) {
  await authorize(request, env);
  const url = new URL(request.url),
    path = url.pathname,
    method = request.method;
  const headers = {
    "Cache-Control": "no-store",
    "Referrer-Policy": "no-referrer",
    "X-Content-Type-Options": "nosniff",
  };
  const isPage = path === "/" || path === "/inbox" ||
    (path.startsWith("/inbox/") && validId(path.slice("/inbox/".length)));
  if (isPage && method === "GET") {
    const base = assets(env.ASSET_BASE_URL),
      origin = new URL(base).origin;
    return new Response(
      '<!doctype html><html lang="zh-CN"><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>云端收件历史</title>' +
        '<link rel=stylesheet crossorigin=anonymous href="' +
        base +
        manifest.css.path +
        '" integrity="' +
        manifest.css.integrity +
        '">' +
        '<div id=app data-mode=history>正在载入收件历史…</div><script defer crossorigin=anonymous src="' +
        base +
        manifest.js.path +
        '" integrity="' +
        manifest.js.integrity +
        '"></script></html>',
      {
        headers: {
          ...headers,
          "Content-Type": "text/html; charset=utf-8",
          "Content-Security-Policy":
            "default-src 'none'; script-src " +
            origin +
            "; style-src " +
            origin +
            "; connect-src 'self'; base-uri 'none'; frame-ancestors 'none'",
        },
      },
    );
  }
  const db = env.DB,
    device = env.DEVICE_ID;
  const fields =
    "message_id AS id,sender,read_state AS read,state_version,received_at,time_source,carrier_at,assembly_state,parts_total,parts_received";
  if (path === "/api/v1/inbox" && method === "GET") {
    const limit = Number(url.searchParams.get("limit") || 20),
      offset = Number(url.searchParams.get("offset") || 0),
      cursor = Number(
        url.searchParams.get("cursor") || Number.MAX_SAFE_INTEGER,
      );
    if (
      !Number.isInteger(limit) ||
      limit < 1 ||
      limit > 50 ||
      !Number.isSafeInteger(offset) ||
      offset < 0 ||
      !Number.isSafeInteger(cursor) ||
      cursor < 1
    )
      throw new ApiError(422, "INVALID_PAGE");
    const unread = url.searchParams.get("unread") === "true",
      from = url.searchParams.get("from") || "",
      withTotal = url.searchParams.has("offset");
    const where =
      "device_id=?1 AND deleted_at IS NULL AND archive_seq<?2 AND (?3=0 OR read_state=0) AND (?4='' OR sender=?4)";
    const statements = [
      db
        .prepare(
          "SELECT archive_seq," +
            fields +
            ",substr(body,1,80) AS excerpt FROM inbox_messages WHERE " +
            where +
            " ORDER BY archive_seq DESC LIMIT ?5 OFFSET ?6",
        )
        .bind(device, cursor, +unread, from, limit + 1, offset),
    ];
    if (withTotal)
      statements.push(
        db
          .prepare(
            "SELECT COUNT(*) AS total FROM inbox_messages WHERE device_id=?1 AND deleted_at IS NULL AND (?2=0 OR read_state=0) AND (?3='' OR sender=?3)",
          )
          .bind(device, +unread, from),
      );
    const [page, counted] = await db.batch(statements);
    const more = page.results.length > limit,
      items = page.results.slice(0, limit),
      payload = { items, next_cursor: more ? items.at(-1).archive_seq : null };
    if (withTotal) payload.total = counted.results[0]?.total || 0;
    return Response.json(payload, { headers });
  }
  const id = path.startsWith("/api/v1/inbox/") ? path.slice(14) : "";
  if (!validId(id)) throw new ApiError(404, "NOT_FOUND");
  if (method === "GET") {
    const row = await db
      .prepare(
        "SELECT " +
          fields +
          ",body AS text FROM inbox_messages WHERE device_id=?1 AND message_id=?2 AND deleted_at IS NULL",
      )
      .bind(device, id)
      .first();
    if (!row) throw new ApiError(404, "NOT_FOUND");
    return Response.json(row, { headers });
  }
  if (!["PATCH", "DELETE"].includes(method))
    throw new ApiError(405, "METHOD_NOT_ALLOWED");
  if (
    request.headers.get("Origin") !== url.origin ||
    request.headers.get("X-Gateway-Action") !== "history"
  )
    throw new ApiError(403, "ORIGIN_DENIED");
  const change =
    method === "DELETE"
      ? { action: "delete" }
      : { ...(await readJson(request)), action: "read" };
  const [status, payload] = await updateInboxState(db, device, {
    ...change,
    message_id: id,
  });
  return Response.json(payload, { status, headers });
}
