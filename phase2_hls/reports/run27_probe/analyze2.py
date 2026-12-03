# Bus probe analysis. Samples the m_axi gmem read channel at each ap_clk rising edge
# (values as they were just before the edge). Groups read requests (AR) into bursts of
# consecutive activity and reports, per group: cycles spent, requests, beats, bytes.
import sys, re
from collections import Counter

lines = open(sys.argv[1]).read().split("\n")
ids = {}
for l in lines:
    m = re.match(r"\$var (?:wire|reg) (\d+) (\S+) (\S+)", l)
    if m:
        ids[m.group(2)] = m.group(3)

state = {n: "0" for n in ids.values()}
prev = dict(state)
samples = []  # (cycle, arhs, arlen, araddr, rbeat, rvalid, rready, arvalid)
cyc = 0
clk_rise = False

def ival(s):
    return int(s, 2) if s and re.fullmatch(r"[01]+", s) else 0

def flush():
    global cyc
    s = prev
    cyc += 1
    arv, arr = s["m_axi_gmem_ARVALID"] == "1", s["m_axi_gmem_ARREADY"] == "1"
    rv, rr = s["m_axi_gmem_RVALID"] == "1", s["m_axi_gmem_RREADY"] == "1"
    if arv or rv:
        samples.append((cyc, arv and arr, ival(s["m_axi_gmem_ARLEN"]), ival(s["m_axi_gmem_ARADDR"]),
                        rv and rr, rv, rr, arv))

for l in lines:
    if not l:
        continue
    c = l[0]
    if c == "#":
        if clk_rise:
            flush()
        clk_rise = False
        prev = dict(state)
        continue
    if c == "b":
        v, i = l[1:].split()
        if i in ids:
            state[ids[i]] = v
        continue
    if c in "01xz" and l[1:] in ids:
        n = ids[l[1:]]
        if n == "ap_clk" and c == "1" and state["ap_clk"] != "1":
            clk_rise = True
        state[n] = c
if clk_rise:
    flush()

print("total clock cycles:", cyc)
ars = [s for s in samples if s[1]]
beats = [s for s in samples if s[4]]
print("read requests (AR):", len(ars), " data beats (R):", len(beats))
print("ARLEN+1 histogram:", Counter(a[2] + 1 for a in ars).most_common(8))

# Split into activity groups separated by >= 200 idle cycles on the read channel.
groups, g = [], [samples[0]]
for s in samples[1:]:
    if s[0] - g[-1][0] > 200:
        groups.append(g); g = [s]
    else:
        g.append(s)
groups.append(g)
print(f"\n{len(groups)} read-activity groups (gap > 200 cycles):")
print(f"{'#':>3} {'start':>8} {'end':>8} {'cycles':>7} {'AR':>6} {'beats':>7} {'cyc/beat':>8} {'RVALID&!RREADY':>15} {'first addr':>14}")
for k, g in enumerate(groups):
    a, b = g[0][0], g[-1][0]
    nar = sum(1 for s in g if s[1]); nb = sum(1 for s in g if s[4])
    stall = sum(1 for s in g if s[5] and not s[6])
    fa = next((hex(s[3]) for s in g if s[1]), "-")
    print(f"{k:>3} {a:>8} {b:>8} {b - a + 1:>7} {nar:>6} {nb:>7} {(b - a + 1) / max(nb, 1):>8.2f} {stall:>15} {fa:>14}")

# Request-to-first-data latency (AXI returns in order on one ID).
lat, q, bi = [], [], 0
for s in samples:
    if s[1]:
        q.append((s[0], s[2] + 1))
    if s[4] and q:
        if bi == 0:
            lat.append(s[0] - q[0][0])
        bi += 1
        if bi == q[0][1]:
            q.pop(0); bi = 0
if lat:
    lat.sort()
    print(f"\nAR -> first beat latency: min {lat[0]}, median {lat[len(lat)//2]}, max {lat[-1]} cycles over {len(lat)} requests")
