#!/usr/bin/env python3
"""Check every vtable slot function in the built DLL pops the bytes slots.tsv says (ret N)."""
import re, subprocess, sys
asm = subprocess.run(["i686-w64-mingw32-objdump", "-d", "-M", "intel", "--no-show-raw-insn", sys.argv[1]],
                     capture_output=True, text=True).stdout
funcs, cur = {}, None
for line in asm.splitlines():
    m = re.match(r'^[0-9a-f]+ <(_?[\w@]+)>:', line)
    if m: cur = m.group(1).lstrip('_').split('@')[0]; funcs[cur] = set(); continue
    if cur:
        m = re.search(r'\tret\s*(0x[0-9a-f]+)?\s*$', line)
        if m: funcs[cur].add(int(m.group(1), 16) if m.group(1) else 0)
        elif re.search(r'\tjmp\s+[0-9a-f]+ <', line): funcs[cur].add('tail:' + line.split('<')[1].rstrip('>'))
cls = {"DX7TnLRasterizer": "ras", "DX7Screen": "scr", "DX7Surface": "srf", "DX7StandardVertexArray": "sva",
       "DX7StdColorVertexArray": "cva", "DX7PolygonArray": "pa", "DX7Movie": "mov"}
bad = n = 0
for l in open('slots.tsv'):
    c, i, r, sig = l.rstrip('\n').split('\t')
    if r.startswith('import'): continue
    for name in (f"{cls[c]}_s{i}", f"def_{cls[c]}_{i}"):
        if name in funcs:
            n += 1
            got = {g for g in funcs[name] if not (isinstance(g, str) and '+' in g)}
            if got != {int(r)}:
                bad += 1; print("CHECK", name, "want", r, "got", got, sig[:70])
print(n, "checked,", bad, "to look at")

# stand-in COM methods: stdcall, pop 4 * (args + 1)
from comtables import COM
cbad = cn = 0
for pre, iname, meths, cid in COM:
    for i, (mname, nargs) in enumerate(meths):
        for name in (f"{pre}_m{i}", f"cdef_{pre}_{i}"):
            if name in funcs:
                cn += 1
                got = {g for g in funcs[name] if not isinstance(g, str)}
                if got != {4 * (nargs + 1)}:
                    cbad += 1; print("COM CHECK", name, iname, mname, "want", 4 * (nargs + 1), "got", funcs[name])
print(cn, "COM methods checked,", cbad, "mismatches")
