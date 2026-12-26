"""Prepare the downloaded ONNX models for Windows' own machine learning runtime.
Usage: onnx_edit.py birefnet|dinov2 in.onnx out.onnx

birefnet: the export spells out each deformable convolution with GatherND on huge index tensors, which needs about
10 GB of memory. The same bilinear lookup is written with GridSample. The weights are not touched.
Both: weights are stored in half precision (cast back to single when loading) and the file version is one that Windows 11 reads."""
import os, sys
import numpy as np
sys.path.insert(0, os.path.dirname(__file__))
from mlprogram import fields, varint
from sky_onnx import attribute, field, node, tensor

def read_tensor(b):
    t = fields(b); dims = []
    for v in t.get(1, []):
        if isinstance(v, int): dims.append(v); continue
        i = 0
        while i < len(v): x, i = varint(v, i); dims.append(x)
    kinds = {1: "<f4", 6: "<i4", 7: "<i8", 9: "?", 10: "<f2"}
    if t[2][0] not in kinds or 9 not in t: return None
    return np.frombuffer(t[9][0], kinds[t[2][0]]).reshape(dims)

class Node:
    def __init__(self, raw):
        f = fields(raw); self.raw = raw; self.op = f[4][0].decode(); self.name = f.get(3, [b""])[0].decode()
        self.inputs = [x.decode() for x in f.get(1, [])]; self.outputs = [x.decode() for x in f[2]]; self.attrs = f.get(5, [])

def sample_with_grid(nodes, values):
    """Replace the four-corner lookup of every deformable convolution."""
    made = {}; producer = {o: n for n in nodes for o in n.outputs}; count = 0
    for n in nodes:
        if n.op != "Sum" or not n.name.endswith("/atrous_conv/Sum"): continue
        m = n.name[:-3]; at = lambda x: producer[m + x + "_output_0"]
        pad = at("Pad"); p = int(values[pad.inputs[1]][2]); coords = at("Add").outputs[0]
        _, _, k, two, h, w = values[at("Reshape").inputs[1]]; channels = int(values[at("Reshape_8").inputs[1]][2])
        assert h == w and two == 2 and p > 0 and list(values[pad.inputs[1]]) == [0, 0, p, p, 0, 0, p, p]
        c = lambda name, v: (m + "grid/" + name, tensor(m + "grid/" + name, v))
        consts = [c("shape", np.array([1, k * h, w, 2], np.int64)), c("xy", np.array([1, 0], np.int64)), c("scale", np.array(2 / (h - 1), np.float32)),
                  c("shift", np.array(2 * p / (h - 1) + 1, np.float32)), c("out", np.array([1, 1, channels, k, h, w], np.int64))]
        s, xy, scale, shift, out = [x[0] for x in consts]; t = lambda i: m + "grid/t%d" % i
        made[n.name] = ([x[1] for x in consts], [
            node("Transpose", [coords], t(0), perm=[0, 1, 2, 4, 5, 3]), node("Reshape", [t(0), s], t(1)), node("Gather", [t(1), xy], t(2), axis=3),
            node("Mul", [t(2), scale], t(3)), node("Sub", [t(3), shift], t(4)),
            node("GridSample", [pad.inputs[0], t(4)], t(5), align_corners=1, mode="bilinear", padding_mode="zeros"), node("Reshape", [t(5), out], n.outputs[0])])
        count += 1
    assert count == 20, count
    return made

def main(kind, source, target):
    model = fields(open(source, "rb").read()); graph = fields(model[7][0]); nodes = [Node(n) for n in graph[1]]
    weights = {fields(b)[8][0].decode(): b for b in graph.get(5, [])}
    values = {n.outputs[0]: read_tensor(fields(n.attrs[0])[5][0]) for n in nodes if n.op == "Constant" and 5 in fields(n.attrs[0])}
    made = sample_with_grid(nodes, values) if kind == "birefnet" else {}
    if kind == "dinov2": graph[12] = graph[12][:1]
    # keep what the output still needs
    producer = {o: n for n in nodes for o in n.outputs}; keep = set(); todo = [fields(o)[1][0].decode() for o in graph[12]]; used = set()
    while todo:
        name = todo.pop(); n = producer.get(name)
        if n is None: used.add(name); continue
        if id(n) in keep: continue
        keep.add(id(n))
        if n.name in made:
            for raw in made[n.name][1]: todo += [i.decode() for i in fields(raw)[1] if "/grid/" not in i.decode()]
        else: todo += [i for i in n.inputs if i]
        for a in n.attrs: assert 6 not in fields(a), "subgraph"
    body = []; tensors = []
    for name, raw in weights.items():
        if name not in used: continue
        v = read_tensor(raw)
        if v is not None and v.dtype == np.float32 and v.size > 256 and np.abs(v).max() < 60000:
            tensors.append(tensor(name + ".half", v.astype(np.float16))); body.append(node("Cast", [name + ".half"], name, to=1))
        else: tensors.append(raw)
    for n in nodes:
        if id(n) not in keep: continue
        if n.name in made: tensors += made[n.name][0]; body += made[n.name][1]
        else: body.append(n.raw)
    g = b"".join(field(1, n) for n in body) + field(2, kind) + b"".join(field(5, w) for w in tensors) + b"".join(field(11, x) for x in graph[11]) + b"".join(field(12, x) for x in graph[12])
    open(target, "wb").write(field(1, 8) + field(2, "koma onnx_edit.py") + field(7, g) + b"".join(field(8, o) for o in model[8]))

if __name__ == "__main__": main(*sys.argv[1:])
