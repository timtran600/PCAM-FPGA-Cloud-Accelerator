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

## Run 14 (`pcam_14_flatconv`) — result: synthesized, **does not fit (LUT 179%)**

- **csim:** PASS 1,024/1,024. **csynth:** converged in 4.3 min.
  - Performance (3) peaked at 504,023 instructions, then dropped to
    28,419.
  - No `.xo` (exploration run).
- **DATAFLOW applied** to `run_tiles`: 12 processes (HLS XFORM 203-712).
  - **HLS 200-1449** for the five convs and the head: each "has both a
    predecessor and reads an input from its caller" (the weight arrays
    and `n_tiles`). This may lower throughput; only cosim shows by how
    much.
  - The shared `gmem` bundle (load + head) was accepted, with no m_axi
    error.
- **Every conv `SC_STEP` reaches II=1.** HLS flattened it to
  `SC_TILE_SC_ROW_SC_STEP`; depth 26/24/24/20/19, conv1 to conv5.
- **Per-stage cycles per tile.** For the streamed stages, the count is
  the reported II=1 times the loop's per-tile trip count, because a
  flattened loop over a runtime `n_tiles` has no per-tile latency in the
  report. Load and head are reported iteration latencies.

| Stage | Run 14 | Prediction | Run 12 (measured) |
|---|---:|---:|---:|
| load | 36,874 (reported) | ~37k | 27,725 |
| conv1 | 37,345 (97 x 385) | ~38.5k | 43,617 |
| pool1 | 9,216 | ~9.3k | 36,875 |
| conv2 | 18,865 (49 x 385) | ~19.5k | 27,665 |
| pool2 | 2,304 | ~2.4k | 18,442 |
| conv3 | 38,425 (25 x 1,537) | ~38.8k | 72,321 |
| pool3 | 576 | ~0.6k | 9,225 |
| **conv4** | **39,949 (13 x 3,073)** | ~40.2k | 204,545 |
| pool4 | 144 | ~0.15k | 2,312 |
| conv5 | 21,511 (7 x 3,073) | ~21.7k | 103,425 |
| head | 723 (reported) | ~1k | ~408 (GAP + FC) |
| **sum** | **205,932** | ~250k | 546,658 (run 12 total) |

  - **Bottleneck: conv4, 39,949 cycles/tile.** If the stages overlap,
    that is 13.68x run 12 (546,658 / 39,949). The overlap is not
    demonstrated: csynth cannot show it for a runtime trip count, and
    cosim is the check.
  - The sum, 205,932, is ~2.65x run 12 even with no overlap at all.
- **Timing: not closed.**
  - HLS 200-871 on conv4 and conv5 `SC_STEP` (est. 3.438 ns vs the
    2.431 ns effective budget), on the load read loop (2.646 ns) and on
    the weight-load loop (2.808 ns).
  - **Estimated Fmax 290.87 MHz, below the assumed 300 MHz.** Any tiles/s
    figure is an estimate. At 290.87 MHz the bottleneck gives ~7,281
    tiles/s, but it is not a design point (see resources).
- **Resources: LUT 2,342,018 (179% of the device): does not fit.**
  - FF 420,143 (16%), BRAM_18K 189 (4%), DSP 768 (8%), URAM 0.
  - Run 12: LUT 250,070, FF 340,897, BRAM 497, DSP 723.
- **Where the LUTs are** (csynth.rpt per process):

| Process | LUT |
|---|---:|
| pool3 | 559,639 |
| pool4 | 559,624 |
| conv5 | 336,044 |
| conv4 | 333,959 |
| head | 289,334 |
| pool2 | 62,996 |
| conv2 | 55,018 |
| conv3 | 30,527 |
| conv1 | 15,466 |

  - Load and pool1 are under 2k each.
- **Cause:**
  - The byte-select helpers `chan<C>` and `bytewise_max<C>` are not
    inlined. HLS pipelined them as separate functions (HLS 200-1470
    "function 'chan<64>'"; each `chan_32_s` instance is 950 LUT), with the
    channel index as a runtime port.
  - So every byte extract, which should be a fixed wire selection, is a
    full C:1 8-bit mux. A pool of C = 64 has 2 x 2 x 64 of them.
  - The MAC copies are not the cost: conv2 has the most MACs/cycle (576)
    and uses 55k LUT.
- **Not a stream-width or FIFO failure.** The FIFOs cost no BRAM (189
  total, all weights and the load buffer), and the LUT is in the helper
  muxes. The stop rule on widths/depths does not apply. Nothing is shrunk:
  the fix (run 15) is `#pragma HLS INLINE` in `chan` and `bytewise_max`,
  with no change to parallelism or arithmetic.
- **Prediction check:** the cycles came out as predicted (within 3%; per-row
  pipeline restarts vanished because HLS flattened the row loop). The
  resource prediction (LUT 180-300k) was badly wrong, because I did not
  check whether the helpers would be inlined.

### Step 15a — `#pragma HLS INLINE` in `chan` and `bytewise_max`

- No C-level change. Gate **PASS 1,024/1,024** (src `B5911F96…`, g++
  6.2.0, 2 min 16 s).

## Run 15 (`pcam_15_inline`) — prediction, committed before csim and csynth

- **One change vs run 14:** source 48aad34 adds `#pragma HLS INLINE` in
  `chan` and `bytewise_max`. The cfg is identical to run 14 (cloned).
- **Cycles: identical to run 14** (no loop changes):
  - conv4 bottleneck 39,949 cycles/tile;
  - sum 205,932;
  - every conv II=1.
  - A change in any conv II or trip count would mean the inlining
    altered scheduling.
- **LUT: 200-450k (15-35% of the device), down from 2.34M.**
  - pool2-4 to under 5k each: per channel, one 8-bit compare + select.
  - head to under 40k.
  - conv4/conv5 to 30-80k each. What remains there is real runtime
    selection:
    - `ic = icc*16+i` is a 4:1 mux per tap;
    - `o.range(oc0*8..)` is a dynamic insert into a 512/1024-bit word;
    - the weight banks are addressed by `oc0`/`icc`.
  - conv1-3 roughly unchanged (15k / 55k / 31k), because their `icc` is
    always 0.
  - The `pcam_infer` remainder is ~92k (weight-load loops, m_axi).
- **Other resources:** DSP ~768, BRAM_18K ~189, FF 350-430k.
- **Timing:** HLS 200-871 still expected; est. Fmax 270-310 MHz.
  **Not timing-closed.**
- **If LUT is still over 100%:** stop and report per the run rules. Do
  not shrink unroll factors.

## Run 15 (`pcam_15_inline`) — result: **tool failure (HLS front end out of memory), reproducible**

- **csim:** PASS 1,024/1,024 (`reports/run15_inline_csim.log`).
- **csynth try 1** (20:23-20:26): "ERROR: [HLS 200-1715] Encountered
  problem during source synthesis / Pre-synthesis failed" after 171 s.
  - The internal reflow log has `LLVM ERROR: out of memory` from
    `clang-3.9-csynth\bin\clang.exe`.
  - Last phase reported: Performance (1), 17,088 instructions (run 14:
    25,315).
- **csynth try 2:** invalid. My watchdog matched the stale "Finished
  Command" line in try 1's log and killed v++ after 20 s. The watchdog
  now deletes the old log before it starts.
- **csynth try 3** (20:29-20:30), with clang's memory sampled every
  0.5 s (`reports/run15_inline_try3_clang_memory.txt`):

| Time | clang private memory (GB) |
|---|---:|
| 25.4 s | 0.73 |
| 25.9 s | 1.98 |
| 27.5 s | 3.86 |
| 30.8 s | 7.61 |
| 37.8 s | 15.13 |
| 52.0 s | 30.16 |
| 80.8 s | 60.22 |

  - The pattern is a doubling.
  - Same error, same phase (`reports/run15_inline_synth_try3.log`,
    `run15_inline_clang_reflow_err_try3.log`).
  - The machine has 31.4 GB RAM and an 82.4 GB commit limit, with 21 GB
    free before the run. **Deterministic, not a resource accident.**
- **Reading:** inlining `chan`/`bytewise_max` sends a Performance-stage
  pass of the HLS front end into a runaway (memory doubling). Run 14
  without the pragma passed that stage (peak 1.8 GB). **Which** pass and
  which construct, I have not isolated. The symbolized backtrace is
  unavailable ("DIA is not installed"). Candidates (not verified):
  - the dynamic part-select `o.range(oc*8+7, oc*8)` on 512/1,024-bit
    words;
  - `chan<CIN>(win, icc*ICU+i)` with runtime `icc`;
  - the GAP's `chan<128>` in the head.
