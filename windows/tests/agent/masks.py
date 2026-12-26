"""Subject and sky in one photo, in both orders: each layer must act on its own area and nowhere else.

    python windows/tests/agent/masks.py <folder with Koma.exe>
"""
from pathlib import Path
import sys
import tempfile

from PIL import Image

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
from koma_agent import Koma  # noqa: E402

with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
    source, output = Path(folder) / "in", Path(folder) / "out"
    source.mkdir()
    output.mkdir()
    Image.open(ROOT / "docs/assets/koma-compare.png").convert("RGB").crop((634, 80, 1344, 756)).save(source / "car.png")
    seen = {}
    with Koma(sys.argv[1], source, output) as k:
        for name, masks in {"none": [], "sky, car": [(6, 0), (5, -3)], "car, sky": [(5, -3), (6, 0)], "car": [(5, -3)],
                            "sky": [(6, -3)], "car, darker sky": [(5, 0), (6, -3)]}.items():
            edit = {"grading": {"masks": [{"kind": kind, "ev": ev} for kind, ev in masks]}}
            with Image.open(output / k.preview("car.png", edit=edit, output=name.replace(", ", "-") + ".jpg")["output"]) as im:
                seen[name] = [im.getpixel((round(im.width * x), round(im.height * y)))[1] for x, y in ((.38, .11), (.35, .75))]
    near = lambda a, b: all(abs(x - y) <= 3 for x, y in zip(a, b))
    assert near(seen["sky, car"], seen["car"]) and near(seen["car, sky"], seen["car"]), seen
    assert near(seen["car, darker sky"], seen["sky"]), seen
    assert seen["car"][0] > 200 and seen["car"][1] < seen["none"][1] / 2, seen
    assert seen["sky"][0] < seen["none"][0] / 2 and abs(seen["sky"][1] - seen["none"][1]) <= 3, seen
    print("PASS subject and sky layers stay apart", seen)
