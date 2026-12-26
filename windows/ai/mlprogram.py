"""Read the operations and weights of a Core ML "mlprogram" package. Standard library and numpy only."""
import os, struct
import numpy as np

def varint(b, i):
    r = s = 0
    while True:
        c = b[i]; i += 1; r |= (c & 127) << s; s += 7
        if c < 128: return r, i

def fields(b):
    """{field number: [values]} of one protobuf message."""
    i = 0; out = {}
    while i < len(b):
        key, i = varint(b, i); wire = key & 7
        if wire == 0: v, i = varint(b, i)
        elif wire == 1: v = b[i:i + 8]; i += 8
        elif wire == 5: v = b[i:i + 4]; i += 4
        elif wire == 2: n, i = varint(b, i); v = b[i:i + n]; i += n
        else: raise ValueError(f"wire type {wire}")
        out.setdefault(key >> 3, []).append(v)
    return out

TYPES = {1: np.bool_, 10: np.float16, 11: np.float32, 21: np.int8, 23: np.int32}

def packed(values, kind):
    raw = b"".join(v if isinstance(v, bytes) else bytes([v]) for v in values)
    if kind == "f": return np.frombuffer(raw, "<f4")
    out = []; i = 0
    while i < len(raw): v, i = varint(raw, i); out.append(v - (1 << 64) if v >> 63 else v)
    return np.array(out, np.int64)

def tensor_type(b):
    t = fields(fields(b)[1][0]); dims = [fields(fields(d)[1][0]).get(1, [0])[0] for d in t.get(3, [])]
    return t[1][0], dims

class Program:
    def __init__(self, package):
        root = os.path.join(package, "Data", "com.apple.CoreML")
        model = fields(open(os.path.join(root, "model.mlmodel"), "rb").read())
        self.blob = open(os.path.join(root, "weights", "weight.bin"), "rb").read()
        function = fields(fields(fields(model[502][0])[2][0])[2][0])
        block = fields(fields(function[3][0])[2][0])
        self.inputs = [(fields(v)[1][0].decode(), tensor_type(fields(v)[2][0])) for v in function[1]]
        self.outputs = [v.decode() for v in block[2]]
        self.ops = [self.operation(fields(o)) for o in block[3]]

    def value(self, b):
        v = fields(b); kind, dims = tensor_type(v[2][0])
        if 5 in v:
            at = fields(v[5][0])[2][0]
            magic, _, size, offset = struct.unpack_from("<IIQQ", self.blob, at)
            assert magic == 0xDEADBEEF
            return np.frombuffer(self.blob, TYPES[kind], size // np.dtype(TYPES[kind]).itemsize, offset).reshape(dims)
        t = fields(fields(v[3][0]).get(1, [b""])[0]); which = next(iter(t), 0)
        body = fields(t[which][0]).get(1, []) if which else []
        if which == 4: return body[0].decode() if not dims else [x.decode() for x in body]
        if which == 7: a = np.frombuffer(b"".join([t[7][0]] if not body else body), TYPES[kind])
        elif which == 1: a = packed(body, "f")
        else: a = packed(body, "i") if body else np.zeros(1, np.int64)
        return a.astype(TYPES[kind]).reshape(dims)

    def operation(self, o):
        args = {}
        for a in o.get(2, []):
            f = fields(a); args[f[1][0].decode()] = [
                x[1][0].decode() if 1 in x else self.value(x[2][0]) for x in (fields(b) for b in fields(f[2][0]).get(1, []))]
        attrs = {fields(a)[1][0].decode(): fields(a)[2][0] for a in o.get(5, [])}
        outs = [(fields(v)[1][0].decode(), tensor_type(fields(v)[2][0])) for v in o.get(3, [])]
        return o[1][0].decode(), args, outs, attrs
