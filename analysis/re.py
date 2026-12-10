#!/usr/bin/env python3
"""Small static-analysis helpers for the EE renderer reverse engineering (objdump-based).

  re.py exports  <dll> [regex]           list exports (rva, demangled)
  re.py dis      <dll> <export|0xRVA>    disassemble one function
  re.py fields   <dll> <regex>           this-relative field accesses of matching exports
  re.py news     <dll>                   operator new(size) call sites with sizes and caller
"""
import bisect
import re
import subprocess
import sys
from functools import lru_cache

import pefile


@lru_cache(None)
def load(path):
    pe = pefile.PE(path, fast_load=False)
    base = pe.OPTIONAL_HEADER.ImageBase
    exps = []
    for e in getattr(pe, "DIRECTORY_ENTRY_EXPORT", None).symbols if hasattr(pe, "DIRECTORY_ENTRY_EXPORT") else []:
        if e.name:
            exps.append((e.address, e.name.decode()))
    imps = {}
    for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
        for i in d.imports:
            if i.name:
                imps[i.address] = i.name.decode()
    text = [s for s in pe.sections if s.Characteristics & 0x20000000]
    return pe, base, sorted(exps), imps, text


@lru_cache(None)
def undname(n):
    if not n.startswith("?"):
        return n
    out = subprocess.run(["llvm-undname", n], capture_output=True, text=True).stdout.split("\n")
    s = out[1] if len(out) > 1 and out[1] else n
    s = re.sub(r"__thiscall |class |struct |(public|protected|private): ", "", s)
    return s


def func_starts(path):
    pe, base, exps, imps, text = load(path)
    return sorted({a for a, _ in exps})


def disasm(path, rva, maxlen=0x600):
    pe, base, exps, imps, text = load(path)
    starts = func_starts(path)
    i = bisect.bisect_right(starts, rva)
    end = min(starts[i] if i < len(starts) else rva + maxlen, rva + maxlen)
    out = subprocess.run(["objdump", "-d", "-M", "intel", "--no-show-raw-insn",
                          f"--start-address={base + rva:#x}", f"--stop-address={base + end:#x}", path],
                         capture_output=True, text=True).stdout
    lines = []
    for l in out.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\s+(.*)$", l)
        if not m:
            continue
        ins = m.group(2).strip()
        # annotate IAT calls/jumps
        m2 = re.search(r"DWORD PTR ds:0x([0-9a-f]+)", ins)
        if m2:
            a = int(m2.group(1), 16)
            if a in imps:
                ins += f"   ; {undname(imps[a])}"
        a = int(m.group(1), 16) - base
        lines.append((a, ins))
        if ins.startswith("ret"):
            # stop at a ret unless some earlier branch targets code after it
            tgts = [int(t, 16) - base for _, x in lines if x.startswith("j")
                    for t in re.findall(r"^j\w+\s+0x([0-9a-f]+)$", x)]
            if not any(t > a for t in tgts):
                break
    return lines


REGS = ["eax", "ebx", "ecx", "edx", "esi", "edi", "ebp"]


def this_fields(lines):
    """Return {offset: set('r'|'w'|'lea' with size)} for accesses via registers aliasing ecx (this)."""
    alias = {"ecx"}
    acc = {}
    for rva, ins in lines:
        m = re.match(r"(\w+)\s+(.*)$", ins)
        if not m:
            continue
        op, args = m.group(1), m.group(2).split(";")[0].strip()
        parts = [p.strip() for p in re.split(r",(?![^\[]*\])", args)]
        for idx, p in enumerate(parts):
            mm = re.search(r"(BYTE|WORD|DWORD|QWORD|TBYTE)?\s*(?:PTR\s*)?\[(\w+)(?:\+(0x[0-9a-f]+|\d+))?\]", p)
            if mm and mm.group(2) in alias:
                off = int(mm.group(3), 0) if mm.group(3) else 0
                kind = "lea" if op == "lea" else ("w" if idx == 0 and op in ("mov", "and", "or", "add", "sub", "inc", "dec", "xor", "movs", "fstp", "fst", "fistp") else "r")
                size = {"BYTE": 1, "WORD": 2, "DWORD": 4, "QWORD": 8, "TBYTE": 10}.get(mm.group(1) or "", 4)
                acc.setdefault(off, set()).add(f"{kind}{size}")
        # alias tracking
        if op == "mov" and len(parts) == 2 and parts[0] in REGS:
            if parts[1] in alias:
                alias.add(parts[0])
            else:
                alias.discard(parts[0])
        elif op in ("call",):
            alias &= {"ebx", "esi", "edi", "ebp"}  # callee-saved survive
        elif len(parts) >= 1 and parts[0] in REGS and op not in ("cmp", "test", "push"):
            alias.discard(parts[0])
    return acc


def main():
    cmd, path = sys.argv[1], sys.argv[2]
    pe, base, exps, imps, text = load(path)
    byname = {n: a for a, n in exps}
    if cmd == "exports":
        rx = re.compile(sys.argv[3]) if len(sys.argv) > 3 else None
        for a, n in exps:
            d = undname(n)
            if not rx or rx.search(d) or rx.search(n):
                print(f"{a:08x}  {d}")
    elif cmd == "dis":
        t = sys.argv[3]
        rva = int(t, 16) if t.startswith("0x") else byname[t]
        for a, ins in disasm(path, rva):
            print(f"  {a:08x}  {ins}")
    elif cmd == "fields":
        rx = re.compile(sys.argv[3])
        for a, n in exps:
            d = undname(n)
            if not rx.search(d):
                continue
            f = this_fields(disasm(path, a))
            if f:
                s = "  ".join(f"+{o:#x}:{'/'.join(sorted(k))}" for o, k in sorted(f.items()))
                print(f"{d[:110]}\n      {s}")
    elif cmd == "news":
        newnames = {a for a, n in imps.items() if n in ("??2@YAPAXI@Z",)}
        starts = func_starts(path)
        names = {}
        for a, n in exps:
            names.setdefault(a, undname(n))
        out = subprocess.run(["objdump", "-d", "-M", "intel", "--no-show-raw-insn", path],
                             capture_output=True, text=True).stdout.splitlines()
        # MSVC calls imports through "jmp [IAT]" thunks: collect those too
        thunks = set()
        for l in out:
            m = re.match(r"\s*([0-9a-f]+):\s+jmp\s+DWORD PTR ds:0x([0-9a-f]+)", l)
            if m and int(m.group(2), 16) in newnames:
                thunks.add(int(m.group(1), 16))
        prev = []
        for l in out:
            m = re.match(r"\s*([0-9a-f]+):\s+(.*)$", l)
            if not m:
                continue
            ins = m.group(2).strip()
            prev = (prev + [ins])[-4:]
            m2 = re.search(r"call\s+DWORD PTR ds:0x([0-9a-f]+)", ins)
            m3 = re.match(r"call\s+0x([0-9a-f]+)", ins)
            if (m2 and int(m2.group(1), 16) in newnames) or (m3 and int(m3.group(1), 16) in thunks):
                rva = int(m.group(1), 16) - base
                sz = next((re.search(r"push\s+(0x[0-9a-f]+)", p).group(1) for p in reversed(prev[:-1])
                           if re.search(r"push\s+0x[0-9a-f]+$", p)), "?")
                i = bisect.bisect_right(starts, rva) - 1
                fn = names.get(starts[i], "?") if i >= 0 else "?"
                print(f"{rva:08x}  new({sz})  in {fn[:100]}")


if __name__ == "__main__":
    main()
