# Design summary — PCam INT8 CNN on Alveo U280 (Vitis HLS 2023.2)

One row per synthesis run. Detail: `DSE_LOG.md` (per-run notes) and
`DATAFLOW_NOTES.md` (runs 13 on).

**No run is timing-closed** (every report has HLS 200-871). Throughput,
latency and MAC/s are at the 300 MHz target clock and are HLS/cosim
figures for a design that has never been placed or routed.

## Runs

Util = LUT / FF / BRAM_18K / DSP / URAM, % of the U280.
Fmax = HLS estimate (MHz).
Cycles/tile: runs 00-12 = csynth tile latency; 18-28 = interval measured
in RTL cosim.
Speedup = FPGA tiles/s ÷ FP32 PyTorch tiles/s at the best batch size.

| Run | What changed | Directives / pragmas | Util % (LUT/FF/BRAM/DSP/URAM) | Fmax | Cycles/tile | Tiles/s | Latency | GMAC/s | vs CPU | vs GPU | Status |
|---|---|---|---|---|---:|---:|---:|---:|---:|---:|---|
| 00 | Baseline C++ (array per layer), no directives | none | 4.9 / 10.6 / 7.2 / 0.8 / 0.0 | 356 | 31,549,338 | 9.5 | 105,164 µs | 0.32 | 0.00x | 0.000x | ok |
| 01 | Padded conv inputs (removes border branch) | none | 4.7 / 10.5 / 7.4 / 0.3 / 0.0 | 356 | 31,770,498 | 9.4 | 105,902 µs | 0.31 | 0.00x | 0.000x | ok |
| 02 | Unroll 3x3 kernel loops | unroll KH, KW | – | – | – | – | – | – | – | – | did not finish (45+ min) |
| 03 | + pipeline input-channel loop | + pipeline CONV_IC II=1 | 5.3 / 10.6 / 8.1 / 0.3 / 0.0 | 356 | 13,716,378 | 21.9 | 45,721 µs | 0.73 | 0.01x | 0.000x | ok |
| 04 | + stop column-loop flattening | + loop_flatten CONV_COL off | 4.9 / 10.6 / 8.1 / 0.3 / 0.0 | 356 | 8,412,210 | 35.7 | 28,041 µs | 1.18 | 0.01x | 0.001x | ok |
| 05 | + unroll input channels x4 | + unroll CONV_IC factor=4 | 7.1 / 11.0 / 10.1 / 1.1 / 0.0 | 356 | 3,325,170 | 90.2 | 11,084 µs | 2.99 | 0.03x | 0.002x | ok |
| 06 | Input-channel unroll 4 -> 16 | unroll CONV_IC factor=16 | 17.4 / 13.0 / 12.0 / 3.8 / 0.0 | 356 | 1,533,362 | 195.6 | 5,111 µs | 6.49 | 0.07x | 0.004x | ok |
| 07 | Input-channel unroll 16 -> 32 | unroll CONV_IC factor=32 | 32.4 / 16.1 / 8.7 / 6.5 / 0.0 | 356 | 762,930 | 393.2 | 2,543 µs | 13.05 | 0.14x | 0.008x | ok |
| 08 | Export of run 06 (.xo), no design change | = 06 | – | – | = 06 | – | – | – | – | – | export only |
| 09 | Per-layer input-channel unroll (in source) | pragma UNROLL factor=IC_UNROLL (per layer) | 16.3 / 12.3 / 12.2 / 4.7 / 0.0 | 356 | 752,946 | 398.4 | 2,510 µs | 13.22 | 0.14x | 0.008x | ok |
| 10 | Large arrays moved to URAM | + bind_storage impl=uram (6 arrays) | 16.3 / 12.4 / 8.6 / 4.7 / 13.1 | 356 | 756,242 | 396.7 | 2,521 µs | 13.16 | 0.14x | 0.008x | ok |
| 11 | Output-channel x4 on conv1 (invalid: II 14) | OC_UNROLL=4 conv1 (source) | 16.6 / 12.5 / 11.9 / 5.3 / 0.0 | 356 | 1,103,506 | 271.9 | 3,678 µs | 9.02 | 0.10x | 0.006x | invalid |
| 11b | Output-channel x4 on conv1 + partitions | run 09 + OC_UNROLL=4 conv1 + 5 array_partition | 16.9 / 12.5 / 12.2 / 5.3 / 0.0 | 356 | 622,738 | 481.7 | 2,076 µs | 15.98 | 0.17x | 0.010x | ok |
| 12 | Output-channel x4 on conv2 + partitions | + OC_UNROLL=4 conv2 + 5 array_partition | 19.2 / 13.1 / 12.3 / 8.0 / 0.0 | 356 | 546,658 | 548.8 | 1,822 µs | 18.21 | 0.20x | 0.011x | ok (shipped .xo) |
| 13 | Streamed DATAFLOW rewrite (10 processes) | DATAFLOW; unroll SC_KH/KW, pipeline SC_IC, no-flatten SC_COL | – | – | – | – | – | – | – | – | out of memory (84 GB, uncapped retry) |
| 14 | Each conv one flat pipelined loop | DATAFLOW; pipeline SC_STEP II=1 | 179.6 / 16.1 / 4.7 / 8.5 / 0.0 | 291 | – | – | – | – | – | – | does not fit (LUT 180%) |
| 15 | + INLINE on byte-select helpers | + pragma INLINE | – | – | – | – | – | – | – | – | compiler out of memory |
| 16 | Helpers removed, fixed byte positions | = 14 | – | – | – | – | – | – | – | – | compiler out of memory |
| 17 | Pool packing by shift-and-concatenate | = 14 | 18.1 / 15.4 / 4.7 / 8.5 / 0.0 | 291 | – | – | – | – | – | – | fits; not measured |
| 18 | m_axi depths for cosim (RTL unchanged) | + interface depth (4 ports) | 18.1 / 15.4 / 4.7 / 8.5 / 0.0 | 291 | 83,177 | 3,606.8 | 2,305 µs† | 119.66 | 1.29x | 0.074x | ok (cosim) |
| 19 | FIFO depths from cosim auto-sizing | + stream depth (5 FIFOs) | 18.1 / 15.4 / 4.9 / 8.5 / 0.0 | 291 | 60,599 | 4,950.6 | 2,262 µs† | 164.25 | 1.77x | 0.102x | ok (cosim) |
| 20 | Load->conv1 FIFO = one tile | stream s_x1 depth=9216 | 18.1 / 15.4 / 4.9 / 8.5 / 0.0 | 291 | 39,952 | 7,509.0 | 2,259 µs† | 249.13 | 2.68x | 0.154x | ok (cosim) |
| 21 | conv4 output channels x2 | OC_UNROLL=2 conv4 (source) | 19.3 / 16.2 / 4.9 / 9.5 / 0.0 | 291 | 38,434 | 7,805.6 | 2,248 µs† | 258.97 | 2.79x | 0.161x | ok (cosim) |
| 22 | conv3 output channels x2 | OC_UNROLL=2 conv3 (source) | 21.0 / 17.1 / 4.9 / 11.3 / 0.0 | 291 | 37,345 | 8,033.2 | 2,241 µs† | 266.52 | 2.87x | 0.165x | ok (cosim) |
| 23 | conv1 output channels x2 | OC_UNROLL=8 conv1 (source) | 21.4 / 17.4 / 4.9 / 12.1 / 0.0 | 291 | 36,872 | 8,136.3 | 2,205 µs† | 269.94 | 2.91x | 0.167x | ok (cosim) |
| 24 | Load stage reads 8 bytes per cycle | UNROLL 8 + cyclic split on tile buffer (source) | 21.6 / 17.4 / 5.1 / 12.1 / 0.0 | 291 | 26,521 | 11,311.8 | 2,163 µs† | 375.30 | 4.04x | 0.233x | ok (cosim) |
| 25 | conv5 output channels x2 | OC_UNROLL=2 conv5 (source) | 22.8 / 18.2 / 5.1 / 13.0 / 0.0 | 291 | 26,510 | 11,316.5 | 2,153 µs† | 375.46 | 4.04x | 0.233x | ok (cosim), no gain |
| 26 | Weight copy 8 bytes per iteration | flat LOAD_CONV_W, UNROLL factor=8 (source) | 33.7 / 20.8 / 5.1 / 13.6 / 0.0 | 291 | – | – | – | – | – | – | regressed in csynth; reverted |
| 27 | pool1->conv2 FIFO from 4-tile sizing | stream s_x2 depth=49 | 22.8 / 18.2 / 5.1 / 13.0 / 0.0 | 291 | 24,585 | 12,202.6 | 2,133 µs† | 404.85 | 4.36x | 0.251x | ok (cosim) |
| 28 | 64 outstanding m_axi reads | num_read_outstanding=64 (gmem) | 22.8 / 18.2 / 5.1 / 13.0 / 0.0 | 291 | 19,987 | 15,009.8 | 607 µs† | 497.99 | 5.36x | 0.309x | ok (cosim) |

