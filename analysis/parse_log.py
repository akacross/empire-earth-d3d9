#!/usr/bin/env python3
"""Aggregate DX7HRTnLLogger rasterizer_log.txt: phases, per-method totals, never-called slots."""
import re, sys, collections, statistics
log = open(sys.argv[1], encoding="utf-8", errors="replace").read().splitlines()
hdr = re.compile(r"\[\s*(\d+) ms\] ---- last \d+ s: (\d+) frames")
row = re.compile(r"^\s+(\d+)\s+[\d.]+/frame\s+(\w+)\s+(\d+)\s+(.*)$")
first = re.compile(r"\[\s*(\d+) ms\] first call\s+(\w+)\s+slot\s+(\d+)\s+this=(\w+)\s+(.*)$")
windows, firsts, cur = [], [], None
for l in log:
    m = hdr.search(l)
    if m:
        cur = {"t": int(m[1]), "frames": int(m[2]), "calls": {}}
        windows.append(cur); continue
    m = row.match(l)
    if m and cur is not None:
        cur["calls"][(m[2], int(m[3]), m[4])] = int(m[1]); continue
    m = first.search(l)
    if m:
        firsts.append((int(m[1]), m[2], int(m[3]), m[4], m[5]))
TERRAIN = "Draw(GETerrainMesh &"
def ingame(w): return any(TERRAIN in k[2] for k in w["calls"])
game = [w for w in windows if ingame(w)]
menu = [w for w in windows if not ingame(w)]
print(f"windows: {len(windows)} ({len(windows)*5} s)  in-match: {len(game)} ({len(game)*5} s)  menu/other: {len(menu)}")
if game:
    print(f"in-match span: {game[0]['t']/1000:.0f}s .. {game[-1]['t']/1000:.0f}s")
    fps = [w["frames"]/5 for w in game]
    print(f"in-match fps: mean {statistics.mean(fps):.1f}  min {min(fps):.1f}  max {max(fps):.1f}")
def agg(ws, title, n=60):
    tot, fr = collections.Counter(), sum(w["frames"] for w in ws)
    peak = collections.Counter()
    for w in ws:
        for k, v in w["calls"].items():
            tot[k] += v
            if w["frames"]: peak[k] = max(peak[k], v / w["frames"])
    print(f"\n==== {title}: {fr} frames ====")
    print(f"{'total':>11} {'avg/fr':>8} {'peak/fr':>8}  method")
    for k, v in tot.most_common(n):
        print(f"{v:11d} {v/fr:8.1f} {peak[k]:8.1f}  {k[0]}[{k[1]}] {k[2][:110]}")
    return tot
gt = agg(game, "IN MATCH") if game else collections.Counter()
mt = agg(menu, "MENU / LOADING", 25)
called = {(c, s) for _, c, s, _, _ in firsts}
names = {}
for line in open(sys.argv[2]):
    m = re.match(r"=== (\w+)", line)
    if m: cls = m[1]; continue
    m = re.match(r"\s*(\d+) \+\w+\s+(.*)$", line)
    if m: names[(cls, int(m[1]))] = m[2].strip()
never = [k for k in names if k not in called]
print(f"\n==== slots called at least once: {len(called)}/{len(names)}; never called: {len(never)} ====")
for k in never: print(f"  {k[0]}[{k[1]}] {names[k][:120]}")
print("\n==== first calls after match start ====")
t0 = game[0]["t"] - 5000 if game else 0
for t, c, s, th, nm in firsts:
    if t >= t0: print(f"  {t/1000:7.1f}s {c}[{s}] {nm[:110]}")
