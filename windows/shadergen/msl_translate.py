#!/usr/bin/env python3
"""Translate engine/shaders/chromafilm_kernels.metal for the Windows port.

Two outputs come from the one unmodified upstream file:
  hlsl/<kernel>.hlsl + kernels_common.hlsli   compute shaders for Direct3D 12
  cpu_kernels.inc                             double precision C++ reference

The formulas and constants are never retyped by hand. Only syntax is rewritten.
Usage: msl_translate.py <kernels.metal> <out_dir>
"""
import re
import sys
from pathlib import Path

# The histogram uses threadgroup atomics and gets its own emitters.
HISTOGRAM = "k_histogram_256"


def balanced(s, i, o="(", c=")"):
    """Index just past the bracket matching s[i]."""
    depth = 0
    for j in range(i, len(s)):
        if s[j] == o:
            depth += 1
        elif s[j] == c:
            depth -= 1
            if depth == 0:
                return j + 1
    raise ValueError("unbalanced near " + s[i:i + 60])


def split_args(s):
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def strip_comments(s):
    return re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", "", s, flags=re.S))


class Kernel:
    def __init__(self, name, params, body):
        self.name, self.body = name, body
        self.tex, self.buf = [], []
        for p in split_args(params.replace("<float, ", "<float@")):
            p = p.replace("<float@", "<float, ")
            m = re.search(r"\[\[(\w+)(?:\((\d+)\))?\]\]", p)
            kind, idx = m.group(1), int(m.group(2) or 0)
            decl = re.sub(r"\[\[.*?\]\]", "", p).strip()
            if kind == "texture":
                t = re.match(r"texture(2d|3d)<float, access::(\w+)>\s+(\w+)", decl)
                self.tex.append((idx, t.group(1), t.group(2), t.group(3)))
            elif kind == "buffer":
                b = re.match(r"(?:constant|device const|device)\s+(\w+)\s*([&*])\s*(\w+)", decl)
                self.buf.append((idx, b.group(1), b.group(2), b.group(3)))
            elif kind not in ("thread_position_in_grid", "thread_index_in_threadgroup"):
                raise ValueError(kind)


def parse(path):
    s = strip_comments(Path(path).read_text(encoding="utf-8"))
    s = s.replace("<float,access::", "<float, access::")
    s = re.sub(r"typedef struct (\w+) (\{.*?\}) \1;", r"struct \1 \2;", s, flags=re.S)
    s = re.sub(r"#include.*|using namespace.*", "", s)
    consts = re.findall(r"constant bool (\w+) \[\[function_constant\((\d+)\)\]\];", s)
    s = re.sub(r"constant bool \w+ \[\[function_constant\(\d+\)\]\];", "", s)
    kernels, common, pos = [], "", 0
    for m in re.finditer(r"kernel void (\w+)\s*\(", s):
        common += s[pos:m.start()]
        e = balanced(s, m.end() - 1)
        b = s.index("{", e)
        f = balanced(s, b, "{", "}")
        kernels.append(Kernel(m.group(1), s[m.end():e - 1], s[b:f]))
        pos = f
    return common + s[pos:], kernels, [c[0] for c in consts]


# ------------------------------------------------------------------ HLSL

def rewrite_calls(s):
    """Texture methods, and constructors with a single argument."""
    out, i = "", 0
    pat = re.compile(r"(\w+)\.(read|write|sample)\(|\b((?:float|uint|int)[234])\(|(\w+)\.get_(width|height)\(\)")
    while True:
        m = pat.search(s, i)
        if not m:
            return out + s[i:]
        out += s[i:m.start()]
        if m.group(4):
            out += f"tex_{m.group(5)}({m.group(4)})"
            i = m.end()
            continue
        e = balanced(s, m.end() - 1)
        args = [rewrite_calls(a) for a in split_args(s[m.end():e - 1])]
        if m.group(3):
            t = m.group(3)
            out += f"(({t})({args[0]}))" if len(args) == 1 else f"{t}({', '.join(args)})"
        elif m.group(2) == "read":
            out += f"{m.group(1)}[{args[0]}]"
        elif m.group(2) == "write":
            out += f"{m.group(1)}[{args[1]}] = {args[0]}"
        elif args[0] == "samp":  # pixel coordinates
            t = m.group(1)
            out += f"{t}.SampleLevel(g_linear, ({args[1]}) / float2(tex_width({t}), tex_height({t})), 0)"
        else:
            out += f"{m.group(1)}.SampleLevel(g_linear, {args[1]}, 0)"
        i = e


