#!/usr/bin/env python3
"""Lua 5.0 bytecode reader for SWBF2 .script files (float numbers).

Usage: python tools/luadis50.py <folder with .script files> <output folder>

The .script files come from LVLTool's Extract on a .lvl (for example shell.lvl).
Listings are for reading only; do not commit them, they are the game's code.

Writes a readable listing per script: every function, named by where its
closure is stored, with calls and assignments rebuilt as expressions.
Control flow is not reconstructed; jumps and tests are shown as-is.
"""
import struct, sys, os

OPS = ["MOVE","LOADK","LOADBOOL","LOADNIL","GETUPVAL","GETGLOBAL","GETTABLE","SETGLOBAL",
       "SETUPVAL","SETTABLE","NEWTABLE","SELF","ADD","SUB","MUL","DIV","POW","UNM","NOT",
       "CONCAT","JMP","EQ","LT","LE","TEST","CALL","TAILCALL","RETURN","FORLOOP","TFORLOOP",
       "TFORPREP","SETLIST","SETLISTO","CLOSE","CLOSURE"]
MAXSTACK = 128  # this build: constants start at RK index 128

class R:
    def __init__(s, d, p): s.d, s.p = d, p
    def b(s): v = s.d[s.p]; s.p += 1; return v
    def i(s): v = struct.unpack_from("<i", s.d, s.p)[0]; s.p += 4; return v
    def u(s): v = struct.unpack_from("<I", s.d, s.p)[0]; s.p += 4; return v
    def n(s): v = struct.unpack_from("<f", s.d, s.p)[0]; s.p += 4; return v
    def str(s):
        n = s.u()
        if n == 0: return None
        v = s.d[s.p:s.p + n - 1].decode("latin-1"); s.p += n; return v

class Fn:
    pass

def load_fn(r):
    f = Fn()
    f.source = r.str(); f.line = r.i()
    f.nups, f.nparams, f.vararg, f.maxstack = r.b(), r.b(), r.b(), r.b()
    f.lines = [r.i() for _ in range(r.i())]
    f.locs = []
    for _ in range(r.i()):
        f.locs.append((r.str(), r.i(), r.i()))
    f.upvals = [r.str() for _ in range(r.i())]
    f.k = []
    for _ in range(r.i()):
        t = r.b()
        if t == 3: f.k.append(r.n())
        elif t == 4: f.k.append(r.str())
        elif t == 0: f.k.append(None)
        else: raise ValueError("const type %d" % t)
    f.fns = [load_fn(r) for _ in range(r.i())]
    f.code = [r.u() for _ in range(r.i())]
    return f

def load(data):
    i = data.find(b"\x1bLua")
    r = R(data, i + 4)
    ver, endian, si, ss, sin, op, a, b, c, sn = [r.b() for _ in range(10)]
    assert ver == 0x50 and sn == 4, (ver, sn)
    r.n()
    return load_fn(r)

def kstr(v):
    if isinstance(v, str): return '"%s"' % v.replace("\n", "\\n")
    if isinstance(v, float): return ("%g" % v)
    return "nil"

def fmt_key(v):
    if isinstance(v, str) and v.replace("_", "a").isalnum() and not v[0].isdigit():
        return "." + v
    return "[%s]" % kstr(v)

def locname(f, reg, pc):
    act = [n for (n, s, e) in f.locs if s <= pc < e]
    return act[reg] if reg < len(act) else None

