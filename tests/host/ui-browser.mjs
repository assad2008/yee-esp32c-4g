// Run with CHROME_BIN pointing to Chromium. Uses only Node's built-in modules.
import { spawn } from "node:child_process";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import assert from "node:assert/strict";
import { once } from "node:events";
import { previewServer } from "../../tools/preview.mjs";
const server = previewServer().listen(0, "127.0.0.1");
await once(server, "listening");
const dir = await mkdtemp(join(tmpdir(), "4gwifi-chrome-"));
const chrome = spawn(
  process.env.CHROME_BIN || "chrome",
  [
    "--headless=new",
    "--disable-gpu",
    "--disable-background-networking",
    "--disable-extensions",
    "--no-first-run",
    "--remote-debugging-port=0",
    "--user-data-dir=" + dir,
    "about:blank",
  ],
  { stdio: ["ignore", "ignore", "pipe"], windowsHide: true },
);
const pause = (ms) => new Promise((r) => setTimeout(r, ms));
let ws;
try {
  const endpoint = await new Promise((resolve, reject) => {
    const timer = setTimeout(
      () => reject(Error("Chromium startup timed out")),
      18000,
    );
    chrome.on("error", reject);
    chrome.on("exit", (code) => {
      clearTimeout(timer);
      reject(Error("Chromium exited " + code));
    });
    chrome.stderr.on("data", (text) => {
      const m = /DevTools listening on (ws:\/\/\S+)/.exec(text.toString());
      if (m) {
        clearTimeout(timer);
        resolve(new URL(m[1]));
      }
    });
  });
  const [page] = await (
    await fetch("http://" + endpoint.host + "/json/list")
  ).json();
  ws = new WebSocket(page.webSocketDebuggerUrl);
  await once(ws, "open");
  let id = 0;
  const pending = new Map(),
    exceptions = [];
  ws.onmessage = ({ data }) => {
    const p = JSON.parse(data);
    if (pending.has(p.id)) {
      pending.get(p.id)(p);
      pending.delete(p.id);
    }
    if (p.method === "Runtime.exceptionThrown")
      exceptions.push(p.params.exceptionDetails.text);
  };
  const call = (method, params = {}) =>
    new Promise((resolve) => {
      pending.set(++id, resolve);
      ws.send(JSON.stringify({ id, method, params }));
    });
  const evaluate = async (expression) =>
    (
      await call("Runtime.evaluate", {
        expression,
        returnByValue: true,
        awaitPromise: true,
      })
    ).result.result.value;
  const until = async (expr) => {
    for (let i = 0; i < 80; i++) {
      if (await evaluate(expr)) return;
      await pause(100);
    }
    throw Error("Timeout: " + expr);
  };
  const click = (selector) =>
    evaluate(
      "document.querySelector(" + JSON.stringify(selector) + ")?.click()",
    );
  await call("Runtime.enable");
  await call("Page.enable");
  await call("Page.navigate", {
    url: "http://127.0.0.1:" + server.address().port,
  });
  await until("document.querySelector('.metrics')");
  assert.equal(await evaluate("location.pathname + location.hash"), "/home");
  assert.match(await evaluate("document.body.innerText"), /短信通道已就绪/);
  for (const width of [1440, 390, 320]) {
    await call("Emulation.setDeviceMetricsOverride", {
      width,
      height: 850,
      deviceScaleFactor: 1,
      mobile: width < 768,
    });
    assert.equal(
      await evaluate("document.documentElement.scrollWidth<=innerWidth"),
      true,
      "horizontal overflow " + width,
    );
  }
  await click('[data-open="inbox"]');
  await until("document.querySelector('[data-unread]')");
  await click(".msg");
  await until("document.querySelector('[data-do=reply]')");
  await click("[data-do=reply]");
  await until("document.querySelector('#compose')");
  assert.equal(
    await evaluate("document.querySelector('[name=to]').value"),
    "+8613800001001",
  );
  await evaluate(
    "document.querySelector('textarea').value='中文联调';document.querySelector('textarea').dispatchEvent(new Event('input',{bubbles:true}))",
  );
  await until(
    "document.querySelector('#preview')?.textContent.includes('1 段')",
  );
  await click("#compose button");
  await until("document.querySelector('dialog[open]')");
  await click("dialog [value=yes]");
  await until(
    "location.pathname.startsWith('/outbox/out_') && document.body.innerText.includes('中文联调')",
  );
  const detailPath = await evaluate("location.pathname");
  await evaluate("window.beforeReload = true");
  await call("Page.reload");
  await until("!window.beforeReload && document.body.innerText.includes('中文联调')");
  await click('a[href="/settings"]');
  await until("document.querySelector('#issue')");
  assert.equal(await evaluate("location.pathname + location.hash"), "/settings");
  await evaluate("history.back()");
  await until("document.querySelector('.mailbox-detail')");
  assert.equal(await evaluate("location.pathname"), detailPath);
  await evaluate("history.forward()");
  await until("document.querySelector('#issue')");
  await evaluate("document.querySelector('[name=owner]').value='tester'");
  await click("#issue button");
  await until("document.querySelector('.token')");
  assert.match(
    await evaluate("document.querySelector('.token').textContent"),
    /^preview-/,
  );
  assert.deepEqual(exceptions, []);
  console.log(
    "Passed desktop/mobile layout, reply, preview, submit, detail and key issuance.",
  );
} finally {
  ws?.close();
  chrome.kill();
  server.closeAllConnections();
  server.close();
  await Promise.race([once(chrome, "exit").catch(() => {}), pause(1000)]);
  await rm(dir, {
    recursive: true,
    force: true,
    maxRetries: 3,
    retryDelay: 250,
  }).catch(() => {});
}
