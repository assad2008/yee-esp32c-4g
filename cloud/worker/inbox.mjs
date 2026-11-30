import { ApiError, contentFields, contentHash, validId } from "./codec.mjs";

const getCurrent = `SELECT message_id, content_version, content_hash, state_version, read_state, deleted_at
                    FROM inbox_messages WHERE device_id = ?1 AND message_id = ?2`;
const putContent = `INSERT INTO inbox_messages (
    device_id, message_id, content_version, content_hash, sender, body,
    received_at, time_source, assembly_state, parts_total, parts_received, carrier_at
) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12)
ON CONFLICT(device_id, message_id) DO UPDATE SET
    content_version = excluded.content_version, content_hash = excluded.content_hash,
    sender = excluded.sender, body = excluded.body, received_at = excluded.received_at,
    carrier_at = excluded.carrier_at, time_source = excluded.time_source, assembly_state = excluded.assembly_state,
    parts_total = excluded.parts_total, parts_received = excluded.parts_received
WHERE inbox_messages.deleted_at IS NULL AND excluded.content_version > inbox_messages.content_version`;
const erase = `INSERT INTO inbox_messages(device_id, message_id, deleted_at, state_version)
    VALUES (?1, ?2, ?3, 1) ON CONFLICT(device_id, message_id) DO UPDATE SET
    state_version = state_version + 1, deleted_at = excluded.deleted_at, sender = NULL, body = NULL,
    content_version = 0, content_hash = NULL, received_at = NULL, carrier_at = NULL, time_source = NULL,
    assembly_state = NULL, parts_total = NULL, parts_received = NULL, read_state = 0
    WHERE inbox_messages.deleted_at IS NULL`;
const markRead = `UPDATE inbox_messages SET read_state = ?3, state_version = state_version + 1
    WHERE device_id = ?1 AND message_id = ?2 AND state_version = ?4
      AND deleted_at IS NULL AND read_state <> ?3`;

async function writeAndRead(db, write, deviceId, messageId) {
  const [, current] = await db.batch([write, db.prepare(getCurrent).bind(deviceId, messageId)]);
  return current.results[0];
}

function stateReceipt(row) {
  return { message_id: row.message_id, state_version: row.state_version,
    status: row.deleted_at ? "deleted" : "state", read: Boolean(row.read_state) };
}

export async function uploadInbox(db, deviceId, message) {
  const fields = contentFields(deviceId, message);
  const hash = await contentHash(fields);
  const write = db.prepare(putContent).bind(...fields.slice(0, 3), hash, ...fields.slice(3, 10), message.carrier_at ?? null);
  const row = await writeAndRead(db, write, deviceId, message.message_id);
  if (row.deleted_at) return [200, stateReceipt(row)];
  if (row.content_version === message.content_version && row.content_hash !== hash)
    throw new ApiError(409, "CONTENT_CONFLICT");
  return [200, { message_id: row.message_id, content_version: row.content_version,
    content_hash: row.content_hash, status: row.content_version > message.content_version ? "stale" : "stored" }];
}

export async function updateInboxState(db, deviceId, change) {
  if (!validId(change.message_id)) throw new ApiError(422, "INVALID_MESSAGE_ID");
  const id = change.message_id;
  if (change.action === "get") {
    const row = await db.prepare(getCurrent).bind(deviceId, id).first();
    if (!row) throw new ApiError(404, "NOT_ARCHIVED");
    return [200, stateReceipt(row)];
  }
  let write;
  if (change.action === "delete") {
    write = db.prepare(erase).bind(deviceId, id, new Date().toISOString());
  } else if (change.action === "read" && typeof change.read === "boolean" &&
             Number.isSafeInteger(change.base_state_version) && change.base_state_version >= 0) {
    write = db.prepare(markRead).bind(deviceId, id, Number(change.read), change.base_state_version);
  } else {
    throw new ApiError(422, "INVALID_STATE");
  }
  const row = await writeAndRead(db, write, deviceId, id);
  if (!row) throw new ApiError(409, "NOT_ARCHIVED");
  const receipt = stateReceipt(row);
  if (!row.deleted_at && receipt.read !== change.read)
    return [409, { ...receipt, error: { code: "STATE_CONFLICT" } }];
  return [200, receipt];
}
