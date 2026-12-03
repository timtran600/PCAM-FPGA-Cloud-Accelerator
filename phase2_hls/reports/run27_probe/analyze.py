# Per-FIFO full/empty time from the probe VCD. Window: from the first time s_x1 holds data
# (load starts emitting tile 0) to the last change in the file. Also per-window for the
# steady state: from s_c5's 2nd "becomes non-empty after a long gap" (tile 1 output) to the end.
import sys, re
PERIOD = 3340  # ps per cycle, as calibrated from $finish times
lines = open(sys.argv[1]).read().split("\n")
ids, scope, ts_unit = {}, [], 1
for l in lines:
    if l.startswith("$timescale"): pass
    m = re.match(r"\$scope module (\S+)", l)
    if m: scope.append(m.group(1)); continue
    if l.startswith("$upscope"): scope.pop(); continue
    m = re.match(r"\$var wire 1 (\S+) (\S+)", l)
    if m: ids[m.group(1)] = scope[-1] + "." + m.group(2)
ts = [l for l in lines if "timescale" in l or re.match(r"^\s*\d+\s*[pnu]s", l)]
# timescale line is on the line after $timescale
for i, l in enumerate(lines):
    if l.startswith("$timescale"):
        t = (l + " " + lines[i + 1]).replace("$timescale", "").replace("$end", "").strip()
        n, u = re.match(r"(\d+)\s*(\w+)", t).groups(); ts_unit = int(n) * {"ps": 1, "ns": 1000, "us": 10**6, "fs": 0.001}[u]; break
ev, t = [], 0
for l in lines:
    if l.startswith("#"): t = int(l[1:]) * ts_unit
    elif len(l) >= 2 and l[0] in "01xz" and l[1:] in ids: ev.append((t, ids[l[1:]], l[0]))
end = ev[-1][0]
def series(name): return [(t, v) for t, n, v in ev if n == name]
start = next(t for t, v in series("s_x1_U.if_empty_n") if v == "1")
# tile boundaries from s_c5 (conv5 -> head): rises of if_empty_n after >= 2000 cycles empty
c5 = series("s_c5_U.if_empty_n"); rises, last_fall = [], None
for t, v in c5:
    if v == "0": last_fall = t
    elif v == "1" and (last_fall is None or t - last_fall > 2000 * PERIOD): rises.append(t)
print("window start (load emits tile 0): cycle", start // PERIOD, " end:", end // PERIOD)
print("conv5 output bursts start at cycles:", [r // PERIOD for r in rises], " gaps:", [(b - a) // PERIOD for a, b in zip(rises, rises[1:])])
def low_time(name, a, b):
    s, cur, tot = series(name), "1", 0
    prev_t = a
    for t, v in s:
        if t <= a: cur = v; continue
        if t > b: break
        if cur == "0": tot += t - prev_t
        prev_t, cur = t, v
    if cur == "0": tot += b - prev_t
    return tot
windows = [("all", start, end)]
if len(rises) >= 3: windows.append(("steady (conv5 tile 1 -> last)", rises[1], rises[-1]))
fifos = ["s_x1", "s_c1", "s_x2", "s_c2", "s_x3", "s_c3", "s_x4", "s_c4", "s_x5", "s_c5"]
for wn, a, b in windows:
    cyc = (b - a) / PERIOD
    print(f"\n== window {wn}: {cyc:,.0f} cycles")
    print(f"{'FIFO':6} {'full % (producer blocked)':>27} {'empty % (consumer starved)':>28}")
    for f in fifos:
        fu = low_time(f + "_U.if_full_n", a, b) / (b - a) * 100
        em = low_time(f + "_U.if_empty_n", a, b) / (b - a) * 100
        print(f"{f:6} {fu:27.1f} {em:28.1f}")
