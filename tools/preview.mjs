// Local UI fixture. All changes are held in process memory. No modem or cloud access.
import http from "node:http";
import { readFile } from "node:fs/promises";
import { randomUUID } from "node:crypto";
import { pathToFileURL } from "node:url";
import { resolve } from "node:path";
const page =
  '<!doctype html><html lang="zh-CN"><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>短信网关 · 本地预览</title><link rel=stylesheet href="/app.css"><div id=app></div><script src="/app.js" defer></script></html>';
const pagePath = /^\/(?:home|inbox|compose|outbox|scheduled|library|settings|logs|diagnostics|inbox\/[0-9a-f]{32}|outbox\/out_[0-9a-f]{32})?$/;
export function previewServer() {
  const inbox = [
    ["+8613800001001", "设备调试的回信已收到，中文和换行显示正常。"],
    ["10086", "本月套餐余量已更新，可在运营商服务页面查看。"],
    ["+8613900002002", "网络已恢复，请核对今天的设备巡检记录。"],
  ].map(([sender, text], i) => ({
    id: String(i + 1).padStart(32, "0"),
    sender,
    text,
    excerpt: text,
    created: Math.floor(Date.now() / 1000) - i * 300,
    read: i === 2,
    parts_total: 1,
    parts_received: 1,
    carrier_at: new Date(Date.now() - (i * 300 + 60) * 1000).toISOString().slice(0, 19) + "Z",
    assembly_state: "complete",
  }));
  const jobs = [],
    keys = [],
    contacts = [
      {
        id: "con_" + "1".repeat(32),
        name: "张三",
        phone: "+8613800000000",
        group: "家人",
        used_at: Math.floor(Date.now() / 1000) - 600,
        created: Math.floor(Date.now() / 1000) - 86400,
      },
    ],
    templates = [
      {
        id: "tpl_" + "2".repeat(32),
        name: "安全提醒",
        text: "请注意账号安全，不要向他人透露验证码。",
        created: Math.floor(Date.now() / 1000) - 86400,
        updated: Math.floor(Date.now() / 1000) - 86400,
      },
    ],
    schedules = [
      {
        id: "sch_" + "1".repeat(32),
        to: "+8613800000000",
        text: "这条是预览环境的定时短信示例。",
        at: Math.floor(Date.now() / 1000) + 3600,
        created: Math.floor(Date.now() / 1000),
        parts_total: 1,
        status: "pending",
        repeat: "none",
        retry_minutes: 10,
        enabled: true,
        run_count: 0,
      },
    ],
    runs = [],
    settings = {
      minute: 5,
      day: 50,
      allow_cellular_sync: false,
      asset_base_url: "",
      cloud_url: "https://sms-ingest.example.com",
      device_id: "gateway-01",
      token_set: true,
      history_url: "https://sms-history.example.com/",
      admin_url: "https://sms-admin.example.com",
      api_url: "https://sms-api.example.com",
    };
  let logged = true,
    password = "123654!",
    ssid = "研发实验室";
  return http.createServer(async (req, res) => {
    const url = new URL(req.url, "http://localhost"),
      p = url.pathname,
      m = req.method;
    if (
      !["localhost", "127.0.0.1"].includes(
        (req.headers.host || "").split(":")[0],
      )
    ) {
      res.writeHead(403).end();
      return;
    }
    const json = (v, code = 200) => {
      res.writeHead(code, {
        "Content-Type": "application/json",
        "Cache-Control": "no-store",
      });
      res.end(JSON.stringify(v));
    };
    try {
      if (m === "GET" && (pagePath.test(p) || p === "/basic")) {
        res.setHeader("Content-Type", "text/html; charset=utf-8");
        res.end(page);
        return;
      }
      if (p === "/app.js" || p === "/app.css") {
        res.setHeader(
          "Content-Type",
          p.endsWith(".js")
            ? "text/javascript; charset=utf-8"
            : "text/css; charset=utf-8",
        );
        res.end(await readFile(new URL("../webui/src" + p, import.meta.url)));
        return;
      }
      if (!p.startsWith("/api/v1/")) return json({}, 404);
      const path = p.slice(8);
      let raw = "";
      for await (const chunk of req) {
        raw += chunk;
        if (raw.length > 32768) return json({}, 413);
      }
      const body = raw ? JSON.parse(raw) : {};
      if (path === "session") {
        if (m === "POST") {
          if (body.username !== "admin" || body.password !== password)
            return json({ error: { code: "AUTH_REQUIRED" } }, 401);
          logged = true;
        }
        if (m === "DELETE") logged = false;
        return json({
          claimed: true,
          authenticated: logged,
          csrf: "preview-only",
        });
      }
      if (!logged) return json({ error: { code: "AUTH_REQUIRED" } }, 401);
      if (path === "status")
        return json({
          network: {
            hostname: "桌面模拟设备",
            ssid,
            ip: "192.168.1.60",
            trial: "idle",
          },
          wifi_has_ip: true,
          modem_responding: true,
          sim_ready: true,
          cell_registered: true,
          sms_rx_ready: true,
          sms_tx_ready: true,
          time_trusted: true,
          storage_writable: true,
          rx_mode: "stored", rx_reason: "ready", rx_description: "可接收短信",
          rx_blocked_slots: 0, rx_direct_lost: 0, cloud_retry_in: 0,
          storage_total_bytes: 655360, storage_free_bytes: 548864,
          inbox_complete_bytes: inbox.length * 540, inbox_budget: 131072,
          fragment_bytes: 0, fragment_budget: 24576, outbox_budget: 98304,
          record_slots_free: 200 - inbox.length - jobs.length,
          signal: 23,
          model: "ML307A",
          cell_operator: "46011",
          cell_number: "+8613800138000",
          cell_act: 7,
          cell_reg: 1,
          cell_attached: 1,
          now: Math.floor(Date.now() / 1000),
          uptime: 4 * 3600 + 23 * 60,
          cpu_percent: 11,
          flash_size: 4 * 1024 * 1024,
          app_partition: "ota_0",
          app_partition_size: 0x1a0000,
          app_image_size: 1280 * 1024,
          largest_free_block: 46000,
          unread: inbox.filter((r) => !r.read).length,
          inbox_count: inbox.length,
          queued: jobs.length,
          cloud_pending: 1,
          inbox_bytes: inbox.length * 540,
          outbox_bytes: jobs.length * 650,
          free_heap: 86000,
          min_heap: 68000,
          cloud_status: "online",
          cloud_transport: "wifi",
          oldest_pending_at: Math.floor(Date.now() / 1000) - 3600,
          last_cloud_ack_at: Date.now() / 1000 - 60,
          firmware: "1.0.0",
          ui_version: "0.1.0",
        });
      if (path === "diagnostics/audit") return json([]);
      if (path === "diagnostics/refresh") return json({}, 202);
      if (path === "diagnostics/probe")
        return json({
          dns: { ok: true, address: "203.0.113.10", ms: 12 },
          tcp: { ok: true, ms: 15 },
          tls: body.tls
            ? { ok: true, ms: 45 }
            : { ok: false, error: "not_requested" },
        });
      if (path === "backup") {
        if (m === "POST") return json({});
        return json({
          version: 1,
          created: Math.floor(Date.now() / 1000),
          settings: {
            utc_offset: 480,
            minute: settings.minute,
            day: settings.day,
            client_minute: 3,
            client_day: 30,
            allow_cellular_sync: settings.allow_cellular_sync,
            asset_base_url: settings.asset_base_url,
          },
          cloud: { url: settings.cloud_url, device_id: settings.device_id },
          library: { contacts, templates },
        });
      }
      if (path === "library") return json({ contacts, templates });
      if (path === "contacts/touch") {
        const phone = body.phone;
        const contact = contacts.find((c) => c.phone === phone);
        if (contact) contact.used_at = Math.floor(Date.now() / 1000);
        return json({});
      }
      if (path === "contacts" && m === "POST") {
        const item = {
          ...body,
          id: "con_" + randomUUID().replaceAll("-", ""),
          used_at: 0,
          created: Math.floor(Date.now() / 1000),
        };
        contacts.push(item);
        return json(item);
      }
      if (path.startsWith("contacts/")) {
        const id = path.slice(9);
        const i = contacts.findIndex((c) => c.id === id);
        if (i < 0) return json({ error: { code: "NOT_FOUND" } }, 404);
        if (m === "DELETE") {
          contacts.splice(i, 1);
          return json({});
        }
        Object.assign(contacts[i], body);
        return json(contacts[i]);
      }
      if (path === "templates" && m === "POST") {
        const item = {
          ...body,
          id: "tpl_" + randomUUID().replaceAll("-", ""),
          created: Math.floor(Date.now() / 1000),
          updated: Math.floor(Date.now() / 1000),
        };
        templates.push(item);
        return json(item);
      }
      if (path.startsWith("templates/")) {
        const id = path.slice(10);
        const i = templates.findIndex((t) => t.id === id);
        if (i < 0) return json({ error: { code: "NOT_FOUND" } }, 404);
        if (m === "DELETE") {
          templates.splice(i, 1);
          return json({});
        }
        Object.assign(templates[i], body, {
          updated: Math.floor(Date.now() / 1000),
        });
        return json(templates[i]);
      }
      if (path === "admin/settings") {
        if (m === "PATCH") {
          if ("token" in body) {
            if (body.token) settings.token_set = true;
            delete body.token;
          }
          Object.assign(settings, body);
        }
        return json(settings);
      }
      if (path === "schedules") {
        if (m === "POST") {
          const item = {
            repeat: "none",
            retry_minutes: 10,
            enabled: true,
            run_count: 0,
            ...body,
            id: "sch_" + randomUUID().replaceAll("-", ""),
            created: Math.floor(Date.now() / 1000),
            parts_total: 1,
            status: "pending",
          };
          schedules.push(item);
          return json(item, 202);
        }
        return json({ items: schedules, records: runs });
      }
      if (path.startsWith("schedules/")) {
        const id = path.slice(10);
        const i = schedules.findIndex((s) => s.id === id);
        if (i < 0) return json({ error: { code: "NOT_FOUND" } }, 404);
        if (m === "DELETE") {
          schedules.splice(i, 1);
          return json({});
        }
        Object.assign(schedules[i], body);
        return json(schedules[i]);
      }
      if (path === "settings/wifi/test") {
        ssid = body.ssid;
        return json({}, 202);
      }
      if (path === "admin/password" && m === "POST") {
        if (
          body.old !== password || typeof body.password !== "string" ||
          Buffer.byteLength(body.password) < 10 || Buffer.byteLength(body.password) > 128
        )
          return json({ error: { code: "SCOPE_DENIED" } }, 403);
        password = body.password;
        logged = false;
        return json({});
      }
      if (path === "admin/keys") {
        if (m === "POST") {
          const id = randomUUID().slice(0, 8);
          keys.push({ id, owner: body.owner });
          return json({ id, token: "preview-" + randomUUID() });
        }
        return json(keys);
      }
      if (path.startsWith("admin/keys/") && m === "DELETE") {
        const i = keys.findIndex((k) => k.id === path.slice(11));
        if (i < 0) return json({}, 404);
        keys.splice(i, 1);
        return json({});
      }
      if (path === "sms/preview") {
        if (!body.text || /[^\u0000-\uffff]/u.test(body.text))
          return json({ error: { code: "UNSUPPORTED_CHARACTER" } }, 422);
        const gsm = /^[a-zA-Z0-9 \r\n.,!?]*$/.test(body.text),
          single = gsm ? 160 : 70,
          multi = gsm ? 153 : 67;
        const parts =
          body.text.length <= single ? 1 : Math.ceil(body.text.length / multi);
        return parts <= 3
          ? json({ encoding: gsm ? "GSM-7" : "UCS-2", parts_total: parts })
          : json({ error: { code: "SMS_TOO_LONG" } }, 422);
      }
      if (path === "outbox" && m === "POST") {
        const key = req.headers["idempotency-key"],
          previous = jobs.find((j) => j.key === key);
        if (previous) return json(previous);
        const job = {
          ...body,
          id: "out_" + randomUUID().replaceAll("-", ""),
          key,
          excerpt: body.text,
          parts_total: 1,
          parts_submitted: 0,
          status: "queued",
          owner: "admin",
          parts: [],
          created: Math.floor(Date.now() / 1000),
        };
        jobs.unshift(job);
        return json(job, 202);
      }
      const [box, id] = path.split("/");
      if (!["inbox", "outbox"].includes(box)) return json({}, 404);
      const rows = box === "inbox" ? inbox : jobs;
      if (!id) {
        const filtered = rows.filter(
          (r) =>
            (url.searchParams.get("unread") !== "true" || !r.read) &&
            (!url.searchParams.get("status") ||
              url.searchParams.get("status") === r.status),
        );
        const limit = Number(url.searchParams.get("limit") || 20),
          offset = Number(url.searchParams.get("offset") || 0);
        return json({
          items: filtered.slice(offset, offset + limit),
          next_cursor: null,
          total: filtered.length,
        });
      }
      const i = rows.findIndex((r) => r.id === id);
      if (i < 0) return json({}, 404);
      if (m === "DELETE") {
        rows.splice(i, 1);
        return json({});
      }
      if (m === "PATCH") rows[i].read = !!body.read;
      return json(rows[i]);
    } catch {
      return json({ error: { code: "INVALID_INPUT" } }, 400);
    }
  });
}
if (
  process.argv[1] &&
  pathToFileURL(resolve(process.argv[1])).href === import.meta.url
) {
  const port = Number(process.env.PORT || 4173);
  previewServer().listen(port, "127.0.0.1", () =>
    console.log("本机模拟设备（不会收发短信） http://127.0.0.1:" + port),
  );
}
