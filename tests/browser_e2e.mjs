// Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
// End-to-end test of the browser extension with a real Chromium browser.
//
//   node tests/browser_e2e.mjs <browser.exe> <extension dir> <server base URL> <out dir> <capture-name>
//
// Starts the browser with a throw-away profile and the extension loaded,
// then drives it over the DevTools protocol:
//   1. the extension loads with the expected fixed ID
//   2. it reaches oda.exe over native messaging (ping only: no side effects)
//   3. "download" through the extension reaches the hand-over point
//   4. a video playing in a page is detected (badge list)
//   5. a normal browser download is taken over (Open Download Accelerator says yes) ...
//   6. ... and kept by the browser when Open Download Accelerator refuses it (e.g. HTTP 403)
//   7. downloads left to the browser (#18): Alt+click (one download only, real
//      clicks only), a listed site, the 10-minute pause, and their popup controls
// Every job goes to the extension's test sink (chrome.storage.local
// __oda_test_*): nothing ever reaches a real Open Download Accelerator window, and the
// browser saves into <out dir>, never the user's Downloads folder.
// The ping needs `oda --install` (on Linux with a ~/.config/chromium folder). Node 22+ (global WebSocket).
// UL_E2E_ARGS: more options for the browser, e.g. --headless=new on a Linux computer without a desktop.
import { spawn } from "node:child_process";
import { mkdtempSync, mkdirSync, rmSync, existsSync, statSync, writeFileSync, cpSync } from "node:fs";
import { tmpdir, homedir } from "node:os";
import { join } from "node:path";

const [browser, extDir, base, outDir, captureName] = process.argv.slice(2);
const EXT_ID = "ednpijjpophhlcbidanppgjliblinjga";
const port = 9300 + Math.floor(Math.random() * 500);
const profile = mkdtempSync(join(tmpdir(), "ul-browser-"));
// The browser's own downloads go to the test folder, never the user's
// Downloads. (A profile preference: the DevTools download override would
// also hide the downloads from extensions, which is what is tested here.)
mkdirSync(join(profile, "Default"), { recursive: true });
writeFileSync(join(profile, "Default", "Preferences"),
              JSON.stringify({ download: { default_directory: outDir, prompt_for_download: false, directory_upgrade: true } }));
// On Linux the browser looks for the programs extensions may talk to in its profile, not in a registry.
if (process.platform !== "win32")
  cpSync(join(homedir(), ".config/chromium/NativeMessagingHosts"), join(profile, "NativeMessagingHosts"), { recursive: true });
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const results = [];
const ok = (name, cond, info = "") => { results.push([name, !!cond, info]); console.log(`${cond ? "PASS" : "FAIL"}  ${name}${info ? "  " + info : ""}`); };

// A real (off-screen) window: headless browsers skip the normal download
// flow that the extension hooks into.
const proc = spawn(browser, [
  "--window-position=-2400,0", "--window-size=1000,700", `--user-data-dir=${profile}`, `--remote-debugging-port=${port}`,
  `--load-extension=${extDir}`, `--disable-extensions-except=${extDir}`,
  "--disable-features=DisableLoadExtensionCommandLineSwitch",
  "--no-first-run", "--no-default-browser-check", "--autoplay-policy=no-user-gesture-required",
  ...(process.env.UL_E2E_ARGS || "").split(" ").filter(Boolean),
  "about:blank",
], { stdio: "ignore",
  // the native host the browser starts keeps its data in the test profile, never %APPDATA%\Open Download Accelerator
  // (ODM_DATA, ULOADER_DATA: the same for an installed version with an earlier name, which the extension falls back to)
  env: { ...process.env, ODA_DATA: join(profile, "oda-data"), ODM_DATA: join(profile, "oda-data"), ULOADER_DATA: join(profile, "oda-data") } });

async function json(path) {
  const r = await fetch(`http://127.0.0.1:${port}${path}`);
  return r.json();
}

class CDP {
  constructor(url) { this.url = url; this.id = 0; this.pending = new Map(); }
  open() {
    return new Promise((resolve, reject) => {
      this.ws = new WebSocket(this.url);
      this.ws.onopen = () => resolve(this);
      this.ws.onerror = (e) => reject(e);
      this.ws.onmessage = (m) => {
        const msg = JSON.parse(m.data);
        if (msg.id && this.pending.has(msg.id)) { this.pending.get(msg.id)(msg); this.pending.delete(msg.id); }
      };
    });
  }
  send(method, params = {}) {
    const id = ++this.id;
    this.ws.send(JSON.stringify({ id, method, params }));
    return new Promise((r) => this.pending.set(id, r));
  }
  async eval(expr, ms = 20000) {
    const r = await Promise.race([
      this.send("Runtime.evaluate", { expression: expr, awaitPromise: true, returnByValue: true }),
      sleep(ms).then(() => { throw new Error("timed out: " + expr.slice(0, 80)); }),
    ]);
    if (r.result?.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails).slice(0, 500));
    return r.result?.result?.value;
  }
  close() { try { this.ws.close(); } catch {} }
}

