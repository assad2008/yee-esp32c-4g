(function () {
  "use strict";
  const root = document.querySelector("#app"),
    historyOnly = root.dataset.mode === "history";
  const app = {
    csrf: "",
    ticket: 0,
    page: "",
    status: null,
    settings: null,
    unread: false,
    filter: "",
    items: [],
    mailbox: "",
    mailboxPage: 0,
    mailboxTotal: 0,
    draft: { to: "", text: "", key: "" },
    library: { contacts: [], templates: [] },
    libraryEdit: null,
    scheduleEdit: null,
    scheduleItems: [],
    probe: null,
    logs: [],
    logPage: 0,
    timer: 0,
  };
  const MAILBOX_PAGE_SIZE = 10;
  const pendingRead = new Set();
  const paths = {
    home: "M3 10l9-7 9 7 M5 9v11h5v-6h4v6h5V9",
    inbox: "M3 13l3-8h12l3 8v6H3z M3 13h5l2 3h4l2-3h5",
    outbox: "M3 11l18-8-6 18-4-7z M11 14l10-11",
    write: "M4 20l4-1 12-12-3-3L5 16z M14 7l3 3",
    settings: "M4 7h16 M4 17h16 M8 4v6 M16 14v6",
    radio: "M3 19v-3 M8 19v-7 M13 19V8 M18 19V4",
    cloud: "M7 18a5 5 0 0 1 0-10 6 6 0 0 1 11 1 4.5 4.5 0 0 1 0 9z",
    refresh: "M19 8a8 8 0 1 0 1 8 M19 3v6h-6",
    check: "M4 12l5 5L20 6",
    chip: "M6 6h12v12H6z M9 2v4 M15 2v4 M9 18v4 M15 18v4 M2 9h4 M2 15h4 M18 9h4 M18 15h4",
    mail: "M3 5h18v14H3z M3 6l9 7 9-7",
    clock: "M12 3a9 9 0 1 0 .1 0 M12 7v6l4 2",
    calendar: "M4 6h16v15H4z M8 3v6 M16 3v6 M4 10h16",
    book: "M4 4h6a2 2 0 0 1 2 2v14a2 2 0 0 0-2-2H4z M20 4h-6a2 2 0 0 0-2 2v14a2 2 0 0 1 2-2h6z",
    logout: "M9 4H4v16h5 M10 12h11 M17 8l4 4-4 4",
  };
  const icon = (k) =>
    `<svg aria-hidden="true" class="icon" viewBox="0 0 24 24"><path d="${paths[k]}"/></svg>`;
  const brand = `<div class="brand"><span class="mark">${icon("radio")}</span><span>短信网关</span></div>`;
  const esc = (v) =>
    String(v ?? "").replace(
      /[&<>"']/g,
      (c) =>
        ({
          "&": "&amp;",
          "<": "&lt;",
          ">": "&gt;",
          '"': "&quot;",
          "'": "&#39;",
        })[c],
    );
  const words = {
    queued: "排队中",
    searching: "等待蜂窝注册",
    original_sim: "等待原 SIM 卡",
    clock_unknown: "等待核实任务期限",
    waiting_network: "等待网络",
    sending: "正在发送",
    submitted: "已提交运营商",
    unknown: "结果待核实",
    failed: "发送失败",
    partial: "部分提交",
    expired: "任务已过期",
    unconfigured: "尚未配置",
    online: "同步正常",
    idle: "等待新消息",
    retrying: "等待重试",
    waiting_clock: "等待设备校时",
    waiting_cellular: "等待蜂窝网络注册",
    stored: "模组存储与补读",
    direct: "直接上报",
    connected: "试连成功",
    testing: "正在试连",
    starting: "准备试连",
    rolled_back: "试连失败，已回退",
    save_failed: "保存失败",
    complete: "完整",
    incomplete: "缺少分片",
  };
  const errors = {
    AUTH_REQUIRED: "请重新登录管理账号。",
    SCOPE_DENIED: "凭据或权限无效，请核对后重试。",
    INVALID_INPUT: "输入不符合要求，请检查号码、密码或配置。",
    INVALID_NUMBER: "请输入国内 11 位手机号或带 + 的国际号码。",
    SMS_TOO_LONG: "正文超过 3 个短信分片，请缩短后重试。",
    UNSUPPORTED_CHARACTER: "正文包含 UCS-2 无法表示的字符，请检查表情符号。",
    EMPTY_TEXT: "请输入短信正文。",
    SIM_NOT_READY: "SIM 卡尚未就绪。",
    SMS_UNSUPPORTED: "当前模组尚未进入短信模式。",
    QUEUE_FULL: "发件队列已满，请稍后重试。",
    RATE_LIMITED: "已达到频率或发送限额，请稍后重试。",
    STORAGE_FULL: "设备存储空间不足。",
    IDEMPOTENCY_CONFLICT: "本次请求编号已绑定其他内容。",
    STATE_CONFLICT: "读状态已在另一端更新，请刷新。",
    CONFLICT: "当前状态无法执行此操作。",
    SCHEDULE_PAST: "执行时间必须晚于当前设备时间。",
    SCHEDULE_FULL: "定时短信数量已达上限，请先删除旧任务。",
    SCHEDULE_EXPIRED: "已错过执行时间，设备未能在宽限期内发送。",
    SEND_FAILED: "无法加入发件队列，请稍后重试。",
    LIBRARY_FULL: "联系人或模板数量已达上限。",
    DUPLICATE_CONTACT: "该号码已在联系人中。",
    NOT_FOUND: "记录已删除或不存在。",
  };
  const labels = {
    home: "设备概览",
    compose: "写短信",
    inbox: historyOnly ? "云端收件历史" : "收件箱",
    outbox: "发件箱",
    scheduled: "定时短信",
    library: "联系人与模板",
    diagnostics: "设备信息",
    settings: "系统设置",
    logs: "操作日志",
  };
  const navs = historyOnly
    ? [["inbox", "cloud"]]
    : [
        ["home", "home"],
        ["compose", "write"],
        ["inbox", "inbox"],
        ["outbox", "outbox"],
        ["scheduled", "calendar"],
        ["library", "book"],
        ["diagnostics", "chip"],
        ["settings", "settings"],
        ["logs", "clock"],
      ];
  const detailIds = { inbox: /^[0-9a-f]{32}$/, outbox: /^out_[0-9a-f]{32}$/ };
  function readRoute(path) {
    const [page, id, ...rest] = path.slice(1).split("/");
    if (rest.length || !navs.some(([route]) => page === route)) return null;
    if (id !== undefined && !detailIds[page]?.test(id)) return null;
    return { page, id };
  }
  function onNavigation() {
    if (historyOnly || app.csrf) {
      render();
      window.scrollTo(0, 0);
    }
  }
  function navigate(path) {
    if (location.pathname === path && !location.search && !location.hash) return;
    history.pushState(null, "", path);
    onNavigation();
  }
  const word = (s) => words[s] || s || "—";
  const deliveryText = (s) =>
    ({ delivered: "已送达", partial: "部分送达", failed: "送达失败", delivery_failed: "送达失败", unconfirmed: "等待运营商回执" })[s] ||
    s ||
    "未确认";
  const deliveryStates = {
    delivered: ["已送达", "good"],
    partial: ["部分送达", "wait"],
    failed: ["送达失败", "bad"],
    delivery_failed: ["送达失败", "bad"],
  };
  function outboxState(r) {
    const delivery = deliveryStates[r.delivery_status];
    if (delivery) return delivery;
    return [
      word(r.status),
      ["failed", "partial", "unknown"].includes(r.status)
        ? "bad"
        : r.status === "queued"
          ? "wait"
          : "",
    ];
  }
  const tag = (s, cls = "") =>
    `<span class="tag ${cls}"><i class="dot"></i>${esc(s)}</span>`;
  const num = (n, unit = "") => `${Number(n || 0).toLocaleString()}${unit}`;
  const date = (v) => {
    if (!v) return "时间待校准";
    const d = new Date(typeof v === "number" ? v * 1000 : v);
    if (historyOnly) return d.toLocaleString("zh-CN", { hour12: false });
    const offset = app.settings?.utc_offset ?? 480;
    return new Date(d.getTime() + offset * 60000).toLocaleString("zh-CN", {
      hour12: false,
      timeZone: "UTC",
    });
  };
  const offsetMinutes = () => Number(app.settings?.utc_offset ?? 480);
  const zoneText = () => {
    const offset = offsetMinutes(),
      sign = offset < 0 ? "-" : "+",
      minutes = Math.abs(offset);
    return `UTC${sign}${String(Math.floor(minutes / 60)).padStart(2, "0")}:${String(minutes % 60).padStart(2, "0")}`;
  };
  const localInputValue = (v) => {
    if (!v) return "";
    return new Date((Number(v) + offsetMinutes() * 60) * 1000)
      .toISOString()
      .slice(0, 16);
  };
  const epochFromLocalInput = (v) => {
    const m = /^(\d{4})-(\d{2})-(\d{2})T(\d{2}):(\d{2})/.exec(String(v || ""));
    if (!m) return 0;
    return (
      Math.floor(Date.UTC(+m[1], +m[2] - 1, +m[3], +m[4], +m[5]) / 1000) -
      offsetMinutes() * 60
    );
  };
  const empty = (s) => `<div class="empty">${icon("inbox")}${esc(s)}</div>`;
  const field = (name, label, type = "text", attr = "") =>
    `<label class="field">${label}<input name="${name}" type="${type}" ${attr}></label>`;
  const contactList = () => {
    const contacts = app.library?.contacts || [];
    return contacts.length
      ? `<datalist id="contact-list">${contacts
          .map(
            (c) =>
              `<option value="${esc(c.phone)}">${esc(c.name)}</option>`,
          )
          .join("")}</datalist>`
      : "";
  };
  const templatePicker = () => {
    const templates = app.library?.templates || [];
    return templates.length
      ? `<label class="field">插入模板<select data-template><option value="">选择模板…</option>${templates
          .map(
            (t) =>
              `<option value="${esc(t.id)}">${esc(t.name)}</option>`,
          )
          .join("")}</select></label>`
      : "";
  };
  const kv = (label, value) =>
    `<div class="kv"><span class="muted">${esc(label)}</span><strong>${esc(value)}</strong></div>`;
  const title = (name, note, action = "") =>
    `<div class="titlebar"><div><h1>${esc(name)}</h1>${note ? `<p>${esc(note)}</p>` : ""}</div>${action}</div>`;
  const heading = (name, action = "") =>
    `<div class="panelhead"><h2>${esc(name)}</h2>${action}</div>`;
  const button = (action, label, cls = "") =>
    `<button type="button" data-do="${action}" class="${cls}">${label}</button>`;
  const section = (name, body, action = "") =>
    `<section class="panel">${heading(name, action)}${body}</section>`;
  const submit = (label) =>
    `<button class="primary" type="submit">${label}</button>`;
  function flash(text) {
    document.querySelector(".toast")?.remove();
    const el = document.createElement("div");
    el.className = "toast";
    el.role = "status";
    el.textContent = text;
    document.body.append(el);
    setTimeout(() => el.remove(), 4500);
  }
  async function api(path, method = "GET", body, extra = {}) {
    const headers = { Accept: "application/json", ...extra };
    if (app.csrf) headers["X-CSRF-Token"] = app.csrf;
    if (historyOnly && method !== "GET")
      headers["X-Gateway-Action"] = "history";
    if (body) headers["Content-Type"] = "application/json";
    let r;
    try {
      r = await fetch("/api/v1/" + path, {
        method,
        headers,
        credentials: "same-origin",
        cache: "no-store",
        body: body ? JSON.stringify(body) : undefined,
        signal: AbortSignal.timeout(15000),
      });
    } catch {
      throw Error("未收到设备响应，请确认网络连接后重试。");
    }
    const v = await r.json();
    if (!r.ok) {
      if (r.status === 401 && !historyOnly && app.csrf) {
        app.csrf = "";
        login();
      }
      throw Error(
        errors[v.error?.code] || `请求失败（${v.error?.code || r.status}）`,
      );
    }
    return v;
  }
  function login() {
    app.page = "login";
    app.mailbox = "";
    app.ticket++;
    root.innerHTML = `<div class="authwrap"><section class="auth">${brand}<h1>管理员登录</h1><p>登录以管理本机短信与网络。</p><form id="login">${field("username", "用户名", "text", "value=admin readonly autocomplete=username")}${field("password", "管理员密码", "password", "required maxlength=128 autocomplete=current-password")}${submit("登录")}</form><p><a href="/basic">本机基础管理</a></p></section></div>`;
  }
  function shell(page, body) {
    const link = ([route, glyph]) =>
      `<a class="navlink ${page === route ? "active" : ""}" href="/${route}" data-route ${page === route ? 'aria-current="page"' : ""}>${icon(glyph)}${labels[route]}</a>`;
    const navigation = (historyOnly ? [navs] : [navs.slice(0, 6), navs.slice(6)])
      .map((group) => `<div class="nav-group">${group.map(link).join("")}</div>`)
      .join("");
    const device = historyOnly ? "云端历史" : app.status?.network?.hostname || "本机设备";
    const connection = app.status && !historyOnly
      ? `<span class="top-connection ${app.status.wifi_has_ip ? "online" : ""}"><i class="dot"></i>${app.status.wifi_has_ip ? "局域网已连接" : "局域网未就绪"}</span>`
      : "";
    root.innerHTML = `<div class="shell">
      <aside class="rail">${brand}<nav aria-label="主导航">${navigation}</nav>
      <div class="foot">${historyOnly ? "" : `<a href="/basic">基础管理 ↗</a>${button("logout", icon("logout") + " 退出登录", "ghost")}`}</div></aside>
      <div class="stage"><header class="top"><span>${labels[page]}</span><div class="top-device">${connection}<strong>${esc(device)}</strong></div></header>
      <main class="main" id="content">${body}</main></div></div>`;
  }
  function rows(list, box, columns = false, selected = "") {
    if (!list.length)
      return empty(box === "inbox" ? "暂无符合条件的来信" : "暂无发件任务");
    const inbox = box === "inbox";
    const body = list.map((r) => {
      const [state, stateClass] = inbox
        ? [r.read ? "已读" : "未读", r.read ? "" : "unread"]
        : outboxState(r);
      const summary = esc(r.excerpt || "（空正文）");
      const number = esc(inbox ? r.sender : r.to);
      const when = r.created || r.carrier_at || r.received_at;
      const status = tag(state, stateClass);
      return `<button type="button" class="msg${inbox && !r.read ? " is-unread" : ""}" data-open="${box}/${esc(r.id)}"${selected === r.id ? ' aria-current="true"' : ""}>
        <span class="msg-contact"><span class="avatar">${icon(inbox ? "mail" : "outbox")}</span><strong>${number}</strong></span>
        <span class="msg-summary">${summary}</span><span class="msg-state">${status}</span>
        ${columns ? `<span class="msg-time">${when ? esc(date(when)) : "—"}</span>` : ""}</button>`;
    }).join("");
    return columns
      ? `<div class="message-table"><div class="message-columns" aria-hidden="true"><span>${inbox ? "发件人" : "收件人"}</span><span>短信摘要</span><span>状态</span><span>${inbox ? "接收时间" : "创建时间"}</span></div>${body}</div>`
      : `<div class="message-list">${body}</div>`;
  }
  function overview(s, recent) {
    const bars =
      s.signal >= 0 && s.signal <= 31 ? Math.ceil((s.signal / 31) * 5) : 0;
    const metric = (destination, i, label, n) =>
      `<button class="metric" data-open="${destination}"><header>${icon(i)}${label}</header><strong>${num(n)}</strong></button>`;
    const mode = cellModes[s.cell_act] || (s.cell_registered ? "已注册" : "—");
    const state = cellStates[s.cell_reg] ?? (s.cell_registered ? "已注册" : "待注册");
    const attached = s.cell_attached === 1 ? "已附着" : s.cell_attached === 0 ? "未附着" : "—";
    const dbm = Number.isFinite(s.signal) && s.signal >= 0 && s.signal <= 31
      ? -113 + s.signal * 2 : null;
    const signal = dbm === null ? "未知" : `CSQ ${s.signal} · ${dbm} dBm`;
    const transport = { wifi: "Wi-Fi", cellular: "蜂窝网络" }[s.cloud_transport];
    const cloud = word(s.cloud_status) + (transport ? " · " + transport : "");
    const flashPercent = Number(s.app_partition_size) > 0 && Number(s.app_image_size) > 0
      ? Math.round((s.app_image_size / s.app_partition_size) * 100) : null;
    const appUse = flashPercent === null
      ? "未知"
      : `${sizeText(s.app_image_size)} / ${sizeText(s.app_partition_size)}（${flashPercent}%）`;
    return (
      title("设备概览", "查看短信收发、局域网与云同步状态。",
        button("compose", icon("write") + " 写短信", "primary")) +
      `<div class="metrics">${metric("inbox", "mail", "未读来信", s.unread)}${metric("outbox", "outbox", "待发任务", s.queued)}${metric("diagnostics", "cloud", "等待云同步", s.cloud_pending)}</div>
      <section class="panel recent-panel">${heading("最近来信", '<a href="/inbox" data-route>查看收件箱 →</a>')}${rows(recent.items, "inbox", true)}</section>
      <div class="overview-grid"><section class="panel status-panel">${heading("设备连接", '<a href="/diagnostics" data-route>设备信息 →</a>')}<div class="device-signal">
      <div>${tag(s.sms_tx_ready ? "短信通道已就绪" : "短信通道待就绪", s.sms_tx_ready ? "good" : "wait")}
      <p>${esc(s.network?.ssid || "Wi-Fi 未连接")}<small>${esc(s.network?.ip || "尚未取得 IP")}</small></p></div>
      <div class="radio" aria-label="信号强度 ${bars}/5">${Array.from({ length: 5 }, (_, i) => `<i class="${i >= bars ? "off" : ""}"></i>`).join("")}</div></div>
      ${kv("SIM 卡", s.sim_ready ? "已识别" : "待识别")}${kv("运营商", operatorText(s.cell_operator))}${kv("网络制式", mode)}${kv("注册状态", state)}${kv("数据附着", attached)}${kv("信号强度", signal)}${kv("通信模组", s.modem_responding ? (s.model || "在线") : "无应答")}${kv("收件", s.rx_description || (s.sms_rx_ready ? "就绪" : "待检测"))}${kv("存储剩余 / 总量", capacity(s.storage_free_bytes, s.storage_total_bytes))}${kv("云同步", cloud)}
      </section>
      <section class="panel runtime-panel">${heading("运行状态")}${kv("系统时间", s.time_trusted && s.now ? date(s.now) : "等待校时")}${kv("时间同步", s.time_trusted ? "已完成" : "未完成")}${kv("运行时长", uptimeText(s.uptime))}${kv("CPU 占用", Number.isFinite(s.cpu_percent) && s.cpu_percent >= 0 ? s.cpu_percent + " %" : "—")}${kv("CPU 温度", Number.isFinite(s.cpu_temp_c) ? s.cpu_temp_c + " °C" : "—")}${kv("固件 / UI", `${s.firmware || "—"} / ${s.ui_version || "—"}`)}${kv("应用占用", appUse)}${kv("运行分区", s.app_partition || "—")}${kv("Flash 总容量", sizeText(s.flash_size))}${kv("可用堆 / 最低堆", `${sizeText(s.free_heap)} / ${sizeText(s.min_heap)}`)}${kv("最大连续可用块", sizeText(s.largest_free_block))}${kv("最近云端确认", s.last_cloud_ack_at ? date(s.last_cloud_ack_at) : "尚无回执")}${kv("最早待同步", s.oldest_pending_at ? date(s.oldest_pending_at) : "—")}
      </section></div>`
    );
  }
  function listPage(box, selected = null) {
    const inbox = box === "inbox",
      historyUrl = app.settings?.history_url;
    const options = inbox
      ? `<div class="actions">${["全部", "未读"].map((s, i) => `<button data-unread="${i}" aria-pressed="${!!i === app.unread}">${s}</button>`).join("")}</div>`
      : `<select id="task-filter" aria-label="发件状态">${["", "queued", "waiting_network", "sending", "submitted", "partial", "unknown", "failed", "expired"].map((s) => `<option value="${s}" ${s === app.filter ? "selected" : ""}>${s ? word(s) : "全部状态"}</option>`).join("")}</select>`;
    return (
      title(
        labels[box],
        historyOnly
          ? "开发板离线时仍可查阅已同步的来信。"
          : inbox
            ? "保存在设备上的近期短信。"
            : "按任务追踪分片的提交结果。",
        !historyOnly && inbox && /^https:\/\//.test(historyUrl)
          ? `<a href="${esc(historyUrl)}" target="_blank" rel="noreferrer">云端历史 ↗</a>`
          : "",
      ) +
      `<div class="mailbox ${selected ? "has-detail" : ""}"><section class="panel mailbox-list">
        <div class="split filters">${options}${button("refresh", icon("refresh") + " 刷新", "ghost")}</div>
        ${rows(app.items, box, !selected, selected?.id)}${pager(app.mailboxTotal, app.mailboxPage, MAILBOX_PAGE_SIZE, "mailboxPage", labels[box] + "分页")}
      </section>${selected ? `<section class="mailbox-detail" aria-label="短信详情">${detail(box, selected)}</section>` : ""}</div>`
    );
  }
  async function autoRead(r) {
    if (!r || r.read || pendingRead.has(r.id)) return;
    pendingRead.add(r.id);
    try {
      const result = await api("inbox/" + encodeURIComponent(r.id), "PATCH", {
        read: true,
        base_state_version: Number(r.state_version) || 0,
      });
      r.read = true;
      if (result && Number.isFinite(Number(result.state_version)))
        r.state_version = Number(result.state_version);
    } catch {
      // Keep the message unread if the read state could not be persisted.
    } finally {
      pendingRead.delete(r.id);
    }
  }
  async function loadPage(box, page = 0) {
    const current = Math.max(Number(page) || 0, 0),
      query = new URLSearchParams({
        limit: String(MAILBOX_PAGE_SIZE),
        offset: String(current * MAILBOX_PAGE_SIZE),
      });
    if (box === "inbox" && app.unread) query.set("unread", "true");
    if (box === "outbox" && app.filter) query.set("status", app.filter);
    const generation = app.ticket;
    const result = await api(box + "?" + query);
    if (generation !== app.ticket) return false;
    const items = result.items || [],
      total = Number(result.total);
    app.mailboxTotal = Number.isFinite(total) && total >= 0
      ? total
      : current * MAILBOX_PAGE_SIZE + items.length;
    const pages = Math.max(1, Math.ceil(app.mailboxTotal / MAILBOX_PAGE_SIZE));
    if (current >= pages && current > 0) return loadPage(box, pages - 1);
    app.items = items;
    app.mailboxPage = current;
    app.mailbox = box;
    return true;
  }
  function detail(box, r) {
    const inbox = box === "inbox",
      number = inbox ? r.sender : r.to;
    const [state, stateClass] = inbox
      ? [r.read ? "已读" : "未读", r.read ? "" : "unread"]
      : outboxState(r);
    const reply =
      inbox && !historyOnly && /^(\+[1-9]\d{2,14}|1\d{10})$/.test(number);
    const carrierTime = r.carrier_at || (r.time_source === "modem" ? r.received_at : null);
    const deviceTime = r.created || (r.time_source === "modem" ? null : r.received_at);
    app.detail = r;
    return (
      `<a class="back" href="/${box}" data-route>← 返回${labels[box]}</a>` +
      `<article class="panel detail-panel">${heading(number, tag(state, stateClass))}<p class="detail-date">${esc(date(deviceTime || carrierTime))}</p><div class="bodytext">${esc(r.text)}</div>${r.raw_pdu ? kv("原始 PDU", r.raw_pdu) : ""}
 ${
   inbox
     ? kv("运营商短信时间", carrierTime ? date(carrierTime) : "无有效记录") +
       kv("设备入库时间", date(deviceTime)) + kv(
         "分片",
         `${r.parts_received}/${r.parts_total}${r.missing?.length ? " · 缺少 " + r.missing.join("、") : ""}`,
       )
     : kv("提交进度", `${r.parts_submitted}/${r.parts_total} 段`) +
       kv("送达状态", deliveryText(r.delivery_status)) +
       (r.delivery_status === "unconfirmed" ? '<p class="hint">已提交运营商；状态报告由运营商经模组返回，可能延迟或缺失。</p>' : "") +
       kv("来源", r.owner) +
       kv("任务编号", r.id) +
       (r.parts || [])
         .map((p) =>
           kv(
             `第 ${p.number} 段`,
             `${word(p.state)}${p.delivery ? " · " + deliveryText(p.delivery) : ""}${p.mr >= 0 ? " · MR " + p.mr : ""}${p.submitted_at ? " · " + date(p.submitted_at) : ""}${p.delivery_at ? " · " + date(p.delivery_at) : ""}`,
           ),
         )
         .join("") +
       (r.error ? kv("错误", r.error) : "") +
       (r.hold_reason ? kv("等待原因", word(r.hold_reason)) : "")
 }
 <div class="actions">${reply ? button("reply", "回复短信", "primary") : ""}${inbox ? button("mark", r.read ? "标为未读" : "标为已读") : ""}${!inbox && !["queued", "sending", "waiting_network"].includes(r.status) ? button("resend", "再次发送") : ""}${r.status === "waiting_network" ? button("abandon", "放弃等待") : ""}${button("refresh", "刷新", "ghost")}${inbox || !["queued", "sending", "waiting_network"].includes(r.status) ? button("delete", "删除", "danger") : ""}</div></article>`
    );
  }
  function composing() {
    return (
      title("写短信", "确认号码与预估分段后提交。") +
      `<form id="compose" class="compose-grid">
       <section class="panel">${templatePicker()}${contactList()}${field("to", "收件号码", "tel", `value="${esc(app.draft.to)}" list="contact-list" placeholder="+86 或国内手机号" required`)}
       <label class="field">短信正文<textarea name="text" rows="9" required placeholder="输入要发送的内容…">${esc(app.draft.text)}</textarea></label></section>
       <section class="panel compose-review">${heading("发送预览")}<output id="preview">填写正文后显示编码与分段</output>${submit("确认发送")}</section>
      </form>`
    );
  }
  function scheduledPage(data) {
    const items = [...(data.items || [])],
      runs = [...(data.records || [])].sort(
        (a, b) => (b.created || 0) - (a.created || 0),
      ),
      now = app.status?.now,
      trusted = app.status?.time_trusted && now,
      pending = items
        .filter((s) => s.status === "pending")
        .sort((a, b) => (a.at || 0) - (b.at || 0)),
      finished = items
        .filter((s) => s.status !== "pending")
        .sort(
          (a, b) =>
            (b.executed_at || b.created || 0) -
            (a.executed_at || a.created || 0),
        );
    app.scheduleItems = items;
    const repeatText = { none: "不重复", daily: "每天", weekly: "每周" };
    const statusTag = (s) =>
      s.enabled === false && s.status === "pending"
        ? tag("已停用", "")
        : s.status === "pending"
          ? tag("待执行", "wait")
          : s.status === "done"
            ? tag("已加入队列", "good")
            : tag("失败", "bad");
    const scheduleRow = (s) => `<div class="log-row">
      <div class="log-head"><strong>${esc(s.to)}</strong>${statusTag(s)}</div>
      <p class="sched-text">${esc(s.text)}</p>
      <span class="log-meta">计划 ${esc(date(s.at))} · ${esc(repeatText[s.repeat] || "不重复")} · ${num(s.parts_total || 1, " 段")} · 已执行 ${num(s.run_count || 0, " 次")}${s.executed_at ? ` · 最近执行 ${esc(date(s.executed_at))}` : ""}</span>
      ${s.error ? `<p class="log-reason">${esc(errors[s.error] || s.error)}</p>` : ""}
      <div class="actions">${s.outbox_id ? `<a href="/outbox/${esc(s.outbox_id)}" data-route>查看发件任务</a>` : ""}<button type="button" data-schedule-edit="${esc(s.id)}" class="ghost">编辑</button>${s.status === "pending" ? `<button type="button" data-schedule-toggle="${esc(s.id)}">${s.enabled === false ? "启用" : "停用"}</button>` : ""}<button type="button" data-schedule="${esc(s.id)}" class="danger">删除</button></div>
    </div>`;
    const runRow = (r) => `<div class="log-row">
      <div class="log-head"><strong>${esc(r.to)}</strong>${r.status === "accepted" ? tag("已加入队列", "good") : tag("失败", "bad")}</div>
      <p class="sched-text">${esc(r.text)}</p>
      <span class="log-meta">计划 ${esc(date(r.scheduled_at))} · 执行 ${esc(date(r.created))}${r.outbox_id ? ` · <a href="/outbox/${esc(r.outbox_id)}" data-route>发件任务</a>` : ""}</span>
      ${r.error ? `<p class="log-reason">${esc(errors[r.error] || r.error)}</p>` : ""}
    </div>`;
    const editing = app.scheduleEdit,
      atValue = editing ? localInputValue(editing.at) : "",
      repeat = editing?.repeat || "none",
      retry = Number(editing?.retry_minutes ?? 10),
      min = trusted ? localInputValue(now + 60) : "",
      formTitle = editing ? "编辑定时短信" : "新增定时短信",
      formSubmit = editing ? "保存修改" : "创建定时短信";
    return (
      title(
        "定时短信",
        "设置执行时间，到点后自动加入发件队列。",
        button("refresh", icon("refresh") + " 刷新"),
      ) +
      section(
        formTitle,
        `<form id="scheduled">${templatePicker()}${contactList()}<div class="two">${field("to", "收件号码", "tel", `value="${esc(editing?.to || "")}" list="contact-list" placeholder="+86 或国内手机号" required`)}${field("at", "执行时间", "datetime-local", `value="${esc(atValue)}" required${min ? ` min="${min}"` : ""}`)}</div><label class="field">短信正文<textarea name="text" rows="5" required placeholder="输入到点后发送的内容…">${esc(editing?.text || "")}</textarea></label><div class="two"><label class="field">重复<select name="repeat"><option value="none" ${repeat === "none" ? "selected" : ""}>不重复</option><option value="daily" ${repeat === "daily" ? "selected" : ""}>每天</option><option value="weekly" ${repeat === "weekly" ? "selected" : ""}>每周</option></select></label>${field("retry_minutes", "失败重试（分钟）", "number", `min=0 max=60 required value=${retry}`)}</div><p class="hint">设备时间：${trusted ? esc(date(now)) : "等待校时"} · 显示时区 ${zoneText()}${trusted ? "" : " · 取得可信时间后才会执行"}</p><p class="hint">重复任务每次执行后自动计算下一次；失败重试 0–60 分钟，0 表示不重试。</p><div class="actions">${submit(formSubmit)}${editing ? button("cancel-schedule-edit", "取消修改", "ghost") : ""}</div></form>`,
      ) +
      `<div class="cols"><div>${section("待执行", pending.length ? `<div class="log">${pending.map(scheduleRow).join("")}</div>` : empty("暂无待执行任务"))}${section("已结束", finished.length ? `<div class="log">${finished.map(scheduleRow).join("")}</div>` : empty("暂无已结束任务"))}</div><div>${section("执行记录", runs.length ? `<div class="log">${runs.map(runRow).join("")}</div>` : empty("暂无执行记录"))}</div></div>`
    );
  }
  function libraryPage() {
    const contacts = [...(app.library?.contacts || [])].sort(
        (a, b) =>
          (b.used_at || 0) - (a.used_at || 0) ||
          String(a.name || "").localeCompare(String(b.name || "")),
      ),
      templates = [...(app.library?.templates || [])].sort((a, b) =>
        String(a.name || "").localeCompare(String(b.name || "")),
      ),
      editing = app.libraryEdit,
      editContact = editing?.kind === "contacts" ? editing.item : null,
      editTemplate = editing?.kind === "templates" ? editing.item : null;
    const contactRow = (c) => `<div class="log-row">
      <div class="log-head"><strong>${esc(c.name)}</strong>${tag(c.group || "未分组", "")}</div>
      <span class="log-meta">${esc(c.phone)} · ${c.used_at ? "最近使用 " + esc(date(c.used_at)) : "尚未使用"}</span>
      <div class="actions"><button type="button" data-library-edit="contacts:${esc(c.id)}" class="ghost">编辑</button><button type="button" data-library-delete="contacts:${esc(c.id)}" class="danger">删除</button></div>
    </div>`;
    const templateRow = (t) => `<div class="log-row">
      <div class="log-head"><strong>${esc(t.name)}</strong></div>
      <p class="sched-text">${esc(t.text)}</p>
      <div class="actions"><button type="button" data-library-edit="templates:${esc(t.id)}" class="ghost">编辑</button><button type="button" data-library-delete="templates:${esc(t.id)}" class="danger">删除</button></div>
    </div>`;
    return (
      title(
        "联系人与模板",
        "常用号码和短信模板会保存在本机，写短信和定时短信页面可直接选用。",
        button("refresh", icon("refresh") + " 刷新"),
      ) +
      `<div class="cols"><div>${section(
        editContact ? "编辑联系人" : "新增联系人",
        `<form id="contact">${field("name", "名称", "text", `required maxlength=40 value="${esc(editContact?.name || "")}"`)}${field("phone", "手机号", "tel", `required value="${esc(editContact?.phone || "")}" placeholder="+86 或国内手机号"`)}${field("group", "分组", "text", `maxlength=20 value="${esc(editContact?.group || "")}" placeholder="例如 家人、客户"`)}<div class="actions">${submit(editContact ? "保存联系人" : "添加联系人")}${editContact ? button("cancel-library-edit", "取消修改", "ghost") : ""}</div></form>`,
      )}${section("联系人", contacts.length ? `<div class="log">${contacts.map(contactRow).join("")}</div>` : empty("暂无联系人"))}</div><div>${section(
        editTemplate ? "编辑模板" : "新增模板",
        `<form id="template">${field("name", "模板名称", "text", `required maxlength=40 value="${esc(editTemplate?.name || "")}"`)}<label class="field">短信正文<textarea name="text" rows="5" required placeholder="输入模板内容…">${esc(editTemplate?.text || "")}</textarea></label><div class="actions">${submit(editTemplate ? "保存模板" : "添加模板")}${editTemplate ? button("cancel-library-edit", "取消修改", "ghost") : ""}</div></form>`,
      )}${section("模板", templates.length ? `<div class="log">${templates.map(templateRow).join("")}</div>` : empty("暂无模板"))}</div></div>`
    );
  }
  function settings(keys) {
    const s = app.settings,
      n = app.status?.network || {},
      tokenNote = s.token_set
        ? "上报令牌已保存，页面不会回显。"
        : "尚未保存上报令牌。",
      keyList = keys.length
        ? keys
            .map(
              (k) =>
                `<div class="kv"><span>${esc(k.owner)}<small class="hint mono">${esc(k.id)}</small></span><button data-revoke="${esc(k.id)}" class="danger">撤销</button></div>`,
            )
            .join("")
        : '<p class="hint">尚未签发调用凭据。新签发的 Key 仅显示一次，请及时保存。</p>';
    return (
      title("系统设置", "管理网络、云同步、安全与显示选项。") +
      `<div class="settings-grid">
      ${section(
        "Wi-Fi 网络",
        `<p class="muted">${esc(n.ssid || "尚未连接")} · ${esc(n.ip || "")} · ${esc(n.trial === "idle" ? "待机" : word(n.trial))}</p><form id="wifi">${field("ssid", "新网络名称", "text", "required maxlength=32")}${field("password", "Wi-Fi 密码", "password", "maxlength=63 autocomplete=new-password")}${submit("试连并保存")}</form>`,
      )}
      ${section(
        "云同步策略",
        `<form id="cloud-sync"><p class="muted">Wi-Fi 断开时，可使用 SIM 卡流量同步。</p><label class="field">允许使用蜂窝网络同步<select name="allow_cellular_sync"><option value="no" ${s.allow_cellular_sync ? "" : "selected"}>关闭</option><option value="yes" ${s.allow_cellular_sync ? "selected" : ""}>开启</option></select></label>${submit("保存云同步设置")}</form>`,
      )}
      ${section(
        "Cloudflare 同步",
        `<p class="muted">填写 Worker 上报地址与设备凭据后，本机来信会在网络恢复时补传。上报基址只填写 HTTPS 协议与主机，末尾不加斜杠。</p><form id="cloud">${field("cloud_url", "Worker 上报基址", "url", `required maxlength=160 value="${esc(s.cloud_url)}" placeholder="https://sms-ingest.example.com"`)}${field("device_id", "设备 ID", "text", `required maxlength=64 value="${esc(s.device_id)}" placeholder="gateway-01"`)}<label class="field">上报令牌<input name="token" type="password" minlength="16" maxlength="220" autocomplete="new-password" ${s.token_set ? 'placeholder="已设置，留空保持不变"' : 'placeholder="与 Worker DEVICE_TOKEN 相同" required'}></label>${field("history_url", "云端历史页地址", "url", `maxlength=160 value="${esc(s.history_url)}" placeholder="https://sms-history.example.com/"`)}<p class="hint">${tokenNote}</p>${submit("保存 Cloudflare 同步")}</form>${s.history_url ? `<p class="hint"><a href="${esc(s.history_url)}" target="_blank" rel="noreferrer">打开云端历史 ↗</a></p>` : ""}`,
      )}
      ${section(
        "Cloudflare 穿透",
        `<p class="muted">保存公网入口地址，便于从外网访问管理页或调用业务 API。Tunnel 连接器仍需在现场主机运行。</p><p class="hint">本机主机名 ${esc(n.hostname || "—")} · 局域网地址 ${esc(n.ip || "—")}</p><form id="tunnel">${field("admin_url", "实时管理公网地址", "url", `maxlength=160 value="${esc(s.admin_url)}" placeholder="https://sms-admin.example.com"`)}${field("api_url", "业务 API 公网地址", "url", `maxlength=160 value="${esc(s.api_url)}" placeholder="https://sms-api.example.com"`)}${submit("保存穿透地址")}</form>${s.admin_url ? `<p class="hint"><a href="${esc(s.admin_url)}" target="_blank" rel="noreferrer">打开公网管理入口 ↗</a></p>` : ""}`,
      )}
      ${section(
        "业务 API Key",
        `${keyList}<form id="issue">${field("owner", "调用方标识", "text", 'required maxlength=40 placeholder="例如 workbench"')}${submit("签发 Key")}</form><output id="new-key"></output>`,
      )}
      ${section(
        "发送限额",
        `<form id="limits"><div class="two">${field("minute", "每分钟段数", "number", `required min=1 max=100 value=${Number(s.minute)}`)}${field("day", "24 小时段数", "number", `required min=1 max=10000 value=${Number(s.day)}`)}</div><div class="two">${field("client_minute", "每个调用方 / 分钟", "number", "required min=1 max=100 value=" + Number(s.client_minute ?? 3))}${field("client_day", "每个调用方 / 24 小时", "number", "required min=1 max=10000 value=" + Number(s.client_day ?? 30))}</div>${submit("保存限额")}</form>`,
      )}
      ${section(
        "修改管理员密码",
        `<form id="password">${field("old", "当前密码", "password", "required autocomplete=current-password")}${field("password", "新密码", "password", "required minlength=10 maxlength=128 autocomplete=new-password")}${submit("保存密码")}</form>`,
      )}
      ${section(
        "配置备份",
        `<p class="muted">备份包含 Wi-Fi 密码、云同步令牌、业务 API Key、限额、联系人和模板，请妥善保管文件。</p><p class="hint"><a href="/api/v1/backup">下载配置备份</a></p><label class="field">选择备份文件<input type="file" id="backup-file" accept="application/json,.json"></label>${button("restore-backup", "恢复配置")}`,
      )}
      ${section(
        "前端资源地址",
        `<form id="cdn">${field("url", "HTTPS CDN 基址", "url", `required value="${esc(s.asset_base_url)}" placeholder="https://cdn.example.com/4gwifi/"`)}<div class="actions">${submit("校验并保存")}${button("reset-assets", "恢复本机界面")}</div></form>`,
      )}
      ${section(
        "显示时区",
        `<form id="timezone"><label class="field">UTC 偏移（小时）<input type="number" name="utc_hours" min="-12" max="14" step="0.25" value="${Number(s.utc_offset ?? 480) / 60}" required></label><p class="hint">向东为正，例如中国为 +8；支持 15 分钟粒度。</p>${submit("保存时区")}</form>`,
      )}
      </div>`
    );
  }
  function capacity(bytes, total) {
    return Number.isFinite(bytes) && Number.isFinite(total)
      ? (bytes / 1024).toFixed(1) + " / " + (total / 1024).toFixed(1) + " KiB" : "未知";
  }
  const cellStates = {
    0: "未注册",
    1: "已注册（本地）",
    2: "正在搜索",
    3: "注册被拒绝",
    4: "状态未知",
    5: "已注册（漫游）",
  };
  const cellModes = {
    0: "GSM",
    1: "GSM Compact",
    2: "WCDMA（3G）",
    3: "GERAN",
    4: "WCDMA HSDPA",
    5: "WCDMA HSUPA",
    6: "WCDMA HSPA+",
    7: "LTE（4G）",
    8: "EC-GSM-IoT",
    9: "NB-IoT",
    10: "5G NR",
  };
  const operatorNames = {
    46000: "中国移动",
    46002: "中国移动",
    46004: "中国移动",
    46007: "中国移动",
    46008: "中国移动",
    46013: "中国移动",
    46001: "中国联通",
    46006: "中国联通",
    46009: "中国联通",
    46010: "中国联通",
    46003: "中国电信",
    46005: "中国电信",
    46011: "中国电信",
    46012: "中国电信",
    46015: "中国广电",
  };
  const operatorAliases = [
    [/MOBILE|CMCC|CHN-?CM/i, "中国移动"],
    [/UNICOM|CUCC|CHN-?CU/i, "中国联通"],
    [/TELECOM|CTCC|CHN-?CT/i, "中国电信"],
    [/BROADNET|CBN/i, "中国广电"],
  ];
  function operatorText(value) {
    const raw = String(value ?? "").trim();
    if (!raw) return "未识别";
    const name =
      operatorNames[raw] ||
      operatorAliases.find(([pattern]) => pattern.test(raw))?.[1];
    return !name || name === raw ? raw : `${name}（${raw}）`;
  }
  function sizeText(value) {
    const n = Number(value);
    if (!Number.isFinite(n) || n <= 0) return "未知";
    return n >= 1048576
      ? (n / 1048576).toFixed(2) + " MiB"
      : Math.round(n / 1024) + " KiB";
  }
  function uptimeText(value) {
    const n = Number(value);
    if (!Number.isFinite(n) || n < 0) return "—";
    const days = Math.floor(n / 86400),
      hours = Math.floor((n % 86400) / 3600),
      minutes = Math.floor((n % 3600) / 60);
    return days ? `${days} 天 ${hours} 小时` : hours ? `${hours} 小时 ${minutes} 分` : `${minutes} 分钟`;
  }
  function logList(list, message) {
    if (!list.length) return empty(message);
    return `<div class="log">${list.map((l) => `<div class="log-row">
      <div class="log-head"><strong>${esc(l.owner)} · ${esc(l.operation)}</strong>${tag(l.error ? "失败" : "成功", l.error ? "bad" : "good")}</div>
      ${l.error ? `<p class="log-reason">${esc(l.error)}</p>` : ""}
      <span class="log-meta">${l.result ? "HTTP " + esc(l.result) + " · " : ""}${esc(l.request_id || "—")} · ${esc(date(l.created))}</span>
    </div>`).join("")}</div>`;
  }
  function pageNumbers(page, pages) {
    if (pages <= 7)
      return Array.from({ length: pages }, (_, i) => i);
    const wanted = [0, 1, page - 1, page, page + 1, pages - 2, pages - 1]
      .filter((i) => i >= 0 && i < pages);
    const sorted = [...new Set(wanted)].sort((a, b) => a - b);
    return sorted.flatMap((i, n) =>
      n && i - sorted[n - 1] > 1 ? [null, i] : [i],
    );
  }
  function pager(total, page, size, attr, label) {
    const pages = Math.max(1, Math.ceil(Number(total || 0) / size));
    const current = Math.min(Math.max(Number(page) || 0, 0), pages - 1);
    const key = attr.replace(/[A-Z]/g, (c) => "-" + c.toLowerCase());
    const navButton = (target, text, disabled) =>
      `<button type="button" data-${key}="${target}" ${disabled ? "disabled" : ""}>${text}</button>`;
    return `<nav class="pager" aria-label="${esc(label)}"><span class="pager-info">共 ${num(total, " 条")} · 第 ${current + 1} / ${pages} 页</span>${
      pages > 1
        ? `<div class="pager-buttons">${navButton(current - 1, "上一页", current === 0)}${pageNumbers(current, pages)
            .map((i) =>
              i === null
                ? '<span class="pager-gap" aria-hidden="true">…</span>'
                : `<button type="button" data-${key}="${i}"${i === current ? ' aria-current="page"' : ""}>${i + 1}</button>`,
            )
            .join("")}${navButton(current + 1, "下一页", current === pages - 1)}</div>`
        : ""
    }</nav>`;
  }
  const LOG_PAGE_SIZE = 10;
  function logsPage(logs) {
    app.logs = [...logs].sort((a, b) => (b.created || 0) - (a.created || 0));
    const pages = Math.max(1, Math.ceil(app.logs.length / LOG_PAGE_SIZE));
    app.logPage = Math.min(Math.max(Number(app.logPage) || 0, 0), pages - 1);
    const page = app.logPage,
      visible = app.logs.slice(
        page * LOG_PAGE_SIZE,
        (page + 1) * LOG_PAGE_SIZE,
      );
    return (
      title(
        "操作日志",
        "查看管理员与业务 API 的近期操作记录。",
        button("refresh", icon("refresh") + " 刷新"),
      ) + section("近期操作", logList(visible, "暂无操作记录") + pager(app.logs.length, page, LOG_PAGE_SIZE, "logPage", "操作日志分页"))
    );
  }
  function probeResult(r) {
    if (!r) return '<p class="hint">输入域名或 IP，探测 DNS、TCP 和可选 TLS 握手。</p>';
    const line = (name, value, x) =>
      `<div class="log-row"><div class="log-head"><strong>${name}</strong>${tag(x ? "成功" : "失败", x ? "good" : "bad")}</div><span class="log-meta">${esc(value)}</span></div>`;
    const dns = r.dns?.ok
      ? `${r.dns.address || "已解析"} · ${r.dns.ms || 0} ms`
      : r.dns?.error || "失败";
    const tcp = r.tcp?.ok
      ? `${r.tcp.ms || 0} ms`
      : r.tcp?.error || "失败";
    const tls = !r.tls || r.tls.error === "not_requested"
      ? "未探测"
      : r.tls.ok
        ? `${r.tls.ms || 0} ms`
        : r.tls.error || "失败";
    return `<div class="log">${line("DNS", dns, r.dns?.ok)}${line("TCP", tcp, r.tcp?.ok)}${r.tls && r.tls.error !== "not_requested" ? line("TLS", tls, r.tls?.ok) : ""}</div>`;
  }
  function diagnostics(s, logs) {
    const flash = Number(s.app_partition_size) > 0 && Number(s.app_image_size) > 0
      ? `${sizeText(s.app_image_size)} / ${sizeText(s.app_partition_size)}（${Math.round((s.app_image_size / s.app_partition_size) * 100)}%）`
      : "未知";
    const dbm = Number.isFinite(s.signal) && s.signal >= 0 && s.signal <= 31
      ? -113 + s.signal * 2 : null;
    const failures = logs.filter((l) => l.error);
    return (
      title(
        "设备信息",
        "状态采集自本机。",
        button("refresh", icon("refresh") + " 刷新"),
      ) +
      `<div class="diag-grid">
      ${section(
        "系统与固件",
        kv("固件版本", s.firmware) +
          kv("界面版本", s.ui_version || "—") +
          kv("系统时间", s.time_trusted && s.now ? date(s.now) : "等待校时") +
          kv("运行时长", uptimeText(s.uptime)) +
          kv("CPU 占用", Number.isFinite(s.cpu_percent) && s.cpu_percent >= 0 ? s.cpu_percent + " %" : "—") +
          kv("运行分区", s.app_partition || "—") +
          kv("应用占用", flash) +
          kv("Flash 总容量", sizeText(s.flash_size)) +
          kv("当前可用堆", sizeText(s.free_heap)) +
          kv("最低可用堆", sizeText(s.min_heap)) +
          kv("最大连续可用块", sizeText(s.largest_free_block)) +
          kv("模组任务最低剩余栈", num(s.modem_stack_free, " B")),
      )}
      ${section(
        "模组与蜂窝",
        kv("模组型号", s.model || "尚未识别") +
          kv("模组固件", s.revision || "尚未识别") +
          kv("模组通信", s.modem_responding ? "有应答" : "无应答") +
          kv("运营商", operatorText(s.cell_operator)) +
          kv("SIM 号码", s.cell_number || (s.sim_ready ? "SIM 卡未提供" : "待识别")) +
          kv("网络制式", cellModes[s.cell_act] || "—") +
          kv("注册状态", cellStates[s.cell_reg] ?? (s.cell_registered ? "已注册" : "—")) +
          kv("数据附着", s.cell_attached === 1 ? "已附着" : s.cell_attached === 0 ? "未附着" : "—") +
          kv("蜂窝信号", dbm === null ? "未知" : `CSQ ${s.signal} · ${dbm} dBm`) +
          (s.signal_history?.length ? kv("近期信号", s.signal_history.slice(-6).map((v) => `CSQ ${v}`).join(" → ")) : "") +
          kv("收件通道", s.rx_description || (s.sms_rx_ready ? "就绪" : "待就绪")) +
          (["stored", "direct"].includes(s.rx_mode) ? kv("接收方式", word(s.rx_mode)) : "") +
          (s.rx_blocked_slots ? kv("模组待补读", s.rx_blocked_slots + " 个已记录槽位 · " + s.rx_slot_description) : "") +
          kv("直报丢失计数", s.rx_direct_lost ?? "—") +
          kv("发件通道", s.sms_tx_ready ? "就绪" : "待就绪") +
          kv("接收异常计数", s.rx_errors || 0),
      )}
      ${section(
        "存储与归档",
        kv("本地存储", s.storage_writable ? "可写" : "只读或不可用") +
          kv("本机来信", num(s.inbox_count, " 封")) +
          kv("文件系统剩余 / 总量", capacity(s.storage_free_bytes, s.storage_total_bytes)) +
          kv("完整来信已用 / 预算", capacity(s.inbox_complete_bytes, s.inbox_budget)) +
          kv("未完成分片已用 / 预算", capacity(s.fragment_bytes, s.fragment_budget)) +
          kv("发件已用 / 预算", capacity(s.outbox_bytes, s.outbox_budget)) +
          kv("可用记录索引", s.record_slots_free ?? "—") +
          kv("发件队列峰值", num(s.queue_high_water, " 条")),
      )}
      ${section(
        "云同步诊断",
        kv("当前状态", word(s.cloud_status)) +
          kv("同步网络", { wifi: "Wi-Fi", cellular: "蜂窝网络" }[s.cloud_transport] || "—") +
          kv("待同步", num(s.cloud_pending, " 封")) +
          kv("最早待同步", s.oldest_pending_at ? date(s.oldest_pending_at) : "—") +
          kv("最近云端确认", s.last_cloud_ack_at ? date(s.last_cloud_ack_at) : "尚无回执") +
          kv("上报基址", app.settings?.cloud_url || "尚未配置") +
          kv("上报令牌", app.settings?.token_set ? "已设置" : "尚未设置") +
          kv("云端历史页", app.settings?.history_url || "尚未配置") +
          (s.cloud_last_error
            ? kv("最近一次失败", s.cloud_error_description || s.cloud_last_error) +
              kv("失败时间", date(s.cloud_error_at)) +
              kv("关联来信", s.cloud_error_message_id) +
              (s.cloud_last_http ? kv("HTTP 状态", s.cloud_last_http) : "")
            : "") +
          (s.cloud_retry_in ? kv("下次重试", s.cloud_retry_in + " 秒后") : ""),
      )}
      ${section(
        "网络探测",
        `<form id="probe"><div class="two">${field("host", "域名或 IP", "text", `required maxlength=120 value="${esc(app.probe?.host || "")}" placeholder="example.com"`)}${field("port", "端口", "number", `required min=1 max=65535 value=${Number(app.probe?.port || 443)}`)}</div><label class="field">探测类型<select name="tls"><option value="no" ${app.probe?.tls ? "" : "selected"}>仅 TCP</option><option value="yes" ${app.probe?.tls ? "selected" : ""}>TCP + TLS</option></select></label>${submit("开始探测")}</form>${probeResult(app.probe)}`,
      )}
      ${section(
        "最近失败请求",
        logList(failures.slice(0, 5), "暂无失败记录"),
        '<a href="/logs" data-route>操作日志 →</a>',
      )}
      </div>`
    );
  }
  async function render() {
    const { page, id } = readRoute(location.pathname) || { page: navs[0][0] };
    const version = ++app.ticket;
    app.page = page;
    if (page !== "scheduled")
      app.scheduleEdit = null;
    if (page !== "library")
      app.libraryEdit = null;
    if (!root.querySelector(".shell")) shell(page, empty("正在读取数据…"));
    try {
      let body;
      if (!historyOnly && ["home", "scheduled", "logs", "diagnostics", "settings"].includes(page))
        app.status = await api("status");
      if (version !== app.ticket) return;
      if (!historyOnly && (!app.settings || page === "settings"))
        app.settings = await api("admin/settings");
      if (version !== app.ticket) return;
      if (!historyOnly && ["compose", "scheduled", "library"].includes(page))
        app.library = await api("library");
      if (version !== app.ticket) return;
      if (page === "home")
        body = overview(app.status, await api("inbox?limit=4"));
      else if (page === "inbox" || page === "outbox") {
        const preferred = app.mailbox === page ? app.mailboxPage : 0;
        if ((!id || app.mailbox !== page) && !(await loadPage(page, preferred))) return;
        const selected = id ? await api(page + "/" + encodeURIComponent(id)) : null;
        if (version !== app.ticket) return;
        if (selected && page === "inbox") await autoRead(selected);
        if (version !== app.ticket) return;
        if (selected) app.items = app.items.map((item) => item.id === selected.id
          ? { ...item, status: selected.status, read: selected.read }
          : item);
        body = listPage(page, selected);
      } else if (page === "compose") body = composing();
      else if (page === "scheduled") body = scheduledPage(await api("schedules"));
      else if (page === "library") body = libraryPage();
      else if (page === "settings") body = settings(await api("admin/keys"));
      else if (page === "logs") body = logsPage(await api("diagnostics/audit"));
      else body = diagnostics(app.status, await api("diagnostics/audit"));
      if (version === app.ticket) {
        shell(page, body);
        if (page === "compose" && app.draft.text) preview();
      }
    } catch (e) {
      if (version === app.ticket)
        shell(
          page,
          `<section class="error">${esc(e.message)}　${button("refresh", "重新读取")}</section>`,
        );
    }
  }
  function confirmAction(titleText, message, yes = "确认") {
    return new Promise((resolve) => {
      const d = document.createElement("dialog");
      d.innerHTML = `<h2>${esc(titleText)}</h2><p>${esc(message)}</p><form method="dialog" class="actions"><button value="cancel">取消</button><button class="primary" value="yes">${esc(yes)}</button></form>`;
      document.body.append(d);
      d.addEventListener(
        "close",
        () => {
          const ok = d.returnValue === "yes";
          d.remove();
          resolve(ok);
        },
        { once: true },
      );
      d.showModal();
    });
  }
  function preview() {
    clearTimeout(app.timer);
    const text = app.draft.text,
      el = document.querySelector("#preview");
    if (!text || !el) return;
    app.timer = setTimeout(async () => {
      try {
        const v = await api("sms/preview", "POST", { text });
        if (text === app.draft.text)
          el.textContent = `${v.encoding} · 预计计费 ${v.parts_total} 段`;
      } catch (e) {
        if (text === app.draft.text) el.textContent = e.message;
      }
    }, 350);
  }
  root.addEventListener("input", (e) => {
    if (e.target.form?.id === "compose") {
      app.draft[e.target.name] = e.target.value;
      app.draft.key = "";
      if (e.target.name === "text") preview();
    }
  });
  root.addEventListener("change", (e) => {
    if (e.target.id === "task-filter") {
      app.filter = e.target.value;
      app.mailbox = "";
      render();
    }
    if (e.target.matches?.("[data-template]")) {
      const template = (app.library?.templates || []).find(
        (t) => t.id === e.target.value,
      );
      const form = e.target.form;
      const area = form?.querySelector('textarea[name="text"]');
      if (template && area) {
        area.value = template.text;
        if (typeof Event !== "undefined")
          area.dispatchEvent(new Event("input", { bubbles: true }));
      }
    }
  });
  root.addEventListener("submit", async (e) => {
    e.preventDefault();
    const f = e.target;
    if (f.dataset.busy) return;
    f.dataset.busy = "1";
    const b = f.querySelector('[type="submit"]');
    if (b) b.disabled = true;
    const d = Object.fromEntries(new FormData(f));
    try {
      switch (f.id) {
        case "login":
          await api("session", "POST", d);
          await start();
          break;
        case "compose": {
          const v = await api("sms/preview", "POST", { text: d.text });
          if (
            !(await confirmAction(
              "确认发送",
              `向 ${d.to} 发送 ${v.parts_total} 段短信，运营商可能按段计费。`,
              "发送",
            ))
          )
            break;
          app.draft.key ||= Array.from(
            crypto.getRandomValues(new Uint8Array(16)),
            (byte) => byte.toString(16).padStart(2, "0"),
          ).join("");
          const r = await api("outbox", "POST", d, {
            "Idempotency-Key": app.draft.key,
          });
          app.draft = { to: "", text: "", key: "" };
          app.mailbox = "";
          if (app.library?.contacts?.length)
            void api("contacts/touch", "POST", { phone: d.to }).catch(() => {});
          navigate("/outbox/" + r.id);
          flash("已受理，可在此查看提交进度。");
          break;
        }
        case "scheduled": {
          const at = epochFromLocalInput(d.at);
          if (!at) throw Error("请选择有效的执行时间。");
          const editing = app.scheduleEdit;
          const body = {
            to: d.to,
            text: d.text,
            at,
            repeat: d.repeat,
            retry_minutes: Number(d.retry_minutes),
          };
          if (editing)
            await api("schedules/" + editing.id, "PATCH", body);
          else
            await api("schedules", "POST", body);
          app.scheduleEdit = null;
          if (app.library?.contacts?.length)
            void api("contacts/touch", "POST", { phone: d.to }).catch(() => {});
          await render();
          flash(editing ? "定时短信已更新。" : "定时短信已创建。");
          break;
        }
        case "contact": {
          const editing = app.libraryEdit;
          const body = { name: d.name, phone: d.phone, group: d.group };
          if (editing?.kind === "contacts")
            await api("contacts/" + editing.item.id, "PATCH", body);
          else
            await api("contacts", "POST", body);
          app.libraryEdit = null;
          await render();
          flash(editing ? "联系人已更新。" : "联系人已添加。");
          break;
        }
        case "template": {
          const editing = app.libraryEdit;
          const body = { name: d.name, text: d.text };
          if (editing?.kind === "templates")
            await api("templates/" + editing.item.id, "PATCH", body);
          else
            await api("templates", "POST", body);
          app.libraryEdit = null;
          await render();
          flash(editing ? "模板已更新。" : "模板已添加。");
          break;
        }
        case "wifi":
          await api("settings/wifi/test", "POST", d);
          flash("已开始试连，60 秒内完成。连接中断时请切换至设备所在网络。");
          break;
        case "probe": {
          const host = String(d.host || "").trim();
          const port = Number(d.port);
          const tls = d.tls === "yes";
          const result = await api("diagnostics/probe", "POST", {
            host,
            port,
            tls,
          });
          app.probe = { host, port, tls, ...result };
          await render();
          flash("网络探测完成。");
          break;
        }
        case "cloud":
          await api("admin/settings", "PATCH", {
            cloud_url: d.cloud_url,
            device_id: d.device_id,
            token: d.token,
            history_url: d.history_url,
          });
          await render();
          flash("Cloudflare 同步配置已保存。");
          break;
        case "tunnel":
          await api("admin/settings", "PATCH", {
            admin_url: d.admin_url,
            api_url: d.api_url,
          });
          await render();
          flash("穿透地址已保存。");
          break;
        case "cloud-sync":
          await api("admin/settings", "PATCH", { allow_cellular_sync: d.allow_cellular_sync === "yes" });
          app.settings.allow_cellular_sync = d.allow_cellular_sync === "yes";
          flash("云同步设置已保存。");
          break;
        case "issue": {
          const r = await api("admin/keys", "POST", d);
          await render();
          const el = document.querySelector("#new-key");
          if (el)
            el.innerHTML = `<p>请复制本次签发的 Key，仅显示一次。</p><code class="token">${esc(r.token)}</code>`;
          break;
        }
        case "password":
          await api("admin/password", "POST", d);
          app.csrf = "";
          login();
          flash("密码已修改，请重新登录。");
          break;
        case "timezone": {
          const hours = Number(d.utc_hours),
            offset = Math.round(hours * 60);
          if (!Number.isFinite(hours) || offset < -720 || offset > 840 || offset % 15)
            throw Error("请输入 -12 到 +14 之间、以 15 分钟为步进的小时数。");
          await api("admin/settings", "PATCH", { utc_offset: offset });
          app.settings.utc_offset = offset;
          flash("显示时区已保存。");
          break;
        }
        case "limits":
          await api("admin/settings", "PATCH", {
            minute: Number(d.minute),
            day: Number(d.day),
            client_minute: Number(d.client_minute),
            client_day: Number(d.client_day),
          });
          flash("发送限额已保存。");
          break;
        case "cdn": {
          const t = await api("admin/assets/test", "POST", {
            asset_base_url: d.url,
          });
          location.assign(
            "/assets/check?test=" + encodeURIComponent(t.test_id),
          );
          break;
        }
      }
    } catch (err) {
      flash(err.message);
    } finally {
      delete f.dataset.busy;
      if (b) b.disabled = false;
    }
  });
  root.addEventListener("click", async (e) => {
    const link = e.target.closest("a[data-route]");
    if (link) {
      if (e.defaultPrevented || e.button !== 0 || e.ctrlKey || e.metaKey || e.shiftKey || e.altKey)
        return;
      e.preventDefault();
      navigate(link.getAttribute("href"));
      return;
    }
    const b = e.target.closest("button");
    if (!b || b.disabled) return;
    const a = b.dataset.do;
    try {
      if (b.dataset.open) {
        navigate("/" + b.dataset.open);
        return;
      }
      if (b.dataset.unread !== undefined) {
        app.unread = b.dataset.unread === "1";
        app.mailbox = "";
        await render();
        return;
      }
      if (b.dataset.revoke) {
        if (!(await confirmAction("撤销 API Key", "该凭据将立即失效。")))
          return;
        await api("admin/keys/" + b.dataset.revoke, "DELETE");
        await render();
        return;
      }
      if (b.dataset.scheduleEdit) {
        app.scheduleEdit =
          app.scheduleItems.find((s) => s.id === b.dataset.scheduleEdit) || null;
        await render();
        return;
      }
      if (b.dataset.scheduleToggle) {
        const item = app.scheduleItems.find(
          (s) => s.id === b.dataset.scheduleToggle,
        );
        if (!item) return;
        await api("schedules/" + item.id, "PATCH", { enabled: item.enabled === false });
        await render();
        return;
      }
      if (b.dataset.libraryEdit) {
        const [kind, id] = b.dataset.libraryEdit.split(":");
        const item = (app.library?.[kind] || []).find((v) => v.id === id);
        if (!item) return;
        app.libraryEdit = { kind, item };
        await render();
        return;
      }
      if (b.dataset.libraryDelete) {
        const [kind, id] = b.dataset.libraryDelete.split(":");
        const label = kind === "contacts" ? "联系人" : "模板";
        if (!(await confirmAction(`删除${label}`, "删除后无法恢复。", "删除")))
          return;
        await api(`${kind}/${id}`, "DELETE");
        if (app.libraryEdit?.item?.id === id) app.libraryEdit = null;
        await render();
        flash(`${label}已删除。`);
        return;
      }
      if (b.dataset.schedule) {
        if (
          !(await confirmAction(
            "删除定时短信",
            "尚未执行的任务会被取消；已有的执行记录不会删除。",
            "删除",
          ))
        )
          return;
        await api("schedules/" + b.dataset.schedule, "DELETE");
        await render();
        flash("定时短信已删除。");
        return;
      }
      if (b.dataset.logPage !== undefined) {
        const next = Number(b.dataset.logPage),
          pages = Math.max(1, Math.ceil(app.logs.length / LOG_PAGE_SIZE));
        if (!Number.isInteger(next) || next < 0 || next >= pages || next === app.logPage)
          return;
        app.logPage = next;
        if (app.page === "logs") {
          shell("logs", logsPage(app.logs));
          window.scrollTo(0, 0);
        }
        return;
      }
      if (b.dataset.mailboxPage !== undefined) {
        if (!["inbox", "outbox"].includes(app.page)) return;
        const next = Number(b.dataset.mailboxPage),
          pages = Math.max(1, Math.ceil(app.mailboxTotal / MAILBOX_PAGE_SIZE));
        if (!Number.isInteger(next) || next < 0 || next >= pages || next === app.mailboxPage)
          return;
        if (await loadPage(app.page, next)) {
          const selected = readRoute(location.pathname)?.id ? app.detail : null;
          shell(app.page, listPage(app.page, selected));
          window.scrollTo(0, 0);
        }
        return;
      }
      if (!a) return;
      b.disabled = true;
      if (a === "compose") navigate("/compose");
      else if (a === "refresh") {
        if (!["inbox", "outbox"].includes(app.page)) app.mailbox = "";
        if (app.page === "diagnostics") {
          await api("diagnostics/refresh", "POST", {});
          flash("已请求模组刷新。");
        }
        await render();
      } else if (a === "cancel-schedule-edit") {
        app.scheduleEdit = null;
        await render();
      } else if (a === "cancel-library-edit") {
        app.libraryEdit = null;
        await render();
      } else if (a === "restore-backup") {
        const file = document.querySelector("#backup-file")?.files?.[0];
        if (!file) {
          flash("请选择备份文件。");
          return;
        }
        let data;
        try {
          data = JSON.parse(await file.text());
        } catch {
          flash("备份文件不是有效的 JSON。");
          return;
        }
        if (
          !(await confirmAction(
            "恢复配置",
            "将覆盖云同步、显示、限额、联系人和模板等配置；Wi-Fi 需重启后生效。",
            "恢复",
          ))
        )
          return;
        await api("backup", "POST", data);
        await render();
        flash("配置已恢复；Wi-Fi 和云连接类改动请重启设备后生效。");
      } else if (a === "logout") {
        await api("session", "DELETE");
        app.csrf = "";
        app.settings = null;
        app.mailbox = "";
        app.items = [];
        app.detail = null;
        app.draft = { to: "", text: "", key: "" };
        login();
      } else if (a === "abandon") {
        if (
          await confirmAction(
            "放弃等待发送？",
            "已提交的分片将保留记录，尚未提交的分片将停止发送。",
          )
        ) {
          await api("outbox/" + app.detail.id + "/cancel", "POST", {});
          await render();
        }
      } else if (a === "resend") {
        if (
          ["partial", "unknown"].includes(app.detail.status) &&
          !(await confirmAction(
            "再次创建发件任务？",
            "此前可能已有分片提交。再次发送可能造成重复接收和计费。",
            "继续编辑",
          ))
        )
          return;
        app.draft = { to: app.detail.to, text: app.detail.text, key: "" };
        navigate("/compose");
      } else if (a === "reply") {
        app.draft = { to: app.detail.sender, text: "", key: "" };
        navigate("/compose");
      } else if (a === "mark") {
        await api("inbox/" + app.detail.id, "PATCH", {
          read: !app.detail.read,
          base_state_version: app.detail.state_version || 0,
        });
        await render();
      } else if (
        a === "delete" &&
        (await confirmAction(
          "删除这条记录？",
          app.detail.status === "unknown"
            ? "提交结果仍待核实，删除后无法在列表中追踪。"
            : "删除后将从列表移除。来信的删除操作会同步到云端。",
          "删除",
        ))
      ) {
        await api(app.page + "/" + app.detail.id, "DELETE", { confirm: true });
        navigate("/" + app.page);
        flash("记录已删除。");
      } else if (
        a === "reset-assets" &&
        (await confirmAction(
          "恢复本机界面？",
          "下次访问将打开设备内置管理页。",
        ))
      ) {
        await api("admin/settings", "PATCH", { reset_assets: true });
        location.assign("/");
      }
    } catch (err) {
      flash(err.message);
    } finally {
      b.disabled = false;
    }
  });
  async function start() {
    if (historyOnly) {
      await render();
      return;
    }
    try {
      const s = await api("session");
      if (!s.authenticated) {
        login();
        return;
      }
      app.csrf = s.csrf;
      await render();
    } catch (err) {
      root.innerHTML = `<div class="authwrap"><section class="auth">${brand}<p>${esc(err.message)}</p><a href="/basic">打开本机基础管理</a></section></div>`;
    }
  }
  window.addEventListener("popstate", onNavigation);
  let polling = false;
  setInterval(async () => {
    if (
      document.hidden ||
      !app.csrf ||
      polling ||
      document.querySelector("dialog") ||
      !["home", "diagnostics"].includes(app.page)
    )
      return;
    polling = true;
    try {
      const s = await api("status");
      const relevant = (x) =>
        [
          x?.unread,
          x?.queued,
          x?.cloud_pending,
          x?.sms_tx_ready,
          x?.cell_registered,
          x?.inbox_count,
          x?.network?.ip,
          x?.signal, x?.rx_reason, x?.rx_blocked_slots, x?.cloud_status, x?.cloud_error_at,
          x?.storage_free_bytes, x?.rx_direct_lost,
          x?.cell_operator, x?.cell_act, x?.cell_reg, x?.cell_attached, x?.time_trusted,
          x?.cpu_temp_c,
          app.page === "home" ? x?.now : null,
        ].join("|");
      if (relevant(app.status) !== relevant(s)) await render();
    } catch {
    } finally {
      polling = false;
    }
  }, 20000);
  if (location.pathname === "/") {
    const oldPath = "/" + location.hash.slice(1);
    const path = readRoute(oldPath) ? oldPath : "/" + navs[0][0];
    history.replaceState(null, "", path + location.search);
  }
  start();
})();
