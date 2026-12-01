# Run 13 — DATAFLOW / streamed line buffers: running notes

Branch `dataflow13`, forked from `projectupdate2` at 2a96804 (run 12
logged, `.xo` exported, full-split bit-exact). Run 12 on `projectupdate2`
is the fallback; nothing on this branch is merged back without the
user's say. (The instruction said "run 12 on `main`"; `main` holds only
the two Phase 1 commits, so the run 12 branch is `projectupdate2`.)

This file is the running record: what was tried, what broke, why. Dead
ends stay in, with the step and commit they belong to.

## 0. Stream element format (settled before any code)

### Element = one pixel, all channels, packed

A stream carries one element per transfer. Every convolution consumes
all input channels of a pixel (its window spans 3x3xCIN), so the element
is the whole channel vector of one pixel, packed little-end-first:

    element = ap_uint<C*8>;  channel c occupies bits [8c+7 : 8c]

`ap_uint<C*8>` rather than a struct of `ap_uint<8>[C]`: the bit layout
is explicit and identical in csim and RTL, and HLS needs no
`aggregate`/`disaggregate` pragma for it. Pixels are sent in raster
order (y outer, x inner) within a tile; tiles back to back.

| Stream | Producer -> consumer | C | Width (bits) | Elements / tile |
|---|---|---:|---:|---:|
| `s_in`  | load -> conv1  |   3 |    24 | 9,216 |
| `s_c1`  | conv1 -> pool1 |  16 |   128 | 9,216 |
| `s_p1`  | pool1 -> conv2 |  16 |   128 | 2,304 |
| `s_c2`  | conv2 -> pool2 |  32 |   256 | 2,304 |
| `s_p2`  | pool2 -> conv3 |  32 |   256 |   576 |
| `s_c3`  | conv3 -> pool3 |  64 |   512 |   576 |
| `s_p3`  | pool3 -> conv4 |  64 |   512 |   144 |
| `s_c4`  | conv4 -> pool4 |  64 |   512 |   144 |
| `s_p4`  | pool4 -> conv5 |  64 |   512 |    36 |
| `s_c5`  | conv5 -> head  | 128 | 1,024 |    36 |
| total   |                |     | 3,864 |       |

(The 1,024-bit stream is conv5's *output*; conv5's input is 512 bits.)

### Is that affordable? Yes, by a wide margin.

Device (xcu280): LUT 1,303,680, FF 2,607,360, BRAM_18K 4,032, URAM 960,
DSP 9,024. Run 12 (csynth): LUT 250,070 (19%), FF 340,897 (13%),
BRAM_18K 497 (12%), DSP 723 (8%).

FIFO cost, three cases (INFERENCE from the primitive sizes, to be
replaced by the csynth numbers):

- **Default depth 2.** HLS maps shallow FIFOs to shift registers
  (SRL/LUTRAM, about 1 LUT per bit for depth <= 32) or registers
  (2 FF per bit). All ten: about 3.9k LUT or 7.7k FF. That is 1.5% of
  run 12's LUT, 0.3% of the device.
- **Depth up to 32:** still SRL, about the same 3.9k LUT.
- **Deep FIFOs in BRAM** (depth 33-512, 512x36 per BRAM_18K): ceil(width
  / 36) per FIFO = 1 + 4 + 4 + 8 + 8 + 15 + 15 + 15 + 15 + 29 = **114
  BRAM_18K** if every one of the ten went to BRAM. Run 12 + 114 = 611 of
  4,032 (15%).

No FIFO here needs more than one tile of elements, and the largest
one-tile FIFO (`s_c1`, 9,216 x 128 bit = 1.18 Mbit) is 64 BRAM_18K. So
even a whole-tile FIFO between every pair of stages would cost under
~200 BRAM_18K.

Line buffers (3 rows x (W+2) x C bytes): conv1 882 B, conv2 2,400 B,
conv3 2,496 B, conv4 2,688 B, conv5 1,536 B: about 10 KB in total,
against the roughly 379 KB of padded and unpadded feature maps that
run 12 holds (`x0p`, `a1`..`a5`, `p1p`..`p4p`). They replace those
arrays, so on-chip feature-map storage goes **down**.