async function waitFor(fn, ms, step = 250) {
  const end = Date.now() + ms;
  while (Date.now() < end) {
    try { const v = await fn(); if (v) return v; } catch {}
    await sleep(step);
  }
  return null;
}

const watchdog = setTimeout(() => { ok("whole test finished in time", false, "watchdog fired after 150 s"); proc.kill(); process.exit(1); }, 150000);
try {
  const version = await waitFor(() => json("/json/version"), 20000);
  ok("browser started", version, version?.Browser);

  const sw = await waitFor(async () => (await json("/json/list")).find(
    (t) => t.type === "service_worker" && t.url.startsWith(`chrome-extension://${EXT_ID}/`)), 20000);
  ok("extension loaded with fixed ID", sw, sw ? sw.url : "service worker not found (is --load-extension allowed?)");
  if (!sw) throw new Error("stop");
  let ext = await new CDP(sw.webSocketDebuggerUrl).open();
  await ext.send("Runtime.runIfWaitingForDebugger");
  try {
    await ext.eval("1 + 1", 5000);
  } catch (e) {
    // the worker may have been suspended: find it again
    ext.close();
    const again = await waitFor(async () => (await json("/json/list")).find(
      (t) => t.type === "service_worker" && t.url.startsWith(`chrome-extension://${EXT_ID}/`)), 15000);
    ext = await new CDP(again.webSocketDebuggerUrl).open();
    await ext.send("Runtime.runIfWaitingForDebugger");
    await ext.eval("1 + 1", 5000);
  }

  // the extension's test sink: jobs are recorded, nothing reaches a real Open Download Accelerator
  await ext.eval(`chrome.storage.local.set({ __oda_test_sink: true, __oda_test_jobs: [],
                                             __oda_test_reply: null, capture: true }).then(() => true)`);
  const jobsSent = () => ext.eval(`chrome.storage.local.get({ __oda_test_jobs: [] }).then((x) => x.__oda_test_jobs)`);
  const sinkOn = await ext.eval(`chrome.storage.local.get("__oda_test_sink").then((x) => x.__oda_test_sink === true)`);
  ok("test sink is on (nothing can reach a real Open Download Accelerator)", sinkOn);
  if (!sinkOn) throw new Error("refusing to continue without the test sink");

  const browserWs = await new CDP(version.webSocketDebuggerUrl).open();

  const ping = await ext.eval(`native({ action: "ping" })`);
  ok("native messaging ping", ping?.ok === true, JSON.stringify(ping));

  const link = base + "/r/three.bin";
  const job = await ext.eval(`sendToOda({ url: ${JSON.stringify(link)}, mode: "direct" })`);
  const sent = await jobsSent();
  ok("download through the extension reaches the hand-over", job?.ok === true && sent.some((j) => j.url === link && j.mode === "direct"),
     JSON.stringify(sent));

  // media detection
  const tgt = await browserWs.send("Target.createTarget", { url: `${base}/videopage/clip.mp4` });
  const tabTarget = tgt.result?.targetId;
  const media = await waitFor(async () => {
    const all = await ext.eval(`chrome.storage.session.get(null)`);
    const lists = Object.entries(all || {}).filter(([k]) => k.startsWith("tab_")).flatMap(([, v]) => v);
    return lists.find((m) => m.url.includes("/v/clip.mp4"));
  }, 15000);
  ok("video on a page is detected", media, media ? `${media.kind}, ${media.size} bytes` : "");

  // download capture. If another download manager is hooked into the browser
  // it grabs real downloads before extensions see them: set
  // UL_E2E_DIRECT_CAPTURE=1 to feed the extension's capture handler a
  // download item directly instead.
  const direct = process.env.UL_E2E_DIRECT_CAPTURE === "1";
  const capture = async (name) => {
    await ext.eval(`chrome.storage.session.remove("lastCapture").then(() => true)`);
    if (direct) {
      await ext.eval(`maybeCapture({ id: 987654321, url: ${JSON.stringify(base + "/r/" + name)},
          finalUrl: ${JSON.stringify(base + "/r/" + name)}, filename: ${JSON.stringify(name)},
          referrer: ${JSON.stringify(base + "/videopage/clip.mp4")}, incognito: false })`);
    } else {
      // the open page goes to the file, as a click would (a new tab opened
      // through DevTools does not start a download in Edge)
      const info = await waitFor(async () => (await json("/json/list")).find((t) => t.id === tabTarget), 5000);
      const pg = await new CDP(info.webSocketDebuggerUrl).open();
      await pg.send("Page.navigate", { url: `${base}/r/${name}` });
      pg.close();
    }
    return waitFor(async () => (await ext.eval(`chrome.storage.session.get("lastCapture")`))?.lastCapture, 15000);
  };
  const note = direct ? " (handler called directly)" : "";

  // 5. Open Download Accelerator takes it: the browser's copy is cancelled and erased
  const last = await capture(captureName);
  const sentCap = (await jobsSent()).find((j) => j.url.endsWith("/r/" + captureName));
  ok("extension took over the browser download" + note, last?.ok && sentCap?.verify === true,
     JSON.stringify(last) + " job=" + JSON.stringify(sentCap));
  const items = await ext.eval(`chrome.downloads.search({})`);
  ok("browser's own copy cancelled", Array.isArray(items) && !items.some((d) => d.state === "complete"),
     JSON.stringify((items || []).map((d) => d.state)));

  // 6. Open Download Accelerator refuses (the server said 403 to it): the browser keeps its download
  await ext.eval(`chrome.storage.local.set({ __oda_test_reply: { ok: false, error: "refused", status: 403 } }).then(() => true)`);
  const refused = await capture("three.bin");
  ok("refused hand-over is reported" + note, refused && refused.ok === false && refused.status === 403, JSON.stringify(refused));
  if (!direct) {
    const kept = await waitFor(() => existsSync(join(outDir, "three.bin")) && statSync(join(outDir, "three.bin")).size === 3000007, 20000);
    ok("the browser kept and finished its own download", kept);
  }
  ok("every job went to the test sink", (await jobsSent()).length >= 3);

  // 7. left to the browser (#18). The capture handler is asked directly: did it take the file?
  await ext.eval(`chrome.storage.local.set({ __oda_test_reply: null, skipSites: "" }).then(() => true)`);
  const link7 = base + "/r/three.bin";
  const takes = async (over = {}) => {
    const n = (await jobsSent()).length;
    const item = { id: 987654321, url: link7, finalUrl: link7, filename: "three.bin", incognito: false,
                   referrer: base + "/videopage/clip.mp4", ...over };
    const took = await ext.eval(`maybeCapture(${JSON.stringify(item)})`);
    const sent7 = (await jobsSent()).length - n;
    if (took !== (sent7 === 1)) throw new Error(`took=${took} but ${sent7} jobs were sent`);
    return took;
  };
  ok("caught without Alt", await takes());
  await takes({ totalBytes: 3000007, fileSize: -1, mime: "application/pdf" });
  const told = (await jobsSent()).pop();
  ok("Open Download Accelerator is told what the browser is getting", told.size === 3000007 && told.mime === "application/pdf" &&
     told.verify === true, JSON.stringify(told));

  const pgInfo = (await json("/json/list")).find((t) => t.id === tabTarget);
  const page = await new CDP(pgInfo.webSocketDebuggerUrl).open();
  await page.send("Page.navigate", { url: `${base}/videopage/clip.mp4` });
  // a big link that does not start a real download when clicked
  const linkReady = await waitFor(() => page.eval(`(() => {
      if (document.readyState !== "complete" || !location.pathname.startsWith("/videopage")) return false;
      const a = document.createElement("a");
      a.href = ${JSON.stringify(link7)}; a.id = "skipme"; a.textContent = "file";
      a.style.cssText = "position:fixed;left:0;top:0;width:300px;height:200px;z-index:99999;background:#fff";
      a.addEventListener("click", (e) => e.preventDefault());
      document.body.append(a);
      return true; })()`), 10000);
  ok("test page with a link", linkReady);
  const click = async (modifiers) => {
    for (const type of ["mousePressed", "mouseReleased"])
      await page.send("Input.dispatchMouseEvent", { type, x: 60, y: 60, button: "left", clickCount: 1, modifiers });
    await sleep(500);
  };
  await click(1);                                              // 1 = Alt
  ok("Alt+click: the browser keeps the download", !(await takes()));
  ok("... only that one: the next is caught", await takes());
  await click(0);
  ok("a plain click does not skip", await takes());
  await page.eval(`document.getElementById("skipme").dispatchEvent(new MouseEvent("click",
      { altKey: true, bubbles: true, composed: true, cancelable: true })); true`);
  await sleep(500);
  ok("a page cannot fake Alt+click", await takes());
  await click(1);
  await ext.eval(`chrome.storage.session.get("skipNext").then(({ skipNext }) =>
      chrome.storage.session.set({ skipNext: { ...skipNext, at: Date.now() - 20000 } })).then(() => true)`);
  ok("20 s later another file is caught ...", await takes({ url: base + "/r/other.bin", finalUrl: base + "/r/other.bin" }));
  ok("... but the clicked link is still skipped", !(await takes()));

  const sites = await ext.eval(`[
      siteListed("https://example.com/a", "example.com"), siteListed("https://dl.example.com/a", "example.com"),
      siteListed("https://dl.example.com/a", "*.example.com"), siteListed("https://cdn7.example.org/", "x.y, cdn*.example.org"),
      siteListed("https://EXAMPLE.com./a", "https://Example.com/page?x=1"), siteListed("https://münchen.de/", "münchen.de"),
      siteListed("https://notexample.com/", "example.com"), siteListed("https://example.com.evil.net/", "example.com"),
      siteListed("https://example.com/", "*.example.com"), siteListed("https://examplexcom/", "example.com"),
      siteListed("https://example.com/", ""), siteListed("", "example.com")].map(Number).join("")`);
  ok("site patterns", sites === "111111000000", sites);
  const set = (v) => ext.eval(`chrome.storage.local.set({ skipSites: ${JSON.stringify(v)} }).then(() => true)`);
  await set("127.0.0.1");
  ok("a listed site is not caught", !(await takes()));
  ok("... nor its files on another server",
     !(await takes({ url: "https://cdn.example/a.zip", finalUrl: "https://cdn.example/a.zip" })));
  await set("other.example");
  ok("other sites still are", await takes());

  // the popup, opened as a page that believes the test page is the active tab
  await set("");
  const pop = (await browserWs.send("Target.createTarget", { url: "about:blank" })).result.targetId;
  const popInfo = await waitFor(async () => (await json("/json/list")).find((t) => t.id === pop), 5000);
  const popup = await new CDP(popInfo.webSocketDebuggerUrl).open();
  await popup.send("Page.enable");
  await popup.send("Page.addScriptToEvaluateOnNewDocument", { source: `if (window.chrome?.tabs)
      chrome.tabs.query = async () => [{ id: 1, url: "https://www.example.com/files" }];` });
  await popup.send("Emulation.setDeviceMetricsOverride", { width: 360, height: 700, deviceScaleFactor: 2, mobile: false });
  await popup.send("Page.navigate", { url: `chrome-extension://${EXT_ID}/popup.html` });
  const text = (id) => popup.eval(`document.getElementById("${id}").textContent`);
  const press = async (id) => { await popup.eval(`document.getElementById("${id}").click()`); await sleep(400); };
  const shot = async (name) => {
    const r = await popup.send("Page.captureScreenshot", { format: "png" });
    writeFileSync(join(outDir, name), Buffer.from(r.result.data, "base64"));
  };
  ok("popup offers the site", await waitFor(async () => (await text("site")) === "Don't catch from example.com", 8000),
     await text("site"));
  await shot("popup.png");
  await press("site");
  const saved = await ext.eval(`chrome.storage.local.get("skipSites").then((x) => x.skipSites)`);
  ok("its button lists the site", saved === "example.com" && (await text("site")) === "Catch from example.com again", saved);
  await press("site");
  ok("... and takes it off again", (await ext.eval(`chrome.storage.local.get("skipSites").then((x) => x.skipSites)`)) === "");
  await press("pause");
  ok("pause: nothing is caught", !(await takes()) && /until/.test(await text("catchNote")), await text("catchNote"));
  await popup.eval(`document.querySelector("details").open = true`);
  await shot("popup-settings.png");
  await press("pause");
  ok("... until catching is switched on again", await takes());
  popup.close();
  page.close();
  await ext.eval(`chrome.storage.local.set({ __oda_test_sink: false, __oda_test_reply: null }).then(() => true)`);
  browserWs.close();
  ext.close();
} catch (e) {
  if (e.message !== "stop") ok("unexpected error", false, String(e.stack || e));
} finally {
  clearTimeout(watchdog);
  proc.kill();
  await sleep(1500);
  try { rmSync(profile, { recursive: true, force: true }); } catch {}
  const failed = results.filter((r) => !r[1]).length;
  console.log(`\n${results.length - failed} passed, ${failed} failed`);
  process.exit(failed ? 1 : 0);
}
