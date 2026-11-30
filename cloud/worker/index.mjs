import { history } from "./history.mjs";
import { ApiError } from "./codec.mjs";
import { updateInboxState, uploadInbox } from "./inbox.mjs";

const routes = new Map([
  ["/device/v1/inbox", uploadInbox],
  ["/device/v1/inbox/state", updateInboxState],
]);

async function sameSecret(candidate, expected) {
  const encoder = new TextEncoder();
  const [a, b] = await Promise.all([candidate, expected].map(s => crypto.subtle.digest("SHA-256", encoder.encode(s))));
  const x = new Uint8Array(a), y = new Uint8Array(b);
  let diff = 0;
  for (let i = 0; i < x.length; ++i) diff |= x[i] ^ y[i];
  return diff === 0;
}

async function readJson(request) {
  const limit = 65536;
  if (request.headers.get("content-type")?.split(";")[0].trim().toLowerCase() !== "application/json")
    throw new ApiError(415, "JSON_REQUIRED");
  if (Number(request.headers.get("content-length")) > limit) throw new ApiError(413, "BODY_TOO_LARGE");
  if (!request.body) throw new ApiError(400, "INVALID_JSON");
  const reader = request.body.getReader(), chunks = [];
  let length = 0;
  try {
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      length += value.length;
      if (length > limit) { await reader.cancel(); throw new ApiError(413, "BODY_TOO_LARGE"); }
      chunks.push(value);
    }
  } finally { reader.releaseLock(); }
  const bytes = new Uint8Array(length);
  let offset = 0;
  for (const chunk of chunks) { bytes.set(chunk, offset); offset += chunk.length; }
  let message;
  try { message = JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(bytes)); }
  catch { throw new ApiError(400, "INVALID_JSON"); }
  if (!message || typeof message !== "object" || Array.isArray(message)) throw new ApiError(400, "INVALID_JSON");
  return message;
}

export default {
  async fetch(request, env) {
    const headers = { "Cache-Control": "no-store" };
    const respond = (status, body) => Response.json(body, { status, headers });
    try {
      const url = new URL(request.url);
      if (env.HISTORY_HOST && url.hostname === env.HISTORY_HOST) return await history(request, env, readJson);
      if (env.INGEST_HOST && url.hostname !== env.INGEST_HOST) throw new ApiError(404, "NOT_FOUND");
      const handler = routes.get(url.pathname);
      if (!handler) throw new ApiError(404, "NOT_FOUND");
      if (request.method !== "POST") { headers.Allow = "POST"; throw new ApiError(405, "METHOD_NOT_ALLOWED"); }
      if (!env.DEVICE_ID || !env.DEVICE_TOKEN || !env.DB) throw new ApiError(503, "INGEST_NOT_CONFIGURED");
      const auth = request.headers.get("authorization") || "";
      if (!auth.startsWith("Bearer ") || auth.length > 256 || !await sameSecret(auth.slice(7), env.DEVICE_TOKEN))
        throw new ApiError(401, "AUTH_REQUIRED");
      const body = await readJson(request);
      if ("device_id" in body && body.device_id !== env.DEVICE_ID) throw new ApiError(403, "DEVICE_MISMATCH");
      const [status, payload] = await handler(env.DB, env.DEVICE_ID, body);
      return respond(status, payload);
    } catch (err) {
      if (err instanceof ApiError) return respond(err.status, { error: { code: err.code } });
      headers["Retry-After"] = "10";
      return respond(503, { error: { code: "STORAGE_UNAVAILABLE" } });
    }
  },
};