**Verdict: the stream widths and FIFOs fit, and they are not the
resource risk.** The risk is elsewhere:

1. **Compute for rebalancing.** Under dataflow, the tile interval is the
   slowest stage. Run 12's per-stage cycles (csynth.rpt) are: load
   27,725; conv1 43,617; pool1 36,875; conv2 27,665; pool2 18,442; conv3
   72,321; pool3 9,225; **conv4 204,545**; pool4 2,312; conv5 103,425;
   GAP+FC+store ~412. With run 12's factors unchanged, the best a perfect
   overlap can give is about 204,545 cycles, 2.67x run 12. To balance
   every conv at conv1's 43.6k cycles needs about 91 / 243 / 243 / 122 /
   61 MAC/cycle for conv1..conv5 (MACs per tile / 43.6k): roughly 760 MAC
   per cycle sustained across the network, against run 12's DSP 723.
   That is where resources go, and it is step 6.
2. **The m_axi port.** `tiles` (read by the load process) and `scores`
   (written by the head process) share bundle `gmem`. Two dataflow
   processes on one m_axi bundle may be rejected or serialized by HLS.
   If it must be split into two bundles, `kernel.xml` changes (two
   masters), so `link.cfg` and the handoff README change too. The host
   is unaffected: it allocates by `kernel.group_id(arg)`.

### Loop order forced by streaming

Today's conv loops `CONV_OC` outermost: each output-channel group
re-reads the whole input map. A stream delivers each pixel once, so the
loop becomes pixel-major: for each output pixel, every output channel.
The weights stay fully on chip, unchanged. This changes nothing
numerically. `acc_t` is `ap_int<32>`, so the sum wraps modulo 2^32 and
any summation order gives the same bits. In practice there is no wrap
anyway (|acc| < 2^26). The per-channel requantization (`requantize`,
round-half-up, clamp [0,255]) is called unchanged, on the same int32.

### Line-buffer conv (the template for all five)

For output (oy, ox) the window needs input rows oy-1..oy+1 and columns
ox-1..ox+1. The input arrives in raster order, so output (oy, ox) is
complete when input (oy+1, ox+1) arrives: the window lags the input by
one row **and one column**. The loop is therefore (H+1) x (W+1):

    for yy in 0..H:          // H+1 iterations
      for xx in 0..W:        // W+1 iterations
        if (yy < H && xx < W) pix = in.read(); lb[yy % 3][xx] = pix
        shift the 3x3 window left by one column; the new right column is
          top    = (yy >= 2 && xx < W) ? lb[(yy-2) % 3][xx] : 0
          mid    = (yy >= 1 && xx < W) ? lb[(yy-1) % 3][xx] : 0
          bottom = (yy <  H && xx < W) ? pix               : 0
        (the window is reset to zero at xx == 0, so column -1 is zero)
        if (yy >= 1 && xx >= 1) emit output (yy-1, xx-1)

- The first row (yy = 0) and the first column (xx = 0) emit nothing.
- The last row (yy = H) and the last column (xx = W) read nothing.
- A tap outside the image contributes a literal integer 0 to the
  accumulator, exactly as the run 01 padded buffer did. This is valid
  only because the activation zero-point is 0 (`static_assert(ACT_MIN ==
  0)` is kept).
- Row yy writes slot yy%3, which held row yy-3. No window at this yy
  needs row yy-3, and the reads come from slots (yy-1)%3 and (yy-2)%3,
  so the write and the reads never touch the same slot.

### Pool

Stream to stream. Even rows store `max(a, b)` per pair in a W/2-entry
row buffer. Odd rows emit `max(rowbuf, max(d, e))`. This is per channel
(bytewise over the packed word) and order-independent, so it is
bit-identical to `maxpool2x2`.

### Verification method per step