† Runs 18-28 latency = one-tile kernel call, extrapolated from the
cosim totals (total = fixed + n × interval). It includes the per-call
weight load. Runs 00-12 latency = tile latency only, weight load
excluded.

BRAM for runs 19-28 is the HLS figure. HLS leaves the load->conv1 FIFO
to "Vivado Default RAMs" and counts it as 1 BRAM_18K. Physically it
needs at least 12 at 9,216 entries (runs 20-28), so those are ~5.2-5.4% BRAM.

## Software baselines (FP32 PyTorch, measured 2026-11-29, `report/bench_baseline.json`)

| Device | Best throughput (batch 64) | Latency (batch 1, median) | GMAC/s |
|---|---:|---:|---:|
| GPU: RTX 5070 Ti Laptop | 48,626.1 tiles/s | 0.766 ms | 1,613 |
| CPU: Core Ultra 9 275HX, 24 threads | 2,799.6 tiles/s | 1.317 ms | 93 |

- INT8 fake-quant PyTorch is slower on both (GPU 13,199.5, CPU 1,272.7
  tiles/s). It emulates integer arithmetic in float and is not a
  deployment baseline.
- MACs per tile = 33,177,856.

## Key results

- **Best array design:** run 12. 546,658 cycles/tile, 549 tiles/s,
  0.20x CPU.
