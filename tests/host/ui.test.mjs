import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import vm from "node:vm";
const source = await readFile(
  new URL("../../webui/src/app.js", import.meta.url),
  "utf8",
);
function mount({ mode = "", authenticated = true, claimed = true, path = "/", messages = 1 } = {}) {
  const callbacks = {},
    reads = [],
    settings = {
      minute: 5,
      day: 50,
      history_url: "https://history.test/",
      cloud_url: "https://ingest.test",
      device_id: "gateway-01",
      token_set: true,
      admin_url: "https://admin.test",
      api_url: "https://api.test",
    },
    patches = [],
    contacts = [
      {
        id: "con_" + "5".repeat(32),
        name: "张三",
        phone: "+8613800000000",
        group: "家人",
        used_at: 1760000000,
      },
    ],
    templates = [
      {
        id: "tpl_" + "6".repeat(32),
        name: "安全提醒",
        text: "请注意账号安全。",
      },
    ],
    schedules = [
      {
        id: "sch_" + "1".repeat(32),
        to: "+8613800000000",
        text: "定时短信示例",
        at: 1760003600,
        created: 1760000000,
        parts_total: 1,
        status: "pending",
        repeat: "daily",
        retry_minutes: 10,
        enabled: true,
        run_count: 0,
      },
    ],
    runs = [
      {
        id: "run_" + "2".repeat(32),
        schedule_id: "sch_" + "3".repeat(32),
        to: "+8613900000000",
        text: "已执行的定时短信",
        scheduled_at: 1759990000,
        created: 1759990001,
        parts_total: 1,
        status: "accepted",
      },
    ],
    logs = Array.from({ length: 23 }, (_, i) => ({
      request_id: "req-" + i,
      owner: "admin",
      operation: "操作 " + i,
      result: 200,
      created: 1760000000 - i * 60,
    })),
    root = {
      dataset: { mode },
      innerHTML: "",
      querySelector: (s) =>
        s === ".shell" && root.innerHTML.includes('class="shell"'),
      addEventListener(name, fn) {
        callbacks[name] = fn;
      },
    };
  const item = {
    id: "1".repeat(32),
    sender: "+8613800000000",
    text: "<img src=x onerror=alert(1)>",
    excerpt: "<img src=x>",
    parts_total: 1,
    parts_received: 1,
  };
  const items = messages > 1
    ? Array.from({ length: messages }, (_, i) => ({
        id: (i + 1).toString(16).padStart(32, "0"),
        sender: "+8613800000000",
        to: "+8613900000000",
        text: "第" + String(i).padStart(2, "0") + "条分页",
        excerpt: "第" + String(i).padStart(2, "0") + "条分页",
        status: "submitted",
        delivery_status: ["delivered", "unconfirmed", "failed"][i % 3],
        parts_total: 1,
        parts_received: 1,
        read: i % 2 === 1,
      }))
    : [item];
  const address = (path) => new URL(path, "http://gateway.test");
  const location = address(path),
    entries = [],
    setPath = (path) => { location.href = address(path).href; },
    doc = {
      querySelector: (s) => (s === "#app" ? root : null),
      createElement: () => ({ remove() {} }),
      body: { append() {} },
      hidden: false,
    };
  const win = {
    addEventListener(n, cb) {
      callbacks[n] = cb;
    },
    scrollTo() {},
  };
  const respond = async (p, options) => {
    reads.push(p);
    let v;
    if (p === "/api/v1/session")
      v = { authenticated, claimed, csrf: "test-token" };
    else if (p === "/api/v1/status")
      v = {
        network: { ssid: "Office", ip: "192.168.1.60" },
        sms_tx_ready: true, sms_rx_ready: false, rx_reason: "slot_pending",
        rx_description: "模组仍有来信待补读", rx_blocked_slots: 1, rx_slot_description: "模组读槽失败",
        storage_total_bytes: 655360, storage_free_bytes: 4096, cloud_status: "retrying",
        cloud_last_error: "token_rejected", cloud_last_http: 401, cloud_error_description: "上报令牌无效",
        signal: 23,
        signal_history: [10, 11, 12, 13, 14, 15, 16, 17],
        unread: 1,
        cell_operator: "46011", cell_act: 7, cell_reg: 1, cell_attached: 1,
        cell_number: "+8613800138000",
        now: 1760000000, uptime: 3720, time_trusted: true, cpu_percent: 8,
        cpu_temp_c: 43,
        flash_size: 4 * 1024 * 1024, app_partition: "ota_0",
        app_partition_size: 0x1a0000, app_image_size: 1280 * 1024,
        free_heap: 86000, min_heap: 68000, largest_free_block: 46000,
      };
    else if (p.includes("admin/settings")) {
      if (options?.method === "PATCH") {
        patches.push(JSON.parse(options.body));
        Object.assign(settings, patches.at(-1));
      }
      v = settings;
    }
    else if (p === "/api/v1/schedules") {
      if (options?.method === "POST") {
        const body = JSON.parse(options.body);
        const created = {
          repeat: "none",
          retry_minutes: 10,
          enabled: true,
          run_count: 0,
          ...body,
          id: "sch_" + "4".repeat(32),
          created: 1760000000,
          parts_total: 1,
          status: "pending",
        };
        schedules.push(created);
        v = created;
      } else v = { items: schedules, records: runs };
    }
    else if (p.startsWith("/api/v1/schedules/")) {
      const i = schedules.findIndex((s) => s.id === p.slice("/api/v1/schedules/".length));
      if (i < 0) throw Error("not found");
      if (options?.method === "DELETE") {
        schedules.splice(i, 1);
        v = {};
      } else {
        Object.assign(schedules[i], JSON.parse(options.body));
        v = schedules[i];
      }
    }
    else if (p === "/api/v1/library") v = { contacts, templates };
    else if (p === "/api/v1/backup") {
      if (options?.method === "POST") v = {};
      else v = { version: 1, settings, library: { contacts, templates } };
    }
    else if (p === "/api/v1/contacts" && options?.method === "POST") {
      const body = JSON.parse(options.body);
      const item = { ...body, id: "con_" + "7".repeat(32), used_at: 0 };
      contacts.push(item);
      v = item;
    }
    else if (p === "/api/v1/contacts/touch") {
      v = {};
    }
    else if (p.startsWith("/api/v1/contacts/")) {
      const id = p.slice("/api/v1/contacts/".length);
      const i = contacts.findIndex((c) => c.id === id);
      if (i < 0) throw Error("not found");
      if (options?.method === "DELETE") {
        contacts.splice(i, 1);
        v = {};
      } else {
        Object.assign(contacts[i], JSON.parse(options.body));
        v = contacts[i];
      }
    }
    else if (p === "/api/v1/templates" && options?.method === "POST") {
      const body = JSON.parse(options.body);
      const item = { ...body, id: "tpl_" + "8".repeat(32) };
      templates.push(item);
      v = item;
    }
    else if (p.startsWith("/api/v1/templates/")) {
      const id = p.slice("/api/v1/templates/".length);
      const i = templates.findIndex((t) => t.id === id);
      if (i < 0) throw Error("not found");
      if (options?.method === "DELETE") {
        templates.splice(i, 1);
        v = {};
      } else {
        Object.assign(templates[i], JSON.parse(options.body));
        v = templates[i];
      }
    }
    else if (p === "/api/v1/diagnostics/probe") {
      v = {
        dns: { ok: true, address: "203.0.113.10", ms: 12 },
        tcp: { ok: true, ms: 15 },
        tls: { ok: true, ms: 45 },
      };
    }
    else if (p.includes("admin/keys"))
      v = [];
    else if (p.includes("diagnostics/audit"))
      v = logs;
    else if (p.includes("/inbox/")) v = item;
    else if (p.includes("inbox?") || p.includes("outbox?")) {
      const url = address(p),
        limit = Number(url.searchParams.get("limit") || 20),
        offset = Number(url.searchParams.get("offset") || 0);
      v = {
        items: items.slice(offset, offset + limit),
        total: items.length,
        next_cursor: null,
      };
    }
    else throw Error("unexpected " + p);
    return Response.json(v);
  };
  vm.runInNewContext(source, {
    document: doc,
    location,
    history: {
      pushState(_state, _title, path) {
        entries.push(["push", path]);
        setPath(path);
      },
      replaceState(_state, _title, path) {
        entries.push(["replace", path]);
        setPath(path);
      },
    },
    window: win,
    fetch: respond,
    FormData: class {
      constructor(form) { return Object.entries(form.values); }
    },
    AbortSignal,
    URLSearchParams,
    crypto,
    setTimeout: (...args) => setTimeout(...args).unref(),
    clearTimeout,
    setInterval() {},
    console,
  });
  return {
    root,
    reads,
    location,
    entries,
    patches,
    async saveForm(id, values) {
      await callbacks.submit({
        preventDefault() {},
        target: { id, dataset: {}, values, querySelector: () => null },
      });
    },
    async saveCellular(value) {
      await this.saveForm("cloud-sync", { allow_cellular_sync: value });
    },
    async go(route) {
      setPath("/" + route);
      callbacks.popstate();
      await new Promise((r) => setImmediate(r));
    },
    async clickButton(dataset) {
      const button = { dataset, disabled: false };
      await callbacks.click({
        button: 0,
        target: {
          closest: (selector) => (selector === "button" ? button : null),
        },
      });
      await new Promise((r) => setImmediate(r));
    },
    async clickRoute(path) {
      let prevented = false;
      await callbacks.click({
        button: 0,
        target: { closest: () => ({ getAttribute: () => path }) },
        preventDefault() { prevented = true; },
      });
      await new Promise((r) => setImmediate(r));
      assert.ok(prevented);
    },
  };
}
test("cellular sync defaults to off and saves a boolean in administrator settings", async () => {
  const ui = mount({ path: "/settings" });
  await new Promise((r) => setImmediate(r));
  assert.match(ui.root.innerHTML, /<option value="no" selected>关闭/);
  await ui.saveCellular("yes");
  await ui.go("settings");
  assert.match(ui.root.innerHTML, /<option value="yes" selected>开启/);
  await ui.saveCellular("no");
  await ui.go("settings");
  assert.match(ui.root.innerHTML, /<option value="no" selected>关闭/);
  assert.deepEqual(ui.patches, [{ allow_cellular_sync: true }, { allow_cellular_sync: false }]);
});
test("cloudflare sync and tunnel settings are editable in administrator settings", async () => {
  const ui = mount({ path: "/settings" });
  await new Promise((r) => setImmediate(r));
  assert.match(ui.root.innerHTML, /Cloudflare 同步/);
  assert.match(ui.root.innerHTML, /value="https:\/\/ingest.test"/);
  assert.match(ui.root.innerHTML, /已设置，留空保持不变/);
  assert.doesNotMatch(ui.root.innerHTML, /name="token"[^>]*value=/);
  await ui.saveForm("cloud", {
    cloud_url: "https://new-ingest.test",
    device_id: "gateway-02",
    token: "",
    history_url: "https://history.test/",
  });
  assert.deepEqual(ui.patches.at(-1), {
    cloud_url: "https://new-ingest.test",
    device_id: "gateway-02",
    token: "",
    history_url: "https://history.test/",
  });
  await ui.saveForm("tunnel", {
    admin_url: "https://admin-new.test",
    api_url: "https://api-new.test",
  });
  assert.deepEqual(ui.patches.at(-1), {
    admin_url: "https://admin-new.test",
    api_url: "https://api-new.test",
  });
  assert.match(ui.root.innerHTML, /value="https:\/\/new-ingest.test"/);
  assert.match(ui.root.innerHTML, /value="https:\/\/admin-new.test"/);
  assert.match(ui.root.innerHTML, /value="https:\/\/api-new.test"/);
});
test("timezone setting edits signed hour offsets", async () => {
  const ui = mount({ path: "/settings" });
  await new Promise((r) => setImmediate(r));
  assert.match(ui.root.innerHTML, /UTC 偏移（小时）/);
  assert.match(ui.root.innerHTML, /name="utc_hours"[^>]*value="8"/);
  assert.match(ui.root.innerHTML, /备份包含[^<]*业务 API Key/);
  await ui.saveForm("timezone", { utc_hours: "5.5" });
  assert.deepEqual(ui.patches.at(-1), { utc_offset: 330 });
  await ui.go("settings");
  assert.match(ui.root.innerHTML, /name="utc_hours"[^>]*value="5.5"/);
});
test("scheduled SMS page creates tasks and shows execution records", async () => {
  const ui = mount({ path: "/scheduled" });
  await new Promise((r) => setImmediate(r));
  assert.match(ui.root.innerHTML, /<h1>定时短信<\/h1>/);
  assert.match(ui.root.innerHTML, /定时短信示例/);
  assert.match(ui.root.innerHTML, /已执行的定时短信/);
  await ui.saveForm("scheduled", {
    to: "+8613700000000",
    text: "预约内容",
    at: "2026-12-03T09:30",
    repeat: "daily",
    retry_minutes: 10,
  });
  assert.match(ui.root.innerHTML, /预约内容/);
});
test("library page manages contacts and templates", async () => {
  const ui = mount({ path: "/library" });
  await new Promise((r) => setImmediate(r));
  assert.match(ui.root.innerHTML, /<h1>联系人与模板<\/h1>/);
  assert.match(ui.root.innerHTML, /张三/);
  assert.match(ui.root.innerHTML, /安全提醒/);
  await ui.saveForm("contact", {
    name: "李四",
    phone: "+8613700000000",
    group: "客户",
  });
  assert.match(ui.root.innerHTML, /李四/);
  await ui.saveForm("template", {
    name: "回访",
    text: "感谢联系，我们会尽快回复。",
  });
  assert.match(ui.root.innerHTML, /回访/);
});
test("network diagnostics probe renders DNS and TLS results", async () => {
  const ui = mount({ path: "/diagnostics" });
  await new Promise((r) => setImmediate(r));
  await ui.saveForm("probe", { host: "example.com", port: "443", tls: "yes" });
  assert.match(ui.root.innerHTML, /203\.0\.113\.10/);
  assert.match(ui.root.innerHTML, /网络探测/);
  assert.match(ui.root.innerHTML, /TLS/);
});
test("board views use real route shapes and render message bodies as text", async () => {
  const ui = mount();
  await new Promise((r) => setImmediate(r));
  assert.deepEqual(ui.entries, [["replace", "/home"]]);
  assert.match(ui.root.innerHTML, /短信通道已就绪/);
  assert.match(ui.root.innerHTML, /LTE（4G）/);
  assert.match(ui.root.innerHTML, /已注册（本地）/);
  assert.match(ui.root.innerHTML, /中国电信（46011）/);
  assert.match(ui.root.innerHTML, /&lt;img/);
  assert.match(ui.root.innerHTML, /href="\/inbox"/);
  assert.doesNotMatch(ui.root.innerHTML, /href="#/);
  assert.doesNotMatch(ui.root.innerHTML, /href="\/basic"|基础管理/);
  await ui.clickRoute("/settings");
  assert.deepEqual(ui.entries.at(-1), ["push", "/settings"]);
  assert.match(ui.root.innerHTML, /校验并保存/);
  for (const [route, label] of [
    ["inbox", "全部"],
    ["inbox/" + "1".repeat(32), "回复短信"],
    ["outbox", "全部状态"],
    ["compose", "确认发送"],
    ["scheduled", "新增定时短信"],
    ["library", "添加联系人"],
    ["settings", "校验并保存"],
    ["logs", "操作日志"],
    ["diagnostics", "设备信息"],
  ]) {
    await ui.go(route);
    assert.ok(ui.root.innerHTML.includes(label), route);
    assert.ok(!ui.root.innerHTML.includes("<img src=x"));
    if (route === "inbox")
      assert.match(ui.root.innerHTML, /class="message-columns"[^>]*><span>发件人/);
    if (route.startsWith("inbox/")) {
      assert.match(ui.root.innerHTML, /class="mailbox has-detail"/);
      assert.match(ui.root.innerHTML, /aria-current="true"/);
      assert.match(ui.root.innerHTML, /class="mailbox-detail"/);
    }
  }
});
test("message detail opens from a direct path and an old bookmark", async () => {
  const detail = "/inbox/" + "1".repeat(32);
  for (const path of [detail, "/#" + detail.slice(1)]) {
    const ui = mount({ path });
    await new Promise((r) => setImmediate(r));
    assert.equal(ui.location.pathname, detail);
    assert.equal(ui.location.hash, "");
    assert.ok(ui.reads.includes("/api/v1" + detail));
    assert.match(ui.root.innerHTML, /class="mailbox has-detail"/);
  }
});
test("opening an unread inbox message marks it read", async () => {
  const ui = mount();
  await new Promise((r) => setImmediate(r));
  await ui.go("inbox/" + "1".repeat(32));
  assert.match(ui.root.innerHTML, /标为未读/);
  assert.doesNotMatch(ui.root.innerHTML, /标为已读/);
  assert.doesNotMatch(ui.root.innerHTML, /class="msg is-unread"/);
});
test("logged-out devices show the fixed administrator login form", async () => {
  for (const claimed of [false, true]) {
    const ui = mount({ authenticated: false, claimed });
    await new Promise((r) => setImmediate(r));
    assert.match(ui.root.innerHTML, /管理员登录/);
    assert.match(ui.root.innerHTML, /name="username"[^>]*value=admin readonly/);
    assert.doesNotMatch(ui.root.innerHTML, /认领码|minlength=10/);
    assert.doesNotMatch(ui.root.innerHTML, /href="\/basic"|本机基础管理/);
    assert.deepEqual(ui.reads, ["/api/v1/session"]);
  }
});
test("diagnostics shows a retained slot, physical capacity and the cloud failure reason", async () => {
  const ui = mount();
  await new Promise(r => setImmediate(r));
  await ui.go("diagnostics");
  for (const label of ["模组读槽失败", "4.0 / 640.0 KiB", "上报令牌无效", "401", "LTE（4G）", "已注册（本地）", "中国电信（46011）", "SIM 号码", "+8613800138000", "CPU 占用", "应用占用"])
    assert.ok(ui.root.innerHTML.includes(label), label);
  assert.match(ui.root.innerHTML, /CSQ 12 → CSQ 13 → CSQ 14 → CSQ 15 → CSQ 16 → CSQ 17/);
  assert.doesNotMatch(ui.root.innerHTML, /CSQ 10/);
});
test("home overview shows CPU temperature below CPU load", async () => {
  const ui = mount();
  await new Promise((r) => setImmediate(r));
  assert.ok(ui.root.innerHTML.indexOf("CPU 温度") > ui.root.innerHTML.indexOf("CPU 占用"));
  assert.match(ui.root.innerHTML, /CPU 温度<\/span><strong>43 °C<\/strong>/);
});
test("navigation orders primary pages before device pages", async () => {
  const ui = mount();
  await new Promise((r) => setImmediate(r));
  const nav = ui.root.innerHTML.match(/<nav[^>]*>[\s\S]*?<\/nav>/)[0];
  assert.match(
    nav,
    /设备概览[\s\S]*写短信[\s\S]*收件箱[\s\S]*发件箱[\s\S]*定时短信[\s\S]*联系人与模板[\s\S]*设备信息[\s\S]*系统设置[\s\S]*操作日志/,
  );
  await ui.go("logs");
  assert.match(ui.root.innerHTML, /<h1>操作日志<\/h1>/);
  assert.match(ui.root.innerHTML, /近期操作/);
  assert.ok(ui.reads.includes("/api/v1/diagnostics/audit"));
  await ui.go("diagnostics");
  assert.match(ui.root.innerHTML, /<h1>设备信息<\/h1>/);
  assert.doesNotMatch(ui.root.innerHTML, /暂无操作记录/);
  assert.match(ui.root.innerHTML, /最近失败请求/);
});
test("operation logs paginate ten entries per page", async () => {
  const ui = mount({ path: "/logs" });
  await new Promise((r) => setImmediate(r));
  assert.match(ui.root.innerHTML, /第 1 \/ 3 页/);
  assert.match(ui.root.innerHTML, /操作 0/);
  assert.match(ui.root.innerHTML, /操作 9/);
  assert.doesNotMatch(ui.root.innerHTML, /操作 10/);
  await ui.clickButton({ logPage: "1" });
  assert.match(ui.root.innerHTML, /第 2 \/ 3 页/);
  assert.match(ui.root.innerHTML, /操作 10/);
  assert.doesNotMatch(ui.root.innerHTML, /操作 0/);
  assert.match(ui.root.innerHTML, /aria-current="page">2/);
  await ui.clickButton({ logPage: "2" });
  assert.match(ui.root.innerHTML, /第 3 \/ 3 页/);
  assert.match(ui.root.innerHTML, /操作 22/);
  assert.match(ui.root.innerHTML, /data-log-page="3" disabled>下一页/);
});
test("outbox list distinguishes delivery and submission states", async () => {
  const ui = mount({ path: "/outbox", messages: 3 });
  await new Promise((r) => setImmediate(r));
  assert.match(ui.root.innerHTML, /已送达/);
  assert.match(ui.root.innerHTML, /已提交运营商/);
  assert.match(ui.root.innerHTML, /送达失败/);
});
test("inbox and outbox paginate ten messages per page", async () => {
  const ui = mount({ path: "/inbox", messages: 23 });
  await new Promise((r) => setImmediate(r));
  assert.match(ui.root.innerHTML, /第 1 \/ 3 页/);
  assert.match(ui.root.innerHTML, /第00条分页/);
  assert.match(ui.root.innerHTML, /第09条分页/);
  assert.doesNotMatch(ui.root.innerHTML, /第10条分页/);
  assert.ok(ui.reads.some((p) => p.includes("limit=10") && p.includes("offset=0")));
  await ui.clickButton({ mailboxPage: "1" });
  assert.match(ui.root.innerHTML, /第 2 \/ 3 页/);
  assert.match(ui.root.innerHTML, /第10条分页/);
  assert.doesNotMatch(ui.root.innerHTML, /第00条分页/);
  assert.match(ui.root.innerHTML, /aria-current="page">2/);
  await ui.clickButton({ mailboxPage: "2" });
  assert.match(ui.root.innerHTML, /第 3 \/ 3 页/);
  assert.match(ui.root.innerHTML, /第22条分页/);
  assert.match(ui.root.innerHTML, /data-mailbox-page="3" disabled>下一页/);
  await ui.go("outbox");
  assert.match(ui.root.innerHTML, /第 1 \/ 3 页/);
  assert.match(ui.root.innerHTML, /第00条分页/);
  assert.doesNotMatch(ui.root.innerHTML, /第10条分页/);
  await ui.clickButton({ mailboxPage: "1" });
  assert.match(ui.root.innerHTML, /第10条分页/);
});
test("cloud history works without a board, and presents no send controls", async () => {
  const ui = mount({ mode: "history" });
  await new Promise((r) => setImmediate(r));
  await ui.go("inbox/" + "1".repeat(32));
  assert.ok(ui.reads.every((p) => p.startsWith("/api/v1/inbox")));
  assert.ok(!ui.root.innerHTML.includes("回复短信"));
  assert.match(ui.root.innerHTML, /标为未读/);
});
