"""Translate Koma's Objective-C++ sources to C++20.

The app logic (catalog rules, option parsers, geometry, export workflow, web bridge)
is kept in the original files. This script rewrites the Objective-C syntax they use
and foundation.hpp supplies the runtime classes. It is not a general translator:
anything unexpected stops the build instead of being guessed.
"""
import re, sys

ID_TYPES = set("""NSString NSMutableString NSDictionary NSMutableDictionary NSArray NSMutableArray NSSet NSMutableSet
NSData NSMutableData NSNumber NSURL NSDate NSError UTType NSUUID NSNotification NSColor NSFont""".split())
# id-valued properties reached with dot syntax
PROPS = set("""count length bytes mutableBytes lastPathComponent pathExtension stringByDeletingPathExtension
stringByDeletingLastPathComponent lowercaseString uppercaseString path UTF8String fileSystemRepresentation intValue
boolValue doubleValue floatValue stringValue firstObject lastObject allKeys allValues fileSize fileModificationDate fileType
timeIntervalSince1970 UUIDString stringByStandardizingPath isFileURL URLByDeletingLastPathComponent
URLByDeletingPathExtension URLByResolvingSymlinksInPath""".split())
# our own C++ classes that stand in for AppKit objects are held by pointer
POINTERS = set("panel alert confirm options picker next failure".split())
POINTER_CALLS = set("settings tagName fileExtension indexOfSelectedItem".split())
SELF_CALLS = set("agentProfiles softProofMode backupDirectory restorePanel".split())
RAW_CLASSES = set("ChromaFilmAppDelegate CFLibraryStore KomaOutputView".split())
WORDS = {"nil": "nullptr", "YES": "true", "NO": "false", "BOOL": "bool", "__block": "", "__strong": "", "__weak": "",
         "__unsafe_unretained": "", "_Nullable": "", "NSInteger": "int64_t", "NSUInteger": "size_t", "CGFloat": "double"}
KEYWORDS = set("return in case else throw co_return and or not".split())

TOKEN = re.compile(r'''(?P<ws>\s+)|(?P<com>//[^\n]*|/\*.*?\*/)|(?P<raw>R"(?P<d>[^(\s]*)\(.*?\)(?P=d)")|(?P<str>"(?:[^"\\\n]|\\.)*")
|(?P<chr>'(?:[^'\\\n]|\\.)+')|(?P<num>\.?\d(?:'?[\w.]|(?<=[eE])[+-])*)|(?P<id>[A-Za-z_]\w*)
|(?P<op>->|::|\+\+|--|<<=|<<|<=|>=|==|!=|&&|\|\||[-+*/%&|^]=|\.\.\.|.)''', re.S | re.X)
OPEN = {"(": ")", "[": "]", "{": "}"}


class Tok:
    __slots__ = ("ws", "t", "k", "kids", "line")
    def __init__(s, ws, t, k, line, kids=None): s.ws, s.t, s.k, s.line, s.kids = ws, t, k, line, kids
    def __repr__(s): return f"{s.t}@{s.line}"


def tokenize(src, name):
    out, ws, pos, line = [], "", 0, 1
    while pos < len(src):
        if src[pos] == "#" and not src[src.rfind("\n", 0, pos) + 1:pos].strip():
            end = pos
            while True:
                end = src.find("\n", end)
                if end < 0: end = len(src); break
                if src[end - 1] != "\\": break
                end += 1
            text = src[pos:end]
            if not re.match(r"#\s*(import|include|pragma)", text): out.append(Tok("\n", text + "\n", "pp", line))
            line += text.count("\n"); pos = end; continue
        m = TOKEN.match(src, pos)
        text, kind = m.group(), m.lastgroup
        if kind == "d": kind = "raw"
        if m.group("raw"): kind = "raw"
        pos = m.end()
        if kind == "ws": ws += text
        elif kind == "com": ws += "\n" * text.count("\n") or " "
        else: out.append(Tok(ws, text, kind, line)); ws = ""
        line += text.count("\n")
    return out


