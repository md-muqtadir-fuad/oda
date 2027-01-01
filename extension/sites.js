// Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
// The "never catch from these sites" list, shared by the background worker
// and the popup.
//   example.com      this site and everything below it (dl.example.com)
//   *.example.com    a pattern: * stands for any text
// Pasted addresses (https://example.com/page) count as their site.

function siteOf(url) {
  try { return new URL(url).hostname.toLowerCase().replace(/\.$/, ""); } catch (e) { return ""; }
}

function siteList(text) {
  return String(text || "").toLowerCase().split(/[\s,;]+/)
    .map((p) => p.replace(/^[a-z][a-z0-9+.-]*:\/\//, "").replace(/[/:?#].*$/, "").replace(/\.$/, ""))
    .filter(Boolean)
    .map((p) => (p.includes("*") ? p : siteOf("http://" + p) || p));   // münchen.de -> xn--mnchen-3ya.de
}

function siteListed(url, text) {
  const host = siteOf(url);
  if (!host) return false;
  return siteList(text).some((p) => {
    if (!p.includes("*")) return host === p || host.endsWith("." + p);
    const re = p.split(/\*+/).map((s) => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")).join(".*");
    return new RegExp("^" + re + "$").test(host);
  });
}
