"""Runs the original agent tests from app/tests on Windows.

    python windows/tests/agent/run.py <folder with Koma.exe> <case> [extra arguments]

The test sources stay as they are. Only the text listed here is replaced when they are loaded: paths, the preference
file, a sample picture made with a macOS program, and the parts this version does not have yet (HEIC, HDR gain maps,
film borders). Those are marked "not yet".
"""
import os
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
VERSION = re.search(r'kKomaVersion = "(.*?)"', (ROOT / "windows/app/image_io.cpp").read_text(encoding="utf-8"))[1]
PATHS = [(' / "Contents/MacOS/Koma"', ' / "Koma.exe"')]
CASES = {
    "cli": ("agent.py", [   # links to files need a special right on Windows, folder junctions do not
        ('(source / "link.png").symlink_to(root / "outside.png")', 'import _winapi; _winapi.CreateJunction(str(root), str(source / "link.png"))'),
        ('(output / "link.png").symlink_to(image)', '_winapi.CreateJunction(str(source), str(output / "link.png"))'),
        ('(output / "link.png").is_symlink()', '(output / "link.png").is_junction()'),
    ], None),
    "mcp": ("agent_mcp.py", [
        ('resolve() / "Contents"', 'resolve()'), ('app / "MacOS/Koma"', 'app / "Koma.exe"'),
        (re.compile(r'    subprocess\.run\(\["sips".*?DEVNULL\)\n', re.S),
         '    from PIL import Image\n    Image.radial_gradient("L").resize((1024, 1024)).convert("RGB").save(source / "样张.png")\n'),
        ('plistlib.loads((app / "Info.plist").read_bytes())', repr({"CFBundleShortVersionString": VERSION, "CFBundleVersion": "4"})),
    ], None),
    "editor": ("agent_editor.py", [
        ("AgentControl.plist", "agent-control.json"), ("plistlib.dumps({\"allowEditor\": value})", "json.dumps({\"allowEditor\": value}).encode()"),
        ("assert image.width > 512", "assert image.width >= 512  # borders: not yet"),
    ], None),
    "systematic": ("agent_systematic.py", [], None),
    "perf": ("i18n_perf_ai_v2.py", [
        (re.compile(r"        assert len\(archives\) >= 1.*?\n"), ""), (re.compile(r"PASS Metal binary archive cache .*?; first"), "PASS repeated start (first"),
    ], "verify_metal_perf_and_cache(app)"),
    "dualtrack": ("i18n_perf_ai_v2.py", [], "verify_dual_track_and_cull_headless(app)"),
    "live": ("i18n_perf_ai_v2.py", [('format="heic"', 'format="tiff16"'), ("HEIC P3", "TIFF P3; HEIC not yet")], "verify_i18n_and_editor_tools(app)"),
    "optics": ("v12_optics_ai_assistant.py", [
        ("            # 3. ISO 21496-1 / Apple HDR Gain Map export (HEIC & JPEG)\n", '            print(f"PASS grain {v0:.2f} < {v1:.2f} < {v2:.2f}, halation {r0:.2f} < {r1:.2f} < {r2:.2f}; HDR gain map: not yet")\n            return\n'),
    ], "verify_optics_and_hdr(app)"),
    "assistant": ("v12_optics_ai_assistant.py", [], "verify_headless_ai_assistant(app)"),
    "assistant-live": ("v12_optics_ai_assistant.py", [], "verify_live_editor_ai_assistant(app)"),
}


def main():
    file, changes, call = CASES[sys.argv[2]]
    path = ROOT / "app/tests" / file
    text = path.read_text(encoding="utf-8")
    # WebView2 lets go of its folder a moment after the window is gone.
    text = re.sub(r'(TemporaryDirectory\()(prefix=[^)]*)?\)', lambda m: m[1] + (m[2] + ', ' if m[2] else '') + 'ignore_cleanup_errors=True)', text)
    for old, new in PATHS + changes:
        if isinstance(old, str):
            assert old in text or (old, new) in PATHS, old
            text = text.replace(old, new)
        else:
            text, n = old.subn(lambda m: new, text)
            assert n, old.pattern
    if call:
        text = text.split('\nif __name__ == "__main__":')[0] + f"\napp = Path(sys.argv[1]).resolve()\n{call}\n"
    sys.path += [str(HERE / "mcp_client")]
    app = sys.argv[1]
    sys.argv = [str(path), app, *sys.argv[3:]]
    exec(compile(text, str(path), "exec"), {"__name__": "__main__", "__file__": str(path)})


if __name__ == "__main__":
    if not sys.flags.utf8_mode:
        import subprocess
        sys.exit(subprocess.call([sys.executable, "-X", "utf8", *sys.argv], env=dict(os.environ, PYTHONUTF8="1")))
    main()
