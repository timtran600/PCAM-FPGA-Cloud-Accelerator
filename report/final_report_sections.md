# Final Report Sections: HLS, Hardware, Analysis, Further Work, Conclusion

## Phase 2: HLS Design Space Exploration

All synthesis used Vitis HLS 2023.2, targeting the xcu280 at a 3.33 ns clock (300 MHz). Each run made one pragma or source change. Each run had to pass a 1,024-tile C simulation that is bit-exact against the integer golden model. From run 18 on, each run also had to pass RTL co-simulation on 3 and 4 tiles. Fmax values are HLS estimates: 356 MHz for the array designs and about 291 MHz for the dataflow designs. No run closes timing at 300 MHz, so every tiles/s figure assumes that clock.

The first series (runs 00–12) kept the baseline structure: layers run one after another on on-chip arrays. Unrolling the 3×3 kernel and pipelining the input-channel loop cut the baseline's 31.5 M cycles/tile to 8.4 M. Unrolling the input channels by up to 32 brought it to 763 K. Run 07 used 32% of the LUTs, so run 09 set the unroll factor per layer instead, which kept similar speed at half the LUTs. Output-channel unrolling with array partitioning, on conv1 (run 11b) and then conv2 (run 12), reached 546,658 cycles/tile: 57.7× the baseline, or 549 tiles/s. Run 12 is bit-exact on all 32,768 test tiles.

The second series (runs 13–30) rewrote the network as ten streaming stages under `DATAFLOW`, so consecutive tiles overlap in the pipeline. The first attempts failed: run 13 did not finish synthesizing, run 14 needed 180% of the LUTs, and runs 15–16 ran the compiler out of memory. Run 17 fixed the pool-stage packing and fit in 18% of the LUTs. From run 18 on, cycles/tile is the interval measured in RTL co-simulation. Sizing the FIFOs between stages (runs 19–20) let the stages overlap fully, at 39,952 cycles/tile. Doubling output-channel parallelism in the slowest convolutions and reading 8 tile bytes per cycle (runs 21–24) brought it to 26,521. Run 25 gave no gain and run 26 regressed. Run 27 resized one FIFO to reach 24,585.

Run 28 allowed 64 outstanding AXI reads instead of 16 and reached 19,987 cycles/tile, which is 15,010 tiles/s: 27.4× run 12 and 1,578× the baseline, with 23% LUT and 13% DSP. Run 28 is also bit-exact on the full test split. Run 29 tried a free-running pipeline: HLS dropped the setting in the first attempt and the compiler crashed in the second. Run 30 reordered the FC weight-load loop so that read is no longer widened. It is bit-exact, and its interval is unchanged from run 27.

### Table 1: Runs and changes

| Run | Design | Change | Cycles/tile | Tiles/s @300 MHz |
|---|---|---|---|---|
| 00 | Array | Baseline, no pragmas | 31,549,338 | 9.5 |
| 01 | Array | Padded conv inputs | 31,770,498 | 9.4 |
| 02 | Array | Unroll 3×3 kernel | did not converge | – |
| 03 | Array | + pipeline input-channel loop | 13,716,378 | 21.9 |
| 04 | Array | + no column-loop flatten | 8,412,210 | 35.7 |
| 05 | Array | Unroll input channels ×4 | 3,325,170 | 90.2 |
| 06 | Array | Unroll input channels ×16 | 1,533,362 | 195.7 |
| 07 | Array | Unroll input channels ×32 | 762,930 | 393.2 |
| 08 | Array | Export of run 06 only | = 06 | = 06 |
| 09 | Array | Per-layer input-channel unroll | 752,946 | 398.4 |
| 10 | Array | Large arrays in URAM | 756,242 | 396.7 |
| 11 | Array | conv1 output-channel unroll (invalid, II=14) | 1,103,506 | – |
| 11b | Array | conv1 output channels ×4 + partition | 622,738 | 481.7 |
| 12 | Array | conv2 output channels ×4 + partition | 546,658 | 548.8 |
| 13 | Dataflow | 10-stage streaming rewrite | did not finish | – |
| 14 | Dataflow | Flat pipelined conv loops | 205,932\* | – |
| 15 | Dataflow | Inline byte-select helpers | out of memory | – |
| 16 | Dataflow | Fixed byte positions | out of memory | – |
| 17 | Dataflow | Pool output by concatenation | 205,931\* | – |
| 18 | Dataflow | m_axi depths (first cosim) | 83,177 | 3,607 |
| 19 | Dataflow | Auto-sized FIFOs | 60,599 | 4,951 |
| 20 | Dataflow | Load FIFO = one tile | 39,952 | 7,509 |
| 21 | Dataflow | conv4 output channels ×2 | 38,434 | 7,806 |
| 22 | Dataflow | conv3 output channels ×2 | 37,345 | 8,033 |
| 23 | Dataflow | conv1 output channels ×8 | 36,872 | 8,136 |
| 24 | Dataflow | Load 8 tile bytes/cycle | 26,521 | 11,312 |
| 25 | Dataflow | conv5 output channels ×2 | 26,510 | 11,317 |
| 26 | Dataflow | 8-byte weight load (reverted) | regressed | – |
| 27 | Dataflow | pool1→conv2 FIFO depth 49 | 24,585 | 12,203 |
| 28 | Dataflow | 64 outstanding AXI reads | 19,987 | 15,010 |
| 29 | Dataflow | Free-running pipeline | not applied / crash | – |
| 30 | Dataflow | FC weight-load order | 24,585 | 12,203 |