- **Step gate:** 1,024 tiles, bit-exact, in the native build of the
  same source and testbench (`build_native.bat`; MinGW g++ 8.3.0, the
  compiler csim uses), run as 8 shards x 128 tiles via
  `run_full_split.ps1 -Total 1024`. Faster than the ~16 min vitis-run
  csim, with the same C++ and the same `hls_stream.h`.
- **Before any synthesis:** the standing 1,024-tile `vitis-run` csim.
- **On a failure:** first divergent tile from the testbench, then the
  first divergent layer, from `artifacts/layer_dumps/` (tiles 0-7) or,
  for a tile past 7, from golden.py's own stage functions run in a
  scratch script. Nothing is written under `artifacts/`.

## Step log

(One entry per conversion step: what changed, gate result, commit, and
what broke.)

### Step 0 — gate tooling and baseline (no source change)

- `scripts/build_native_csim.bat`: native build with csim's own compiler,
  MSYS2 g++ 6.2.0 (`-O2 -std=c++14 -DNDEBUG`). **Found while setting
  this up:** `hls_stream.h` does not compile with the MinGW g++ 8.3.0
  that `build_native.bat` uses (win32 threads, no `std::mutex` /
  `std::this_thread`; `-DHLS_STREAM_THREAD_UNSAFE` removes the mutex but
  not the `this_thread` use). That led to the finding that 8.3.0 was
  never the csim compiler. The earlier claim to the contrary is corrected
  in DSE_LOG (run 12 notes, 2a96804).
- `run_full_split.ps1 -Exe` picks the executable.
- Baseline gate, run 12 source unchanged (`C4FD4BD3…`), g++ 6.2.0:
  **PASS 1,024/1,024**, 32 shards x 32 tiles, 80 s wall.
- Scratch pre-checks (not gates; scratch files, nothing committed):
  the line-buffer conv1 matched `layer_dumps/conv1.bin` on tiles 0-7 on
  the first attempt. A fully streamed network (all ten stages, called in
  sequence) matched every dumped layer on tiles 0-7 and 64/64 scores.
  The step-by-step conversion below still gates each stage on 1,024 tiles.

### Step 1 — conv1 streamed (line buffer), adapters on both sides

- `conv3x3_stream<3,16,96,96,32,4>` replaces conv1's array call, fed by
  `padded_to_stream` (interior of `x0p`) and drained by `stream_to_array`
  into `a1`. conv2-5, the pools, GAP and FC are unchanged. Called with
  `n_tiles = 1` inside `TILE_LOOP` for now.
- `#include <hls_stream.h>` added to `pcam_infer.cpp`.
- Gate: **PASS 1,024/1,024** (src `815E1DF5…`, g++ 6.2.0, 80 s).
- Nothing broke. The (H+1) x (W+1) loop with the window reset at xx = 0
  was right the first time, both in scratch and here.

### Step 2 — conv2 streamed (line buffer), adapters both sides

- `conv3x3_stream` replaces conv2's array call; same template arguments
  (IC_UNROLL / OC_UNROLL) as run 12's call site. Input via
  `padded_to_stream` from its padded buffer, output via `stream_to_array`.
- Gate: **PASS 1,024/1,024** (src `6C4B6E30…`, g++ 6.2.0).

### Step 3 — conv3 streamed (line buffer), adapters both sides

- `conv3x3_stream` replaces conv3's array call; same template arguments
  (IC_UNROLL / OC_UNROLL) as run 12's call site. Input via
  `padded_to_stream` from its padded buffer, output via `stream_to_array`.
- Gate: **PASS 1,024/1,024** (src `0351A31E…`, g++ 6.2.0).

### Step 4 — conv4 streamed (line buffer), adapters both sides

- `conv3x3_stream` replaces conv4's array call; same template arguments
  (IC_UNROLL / OC_UNROLL) as run 12's call site. Input via
  `padded_to_stream` from its padded buffer, output via `stream_to_array`.
- Gate: **PASS 1,024/1,024** (src `1A31A130…`, g++ 6.2.0).

### Step 5 — conv5 streamed (line buffer), adapters both sides