- **Stopped here** per my run-14 note ("stop and report before changing
  anything else"). Possible next runs, each one change, not started:
  - (a) Replace `chan`/`bytewise_max` with explicit constant-index
    `range()` code in the pools and head only (all their indices are
    loop constants), and leave the conv as in run 14.
  - (b) Bisect: INLINE in `bytewise_max` only (pools), then `chan` only.
  - Either changes only how bytes are selected, never the arithmetic,
    and needs a 1,024-tile gate. (b) is the quickest way to find the
    trigger.

## Step 16a — fixed-position byte selection (source), gate PASS 1,024/1,024

Requested: go straight to option (a). Option (b), the pragma bisection,
only if (a) fails.

### Where run 14's LUT went (measured from the run 14 reports, before editing)

Every `chan` instance in `reports/run14_flatconv_csynth.rpt`:

| Instance | Count | LUT each | LUT total |
|---|---:|---:|---:|
| `chan_32_s` (pool2, first max) | 64 | 950 | 60,800 |
| `chan_64_*` (pool3, pool4) | 512 | 2,171 | 1,111,552 |
| `chan_128_s` (head GAP sum) | 128 | 2,171 | 277,888 |
| **Total** | 768 | | **1,450,240** (62% of 2,342,018) |

- **Pool3:** 559,523 LUT. 256 × 2,171 = 555,776 of that (99.3%) is `chan`
  instances, in two non-inlined `bytewise_max_64` modules of 279,374
  each. Pool4 is the same.
- **Pool2:** its *second* `bytewise_max_32` was inlined by HLS on its own
  and costs **736 LUT**. That is what a fixed-position byte-wise max
  costs.
- **Conv4 / conv5:** no `chan` sub-instances, but in conv4's
  `SC_STEP` module report, 312,624 of its 327,443 expression LUT are 144
  `lshr` operators from the `chan` line (512-bit runtime shifters,
  `ic = icc*16+i` with runtime `icc`). Another 4,342 is two 512-bit `shl`
  from `o.range(oc*8+7, oc*8)` with runtime `oc`.

### Is the pool cost unpack/repack of the stream element?

No, not in itself. Taking the element apart at a fixed byte position is
wiring; pool2's inlined instance (736 LUT for a 32-channel max) shows
it. A max pool cannot forward elements whole, because the max is per
channel, but with fixed positions the unpack/repack is free and what
remains is C 8-bit compare-selects per max. The 560K came from each
unpack being a runtime-indexed shifter over the whole 512-bit word
(`chan` became a module, so `c` was a port), not from unpacking as such.
So the byte-selection fix is the same fix for the pools; nothing else
in them needs changing.

### Change (`src/pcam_infer.cpp`)

- `chan` and `bytewise_max` deleted; no helper functions and no INLINE
  pragmas.
- Pools: one unrolled `SP_C` loop in the process body computes `pair`
  and `res = max(rowbuf, pair)` per channel with constant ranges; same
  compares, same order of operands.
- Head: `v.range(c*8+7, c*8)` directly in the unrolled `HS_SUM_C`.
- Conv input: per tap, the ICU-channel chunk is selected by an explicit
  `NIC:1` mux over constant ranges (`SC_CK`/`SC_CQ`; no mux when NIC = 1,
  i.e. conv1-3), then channel i is a fixed byte of the chunk.
- Conv output: the runtime `o.range(oc*8+7, oc*8)` is replaced by a
  shift-in. Each finished OC group (oc0 = 0..NOC-1, in order) enters at
  the top of `o`, which shifts down one group, so after the last group
  channel oc is at [8oc+7 : 8oc] as before, every position fixed.
- Arithmetic, quantization, rounding and clamp are untouched.

### Gate

Native build with the csim compiler (MSYS2 g++ 6.2.0,
`build_native_csim.bat`), `run_full_split.ps1` over tiles 0..1023:
**PASS 1,024/1,024 bit-exact**. Source SHA-256 `887ED958…`.

## Run 16 (`pcam_16_fixedsel`) — prediction, committed before csim and csynth

- **Component:** clone of `pcam_14_flatconv`, the same cfg (one directive:
  `pipeline SC_STEP II=1`). Source = step 16a. Compared against run 14,
  not run 15 (no run 15 report exists).
- **Per-stage cycles:** unchanged from run 14 (same loops, same trip
  counts). Only pipeline depths may move.
- **LUT:** run 14's 2,342,018 minus the 1,450,240 in `chan` instances
  and the 2 × 312,624 in conv4/conv5's 144 runtime `lshr` each, minus a
  few thousand in the runtime `o.range` shifters. Plus the replacements:
  - about 0.7-1.5K per pool (pool2's inlined max cost 736);
  - conv4/5's 9 × 128-bit 4:1 chunk muxes.
  - Predicted **~0.23-0.32 M LUT (18-25% of 1,303,680): fits**.
- **FF / DSP / BRAM:** about run 14's (420K / 768 / 189), FF somewhat lower
  because the `chan` modules' registered ports go.
- **Timing:** conv4/5 estimated 3.438 ns in run 14. The 512-bit shifters
  were on the window-to-MAC path, so I expect that path to shorten. I am
  not committing a number.
- **Risk:** the run 15 front-end out-of-memory crash. Its trigger is not
  isolated, and this source again puts constant-position `range()` on
  512/1,024-bit words inside unrolled loops (the shape INLINE produced).
  If it recurs, fall back to (b)-style narrowing as instructed.

## Run 16 (`pcam_16_fixedsel`) — result: **tool failure, same as run 15**

- **csim:** PASS 1,024/1,024 (`reports/run16_fixedsel_csim.log`).
- **csynth** (23:11-23:14, 3.0 min): HLS 200-1715 "Encountered problem
  during source synthesis / Pre-synthesis failed".
  - `reports/run16_fixedsel_clang_reflow_err.log` line 1314:
    `LLVM ERROR: out of memory`, in the same `a.g.ld.0.bc.clang.reflow`
    step as run 15.
  - Last phase reported: Performance, 17,147 instructions (run 15: 17,088;
    run 14: 25,315). The design is not big; one pass blows up.
  - A third crash dump (`clang.exe-c11d9b.dmp`, 47 KB) was left in the
    user Temp folder.
- **No csynth report:** no resources, no per-stage cycles, timing closure
  unknown.
- **What this settles:** the INLINE pragma was not the trigger. Source
  with fixed-position byte selection and no pragma fails the same way.
  Run 14, whose pools and head selected bytes through non-inlined
  modules, is the only one of the three that passed this step.
- **Next (as instructed, since (a) failed): narrow what is left.** Each
  stage is synthesized alone from the run 16 source through a
  diagnostic top-level wrapper, outside the repo. No source change, so
  these are diagnostics, not DSE runs.

## Run 16 diagnostics: per-stage tops (scratch, no source change)

- **Method:** each stage of the run 16 source synthesized alone through
  a wrapper top. clang memory was sampled every 0.5 s; a run is killed
  past 16 GB (8 GB for the second batch). Files are in
  `reports/run16_diag/`: wrappers `diag.cpp`/`diag2.cpp`, runner, logs.
- **Results** (Vitis HLS 2023.2, same part and clock, `SC_STEP II=1`
  directive):

| Top | What it is | Outcome | clang peak |
|---|---|---|---:|
| `d_pool64` | pool3 (C=64), run 16 code | **OOM**, killed at 0.7 min | 30.1 GB |
| `d_pool32` | pool2 (C=32), run 16 code | **OOM**, killed | 30.1 GB |
| `d_pool16` | run 16 pool at C=16 | **OOM**, killed | 15.1 GB |
| `d_pool8` | run 16 pool at C=8 (106 instructions) | **OOM**, killed | 15.1 GB |
| `d_bmax64` | one bare 64-byte max, part-set packing, no loop or stream | csynth OK | 0.09 GB |
| `d_poolcat64` | pool3 with shift-and-concatenate packing | **csynth OK** in 17 s: 3,633 LUT, II=1, 421 MHz est. | 0.08 GB |
| `d_conv4` | conv4, run 16 code (chunk mux, shift-in) | csynth OK | 0.09 GB |
| `d_conv1` | conv1, run 16 code | csynth OK | 0.08 GB |
| `d_head` | head, run 16 code (rerun; the first try was polluted by the previous top's clang) | csynth OK | 0.10 GB |

- `d_poolcat64` stopped afterwards in export on a Windows path-length
  error in the scratch folder. That is after csynth and irrelevant here.
- **Narrowed trigger:** part-set writes (`pair.range(c*8+7, c*8) = m`)
  inside the pool's pipelined pixel loop. It does not depend on width:
  C=8 fails too. The same part-set in a bare function is fine. Why the
  pool context matters I have not isolated further; it is not needed
  for the fix.
- The run 15 crash is consistent with this: INLINE put `bytewise_max`'s
  part-sets into the pool loop.

## Step 16b — pool packing by shift-and-concatenate, gate PASS 1,024/1,024

- `SP_C` runs channel C-1 down to 0. `pair = (pair << 8) | m` puts
  channel c at [8c+7 : 8c], the same fixed positions as before. Same
  compares, same operands. Nothing else changes.
- Native csim-compiler gate: **PASS 1,024/1,024**. Source SHA-256
  `577A05AB…`.

## Run 17 (`pcam_17_poolcat`) — prediction, committed before csim and csynth

- **Component:** clone of `pcam_16_fixedsel`, cfg = run 14's (one
  directive). Source = step 16b (run 16 + pool shift-and-concatenate).
- **Front end:** passes. Every stage passed alone in the diagnostics:
  pools in the 16b form, conv and head in the run 16 form.
- **Per-stage cycles:** = run 14 (same loops and trip counts).
- **LUT:** run 14 minus the `chan` instances (1,450,240) and conv4/5's
  runtime shifters (2 × 312,624) leaves ~0.27 M. Add pools ~1-4K each
  (pool3 alone measured 3,633) and conv4/5 chunk muxes.
  - Predicted **0.24-0.32 M (18-25%): fits**.
- **FF / DSP / BRAM:** near run 14's 420K / 768 / 189.
- **Timing:** not predicted. Run 14's worst was conv4/5 at 3.438 ns.
  Fmax will be quoted only if the design fits, and then only as the HLS
  estimate (not placed or routed).

## Run 17 (`pcam_17_poolcat`) — result: **fits (HLS estimate), not timing-closed**

- **csim:** PASS 1,024/1,024. **csynth:** 4.0 min.
- **Resources:**
  - LUT 235,529 (18.1%), FF 400,324 (15.4%), BRAM 189 (4.7%), DSP 768
    (8.5%), URAM 0.
  - Prediction 0.24-0.32 M LUT: held, at the low edge.
- **Per stage:** see DSE_LOG run 17 notes. Each pool is now 1.3-3.7K LUT,
  conv4/5 about 18K, head 11K.
- **Per-stage cycles:** = run 14, sum 205,931, conv4 the bottleneck at
  39,949 per tile.
- **Timing:** est. 291.39 MHz (HLS estimate, not placed); **not
  timing-closed**. The conv4/5 SC_STEP path is 3.432 ns (run 14: 3.438),
  so it is not caused by the removed shifters; not yet investigated.
- **Answer to "is the pool cost unpack/repack?":**
  - No. Fixed-position unpack/repack costs nothing; pool3 went from
    559,639 to 3,743 LUT with the element still taken apart per channel.
  - The cost was each unpack being a runtime shifter. So the
    byte-selection fix was enough for the pools; the only extra issue
    was a tool crash on the way to it (part-set writes in the pool loop).

## Finding: the byte-select helper that cost 88% of the LUT (runs 14-17)

### The pattern

Each stream element packs C channels into one `ap_uint<C*8>` word. Run 14
read channel c through a small helper:

```cpp
template <int C>
static px_t chan(const ap_uint<C * 8> &v, int c) {
    return (px_t)v.range(c * 8 + 7, c * 8);
}
```

It was called inside fully unrolled channel loops (pool max, head sum,
conv taps). At every call site `c` is a loop constant after unrolling,
so the intended hardware is a fixed 8-bit slice of the word, i.e.
wires.

### Why HLS built a full-width runtime shifter instead

- **Where it was not inlined** (pool3, pool4, head, and pool2's first
  max), `chan` became its own RTL module. A module's arguments are
  ports, so inside it `c` is a runtime value, and
  `v.range(c*8+7, c*8)` with variable bounds becomes a logical
  right-shift of the whole word by `8c`, then truncation to 8 bits: a
  barrel shifter as wide as the stream element.
- Each call site in a II=1 pipeline gets its own instance. Run 14's
  estimates: **2,171 LUT** per instance at 512 or 1,024 bits, **950**
  at 256 bits.
- **Where it was inlined** (conv4, conv5), the index really was a
  runtime value: `ic = icc*16 + i`, with `icc` the input-channel chunk
  counter. The same shifter appeared inline as an `lshr` operator.

### How many

| Where | Instances | LUT |
|---|---:|---:|
| pool3, pool4 (C=64): 64 ch × 2 operands × 2 maxes each | 512 | 1,111,552 |
| head GAP sum (C=128) | 128 | 277,888 |
| pool2, first max (C=32) | 64 | 60,800 |
| conv4, conv5: 16 ch × 9 taps each, inlined `lshr` | 288 | 625,248 |
| **Total** | **992** | **2,075,488** |

That is **88.6%** of run 14's 2,342,018 LUT (179% of the device).

- Pool3 alone was 559,639 LUT, 99.3% of it in its 256 `chan` instances.
  A 2×2 max pool is a comparator tree and should cost a few thousand.
- Cross-check from inside run 14: pool2's *second* max was a separate
  module, but HLS inlined `chan` into it, so the byte positions folded
  to constants. It cost 736 LUT.

### The fix (run 17)

- No helper functions. Every `range()` read is written directly in the
  unrolled loop, with a compile-time position.
- In conv4/5 the runtime chunk choice is an explicit 4:1 mux over
  constant 128-bit ranges, then a constant byte within the chunk.
- The conv output word is assembled by shifting each finished channel
  group in, instead of a part-select write at a runtime position.
- Pool output words are assembled by shift-and-concatenate
  (`pair = (pair << 8) | m`).
- Result: total LUT 2,342,018 → 235,529.

| Stage | Run 14 LUT | Run 17 LUT |
|---|---:|---:|
| pool3 | 559,639 | 3,743 |
| conv4 | 333,959 | 17,792 |
| head | 289,334 | 11,441 |

- Arithmetic is unchanged; 1,024/1,024 bit-exact.

The LUT saving comes from making the positions compile-time. The
shift-and-concatenate packing in the pools saved no LUT. It was needed
because the first fixed-position version (run 16) wrote the pool output
with part-select assignment (`pair.range(c*8+7, c*8) = m`) inside the
pool's pipelined pixel loop. The HLS 2023.2 front end ran out of memory
on that (below). Shift-and-concatenate expresses the same fixed
positions and compiles in seconds.

### How it was diagnosed

1. **Read the hierarchy, not just the totals.**
   - The run 14 `csynth.rpt` lists every `chan_*` instance under
     `bytewise_max_*`; summing them gave 1,450,240 LUT.
   - In conv4's per-module report, the Expression table attributes
     312,624 of 327,443 LUT to 144 `lshr` operators from the one source
     line of `chan`.
2. **Run 15: `#pragma HLS INLINE` on the helpers.** The HLS front end
   (`clang-3.9-csynth`) ran out of memory: 0.7 → 60 GB, doubling, in 81
   s. Reproducible.
3. **Run 16: remove the helpers, positions fixed in source, no
   pragma.** Same out-of-memory, so the pragma was not the cause.
4. **Stage-by-stage isolation.** Each stage of the run 16 source was
   synthesized alone through a wrapper top, with clang memory sampled
   every 0.5 s and a memory cap (`reports/run16_diag/`).
   - conv1, conv4 and head: compile normally.
   - Every pool: fails, at C = 64, 32, 16 and 8. So it is not word width.
   - A bare 64-byte max with part-select writes: compiles. So it is
     part-select assignment *inside the pool's pipelined loop*.
   - The same pool with shift-and-concatenate: compiles in 17 s, 3,633
     LUT, II=1.
5. **Run 17** = run 16 + that pool change: fits.

Whole-design runs fail after 3-4 minutes with no indication of which
stage is at fault. The isolation tops answered in under a minute each
and turned "the compiler crashes" into one construct in one function.

**Not established:** why part-select assignment in that loop context
exhausts the front end. The symbolized backtrace is unavailable (no DIA
SDK), and the fix did not need it.

## Run 18 (`pcam_18_cosim`) — prediction, committed before csynth

- **Why it exists:** cosim of run 17 stopped before simulating: "A depth
  specification is required for MAXI interface port 'gmem' for
  cosimulation". The source has no INTERFACE pragmas, so no pointer has
  a depth.
- **Change (cfg only):** four `syn.directive.interface` lines on
  `pcam_infer` (`mode=m_axi bundle=gmem` restated, as the default):

| Port | Depth | Basis |
|---|---:|---|
| `w_blob` | 134,320 | W_TOTAL |
| `p_blob` | 1,298 | P_TOTAL |
| `tiles` | 110,592 | 4 tiles × 27,648 |
| `scores` | 8 | 4 tiles × 2 |

  Depth sizes only the cosim memory model. The source is identical to
  run 17 (SHA `577A05AB…`), so the 1,024-tile csim of run 17 stands and
  is not repeated.
- **Prediction:** RTL, resources, per-stage cycles and timing identical
  to run 17 (LUT 235,529; conv4/5 3.432 ns).

## Run 18 — csynth result and cosim, 2 tiles

- **Cosim attempt on run 17** (no depths): "ERROR: A depth specification
  is required for MAXI interface port 'gmem' for cosimulation"; C TB
  stage aborted (`reports/run17_poolcat_cosim_attempt_nodepth.log`).
- **Run 18 csynth** (4.7 min), as predicted:
  - LUT 235,529, BRAM 189, DSP 768, Fmax est. 291.39 MHz; conv4/conv5
    still 3.432 ns; not timing-closed.
  - FF 400,580 (+256 vs run 17). Not explained; the depth directives
    restate the default interface.
  - The four `syn.directive.interface` lines were applied (log).
- **Cosim, 2 tiles** (xsim, Verilog, default FIFO depths, dataflow
  profiling + port trace, 31 min wall):
  - **PASS: 2/2 tiles bit-exact against the golden model.** First
    evidence that the RTL matches the C model.
  - No deadlock reported (deadlock detection on).
  - Latency of the single call: **774,702 cycles**, covering the
    one-time weight load plus 2 tiles. The testbench calls the kernel
    once, so cosim's II is NA ("measurable only when transaction number
    is greater than 1").
  - The per-tile interval is taken from the difference with a 4-tile run.
  - The profiling waveform (`pcam_infer.wdb`, 576 MB) is readable only
    in the GUI and is not archived.

## Run 18 — cosim, 4 tiles: the overlap is partial

- **PASS: 4/4 tiles bit-exact** (no profiling or trace; 24.7 min).
  Latency **941,055** cycles.
- **Measured per-tile interval** = (941,055 − 774,702) / 2 =
  **83,177 cycles/tile**. The weight load and pipeline fill cancel in
  the difference.

| Reference | Cycles/tile | Measured / reference |
|---|---:|---:|
| Sum of stages (no overlap) | 205,931 | 0.40 |
| conv4 (full overlap) | 39,949 | 2.08 |
| **Measured, default FIFO depth 2** | **83,177** | — |

  At 300 MHz that would be 3,607 tiles/s; this is arithmetic on the
  estimate, the design is not timing-closed.
- **Channel monitor** (cosim dataflow monitor, whole 4-tile call, 941,094
  cycles; `reports/run18_cosim_n4_chan/`):

| Channel | Producer → consumer | Write-blocked cycles | Read-blocked cycles | Max occupancy (of 2) |
|---|---|---:|---:|---:|
| s_x1 | load → conv1 | 182,386 | 109,483 | 2 |
| s_c1 | conv1 → pool1 | 71,462 | 205,311 | 2 |
| s_x2 | pool1 → conv2 | 88,485 | 172,534 | 2 |
| s_c2 | conv2 → pool2 | 83,962 | 209,911 | 2 |
| s_x3 | pool2 → conv3 | 119,330 | 158,125 | 2 |
| s_c3 | conv3 → pool3 | 22,421 | 270,365 | 2 |
| s_x4 | pool3 → conv4 | 70,843 | 179,006 | 2 |
| s_c4 | conv4 → pool4 | 0 | 338,243 | 1 |
| s_x5 | pool4 → conv5 | 0 | 257,122 | 1 |
| s_c5 | conv5 → head | 0 | 0 | 1 |

  - Read-blocked time includes the one-time weight-load phase, when no
    process has data.
- **Reading:**
  - Everything upstream of conv4 fills its 2-entry FIFOs and blocks its
    producer. A blocked write stalls the producer's whole single-loop
    pipeline, so neighbouring stages run in near-lockstep instead of
    absorbing each other's bursts.
  - conv4 is starved: 179,006 read-blocked cycles on s_x4, ~45K per
    tile. It runs at its upstream's coupled rate, not its own.
  - Downstream of conv4 nothing ever fills.
  - **load → conv1** accounts for one clear part.
    `load_tile_stream` reads the whole tile (27,648 cycles) before
    emitting. conv1 is read-blocked 109,483 cycles ≈ 4 × 27,648.
    With depth 2, emit runs at conv1's consumption rate, so the next
    read cannot start until conv1 has nearly finished the tile.

## Run 18 — cosim automatic FIFO sizing, 2 tiles

- **Run:** `cosim.enable_fifo_sizing=true` plus dataflow profiling, 2
  tiles, 46 min. **PASS 2/2 bit-exact.**
- **Tool result** (`reports/run18_cosim_fifosizing/fifo_size.rpt`): "total
  executing time improved from 774,702 to 739,271 cycles". The tool
  notes that it assumes no blocking from the testbench side, so real use
  may need margin.
- **Suggested depths** (all other channels, including every n_tiles
  scalar FIFO, stay at 2):

| Channel | Producer → consumer | Width | Default | Suggested |
|---|---|---:|---:|---:|
| s_x1 | load → conv1 | 24 b | 2 | 1,001 |
| s_x2 | pool1 → conv2 | 128 b | 2 | 3 |
| s_x3 | pool2 → conv3 | 256 b | 2 | 41 |
| s_x4 | pool3 → conv4 | 512 b | 2 | 14 |
| s_x5 | pool4 → conv5 | 512 b | 2 | 3 |

- No channel is on a deadlock path.
- Every conv-output channel (s_c*) stays at 2: conv→pool is not where
  the coupling is.
- The 2-tile gain (−35,431 cycles) mixes fill and interval. The
  interval is measured in run 19 by the same 2/4-tile difference.

## Run 19 (`pcam_19_fifo`) — prediction, committed before csynth

- **Change (cfg only):** five `syn.directive.stream` depth lines on
  `run_tiles`, the run 18 FIFO-sizing suggestions as given: s_x1 1001,
  s_x2 3, s_x3 41, s_x4 14, s_x5 3. One change: the FIFO depth set.
- The source is identical to run 17/18 (SHA `577A05AB…`). csim does not
  model stream depth (`hls::stream` is unbounded in csim), so the run 17
  csim stands.
- **Resources:**
  - s_x1 (24 b × 1001): BRAM, about 2 BRAM_18K.
  - s_x3 (256 b × 41) and s_x4 (512 b × 14): SRL or BRAM at the tool's
    choice; at most ~1-2K LUT or ~8-15 BRAM_18K each.
  - Predicted LUT +0.5-3K, BRAM +2 to +25. Everything else = run 18.
- **Timing:** = run 18 (conv4/5 3.432 ns); FIFOs are not on that path.
- **Interval (cosim, 2/4-tile difference):** **40-50K cycles/tile**
  (run 18: 83,177; conv4: 39,949).

## Run 19 (`pcam_19_fifo`) — csynth and cosim, 4 tiles

- **csynth** (4.3 min): the five `syn.directive.stream` lines were applied.

| | Run 18 | Run 19 | Delta |
|---|---:|---:|---:|
| LUT | 235,529 (18.1%) | 236,150 (18.1%) | +621 |
| FF | 400,580 (15.4%) | 401,413 (15.4%) | +833 |
| BRAM_18K | 189 (4.7%) | 198 (4.9%) | +9 |
| DSP | 768 | 768 | 0 |

  - s_x1 (24 b × 1001): 1 BRAM_18K.
  - s_x3 (256 b × 41): 8 BRAM_18K.
  - s_x4 (512 b × 14): registers, 1,552 FF.
  - s_x2, s_x5 (depth 3): registers.
  - **Timing unchanged:** conv4/conv5 3.432 ns, est. 291.39 MHz;
    **not timing-closed**. The FIFO depths did not move the MAC-chain
    path.
- **Cosim, 4 tiles: PASS 4/4 bit-exact.** Latency **860,469** cycles
  (run 18: 941,055).
- **Cosim, 2 tiles: tool failure, twice.**
  - The C testbench prints "PASS: 2/2", then the wrapper reports
    "COSIM 212-360 Aborting co-simulation: C TB simulation failed".
  - The generated `cosim.tv.exe`, run by hand with the same arguments,
    exits 0 with PASS.
  - Not investigated further. The interval is taken from 3 and 4 tiles
    instead.
  - A first 3-tile attempt failed because my own shell's working
    directory was inside `sim/wrapc` and locked it.
  - The second was killed by a Windows update reboot (06:30).
- **Channel monitor, 4 tiles** (`reports/run19_cosim_n4_chan/`, 860,508
  cycles):

| Channel | Write-blocked | Read-blocked | Max occupancy / depth |
|---|---:|---:|---:|
| s_x1 load → conv1 | 94,904 | 97,469 | 1001 / 1001 |
| s_c1 | 0 | 210,010 | 1 / 2 |
| s_x2 | 0 | 171,809 | 2 / 3 |
| s_c2 | 0 | 238,076 | 1 / 2 |
| s_x3 | 0 | 97,779 | 40 / 41 |
| s_c3 | 0 | 249,197 | 1 / 2 |
| s_x4 | 0 | 98,410 | 13 / 14 |
| s_c4 | 0 | 257,647 | 1 / 2 |
| s_x5 | 0 | 176,527 | 2 / 3 |
| s_c5 | 0 | 0 | 1 / 2 |

- **Reading:**
  - Only s_x1 still blocks its producer.
  - `load_tile_stream` reads the whole tile (27,648 cycles) before
    emitting. A 1,001-entry FIFO covers only ~4K cycles of conv1's
    consumption, so conv1 still starves ~24K cycles per tile
    (97,469 / 4).
  - conv4 inherits the same starvation (98,410 read-blocked on s_x4).
  - The 2-tile sizing run undersized s_x1. To cover the read phase,
    s_x1 needs close to a full tile (9,216 pixels).

## Run 20 (`pcam_20_fifo_tile`) — prediction, committed before csynth

- **Change (cfg only):** s_x1 depth 1001 → **9,216**, one full tile of
  conv1 input pixels. The other four depths stay as in run 19. The
  source is identical (SHA `577A05AB…`).
- **Reason:** run 19's channel monitor. `load_tile_stream` reads 27,648
  bytes before emitting. With a full-tile FIFO it emits the whole tile
  in ~9.2K cycles, unblocked, and is reading the next tile while conv1
  drains this one. Load's own period is 36,874 < conv1's 37,345.
- **Resources:** s_x1 at 24 b × 9,216 in BRAM, about +12 to +24 BRAM_18K
  over run 19's 198. LUT and FF about run 19's. Total BRAM still under
  6% of 4,032.
- **Timing:** unchanged, conv4/5 3.432 ns.
- **Interval (cosim, 4-tile minus 3-tile):** **40-45K cycles/tile**,
  conv4-bound (39,949) plus residual coupling. In the channel monitor,
  s_x1 should no longer be write-blocked in steady state, and conv1's
  read-blocked time should fall to its first-tile wait.

## Cosim failures at n_tiles < 4 — cause and testbench fix

- **Symptom:** run 19 cosim with 2 tiles (twice) and 3 tiles (once,
  after the reboot) printed "PASS" from the C testbench, then failed with
  "COSIM 212-360 C TB simulation failed". 4 tiles passed.
- **Cause (inferred, not confirmed by the tool):** run 18 declared m_axi
  depths for 4 tiles (`tiles` 110,592, `scores` 8). The cosim wrapper
  copies `depth` elements of each pointer. With n_tiles < 4 the testbench
  buffers were exactly n_tiles long, so the wrapper read past their end.
  Whether that fails depends on heap layout, which explains why run 18's
  2-tile cosim passed by luck. The hand-run `cosim.tv.exe` exits 0 because
  it does not take the wrapper's path.
- **Fix:** `tb/tb_top.cpp` allocates `tin` and `out` for at least 4 tiles
  (zero padding, never compared). The kernel is still called with
  n_tiles, and only n_tiles results are compared. No change to the kernel
  or golden model.
- **Checks** with the padded testbench (native csim-compiler build):
  1,024-tile gate PASS 1,024/1,024; 1-, 2- and 3-tile runs each PASS.
  tb SHA-256 `880348C4…`.
- **Consequence:** the run 18 2-tile figure (774,702) and the run 18
  FIFO-sizing run (2 tiles) came from cosims where the wrapper read past
  the testbench buffers, though both reported PASS. The read is of
  stimulus memory only; the 2 compared tiles were bit-exact. I am
  treating run 18's 83,177 interval as valid but will re-measure it with
  the padded testbench if time allows.

## Run 20 — csynth (4.0 min)

- **HLS estimate:** LUT 236,150, FF 401,413, BRAM_18K 198, DSP 768,
  identical to run 19 in every column.
- **Timing unchanged:** conv4/conv5 3.432 ns, est. 291.39 MHz; **not
  timing-closed.**
- **The BRAM figure for s_x1 is a placeholder, not a count.**
  - The FIFO table lists s_x1 (24 b × 9,216 = 221,184 bits) as
    1 BRAM_18K. In run 19 (24 b × 1,001 = 24,024 bits) it was also 1.
  - The log says "Implementing FIFO 's_x1_U(pcam_infer_fifo_w24_d9216_A)'
    using Vivado Default RAMs". HLS leaves the RAM choice to Vivado and
    does not count it.
  - Physical minimum: 221,184 / 18,432 = **12 BRAM_18K** (more with
    width/depth rounding, e.g. 15-16 in 2K×9 or 1K×18 shapes); in run 19,
    at least 2.
  - Real totals would be about **209-214 BRAM_18K (5.2-5.3%)** for run 20
    and ~199 for run 19, not 198. Only Vivado synthesis gives the exact
    figure, and it is not run in this task.
  - s_x3 (8 BRAM_18K for 256 b × 41) is consistent with width-limited
    BRAM use.

## Run 19 — cosim, 3 tiles (padded testbench)

- **PASS 3/3 bit-exact.** Latency 799,870 cycles (33 min).
- **Interval** = 860,469 (4 tiles) − 799,870 (3 tiles) = **60,599
  cycles/tile**.
  - 0.73× run 18 (83,177); 1.52× conv4 (39,949).
  - Speedup vs run 00: 520.63×.
  - 4,950.6 tiles/s at 300 MHz (not timing-closed).
  - The remaining gap is the load → conv1 FIFO shown in the channel
    monitor; run 20 addresses it.

## Run 20 — cosim, 3 tiles; run 13 uncapped retry; machine fault

- **Run 20, 3 tiles: PASS 3/3 bit-exact**, latency 757,619 cycles (run
  19: 799,870).
- **Run 20, 4 tiles:** the first attempt stalled at 18:36 when the run 13
  retry exhausted memory; it was killed. Every relaunch since exits
  within 3-4 s with no message. The interval is not measured.
- **Run 13 uncapped retry** (user request, no time cap):
  - Run 13's own source (fa6ddc4) and cfg.
  - Reached "Starting code transformations" (instructions
    377,334 → 422,568). Memory 70 GB by 15 min, **83.65 GB** (the commit
    limit) by 138 min.
  - That starved the machine: PowerShell stopped returning output, and
    the run 20 cosim stalled. I stopped it (`vitis_hls` PID 31644).
  - No report. Logs: `run13_retry_uncapped_*`.
- **State:** the machine needs a reboot before further cosims.

## Run 20 — cosim, 4 tiles (after reboot): full overlap reached

- **PASS 4/4 bit-exact.** Latency 797,571 cycles.
- **Interval** = 797,571 − 757,619 (3 tiles) = **39,952 cycles/tile**.
  - conv4's own stage time is 39,949, so the pipeline now runs at the
    bottleneck stage's rate (+3 cycles).
  - 13.68× run 12; 0.66× run 19.
  - 7,509 tiles/s at 300 MHz (not timing-closed): 2.68× the FP32 CPU,
    0.15× the FP32 GPU.
- **Channel monitor** (`reports/run20_cosim_n4_chan/`):
  - s_x1 is never write-blocked, peak 8,157 of 9,216.
  - Its read-blocked time (27,716) is the first tile's load only.
  - conv4's input (s_x4) waits 35,513 cycles: first-tile fill.
  - Stages upstream of conv4 now see small write blocks, as expected
    when conv4 sets the pace.
- **Settled FIFO depths:** s_x1 9,216, s_x2 3, s_x3 41, s_x4 14, s_x5 3,
  all others 2.
  - s_x1 could be 8,157 by this 4-tile run, but one tile is the
    principled size.
  - Cost vs run 18 (HLS estimate): +9 BRAM_18K, +621 LUT, +833 FF.
    Physically s_x1 needs at least 12 BRAM_18K, so the real total is
    ~209-214 BRAM_18K (≈5.2-5.3%).
- **Timing unchanged:** conv4/conv5 3.432 ns, est. 291.39 MHz; **not
  timing-closed.**
- **Next limit:** conv4's MAC rate (its unroll), not data movement.

## Run 21 (`pcam_21_oc2_conv4`) — prediction, committed before csynth

- **Change (source, one line):** conv4 `OC_UNROLL` 1 → **2**
  (`conv3x3_stream<64, 64, 12, 12, 16, 2>`). Two output channels share
  each window read. cfg is identical to run 20. Source SHA `A1008C43…`.
- **Gate:** PASS 1,024/1,024 bit-exact (native csim, g++ 6.2.0).
- **Goal:** first of three steps to bring every stage under ~25K
  cycles/tile, against the proposal's 10,000 tiles/s (≤ 30,000 cycles at
  300 MHz, with margin for a lower post-route clock).
- **conv4 stage:** J = 32 groups × 4 chunks = 128, trip 1 + 12 × 128 =
  1,537, × 13 rows = **19,981 cycles/tile** (run 20: 39,949).
- **Interval (cosim):** bound moves to **conv3, 38,425**. Expect
  **38.4-40K cycles/tile**, about 7,500-7,800 tiles/s at 300 MHz. A
  small gain; the point of the run is to move the bottleneck.
- **Resources:** conv4 instance about doubles toward conv3's size
  (run 20 conv4: 87 DSP, 15,889 LUT, 17,792 FF). Total about LUT 250K
  (19%), DSP ~850 (9.4%), FF ~420K. BRAM unchanged.
- **Timing:** conv4's adder depth per accumulator and its 4:1 chunk mux
  are unchanged, so expect the same 3.432 ns (conv4/conv5), not
  timing-closed.

## Run 21 — csynth (4.3 min) and cosim, 3 and 4 tiles

- **csim:** Vitis csim PASS 1,024/1,024 bit-exact (28 min).
- **csynth:** est. Fmax **291.39 MHz**, unchanged (conv4/conv5 slack
  -1.00 ns; not timing-closed). Peak memory 1.8 GB.
  - conv4 instance: DSP 87 → **172**, LUT 17,792 → **32,018**,
    FF 15,889 → 38,018. (The run 21 prediction above swapped run 20's
    conv4 LUT and FF: the csynth table lists FF before LUT.)
  - Totals: LUT 251,699 (19.3%), FF 423,542 (16.2%), DSP 853 (9.5%),
    BRAM_18K 198 (HLS count; s_x1 undercount as in run 20), URAM 0.
- **Cosim:** 3 tiles **PASS 3/3**, latency 751,129 cycles; 4 tiles
  **PASS 4/4**, latency 789,563 cycles.
  - The 4-tile cosim overwrote the 3-tile report before it was
    archived. The 3-tile latency is from the xsim `$finish` time:
    latency = (t − 145,290 ps) / 3,340 ps. That formula reproduces run
    19's and run 20's reported 3- and 4-tile latencies exactly.
- **Interval: 38,434 cycles/tile** = conv3's stage (38,425) + 9, as
  predicted. 7,805.6 tiles/s at 300 MHz; 1.04x run 20, 14.22x run 12,
  2.79x CPU, 0.161x GPU.
- **Next:** run 22, conv3 `OC_UNROLL` 1 → 2 (stage 38,425 → 19,225); the
  bound then moves to conv1 (37,345).

## Run 22 (`pcam_22_oc2_conv3`) — prediction, committed before csynth

- **Change (source, one line):** conv3 `OC_UNROLL` 1 → **2**
  (`conv3x3_stream<32, 64, 24, 24, 32, 2>`). cfg identical to run 21.
  Source SHA `FAE8421D…`.
- **Gate:** PASS 1,024/1,024 bit-exact (native csim, g++ 6.2.0).
- **conv3 stage:** J = 32 groups × 1 chunk = 32, trip 1 + 24 × 32 = 769,
  × 25 rows = **19,225 cycles/tile** (run 21: 38,425).
- **Interval (cosim):** bound moves to **conv1, 37,345**. Expect
  **37.3-38K cycles/tile**, about 7,900-8,000 tiles/s at 300 MHz.
- **Resources:** conv3 instance about doubles (run 21 conv3: DSP 167,
  LUT 24,620, FF 33,959). Totals about DSP 1,020 (11.3%), LUT 275K
  (21%), FF 455K (17%). BRAM unchanged.
- **Timing:** conv3's per-accumulator adder depth (32 × 9 products) is
  unchanged; expect est. Fmax unchanged at 291.39 MHz (conv4/conv5
  limit), not timing-closed.

## Run 22 — csynth (4.7 min) and cosim, 3 and 4 tiles

- **csim:** Vitis csim PASS 1,024/1,024 bit-exact (23 min).
- **csynth:** est. Fmax **291.39 MHz**, unchanged; not timing-closed.
  Peak memory 1.9 GB.
  - conv3 instance: DSP 167 → **332**, LUT 24,620 → **43,640**,
    FF 33,959 → 56,623.
  - Totals: LUT 273,338 (21.0%), FF 446,206 (17.1%), DSP 1,018
    (11.3%), BRAM_18K 198 (HLS count), URAM 0. All within the
    prediction.
- The first chained attempt stopped when the Claude Code session
  restarted (cosim n3 had just begun); both cosims were rerun.
- **Cosim:** 3 tiles **PASS 3/3**, latency 747,015; 4 tiles **PASS
  4/4**, latency 784,360.
- **Interval: 37,345 cycles/tile** = conv1's stage exactly. 8,033.2
  tiles/s at 300 MHz; 1.03x run 21, 14.64x run 12,
  2.87x CPU, 0.165x GPU.
- **Next:** run 23, conv1 `OC_UNROLL` 4 → 8 (stage 37,345 → 18,721). The
  bound then moves to the load stage (~36,870).

## Run 23 (`pcam_23_oc8_conv1`) — prediction, committed before csynth

- **Change (source, one line):** conv1 `OC_UNROLL` 4 → **8**
  (`conv3x3_stream<3, 16, 96, 96, 32, 8>`). cfg identical to run 22.
  Source SHA `0F275CA2…`.
- **Gate:** PASS 1,024/1,024 bit-exact (native csim, g++ 6.2.0).
- **conv1 stage:** J = 2 groups × 1 chunk = 2, trip 1 + 96 × 2 = 193,
  × 97 rows = **18,721 cycles/tile** (run 22: 37,345).
- **Interval (cosim):** bound moves to the **load stage, ~36,870**
  (27,651 byte reads, then 9,219 emits, in one process). Expect
  **36.9-37.2K cycles/tile**, about 8,100 tiles/s. A ~1% gain: this run
  clears conv1 so that run 24 (load) can show its full effect.
- **Resources:** conv1 instance about doubles (run 22 conv1: DSP 78,
  LUT 10,518, FF 6,719). Totals about DSP 1,095 (12.1%), LUT 284K
  (21.8%), FF 453K. BRAM unchanged.
- **Timing:** conv1 slack is -0.00 with 3 × 9 = 27 products per
  accumulator; expect est. Fmax unchanged at 291.39 MHz.

## Run 23 — csynth (7.3 min) and cosim, 3 and 4 tiles

- **csim:** Vitis csim PASS 1,024/1,024 bit-exact.
- **csynth:** est. Fmax **291.39 MHz**, unchanged; not timing-closed.
  Peak memory 2.0 GB.
  - conv1 instance: DSP 78 → **154**, LUT 10,518 → **20,787**,
    FF 6,719 → 9,384.
  - Totals: LUT 278,781 (21.4%), FF 453,067 (17.4%), DSP 1,094
    (12.1%), BRAM_18K 198 (HLS count), URAM 0. Within the prediction.
- **Cosim:** 3 tiles **PASS 3/3**, latency 735,267; 4 tiles **PASS
  4/4**, latency 772,139. (43 and 46 min each, vs ~25 min for run 22.)
- **Interval: 36,872 cycles/tile** = the load stage (27,651 + 9,219 =
  36,870) + 2, as predicted. 8,136.3 tiles/s at 300 MHz; 1.01x run
  22, 14.83x run 12, 2.91x CPU, 0.167x GPU.
- **Stage times now:** load 36,870; conv5 21,511; conv4 19,981; conv3
  19,225; conv2 18,865; conv1 18,721. The load stage is the only one
  above 30,000.

## Run 24 (`pcam_24_load8`) — prediction, committed before csynth

- **Change (source, load stage only):** the tile read loop is unrolled
  ×8 (`LS_READ_P`, `UNROLL factor=8`), and the tile buffer is split
  cyclically by 8 on the pixel dimension so 8 bytes are stored per
  cycle. Same addresses, byte order and tile layout; kernel arguments
  and host unchanged. cfg identical to run 23. Source SHA `6646ACC9…`.
- **Gate:** PASS 1,024/1,024 bit-exact (native csim, g++ 6.2.0).
- **What has to happen:** HLS must merge the 8 consecutive byte reads
  into one 64-bit access on the 512-bit m_axi port (automatic port
  widening). If it does not, the 8 reads queue on the single port, the
  read loop runs at II ≈ 8, and nothing improves. The csynth latency of
  the read loop shows which happened.
- **Load stage:** read 27,648 / 8 = **~3,460 cycles** (run 23: 27,651)
  + emit 9,219 = **~12.7K cycles/tile** (run 23: 36,870).
- **Interval (cosim):** bound moves to **conv5, 21,511**. Expect
  **21.5-23K cycles/tile**, about 13,000-13,900 tiles/s at 300 MHz:
  above the proposal's 10,000 if the post-route clock stays above
  ~215-230 MHz. The FIFO depths were sized when conv4 set the pace, so
  some coupling slack above 21,511 is possible.
- **Resources:** buf becomes 3 × 8 banks of 1,152 B, about +9 to +12
  BRAM_18K over the load stage's 15. LUT/FF small. DSP unchanged.
- **Timing:** est. Fmax unchanged at 291.39 MHz (conv4/conv5 limit).

## Run 24 — csynth (7.0 min, second attempt) and cosim, 3 and 4 tiles

- **csim:** Vitis csim PASS 1,024/1,024 bit-exact.
- **First csynth attempt: compiler crash.** clang segfaulted 13 s in,
  during the whole-design reflow step ("HLS 200-1715 Encountered
  problem during source synthesis"; dump `clang.exe-61923b.dmp`).
  Probes that did **not** crash:
  - the load stage synthesized on its own in five variants;
  - a byte-identical copy of the full design;
  - four full-design copies with one piece removed (no depth
    directives, no braces, no cyclic split, no unroll).
  Rerunning the unchanged component then synthesized normally, so the
  crash is recorded as transient. The original crash log was
  overwritten by the retry; only the backtrace above survives.
  The chain script then went on to cosim, because "Finished Command
  csynth_design" is printed on failure too. Its check now requires a
  report, an Fmax line and no ERROR.
- **csynth (retry):** est. Fmax **291.39 MHz**, unchanged; not
  timing-closed.
  - `LS_READ_P` "Widened" on m_axi `tiles`: one 64-bit access per
    iteration, II=1, 3,456 trips, **3,532 cycles** (was 27,651).
  - Load stage `LS_TILE` **12,755** (read 3,532 + emit 9,219).
  - `load_tile_stream` BRAM_18K 24, LUT 3,942, FF 1,262.
  - Totals: LUT 281,118 (21.6%), FF 452,797 (17.4%), DSP 1,092
    (12.1%), BRAM_18K 207 (5.1%, HLS count), URAM 0.
- **Cosim:** 3 tiles **PASS 3/3**, latency 702,003; 4 tiles **PASS
  4/4**, latency 728,524 (43 and 46 min).
- **Interval: 26,521 cycles/tile.** 11,311.8 tiles/s at 300 MHz; 1.39x
  run 23, 20.61x run 12, 4.04x CPU, 0.233x GPU. One-tile call ≈
  648,961 cycles (2,163 µs at 300 MHz), weight load included.
- **Prediction missed by ~3.5-5K.** csynth stage times: conv5 21,511,
  conv4 19,981, conv3 19,225, conv2 18,865, conv1 18,721, load
  12,755. The measured 26,521 is 5,010 above the slowest and equals
  none of them, unlike runs 20-23 (each within +9 of one stage). The
  cosim log has no per-stage stall data. Candidates, not tested:
  - FIFO depths s_x2..s_x5 were auto-sized in run 19 at a 60K pace;
    with every stage now near 19-21K, back-pressure between
    neighbours may add stall cycles;
  - m_axi read stalls on the 64-bit reads in the cosim memory model.
- **Against the proposal:** 26,521 < 30,000, so ≥10,000 tiles/s holds
  at any clock ≥ **265.2 MHz** (10,000 × 26,521). Est. Fmax is
  291.39 MHz and not timing-closed; only a v++ link on OCT gives the
  real clock.

## Run 25 (`pcam_25_oc2_conv5`) — prediction, committed before csynth

- **Change (source, one line):** conv5 `OC_UNROLL` 1 -> 2
  (`conv3x3_stream<CONV4_OUT, CONV5_OUT, H5, H5, 16, 2>`). Clone of
  run 24; cfg identical. Source SHA `4DAC0849…`.
- **Gate:** PASS 1,024/1,024 bit-exact (native csim).
- **conv5 stage:** J = 64 × 4 = 256; (6+1)(1 + 6 × 256) = **10,759**
  (run 24: 21,511). The slowest csynth stage becomes conv4, 19,981.
- **Interval (cosim):** run 24 measured 26,521, 5,010 above conv5 for
  an unidentified reason. This run also tests that:
  - if the excess comes from conv5 or its neighbours, expect
    **~20-23K** (near conv4);
  - if it comes from elsewhere (load reads, FIFO coupling upstream),
    the interval barely moves from ~26.5K.
- **Resources:** conv5 roughly doubles, as conv4 did in run 21: DSP
  87 -> ~170, LUT 18.3K -> ~33K, FF 15.9K -> ~38K. Totals about LUT
  ~296K (22.7%), FF ~475K (18.2%), DSP ~1,175 (13.0%).
- **Timing:** conv5 already has -1.00 ns slack at the 300 MHz target;
  est. Fmax expected unchanged at 291.39 MHz, with some risk it drops.

## Run 25 — csynth (10.6 min) and cosim, 3 and 4 tiles

- **csim:** Vitis csim PASS 1,024/1,024 bit-exact.
- **csynth:** est. Fmax **291.39 MHz**, unchanged; not timing-closed.
  Peak memory 2.0 GB.
  - conv5 instance: DSP 87 → **172**, LUT 18,341 → **32,569**,
    FF 15,891 → 37,985. As predicted.
  - Totals: LUT 296,669 (22.8%), FF 474,891 (18.2%), DSP 1,177
    (13.0%), BRAM_18K 207 (HLS count), URAM 0.
- **Cosim:** 3 tiles **PASS 3/3**, latency 698,934; 4 tiles **PASS
  4/4**, latency 725,444. (36 and 77 min; the simulator ran at about a
  quarter of one core for most of the 4-tile run.)
- **Interval: 26,510 cycles/tile**, 11 better than run 24. 11,316.5
  tiles/s at 300 MHz. One-tile call ≈ 645,914 cycles (2,153 µs).
- **Outcome: the second case of the prediction.** Halving conv5 did
  not move the interval, so run 24's excess does not come from conv5
  or the head. csynth stage times are now conv4 19,981, conv3 19,225,
  conv2 18,865, conv1 18,721, load 12,755, conv5 10,759; the measured
  26,510 is 6,529 above the slowest. Remaining candidates, not tested:
  the load stage's m_axi reads under cosim (the 64-bit reads come in
  short bursts), and FIFO back-pressure between load and conv4 (depths
  from run 19). More conv unrolling will not help until this is found.

## Run 26 (`pcam_26_wload8`) — prediction, committed before csynth

- **Change (source, weight copy only):** `LOAD_CONV_W` becomes one
  flat loop over the same byte addresses, `UNROLL factor=8`, with the
  element index recovered as `[p / (CIN*9)][(p / 9) % CIN][(p % 9) / 3]
  [p % 3]`. Same addresses, same destination element for every byte;
  kernel arguments and host unchanged. Clone of run 25; cfg identical.
  Source SHA `D758569F…`.
- **Gate:** PASS 1,024/1,024 bit-exact (native csim).
- **Why it can work:** every conv block in `w_blob` starts on an 8-byte
  boundary (0, 432, 5,040, 23,472, 60,336) and is a multiple of 8
  long, so HLS can widen the reads to 64 bits as in run 24. 8
  consecutive bytes always hit 8 different (kh, kw) taps, which the
  conv stages already need in separate banks, so the 8 stores should
  not conflict.
- **Weight copy (csynth):** conv loops 508 + 4,684 + 18,508 + 36,940 +
  73,805 = **134,445 cycles** (run 24/25) -> 54 + 576 + 2,304 + 4,608 +
  9,216 iterations + ~75 pipeline depth each = **~17.1K**. Params and
  FC (~2K) unchanged.
- **Latency:** one-tile call 645,914 -> **~528.6K cycles** (~1,762 µs
  at 300 MHz), a ~117K-cycle drop in the fixed term. It shows as the
  same drop in both cosim totals.
- **Interval:** unchanged, **~26,510**; weights load once per call.
- **Resources:** a few K LUT for the per-copy index arithmetic and wider
  write muxes; DSP and BRAM unchanged.
- **Risks:** reads not widened (loop stays ~134K), or store conflicts
  / divider depth giving II > 1 on the copy loops. Both show in the
  csynth loop table.

## Run 26 — csynth (11.9 min): regression; cosim stopped, reverted

- **csim:** Vitis csim PASS 1,024/1,024 bit-exact (68 min wall; the
  machine ran csim at ~1/4 speed for most of it).
- **csynth:** est. Fmax **291.39 MHz**; not timing-closed. Peak memory
  4.2 GB (run 25: 2.0).
  - Reads: every copy loop reports "Widened" on `w_blob`.
  - Copy loops (run 25 -> run 26, cycles): conv1 508 -> **128** (II 1);
    conv2 4,684 -> **71,424** (not pipelined, 576 × 124); conv3 18,508
    -> 18,507 (**II 8**); conv4 36,940 -> 36,939 (**II 8**); conv5 73,805
    -> 73,803 (**II 8**). Total **134,445 -> 200,801**.
  - Totals: LUT 296,669 -> **439,803 (33.7%)**, FF 474,891 -> 542,262
    (20.8%), DSP 1,177 -> 1,225 (13.6%), BRAM_18K 207, URAM 0.
- **Why the prediction failed (likely cause, not confirmed):** the
  arrays are banked by (kh, kw) as assumed — run 25's storage report
  lists them split on all four indices (conv2: 576 memories of 8
  words; conv5: 132 BRAM_18K). But each unrolled copy's bank is chosen
  by `p % 9` at run time, so HLS cannot prove the 8 stores go to
  different banks and serialises them (II 8). The per-copy `/ 9`,
  `% CIN` index logic and the 9-way write muxes cost the LUTs.
  (Corrected 2026-12-02; the first version of this note said the
  arrays were not banked by (kh, kw).) The tile stages are untouched, so the interval would equal run
  25's.
- **Decision (user):** stop the cosims (3-tile run killed at ~18:45),
  log csynth only, revert the source to run 25 (SHA `4DAC0849…`).
  Run 27's FIFO-sizing cosim runs on run 25's RTL instead.

## Run 27 step 1 — cosim automatic FIFO sizing, 4 tiles, on run 25's RTL

- **Run:** `cosim.enable_fifo_sizing=true` + dataflow profiling, 4
  tiles, on `pcam_25_oc2_conv5` (source reverted to run 25, SHA
  `4DAC0849…`; run 26's tile stages are identical). 59 min. **PASS 4/4
  bit-exact.** Outputs: `reports/run27_fifosizing/`.
- **Tool result:** "total executing time improved from 725,444 to
  713,619 cycles", **−11,825** over 4 tiles. The tool assumes the
  testbench never blocks.
- **Suggested minimum depths vs current:** s_x1 4,633 (have 9,216);
  **s_x2 49 (have 3)**; s_x3 25 (have 41); s_x4 14 (14); s_x5 3 (3);
  every s_c* and scalar channel 2 (2). s_x2 (pool1 → conv2) is reported
  as "always blocks its consumer and producer in pairs".
- **Reading:** only s_x2 is undersized. Its depth 3 came from the run 18
  sizing at a 60K-cycle pace. The saving is at most 11,825 / 4 ≈ 2,956
  per tile if all of it is interval, so FIFO coupling explains at most
  about half of the 6,529-cycle excess over conv4's stage time.

## Run 27 (`pcam_27_fifo_x2`) — prediction, committed before csynth

- **Change (cfg only, one directive):** `syn.directive.stream=run_tiles
  s_x2 depth=49` (was 3), the FIFO-sizing suggestion. The other
  suggestions are at or below the current depths and are left as they
  are. Clone of run 25; source identical to run 25 (SHA `4DAC0849…`),
  so run 25's gate and csim stand (csim does not model stream depth).
- **Interval (cosim):** **23.5-26.5K cycles/tile**. Best case ~23.6K
  (all of the 11,825 saving in the interval; ~12,700 tiles/s at 300
  MHz). If part of the saving is in the first-tile fill, less. The
  remaining excess over conv4 (19,981) is not explained by FIFO depths.
- **Resources:** s_x2 is 128 b × 49: SRL/LUTRAM (~0.5-1.5K LUT) or 1-2
  BRAM_18K. Everything else = run 25.
- **Timing:** unchanged (291.39 MHz est.); FIFOs are not on the conv4/5
  critical path.

## Run 27 — csynth (5.9 min) and cosim, 3 and 4 tiles

- **csim:** Vitis csim PASS 1,024/1,024 bit-exact.
- **csynth:** est. Fmax **291.39 MHz**, unchanged; not timing-closed.
  Totals: LUT 296,902 (22.8%, +233), FF 475,292 (18.2%), DSP 1,177
  (13.0%), BRAM_18K 207 (HLS count), URAM 0.
- **Cosim:** 3 tiles **PASS 3/3**, latency 689,034; 4 tiles **PASS
  4/4**, latency **713,619** — exactly the FIFO-sizing tool's figure.
- **Interval: 24,585 cycles/tile** (run 25: 26,510; −1,925). 12,202.6
  tiles/s at 300 MHz; 1.08x run 25, 22.24x run 12, 4.36x CPU, 0.251x
  GPU. One-tile call ≈ 639,864 cycles (2,133 µs).
- **Within the prediction** (23.5-26.5K). The saving split ~2/3 into
  the interval (−1,925 × 4 = −7,700) and ~1/3 into fixed cost.
- **Against the proposal:** 10,000 tiles/s needs a clock ≥ 245.9 MHz.
- **Still open:** 4,604 cycles above conv4's 19,981. FIFO depths are
  no longer the limit (all ≥ the tool's minimum). Next: an xsim probe
  logging every inter-stage FIFO's full/empty flags to find the stage
  that waits.

## Run 27 — stall probes: the load stage's memory reads set the interval

Two xsim re-runs of the compiled cosim with a `--debug typical`
snapshot, logging chosen signals to VCD (scripts and results in
`reports/run27_probe/`). No design change.

- **FIFO flags (all 10 inter-stage FIFOs, 4 tiles):** in steady state
  no FIFO is ever full, so no stage is held back by a later one.
  s_x1 (load → conv1) is empty 20% of the time, and the downstream
  s_x* FIFOs 20-26%: the chain is source-limited. The design probed
  was the FIFO-sized RTL (713,619 cycles = run 27).
- **Bus (m_axi gmem read channel, sampled every clock):**
  - All 147,984 read requests are **single-beat** (ARLEN+1 = 1): no
    bursts reach the bus, despite the "Inferred" bursts in the csynth
    report.
  - Request → data latency is 65 cycles (m_axi latency 64), and reads
    complete one per **4.44 cycles**: the default 16 outstanding reads
    over a 65-cycle latency.
  - Tile reads: 3,456 requests of 8 bytes, **15,346 cycles per tile**
    (csynth: 3,532). Load stage = 15,346 + emit 9,219 = 24,565 ≈ the
    measured interval 24,585.
  - Weights + params + tile 0: 137,616 requests, mostly 1 byte,
    **612,558 cycles** (csynth: ~136K). This is ~95% of the one-tile
    latency.
- **Conclusion:** the excess over csynth stage times since run 24 is
  the read rate of the m_axi port, not a conv stage or FIFO coupling.

## Run 28 (`pcam_28_rd_outst64`) — prediction, committed before csynth

- **Change (cfg only, one setting):** `num_read_outstanding=64` on the
  gmem m_axi bundle (added to all four `syn.directive.interface` lines,
  which share the bundle; default 16). Clone of run 27; source
  identical (SHA `4DAC0849…`), so run 25's gate and csim stand.
- **Mechanism:** 64 reads in flight over a 65-cycle latency allows ~1
  request per cycle instead of 1 per 4.44.
- **Tile read:** 15,346 → **~3.5K cycles**; load stage ~12.8K. The
  bound moves to conv4 (19,981). **Interval ~20.0-20.5K** cycles/tile
  (~14,600-15,000 tiles/s at 300 MHz).
- **Weight load:** ~612K → **~140K cycles**; one-tile call ~640K →
  **~170-180K cycles (~570-600 µs)**.
- **Resources:** m_axi read data buffer grows with outstanding ×
  burst length: up to ~+60 BRAM_18K (5.1% → ~6.6%); small LUT/FF.
- **Timing:** unchanged expected (291.39 MHz est.).
- **Risks:** the cosim AXI model may cap outstanding reads lower; the
  bus probe can be rerun to check the achieved read rate.

## Run 28 — csynth (5.3 min) and cosim, 3 and 4 tiles

- **csim:** Vitis csim PASS 1,024/1,024 bit-exact.
- **csynth:** est. Fmax **291.39 MHz**; not timing-closed. LUT 296,904
  (+2), FF 475,295 (+3), DSP 1,177, BRAM_18K 207 (m_axi adapter still
  30: no BRAM cost, unlike the ~+60 predicted), URAM 0.
- **Cosim:** 3 tiles **PASS 3/3**, latency 222,029; 4 tiles **PASS
  4/4**, latency 242,016. (15 and 17 min: the shorter runs simulate
  far fewer cycles.)
- **Interval: 19,987 cycles/tile** = conv4 (19,981) + 6, as predicted
  (20.0-20.5K). 15,009.8 tiles/s at 300 MHz; 1.23x run 27, 27.35x run
  12, 5.36x CPU, 0.309x GPU; 498.0 GMAC/s.
- **Latency:** one-tile call ≈ 182,055 cycles (**≈607 µs**), was
  639,864 (2,133 µs). A little above the 170-180K predicted.
- **Against the proposal:** 10,000 tiles/s needs a clock ≥ 199.9 MHz.
- **Next limit:** conv4, with conv3 (19,225), conv2 (18,865) and conv1
  (18,721) within 7%. Further throughput needs all four halved; the
  load stage (~12.8K) would then be next.

## Run 28 — OCT v++ link (2026-12-03): 155 MHz achieved

- Linked on the OCT build VM (Vitis 2023.2, platform
  `xilinx_u280_gen3x16_xdma_1_202211_1`), 6 h 57 min, 0 errors.
  **Timing failed at 300 MHz; v++ scaled the kernel clock to 155 MHz.**
  WNS -3.115 ns, 238,303 failing endpoints (DSE_LOG, Hardware handoff).
- Worst path: conv4 `SC_STEP` pipeline control register -> clock enable
  of a `c4w` weight-bank output register. 6.07 ns, 91% routing, 4 logic
  levels. Reading (one path seen): the pipeline's global stall enable
  fans out to every partitioned weight bank's read register.
- Post-route kernel: LUT 108,320, FF 135,457, BRAM 114, DSP 2,021. SLR0
  LUT 32%; not congestion.
- At 155 MHz: ~7,755 tiles/s predicted (below the 10,000 target).

## Run 29 (`pcam_29_frp`) — prediction, committed before csynth

- **Change (cfg only, one setting):** `style=frp` added to the existing
  `syn.directive.pipeline=location=conv3x3_stream/SC_STEP II=1` line
  (all five conv stages share the template). Clone of run 28; source
  identical (SHA `4DAC0849…`), so the gate and full split stand.
- **Mechanism:** a free-running pipeline (frp) runs its stages without
  the global stall enable; stalls are absorbed by skid buffers at the
  loop's stream ports. This removes the high-fanout enable seen on the
  run 28 worst path.
- **What csynth can show:** HLS confirms frp per SC_STEP loop (log);
  whether the `c4w` bank read enables in conv4's RTL still include the
  stall term (check `ce0` drivers). csynth's Fmax estimate is not
  expected to move much (it does not model this routing); the real test
  is the next OCT link.
- **Cycles:** interval stays ~19,987 (frp does not change II or trip
  counts); possibly a few cycles of extra pipeline depth per row/tile.
- **Resources:** more FF/LUT for skid buffers and the frp control
  (sized by pipeline depth × stream port width); small vs. run 28.
- **Risks:** HLS may refuse frp for this loop (falls back to stp with a
  warning) — stop if so. The enable may still fan out to memory CE
  pins (HLS-generated memories may keep a CE driven by the valid
  chain); the RTL check tells. Bit-exact must hold in cosim.

## Run 29 — csynth (6.0 min): frp not applied; stopped

- csim 1,024/1,024 PASS (source unchanged). csynth OK; the cfg line was
  applied (HLS 200-1465, cfg line 16), but **no conv `SC_STEP` pipeline
  became free-running**: in conv4's RTL
  (`conv3x3_stream_64_64_12_12_16_2_Pipeline_SC_TILE_SC_ROW_SC_STEP.v`)
  `c4w_38_ce0` is still `ap_enable_reg_pp0_iter1 & ap_CS_fsm_pp0_stage0
  & !ap_block_pp0_stage0_11001`, i.e. gated by the stall, as in run 28
  (`iter2 & !ap_block_pp0_stage0_11001`). The only
  `pcam_infer_frp_pipeline_valid` user is `head_stream_Pipeline_HS_SUM`,
  which was already frp in run 28 (HLS chose it there automatically).
  HLS printed no warning that the style was dropped.
- Side effects anyway: est. Fmax 291.39 -> 269.54 MHz; per-module slack
  conv3 +0.01 -> -0.38, conv5 -1.00 -> -1.28 ns; LUT/FF within 0.3%.
- Cosim stopped (stop rule: frp not applied). Cause of the dropped style
  not established; candidates: the directive targets `SC_STEP`, but HLS
  pipelines the flattened `SC_TILE_SC_ROW_SC_STEP` loop; or frp's
  restrictions on loops with blocking stream reads. Unverified.

## Run 29, second attempt — frp as a source pragma (user: reuse run 29) — prediction, committed before csynth

- **Change:** the `SC_STEP` pipeline moves from the cfg into the source:
  `#pragma HLS PIPELINE II=1 style=frp` inside `SC_STEP`; the
  `syn.directive.pipeline=...` line is deleted from run 29's three cfgs
  (a cfg directive would override the pragma). Versus run 28: same loop,
  same II, plus `style=frp`. Source SHA-256 `54685426…`. Run 28's `.xo`
  embeds the previous source (`4DAC0849…`) and is unaffected; rebuilding
  run 28's component from `src/` now would pick up this pragma.
- **Gate:** csim 1,024 tiles (source changed). Full 32,768 split before
  any export.
- **Expected:** if frp takes, conv `c4w_*_ce0` in RTL no longer contains
  `ap_block_pp0_stage0_11001`, an frp valid/skid structure appears in the
  five conv pipelines, FF/LUT rise somewhat, interval ~19,987 (II
  unchanged). If HLS drops the style again (likely cause: the
  SC_TILE/SC_ROW/SC_STEP flattening), stop and report; the next single
  change would be `loop_flatten off` on SC_ROW.

## Run 29, second attempt — csynth crashed (front end)

- csim 1,024/1,024 PASS with the pragma source (SHA `54685426…`).
- csynth: `ERROR: [HLS 200-1715] Encountered problem during source
  synthesis` / `ERROR: Pre-synthesis failed` after 11 s. The HLS clang
  (`clang-3.9-csynth`, clang 7.0.0) crashed: `clang frontend command
  failed due to signal`, crash dump, no source location. Archived
  `run29b_frp_pragma_synth.log`, `run29b_frp_pragma_clang_crash.log`.
- Not established whether `style=frp` or the pragma placement triggers
  it. Stopped (stop rule: csynth fails). `src/pcam_infer.cpp` still
  carries the pragma, so it does not synthesize as committed in 0087b03.

## Run 28 on the U280 (OCT, 2026-12-05 to 12-07) — kernel hangs on the card; hw_emu (-g) passes

Hardware: `pcam_infer.xclbin` (SHA-256 `42383cc2…40398`, from run 28 `.xo`
`055510029…dddd`), DATA_CLK 155 MHz, shell `xilinx_u280_gen3x16_xdma_base_1`,
XRT 2.16.204. Logs stay on OCT under `/proj/.../pcam_oct/results/`
(not yet copied back).

- **pc171:** fresh-load test (8,192 tiles/call) — run not COMPLETED in
  600 s (`ert_cmd_state 8`). 1 tile, 30 s timeout — same. dmesg: KDS
  "1 outstanding command on CU(0)" for the whole timeout; firewall
  `0x0 (GOOD)`; DMA h2c only, c2h 0.
- **pc172 (second card):** 1 tile hangs the same way. `xbutil validate`
  PASSES (verify kernel, DMA ~11.4 GB/s, iops, mem-bw incl. HBM), so card,
  XRT, ERT and HBM path work; the fault is specific to this `.xclbin`.
- **Routed timing:** WHS +0.006 ns, THS 0 (hold met). WNS −3.115 ns is
  against 300 MHz; the 155 MHz scaling covers it. Not a timing cause.
- **xclbin IP_LAYOUT:** `AP_CTRL_CHAIN`, interrupt enabled, base 0x800000,
  as expected.
- **Register probe** (`phase3_cloud/host/regprobe.cpp`, xrt::ip, no
  scheduler), pc172, 1 tile: ctrl `0x04 IDLE` before; all four 64-bit
  args and n_tiles read back correctly; after ap_start ctrl = `0x01 START`
  for 10 s (12.9 M reads), never DONE/READY, ISR 0; scores buffer still
  holds the sentinel (not written). **The kernel starts and never
  finishes.** Not an XRT/ERT problem.
- **hw_emu** (same `.xo` and `link.cfg`, `v++ -t hw_emu`, 7.5 min link),
  1 tile: m_axi_gmem RD = 8,601.125 KB, WR = 0.125 KB, and both flat from
  emulation time ≤4.455 ms to 5.673 ms (≥1.2 ms ≈ 365 k cycles at the
  emulated 300 MHz) with no completion. One tile is ~180 k cycles of
  compute, so this looked like the hang reproducing in emulation.
  **Corrected (waveform rerun, `-g` build, 2026-12-08):** with the
  counters still frozen at the same values, the host printed
  `PASS: 1/1 tiles bit-exact against the golden model` at emulation time
  ~11.93 ms (wall 90 min 44 s). In this run the kernel completed, late
  and correctly. The earlier non-`-g` emulation of the same `.xclbin`
  ran 2 h 40 min wall without completing before it was stopped (no
  counters in that build, so its emulation time is unknown).
  - RD 8.6 MB vs ~167 KB of data needed (weights 134,320 + params 5,192
    + tile 27,648 B): consistent with LOAD_WEIGHTS reading `w_blob` one
    int8 per 64-byte beat (134,320 × 64 B ≈ 8,395 KB) — no burst
    inference on the weight load. A throughput issue, separate from the
    hang.
  - WR 128 B: the only kernel output is `scores` (8 B for one tile), so
    the score write appears to have been issued by ~4.45 ms emulation
    time, yet completion was seen only at ~11.9 ms. What fills the
    ~7.5 ms between (≈2.2 M cycles) is the open question; the waveform
    from the passing `-g` run should show it.
- Run 27 `.xo` exported for an emulation comparison (export only, 16 min
  51 s): `phase3_cloud/xo/pcam_27_fifo_x2/pcam_infer.xo`, 10,100,723 B,
  SHA-256 `60a13b30…78625b389`. kernel.xml ports/args/protocol identical
  to run 28; RTL `NUM_READ_OUTSTANDING(16)` vs run 28's `(64)`. Its
  embedded kernel source is today's `src/` (with the run 29 pragma); the
  RTL is run 27's synthesis.
- Cosim (runs 28, 3 and 4 tiles) passed with the same RTL; it does not
  model the platform interconnect.
- **Register probe, `n_tiles = 0`** (pc172, 2026-12-08): ctrl `0x01 START`
  for 30 s (38.7 M reads), never DONE, ISR 0. With zero tiles the kernel
  only runs LOAD_WEIGHTS and an empty DATAFLOW region, so on the card the
  stall is in (or before the end of) the weight load, not in the tile
  pipeline. In hw_emu the same `.xclbin` design completes the weight
  load (RD 8.6 MB) and the tile, bit-exact. Even at one 64-byte beat
  per weight byte, 134,320 serial reads at ~1 µs each would take ~0.13 s,
  so 30 s is not slowness.

## Run 27 — OCT v++ link (2026-12-08): 224.7 MHz achieved

- Purpose: test whether run 28's `num_read_outstanding=64` causes the
  on-card hang (run 27 = run 28 with the default 16).
- Linked on the OCT build VM (Vitis 2023.2, same command and `link.cfg`
  as run 28), 3 h 30 min. `.xo` SHA-256 `60a13b30…78625b389` (matches the
  export). `.xclbin` 55,369,864 B, SHA-256 `03bd7879…469458fa`, UUID
  `9bcfd2d6-2596-72b6-67d7-40c9781c92cb`; stored at
  `/proj/octfpga-PG0/timtran/pcam_oct/link27/` with `link.log`.
- **Timing failed at 300 MHz; v++ scaled the kernel clock to 224.7 MHz**
  (AUTO-FREQ-SCALING-04; run 28: 155 MHz). HBM clock stays 450 MHz.
  Worst path and WNS not yet read from the routed report.
- If it runs: 224.7 MHz / 24,585 cycles (run 27 cosim interval) ≈ 9,140
  tiles/s — arithmetic, not measured.
- **Register probe, `n_tiles = 0`** (pc172, 2026-12-08, after hot reset
  and `xbutil program`, UUID `9bcfd2d6…` loaded): device addresses
  w 0x0, p 0x21000, tiles 0x23000, scores 0x2a000 (bank 0); p/tiles/
  scores read back correctly (w is 0x0). ctrl `0x01 START` for 30 s
  (39.7 M reads), never DONE, ISR 0. **Same hang as run 28.**
- **Conclusion:** `num_read_outstanding=64` is not the cause of the
  hang; run 27 (default 16) stops in the same place. Run 28's on-card
  failure is therefore not specific to run 28. Remaining candidates
  (none tested): the byte-wise LOAD_WEIGHTS reads on the real HBM path,
  or something common to every linked design so far.

## Run 12 — OCT v++ link requested (2026-12-08, user: baseline hardware from the array-based design)

- Run 12 (`pcam_12_oc_conv2_part`) is the fastest array-based design
  (546,658 cycles/tile, csynth) and the first fallback in the Hardware
  handoff. Its `.xo` already exists (exported 2026-11-30, package step
  only), so no new export: `phase3_cloud/xo/pcam_12_oc_conv2_part/pcam_infer.xo`,
  9,589,303 B, SHA-256 `c7c07d85…5111975393`; full split bit-exact
  (C level). Never linked for hardware before; hw_emu passed (emu12).
- Run 12 has the same LOAD_WEIGHTS code (byte-wise `w_blob` reads,
  source 5b5ab64 lines 281-310) as runs 27/28. So the link is also a
  diagnostic: if run 12 hangs at `n_tiles = 0` too, the cause is common
  to every design (weight load, interface or platform); if it runs, the
  hang is specific to the DATAFLOW designs.
- **Link result (2026-12-08):** 3 h 4 min 57 s, same command and
  `link.cfg` as runs 27/28. Linked `.xo` SHA-256 `c7c07d85…5111975393`
  (= the export). `.xclbin` SHA-256 `185614ed…db2269a6`, UUID
  `b857975c-d43d-8c52-f7d9-f5d6bd4b6867`; stored at
  `/proj/octfpga-PG0/timtran/pcam_oct/link12/` with `link.log`.
  **Kernel clock achieved 278 MHz** (requested 300; `xclbinutil`
  "Achieved Freq"); the grep of `link.log` for `AUTO-FREQ|ERROR|CRITICAL`
  printed nothing. Worst path not yet read.
- **Register probe, `n_tiles = 0`** (pc172, 2026-12-08, hot reset +
  program, UUID `b857975c…`): same device addresses as run 27. ctrl
  START -> `0x0E DONE IDLE READY` at **1.878 ms** (host poll time);
  `ap_continue` -> IDLE. **Run 12 completes the weight load on the
  card.** 1.878 ms at 278 MHz ≈ 522K cycles for 134,320 + 1,298 reads
  (≈ 3.9 cycles/read; poll-timed, approximate).
- **Consequence for runs 27/28:** the byte-wise LOAD_WEIGHTS code as
  such works on this card, path and host. The hang is specific to the
  DATAFLOW designs (their synthesized weight load, or their DATAFLOW
  region even at `n_tiles = 0`). Not yet located.
- **Register probe, `n_tiles = 1`** (pc172, same programmed `.xclbin`,
  no reset between): START -> DONE at **3.752 ms** (poll time; weight
  load + 1 tile), `ap_continue` -> IDLE. Tile 0 logits (33958, -36835),
  score -70793 = golden -70793: **1/1 bit-exact on hardware**, first
  hardware result of the project. Tile time ≈ 3.752 − 1.878 ≈ 1.9 ms
  (poll-timed; run 12 csynth 546,658 cycles / 278 MHz = 1.97 ms).
- **Fresh-load test, full split** (pc172, 2026-12-08; `xbutil reset` +
  `program`, loaded Xclbin UUID `B857975C…` confirmed by `xbutil
  examine`; `results_run12/01_fresh_load.log` on OCT): **PASS
  32,768/32,768 tiles bit-exact against the golden model, exit 0.** First
  full-split hardware result. 4 calls × 8,192 tiles, each exec
  15.365 s. kernel exec 61.46 s = **533.2 tiles/s**; run_kernel total
  530.5 tiles/s (one pass, not a stable median; timed run pending).
  1.8756 ms/tile ≈ 521K cycles at 278 MHz, 4.6% under csynth's 546,658
  (= 508.5 tiles/s predicted); difference not investigated.
- **README section 5, rest of the sequence** (pc172, 2026-12-08; logs in
  `/proj/octfpga-PG0/timtran/pcam_oct/results_run12/`, not yet in the repo):
  - `02_neg_skip`: FAIL 8/8 not written (sentinel), **exit 1** as required.
  - `03_neg_corrupt`: FAIL at tile 205, got 18326 vs corrupted golden
    18327, **exit 1** as required.
  - `04_full` (1 warm-up + 5 timed, block 8,192): every pass PASS
    32,768/32,768, exit 0. Median **kernel exec 61.4597 s = 533.16
    tiles/s**; run_kernel total 530.90 tiles/s; pass wall 528.55
    tiles/s. Per-call exec 15.3648-15.3650 s across all 24 calls.
  - `05_sweep` (exec tiles/s): n=1 247.8, n=64 523.7, n=1024 532.6,
    n=8192 533.2; all bit-exact. n=1 exec 4.035 ms = weight load +
    one tile + launch.
  - `06_fresh_load2` (reset + program again): PASS 32,768/32,768,
    exit 0, 533.16 tiles/s.
- **Run 12 is the first working hardware design.** 6 full-split passes
  bit-exact plus 1-tile and sweep calls, across two cold loads.
- **Against the references** (all measured): 533 tiles/s is 0.19× the
  FP32 CPU (2,799.6 tiles/s, `models/RESULTS.md`), 0.42× the int8-fq
  CPU (1,272.7), 0.011× the FP32 GPU (48,626.1), and 5.3% of the
  proposal's 10,000 tiles/s target.
- **Run 12 routed reports lost (2026-12-08):** a second `v++ -l -t hw`
  (same command) was started in `~/pcam_oct/link12` at 09:27, after the
  first link had finished (xclbin 07:23). It renamed the first v++ log to
  `v++_pcam_infer_161527.backup.log`, recreated `_x` (deleting the first
  link's routed utilization and timing reports), overwrote `link.log`,
  and then stopped at `create_bd` (no process left). The tested
  `.xclbin` is intact: `link12/` and `/proj/.../link12/` copies both
  SHA-256 `185614ed…db2269a6`. The first run's log still records
  AUTO-FREQ-SCALING-04: 300 -> **278.0 MHz**, total 3 h 4 min 57 s. The
  `link.log` copied to `/proj/.../link12/` is probably the second
  (aborted) run's. Routed LUT/FF/BRAM/DSP and WNS for run 12: **not
  available**; only the HLS estimate (DSE_LOG row 12).

## Run 27 monitored relink (`link27dbg`, OCT, 2026-12-09) — route failed

- Purpose: locate the on-card hang (read counts on `m_axi_gmem`,
  protocol violations) and recover routed timing/utilization, which were
  lost with the expired build VM for both run 27 and run 12.
- Same `.xo` (SHA-256 `60a13b30…78625b389`), `link.cfg` and command as
  the run 27 link, plus `--profile.data all:all:all --profile.stall
  all:all --debug.protocol all` (v++: "Default memory will be used for
  trace offload"; `trace_s2mm` inserted). First attempt (2026-12-09,
  earlier VM) lost with the VM before finishing; second attempt below.
- synth 17:12-18:00; impl 18:00-23:25, **failed in `route_design`**:
  `[Route 35-162] 18534 signals failed to route due to routing
  congestion`, `[Route 35-2] ... 19526 node overlaps`, `[Constraints
  18-1000]` (conflicted nets include conv5 `SC_STEP` pipeline, the
  LOAD_WEIGHTS loops, `gpb_U`, the debug hub), `[Common 17-39]
  route_design failed`. No `.xclbin`.
- Reading: run 27 alone routes (224.7 MHz); the added monitors, trace
  offload and protocol checker push SLR0 routing past what fits. The
  kernel was already routing-dominated (run 28 worst path 91% route).

## Run 27 counters-only relink (`link27cnt`, OCT, 2026-12-10) — lost with the build VM

- Same `.xo`, `link.cfg` and command as run 27 plus only
  `--profile.data pcam_infer:all:all:counters` (no trace, stall monitor
  or protocol checker), after the full-debug attempt failed to route.
- synth 01:00-01:37 (37 min); impl from 01:37; router rip-up-and-reroute
  global iteration 0 at 03:16:59, iteration 1 at 04:18:32 (~61 min per
  iteration). `link.log` (written straight to `/proj`) ends there; at
  13:36 the same day there was no Vivado process, no tmux server and no
  `~/pcam_oct/link27cnt` on the build VM: **the VM was replaced and the
  link lost** before routing finished. Whether it would have routed is
  unknown.
- Three monitored-link attempts of run 27 so far, no `.xclbin`: one lost
  with a VM, one route failure (congestion), this one lost with a VM.
- **Retry on a fresh VM (2026-12-10/11):** same command; synth
  13:42-14:19, impl 14:19-**21:24 failed** (v++ total 7 h 46 min). No
  `.xclbin`. Router overlap counts in `logs/link/vivado.log`: 180,812 ->
  20,321 over the first five iterations, then a restart at 157,292
  falling to 5,794 (line 5163 of the excerpt seen); routing did not
  converge to 0 before impl failed. Final error lines not yet read.
  Reading: even one counters-only AXI monitor beside run 27 in SLR0 does
  not route; run 27 alone routes (224.7 MHz, 3 h 30 min).
- **Final lines (`vivado.log` 5164-5440):** overlaps 4,492 at the last
  iteration; `[Constraints 18-1000] Routing results verification failed
  due to partially-conflicted nets` — the first ten are all conv3
  weight/parameter memories (`c3w_29_U`, `c3w_33_U`, `c3w_15_U`,
  `c3w_14_U`, `c3w_13_U` outputs, `c3b_U`); then `route_design failed`,
  `Failed runs: impl_1`. The full-debug attempt's conflicted nets were
  in conv5, LOAD_WEIGHTS and `gpb_U`. In both, the unroutable region is
  the kernel's partitioned weight/parameter banks, the same structure as
  run 28's worst timing path (`c4w` bank enables).
- **Conclusion:** monitoring run 27 on the card is not possible with the
  hardware debug flow at this placement (SLR0): any added debug IP makes
  the kernel unroutable. No further monitored links planned.

## Run 27 counters-only relink at 150 MHz (`link27c150`, OCT, 2026-12-11) — routes

- Link-only change: same run 27 `.xo` (SHA-256 `60a13b30…78625b389`),
  same `link.cfg` (HBM[0], SLR0) and `--profile.data
  pcam_infer:all:all:counters` as `link27cnt`; only `--kernel_frequency
  300` -> `--kernel_frequency 150`.
- Router: rip-up-and-reroute global iterations 0 (02:34:45), 1
  (02:50:31), 2 (02:51:32), then Phase 5 delay/skew optimisation at
  02:53:03 and Phase 6 hold fix. Previous counters-only attempt at 300
  MHz ran many iterations and failed at 4,492 overlaps.
- **v++ link completed**, total 2 h 59 min 19 s; `pcam_infer.xclbin` and
  `pcam_infer.ltx` created; `SLR0 ... verified as such in
  implementation`; POST-VPL check 0 errors. Outputs copied to
  `/proj/.../link27c150/`.
- **Clock and timing:** `xclbinutil --info`: kernel clock Frequency 150
  MHz, Achieved Freq **150 MHz** (no auto-scaling; the second clock, 500
  MHz, is the platform's). `--kernel_frequency 150` is on the recorded
  command line. Routed timing summary
  (`impl_1_hw_bb_locked_timing_summary_routed.rpt`): **WNS +0.007 ns,
  TNS 0, 0 failing of 1,222,403 endpoints; WHS +0.006 ns, THS 0, 0
  failing of 1,220,546; pulse width 0 failing** — setup and hold both
  met (first run 27 link with a known hold result).
- `.xclbin` 56,494,995 B, SHA-256
  `e7455cad5aaf87ac50e69bdb6e4c9078412ec28624d5ead478c70cb75d7b7f75`,
  UUID `eab6e0f9-36d0-0bd0-8aad-c3b4a21d8afc`. Debug IPs: 1 AXI
  Interface Monitor (`m_axi_gmem`-HBM[0]), 1 Accelerator Monitor.

### pc172 probe, n_tiles = 0 (2026-12-11 10:5x GMT)

- Hot reset, program, `regprobe --n-tiles 0 --poll-s 30`. Args read back
  (p 0x21000, tiles 0x23000, scores 0x2a000; w at 0x0). START, 38.5 M
  polls over 30 s, **ap_done never seen**, ISR 0 — **still hangs at a
  timing-clean 150 MHz**, so the hang is not a setup/hold violation and
  not clock-rate dependent (224.7 MHz build hung the same way).
- `xbutil examine -r debug-ip-status` straight after, no reset:
  - AIM `m_axi_gmem`-HBM[0]: **0 writes; 134,069 read transactions,
    8,580.096 KB** (= 64 B per transaction, one 512-bit beat each);
    **Outstanding 5**; last read address `0xfffffffffffe0bc0` (reads as
    `0x20BC0` = byte 134,080 sign-extended from bit 17 — inside the FC
    weights, 134,064-134,319); last read data `0xc9da4217262a47f3`.
  - Accelerator Monitor: Starts 1, Ends 0, execution 0x10ddcf665 =
    4,527,551,077 cycles = 30.18 s at 150 MHz (matches the poll window).
    Stall counters 0 (stall profiling not in this link — not evidence).
- **Where it stops:** conv1-conv5 weights are 134,064 B (WOFF_FC =
  W_TOTAL - 256), each read as one single-byte transaction (csynth:
  "Widen Fail ... unaligned"). 134,069 = 134,064 + 5. So **all conv
  weights were read and the kernel stopped at the start of the FC weight
  load**, with 5 read requests outstanding that never complete (data not
  returned, or not accepted by the kernel). p_blob was never reached;
  run_tiles was never entered.
- The FC weight loop is the only w_blob access HLS widens (csynth:
  "Widened 16", 256 B from 0x20BB0, not 64 B-aligned). **But run 12 has
  the identical loop** (same pipeline, 332 cycles, II 1, depth 76,
  ~10.8 K FF, same "Widened 16" burst) **and the identical m_axi
  configuration** (8 -> 512 bit, latency 64, max burst 16, 16/16
  outstanding), and run 12 completes on the same card. The stall point
  is therefore located but not explained by that loop alone; cosim and
  hw_emu (-g) both pass this design.

- Reading so far: with the 150 MHz target the placer/router fit the
  counter monitor beside run 27; congestion at 300 MHz was partly
  timing-driven placement.

## Run 30 (`pcam_30_fcload`) — prediction, committed before csynth

- **Why:** the run 27 hardware probe above (`link27c150`, AIM counters)
  stops the kernel at the FC weight load: 8,580.096 KB read = 134,064
  beats x 64 B = exactly the conv1-conv5 weights (each a single-byte,
  non-widened read); 134,069 read transactions = those + **5 issued for
  the FC weights, none completed** (Outstanding 5). The FC loop is the
  only `w_blob` access HLS widens ("Widened 16", 256 B from 0x20BB0, not
  64 B aligned). Run 12 has the same widened loop and works, so the
  widened read is the stall point but not proven to be the cause; this
  run tests it.
- **Base:** run 27 (`pcam_27_fifo_x2`, cfg unchanged), not run 28, so the
  hardware result compares directly with the probed run 27 `.xclbin`.
  `src/pcam_infer.cpp` first restored to the run 27/28 source (SHA-256
  `4DAC0849…`, removing the run 29 frp pragma that crashed csynth).
- **Change (source, one loop):** the FC weight copy is loop-interchanged,
  `ic` outer / `oc` inner (was `oc` outer / `ic` inner). Same index
  expression, same bytes into the same `fcw[oc][ic]` entries; no
  arithmetic, quantization or layout change. Consecutive reads are now
  `FC_IN` bytes apart, so HLS should not widen them. New source SHA-256
  `3f306133…2e3ca6`.
- **Expected csim:** 1,024/1,024 (pure reorder of a copy).
- **Expected csynth:** M_AXI table: the FC `w_blob` access no longer
  "Widened" (Widen Fail or no burst); FC load loop 256 iterations, II 1,
  about the same ~330 cycles; its ~10.8 K FF should mostly go. Tile
  stages, interval (24,585), est. Fmax 291.39 MHz unchanged.
- **Expected cosim:** 3/3 and 4/4 bit-exact, interval 24,585.
- **Hardware test plan:** full 32,768 split (native) before export;
  export `.xo`; OCT link identical to `link27c150` (150 MHz, counters);
  pc172 `regprobe --n-tiles 0`, then AIM counters.
  - Fixed: `ap_done` at n_tiles 0, then n_tiles 1 and the README section
    5 sequence.
  - Not fixed but moved: reads get past the FC weights into `p_blob`
    (the LOAD_PARAMS loops are also widened, three interleaved bursts per
    loop) -> the widened-access hypothesis gains support; the next run
    would make the parameter reads non-widened.
  - Not moved (still 5 outstanding at the FC weights): widening is not
    the cause.
- **Risk:** HLS may still widen or burst the strided pattern (check the
  M_AXI table; stop if the FC access is still "Widened").

## Run 30 — csim and csynth (5.3 min): FC read no longer widened

- csim (`vitis-run --csim`, 23 min 20 s): **PASS 1,024/1,024** bit-exact.
- csynth: `Finished Command csynth_design` after 317 s; v++ then stopped
  by the watchdog (exploration-run rule; exit code non-zero by design).
- **M_AXI table:** the FC `w_blob` access (src line 504) is now **"Fail —
  Stride is incompatible" (214-230)**: no widening, no burst. Every other
  access (conv weight loads, p_blob, tiles, scores) unchanged from run 27.
- FC load pipeline `VITIS_LOOP_502_21_VITIS_LOOP_503_22`: 331 cycles
  (run 27: 332), II 1, depth 75, trip 256; **FF 896 (run 27: 10,801)**,
  LUT 2,593 (2,781).
- Totals: LUT 296,727 (run 27: 296,902), FF 465,399 (475,292), BRAM 207,
  DSP 1,177, URAM 0 — unchanged except the removed widening buffer.
  `run_tiles` and all stage modules identical to run 27. Est. Fmax
  **291.39 MHz** (unchanged; HLS 200-871 present — not timing-closed at
  300 MHz, as run 27).
- As predicted. Archived `run30_fcload_csynth.rpt`, `run30_fcload_synth.log`,
  `run30_fcload_csim.log`. Next: RTL cosim 3 and 4 tiles.

## Run 30 — cosim and full split: bit-exact, interval unchanged

- RTL cosim (`vitis-run --cosim`): **3/3 PASS** (latency 689,848 cycles,
  31-32 min) and **4/4 PASS** (714,433, 34 min 44 s). Interval =
  714,433 - 689,848 = **24,585 cycles/tile = run 27 exactly**. One-call
  latency +814 vs run 27 (713,619 -> 714,433): the 256 FC weights are
  now 256 single-byte requests instead of one widened burst.
  (First cosim pair was cut off by a session end at 06:51 and rerun;
  the first n3 report was overwritten by n4, so n3 was run a third time
  to record its latency.) Archived `run30_fcload_cosim_n{3,4}.{rpt,log}`.
- Full test split, native build with csim's compiler (g++ 6.2.0,
  `tb_native_csim.exe` SHA-256 `8B1DC31C…`), source `3F306133…`:
  **PASS 32,768/32,768**, 256 shards x 128, 1 h 17 min.
- All local gates pass. Next: export `.xo` (package only), then the OCT
  link and pc172 probe.

## Run 30 — `.xo` exported (package only, 15 min 6 s)

- `vitis-run --package` on the run 30 synthesis (no re-synthesis):
  `pcam_infer.xo` 10,075,536 B, SHA-256
  `89bb8b5b9506ddf7faa083eb044b81e9a1eb27e7383f1ffd0eb628821b997ebc`.
  Embedded `cpu_sources/pcam_infer.cpp` = run 30 source (`3f306133…`).
  Copied to `phase3_cloud/xo/pcam_30_fcload/pcam_infer.xo` (git-ignored).
- OCT plan: `/proj/.../pcam_oct/xo/pcam_infer_run30.xo`; link in
  `~/pcam_oct/link30c150` with the `link27c150` command (150 MHz,
  `--profile.data pcam_infer:all:all:counters`, same `link.cfg`), outputs
  copied to `/proj/.../link30c150/`; pc172 `regprobe --n-tiles 0` then
  `xbutil examine -r debug-ip-status`.

## Run 30 counters-only link at 150 MHz (link30c150) — routes

- OCT `v++ --link` of the run 30 `.xo` (`/proj/.../xo/pcam_infer_run30.xo`,
  SHA-256 `89bb8b5b…7ebc` re-checked on OCT = local export) with the
  `link27c150` command (`--kernel_frequency 150`,
  `--profile.data pcam_infer:all:all:counters`, same `link.cfg`).
  Completed in **2 h 48 min 49 s**; POST-VPL check 0 errors;
  `pcam_infer.xclbin` and `pcam_infer.ltx` created; outputs copied to
  `/proj/.../link30c150/`.
- Routed timing summary (`impl_1_hw_bb_locked_timing_summary_routed.rpt`):
  **WNS +0.016 ns, TNS 0, 0 failing of 1,222,203 endpoints; WHS +0.006 ns,
  THS 0, 0 failing of 1,220,346; pulse width 0 failing of 370,113** —
  setup and hold met.
- `.xclbin` 58,010,131 B, SHA-256
  `aef8c8f128c8f11add82f32d571bad3941aace312f8262b61075ae67a56586fd`.
  Kernel clock / UUID lines from `xclbinutil --info` not in the pasted
  output (pending).
- Next: pc172 `regprobe --n-tiles 0 --poll-s 30`, then
  `xbutil examine -r debug-ip-status` with no reset in between.

### pc172 probe, n_tiles = 0 — **ap_done seen (first dataflow build to finish on the card)**

- Hot reset (`--force`), `xbutil program` link30c150, `regprobe --n-tiles
  0 --poll-s 30`. xclbin UUID `9e2ffc9e-2922-dab3-bd40-be058e2fb70b`.
  Args read back (p 0x21000, tiles 0x23000, scores 0x2a000; w at 0x0).
  START at t = 1 µs, **ctrl 0x0E [DONE IDLE READY] at t = 2.210 ms**
  (2,633 polls); ISR 0; after ap_continue ctrl 0x04 [IDLE].
- `xbutil examine -r debug-ip-status` straight after, no reset:
  - AIM `m_axi_gmem`-HBM[0]: 0 writes; **134,400 read transactions,
    8,601.728 KB = 134,402 beats of 64 B; Outstanding 0**; last read
    address 0x22440 (p_blob base 0x21000 + 5,184 = the beat holding the
    last p_blob byte, 5,192 B).
  - Reading of the count (INFERENCE from the layout, not separately
    measured): 134,064 conv weight reads + 256 single-byte FC reads
    (the run 30 change) = 134,320 transactions = W_TOTAL; the remaining
    80 transactions / 82 beats are the p_blob read.
  - Accelerator Monitor: Starts 1, **Ends 1**; execution 0x50e80 =
    **331,392 cycles = 2.209 ms at 150 MHz** (matches the 2.210 ms poll;
    331,392 / 2.210 ms = 149.95 MHz, consistent with the 150 MHz kernel
    clock — `xclbinutil` frequency lines still not pasted). Stall
    counters 0 (stall profiling not in this link — not evidence).
- **Conclusion:** with the FC weight read no longer widened, the
  weight + parameter load completes and the kernel signals done. The
  run 27 hang (5 FC reads outstanding at 0x20BC0) is gone in the same
  build flow at the same clock; the widened FC read was the cause of
  that stall. Not yet shown: correctness or completion with tiles.
- Next: `regprobe --n-tiles 1`, then the README §5 sequence (fresh load,
  two negative tests, full timed run, sweep, second fresh load) into
  `results_run30/`.

### pc172, n_tiles = 1 and the README §5 sequence — **all pass (run 30 works on hardware)**

link30c150 (run 30, 150 MHz, counters-only), xclbin UUID
`9e2ffc9e-2922-dab3-bd40-be058e2fb70b`. `xbutil examine` after program:
DATA_CLK (kernel clock) **150 MHz**, KERNEL_CLK 500 MHz, hbm_aclk 450 MHz;
device HEALTHY; CU `pcam_infer_1` at 0x800000. Logs in
`/proj/.../pcam_oct/results_run30/` on OCT (not copied to the repo).

- `regprobe --n-tiles 1`: ap_done at 2.443 ms; tile 0 logits
  (33958, -36835), score -70793 = golden -70793; 1/1 match.
- Step 1-3 (hot reset `--force`, program, fresh-load test):
  **PASS 32,768/32,768 bit-exact**, exit 0. Exec 4.375583 s.
- Step 4 negative tests: `--test-skip-kernel` **FAIL 8/8 not written**
  (as intended); `--test-corrupt-golden 205` **FAIL at tile 205, got 18326
  golden 18327** (as intended).
- Step 5 full run (1 warm-up + 5 timed, block 8192): **all 6 passes
  32,768/32,768 bit-exact**. Median: kernel exec 4.375375 s =
  **7,489.2 tiles/s**; run_kernel total 4.635846 s = 7,068.4 tiles/s;
  pass wall 4.907499 s = 6,677.1 tiles/s. Exec per 8,192-tile call
  1.0938 s, spread < 0.01 ms across 24 calls.
- Step 6 sweep (exec / run_kernel total, all bit-exact): n=1 380.5 /
  348.4; n=64 5,753.1 / 5,227.0; n=1024 7,366.8 / 6,885.7; n=8192
  7,489.1 / 7,075.2 tiles/s.
- Step 7 second cold load (hot reset, program, fresh-load):
  **PASS 32,768/32,768**, exec 7,488.6 tiles/s.
- **Against the references** (measured, kernel exec median): 7,489.2
  tiles/s = **14.05× run 12** (533.16), 2.68× the FP32 CPU (2,799.6),
  5.88× the int8-fq CPU (1,272.7), 0.154× the FP32 GPU (48,626.1), and
  74.9% of the proposal's 10,000 tiles/s target.
- **Cycles per tile on the card:** 1.093856 s / 8,192 = 133.53 µs =
  20,029 cycles at 150 MHz; less the 331,392-cycle per-call weight load
  (n_tiles 0 probe) spread over 8,192 tiles (40 cycles), **~19,989
  cycles/tile**. That is below run 30's cosim interval (24,585) and
  within 2 cycles of run 28's cosim interval (19,987 = conv4 stage + 6).
  INFERENCE (not measured on the card): the HBM read path returns data
  faster than the cosim AXI model at 16 outstanding, so on hardware the
  pipeline is held by conv4, not by the tile/weight reads. The earlier
  "about 6,100 tiles/s ceiling" (cosim interval at 150 MHz) was wrong
  for this reason.
- Caveats: counters-only debug build at 150 MHz (timing met: WNS
  +0.016, WHS +0.006); the AIM/AM monitors are still in the design.

## Run 30 link at 200 MHz, no debug monitors (link30c200) — plan and prediction

- User decision (2026-12-12): push the run 30 kernel clock to 200 MHz.
- Same `.xo` (`pcam_infer_run30.xo`, `89bb8b5b…7ebc`) and `link.cfg`
  (HBM[0], SLR0) as link30c150. Changes vs link30c150:
  `--kernel_frequency 150` -> `200`, and `--profile.data` removed (the
  AIM/AM monitors were for locating the hang, which is fixed; they add
  routing load). README §3.3 command otherwise.
- Prediction (written before the link): routes at 200 MHz without
  scaling (run 27, same compute, no monitors, closed at 224.7 MHz).
  Bit-exact 32,768/32,768. Throughput, if conv4 still sets ~19,989
  cycles/tile and the per-call weight load stays ~331 K cycles: about
  200e6 / 20,029 ≈ **9,985 tiles/s** kernel exec (estimate only).

### link30c200 — link completed

- v++ link completed in **2 h 54 min 31 s**; POST-VPL check 0 errors;
  `pcam_infer.xclbin` and `.ltx` created; copied to `/proj/.../link30c200/`.
- `.xclbin` SHA-256
  `2021d6df74704f96d3085055d456b024d2f8df297683c0ec1b15f60173f23e2a`;
  `.xo` SHA-256 re-checked `89bb8b5b…7ebc` (= run 30 export).
- `xclbinutil --info`: kernel clock Frequency 200 MHz, **Achieved Freq
  200 MHz** (no scaling; 450/500 MHz are the platform's clocks). Command
  line `--kernel_frequency 200`, no `--profile` options (no monitors),
  `.xo` = `pcam_infer_run30.xo`.
- Routed timing summary: **WNS +0.016 ns, TNS 0, 0 failing of 1,209,809
  endpoints; WHS +0.006 ns, THS 0, 0 failing of 1,208,074; pulse width 0
  failing of 365,285** — setup and hold met at 200 MHz. Prediction
  (routes at 200 MHz without scaling) holds.
- Next: pc172 README §5 sequence into `results_run30c200/`.

### pc172, link30c200 README §5 sequence — **all pass, 9,980 tiles/s at 200 MHz**

`xbutil examine` after program: DATA_CLK (kernel clock) **200 MHz**,
xclbin UUID `8EB667F2-C922-E286-B089-9494FE75A093`. Logs on OCT in
`/proj/.../pcam_oct/results_run30c200/` (not copied to the repo); the
figures below are from the operator's grep of those logs.

- Fresh load (hot reset `--force`, program): **PASS 32,768/32,768**,
  exec 9,979.7 tiles/s.
- Negative tests: `--test-skip-kernel` FAIL 8/8 not written;
  `--test-corrupt-golden 205` FAIL at tile 205 (got 18326, golden 18327).
  Both fail as intended.
- Full run (1 warm-up + 5 timed, block 8192): **all 6 passes 32,768/32,768
  bit-exact**. Median **kernel exec 3.283376 s = 9,979.97 tiles/s**;
  run_kernel total 3.539463 s = 9,257.9 tiles/s; pass wall 3.799508 s =
  8,624.3 tiles/s. Exec per pass 3.283310-3.283388 s.
- Sweep (exec / run_kernel total, all bit-exact): n=1 415.1 / 372.1;
  n=64 7,269.4 / 6,474.3; n=1024 9,779.7 / 9,017.0; n=8192 9,980.1 /
  9,290.0 tiles/s.
- Second cold load: **PASS 32,768/32,768**, exec 9,979.6 tiles/s.
- **Prediction check:** predicted ~9,985 tiles/s; measured 9,979.97
  (-0.05%).
- **Against the references** (kernel exec median): **99.8% of the
  proposal's 10,000 tiles/s target**; 18.72× run 12 (533.16); 1.333×
  run 30 at 150 MHz (7,489.2; clock ratio 1.333); 3.56× the FP32 CPU
  (2,799.6); 7.84× the int8-fq CPU (1,272.7); 0.205× the FP32 GPU
  (48,626.1).
- **Cycles per tile on the card:** 0.820835 s / 8,192 × 200 MHz = 20,040
  per tile including the per-call weight load; ~20,000 after removing it
  (assuming the load is still ~331 K cycles; not re-probed at 200 MHz).
  Throughput scaled with the clock, so the per-tile cycle count is
  unchanged from 150 MHz to within 0.1%.

## Run 30 link at 250 MHz, no debug monitors (link30c250) — plan and prediction

- User decision (2026-12-12): push run 30 to 250 MHz. Same `.xo`
  (`89bb8b5b…7ebc`), `link.cfg` and command as link30c200; only
  `--kernel_frequency 200` -> `250`.
- Prediction (written before the link): **timing likely fails at 250 MHz
  and v++ scales the kernel clock down**, to near 225 MHz. Basis: run 27
  (same compute, no monitors) at a 300 MHz target was scaled to 224.7 MHz.
  Bit-exact 32,768/32,768 at whatever clock is achieved. Throughput at
  ~20,040 cycles/tile (measured at 200 MHz, incl. weight load): 250 MHz
  -> ~12,475 tiles/s; 224.7 MHz -> ~11,213 tiles/s (estimates only).

### link30c250 — routes at 250 MHz (prediction wrong)

- First attempt was started on pc172 by mistake (no `v++` there; nothing
  built; empty `link30c250` dirs left in `~` on pc172 and in `/proj`).
  Rerun on fpga-tools.
- `xclbinutil --info`: kernel clock Frequency 250 MHz, **Achieved Freq
  250 MHz** — no scaling. Command line `--kernel_frequency 250`, no
  `--profile` options, `.xo` = `pcam_infer_run30.xo`.
- Routed timing summary: WNS +0.016 ns, TNS 0, 0 failing of 1,210,150;
  WHS +0.006 ns, THS 0, 0 failing of 1,208,415; pulse width 0 failing of
  365,841. Met.
- **Prediction was wrong:** expected scaling to ~225 MHz (from run 27's
  224.7 MHz at a 300 MHz target). It closed at 250 MHz as asked.
- Note: WNS +0.016 / WHS +0.006 are identical in link30c150, link30c200
  and link30c250, so the design-wide worst path is probably not in the
  kernel clock domain (e.g. platform logic). INFERENCE; the per-clock
  section of the timing report was not checked. The kernel-clock slack
  at 250 MHz is therefore not known from this summary.
- Link elapsed time and `.xclbin` SHA-256 not in the pasted output
  (pending).
- Next: pc172 README §5 sequence into `results_run30c250/`.
- Link elapsed **3 h 28 min 59 s**; `.xclbin` SHA-256
  `b27bd0c8a9cef6c98694d3014599c742e60a42c86da4b02b619b35b49676525d`;
  `.xo` re-checked `89bb8b5b…7ebc`.

### pc172, link30c250 README §5 sequence — **all pass, 11,801 tiles/s at 250 MHz (target exceeded)**

`xbutil examine` after program: DATA_CLK (kernel clock) **250 MHz**,
xclbin UUID `2E49A57B-A4CF-B3E1-5B93-35EF456D57BE`, HEALTHY. Logs on OCT
in `/proj/.../pcam_oct/results_run30c250/` (not copied to the repo).

- Fresh load (hot reset `--force`, program): **PASS 32,768/32,768**,
  exec 11,800.1 tiles/s.
- Negative tests: `--test-skip-kernel` FAIL 8/8 not written;
  `--test-corrupt-golden 205` FAIL at tile 205 (got 18326, golden 18327).
  Both fail as intended.
- Full run (1 warm-up + 5 timed, block 8192): **all 6 passes 32,768/32,768
  bit-exact**. Median **kernel exec 2.776761 s = 11,800.80 tiles/s**
  (84.7 µs/tile); run_kernel total 3.026289 s = 10,827.8 tiles/s; pass
  wall 3.272113 s = 10,014.3 tiles/s. Exec per pass 2.776716-2.776788 s.
- Sweep (exec / run_kernel total, all bit-exact): n=1 451.1 / 410.2;
  n=64 8,356.3 / 7,435.5; n=1024 11,539.1 / 10,434.1; n=8192 11,800.6 /
  10,841.3 tiles/s.
- Second cold load: **PASS 32,768/32,768**, exec 11,799.7 tiles/s.
- **Against the references** (kernel exec median): **1.180× the
  proposal's 10,000 tiles/s target**; 22.13× run 12; 1.182× run 30 at
  200 MHz; 4.22× the FP32 CPU (2,799.6); 9.27× the int8-fq CPU (1,272.7);
  0.243× the FP32 GPU (48,626.1). End-to-end (run_kernel total, incl.
  H2D/D2H) 10,828 and whole pass incl. file reads 10,014 also exceed
  10,000.
- **Prediction check:** predicted ~12,475 tiles/s if 250 MHz held;
  measured 11,800.8 (-5.4%). The clock part of the prediction (scaling to
  ~225 MHz) was wrong, see above.
- **Cycles per tile rose with the clock:** 0.694199 s / 8,192 × 250 MHz
  = **21,185 cycles/tile** (incl. per-call weight load) vs 20,040 at
  200 MHz and 20,029 at 150 MHz (+5.7%). Throughput rose 1.182× for a
  1.25× clock. INFERENCE (not measured): the HBM side runs on its own
  450 MHz clock with a roughly fixed latency in ns, so at a faster kernel
  clock each memory access costs more kernel cycles, and the tile/weight
  reads start to limit conv4-bound overlap again. An AIM/stall probe at
  250 MHz would be needed to confirm.

## Two-node run: run 30 at 250 MHz on two U280s (plan and prediction)

- User decision (2026-12-12): scale across multiple U280s using two
  nodes (one card each). No HLS or link change: both nodes program
  link30c250 (`b27bd0c8…525d`) from `/proj`.
- Method: the existing host, unchanged, on each node, started at the same
  wall-clock second. Node A `--first 0 --n-tiles 16384`, node B
  `--first 16384 --n-tiles 16384`, each `--block 8192 --warmup 1 --reps 5`
  plus a fresh-load test. Each half is checked bit-exact, so together
  they cover all 32,768 tiles. Combined throughput = 32,768 / (slower
  node's median time). Two processes on two hosts with no shared timer:
  report it as two cards side by side, not one system.
- Prediction: each node ~11,800 tiles/s kernel exec on its half (2 calls
  of 8,192, same as one card); combined **~23,600 tiles/s kernel exec**,
  ~21,600 run_kernel total (2 × 10,828). Nodes share nothing in the timed
  region (the tiles file is read outside it), so close to 2×.

### Two-node run (pc170 + pc171, run 30 @250 MHz) — **all 32,768 tiles bit-exact, 23,590 tiles/s combined**

- Nodes pc170 and pc171: XRT 2.16.204, shell
  `xilinx_u280_gen3x16_xdma_base_1` (logic UUID 283BAB8F…A5D7), one card
  each at 0000:37:00.1. Both programmed with link30c250: DATA_CLK
  **250 MHz**, xclbin UUID `2E49A57B-A4CF-B3E1-5B93-35EF456D57BE`.
  Script `phase3_cloud/host/run_half.sh` (copied by scp; a terminal paste
  of it was garbled and not run). Logs on OCT in
  `/proj/.../pcam_oct/results_2node/{pc170_half0,pc171_half1}/`.
- **pc170, tiles 0-16,383:** fresh load PASS 16,384/16,384; full run
  (1 warm-up + 5 timed) all PASS 16,384/16,384. Median kernel exec
  1.389080 s = 11,794.9 tiles/s; run_kernel total 1.513313 s = 10,826.6;
  pass wall 1.637320 s = 10,006.6.
- **pc171, tiles 16,384-32,767:** fresh load PASS 16,384/16,384; full
  run all PASS 16,384/16,384. Median kernel exec 1.388393 s = 11,800.7
  tiles/s; run_kernel total 1.510882 s = 10,844.0; pass wall 1.632679 s
  = 10,035.0.
- **Overlap:** timed runs started at 1797119896.053 (pc170) and .039
  (pc171), 14 ms apart, and ended at .157 / .111 (+11.1 s each), so the
  two cards ran at the same time. (Node clocks assumed NTP-synced; not
  separately checked.)
- **Combined** (32,768 tiles / slower node's median time, pc170):
  **kernel exec 23,589.7 tiles/s**; run_kernel total 21,653.2; pass wall
  20,013.2. = **1.999× one card** (11,800.8), 2.36× the 10,000 tiles/s
  target, 44.2× run 12, 8.43× FP32 CPU, 18.5× int8-fq CPU, 0.485× FP32
  GPU. Prediction ~23,600 kernel exec / ~21,600 run_kernel total: met.
- Caveat for the report: two independent host processes on two nodes,
  each timing its own half; the combined figure is two cards side by
  side, not one host driving two cards. Negative tests and the sweep were
  not rerun on the two nodes.