\*Sum of stage latencies, not measured. Runs 00–17 give csynth latency; runs 18–30 give the cosim-measured interval.

### Table 2: Latency and resources

| Run | Design | Latency (cycles) | Latency @300 MHz (ns) | Interval (cycles/tile) | LUT | FF | BRAM_18K | DSP |
|---|---|---|---|---|---|---|---|---|
| 00 | Array | 31,549,338 | 105,164,460 | 31,549,338 | 63,254 | 276,350 | 292 | 69 |
| 01 | Array | 31,770,498 | 105,901,660 | 31,770,498 | 61,405 | 272,953 | 297 | 29 |
| 02 | Array | – | – | – | – | – | – | – |
| 03 | Array | 13,716,378 | 45,721,260 | 13,716,378 | 68,510 | 276,722 | 326 | 31 |
| 04 | Array | 8,412,210 | 28,040,700 | 8,412,210 | 63,832 | 275,243 | 326 | 31 |
| 05 | Array | 3,325,170 | 11,083,900 | 3,325,170 | 92,215 | 287,162 | 408 | 101 |
| 06 | Array | 1,533,362 | 5,111,207 | 1,533,362 | 226,214 | 338,147 | 484 | 342 |
| 07 | Array | 762,930 | 2,543,100 | 762,930 | 422,231 | 419,120 | 349 | 583 |
| 08 | Array | = 06 | = 06 | = 06 | = 06 | = 06 | = 06 | = 06 |
| 09 | Array | 752,946 | 2,509,820 | 752,946 | 212,057 | 321,720 | 493 | 423 |
| 10 | Array | 756,242 | 2,520,807 | 756,242 | 212,528 | 324,225 | 346 | 423 |
| 11 | Array | 1,103,506 | 3,678,353 | 1,103,506 | 216,855 | 325,816 | 480 | 481 |
| 11b | Array | 622,738 | 2,075,793 | 622,738 | 220,454 | 326,610 | 493 | 480 |
| 12 | Array | 546,658 | 1,822,193 | 546,658 | 250,070 | 340,897 | 497 | 723 |
| 13 | Dataflow | – | – | – | – | – | – | – |
| 14 | Dataflow | – | – | 205,932\* | 2,342,018 | 420,143 | 189 | 768 |
| 15 | Dataflow | – | – | – | – | – | – | – |
| 16 | Dataflow | – | – | – | – | – | – | – |
| 17 | Dataflow | – | – | 205,931\* | 235,529 | 400,324 | 189 | 768 |
| 18 | Dataflow | ≈691,526 | ≈2,305,085 | 83,177 | 235,529 | 400,580 | 189 | 768 |
| 19 | Dataflow | 678,672 | 2,262,240 | 60,599 | 236,150 | 401,413 | 198 | 768 |
| 20 | Dataflow | 677,715 | 2,259,050 | 39,952 | 236,150 | 401,413 | 198 | 768 |
| 21 | Dataflow | 674,261 | 2,247,537 | 38,434 | 251,699 | 423,542 | 198 | 853 |
| 22 | Dataflow | 672,325 | 2,241,083 | 37,345 | 273,338 | 446,206 | 198 | 1,018 |
| 23 | Dataflow | 661,523 | 2,205,077 | 36,872 | 278,781 | 453,067 | 198 | 1,094 |
| 24 | Dataflow | 648,961 | 2,163,203 | 26,521 | 281,118 | 452,797 | 207 | 1,092 |
| 25 | Dataflow | 645,914 | 2,153,047 | 26,510 | 296,669 | 474,891 | 207 | 1,177 |
| 26 | Dataflow | – | – | regressed | 439,803 | 542,262 | 207 | 1,225 |
| 27 | Dataflow | 639,864 | 2,132,880 | 24,585 | 296,902 | 475,292 | 207 | 1,177 |
| 28 | Dataflow | 182,055 | 606,850 | 19,987 | 296,904 | 475,295 | 207 | 1,177 |
| 29 | Dataflow | – | – | – | 297,045 | 473,858 | 207 | 1,177 |
| 30 | Dataflow | 640,678 | 2,135,593 | 24,585 | 296,727 | 465,399 | 207 | 1,177 |
| U280 total | | | | | 1,303,680 | 2,607,360 | 4,032 | 9,024 |