- `conv3x3_stream` replaces conv5's array call; same template arguments
  (IC_UNROLL / OC_UNROLL) as run 12's call site. Input via
  `padded_to_stream` from its padded buffer, output via `stream_to_array`.
- Gate: **PASS 1,024/1,024** (src `CD5C019F…`, g++ 6.2.0).

### Step 6a — streams flattened to one scope (no behaviour change)

- The five per-conv `{ }` blocks become one list of stream declarations
  plus calls, generated from the set of converted pools (none yet), so
  each pool step changes only its own lines. Gate: **PASS 1,024/1,024**
  (src `8BECD497…`).

### Step step6b — pool1 streamed (conv1 -> pool1 -> conv2 direct)

- `stream_to_array` into `a1`, `maxpool2x2` into `p1p` and
  `padded_to_stream` from `p1p` are replaced by one
  `maxpool2x2_stream` from `s_c1` to `s_x2`.
- `maxpool2x2_stream` + `bytewise_max` added: even rows keep max(a,b)
  per output column in a W/2 row buffer; odd rows emit
  max(rowbuf, max(d,e)), the same comparisons as `maxpool2x2`.
- Gate: **PASS 1,024/1,024** (src `A5E8F113…`, g++ 6.2.0).

### Step 6c — pool2 streamed (conv2 -> pool2 -> conv3 direct)

- `stream_to_array` into `a2`, `maxpool2x2` into `p2p` and
  `padded_to_stream` from `p2p` are replaced by one
  `maxpool2x2_stream` from `s_c2` to `s_x3`.
- Gate: **PASS 1,024/1,024** (src `4CA895BC…`, g++ 6.2.0).

### Step 6d — pool3 streamed (conv3 -> pool3 -> conv4 direct)

- `stream_to_array` into `a3`, `maxpool2x2` into `p3p` and
  `padded_to_stream` from `p3p` are replaced by one
  `maxpool2x2_stream` from `s_c3` to `s_x4`.
- Gate: **PASS 1,024/1,024** (src `85CE7405…`, g++ 6.2.0).

### Step 6e — pool4 streamed (conv4 -> pool4 -> conv5 direct)

- `stream_to_array` into `a4`, `maxpool2x2` into `p4p` and
  `padded_to_stream` from `p4p` are replaced by one
  `maxpool2x2_stream` from `s_c4` to `s_x5`.
- Gate: **PASS 1,024/1,024** (src `10F5A7E5…`, g++ 6.2.0).

### Step 7a — tile load and head as stream stages; arrays gone

- `load_tile_stream`: reads the 27,648 CHW bytes of a tile in address
  order into a local `[3][9216]` buffer, then emits 9,216 HWC pixels
  (24-bit). The memory layout stays CHW (hard rule); the transpose is
  internal.
- `head_stream`: per tile, sums the 36 conv5 pixels per channel from
  `gpb` (bias), requantizes (GAP m0 includes the 1/36), runs the FC and
  writes both raw logits. Same operations as `global_sum_requant` +
  `dense` + `STORE_SCORES`.
- `x0p`, `a1..a5`, `p1p..p4p`, `g`, `logits` and `ZERO_BORDERS` removed.
  The zero padding is now only the conditional zero taps in
  `conv3x3_stream`. So the zero-border `.dat` init hazard of runs 01-12
  no longer exists in this design.
- Gate: **PASS 1,024/1,024** (src `0032DC1C…`).

### Step 7a2 — source cleaned; in-source pragmas for the stream functions

- Dead array code removed: `conv3x3_requant`, `maxpool2x2`,
  `zero_border`, `global_sum_requant`, `dense` and the adapters. All of
  it is in git history (2a96804 and earlier). The file header is
  rewritten for the streamed design, and correctness rule 3 now
  describes the conditional zero taps.
- Pragmas (no effect on csim): `IC_UNROLL` / `OC_UNROLL` unrolls and the
  `acc` partition as in run 12, plus `lb` complete dim 1 (three row
  banks), `win` complete, `bytewise_max` unrolled, `load` buffer
  complete dim 1, `head` accumulators complete.
