"""Copies the original web UI with Windows key names and renderer names. Usage: web.py app/web outdir"""
import os, re, sys
src, out = sys.argv[1:]
os.makedirs(out, exist_ok=True)
def keys(text, plus="+"):
    for a, b in (("⌘+/-", "Ctrl +/-"), ("(⌘+)", "(Ctrl +)"), ("(⌘-)", "(Ctrl -)"), ("⇧⌘", "Ctrl+Shift+"), ("⌘", "Ctrl+")): text = text.replace(a, b)
    for a, b in (("Apple M3 Metal 3", "DirectX 12"), ("Metal 3", "DirectX 12"), ("Apple XDR / EDR", "HDR"), ("Apple XDR", "HDR"), ("<span>XDR</span>", "<span>HDR</span>")): text = text.replace(a, b)
    return text.replace("Ctrl+", "Ctrl" + plus) if plus != "+" else text
for name in os.listdir(src):
    if not name.endswith((".html", ".css", ".js")): continue
    lines = open(os.path.join(src, name), encoding="utf-8").read().split("\n")
    for i, line in enumerate(lines):
        m = re.match(r"(\s*\[/(?:[^/\\]|\\.)*/)(.*)", line) if name == "i18n.js" else None   # pattern, replacement
        lines[i] = keys(m[1], r"\+") + keys(m[2]) if m else keys(line)
    open(os.path.join(out, name), "w", encoding="utf-8", newline="\n").write("\n".join(lines))
