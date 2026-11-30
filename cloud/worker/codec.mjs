const utf8 = new TextEncoder();

export class ApiError extends Error {
  constructor(status, code) {
    super(code);
    this.status = status;
    this.code = code;
  }
}

export function validId(id) {
  return typeof id === "string" && /^[0-9a-f]{32}$/.test(id);
}

function validUtc(t) {
  return typeof t === "string" && /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/.test(t) &&
    Number.isFinite(Date.parse(t)) && new Date(t).toISOString() === t.slice(0, -1) + ".000Z";
}

export function contentFields(deviceId, m) {
  const validText = (s, ceiling) => typeof s === "string" && s.isWellFormed() &&
    utf8.encode(s).length <= ceiling;
  if (!validId(m.message_id) || !Number.isInteger(m.content_version) ||
      m.content_version < 1 || m.content_version > 2147483647 ||
      !validText(m.sender, 96) || !m.sender.length || !validText(m.body, 60000) ||
      !["unknown", "modem", "device", "ntp"].includes(m.time_source) ||
      !["incomplete", "complete"].includes(m.assembly_state) ||
      !Number.isInteger(m.parts_total) || m.parts_total < 1 || m.parts_total > 255 ||
      !Number.isInteger(m.parts_received) || m.parts_received < 1 || m.parts_received > m.parts_total ||
      (m.assembly_state === "complete") !== (m.parts_received === m.parts_total)) {
    throw new ApiError(422, "INVALID_CONTENT");
  }
  if (m.received_at === null) {
    if (m.time_source !== "unknown") throw new ApiError(422, "INVALID_TIME");
  } else {
    const t = m.received_at;
    if (m.time_source === "unknown" || !validUtc(t)) throw new ApiError(422, "INVALID_TIME");
  }
  const fields = [deviceId, m.message_id, m.content_version, m.sender, m.body, m.received_at,
    m.time_source, m.assembly_state, m.parts_total, m.parts_received];
  if (m.carrier_at != null) {
    if (!validUtc(m.carrier_at)) throw new ApiError(422, "INVALID_TIME");
    fields.push(m.carrier_at);
  }
  return fields;
}

export async function contentHash(fields) {
  const data = fields.map(v => v === null ? null : utf8.encode(String(v)));
  const frame = new Uint8Array(data.reduce((sum, v) => sum + 4 + (v?.length || 0), 0));
  const header = new DataView(frame.buffer);
  let offset = 0;
  for (const item of data) {
    header.setUint32(offset, item === null ? 0xffffffff : item.length, false);
    offset += 4;
    if (item !== null) { frame.set(item, offset); offset += item.length; }
  }
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", frame));
  return Array.from(digest, byte => byte.toString(16).padStart(2, "0")).join("");
}