- Gate: **PASS 1,024/1,024** (src `B48A3453…`).

### Step 7b — DATAFLOW region

- `run_tiles()`: ten processes (load, conv1, pool1, ..., conv5, head)
  connected by ten `hls::stream`s, each process running its own loop
  over all `n_tiles`, under `#pragma HLS DATAFLOW`. `pcam_infer` loads
  the weights, then calls `run_tiles`. `TILE_LOOP` no longer exists:
  tiles overlap across stages.
- Gate: **PASS 1,024/1,024** (src `18DEB516…`).
- **What this gate does not prove:** in C simulation the processes run
  one after another and the streams are unbounded (the largest stream
  held 9,216 x 32 elements in a 32-tile shard). Deadlock and stalls from
  finite FIFO depths only show in RTL co-simulation. The chain is linear
  (no fork or join), so with any depth >= 1 it cannot deadlock in
  principle, only stall. Cosim has to confirm that.

## Run 13 (`pcam_13_dataflow`) — prediction, committed before csim and csynth

**What is synthesized:** the step 7b source (fa6ddc4). Component cloned
from run 12. The cfg carries run 12's four conv directives, renamed to
the new labels (`conv3x3_stream/SC_KH`, `SC_KW` unroll, `SC_IC` pipeline
II=1, `SC_COL` loop_flatten off). The ten `array_partition` lines on
`x0p`/`a1`/`p1p`/`a2` are dropped because those arrays no longer exist.
Unroll factors are run 12's (IC 32/32/32/16/16, OC 4/4/1/1/1); no
rebalancing yet.