**Notes on Table 2**

- **Array runs (00–12):** latency is the csynth latency for one tile. Layers run one after another, so latency equals the interval.
- **Dataflow runs (18–30):** latency is one kernel call on one tile, including the weight load at the start of the call.
  - It is derived as the 3-tile cosim latency minus two intervals. This matches the values DSE_LOG.md logs directly for runs 27 and 28.
  - Run 18 was co-simulated on 2 and 4 tiles, so its value is approximate.
  - Run 21 uses the 4-tile latency minus three intervals.
- **ns values:** assume 300 MHz (3.333 ns per cycle), rounded to the nearest nanosecond.
- **Dashes:** no csynth or cosim result.
  - Run 02 did not converge and run 13 did not finish.
  - Runs 15 and 16 ran out of memory.
  - Runs 26 and 29 stopped before cosim.
- **Run 08:** an export of run 06 only.
- **Run 10:** also uses 126 URAM. Every other run uses 0.
- **Run 14:** exceeds the device's LUTs.
- **BRAM from run 19 on:** includes the stream FIFOs, counted the way HLS reports them.
- **U280 totals:** derived from the utilization percentages logged in DSE_LOG.md.

## Phase 3: Hardware Results

Each design was linked with v++ 2023.2 onto the U280 platform `xilinx_u280_gen3x16_xdma_1_202211_1`, with one compute unit in SLR0 using HBM[0]. Designs ran on node pc172 under XRT 2.16, and correctness was always checked bit-exact against the golden model. Run 12 was the first working hardware design. Its link took 3 hours, and because it missed timing at 300 MHz, v++ lowered the clock to 278 MHz. It passed the full test sequence: two cold-load passes and five timed passes over all 32,768 test tiles, all bit-exact, and both negative tests failed as intended. The median throughput was 533 tiles/s (1.88 ms/tile), rising from 248 tiles/s at batch size 1 to 533 at 8,192. That is 0.19× the FP32 CPU, 0.42× the int8 CPU, 0.011× the GPU, and 5.3% of the 10,000 tiles/s target.

The first dataflow designs did not work on the card. Run 28 linked at 155 MHz and run 27 at 224.7 MHz. Both hang: the kernel starts and never signals done, even with zero tiles, when it only loads weights. The card and platform are not at fault: `xbutil validate` passes, cosim and hardware emulation pass, and run 12 works on the same card.

To find where the kernel stops, run 27 was rebuilt with AXI performance monitors. At the 300 MHz target these builds failed to route because of congestion. The full debug build left 18,534 signals unrouted. The counters-only build still had 4,492 overlapping routing nodes, concentrated in the conv3 weight memory banks. Lowering the target to 150 MHz fixed the routing: the counters-only build routed with no overlaps, met setup (+0.007 ns) and hold (+0.006 ns), and ran at exactly 150 MHz. The kernel still hung, which rules out timing as the cause. The counters showed it read all 134,064 conv weight bytes, then stopped with five reads of the FC weights outstanding. That FC read is the only weight access HLS widens into a 16-byte burst.

