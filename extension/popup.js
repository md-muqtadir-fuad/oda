// Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
// Open Download Accelerator extension popup.
const $ = (id) => document.getElementById(id);

const DEFAULTS = {
  tagger: true,
  capture: true,
  connections: 8,
  quality: 0,
  skipSites: "",
  exts: "zip rar 7z gz bz2 xz tar iso img exe msi apk dmg pkg deb rpm " +
        "mp4 mkv avi mov wmv flv webm m4v 3gp mp3 m4a flac wav aac ogg opus " +
        "pdf epub torrent bin",
};

let tab = null;

function ask(msg) {
  return new Promise((resolve) => {
    chrome.runtime.sendMessage(msg, (r) => {
      if (chrome.runtime.lastError) resolve({ ok: false, error: chrome.runtime.lastError.message });
      else resolve(r);
    });
  });
}

function say(text, ok) {
  const el = $("msg");
  el.textContent = text;
  el.className = "msg " + (ok ? "ok" : "bad");
}

function fmtSize(n) {
  if (!n) return "";
  const u = ["B", "KB", "MB", "GB", "TB"];
  let i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return (i ? n.toFixed(n < 10 ? 1 : 0) : n) + " " + u[i];
}

function nameOf(url) {
  try {
    const p = new URL(url).pathname.split("/").filter(Boolean);
    return decodeURIComponent(p[p.length - 1] || new URL(url).hostname);
  } catch (e) {
    return url;
  }
}

async function send(job, button) {
  if (button) button.disabled = true;
  const r = await ask({ type: "download", job });
  if (button) button.disabled = false;
  if (r && r.ok) say("Sent to Open Download Accelerator.", true);
  else say("Failed: " + ((r && r.error) || "Open Download Accelerator is not reachable"), false);
  return r;
}

async function checkConnection() {
  const r = await ask({ type: "ping" });
  const st = $("status");
  if (r && r.ok) {
    st.textContent = "connected";
    st.className = "status ok";
    $("version").textContent = "Open Download Accelerator " + r.version + (r.ytdlp ? "" : " · video sites need yt-dlp");
    // Open Download Accelerator was updated but the browser still runs the old extension (#11)
    const mine = chrome.runtime.getManifest().version;
    if (r.version && r.version !== mine)
      $("version").textContent = "Open Download Accelerator " + r.version + " · reload this extension to update it (it is " + mine + ")";
    $("setup").hidden = true;
  } else {
    st.textContent = "not connected";
    st.className = "status bad";
    $("setup").hidden = false;
  }
}

async function showMedia() {
  const list = $("media");
  list.textContent = "";
  if (!tab) return;
  const reply = await ask({ type: "media", tabId: tab.id });
  // an error reply ({ ok: false, ... }) is not a list
  const items = Array.isArray(reply) ? reply : [];
  $("mediaEmpty").hidden = items.length > 0;
  for (const it of items) {
    const li = document.createElement("li");
    const info = document.createElement("div");
    info.className = "info";
    const name = document.createElement("div");
    name.className = "name";
    name.textContent = nameOf(it.url);
    name.title = it.url;
    const meta = document.createElement("div");
    meta.className = "meta";
    meta.textContent = [it.kind, fmtSize(it.size)].filter(Boolean).join(" · ");
    info.append(name, meta);
    const b = document.createElement("button");
    b.type = "button";
    b.textContent = "Download";
    b.addEventListener("click", () => send({ url: it.url, referer: tab.url, mode: "direct" }, b));
    li.append(info, b);
    list.append(li);
  }
}

async function loadSettings() {
  const s = await chrome.storage.local.get(DEFAULTS);
  $("tagger").checked = !!s.tagger;
  $("capture").checked = !!s.capture;
  $("exts").value = s.exts;
  $("skipSites").value = s.skipSites;
  $("connections").value = String(s.connections);
  $("quality").value = String(s.quality);
  $("pageQuality").value = String(s.quality);       // this download starts at the default quality
}

function saveSettings() {
  chrome.storage.local.set({
    tagger: $("tagger").checked,
    capture: $("capture").checked,
    exts: $("exts").value.trim() || DEFAULTS.exts,
    skipSites: $("skipSites").value.trim(),
    connections: Number($("connections").value) || 8,
    quality: Number($("quality").value) || 0,      // 0 best, a height, or -1 audio only
  });
}

// ---- leaving downloads to the browser (#18) ---------------------------------
const PAUSE_MS = 10 * 60 * 1000;
let site = "";                                    // this tab's site, without "www."