def replace_once(s, a, b):
    if s.count(a) > 1:
        raise ValueError("ambiguous: " + a)
    return s.replace(a, b)


def hlsl(s):
    # HLSL has no pointers: a byte mask inside the uint buffer becomes (buffer, first word).
    s = replace_once(s, "selection_sample(device const uchar* data,", "selection_sample(StructuredBuffer<uint> grid, uint data,")
    s = replace_once(s, "auto data=reinterpret_cast<device const uchar*>(grid+m.raster_offset);", "uint data=m.raster_offset;")
    s = s.replace("selection_sample(data,", "selection_sample(grid,data,")
    s = re.sub(r"\bdata\[([^\[\]]*)\]", r"byte_at(grid, data, \1)", s)
    s = re.sub(r"\bdevice const (\w+)& ", r"\1 ", s)
    s = re.sub(r"\bdevice const (\w+)\* ", r"StructuredBuffer<\1> ", s)
    # Function arguments; global constants start a line.
    s = re.sub(r"(?<=[(,\s])constant (\w+)\* ", r"StructuredBuffer<\1> ", s)
    s = re.sub(r"(?<=[(,\s])constant (\w+)& ", r"\1 ", s)
    # Scalar arrays take 16 bytes per element in a constant buffer, 4 in Metal.
    for n, count in re.findall(r"^\s*float (\w+)\[(\d+)\];", s, flags=re.M):
        s = replace_once(s, f"float {n}[{count}];", " ".join(f"float {n}_{i};" for i in range(int(count))))
    s = re.sub(r"\bP\.(global_wheel)\[(\d)\]", r"P.\1_\2", s)
    s = re.sub(r"constexpr sampler \w+\([^;]*;", "", s)
    s = re.sub(r"\bconst float3 (\w+)\(([^;]*)\);", r"const float3 \1 = float3(\2);", s)
    s = s.replace("static inline ", "").replace("inline ", "")
    s = re.sub(r"^constant ", "static const ", s, flags=re.M)
    s = s.replace("constexpr ", "const ")
    s = re.sub(r"texture2d<float, access::read> ", "Texture2D<float4> ", s)
    for w in ("out", "shared", "sample", "linear", "local", "half"):
        s = re.sub(rf"(?<![\w.]){w}\b(?!\()", w + "_v", s)
    s = rewrite_calls(s)
    s = re.sub(r"\bmix\(", "lerp(", s)
    s = re.sub(r"\bfma\(", "mad(", s)
    s = re.sub(r"\bfabs\(", "abs(", s)
    s = re.sub(r"\bfract\(", "frac(", s)
    s = re.sub(r"\bround\(", "msl_round(", s)
    s = re.sub(r"\bselect\(", "msl_select(", s)
    return s.replace("M_PI_F", "3.14159265358979323846f")


HLSL_PRE = """// Generated from engine/shaders/chromafilm_kernels.metal (Koma, Apache-2.0). Do not edit.
#pragma once
SamplerState g_linear : register(s0);
uint tex_width(Texture2D<float4> t) { uint w, h; t.GetDimensions(w, h); return w; }
uint tex_height(Texture2D<float4> t) { uint w, h; t.GetDimensions(w, h); return h; }
uint tex_width(RWTexture2D<float4> t) { uint w, h; t.GetDimensions(w, h); return w; }
uint tex_height(RWTexture2D<float4> t) { uint w, h; t.GetDimensions(w, h); return h; }
// Metal rounds halves away from zero, HLSL to even.
float msl_round(float x) { return sign(x) * floor(abs(x) + 0.5f); }
uint byte_at(StructuredBuffer<uint> b, uint first, uint i) { return b[first + (i >> 2)] >> (8 * (i & 3)) & 255; }
float max3(float a, float b, float c) { return max(a, max(b, c)); }
float min3(float a, float b, float c) { return min(a, min(b, c)); }
float3 msl_select(float3 a, float3 b, bool3 c) {
    return float3(c.x ? b.x : a.x, c.y ? b.y : a.y, c.z ? b.z : a.z);
}
"""


