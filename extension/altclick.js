// Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
// Hold Alt while clicking and the browser keeps that download (#18): tells
// the background worker to leave the next download alone. Only a real click
// counts; a page cannot do this by itself.
document.addEventListener("click", (e) => {
  if (!e.isTrusted || !e.altKey) return;
  const link = e.composedPath().find((n) => (n instanceof HTMLAnchorElement || n instanceof HTMLAreaElement) && n.href);
  try {
    chrome.runtime.sendMessage({ type: "skip-next", url: link ? link.href : "" }, () => void chrome.runtime.lastError);
  } catch (err) { /* the extension was reloaded */ }
}, true);
