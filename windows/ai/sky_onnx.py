"""Rewrite the bundled Core ML sky model as ONNX with the same half precision weights.
Usage: sky_onnx.py SkySegmentation.mlpackage out.onnx"""
import os, struct, sys
import numpy as np
sys.path.insert(0, os.path.dirname(__file__))
from mlprogram import Program

def varint(n):
    n &= (1 << 64) - 1; out = b""
    while n > 127: out += bytes([n & 127 | 128]); n >>= 7
    return out + bytes([n])
def field(number, v):
    if isinstance(v, int): return varint(number << 3) + varint(v)
    if isinstance(v, float): return varint(number << 3 | 5) + struct.pack("<f", v)
    if isinstance(v, str): v = v.encode()
    return varint(number << 3 | 2) + varint(len(v)) + v
def attribute(name, v):
    b = field(1, name)
    if isinstance(v, str): return b + field(4, v) + field(20, 3)
    if isinstance(v, int): return b + field(3, v) + field(20, 2)
    return b + b"".join(field(8, int(x)) for x in v) + field(20, 7)
def node(op, inputs, output, **attrs):
    return b"".join(field(1, x) for x in inputs) + field(2, output) + field(3, output) + field(4, op) + b"".join(field(5, attribute(k, v)) for k, v in attrs.items())
def tensor(name, a):
    kind = {"float16": 10, "float32": 1, "int64": 7}[a.dtype.name]
    return b"".join(field(1, int(d)) for d in a.shape) + field(2, kind) + field(8, name) + field(9, a.tobytes())
def info(name, dims):
    shape = b"".join(field(1, field(1, int(d))) for d in dims)
    return field(1, name) + field(2, field(1, field(1, 1) + field(2, shape)))

def main(package, out):
    p = Program(package); consts = {}; nodes = []; weights = [tensor("no_roi", np.zeros(0, np.float32))]
    def get(v): return consts[v] if isinstance(v, str) and v in consts else v
    for op, args, outs, attrs in p.ops:
        name = outs[0][0]
        if op == "const": consts[name] = p.value(attrs["val"]); continue
        a = {k: [get(x) for x in v] for k, v in args.items()}
        def ints(k): return [int(x) for x in np.atleast_1d(a[k][0])]
        def weight(k):
            w = f"{name}.{k}"; weights.append(tensor(w + ".half", a[k][0])); nodes.append(node("Cast", [w + ".half"], w, to=1)); return w
        def pads():
            if a["pad_type"] == ["valid"]: return [0, 0, 0, 0]
            assert a["pad_type"] == ["custom"]; t, b, l, r = ints("pad"); return [t, l, b, r]
        if op == "conv":
            nodes.append(node("Conv", [a["x"][0], weight("weight"), weight("bias")], name, dilations=ints("dilations"), group=ints("groups")[0],
                kernel_shape=a["weight"][0].shape[2:], pads=pads(), strides=ints("strides")))
        elif op == "max_pool": nodes.append(node("MaxPool", a["x"], name, ceil_mode=ints("ceil_mode")[0], kernel_shape=ints("kernel_sizes"), pads=pads(), strides=ints("strides")))
        elif op == "relu": nodes.append(node("Relu", a["x"], name))
        elif op == "sigmoid": nodes.append(node("Sigmoid", a["x"], name))
        elif op == "add": nodes.append(node("Add", a["x"] + a["y"], name))
        elif op == "concat":
            assert not a["interleave"][0]; nodes.append(node("Concat", a["values"], name, axis=ints("axis")[0]))
        elif op == "upsample_bilinear":
            assert not a["align_corners"][0]
            weights.append(tensor(name + ".scale", np.array([1, 1, float(a["scale_factor_height"][0]), float(a["scale_factor_width"][0])], np.float32)))
            nodes.append(node("Resize", [a["x"][0], "no_roi", name + ".scale"], name, coordinate_transformation_mode="half_pixel", mode="linear"))
        else: sys.exit(f"operation {op} is not covered")
    graph = b"".join(field(1, n) for n in nodes) + field(2, "sky") + b"".join(field(5, w) for w in weights)
    graph += b"".join(field(11, info(n, dims)) for n, (_, dims) in p.inputs) + b"".join(field(12, info(n, [1, 1, 320, 320])) for n in p.outputs)
    model = field(1, 7) + field(2, "koma sky_onnx.py") + field(7, graph) + field(8, field(1, "") + field(2, 12))
    open(out, "wb").write(model)

if __name__ == "__main__": main(*sys.argv[1:])