Run 30 reorders the FC load loop so HLS no longer widens that read, and nothing else changes from run 27. Linked the same way at 150 MHz with the counters, it routed and met timing (setup +0.016 ns, hold +0.006 ns). On the card, the zero-tile call now finishes in 331,392 cycles (2.2 ms), with all 134,400 weight and parameter reads completed and none outstanding, so the widened FC read was the cause of the hang. Run 30 then passed the full test sequence: two cold-load passes and one warm-up plus five timed passes over all 32,768 test tiles, all bit-exact, a batch-size sweep that was bit-exact at every size, and both negative tests failing as intended. The median throughput was 7,489 tiles/s of kernel time (7,068 tiles/s including host transfers), rising from 381 tiles/s at batch size 1 to 7,489 at 8,192. That is 14.0× run 12, 2.7× the FP32 CPU, 5.9× the int8 CPU, 0.15× the GPU, and 75% of the 10,000 tiles/s target, at half the clock the design was synthesized for. On the card, run 30 takes about 19,989 cycles per tile, fewer than the 24,585 that co-simulation predicted.

Run 30 was then relinked at a 200 MHz target with the debug monitors removed. It met timing at exactly 200 MHz (setup +0.016 ns, hold +0.006 ns, no failing paths), so v++ did not lower the clock. This build also passed the full test sequence: two cold-load passes and one warm-up plus five timed passes, all 32,768/32,768 bit-exact, a bit-exact batch-size sweep, and both negative tests failing as intended. The median throughput was **9,980 tiles/s** of kernel time (100.2 µs/tile), 9,258 tiles/s including host transfers, and 8,624 tiles/s for the whole pass including file reads. It rises from 415 tiles/s at batch size 1 to 9,980 at 8,192. That is 99.8% of the 10,000 tiles/s target, 18.7× run 12, 3.6× the FP32 CPU, 7.8× the int8 CPU, and 0.21× the GPU. The prediction made before the link was about 9,985 tiles/s. Throughput rose by exactly the clock ratio (1.333×) over the 150 MHz build, so the design still takes about 20,000 cycles per tile.

Finally, run 30 was linked at a 250 MHz target, again without monitors. It met timing at exactly 250 MHz with no failing paths, although the prediction had been that v++ would lower the clock to about 225 MHz. This build passed the same full test sequence, every pass 32,768/32,768 bit-exact, with both negative tests failing as intended. The median throughput was **11,801 tiles/s** of kernel time (84.7 µs/tile), 10,828 tiles/s including host transfers, and 10,014 tiles/s for the whole pass including file reads, so all three measures exceed the 10,000 tiles/s target. That is 1.18× the target, 22.1× run 12, 4.2× the FP32 CPU, 9.3× the int8 CPU, and 0.24× the GPU. It was 5.4% below the 12,475 tiles/s that a fixed 20,040 cycles per tile would give: the card took 21,185 cycles per tile at 250 MHz.

To scale beyond one card, the 250 MHz build was run on two U280 nodes at once, pc170 and pc171, with no change to the kernel or host program. Each node programmed the same xclbin and processed half of the test split: tiles 0–16,383 on pc170 and 16,384–32,767 on pc171. Both timed runs started within 14 ms of each other and ran for the same 11 s. Every pass on both nodes was bit-exact, so all 32,768 tiles were checked. Each card ran at the same speed as the single-card run, 11,795 and 11,801 tiles/s. Taking the slower node's time for the whole split, the two cards together delivered **23,590 tiles/s** of kernel time, 21,653 tiles/s including host transfers, and 20,013 tiles/s for the whole pass. That is 2.00× one card, 2.36× the target, 44× run 12, 8.4× the FP32 CPU, 18.5× the int8 CPU, and 0.49× the GPU. These are two independent host processes, each timing its own half, not one host driving both cards.

## Analysis

The two HLS series ran into different limits. In the array design (runs 00–12), the layers run one after another, so a tile's latency is the sum of all five convolutions. Unrolling inside a layer helped only until the LUT cost grew faster than the speedup: run 07 used 32% of the LUTs, and run 09 matched its speed at half the area. Run 12's 546,658 cycles/tile is close to the best that structure can do. The dataflow rewrite changed the limit. Consecutive tiles overlap across the ten stages, so throughput is set by the slowest stage, not by the sum. Each later run then found the next bottleneck: FIFO depth (runs 19–20), the slowest convolutions (runs 21–23), tile input bandwidth (run 24), and outstanding AXI reads (run 28). Each was fixed with a small, targeted change. The final interval of 19,987 cycles is 27× faster than run 12, with 23% LUT and 13% DSP. That leaves most of the device unused.