def tree(toks, name):
    root = []; stack = [(None, root)]
    for t in toks:
        if t.k == "op" and t.t in OPEN:
            t.kids = []; t.k = "grp"; stack[-1][1].append(t); stack.append((t, t.kids))
        elif t.k == "op" and t.t in ")]}":
            g = stack.pop()[0]
            if g is None or OPEN[g.t] != t.t: sys.exit(f"{name}:{t.line}: unbalanced {t.t}")
        else: stack[-1][1].append(t)
    if len(stack) != 1: sys.exit(f"{name}: unclosed {stack[-1][0]}")
    return root


def split(kids, sep):
    parts = [[]]
    for t in kids:
        if t.k == "op" and t.t == sep: parts.append([])
        else: parts[-1].append(t)
    if len(parts) > 1 and not parts[-1]: parts.pop()
    return parts


class Out:
    """Output piece: text plus the token it came from, for looking back."""
    __slots__ = ("s", "t")
    def __init__(o, s, t=""): o.s, o.t = s, t


class Translator:
    def __init__(self, name): self.name = name; self.selectors = {}

    def fail(self, t, why): sys.exit(f"{self.name}:{t.line}: {why}")

    def text(self, kids, refs=False): return "".join(o.s for o in self.seq(kids, refs))

    def operand(self, out):
        if not out: return False
        t = out[-1].t
        if t == "ctl": return False
        return bool(re.match(r'[\w)\]"\']', t[:1] or " ") or t in ("()", "[]", "{}")) and t not in KEYWORDS

    def seq(self, kids, refs=False):
        out = []; i = 0; decl = False
        def peek(n, d=0): return kids[n + d].t if n + d < len(kids) else ""
        while i < len(kids):
            t = kids[i]; ws = t.ws; s = t.t
            if t.k == "pp": out.append(Out(ws + s, ";")); i += 1; continue
            if t.k == "op" and s == ";": decl = False
            if s == "@":
                n = kids[i + 1]
                if n.k == "str":
                    lits = [n.t]; i += 2
                    while peek(i) == "@" and i + 1 < len(kids) and kids[i + 1].k == "str": lits.append(kids[i + 1].t); i += 2
                    while i < len(kids) and kids[i].k == "str": lits.append(kids[i].t); i += 1
                    out.append(Out(f'{ws}S({" ".join(lits)})', "()")); continue
                if n.k == "num": out.append(Out(f"{ws}num({n.t})", "()")); i += 2; continue
                if n.t == "-" and kids[i + 2].k == "num": out.append(Out(f"{ws}num(-{kids[i + 2].t})", "()")); i += 3; continue
                if n.t in ("YES", "NO"): out.append(Out(f"{ws}num({WORDS[n.t]})", "()")); i += 2; continue
                if n.t == "(": out.append(Out(f"{ws}num({self.text(n.kids)})", "()")); i += 2; continue
                if n.t == "[":
                    items = ", ".join(self.text(p) for p in split(n.kids, ",")) if n.kids else ""
                    out.append(Out(f"{ws}arr({{{items}}})", "()")); i += 2; continue
                if n.t == "{":
                    pairs = []
                    for p in split(n.kids, ",") if n.kids else []:
                        depth = 0
                        for j, x in enumerate(p):
                            if x.t == "?": depth += 1
                            if x.t == ":":
                                if not depth: break
                                depth -= 1
                        else: self.fail(n, "dictionary literal")
                        pairs.append(f"{{{self.text(p[:j])}, {self.text(p[j + 1:])}}}")
                    out.append(Out(f"{ws}dict({{{', '.join(pairs)}}})", "()")); i += 2; continue
                if n.t == "autoreleasepool": i += 2; continue
                if n.t == "encode": self.fail(t, "@encode")
                if n.t == "selector": out.append(Out(ws + "S(\"" + "".join(x.t for x in kids[i + 2].kids) + "\")", "()")); i += 3; continue
                self.fail(t, f"@{n.t}")
            if s == "^" and t.k == "op" and not self.operand(out):
                i += 1; ret = ""; args = ""
                while kids[i].t not in "({": ret += kids[i].ws + WORDS.get(kids[i].t, kids[i].t); i += 1
                if kids[i].t == "(": args = self.text(kids[i].kids); i += 1
                if ret.replace("*", "").strip() in ID_TYPES: ret = "id"
                body = kids[i]; i += 1
                if body.t != "{": self.fail(t, "block")
                cap = "&" if refs else "="
                out.append(Out(f"{ws}[{cap}]({args}) mutable {'-> ' + ret if ret else ''}{{{self.text(body.kids)}\n}}", "{}")); continue
            if t.k == "grp" and s == "[":
                i += 1
                if self.operand(out) and not (out[-1].t == "{}" and "\n" in ws): out.append(Out(f"{ws}[{self.text(t.kids)}]", "[]")); continue
                if i < len(kids) and kids[i].t in "({" and kids[i].k == "grp" or not t.kids:
                    out.append(Out(f"{ws}[{''.join(x.ws + x.t for x in t.kids)}]", "op")); continue
                if t.kids[0].t == "[" and len(t.kids) == 1:  # [[attribute]]
                    out.append(Out(f"{ws}[[{''.join(x.t for x in t.kids[0].kids)}]]", "op")); continue
                out.append(Out(ws + self.message(t), "()")); continue
            if t.k == "grp":
                i += 1
                if s == "(":
                    k = t.kids
                    if k and k[0].t.startswith("__bridge"): out.append(Out(ws, ",")); continue
                    if out and out[-1].t == "for":
                        at = next((j for j, x in enumerate(k) if x.t == "in" and x.k == "id"), None)
                        if at is not None:
                            out.append(Out(f"{ws}({self.text(k[:at])} : iter({self.text(k[at + 1:])}))", "ctl")); continue
                    if len(k) > 2 and peek(i - 2) == "void" and k[0].t == "^": self.fail(t, "block type")
                    byref = bool(out) and out[-1].t in ("dispatch_sync", "dispatch_apply")
                    control = bool(out) and out[-1].t in ("if", "while", "for", "switch")
                    out.append(Out(f"{ws}({self.text(k, byref)})", "ctl" if control else "()")); continue
                out.append(Out(f"{ws}{{{self.text(t.kids)}{ws if ws.strip(' ') else ''}\n}}" if len(t.kids) > 6 else f"{ws}{{{self.text(t.kids)}}}", "{}")); continue
            if t.k == "id":
                if s == "void" and peek(i, 1) == "(" and kids[i + 1].kids and kids[i + 1].kids[0].t == "^":
                    name = "".join(x.t for x in kids[i + 1].kids[1:])
                    args = self.text(kids[i + 2].kids)
                    out.append(Out(f"{ws}std::function<void({args})> {name}", "id")); i += 3; continue
                if s == "__autoreleasing": i += 1; continue
                if s in ID_TYPES or s == "id":
                    j = i + 1
                    if peek(j) == "<":
                        d = 0
                        while True:
                            d += {"<": 1, ">": -1}.get(kids[j].t, 0); j += 1
                            if not d: break
                    if s == "id" or peek(j) == "*":
                        if s != "id": j += 1
                        while peek(j) in ("__strong", "__weak", "__autoreleasing"): j += 1
                        if peek(j) == "(" and kids[j].kids and kids[j].kids[0].t == "^":   # a block type that returns an object
                            out.append(Out(f"{ws}std::function<id({self.text(kids[j + 1].kids)})> {''.join(x.t for x in kids[j].kids[1:])}", "id")); i = j + 2; continue
                        decl = True; out.append(Out(ws + "id", "id")); i = j
                        if i < len(kids) and kids[i].k == "id" and not kids[i].ws: kids[i].ws = " "
                        continue
                if peek(i, 1) == "." and re.match(r"(NS|UT)[A-Z]", s):
                    n = kids[i + 2].t
                    out.append(Out(f"{ws}cls_{s}" if n == "class" else f"{ws}{s}::{n}()", "()")); i += 3; continue
                if s == "self" and peek(i, 1) == ".":
                    n = kids[i + 2].t
                    if n == "metalCanvas" and peek(i, 3) == ".": out.append(Out(f"{ws}self->{n}->{kids[i + 4].t}", "()")); i += 5; continue
                    out.append(Out(f"{ws}self->{n}{'()' if n in SELF_CALLS else ''}", "()")); i += 3; continue
                if s in POINTERS and peek(i, 1) == ".":
                    n = kids[i + 2].t
                    out.append(Out(f"{ws}{s}->{n}{'()' if n in POINTER_CALLS else ''}", "()")); i += 3; continue
                if s in WORDS:
                    if WORDS[s]: out.append(Out(ws + WORDS[s], WORDS[s]))
                    i += 1; continue
            if s == "." and t.k == "op" and i + 1 < len(kids) and kids[i + 1].t in PROPS and peek(i, 2) != "(":
                out.append(Out(f"{ws}->{kids[i + 1].t}()", "()")); i += 2; continue
            if s == "." and peek(i, 1) == "class": self.fail(t, "class property")
            if s == "?" and peek(i, 1) == ":":
                j = len(out)
                while j and out[j - 1].t not in ("=", ",", ";", "return", ":", "?", "&&", "||", "{", "pp", "+=", "<<"): j -= 1
                lhs = "".join(o.s for o in out[j:]); del out[j:]
                i += 2; k = i
                while k < len(kids) and not (kids[k].k == "op" and kids[k].t in ",;"): k += 1
                rhs = self.text(kids[i:k]); i = k
                lead = re.match(r"\s*", lhs).group()
                out.append(Out(f"{lead}elvis({lhs.strip()}, {rhs.strip()})", "()")); continue
            if s == "*" and decl and out and out[-1].t == ",": i += 1; continue
            out.append(Out(ws + s, s if t.k != "str" else '"')); i += 1
        return out

    def message(self, g):
        k = g.kids; i = 0
        # receiver: optional casts, a primary, then postfix operators
        while k[i].t == "(" and i + 1 < len(k) and (k[i + 1].k == "id" and k[i].kids and k[i].kids[-1].t in ("*", "id")): i += 1
        i += 2 if k[i].t == "@" else 1
        while i < len(k):
            if k[i].t in (".", "->", "::"): i += 2
            elif k[i].k == "grp" and k[i].t in "([" and not (k[i].t == "[" and k[i].ws): i += 1
            else: break
        recv = self.text(k[:i]).strip()
        if i >= len(k) or k[i].k != "id": self.fail(g, "message to " + recv)
        names, args = [], []
        if i + 1 == len(k): names = [k[i].t]
        else:
            while i < len(k):
                if k[i].k != "id" or i + 1 >= len(k) or k[i + 1].t != ":": self.fail(g, f"selector near {k[i].t}")
                part = k[i].t; i += 2; start = i; tern = 0
                while i < len(k):
                    if k[i].t == "?" : tern += 1
                    elif k[i].t == ":" and k[i].k == "op":
                        if tern: tern -= 1
                    elif not tern and i > start and k[i].k == "id" and i + 1 < len(k) and k[i + 1].t == ":" : break
                    i += 1
                arg = k[start:i]
                if part == "error" and len(arg) == 1 and arg[0].t == "nil": continue
                names.append(part); args.append(self.text(arg).strip())
        sel = "_".join(names)
        if sel in ("new", "class", "default"): sel += "_"
        if sel == "class_": return "cls_" + recv
        if sel in ("retain",): self.fail(g, sel)
        isclass = re.fullmatch(r"(NS|UT|CF|Koma|Chroma)[A-Z]\w+", recv) and not recv.startswith("NSApp")
        self.selectors.setdefault((recv if isclass else "") + "::" + sel, k[0].line)
        return f"{recv}{'::' if isclass else '->'}{sel}({', '.join(args)})"