def listing(f, name, out, depth=0):
    ind = "  " * depth
    params = [locname(f, i, 0) or ("p%d" % i) for i in range(f.nparams)]
    if f.vararg: params.append("...")
    out.append("%sfunction %s(%s)   -- line %d" % (ind, name, ", ".join(params), f.line))
    reg = {}
    def R_(x, pc):
        ln = locname(f, x, pc)
        if ln: return ln
        return reg.get(x, "r%d" % x)
    def RK(x, pc):
        return kstr(f.k[x - MAXSTACK]) if x >= MAXSTACK else R_(x, pc)
    sub_names = {}
    for pc, ins in enumerate(f.code):
        op = ins & 0x3F; C = (ins >> 6) & 0x1FF; B = (ins >> 15) & 0x1FF; A = (ins >> 24) & 0xFF
        Bx = (ins >> 6) & 0x3FFFF; sBx = Bx - 131071
        o = OPS[op]; ln = f.lines[pc] if pc < len(f.lines) else 0
        p = lambda s: out.append("%s  %4d  %s" % (ind, ln, s))
        def setreg(x, e):
            lname = locname(f, x, pc + 1)
            if lname and lname != e:
                p("local %s = %s" % (lname, e))
            reg[x] = e
        if o == "MOVE": setreg(A, R_(B, pc))
        elif o == "LOADK": setreg(A, kstr(f.k[Bx]))
        elif o == "LOADBOOL": setreg(A, "true" if B else "false")
        elif o == "LOADNIL":
            for x in range(A, B + 1): setreg(x, "nil")
        elif o == "GETUPVAL": setreg(A, f.upvals[B] if B < len(f.upvals) and f.upvals[B] else "up%d" % B)
        elif o == "GETGLOBAL": setreg(A, f.k[Bx])
        elif o == "GETTABLE": setreg(A, R_(B, pc) + (fmt_key(f.k[C - MAXSTACK]) if C >= MAXSTACK else "[%s]" % R_(C, pc)))
        elif o == "SETGLOBAL": p("%s = %s" % (f.k[Bx], R_(A, pc)))
        elif o == "SETUPVAL": p("upvalue %s = %s" % (f.upvals[B] if B < len(f.upvals) else B, R_(A, pc)))
        elif o == "SETTABLE":
            key = fmt_key(f.k[B - MAXSTACK]) if B >= MAXSTACK else "[%s]" % R_(B, pc)
            p("%s%s = %s" % (R_(A, pc), key, RK(C, pc)))
        elif o == "NEWTABLE": setreg(A, "{}")
        elif o == "SELF":
            obj = R_(B, pc); setreg(A + 1, obj)
            setreg(A, obj + ":" + (f.k[C - MAXSTACK] if C >= MAXSTACK else R_(C, pc)))
        elif o in ("ADD","SUB","MUL","DIV","POW"):
            sym = {"ADD":"+","SUB":"-","MUL":"*","DIV":"/","POW":"^"}[o]
            setreg(A, "(%s %s %s)" % (RK(B, pc), sym, RK(C, pc)))
        elif o == "UNM": setreg(A, "-" + R_(B, pc))
        elif o == "NOT": setreg(A, "not " + R_(B, pc))
        elif o == "CONCAT": setreg(A, " .. ".join(R_(x, pc) for x in range(B, C + 1)))
        elif o == "JMP": p("jump -> %d" % (pc + 1 + sBx))
        elif o in ("EQ","LT","LE"):
            sym = {"EQ":"==","LT":"<","LE":"<="}[o]
            p("if (%s %s %s) %s then skip next" % (RK(B, pc), sym, RK(C, pc), "~=" if A == 0 else "=="))
        elif o == "TEST": p("test %s (%s)" % (R_(B, pc), "true" if C else "false"))
        elif o in ("CALL","TAILCALL"):
            fnm = R_(A, pc)
            self_call = ":" in fnm
            nargs = (B - 1) if B else None
            args = [R_(A + 1 + i, pc) for i in range(nargs)] if nargs is not None else ["..."]
            if self_call and args: args = args[1:]
            e = "%s(%s)" % (fnm, ", ".join(args))
            if o == "TAILCALL": p("return " + e)
            elif C == 1: p(e)
            else:
                p("%s = %s" % (", ".join("r%d" % (A + i) for i in range(max(C - 1, 1))), e) if C != 2 else "-> " + e)
                setreg(A, "<" + e + ">")
                for i in range(1, max(C - 1, 1)): setreg(A + i, "<%s#%d>" % (e, i + 1))
        elif o == "RETURN":
            if B == 1: p("return")
            elif B == 0: p("return ...")
            else: p("return " + ", ".join(R_(A + i, pc) for i in range(B - 1)))
        elif o in ("FORLOOP","TFORPREP"): p("%s %s -> %d" % (o.lower(), R_(A, pc), pc + 1 + sBx))
        elif o == "TFORLOOP": p("for-in %s" % R_(A, pc))
        elif o in ("SETLIST","SETLISTO"): pass
        elif o == "CLOSE": pass
        elif o == "CLOSURE":
            setreg(A, "<fn%d>" % Bx)
            sub_names[Bx] = None
            # look ahead for where it is stored
            for ins2 in f.code[pc + 1:pc + 1 + 1 + f.fns[Bx].nups]:
                pass
            nxt = None
            for j in range(pc + 1, min(pc + 2 + f.fns[Bx].nups + 1, len(f.code))):
                i2 = f.code[j]; o2 = OPS[i2 & 0x3F]
                if o2 in ("MOVE", "GETUPVAL"): continue
                A2 = (i2 >> 24) & 0xFF; B2 = (i2 >> 15) & 0x1FF; C2 = (i2 >> 6) & 0x1FF; Bx2 = (i2 >> 6) & 0x3FFFF
                if o2 == "SETGLOBAL" and A2 == A: nxt = f.k[Bx2]
                elif o2 == "SETTABLE" and C2 == A:
                    key = f.k[B2 - MAXSTACK] if B2 >= MAXSTACK else "?"
                    nxt = R_(A2, j) + (("." + key) if isinstance(key, str) else "[%s]" % kstr(key))
                break
            ln_local = locname(f, A, pc + 1)
            sub_names[Bx] = nxt or (("local " + ln_local) if ln_local else "anonymous@%d" % f.fns[Bx].line)
            reg[A] = "<function %s>" % sub_names[Bx]
    out.append("%send" % ind)
    out.append("")
    for i, sf in enumerate(f.fns):
        listing(sf, sub_names.get(i) or "anonymous@%d" % sf.line, out, depth + 1)

if __name__ == "__main__":
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    for fn in sorted(os.listdir(src)):
        if not fn.endswith(".script"): continue
        top = load(open(os.path.join(src, fn), "rb").read())
        out = []
        listing(top, "<main chunk>", out)
        open(os.path.join(dst, fn[:-7] + ".txt"), "w").write("\n".join(out))
    print("ok")
