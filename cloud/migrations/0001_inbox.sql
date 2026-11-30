CREATE TABLE inbox_messages (
    archive_seq INTEGER PRIMARY KEY AUTOINCREMENT,
    device_id TEXT NOT NULL,
    message_id TEXT NOT NULL,
    content_version INTEGER NOT NULL DEFAULT 0,
    content_hash TEXT,
    sender TEXT,
    body TEXT,
    received_at TEXT,
    time_source TEXT,
    assembly_state TEXT,
    parts_total INTEGER,
    parts_received INTEGER,
    read_state INTEGER NOT NULL DEFAULT 0 CHECK (read_state IN (0,1)),
    state_version INTEGER NOT NULL DEFAULT 0,
    deleted_at TEXT,
    UNIQUE (device_id, message_id)
);
CREATE INDEX inbox_device_page ON inbox_messages(device_id, archive_seq DESC);