def translate(path, skip=(), drop=(), patches=(), only=None):
    """Return (C++ text, {class: [declarations]}). skip: selectors, drop: C functions, structs or namespaces, only: keep just these C functions."""
    src = open(path, encoding="utf-8").read().replace("\r\n", "\n")
    for old, new in patches:
        if old not in src: sys.exit(f"{path}: patch no longer applies: {old[:70]!r}")
        src = src.replace(old, new)
    if only:   # keep the named functions; each ends at a brace in the first column
        kept = []
        for name in only:
            m = re.search(r"^[A-Za-z][^\n;=]*\b%s\([^;{]*\{.*?^\}\n" % name, src, re.M | re.S)
            if not m: sys.exit(f"{path}: no function {name}")
            kept.append(m.group(0))
        src = "\n".join(kept)
    # names of the runtime's own helper functions
    src = "".join(x if n % 2 else re.sub(r"\b(dict|num|arr|iter)\b", r"\1_", x) for n, x in enumerate(re.split(r'("(?:[^"\\\n]|\\.)*")', src)))
    tr = Translator(path); top = tree(tokenize(src, path), path)
    out = []; decls = {}; i = 0; cls = None; used = set()
    while i < len(top):
        t = top[i]
        if t.t == "@":
            word = top[i + 1].t
            if word in ("interface", "protocol", "class"):
                while not (top[i].t == "@" and top[i + 1].t == "end"):
                    if word == "class" and top[i].t == ";": break
                    i += 1
                i += 1 if word == "class" else 2; continue
            if word == "implementation":
                cls = top[i + 2].t; i += 3
                if top[i].t in "({" and top[i].k == "grp": i += 1
                if i < len(top) and top[i].k == "grp" and top[i].t == "{": i += 1
                continue
            if word == "end": cls = None; i += 2; continue
            tr.fail(t, "@" + word)
        if cls and t.t in "-+" and top[i + 1].t == "(":
            ret = tr.text(top[i + 1].kids).strip(); i += 2; names, params = [], []
            while top[i].t != "{":
                names.append(top[i].t); i += 1
                if top[i].t != ":": break
                params.append(f"{tr.text(top[i + 1].kids).strip()} {top[i + 2].t}"); i += 3
            sel = "_".join(names); body = top[i]; i += 1
            if sel in skip: used.add(sel); continue
            if ret == "instancetype": ret = cls + "*"
            decls.setdefault(cls, []).append(f"{ret} {sel}({', '.join(params)});")
            out.append(f"\n{ret} {cls}::{sel}({', '.join(params)}) {{{tr.text(body.kids)}\n}}\n"); continue
        # one C++ declaration: up to ';' or a closing body
        j = i
        while j < len(top):
            x = top[j]
            if x.k == "pp": break
            if x.t == ";": j += 1; break
            if x.k == "grp" and x.t == "{":
                j += 1
                if j < len(top) and top[j].t not in (";",) and top[i].t not in ("struct", "enum") and \
                   not any(y.t == "=" for y in top[i:j]): break
                if j < len(top) and top[j].t == ";": j += 1
                break
            j += 1
        if top[i].k == "pp": out.append(tr.text([top[i]])); i += 1; continue
        chunk = top[i:j]; i = j
        head = []
        for x in chunk:
            if x.t in "({=;" and x.k in ("grp", "op"): break
            if x.k == "id": head.append(x.t)
        name = head[-1] if head else ""
        if name in drop or (chunk[0].t in ("struct", "namespace") and len(head) > 1 and head[1] in drop):
            used.add(name if name in drop else head[1]); continue
        # drop functions inside a namespace too
        if chunk[0].t == "namespace":
            g = chunk[-1] if chunk[-1].t == "{" else chunk[-2]
            g.kids = prune(g.kids, drop, used)
        out.append(tr.text(chunk))
    missing = (set(skip) | set(drop)) - used
    if missing: sys.exit(f"{path}: nothing to skip: {sorted(missing)}")
    return re.sub(r"(?<![\w>])\(id\)(?=\w)", "", "".join(out)), decls, tr.selectors


def prune(kids, drop, used):
    out = []; start = 0
    for i, t in enumerate(kids):
        out.append(t)
        if (t.t == ";" and t.k == "op") or (t.t == "{" and t.k == "grp" and i and (kids[i - 1].t in ("(", "const"))) or t.k == "pp":
            chunk = kids[start:i + 1]; at = next((n for n, x in enumerate(chunk) if x.t == "(" and x.k == "grp"), 0)
            if at and chunk[at - 1].t in drop: used.add(chunk[at - 1].t); del out[-len(chunk):]
            start = i + 1
    return out
