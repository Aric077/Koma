// Runs before the original page scripts: the native message channel, the menu button and Windows shortcuts.
(() => {
  if (window.webkit) return;
  const post = m => window.chrome.webview.postMessage(m);
  window.webkit = { messageHandlers: { chromafilm: { postMessage: post } } };
  const menu = item => post({ action: "windowsMenu", item });
  window.addEventListener("keydown", e => {
    if (!e.ctrlKey || e.altKey || e.metaKey || e.shiftKey) return;
    const item = { i: 1, o: 1, e: 3, r: 4 }[e.key.toLowerCase()];
    if (!item) return;
    e.preventDefault(); e.stopImmediatePropagation(); menu(item);
  }, true);
  window.addEventListener("error", e => post({ action: "debugLog", level: "error", msg: `${e.message} ${e.filename}:${e.lineno}` }));
  document.addEventListener("DOMContentLoaded", () => {
    const css = document.createElement("link");
    css.rel = "stylesheet"; css.href = "windows.css"; document.head.append(css);
    const b = document.createElement("button");
    b.className = "glass-btn"; b.id = "btn-windows-menu"; b.title = "菜单"; b.setAttribute("aria-label", "菜单");
    b.innerHTML = '<svg viewBox="0 0 24 24"><path d="M4 7h16M4 12h16M4 17h16"/></svg>';
    b.onclick = () => menu(0);
    document.querySelector(".titlebar-group").prepend(b);
    const mount = document.getElementById("look-with-mount");
    if (mount) mount.checked = false;
  });
})();