The HLS numbers carried over to the card only in part. Run 12's measured 533 tiles/s at 278 MHz is close to, and slightly above, its csynth latency scaled to that clock (about 508 tiles/s), so for a sequential design the HLS estimate was a sound and slightly conservative guide. The dataflow designs were harder. Runs 27 and 28 passed C simulation, RTL co-simulation, and the full 32,768-tile bit-exact check, yet hung on the card during their weight load. Co-simulation models the AXI interface with an idealized memory, so it never exercised the widened, unaligned FC read the way the real HBM and interconnect do. Only hardware counters found it. Once that read was made byte-wise in run 30, the card ran faster than co-simulation predicted: about 19,989 cycles per tile instead of 24,585. That matches run 28's conv4-limited interval (19,987) almost exactly. This suggests the card's memory returns data faster than the co-simulation model, so on hardware conv4 sets the rate, not the memory reads; the card did not measure this directly. Timing was also optimistic: HLS estimated about 291 MHz, but the links closed at 224.7 MHz (run 27) and 155 MHz (run 28), and the debug builds only closed at 150 MHz.

Against the 10,000 tiles/s target, run 12 reaches 5.3% and is slower than both CPU baselines. Run 30 reached 7,489 tiles/s at 150 MHz, 9,980 at 200 MHz, and 11,801 at 250 MHz, 1.18× the target. Between 150 and 200 MHz throughput scaled exactly with the clock, so the cycles per tile were set by the design. At 250 MHz the cycles per tile rose by about 6%, so throughput rose 1.18× for a 1.25× clock. The likely reason, not yet measured, is that the HBM runs on its own clock with a roughly fixed latency, so at a faster kernel clock each memory access costs more kernel cycles and the reads begin to limit the pipeline again. Including host transfers, the 250 MHz build delivers 10,828 tiles/s, because each block is copied to the card and then computed, one after the other.

## Further Work

Run 30 at 250 MHz exceeds the target. Pushing the clock further gives diminishing returns, because at 250 MHz memory reads start to cost cycles again. That makes run 28's 64 outstanding reads worth revisiting at this clock, since more reads in flight hide memory latency, and a probe with the counters at 250 MHz would show whether reads or conv4 now set the rate. Beyond that, conv4 is the stage to speed up: raising its output-channel parallelism should cut cycles per tile, and the design has the resources for it. On the host side, overlapping the copy of one block with the computation of the previous one would close most of the gap between kernel throughput and end-to-end throughput.

Run 30 gives a single dataflow compute unit that runs bit-exact on the card at 250 MHz. Once it runs at its best clock and conv4 is sped up, the next step is to use more of the U280. Run 28 uses under a quarter of the device's LUTs, which leaves room for several compute units placed across the card's three SLRs, each processing its own share of the tiles. The HBM attaches to SLR0, so units in the other two SLRs would reach memory through SLR crossings. Placing those units and closing timing across the crossings would be the main work. Scaling across cards has already been shown with two nodes running side by side at exactly 2× one card. The next step there is one host driving several cards, with the host splitting each batch between them, so the multi-card figure comes from a single process and a single timer. Finally, the network could run on an AMD VCK5000 using the Vitis AI DPU, a pre-built INT8 inference engine for that card. The DPU runs a model compiled by the Vitis AI toolchain instead of a custom HLS kernel. That makes it a useful comparison between a hand-built accelerator and AMD's general-purpose engine on the same network. The DPU uses its own quantizer and rounding, so its outputs would need to be checked against the golden model and would not be expected to match it bit for bit unless its quantization can be made identical.

## Conclusion

This project built an INT8 PCam CNN accelerator for the Alveo U280 that matches the integer golden model bit for bit. Across 31 HLS runs, the per-tile interval dropped from 31.5 M cycles to 19,987 cycles, about 1,578× faster, while using under a quarter of the device's LUTs. Every run that completed was verified bit-exact. On hardware, the sequential run 12 design classified all 32,768 test tiles bit-exact at 533 tiles/s, slower than the CPU baselines. The faster dataflow designs passed every simulation check but hung on the card. Performance counters traced the hang to a single widened FC weight read, which shows that passing simulation is not enough to predict hardware behavior. Run 30 removed that read and ran bit-exact on every test pass. With the debug monitors removed, it classifies 9,980 tiles/s at 200 MHz and **11,801 tiles/s at 250 MHz**: 1.18× the 10,000 tiles/s target, 22× run 12, 4.2× the FP32 CPU, and 9.3× the int8 CPU, with end-to-end throughput including host transfers also above the target. The project therefore meets its throughput goal on hardware with a single compute unit that uses under a quarter of the device. Running two cards side by side, each on half of the test split, doubled that to **23,590 tiles/s**, 2.36× the target, with every tile still bit-exact, so throughput scales directly with the number of cards.