def hlsl_histogram(k):
    shared = "".join(f"groupshared uint {n}[{c}];\n" for n, c in re.findall(r"threadgroup atomic_uint (\w+)\[(\d+)\];", k.body))
    b = re.sub(r"threadgroup atomic_uint \w+\[\d+\];", "", k.body)
    order = r", memory_order_relaxed\)"
    b = re.sub(r"atomic_store_explicit\(&(\w+\[\w+\]), (\w+)" + order, r"\1 = \2", b)
    b = re.sub(r"atomic_load_explicit\(&(\w+\[\w+\])" + order, r"\1", b)
    b = re.sub(r"atomic_fetch_add_explicit\(&(\w+\[[^\]]+\]), (\w+)" + order, r"InterlockedAdd(\1, \2)", b)
    b = b.replace("threadgroup_barrier(mem_flags::mem_threadgroup)", "GroupMemoryBarrierWithGroupSync()")
    return ('#include "kernels_common.hlsli"\n' + shared + "Texture2D<float4> src_srgb : register(t0);\n"
            "RWStructuredBuffer<uint> out_bins : register(u8);\nConstantBuffer<HistogramParams> P : register(b1);\n"
            "[numthreads(16, 16, 1)]\nvoid main(uint3 gid3 : SV_DispatchThreadID, uint tid : SV_GroupIndex) {\n"
            f"    uint2 gid = gid3.xy;\n{hlsl(b)}\n}}\n")


def inner_fast_path(s):
    """Convolutions mirror each index at the edges. Away from the edges the mirror changes nothing, so those pixels run the
    same loop without it. Same operations in the same order: the results are identical, bit by bit."""
    def split(m):
        ind, d, r, var, ax, size, body = m.groups()
        loop = lambda e: f"for (int {d} = -{r}; {d} <= {r}; ++{d}) {{ int {var} = {e};{body}}}"
        return (f"{ind}[branch] if (int(gid.{ax}) >= {r} && int(gid.{ax}) + {r} < {size}) {{ {loop(f'int(gid.{ax}) + {d}')} }}\n"
                f"{ind}else {{ {loop(f'reflect_index(int(gid.{ax}) + {d}, {size})')} }}")
    return re.sub(r"( *)for \(int (\w+) = -(\w+); \2 <= \3; \+\+\2\) \{\s*int (\w+) = reflect_index\(int\(gid\.([xy])\) \+ \2, (\w+)\);(.*?)\}",
                  split, s, flags=re.S)


def emit_hlsl(common, kernels, consts, out):
    out.mkdir(parents=True, exist_ok=True)
    pre = HLSL_PRE + "".join(f"#ifndef {c}\n#define {c} false\n#endif\n" for c in consts)
    (out / "kernels_common.hlsli").write_text(pre + hlsl(common), encoding="utf-8")
    masks = [f"{k.name} {sum(1 << t[0] for t in k.tex if t[2] == 'write')}\n" for k in kernels]
    (out / "writes.txt").write_text("".join(masks), encoding="utf-8")
    for k in kernels:
        if k.name == HISTOGRAM:
            (out / f"{k.name}.hlsl").write_text(hlsl_histogram(k), encoding="utf-8")
            continue
        s = '#include "kernels_common.hlsli"\n'
        for i, dim, acc, name in k.tex:
            if acc == "write":
                s += f"RWTexture2D<float4> {name} : register(u{i});\n"
            else:
                s += f"Texture{dim.upper()}<float4> {name} : register(t{i});\n"
        for i, typ, ref, name in k.buf:
            if ref == "*":
                s += f"StructuredBuffer<{typ}> {name} : register(t{8 + i});\n"
            elif re.fullmatch(r"(float|u?int)\d?", typ):
                s += f"cbuffer cb{i} : register(b{i}) {{ {typ} {name}; }}\n"
            else:
                s += f"ConstantBuffer<{typ}> {name} : register(b{i});\n"
        s += f"[numthreads(8, 8, 1)]\nvoid main(uint3 gid3 : SV_DispatchThreadID) {{\n    uint2 gid = gid3.xy;\n{inner_fast_path(hlsl(k.body))}\n}}\n"
        (out / f"{k.name}.hlsl").write_text(s, encoding="utf-8")


# ------------------------------------------------------------------ C++