async function showCatching() {
  const { pauseUntil } = await chrome.storage.session.get({ pauseUntil: 0 });
  const paused = Date.now() < pauseUntil;
  $("catching").hidden = !$("capture").checked;
  $("pause").textContent = paused ? "Catch downloads again" : "Don't catch for 10 minutes";
  $("pause").dataset.paused = paused ? "1" : "";
  if (paused) {
    const at = new Date(pauseUntil).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
    $("catchNote").textContent = "The browser keeps all downloads until " + at + ".";
  } else {
    const key = document.createElement("kbd");
    key.textContent = "Alt";
    $("catchNote").replaceChildren("Hold ", key, " while clicking to keep one download in the browser.");
  }
  const b = $("site"), list = $("skipSites").value;
  b.hidden = !site;
  if (!site) return;
  const own = siteList(list).includes(site), listed = siteListed("http://" + site, list);
  b.textContent = own ? "Catch from " + site + " again" : listed ? "Not caught from " + site : "Don't catch from " + site;
  b.title = listed && !own ? "Another entry in Settings covers this site" : b.textContent;
  b.disabled = listed && !own;
}

function toggleSite() {
  const words = $("skipSites").value.split(/[\s,;]+/).filter(Boolean);
  const rest = words.filter((w) => siteList(w)[0] !== site);
  $("skipSites").value = (rest.length < words.length ? rest : [...words, site]).join(" ");
  saveSettings();
  showCatching();
}

document.addEventListener("DOMContentLoaded", async () => {
  [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
  const pageOk = tab && /^https?:/i.test(tab.url || "");
  $("pageVideo").disabled = !pageOk;
  $("pageVideo").addEventListener("click", (e) =>
    send({ url: tab.url, mode: "ytdlp", quality: Number($("pageQuality").value) }, e.currentTarget));

  $("linkForm").addEventListener("submit", (e) => {
    e.preventDefault();
    const v = $("link").value.trim();
    if (!v) return;
    send({ url: /^(https?|ftp):|^magnet:/i.test(v) ? v : "https://" + v, referer: pageOk ? tab.url : "" })
      .then((r) => { if (r && r.ok) $("link").value = ""; });
  });

  $("copyCmd").addEventListener("click", () => {
    navigator.clipboard.writeText("oda --install").then(() => say("Copied.", true));
  });
  $("openApp").addEventListener("click", async () => {
    const r = await ask({ type: "open" });
    if (!r || !r.ok) say((r && r.error) || "Open Download Accelerator is not reachable", false);
  });

  if (pageOk) site = siteOf(tab.url).replace(/^www\./, "");
  $("pause").addEventListener("click", async () => {
    await chrome.storage.session.set({ pauseUntil: $("pause").dataset.paused ? 0 : Date.now() + PAUSE_MS });
    showCatching();
  });
  $("site").addEventListener("click", toggleSite);

  for (const id of ["tagger", "capture", "exts", "skipSites", "connections", "quality"])
    $(id).addEventListener("change", () => { saveSettings(); showCatching(); });
  // the popup closes without a "change" (blur) on the text box: save while typing
  let extsTimer = 0;
  for (const id of ["exts", "skipSites"]) $(id).addEventListener("input", () => {
    clearTimeout(extsTimer);
    extsTimer = setTimeout(() => { saveSettings(); showCatching(); }, 300);
  });
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "hidden") { clearTimeout(extsTimer); saveSettings(); }
  });

  await loadSettings();
  showCatching();
  checkConnection();
  showMedia();
  if (pageOk) pageQualities(tab.url);
});

// Only the qualities this page's video really has, once Open Download Accelerator has
// looked (#9); the full list stays when it cannot tell.
async function pageQualities(url) {
  const r = await ask({ type: "qualities", url });
  if (!r || !r.ok || !Array.isArray(r.heights) || !r.heights.length) return;
  const sel = $("pageQuality");
  const want = Number(sel.value);
  sel.textContent = "";
  const add = (v, text) => { const o = document.createElement("option"); o.value = String(v); o.textContent = text; sel.append(o); };
  add(0, "Best");
  for (const h of r.heights) add(h, h + "p");
  add(-1, "Audio only");
  // keep the choice, or the best height below it
  const pick = want > 0 ? (r.heights.find((h) => h <= want) ?? r.heights[r.heights.length - 1]) : want;
  sel.value = String(pick);
}