**Expected per-stage cycles per tile** (HLS estimates; INFERENCE from
run 12's measured pipelines):

| Stage | Prediction | Reasoning |
|---|---:|---|
| load | ~37k (37-40k) | 27,648 one-byte reads + 9,216 emits, sequential in the process |
| conv1 | ~186k (150-230k) | `SC_IC` fully unrolled, so the auto-pipeline lands on `SC_OC` (4 iterations) and **restarts for every pixel**: ~20 cycles/pixel x 9,216. Worse than run 12's 43,617, where the pipeline ran along a row. |
| pool1 | ~9.2k | one input pixel per cycle |
| conv2 | ~58k (45-75k) | `SC_OC` 8 iterations + ~15 depth per pixel x 2,304 |
| pool2 | ~2.3k | |
| conv3 | ~46k (40-55k) | `SC_OC` 64 iterations + ~16 per pixel x 576 |
| pool3 | ~0.6k | |
| conv4 | **~203k (150-210k)** | `SC_IC` (4 chunks) pipelined per (pixel, oc), ~22 cycles x 64 x 144: the same loop shape as run 12's 204,545 |
| pool4 | ~0.15k | |
| conv5 | ~101k (75-105k) | same shape as run 12's 103,425 |
| head | <1k | |

- **Dataflow interval** = slowest stage ≈ conv4, **~203k cycles/tile
  (150-210k)**, i.e. **~2.7x run 12** (2.6-3.6x). The sum of the stages
  (~640k) will be about the single-tile latency, not the interval.
- **What would show the overlap failed:** a reported interval near the
  sum of the stages (> 500k), or DATAFLOW not applied (the processes
  inlined, or HLS 200-xxx "cannot apply dataflow").
- **Resources:** BRAM_18K **down** (the feature-map arrays are gone;
  weights remain): 200-450 vs 497. LUT 180-300k (the same MAC copies, plus
  FIFOs ~4k and window muxes). DSP 650-800 (the same copies). FF within
  ±20% of 340,897.
- **Known risk:** `tiles` (load process) and `scores` (head process)
  share the `gmem` m_axi bundle, from two dataflow processes. If HLS
  rejects it, that is the first failure to report, not to work around.

**Invalid-run / stop conditions:** csim not 1,024/1,024; synthesis over
the 60-min cap; DATAFLOW not applied; any m_axi or dataflow error. A
stall is a result and gets logged as one.

**Next steps after run 13** (planned, each its own run):
- **Run 14:** restructure the conv compute loop so one pipelined loop
  covers (pixel, oc-group, ic-chunk). This removes the per-pixel and
  per-(pixel, oc) pipeline restart that dominates conv1 and conv4. Same
  MAC copies; predicted stages
  ~(H+1)(W+1) x COUT/OCU x CIN/ICU = 37.6k / 19.2k / 40k / 43.3k / 25k.
- **Then:** cosim with FIFO depths, and rebalancing.

## Run 13 (`pcam_13_dataflow`) — result: did not converge (killed at 60 min)

- **csim:** PASS 1,024/1,024 (`reports/run13_dataflow_csim.log`).
- **csynth:** started 18:14:45. The front end finished in 106 s; the
  tool then sat in "Starting code transformations ..." (log line 378)
  until the 60-min watchdog killed it at 19:14:50. There is no csynth
  report, no per-stage cycle breakdown, and no resource or timing
  figure. Whether DATAFLOW and the shared `gmem` bundle are accepted is
  **untested**, because the tool never reached that check.
- **Cause (from the log and `reports/run13_dataflow_csynth_design_size.rpt`):**
  - Instructions jumped from 25,587 to **377,334** at "Performance (2)
    parallelization" (422,568 at step 3).
  - In conv1-3, CIN <= IC_UNROLL (3/16/32 vs 32), so `SC_IC` is fully
    unrolled and the `SC_IC` pipeline directive is dropped (HLS 214-189,
    log lines 190/208/226).
  - The `vitis` auto-pipeline then went to **`SC_COL`** (HLS 214-376,
    line 286), the pixel loop. That fully unrolled `SC_OC` (214-291,
    line 324): conv1 x4, conv2 x8, conv3 **x64**.
  - conv3 alone becomes 64 oc x 32 ic x 9 = **18,432 MACs per pipeline
    iteration** (`chan<32>` 18,432 calls; 316,463 of the 377k
    instructions). That is 64x run 12's conv3 width.
  - conv4/conv5 (CIN 64 > 32) kept the `SC_IC` pipeline and are small
    (1,916 instructions each).
- **Why run 12 did not hit this:** run 12's loop order is
  OC -> ROW -> COL -> IC. When IC is fully unrolled, the auto-pipeline on
  COL sits *inside* OC, so OC stays rolled. Streaming needs pixel-major
  order (ROW -> COL -> OC -> IC), which puts OC *inside* COL.
- **Prediction miss:** the prediction expected the auto-pipeline on
  `SC_OC` (a per-pixel restart, ~186k for conv1). It went one level up
  instead. This is the same mechanism as run 02 (auto-pipeline on an
  outer loop fully unrolls an inner one), and I should have predicted
  it from run 02.
- **Not a width or FIFO-fit failure.** The stream widths and FIFOs were
  never synthesized. The blow-up is a misplaced pipeline in the conv
  compute loop, so the stop rule ("widths/depths do not fit") does not
  apply.
- **Fix = run 14** (already planned in the prediction above):
  - One flattened, explicitly pipelined loop per conv over
    (pixel, oc-group, ic-chunk).
  - Everything inside it is unrolled at a fixed size, ICU x 9 x OC_UNROLL
    MACs: 108 / 576 / 288 / 144 / 144 for conv1-5, run 12's per-cycle
    widths.
  - Nothing above it is left for the auto-pipeline to pick.

### Step 14a — flattened conv compute loop (`SC_STEP`)

- `conv3x3_stream`: the nested pixel / `SC_OC` / `SC_IC` loops are
  replaced by one loop per row, `SC_STEP`.
  - Each iteration is one (oc-group, ic-chunk) step of one pixel:
    ICU x 3 x 3 x OC_UNROLL MACs, all unrolled inside.
  - `ICU = min(IC_UNROLL, CIN)`, `NIC = CIN/ICU`, `NOC = COUT/OC_UNROLL`,
    `J = NOC*NIC` steps per output pixel.
  - The window update happens on the first step at a position (`j == 0`).
  - Bias init when `icc == 0`; requantize when `icc == NIC-1`; write the
    packed pixel when `j == J-1`.
  - The window logic, the per-channel ic/kh/kw sum order and the
    arithmetic are unchanged.
- Constant trip `TRIP = 1 + W*J` for every row, so csynth reports a fixed
  latency, not "?". Row 0 emits nothing: its W+1 positions take one step
  each and the remaining steps idle (`xx > W` skips the window update).
- Prototyped first in scratch with a variable per-row trip; gate
  1,024/1,024 there.
- Gate on `src` with the constant trip: **PASS 1,024/1,024**
  (src `273FCB51…`, g++ 6.2.0, 2 min 21 s).
- **Correction to the run 13 section above:** run 12's conv4/conv5 use
  IC_UNROLL 16, so their per-step width is 144 MACs, not 288 (now fixed
  in the text).

## Run 14 (`pcam_14_flatconv`) — prediction, committed before csim and csynth

**What is synthesized:** the step 14a source (674946e). The component is
cloned from run 13; the copied parent build dir was removed from the
clone.

**cfg:** run 13's four conv directives are replaced by one line,
`syn.directive.pipeline=location=conv3x3_stream/SC_STEP II=1`.
- `SC_COL` no longer exists.
- `SC_IC`, `SC_KH` and `SC_KW` are unrolled by in-source pragmas inside
  the pipelined step.
- Unroll factors are run 12's (IC 32/32/32/16/16, OC 4/4/1/1/1).

**One change vs run 13:** the conv compute-loop structure. Run 13 has no
csynth report, so the only measured reference is run 12.

**Per-stage cycles per tile** (INFERENCE from the loop structure, at
II=1). Each figure is the iteration latency of the process's tile loop.
`run_tiles`'s own latency will be "?" because `n_tiles` is a runtime
argument.

| Stage | Prediction | Reasoning |
|---|---:|---|
| load | ~37k (36.9-38k) | 27,648 byte reads + 9,216 emits |
| conv1 | ~38.5k (37.4-40k) | (H+1) x (1+W*J) = 97 x 385 = 37,345, + ~10-15 pipeline depth per row |
| pool1 | ~9.3k | 9,216 input pixels |
| conv2 | ~19.5k (18.9-20.5k) | 49 x 385 = 18,865 + depth |
| pool2 | ~2.4k | |
| conv3 | ~38.8k (38.4-40k) | 25 x 1,537 = 38,425 + depth |
| pool3 | ~0.6k | |
| conv4 | **~40.2k (39.9-41k)** | 13 x 3,073 = 39,949 + depth |
| pool4 | ~0.15k | |
| conv5 | ~21.7k (21.5-22.5k) | 7 x 3,073 = 21,511 + depth |
| head | ~1k | |

- **Throughput:** the slowest stage is conv4, **~40.2k cycles/tile
  (38-45k)**. That is **~13.6x run 12** (12-14.4x), if the stages
  overlap. The overlap itself is only demonstrated by cosim.
- **Sum of stages:** ~250k, about the single-tile latency.
- **What would show the prediction wrong:**
  - `SC_STEP` II > 1 in any conv. That would scale that conv; II=2 on
    conv4 gives ~80k. The candidates:
    - the 3-bank line buffer `lb[yy%3]`: two reads and one write per
      step, dynamic bank;
    - weight indexing by the runtime counters `oc0`/`icc` instead of
      loop indices;
    - the `acc` recurrence.
  - Latency "?" for a conv.
  - Instructions after Performance (2) far above run 12's: a misplaced
    unroll again.
- **Resources:** the same MAC copies as run 12 (108+576+288+144+144 =
  1,260 per cycle).
  - DSP 650-800.
  - LUT 180-300k.
  - BRAM_18K below run 12's 497 (feature maps gone; weights unchanged):
    150-450.
  - FF within ±20% of 340,897.
- **Timing:** expect HLS 200-871 again (**not timing-closed**). tiles/s
  stays an estimate at an assumed 300 MHz.
- **Untested until this run:** DATAFLOW acceptance, and `gmem` shared by
  load and head.