def cpp(s):
    s = re.sub(r"\b(\w+)\.yz = ([^;]*);", r"\1.set_yz(\2);", s)
    s = re.sub(r"\b(\w+)\.yz \*= ([^;]*);", r"\1.set_yz(\1.yz * (\2));", s)
    s = s.replace("reinterpret_cast<device const ", "reinterpret_cast<const ")
    s = re.sub(r"constexpr sampler (\w+)\(([^;]*)\);",
               lambda m: f"const sampler {m[1]}{{{'true' if 'pixel' in m[2] else 'false'}}};", s)
    s = s.replace("constexpr ", "const ").replace("device const ", "const ")
    s = re.sub(r"\bconstant ", "const ", s)
    s = re.sub(r"texture2d<float, access::read> ", "const texture2d& ", s)
    s = re.sub(r"\.(xyz|rgb|yz|xy|xxx|yyy|zzz)\b(?!\()", r".\1()", s)
    return re.sub(r"\bfloat([234]?)\b", r"real\1", s)


def cpp_histogram(k):
    """The code between two barriers runs for a whole thread group before the next part."""
    names = re.findall(r"threadgroup atomic_uint (\w+\[\d+\]);", k.body)
    b = re.sub(r"threadgroup atomic_uint \w+\[\d+\];", "", k.body[1:-1])
    parts = b.split("threadgroup_barrier(mem_flags::mem_threadgroup);")
    s = "static void histogram_256(const texture2d& src_srgb, uint* out_bins) {\n"
    s += "    HistogramParams P{src_srgb.w, src_srgb.h};\n" + "".join(f"    static uint {n};\n" for n in names)
    s += "    for (uint gy = 0; gy < P.height; gy += 16) for (uint gx = 0; gx < P.width; gx += 16) {\n"
    for p in parts:
        s += f"        for (uint tid = 0; tid < 256; ++tid) {{ uint2 gid(gx + tid % 16, gy + tid / 16);\n{cpp(p)}\n        }}\n"
    return s + "    }\n}\n"


def emit_cpp(common, kernels, consts, out):
    s = "// Generated from engine/shaders/chromafilm_kernels.metal (Koma, Apache-2.0). Do not edit.\n"
    s += "".join(f"static bool {c} = false;\n" for c in consts)
    s += cpp(common)
    for m in re.finditer(r"struct (\w+) \{(.*?)\};", common, re.S):
        s += f"template<> void load({m[1]}& p, Reader& r) {{\n"
        for typ, names in re.findall(r"(\w+)\s+([^;]+);", m[2]):
            for n in names.split(","):
                n = re.match(r"\s*(\w+)", n)[1]
                s += f"    r.get(p.{n});\n"
        s += "}\n"
    table = ""
    for k in kernels:
        if k.name == HISTOGRAM:
            s += cpp_histogram(k)
            continue
        params = [f"const texture{d}& {n}" for _, d, _, n in k.tex]
        call = [f"a.t{d}({i})" for i, d, _, _ in k.tex]
        setup = ""
        for i, typ, ref, name in k.buf:
            t = cpp(typ + " ").strip()
            params.append(f"const {t}{ref} {name}")
            if ref == "*":
                setup += f"    auto b{i} = a.array<{t}>({i});\n"
                call.append(f"b{i}.data()")
            else:
                setup += f"    auto b{i} = a.value<{t}>({i});\n"
                call.append(f"b{i}")
        s += f"static void {k.name}({', '.join(params)}, uint2 gid) {cpp(k.body)}\n"
        flags = " ".join(f"{c} = a.flag(\"{c}\");" for c in consts)
        s += (f"static void run_{k.name}(Args& a) {{\n    {flags}\n{setup}"
              f"    a.each([&](uint2 gid) {{ {k.name}({', '.join(call + ['gid'])}); }});\n}}\n")
        table += f"    {{\"{k.name}\", run_{k.name}}},\n"
    s += f"static const std::unordered_map<std::string, void (*)(Args&)> kernel_table = {{\n{table}}};\n"
    (out / "cpu_kernels.inc").write_text(s, encoding="utf-8")


if __name__ == "__main__":
    common_src, kernel_list, const_list = parse(sys.argv[1])
    dest = Path(sys.argv[2])
    emit_hlsl(common_src, kernel_list, const_list, dest / "hlsl")
    emit_cpp(common_src, kernel_list, const_list, dest)
    print(len(kernel_list), "kernels:", " ".join(k.name for k in kernel_list))