- **Run 19:** 60,599 cycles/tile; the load FIFO was still too small.
- **Run 20:** 39,952 cycles/tile, 7,509 tiles/s. Equals conv4's stage
  time, so the stages overlap completely.
- **Run 21:** conv4 halved; 38,434 cycles/tile = conv3's stage time.
- **Run 22:** conv3 halved; 37,345 cycles/tile = conv1's stage time.
- **Run 23:** conv1 halved; 36,872 cycles/tile = the load stage
  (byte-wide reads).
- **Run 24:** the load stage reads 8 bytes per cycle (36,870 ->
  12,755); 26,521 cycles/tile.
- **Run 25:** conv5 halved in csynth (21,511 -> 10,759) but the
  interval moved only 11 cycles (26,510), so the excess is not in
  conv5.

- **Run 26:** 8-byte weight reads made the per-call weight copy slower
  (134,445 -> 200,801 cycles) and LUT 22.8% -> 33.7%: store conflicts
  on the weight arrays. Reverted to run 25.
- **Run 27:** pool1 -> conv2 FIFO 3 -> 49 from a 4-tile FIFO-sizing
  cosim; 24,585 cycles/tile.
- **Best measured overall:** run 28. 19,987 cycles/tile = conv4's
  stage time, 15,010 tiles/s at 300 MHz: 27.4x run 12, 5.36x the CPU,
  0.31x the GPU. A bus probe showed every m_axi read was single-beat
  at 4.44 cycles; 64 outstanding reads fixed both the tile read and
  the weight load. One-tile latency ≈ 607 µs (was 2,133 µs).
- **Against the proposal:** 19,987 < 30,000 cycles/tile, so 10,000
  tiles/s holds at any clock >= 199.9 MHz. Est. Fmax 291.39 MHz, not
  timing-closed; the real clock comes from the OCT v++ link.
- **Bit-exact:** every completed run matches `golden.py`. RTL cosim
  confirms it from run 18 on.
- **Shipping design (2026-12-03):** run 28, exported as `.xo` for the
  OCT link (`phase3_cloud/README.md`). Its source is bit-exact on the full
  test split, 32,768/32,768 tiles. Fallback: run 12.
