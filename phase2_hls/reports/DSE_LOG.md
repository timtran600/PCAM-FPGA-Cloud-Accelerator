# DSE Log — pcam_infer

- **Tool:** Vitis HLS 2023.2 (Build 4023990), on this machine (the same
  version as the OCT build VM). Part `xcu280-fsvh2892-2L-e`, target clock
  3.33 ns (300 MHz), flow target `vitis`.
- **Flow:** unified component flow (`phase2_hls/workspace/`). One component
  per run, named `pcam_NN_shortname`, cloned from the previous run's
  component. Run 00 is `pcam_base`.
- `workspace/pcam_conv_col_pipeline/` exists (tracked since 7b6f826,
  `csim.argv=16`) and was created outside this ladder. It has no logged
  synthesis result and is not part of the `pcam_NN` sequence.
- **Archive:** archive the schedules cited by the notes; others stay in
  the (gitignored) workspace and are lost on cleanup.
- **Directives** live in each component's `hls_config.cfg` and are quoted
  verbatim per row, with one exception: since run 09 the `CONV_IC` unroll
  factor is the `IC_UNROLL` template argument of `conv3x3_requant`, set at
  the five call sites in `phase2_hls/src/pcam_infer.cpp`
  (`#pragma HLS UNROLL factor=IC_UNROLL`), not a cfg directive.
- **One change per run (ratified by the user, decision D1 of 2026-11-29,
  operator-reported).** This is how the log applies CLAUDE.md §1 "one
  pragma change per synthesis run":
  - "One change per run" means **one semantic change**, whether it lands
    in the config or in the source. A source change and a config change
    are equivalent for this rule. What matters is that only one thing
    about the design differs from the previous run.
  - A source change is recorded with its source commit in the row.
  - Run 10 under this wording: the only thing about the design that
    differs from run 09 is the URAM binding of the non-padded large arrays
    (`a1`..`a4`, `c2w`, `c3w`). That one change is expressed as six cfg
    lines.
  - Run 09 is the run the user specified (mechanism move + per-layer
    values; see the run 09 notes).
  - Run 11b under this wording (user decision A2, 2026-11-30,
    operator-reported). The user said to apply the ratified D1 rule: if
    all five partition lines exist to serve a single unroll decision it is
    one change, otherwise split; "Make the call, state in the log which
    reading you used and why." **The agent's call: ONE change** (conv1
    output-channel parallelism, `OC_UNROLL=4`). Reasoning:
    - The three `x0p` lines restore exactly run 09's inferred `x0p` layout
      (complete d1, cyclic 3 d2/d3; same 27 x 1,089 banks). The
      `OC_UNROLL` code restructure stopped the tool inferring it; withoutr
      them the unroll gives II 14 (run 11).
    - `a1` cyclic 4 dim 1 gives each of the 4 OC copies its own write
      port, which the unroll requires.
    - `a1` cyclic 2 dim 2 restates run 09's pool-driven inferred split. It
      is stated explicitly only because an explicit directive on `a1` may
      suppress inference on its other dims.
    - No line changes anything independent of the unroll decision. Vs run
      09 the only design difference is conv1 output-channel parallelism.
    - Therefore 11b is a valid design point, the new best design (622,738
      cycles/tile, 50.66x), and the parent for any later run.
- **Run 09 is a source change and affects all subsequent runs.** Every
  component built from the current source gets the in-source `UNROLL`, so
  components from run 09 on must not also carry a cfg `CONV_IC` unroll.
  - **Reproducing rows 00-08:** all of them used source without the
    in-source `UNROLL`. Rebuilding any of them from the current source
    does not reproduce its row. Rows 00-04 would also pick up the
    in-source `UNROLL` (factor 32 / 16 at the call sites) on top of their
    cfg.
  - Rebuild a row from its own commit: row 00 from 4cacb5c (source; the
    `pcam_base` component predates it, 7b6f826). Later rows use the
    commit that added the component, e.g. 05 fb88abc, 06 acce6b6, 07
    826eac6 (01 6aa390a, 02 3834060, 03 cd17d72, 04 09137cf). Or use any
    commit before 8557d67 that has both the old source and the component
    cfg, such as ff526e1.
  - 1ee636a alone has the old source but lacks the 05-07 components (see
    `phase2_hls/README.md`, "What is shared").
- **Predictions are committed before synthesis, from run 10 on.** Each
  run's predictions (cycles, resources, and anything else checked against
  the result) are written into its ladder item and committed before
  synthesis starts, so a "hit" can be verified from the repo. Run 09's
  predictions were not committed beforehand (see the run 09 notes).
- **Bit-exact** = a 1,024-tile csim that compared 1,024 tiles against the
  golden model (`PASS: 1024/1024 tiles bit-exact against the golden model`).
- **Deferred verification: RTL co-simulation (user decision D3,
  2026-11-29, operator-reported).** The user's words: "Skip RTL
  co-simulation for now. The synthesis report showing URAM > 0 is
  sufficient evidence that bind_storage took effect. Cosim runs once, on
  the final design, before hardware, not per run. Note that in the log as
  a deferred verification item."
  - So the URAM > 0 criterion for URAM runs is the user's (csim does not
    exercise `bind_storage`).
  - *Log note (not part of D3):* that final cosim would catch nothing about
    the zero-border init, because cosim loads the same all-zero `.dat`
    files (run 08 notes, hardware caveat). The Phase 3 hardware test
    (several invocations after a fresh xclbin load, scores bit-exact
    against the golden model) stays required.
- **User's stated target:** ~1,100 MAC/cycle, i.e. ~30.2k cycles/tile,
  ~10,000 tiles/s at 300 MHz.
- **Standing rules (2026-11-29, effective from run 08):**
  1. **No `export_design` (.xo) on exploration runs, from run 09 on.** The
     export affects no synthesis number (cycles, II, resources, Fmax
     estimate all come from csynth) and its cost grew with the design:
     33 s (run 05), 591.7 s (run 06), and ~40 min in run 07 (≤ 40 min
     27 s: export began ≥ 20:02:12, killed 20:42:39), killed by the 60-min
     watchdog with no .xo. Export is done once, uncapped, on the design
     chosen for hardware.
     - **Mechanism.** Vitis 2023.2 `vitis-run` has no `--syn` option (its
       `--help` lists only `--csim`, `--cosim`, `--impl`, `--package`). So
       exploration runs keep
       `v++ -c --mode hls --config hls_config.cfg --work_dir <comp>` with an
       unchanged cfg, and the synthesis watchdog kills the process tree
       15 s after `csynth_design` finishes (the log prints `Finished
       Command csynth_design`). `export_design` may have started by then,
       but it produces no .xo (run 09: it had started, log 1722-1723). The
       kill is recorded in
       `<comp>_watchdog.txt`. In run 07 all csynth reports were already
       written before the export began.
     - **Consequence:** the v++ exit code is non-zero by design on these
       runs. The reports, not the exit code, are the success criterion.
  2. **Timing closure.** Every row reports the HLS estimate (`HLS 200-789`).
     Any row whose estimate + clock uncertainty exceeds the 3.33 ns target
     (i.e. `HLS 200-871` is present; 2.808 + 0.90 ns so far) is marked
     **not timing-closed**, and every Tiles/s figure for such a row assumes
     an undemonstrated 300 MHz clock. A run that does close timing must say
     so prominently (in the Change column and at the top of its notes).
  3. **Exchange rate, from run 08 on.** Each design-point row's notes report
     the LUT and DSP cost of its speedup against the previous design point,
     defined as **ΔLUT% per 1x of speedup ratio** = (LUT_new / LUT_old - 1)
     x 100 / (cycles_old / cycles_new - 1), and likewise for DSP. A row with
     no speedup (ratio <= 1) has no rate; report "no speedup" instead.
     Worked example, run 06 -> 07: speedup ratio 1,533,362 / 762,930 =
     2.01x; LUT 226,214 -> 422,231 (+86.7%), **85.8% LUT per 1x**; DSP
     342 -> 583 (+70.5%), **69.8% DSP per 1x**. (For reference, run
     05 -> 06: 2.17x, LUT +145.3% = 124.4% per 1x, DSP +238.6% = 204.2%
     per 1x.) A run that buys speed at a worse rate than the **comparison
     rate** is a signal to change direction, not to take the next step in
     the same direction.
     - **Comparison rate (user decision A1, 2026-11-30, operator-reported).**
       The comparison rate is that of the **most recent design-point step
       with a positive LUT delta**, not simply the previous run's. The
       user's words: "Compare against the most recent run with a positive
       LUT delta, not simply against the previous run. A negative-cost run
       means the earlier design was inefficient, not that the bar is now
       zero; read literally it would fire on every run afterward and stop
       being a signal."
     - Currently that step is **06 -> 07, 85.8% LUT per 1x** (run 09 vs 07
       had a negative LUT delta and does not reset the bar). Under A1, run
       11b (18.9% LUT per 1x vs run 09) is the cheapest positive-cost step
       in the ladder (vs 85.8% for 06 -> 07 and 124.4% for 05 -> 06) and
       does not trip the rule.
  4. **Going beyond an invalid run's committed fallback (user decision A3,
     2026-11-30, operator-reported).** The user's words: "You may run a fix
     beyond an invalid run's committed fallback without asking me, on one
     condition: the fix and the reason for it are logged and committed
     before the run starts."
     - Run 11b satisfied this retroactively: its fix (the five
       `array_partition` lines, including the `x0p` lines beyond run 11's
       committed `a1`-only fallback) and the reason were committed in
       871f12c at 00:34:50, before csim (00:35:09) and csynth (00:52:57).

## Definitions

- **Cycles/tile** is the `TILE_LOOP` iteration latency from the csynth
  report. The top-level latency reports `?` because the tile count is a
  runtime argument. It is a latency, not an interval.
- **II** is the top-level interval. While `TILE_LOOP` is not pipelined, the
  interval between tiles equals the per-tile latency.
- **MACs/tile** = 33,177,856 = conv 33,177,600 + FC 256. Per conv layer
  (C_in x C_out x 9 x H x W, pad 1, stride 1): conv1 3,981,312;
  conv2 10,616,832; conv3 10,616,832; conv4 5,308,416; conv5 2,654,208.
  These match `layer_table()` in `phase1_software/model.py`
  (`weights * h * w` per conv, `fc_w` for FC). Definition used here:
  multiply-accumulates against a weight only. `model.py` additionally counts
  the GAP sum (128 x 6 x 6 = 4,608 adds) in its total, which is excluded
  here; both round to 33.2 MMAC.
- **MAC/cycle** = MACs/tile / Cycles/tile.
- **Speedup vs 00** = 31,549,338 / Cycles/tile.
- **Tiles/s @300 MHz** = 300e6 / Cycles/tile.
- **Utilisation %** is of U280 device totals: LUT 1,303,680, FF 2,607,360,
  BRAM_18K 4,032, DSP 9,024, URAM 960. Per-SLR availability (from
  `run1_baseline_pcam_infer_csynth.rpt`, "Available SLR"): BRAM_18K 1,344,
  DSP 3,008, FF 869,120, LUT 434,560, URAM 320.
- **Cycles/tile for dataflow runs (14 on)** is not a csynth latency: csynth reports none for tile loops inside DATAFLOW processes. Runs 14 and 17 show the sum of per-stage cycles (an upper bound, no overlap). From run 18 it is the interval measured in RTL cosim: the difference of total latency at two tile counts divided by the tile difference, which cancels the one-time weight load and pipeline fill. MAC/cycle, Speedup and Tiles/s use that measured interval.
- **Fmax** is the HLS estimate (`HLS 200-789`), not a post-route result.
  Rows whose report contains `HLS 200-871` (estimated clock over budget) are
  flagged **not timing-closed** on Fmax and Tiles/s.

## Comparison

| Run | Component | Change | Cycles/tile | II | MAC/cycle | LUT | FF | BRAM_18K | DSP | URAM | Fmax | Bit-exact |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 00 | `pcam_base` | Baseline, no pragmas or directives | 31,549,338 | not pipelined (= latency) | 1.05 | 63,254 (4.9%) | 276,350 (10.6%) | 292 (7.2%) | 69 (0.8%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 01 | `pcam_01_padfix` | Source: padded conv inputs [C][H+2][W+2], border zeroed once per call in the C model only (in RTL the border is zero from all-zero BRAM init; see run 01 notes); removes the CONV_KW bounds branch (affects all later runs) | 31,770,498 | not pipelined (= latency) | 1.04 | 61,405 (4.7%) | 272,953 (10.5%) | 297 (7.4%) | 29 (0.3%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 02 | `pcam_02_unroll_k` | `pcam_01_padfix` + unroll `CONV_KH` and `CONV_KW` completely (one paired change, user-approved, two directive lines). **Did not converge.** | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | yes (1,024 tiles, csim -O2) |
| 03 | `pcam_03_pipe_ic` | `pcam_02_unroll_k` + pipeline `CONV_IC` II=1 (one directive line). First run with a csynth report since 01, so the delta vs 01 combines `unroll_k` + `pipe_ic` | 13,716,378 | not pipelined (= latency) | 2.42 | 68,510 (5.3%) | 276,722 (10.6%) | 326 (8.1%) | 31 (0.3%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 04 | `pcam_04_noflat_col` | `pcam_03_pipe_ic` + `loop_flatten off` on `CONV_COL` (one directive line) | 8,412,210 | not pipelined (= latency) | 3.94 | 63,832 (4.9%) | 275,243 (10.6%) | 326 (8.1%) | 31 (0.3%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 05 | `pcam_05_unroll_ic4` | `pcam_04_noflat_col` + unroll `CONV_IC` factor=4 (one directive line). conv1 (trip 3) was unrolled completely instead and its `CONV_COL` auto-pipelined (unrequested tool action, see run 05 notes) | 3,325,170 | not pipelined (= latency) | 9.98 | 92,215 (7.1%) | 287,162 (11.0%) | 408 (10.1%) | 101 (1.1%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 06 | `pcam_06_unroll_ic16` | `pcam_05_unroll_ic4` with the `CONV_IC` unroll factor edited in place, 4 -> 16 (one directive line). conv2 (trip 16) was unrolled completely and its `CONV_COL` auto-pipelined, the conv1 mechanism predicted in ladder 06 (see run 06 notes) | 1,533,362 | not pipelined (= latency) | 21.64 | 226,214 (17.4%) | 338,147 (13.0%) | 484 (12.0%) | 342 (3.8%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 07 | `pcam_07_unroll_ic32` | `pcam_06_unroll_ic16` with the `CONV_IC` unroll factor edited in place, 16 -> 32 (one directive line). conv3 (trip 32) was unrolled completely and its `CONV_COL` auto-pipelined, as predicted in ladder 07; conv4 (+9,984) and conv5 (0) did not improve (see run 07 notes). **csynth completed; `export_design` (.xo) was killed by the 60-min watchdog, no .xo** | 762,930 | not pipelined (= latency) | 43.49 | 422,231 (32.4%) | 419,120 (16.1%) | 349 (8.7%) | 583 (6.5%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 08 | `pcam_06_unroll_ic16` | **Export-only, not a new design point.** Archive run 06's `.xo` for Phase 3. No source, directive or synthesis change; no re-export was run, because run 06's own synthesis already produced the `.xo` (see run 08 notes) | = run 06 | = run 06 | = run 06 | = run 06 | = run 06 | = run 06 | = run 06 | = run 06 | = run 06 — **not timing-closed** (HLS 200-871) | = run 06 |
| 09 | `pcam_09_icperlayer` | Source change (8557d67): the `CONV_IC` unroll moved from the cfg directive (`factor=32`, line deleted) to a per-layer template argument `IC_UNROLL` of `conv3x3_requant` (`#pragma HLS UNROLL factor=IC_UNROLL`), call-site factors 32/32/32/16/16. Specified as one run in the user's run 09 brief (mechanism move + per-layer values; operator-reported); affects all later runs. Every conv module came in at an existing measurement, as predicted: conv1-3 = run 07, conv4/conv5 = run 06 (see run 09 notes). **csynth only; `export_design` skipped by policy (standing rule 1), no .xo** | 752,946 | not pipelined (= latency) | 44.06 | 212,057 (16.3%) | 321,720 (12.3%) | 493 (12.2%) | 423 (4.7%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 10 | `pcam_10_uram` | `pcam_09_icperlayer` + `bind_storage ... type=ram_2p impl=uram` on `a1`, `a2`, `a3`, `a4`, `c2w`, `c3w`: one change (D1), the URAM binding of the non-padded large arrays, written as six cfg lines (selection: every non-padded array with per-bank depth >= 4,096 words; padded buffers `x0p`, `p1p`..`p4p` excluded). Source unchanged (8557d67). **Slower: +3,296 cycles/tile (+0.44%)**; URAM 126 vs predicted 75. **Valid design point; three stop-and-report thresholds tripped (cycles, URAM, new HLS 200-871 modules); not carried forward** (run 11 parent is run 09). **csynth only; `export_design` skipped by policy (standing rule 1), no .xo** | 756,242 | not pipelined (= latency) | 43.87 | 212,528 (16.3%) | 324,225 (12.4%) | 346 (8.6%) | 423 (4.7%) | 126 (13.1%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | = run 09 C model; csim does not exercise bind_storage; RTL cosim deferred |
| 11 | `pcam_11_oc_conv1` | **INVALID (stop rule: conv1 CONV_COL Final II = 14 ≠ 1)** — not a design point; rerun as 11b. Source change (e4dcf72): per-layer `OC_UNROLL` template argument of `conv3x3_requant` (output-channel copy loop `CONV_U` inside `CONV_KW`, one input read shared by the copies), call sites conv1 = 4, conv2-5 = 1; cfg identical to run 09. Parent run 09. The `x0p` partition that run 09 inferred (complete d1, cyclic 3 d2/d3) was not inferred: `x0p` is 1 bank with 2 read ports for 27 loads per `CONV_COL` iteration (HLS 200-885 x6 on `x0p`), so conv1 went 173,825 -> 524,385 (see run 11 notes). **csynth only; `export_design` skipped by policy (standing rule 1), no .xo** | 1,103,506 | not pipelined (= latency) | 30.07 (invalid run, not a design point) | 216,855 (16.6%) | 325,816 (12.5%) | 480 (11.9%) | 481 (5.3%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2; C model e4dcf72; RTL cosim deferred) |
| 11b | `pcam_11b_oc_conv1_part` | **Design point (one change under D1; agent's reading per user A2, 2026-11-30)**: conv1 output-channel parallelism `OC_UNROLL=4`. New best design; parent for any later run. (Provisional until user decisions A2/A3 of 2026-11-30; see Flow.) Rerun of invalid run 11, parent run 09. Source e4dcf72 (unchanged from run 11); cfg = run 11 cfg + 5 `array_partition` lines (`x0p` complete d1 + cyclic 3 d2 + cyclic 3 d3 = run 09's inferred layout, measured 27 banks x 1,089 as in run 09; `a1` cyclic 4 d1 + cyclic 2 d2, 8 banks x 18,432, run 09 2 x 73,728). conv1 `CONV_COL` Final II 1, Depth 14; conv1 173,825 -> 43,617; everything else = run 09 (see run 11b notes). ~~**csynth only; `export_design` skipped by policy (standing rule 1), no .xo**~~ *Update 2026-11-30: `.xo` exported afterwards (package step only, no re-synthesis); now the Phase 3 shipping candidate. See Hardware handoff, "Run 11b `.xo` provenance".* | 622,738 | not pipelined (= latency) | 53.28 | 220,454 (16.9%) | 326,610 (12.5%) | 493 (12.2%) | 480 (5.3%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | **yes — full test split, 32,768/32,768 tiles** (C model e4dcf72, native g++ 8.3.0 -O2 ~~= csim compiler~~ — *correction: csim uses MSYS2 g++ 6.2.0, see run 12 notes* — 256 shards; run 11b notes; 1,024-tile csim gate passed before synthesis; RTL cosim deferred) |
| 12 | `pcam_12_oc_conv2_part` | **Design point (one change under D1, overnight instruction O1)**: conv2 output-channel parallelism `OC_UNROLL=4` (call sites 4/4/1/1/1) + 5 `array_partition` lines serving it (`p1p` complete d1 + cyclic 3 d2 + cyclic 3 d3, restating 11b's inferred layout; `a2` cyclic 4 d1 + cyclic 2 d2). Parent 11b. **Fastest design point.** ~~Not adopted as shipping candidate (exchange rate worse than 11b; series stopped — see run 12 notes).~~ *Update 2026-11-30 (user decision): run 12 is the shipping design; `.xo` exported (package step only, no re-synthesis) and full split bit-exact. See Hardware handoff, "Run 12 `.xo` provenance".* | 546,658 | `TILE_LOOP` not pipelined (= latency) | 60.69 | 250,070 (19%) | 340,897 (13%) | 497 (12%) | 723 (8%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871, same four modules as 11b) | **yes — full test split, 32,768/32,768 tiles** (C model 5b5ab64, native MinGW g++ 8.3.0 -O2, 256 shards; run 12 notes; 1,024-tile csim gate passed before synthesis; RTL cosim deferred) |
| 13 | `pcam_13_dataflow` | **Changed:** streamed rewrite, 10 stream processes under DATAFLOW, run 12 unrolls. **Failed:** did not finish in 60 min; HLS fully unrolled the inner conv loops (conv3 18,432 MACs per iteration). Uncapped retry: see run 13 notes | n/a | n/a | n/a | n/a | n/a | n/a | n/a | n/a | n/a | yes (csim 1,024) |
| 14 | `pcam_14_flatconv` | **Changed:** each conv is one flat pipelined loop (`SC_STEP`, II=1). **Improved:** synthesizes in 4 min, every stage II=1. **Failed:** does not fit, LUT 179.6%; the byte-select helper `chan()` became 992 full-width runtime shifters | 205,932 (stage sum, not measured) | dataflow, II=1 per stage | n/a | 2,342,018 (179.6%) | 420,143 (16.1%) | 189 (4.7%) | 768 (8.5%) | 0 (0.0%) | 290.87 MHz est. — **not timing-closed** (HLS 200-871) | yes (csim 1,024) |
| 15 | `pcam_15_inline` | **Changed:** run 14 + `#pragma HLS INLINE` on the byte-select helpers. **Failed:** HLS compiler ran out of memory (60 GB), twice; no report | n/a | n/a | n/a | n/a | n/a | n/a | n/a | n/a | n/a | yes (csim 1,024) |
| 16 | `pcam_16_fixedsel` | **Changed:** helpers removed, every byte position fixed in source, no pragma. **Failed:** same compiler out-of-memory; isolated to part-select writes inside the pool loop | n/a | n/a | n/a | n/a | n/a | n/a | n/a | n/a | n/a | yes (csim 1,024) |
| 17 | `pcam_17_poolcat` | **Changed:** run 16 + pool output packed by shift-and-concatenate. **Improved:** fits; LUT 2.34 M -> 236 K (pool3 559,639 -> 3,743) | 205,931 (stage sum, not measured) | dataflow, II=1 per stage | n/a | 235,529 (18.1%) | 400,324 (15.4%) | 189 (4.7%) | 768 (8.5%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | yes (csim 1,024) |
| 18 | `pcam_18_cosim` | **Changed:** run 17 + m_axi depth directives so cosim can run (RTL unchanged). **Result:** first RTL cosim; stages overlap only partly, the default depth-2 FIFOs make neighbouring stages stall each other | **83,177** (cosim, measured) | 83,177 | 398.9 | 235,529 (18.1%) | 400,580 (15.4%) | 189 (4.7%) | 768 (8.5%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 2/2 and 4/4 tiles; csim 1,024 |
| 19 | `pcam_19_fifo` | **Changed:** run 18 + five FIFO depths from cosim auto-sizing. **Limit:** the load -> conv1 FIFO (1,001) is still too small; the load stage still stalls | **60,599** (cosim, measured) | 60,599 | 547.5 | 236,150 (18.1%) | 401,413 (15.4%) | 198 (4.9%)* | 768 (8.5%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles |
| 20 | `pcam_20_fifo_tile` | **Changed:** run 19 + load -> conv1 FIFO holds one full tile (9,216). **Improved:** interval = conv4's stage time; the stages overlap fully | **39,952** (cosim, measured) | 39,952 | 830.4 | 236,150 (18.1%) | 401,413 (15.4%) | 198 (4.9%)* | 768 (8.5%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles |
| 21 | `pcam_21_oc2_conv4` | **Changed:** run 20 + conv4 computes 2 output channels per step (`OC_UNROLL` 1 -> 2). **Improved:** conv4 stage halved (39,949 -> 19,981); the bound moves to conv3 | **38,434** (cosim, measured) | 38,434 | 863.2 | 251,699 (19.3%) | 423,542 (16.2%) | 198 (4.9%)* | 853 (9.5%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles |
| 22 | `pcam_22_oc2_conv3` | **Changed:** run 21 + conv3 computes 2 output channels per step (`OC_UNROLL` 1 -> 2). **Improved:** conv3 stage halved (38,425 -> 19,225); the bound moves to conv1 | **37,345** (cosim, measured) | 37,345 | 888.4 | 273,338 (21.0%) | 446,206 (17.1%) | 198 (4.9%)* | 1,018 (11.3%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles |
| 23 | `pcam_23_oc8_conv1` | **Changed:** run 22 + conv1 computes 8 output channels per step (`OC_UNROLL` 4 -> 8). **Improved:** conv1 stage halved (37,345 -> 18,721); the bound moves to the load stage | **36,872** (cosim, measured) | 36,872 | 899.8 | 278,781 (21.4%) | 453,067 (17.4%) | 198 (4.9%)* | 1,094 (12.1%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles |
| 24 | `pcam_24_load8` | **Changed:** run 23 + the load stage reads 8 tile bytes per iteration (unroll 8 + cyclic split of the tile buffer; HLS widens the reads to 64 bits). **Improved:** read loop 27,651 -> 3,532 cycles; load stage 36,870 -> 12,755. Interval drops but stays 5,010 above the slowest csynth stage (conv5, 21,511); cause not yet identified | **26,521** (cosim, measured) | 26,521 | 1,251.0 | 281,118 (21.6%) | 452,797 (17.4%) | 207 (5.1%)* | 1,092 (12.1%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles |
| 25 | `pcam_25_oc2_conv5` | **Changed:** run 24 + conv5 computes 2 output channels per step (`OC_UNROLL` 1 -> 2). **Not improved:** conv5 stage halved in csynth (21,511 -> 10,759) but the measured interval moved only 11 cycles; the run 24 excess is not in conv5 | **26,510** (cosim, measured) | 26,510 | 1,251.5 | 296,669 (22.8%) | 474,891 (18.2%) | 207 (5.1%)* | 1,177 (13.0%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles |
| 26 | `pcam_26_wload8` | **Changed:** run 25 + conv weight copy as one flat loop, unroll 8 (64-bit reads). **Regressed (csynth):** reads widened, but stores to the weight arrays conflict: conv3-5 copies run at II=8 (no gain), conv2 copy not pipelined (4,684 -> 71,424). Weight copy 134,445 -> 200,801 cycles; LUT +143K. Reverted; cosim stopped | – (cosim stopped; tile stages = run 25) | – | – | 439,803 (33.7%) | 542,262 (20.8%) | 207 (5.1%)* | 1,225 (13.6%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | csim 1,024/1,024; no cosim |
| 27 | `pcam_27_fifo_x2` | **Changed:** run 25 + pool1 -> conv2 FIFO depth 3 -> 49 (4-tile cosim FIFO sizing). **Improved:** interval 26,510 -> 24,585; 4-tile latency = the sizing tool's prediction (713,619) exactly | **24,585** (cosim, measured) | 24,585 | 1,349.5 | 296,902 (22.8%) | 475,292 (18.2%) | 207 (5.1%)* | 1,177 (13.0%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles |
| 28 | `pcam_28_rd_outst64` | **Changed:** run 27 + `num_read_outstanding=64` on the gmem m_axi bundle (default 16). **Improved:** reads were single-beat at 4.44 cycles each (run 27 bus probe); tile read and weight load now ~4x faster. Interval 24,585 -> 19,987 = conv4's stage + 6; one-tile call 639,864 -> 182,055 cycles. *Update 2026-12-03 (user decision): shipping design; `.xo` exported (package step only, no re-synthesis). See Hardware handoff.* | **19,987** (cosim, measured) | 19,987 | 1,660.0 | 296,904 (22.8%) | 475,295 (18.2%) | 207 (5.1%)* | 1,177 (13.0%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles; **full test split 32,768/32,768** (C model, csim compiler g++ 6.2.0; see Hardware handoff, "Run 28 `.xo` provenance") |
| 29 | `pcam_29_frp` | **Changed:** run 28 + `style=frp` on the `SC_STEP` pipeline directive (aimed at the run 28 OCT link's worst path: conv4 stall enable -> `c4w` bank CE). **Not applied:** HLS accepted the line (HLS 200-1465) but built the five conv pipelines stall-style again with no message; conv4's `c4w_*_ce0` is still gated by `ap_block_pp0_stage0_11001` (RTL). Est. Fmax 291.39 -> 269.54 MHz. Stopped before cosim (stop rule). **Attempt 2 (same run, user decision): `#pragma HLS PIPELINE II=1 style=frp` in the source, cfg pipeline line removed:** csim 1,024/1,024, but csynth crashed in the HLS clang front end after 11 s (HLS 200-1715, `clang frontend command failed due to signal`); no RTL | – (cosim stopped) | – | – | 297,045 (22%) | 473,858 (18%) | 207 (5%) | 1,177 (13%) | 0 (0.0%) | 269.54 MHz est. — **not timing-closed** | csim 1,024/1,024; no cosim |
| 30 | `pcam_30_fcload` | **Changed:** run 27 + FC weight copy loop-interchanged (`ic` outer, `oc` inner): same bytes, same `fcw` entries; the FC `w_blob` read is no longer widened (csynth: "Fail — Stride is incompatible"). **Aim:** the run 27 card hang, which AIM counters located at the widened FC read (all 134,064 conv weight beats read, 5 FC reads outstanding). **Neutral (cosim):** interval unchanged; one-call latency +814 cycles (256 single-byte FC reads). Hardware effect not yet tested | **24,585** (cosim, measured) | 24,585 | 1,349.5 | 296,727 (22.8%) | 465,399 (17.8%) | 207 (5.1%)* | 1,177 (13.0%) | 0 (0.0%) | 291.39 MHz est. — **not timing-closed** (HLS 200-871) | **yes, RTL cosim** 3/3 and 4/4 tiles; **full test split 32,768/32,768** (C model, csim compiler g++ 6.2.0) |

| Run | Speedup vs 00 | Tiles/s @300 MHz | Source commit | Directives (verbatim) | Report note |
|---|---|---|---|---|---|
| 00 | 1.00x | 9.51 — **not timing-closed** | 4cacb5c | none | Numbers from classic flow `sol1` (2026-11-24), reproduced line-for-line by unified component `pcam_base` (2026-11-25). Warnings: HLS 200-871 x6 (clock over budget), HLS 200-885 x10 (II violation from gmem ports), HLS 200-960 x5 (cannot flatten `CONV_COL`/`FC_OC`). Default `vitis` auto-pipelining still applied: conv1 `CONV_OC_CONV_ROW_CONV_COL` II=1 with 59 DSP; several load/copy loops II=1; `VITIS_LOOP_239_24`/`VITIS_LOOP_240_25` II=3 (gmem-limited). |
| 01 | 0.993x | 9.44 — **not timing-closed** | 1ee636a | none | **Slower, +221,160 cycles/tile (+0.70%).** conv2 +147,456 and conv3 +73,728: inner `CONV_IC_CONV_KH_CONV_KW` depth 7 -> 9 (still II=1), so +2 cycles per output pixel. conv1 -24 (iteration latency 50 -> 26 (log Depth 51 -> 27), DSP 59 -> 15, no directive). conv4/conv5, load, pools unchanged. DSP 69 -> 29, BRAM_18K 292 -> 297, LUT -1,849, FF -3,397. HLS 200-960 x5 **still present** (`CONV_COL` in conv2-5 + `FC_OC`), so the padding did not make the nest perfect. Warnings: HLS 200-871 x7, 200-1016 x7, 200-885 x10, 200-960 x5, RTGEN 206-101 x5, SYN 201-103 x11; XFORM 203-561 x0 (was 27). `ZB_*` border stores deleted by the front end (border is zero via BRAM init). Archived as `run01_padfix_*`. See run 01 notes. |
| 02 | n/a (no csynth report) | n/a (no csynth report) | 1ee636a (source); config in this commit | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW` | **did not converge — killed at 60 min (watchdog console, not archived) scheduling conv4; auto-pipeline moved to `CONV_OC_CONV_ROW_CONV_COL` and fully unrolled `CONV_IC`.** No `pcam_infer_csynth.rpt`; no RTL. Performance (step 3) array partition reached 1,628,713 instructions (HLS 200-1995 WARNING). conv1-3 reached II=1 in scheduler messages only (not a report). Warnings (partial, run killed): HLS 200-885 x10, SYN 201-103 x7, 200-871 x1, 200-1016 x1, 200-960 x1 (`FC_OC` only; `CONV_COL` x4 gone), 200-1995 x1. Bit-exact is C-level only. Archived as `run02_unroll_k_*`. See run 02 notes. |
| 03 | 2.30x | 21.87 — **not timing-closed** | 1ee636a (source); config in this commit | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1` (new in this run) | **Faster: -18,054,120 cycles/tile vs run 01 (-56.8%), 2.30x vs 00.** Converged in 0h 1m 41s (v++). `CONV_IC` II=1, Depth 9 in all five convs (HLS 200-1470); no 214-291/214-186 on `CONV_IC`. conv2-5 faster vs run 01 (3.13x / 4.65x / 6.18x / 6.43x); **conv1 regressed as predicted, 147,482 -> 6,045,707 (+5,898,225, 41.0x)** and is now the largest stage. Outer `CONV_OC_CONV_ROW_CONV_COL` is not pipelined: 21-31 cycles per output pixel outside `CONV_IC`, 8,031,744 cycles/tile (58.6%). Inferred partitions: `c1w`..`c5w` complete dims 3,4; `x0p`/`p1p`..`p4p` cyclic 3 dims 2,3 (HLS 214-270, `directive:1:9`). BRAM_18K 297 -> 326, DSP 29 -> 31. Warnings: HLS 200-871 x8, 200-1016 x8, 200-885 x10 (LOAD_PARAMS only), 200-960 x6 (`CONV_COL` x5 incl. conv1 + `FC_OC`), SYN 201-103 x12, RTGEN 206-101 x5. Archived as `run03_pipe_ic_*`. See run 03 notes. |
| 04 | 3.75x | 35.66 — **not timing-closed** | 1ee636a (source); config in this commit | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off` (new in this run) | **Faster: -5,304,168 cycles/tile vs run 03 (-38.67%, 1.63x), 3.75x vs 00.** Converged in 0h 1m 40s (v++). Loop nest is now `CONV_OC` -> `CONV_ROW` -> `CONV_COL`, none flattened, none pipelined; XFORM 203-541 on `CONV_ROW`/`CONV_OC` gone (36 -> 26, all remaining in `pcam_infer`). **All three `urem_*_seq` dividers per conv are gone, not one as projected**: no `urem`/`udiv` op in any of the five `_s` schedules. The conv2 schedule shows `add 1` / `icmp_ult 3` / `select 0` on `phi_urem` (x) and `phi_urem24` (y), and `mul ..., 86` + `partselect` bits 8-12 for the index terms; reading these as incremental mod-3 counters and a reciprocal-multiply /3 is INFERENCE. Per output pixel `CONV_COL` iteration 20/33/49/81/80 (run 03 41/52/66/96/92). `Pipeline_CONV_IC` unchanged (II=1, Depth 9). All five convs faster (conv1 2.05x, conv2 1.57x, conv3 1.34x, conv4 1.18x, conv5 1.14x vs run 03); conv1 still largest (35.09% of the tile). BRAM_18K/DSP/URAM unchanged; LUT -4,678, FF -1,479, all in the five conv `_s` modules. Warnings: HLS 200-871 x8, 200-1016 x8, 200-885 x10 (LOAD_PARAMS only), 200-960 x1 (`FC_OC` only; `CONV_COL` x5 gone), SYN 201-103 x12, RTGEN 206-101 x5. Archived as `run04_noflat_col_*`. See run 04 notes. |
| 05 | 9.49x | 90.22 — **not timing-closed** | 1ee636a (source); config in this commit | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=4` (new in this run) | **Faster: -5,087,040 cycles/tile vs run 04 (-60.47%, 2.53x), 9.49x vs 00.** Converged in 0h 2m 12s (v++). **Unrequested tool action on conv1:** `CONV_IC` (trip 3 < factor 4) unrolled completely (HLS 214-359/214-186), its pipeline directive removed (HLS 214-189 WARNING), and `CONV_COL` auto-pipelined (HLS 214-376; HLS 200-1470 Target II = NA, Final II = 1, Depth = 14): **conv1 2,952,257 -> 173,825 (16.98x)**, 22.90 MAC/cycle (27 MACs per II=1 iteration). conv2-5: `CONV_IC` partially unrolled by 4 (HLS 214-188), II=1, Depth 10 (was 9), trip 4/8/16/16; overheads (a)/(b)/row/OC unchanged; conv2 1.50x, conv3 1.88x, conv4 2.37x, conv5 2.41x. **conv2 is now the largest stage (48.88%).** Inferred channel partitions: `c2w`..`c5w` cyclic 4 dim 2, `p1p`..`p4p` cyclic 4 dim 1, `x0p` complete dim 1; `c1w` no longer partitioned. DSP 31 -> 101, BRAM_18K 326 -> 408, LUT +28,383, FF +11,919. Warnings: HLS 214-189 x1 (new), 200-871 x5, 200-1016 x5, 200-885 x10 (LOAD_PARAMS only), 200-960 x1 (`FC_OC`), SYN 201-103 x12, RTGEN 206-101 x5; no 200-1995 WARNING. Archived as `run05_unroll_ic4_*`. See run 05 notes. |
| 06 | 20.58x | 195.65 — **not timing-closed** | 1ee636a (source); config in this commit | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=16` (edited in this run; was `factor=4`) | **Faster: -1,791,808 cycles/tile vs run 05 (-53.89%, 2.17x), 20.58x vs 00.** Converged in 0h 18m 30s (v++; run 05 0h 2m 12s). **conv2 (trip 16 = factor):** `CONV_IC` unrolled completely (HLS 214-359/214-186), its pipeline directive removed (HLS 214-189 WARNING), `CONV_COL` auto-pipelined (HLS 214-376; HLS 200-1470 Target II = NA, Final II = 1, Depth = 15). This is the run 05 conv1 mechanism, predicted in ladder 06 and the intended effect of the run, not an unrequested action: **conv2 1,625,217 -> 103,745 (15.67x)**, 102.34 MAC/cycle. conv3-5: `CONV_IC` partially unrolled by 16 (HLS 214-188), II=1, Depth 8/10/11, trip 2/4/4; conv4 1.54x, conv5 1.49x. **conv3 only 1.13x: overhead (a) 10 -> 15 and row cost 2 -> 3**; its `_s` FSM now issues 2,592 `p2p` loads per pixel before each `CONV_IC` call. **conv3 is now the largest stage (55.61%)** and the whole miss against the ~1.41-1.47M projection (actual ~0.06-0.12M above). Inferred partitions: `c4w`/`c5w` cyclic 16 dim 2, `p3p`/`p4p` cyclic 16 dim 1; `c3w` complete dim 2, `p1p`/`p2p` complete dim 1; `c2w` no longer partitioned. DSP 101 -> 342, BRAM_18K 408 -> 484, LUT +133,999 (+145.3%), FF +50,985. **HLS 200-1995 WARNING: Performance (3) 234,888 instructions** (run 05 25,565; run 02 1,628,713). Warnings: HLS 214-189 x2, 200-871 x3, 200-1016 x3, 200-885 x10 (LOAD_PARAMS only), 200-960 x1 (`FC_OC`), 200-1995 x1, SYN 201-103 x12, RTGEN 206-101 x5. Archived as `run06_unroll_ic16_*`. See run 06 notes. |
| 07 | 41.35x | 393.22 — **not timing-closed** | 1ee636a (source); config in this commit | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=32` (edited in this run; was `factor=16`) | **Faster: -770,432 cycles/tile vs run 06 (-50.24%, 2.01x), 41.35x vs 00.** **csynth_design completed (1169.58 s, log 1903), so the reports are valid; `export_design -flow none -format xo` (log 1904) then ran until the 60-min watchdog killed it (20:42:39; synth exit code 1 from the kill, operator-reported). No .xo was produced.** **conv3 (trip 32 = factor):** `CONV_IC` unrolled completely (HLS 214-359/214-186), its pipeline directive removed (HLS 214-189 WARNING), `CONV_COL` auto-pipelined (HLS 214-376; HLS 200-1470 Target II = NA, Final II = 1, Depth = 14), as predicted in ladder 07: **conv3 852,737 -> 72,321 (11.79x)**, 146.80 MAC/cycle. conv4/conv5: `CONV_IC` partially unrolled by 32 (HLS 214-188), trip 2, II=1, Depth 8; both `_s` FSMs now issue 5,184 `p3p`/`p4p` loads per pixel, read as the run 06 conv3 window-gather hoist (INFERENCE): overhead (a) 10 -> 15 / 9 -> 14, so **conv4 regressed 204,545 -> 214,529 (+9,984)** and conv5 is unchanged at 103,425. **conv4 is now the largest stage (28.12%).** Partitions: `c4w`/`c5w` and `p3p`/`p4p` now complete on the channel dim; `c3w` no longer partitioned. **LUT 422,231 = 97% of one SLR** (Multiplexer LUT 117,048). DSP 342 -> 583, **BRAM_18K 484 -> 349** (`c5w` moved from 144 BRAM banks to 576 LUTRAM banks), LUT +196,017 (+86.7%), FF +80,973. **HLS 200-1995 WARNING: Performance (3) 855,507 instructions** (run 06 234,888; run 02 1,628,713). Warnings: HLS 214-189 x3, 200-871 x5, 200-1016 x5, 200-885 x10 (LOAD_PARAMS only), 200-960 x1 (`FC_OC`), 200-1995 x1, SYN 201-103 x12, RTGEN 206-101 x5. Archived as `run07_unroll_ic32_*`. See run 07 notes. |
| 08 | = run 06 | = run 06 — **not timing-closed** | 1ee636a (source) and run 06 config, both unchanged since acce6b6 | = run 06 (no change) | **Export-only; nothing newly measured.** `.xo` from run 06's own synthesis (`export_design` 591.745 s), archived at `phase3_cloud/xo/pcam_06_unroll_ic16/pcam_infer.xo` (9,305,981 B, not committed). No v++ link run; post-link Fmax unknown. Exchange rate n/a (not a design point). See run 08 notes. |
| 09 | 41.90x | 398.43 — **not timing-closed** | 8557d67 (source and `pcam_09_icperlayer` config) | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`<br>(`syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=32` deleted in this run; replaced by `#pragma HLS UNROLL factor=IC_UNROLL` in the source, call sites 32/32/32/16/16) | **Faster: -9,984 cycles/tile vs run 07 (-1.31%, 1.013x), 41.90x vs 00; vs run 06 (the exported design) -780,416 (-50.90%, 2.04x).** `TILE_LOOP` 752,946, equal to the architect's prediction (made before synthesis but not committed to the repo before the run; see run 09 notes). **Every conv module equals an existing measurement:** conv1-3 173,825 / 103,745 / 72,321 = run 07, conv4/conv5 204,545 / 103,425 = run 06; the latency, loop, timing and utilisation tables of all ten conv rpts match those runs apart from names. The run 07 conv4 regression (+9,984) is gone. **csynth_design completed (log 1721): 1905.5 s elapsed vs 853 + 47 s CPU; conv3 scheduling 1292.49 s elapsed vs 364 s CPU; csim 1594 s elapsed (run 07 860 s). Cause not recorded; INFERENCE: competing load on the build machine. CPU time itself also rose (conv3 scheduling 364 s vs 200 s in run 07). The watchdog killed the process tree after `export_design` had started (log 1722-1723), before any .xo was written (policy).** **Dominates run 07 on cycles, LUT (-210,174, -49.8%), DSP (-160), FF (-97,400), at BRAM_18K +144** (`c5w` back on 144 BRAM banks); the rule 3 exchange rate is negative (no cost; see notes). Vs run 06: LUT -14,157 (-6.3%), DSP +81, BRAM_18K +9, FF -16,427. **LUT 48% of one SLR** (run 07 97%). LUT came in below the predicted ~222-234k: `c3w` left its 288 LUTRAM banks (Multiplexer -10,610, Memory -2,592 vs run 06). Partitions: `c4w`/`c5w`/`p3p`/`p4p` cyclic 16 (= run 06), `c3w` unpartitioned (= run 07). **HLS 200-1995 WARNING: Performance (3) 234,099 instructions** (run 07 855,507; run 06 234,888). Warnings: HLS 214-189 x3, 200-871 x4 (`POOL_COL3` no longer flagged), 200-1016 x4, 200-885 x10 (LOAD_PARAMS only), 200-960 x1 (`FC_OC`), 200-1995 x1, SYN 201-103 x12, RTGEN 206-101 x5; no duplicate-pragma warning. Zero-border re-check: same as run 06. Archived as `run09_icperlayer_*`. See run 09 notes. |
| 10 | 41.72x | 396.70 — **not timing-closed** | 8557d67 (source, unchanged); `pcam_10_uram` config committed in c0aa913 | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`<br>`syn.directive.bind_storage=location=pcam_infer variable=a1 type=ram_2p impl=uram`<br>`syn.directive.bind_storage=location=pcam_infer variable=a2 type=ram_2p impl=uram`<br>`syn.directive.bind_storage=location=pcam_infer variable=a3 type=ram_2p impl=uram`<br>`syn.directive.bind_storage=location=pcam_infer variable=a4 type=ram_2p impl=uram`<br>`syn.directive.bind_storage=location=pcam_infer variable=c2w type=ram_2p impl=uram`<br>`syn.directive.bind_storage=location=pcam_infer variable=c3w type=ram_2p impl=uram` (the six `bind_storage` lines new in this run; cfg lines 20-25) | **Slower: +3,296 cycles/tile vs run 09 (+0.44%, 0.9956x), 41.72x vs 00.** All six `bind_storage` lines applied (HLS 200-1465, synth log 96-106, cfg 20-25); URAM 0 -> 126, so the run is valid (Flow, D3). **BRAM_18K 493 -> 346 (-147), exactly as predicted; URAM 126 vs predicted 75 (miss):** the tool partitioned `a1`..`a4` cyclic 2 on dim 3 as well as dim 2 (HLS 214-270/214-248, log 278-292, 356-362; run 09 dim 2 only), so each became 4 banks (`a1` 4 x 36,864 words x 16 URAM, `a2` 4 x 18,432 x 8, both `RAM_2P_URAM_3R2W`; `a3` 4 x 9,216 x 4, `a4` 4 x 2,304 x 1, `1R1W`), plus `c2w` 2 (`1R1W`) and `c3w` 8 (`3R2W`). **Cycles:** II unchanged (1 everywhere), depth grew: conv1 `CONV_COL` Depth 14 -> 15 (log 811), 173,825 -> 175,361 (+1,536 = +1 per row); conv2 `CONV_COL` Depth 15 -> 16 (log 954) and +1 per OC, 103,745 -> 105,313 (+1,568); conv3 `CONV_COL` Depth 14 unchanged (log 1323), +3 per OC, 72,321 -> 72,513 (+192). conv4/conv5, load, pools (36,875 / 18,442 / 9,225 / 2,312), GAP, FC unchanged. **HLS 200-871: eight modules (run 09 four); four are new:** parameter load `VITIS_LOOP_270_9..` 2.550 ns (log 586, `c3w` store), pool1 `POOL_COL` 2.668 ns (log 849, `a1` bank load), pool2 `POOL_COL1` 2.550 ns (log 1138, `a2` bank load), conv3 `_s` 2.550 ns (log 1635, `c3w` load); conv1 `CONV_COL` estimate 2.553 -> 2.668 ns (log 812, `a1` bank store). Top-level estimate unchanged at 2.808 ns. **WARNING HLS 200-2042** ("Usage of URAM can potentially cause worse II ...", first at log 568) x466. LUT +471 (+0.22%), FF +2,505 (+0.78%), DSP unchanged. HLS 200-1995 WARNING: Performance (3) 234,381 instructions (log 154; run 09 234,099). csynth 665.8 s elapsed vs 516 + 46 s CPU (log 2235). Exchange rate: no speedup; 147 BRAM_18K freed for 126 URAM = 1.17 per URAM (predicted ~1.96). Zero-border re-check: same as run 09. Archived as `run10_uram_*`. See run 10 notes. |
| 11 | n/a (invalid run) | n/a (invalid run) — **not timing-closed** | e4dcf72 (source, run 11 prediction and `pcam_11_oc_conv1` config) | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`<br>(cfg identical to run 09; the change is in the source: `OC_UNROLL` template argument, call sites 4/1/1/1/1) | **INVALID (stop rule: conv1 CONV_COL Final II = 14 ≠ 1).** Not a design point; speedup and exchange rate n/a (invalid run). `TILE_LOOP` 1,103,506 (+350,560 vs run 09, +46.56%); the whole delta is conv1, 173,825 -> 524,385 (`CONV_OC` trip 4 x 131,096 + 1); conv2-5 103,745 / 72,321 / 204,545 / 103,425 = run 09; load, pools, GAP, FC = run 09. **Cause (measured):** HLS 200-885 `Unable to schedule 'load' operation 8 bit ('xv', pcam_infer.cpp:110) on array 'x0p' due to limited memory ports` at II = 1, 2, 3, 4, 11, 13 (synth log 856-866), then `Final II = 14, Depth = 30` on conv1 `CONV_COL` (log 868). The HLS 214-270/214-248 list (log 296-364) has no `x0p` entry; run 09 inferred complete d1 + cyclic 3 d2 + cyclic 3 d3 (run 09 log 314-320). `x0p` is now `x0p_U`, 1 bank x 28,812 words, 14 BRAM_18K (rpt line 1226; run 09 27 banks x 1,089 words); the pipeline module has only `x0p_address0`/`address1`, so 27 loads / 2 ports = II 14. Why the inference was lost is not reported by the tool (INFERENCE: the added `CONV_U` nest). The committed fallback (explicit `a1` partition) does not address this; `a1` would cap II at >= 4 anyway (INFERENCE). DSP 481 (conv1 `Pipeline_CONV_COL` 72 vs 15) shows the 4 MAC copies were built; c1w/c1b/c1m/c1s hoisted into 108 + 4 + 4 + 4 `_s` registers (per-OC overhead 56). Vs run 09: LUT +4,798 (+2.26%), FF +4,096, BRAM_18K -13 (`x0p` 27 -> 14), DSP +58 (conv1 +57, `LOAD_TILE` +1). Other committed stop thresholds also tripped (`TILE_LOOP`, conv1 `_s`, BRAM_18K, new HLS 200-871 module `LOAD_TILE` 2.692 ns; conv1 `CONV_COL` left the 200-871 list at 2.410 ns). HLS 200-1995 WARNING: Performance (3) 234,013 instructions. csynth 683.6 s elapsed vs 552 + 45 s CPU (log 1801); conv1 scheduling 5.838 s. Warnings: HLS 200-885 x16 (10 LOAD_PARAMS + 6 `x0p`), 200-871 x4, 200-1016 x4, 214-189 x3, 200-960 x1, 200-1995 x1, SYN 201-103 x12, RTGEN 206-101 x5. Zero-border re-check: pass (`x0p` 1 instance, `.dat` 28,812 all-zero entries). Archived as `run11_oc_conv1_*`. See run 11 notes. |
| 11b | 50.66x | 481.74 — **not timing-closed** | e4dcf72 (source, unchanged from run 11); `pcam_11b_oc_conv1_part` config and the 11b prediction committed in 871f12c (00:34:50), before csim (00:35:09) and csynth (00:52:57) | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW`<br>`syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`<br>`syn.directive.array_partition=location=pcam_infer variable=x0p type=complete dim=1`<br>`syn.directive.array_partition=location=pcam_infer variable=x0p type=cyclic factor=3 dim=2`<br>`syn.directive.array_partition=location=pcam_infer variable=x0p type=cyclic factor=3 dim=3`<br>`syn.directive.array_partition=location=pcam_infer variable=a1 type=cyclic factor=4 dim=1`<br>`syn.directive.array_partition=location=pcam_infer variable=a1 type=cyclic factor=2 dim=2` (the five `array_partition` lines new in this run; cfg lines 20-24; source call sites `OC_UNROLL` 4/1/1/1/1 as in run 11) | **Design point (one change under D1; agent's reading per user A2, 2026-11-30).** (Provisional until A2/A3; the fix beyond run 11's fallback satisfies A3 retroactively, committed in 871f12c before the run.) **Faster: -130,208 cycles/tile vs run 09 (-17.29%, 1.209x), 50.66x vs 00.** Not an invalid run: all five lines applied (HLS 200-1465, synth log 96-104, cfg 20-24); `x0p` HLS 214-248 complete d1 + cyclic 3 d2 + cyclic 3 d3 (log 260); `a1` 214-248 cyclic 4 d1 + cyclic 2 d2 (log 262); conv1 `CONV_COL` `Final II = 1, Depth = 14` (log 859); no HLS 200-885 on `x0p`/`a1`. **`TILE_LOOP` 622,738 = the predicted Depth-14 value; conv1 43,617 = predicted** (`CONV_OC` trip 4 x 10,904 + 1; `CONV_ROW` 113 x 96 as in run 09; per-OC overhead 56 vs 16). conv2-5 103,745 / 72,321 / 204,545 / 103,425, `LOAD_TILE` 27,725, pools 36,875 / 18,442 / 9,225 / 2,312, GAP 136, FC 133 = run 09. **No committed stop threshold tripped; kill not triggered.** DSP 480 is 1 below the predicted 481-493 range (inside the 460-495 stop band): conv1 +57 (15 -> 72), `LOAD_TILE` back to 0 (run 11 had +1). Vs run 09: LUT +8,397 (+3.96%; conv1 `_s` +7,957, pool1 +137, Multiplexer +303), FF +4,890 (+1.52%), DSP +57 (+13.48%), BRAM_18K 0 (`a1` 72 in 8 banks of 9 vs 2 of 36; `x0p` 27 = run 09). **Exchange rate vs run 09: 18.9% LUT per 1x, 64.4% DSP per 1x, 0 BRAM_18K** (06 -> 07: 85.8% / 69.8%; 05 -> 06: 124.4% / 204.2%; run 09 vs 07 was negative, see notes); cheapest positive-cost step in the ladder, does not trip rule 3 under A1. LUT 50% of one SLR. HLS 200-871: same four modules and estimates as run 09 (FC weight load 2.808, conv1 `CONV_COL` 2.553, conv2 2.643, conv3 2.466 ns); run 11's `LOAD_TILE` entry gone. HLS 200-1995 WARNING: Performance (3) 234,868 instructions. csynth 693.177 s elapsed vs 568 + 42 s CPU (log 1803); conv1 scheduling 4.68 s / 1 s CPU. Warnings 40 (= run 09): HLS 200-885 x10 (LOAD_PARAMS gmem only), 200-871 x4, 200-1016 x4, 214-189 x3, 200-960 x1, 200-1995 x1, SYN 201-103 x12, RTGEN 206-101 x5. Zero-border re-check: pass (same as run 09). Archived as `run11b_oc_conv1_part_*`. See run 11b notes. |
| 12 | 57.71x | 548.79 — **not timing-closed** | 5b5ab64 (source: conv2 call site `OC_UNROLL` 1 -> 4; component + cfg); prediction committed in dd672ba before 5b5ab64, csim (05:14) and csynth (05:30) | 11b's nine lines (cfg 16-24) plus<br>`syn.directive.array_partition=location=pcam_infer variable=p1p type=complete dim=1`<br>`syn.directive.array_partition=location=pcam_infer variable=p1p type=cyclic factor=3 dim=2`<br>`syn.directive.array_partition=location=pcam_infer variable=p1p type=cyclic factor=3 dim=3`<br>`syn.directive.array_partition=location=pcam_infer variable=a2 type=cyclic factor=4 dim=1`<br>`syn.directive.array_partition=location=pcam_infer variable=a2 type=cyclic factor=2 dim=2` (cfg 25-29, new in this run) | **Design point; prediction hit exactly on cycles.** `TILE_LOOP` 546,658 = predicted; conv2 27,665 = predicted (`CONV_OC` 8 x 3,458 + 1; `CONV_COL` Final II 1, Depth 15, log 1234). All other modules = 11b. **-76,080 cycles/tile vs 11b (1.139x), 57.71x vs 00.** Not invalid: all 5 lines applied (HLS 200-1465); `p1p` 214-248 complete d1 + cyclic 3 d2 + cyclic 3 d3 (log 272), 144 banks x 289 words; `a2` 214-248 cyclic 4 d1 + cyclic 2 d2 (log 274), 8 banks x 9,216 words x 5 BRAM_18K; HLS 200-885 x10 = 11b's LOAD_PARAMS gmem loops only. **No stop threshold tripped** (LUT 250,070 and FF 340,897 are below the predicted central ranges 252-271k / 345-363k but inside the stop bands; DSP 723 in 720-796; BRAM 497; URAM 0). Vs 11b: LUT +29,616 (+13.43%), FF +14,287 (+4.37%), DSP +243 (+50.6%; conv2 `_s` 81 -> 324), BRAM_18K +4. **Exchange rate vs 11b (rule 3 per A1): 96.5% LUT per 1x, 363.8% DSP per 1x, 5.8% BRAM_18K per 1x** — worse than 11b's 18.9% / 64.4% (and than 06 -> 07's 85.8% LUT): **series stop rule fires; runs 13-14 not run.** LUT 57.5% of one SLR (434,560). HLS 200-871: same four modules and estimates as 11b (2.808 / 2.553 / 2.643 / 2.466 ns). Performance (3) 216,568 instructions (predicted 400-700k; below the prediction and below 11b's 234,868 — noted, not a threshold). csynth 675.708 s elapsed / 530 + 48 s CPU (log 2050). Warnings 40, same mix as 11b. Zero-border re-check: pass. Archived as `run12_oc_conv2_part_*`. See run 12 notes. |
| 13 | n/a | n/a | fa6ddc4 (source); 5ef6d1c (component, prediction) | `syn.directive.unroll=location=conv3x3_stream/SC_KH`<br>`syn.directive.unroll=location=conv3x3_stream/SC_KW`<br>`syn.directive.pipeline=location=conv3x3_stream/SC_IC II=1`<br>`syn.directive.loop_flatten=location=conv3x3_stream/SC_COL off` | Killed at the 60-min cap in code transformations (instructions 25,587 -> 377,334). Uncapped retry: out of memory (83.65 GB) at 138 min. |
| 14 | n/a (not measured) | n/a — **not timing-closed** | 674946e; 72ff161 | `syn.directive.pipeline=location=conv3x3_stream/SC_STEP II=1` | LUT 179.6%: does not fit. |
| 15 | n/a | n/a | 48aad34; 1c226e4 | = run 14 | Compiler out of memory; partial design-size report only. |
| 16 | n/a | n/a | 1ba2e61; 7d10496 | = run 14 | Compiler out of memory; partial design-size report only. |
| 17 | n/a (not measured) | n/a — **not timing-closed** | d040062; 5b8541a | = run 14 | Fits. Cosim needed m_axi depths (run 18). |
| 18 | 379.31x | 3,606.8 — **not timing-closed** | d040062; 07ac016 | run 14 + `syn.directive.interface=pcam_infer w_blob mode=m_axi bundle=gmem depth=134320`<br>`syn.directive.interface=pcam_infer p_blob mode=m_axi bundle=gmem depth=1298`<br>`syn.directive.interface=pcam_infer tiles mode=m_axi bundle=gmem depth=110592`<br>`syn.directive.interface=pcam_infer scores mode=m_axi bundle=gmem depth=8` | Interval = (lat 4 tiles 941,055 - lat 2 tiles 774,702) / 2. 6.57x run 12. |
| 19 | 520.63x | 4,950.6 — **not timing-closed** | d040062; b391632 | run 18 + `syn.directive.stream=run_tiles s_x1 depth=1001`<br>`syn.directive.stream=run_tiles s_x2 depth=3`<br>`syn.directive.stream=run_tiles s_x3 depth=41`<br>`syn.directive.stream=run_tiles s_x4 depth=14`<br>`syn.directive.stream=run_tiles s_x5 depth=3` | Interval = lat 4 tiles 860,469 - lat 3 tiles 799,870. 0.73x run 18; 1.52x conv4. |
| 20 | 789.68x | 7,509.0 — **not timing-closed** | d040062; 2411c5d | run 19, s_x1 depth 1001 -> `syn.directive.stream=run_tiles s_x1 depth=9216` | Interval = lat 4 tiles 797,571 - lat 3 tiles 757,619. 13.68x run 12; = conv4 stage (39,949) + 3. |
| 21 | 820.87x | 7,805.6 — **not timing-closed** | 881e697 (source + component) | = run 20 cfg; source: conv4 `conv3x3_stream<64, 64, 12, 12, 16, 2>` | Interval = lat 4 tiles 789,563 - lat 3 tiles 751,129. 1.04x run 20; 14.22x run 12; = conv3 stage (38,425) + 9. |
| 22 | 844.81x | 8,033.2 — **not timing-closed** | fb03c4b (source + component) | = run 21 cfg; source: conv3 `conv3x3_stream<32, 64, 24, 24, 32, 2>` | Interval = lat 4 tiles 784,360 - lat 3 tiles 747,015. 1.03x run 21; 14.64x run 12; = conv1 stage (37,345) exactly. |
| 23 | 855.64x | 8,136.3 — **not timing-closed** | eb0234d (source + component) | = run 22 cfg; source: conv1 `conv3x3_stream<3, 16, 96, 96, 32, 8>` | Interval = lat 4 tiles 772,139 - lat 3 tiles 735,267. 1.01x run 22; 14.83x run 12; = load stage (27,651 reads + 9,219 emits) + 2. |
| 24 | 1,189.60x | 11,311.8 — **not timing-closed** | b2f439e (source + component) | = run 23 cfg; source: `load_tile_stream` `LS_READ_P` `UNROLL factor=8` + `ARRAY_PARTITION variable=buf cyclic factor=8 dim=2` | Interval = lat 4 tiles 728,524 - lat 3 tiles 702,003. 1.39x run 23; 20.61x run 12. Not equal to any csynth stage (max conv5 21,511, +5,010). |
| 25 | 1,190.09x | 11,316.5 — **not timing-closed** | c285db2 (source + component) | = run 24 cfg; source: conv5 `conv3x3_stream<64, 128, 6, 6, 16, 2>` | Interval = lat 4 tiles 725,444 - lat 3 tiles 698,934. 1.0004x run 24. 6,529 above the slowest csynth stage (conv4 19,981). |
| 26 | – | – | cfadeb0 (source + component); reverted in the next commit | = run 25 cfg; source: `LOAD_CONV_W` flat loop `_Pragma("HLS UNROLL factor=8")` | csynth only. Per-call weight copy +66,356 cycles (~221 µs at 300 MHz) vs run 25. Not kept. |
| 27 | 1,283.28x | 12,202.6 — **not timing-closed** | 2507fc3 (cfg + component) | run 25 cfg with `syn.directive.stream=run_tiles s_x2 depth=49` | Interval = lat 4 tiles 713,619 - lat 3 tiles 689,034. 1.08x run 25; 22.24x run 12. 4,604 above conv4's stage (19,981). |
| 28 | 1,578.49x | 15,009.8 — **not timing-closed** | 04b65eb (cfg + component) | run 27 cfg with `num_read_outstanding=64` on all four `syn.directive.interface` lines (one bundle) | Interval = lat 4 tiles 242,016 - lat 3 tiles 222,029. 1.23x run 27; 27.35x run 12. = conv4 stage (19,981) + 6. |
| 29 | – | – | 76aa332 (cfg + component) | run 28 cfg with `syn.directive.pipeline=location=conv3x3_stream/SC_STEP II=1 style=frp` | frp not applied to the conv pipelines (RTL check); no performance figure. Archived `run29_frp_csynth.rpt`, `run29_frp_synth.log`. |
| 30 | 1,283.28x | 12,202.6 — **not timing-closed** | fc31f85 (source + component) | = run 27 cfg; source: FC weight copy `for ic { for oc { fcw[oc][ic] = w_blob[WOFF_FC + oc * FC_IN + ic]; } }` | Interval = lat 4 tiles 714,433 - lat 3 tiles 689,848 = run 27's exactly. FC load 331 cycles, FF 10,801 -> 896. Archived `run30_fcload_*`. |

## Run 00 notes (2026-11-24, baseline — `pcam_base`, classic `sol1`)

Original classic-flow log conventions (preserved from the first version of
this log):

One pragma change per synthesis run (CLAUDE.md §1). Every number below comes
from Vitis HLS 2023.2 (Build 4023990) synthesis reports, part
`xcu280-fsvh2892-2L-e`, target clock 3.33 ns (300 MHz), flow target `vitis`.

Reproduce a row: from `phase2_hls/scripts/`,
`vitis_hls -f run_hls.tcl -tclargs synth` (runs a 16-tile debug csim, then
`csynth_design`). Source of truth per run:
`pcam_infer_prj/sol1/syn/report/pcam_infer_csynth.rpt`.
Run 1 (baseline) reports are archived in `run1_baseline_pcam_infer_csynth.rpt` and `run1_baseline_csynth.rpt` (pcam_infer_prj/ is gitignored).

Column notes:
- **Latency** is the per-tile `TILE_LOOP` iteration latency in cycles. The
  top-level latency reports `?` because the tile count is a runtime argument.
- **II** is the top-level interval. `TILE_LOOP` is not pipelined, so the
  interval between tiles equals the per-tile latency.
- Utilization percentages are of the whole U280 device. The per-SLR figure is in
  the notes.
- **Fmax** is the HLS estimate (`HLS 200-789`), not a post-route result.

Original row, as logged (classic-flow run numbering, Run 1 = run 00):

| Run | What changed | Latency (cycles/tile) | II | LUT | FF | BRAM_18K | URAM | DSP | Fmax (est.) | Bit-exact | Notes |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 | Baseline, no pragmas | 31,549,338 | not pipelined (= latency) | 63,254 (4%) | 276,350 (10%) | 292 (7%) | 0 (0%) | 69 (~0%) | 356.13 MHz (2.808 ns est. vs 3.33 ns target) | yes (1,024 tiles, csim -O2) | See run 1 notes below. |

Run 1 notes:

- **Full-split status:** full 32,768-tile verification is pending a working
  fast native build. The native `-O2` g++ 8.3.0 build ran at 0.79 s/tile.
  It passed 256/256 bit-exact, but the full run was stopped unfinished.
- **Per-SLR utilization:** BRAM 21%, DSP 2%, FF 31%, LUT 14%, URAM 0%.
- **Timing warning:**
  `HLS 200-871`: estimated clock period 2.808 ns exceeds the effective
  delay budget of 2.431 ns (3.33 ns target minus 0.899 ns uncertainty).
- **No pragmas, but tool defaults still apply.** The source has no pragmas
  or directives, but the `vitis` flow's default auto-pipelining still
  pipelined inner loops:
  - conv1 `CONV_OC_CONV_ROW_CONV_COL` reached II=1 with 59 DSP.
  - Several load and copy loops reached II=1.
  - `VITIS_LOOP_239_24` and `VITIS_LOOP_240_25` reached II=3, limited by
    `gmem` ports (`HLS 200-885`).
- **Dominant stages** (cycles per tile):

  | Stage | Cycles |
  |---|---|
  | conv2 (16→32 @48×48) | 11,870,211 |
  | conv3 (32→64 @24×24) | 11,243,523 |
  | conv4 (64→64 @12×12) | 5,465,091 |
  | conv5 (64→128 @6×6) | 2,727,939 |
  | conv1 (3→16 @96×96) | 147,506 |

- **Warnings:** 0 critical warnings. The other 70 warnings by ID:

  | ID | Count | Kind |
  |---|---|---|
  | HLS 200-1016 | 6 | critical-path report |
  | HLS 200-871 | 6 | clock estimate over budget |
  | HLS 200-885 | 10 | II violation from gmem ports |
  | HLS 200-960 | 5 | cannot flatten `CONV_COL` or `FC_OC` (imperfect loop nest) |
  | XFORM 203-561 | 27 | loop bound updates |
  | SYN 201-103 | 11 | name legalization |
  | RTGEN 206-101 | 5 | AXI reset and power-on register init |

## Run 01 notes (`pcam_01_padfix`)

- **Source change:** commit 1ee636a, on top of 4cacb5c (the run 00
  source). No directives; the change is in the shared source, so it
  affects every later run.
- **Padded buffers:** `x0p[3][98][98]`, `p1p[16][50][50]`,
  `p2p[32][26][26]`, `p3p[64][14][14]`, `p4p[64][8][8]`. In the C model
  the border is zeroed once per call (`ZERO_BORDERS`). This is not true of
  the synthesized RTL; see the hardware contract under Results. The
  `CONV_KW` bounds branch is gone.
- **Storage cost:** +12,620 B on-chip vs unpadded (x0 +1,164, p1 +3,136,
  p2 +3,200, p3 +3,328, p4 +1,792). Any BRAM change in this row must not be
  credited to removing the branch.
- **Static checks:** `static_assert`s on `ACT_MIN == 0` and
  `H1 == TILE_H == TILE_W`.
- **Native checks:** native g++ build 64/64 bit-exact. A scratch variant with
  a 0xFF border failed 16/16, which proves the border is actually read.
- **Reviewer caveats:**
  - The `ZB_C` nest is imperfect; expect `HLS 200-960` on the `ZB_*` loops.
  - The border-zeroed-once scheme (C model; in RTL the border comes from
    the BRAM init, see Results) must be moved into the producer stage
    before any DATAFLOW: PIPO buffers would get un-zeroed borders, and two
    writers (zeroing + producer) violate single-producer.
- **Results (2026-11-29).** Sources: `run01_padfix_pcam_infer_csynth.rpt`,
  `run01_padfix_csynth.rpt`, `run01_padfix_synth.log` (v++ total
  0h 1m 44s, exit 0) and `run01_padfix_csim.log`. Baseline for every
  comparison: `run1_baseline_*.rpt` and the run 00 notes.
  - The two archived `.log` files are console captures of the v++
    (synth) and vitis-run (csim) output. Each starts with a 7-line banner
    and has CRLF line endings. Apart from that, their content is identical
    to the component's `logs/hls_compile.log` and `logs/hls_run_csim.log`.
- **Bit-exact:** the csim log shows `tiles : 1024`,
  `PASS: 1024/1024 tiles bit-exact against the golden model` and
  `CSim done with 0 errors`. It ran in release mode with `-O2` and took
  17m 25s.
- **Cycles/tile:** `TILE_LOOP` iteration latency is 31,770,498, up from
  31,549,338: +221,160 (+0.70%), speedup 0.993x. The whole delta is in
  three conv layers: conv1 -24, conv2 +147,456 and conv3 +73,728, which
  sums to +221,160. Load, pools, GAP and FC are unchanged.
- **Per-layer conv latency** (cycles/tile, module latency):

  | Stage | Run 00 | Run 01 | Delta |
  |---|---|---|---|
  | conv1 (3→16 @96×96) | 147,506 | 147,482 | -24 |
  | conv2 (16→32 @48×48) | 11,870,211 | 12,017,667 | +147,456 |
  | conv3 (32→64 @24×24) | 11,243,523 | 11,317,251 | +73,728 |
  | conv4 (64→64 @12×12) | 5,465,091 | 5,465,091 | 0 |
  | conv5 (64→128 @6×6) | 2,727,939 | 2,727,939 | 0 |

- **Why conv2 and conv3 got slower (from the reports):**
  - In conv2 and conv3, the inner `CONV_IC_CONV_KH_CONV_KW` pipeline got
    deeper: iteration latency 7 -> 9 (HLS 200-1470 `Depth = 9`). It is
    still II=1, with trip counts 144 and 288.
  - So the per-output-pixel `CONV_OC_CONV_ROW_CONV_COL` iteration grew
    161 -> 163 (conv2) and 305 -> 307 (conv3): +2 cycles per output
    pixel. That is 2 x 73,728 = +147,456 and 2 x 36,864 = +73,728.
  - conv4 and conv5 keep depth 7 and iterations 593 and 592.
  - Hypothesis, not shown by any report: the extra two stages likely come
    from padded-row address arithmetic (row strides 50 and 26).
  - The conv2 and conv3 inner pipelines also grew from 1 to 2 DSP each.
    Their estimated clock went 2.523 -> 2.793 ns (conv2) and 2.794 ns
    (conv3), and module slack went -0.09 -> -0.36 ns.
- **conv1:** the flattened `CONV_OC_CONV_ROW_CONV_COL` is still II=1 over
  147,456 iterations. Iteration latency went 50 -> 26 (log Depth
  51 -> 27). Module DSP went 59 -> 15,
  FF 7,720 -> 4,565 and LUT 8,052 -> 6,524. The tool did this by itself;
  there is no directive in this run.
- **Totals vs run 00:**

  | Resource | Run 00 | Run 01 | Delta |
  |---|---|---|---|
  | DSP | 69 | 29 | -40 |
  | BRAM_18K | 292 | 297 | +5 |
  | LUT | 63,254 | 61,405 | -1,849 (-2.9%) |
  | FF | 276,350 | 272,953 | -3,397 (-1.2%) |
  | URAM | 0 | 0 | 0 |

  - The DSP drop is conv1 (-44). It is partly offset by conv2 and conv3
    (+1 each) and by the pool modules `POOL_COL` and `POOL_COL1`
    (`pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL` / `..._COL1`), which
    go 0 -> 1 DSP each and write into the padded `p1p` / `p2p`.
  - The BRAM increase is all in the Memory section, 262 -> 267: p1 -> p1p
    18 -> 20, p2 -> p2p 9 -> 11, p3 -> p3p 5 -> 6. It comes from the
    padded buffers (+12,620 B), not from removing the branch. Per-SLR
    BRAM is 22% (was 21%).
- **KEY FINDING: HLS 200-960 is not fixed.**
  - `Cannot flatten loop 'CONV_COL' ... the outer loop is not a perfect loop because there is nontrivial logic before entering the inner loop`
    still fires for all four conv2-5 instantiations
    (`conv3x3_requant<16,32,48,48>`, `<32,64,24,24>`, `<64,64,12,12>`,
    `<64,128,6,6>`). `FC_OC` also still fires: 5 in total, the same as
    run 00.
  - So the `CONV_KW` bounds branch was not the cause of 200-960. It sat
    inside the inner pipelined `CONV_IC_CONV_KH_CONV_KW` nest, so it could
    not be the logic "before entering the inner loop". XFORM 203-561 went
    27 -> 0, which is consistent with the branch being gone.
  - The tool's text only says "nontrivial logic before entering the inner
    loop". Hypothesis: the `acc` = bias load/init before the `CONV_IC`
    nest is the plausible candidate. The requantize/store comes after the
    inner loop, so the message does not implicate it.
  - The run 01 premise ("removes the bounds branch, makes the loop nest
    perfect") was not borne out.
  - No HLS 200-960 was reported on any `ZB_*` loop. The reviewer caveat
    above did not materialise; see the ZB entry below.
- **Timing:** the top-level estimate is unchanged at 2.808 ns
  (356.13 MHz, HLS 200-789). It is still set by the FC weight-load module
  `pcam_infer_Pipeline_VITIS_LOOP_264_21_VITIS_LOOP_265_22`. HLS 200-871
  now names a different set of modules:
  - New: `POOL_COL` and `POOL_COL1` (2.692 ns each).
  - Worse: conv2 and conv3 inner pipelines (2.793 and 2.794 ns, were
    2.523).
  - Better: the conv4 inner pipeline (2.474 ns, was 2.523).
  - No longer flagged: the conv5 inner pipeline.
  - Unchanged: `POOL_COL3` (2.608 ns).
  - `POOL_COL2` has no 200-871 in either run.
- **Warnings (from `run01_padfix_synth.log`):** 0 critical warnings and
  45 warnings in total (run 00: 70). The run 00 counts come from the
  classic `sol1` log.

  | ID | Run 00 | Run 01 | Kind |
  |---|---|---|---|
  | HLS 200-1016 | 6 | 7 | critical-path report (one per 200-871) |
  | HLS 200-871 | 6 | 7 | clock estimate over budget |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports |
  | HLS 200-960 | 5 | 5 | cannot flatten `CONV_COL` x4 / `FC_OC` x1 |
  | XFORM 203-561 | 27 | 0 | loop bound updates (all were in `conv3x3_requant`) |
  | SYN 201-103 | 11 | 11 | name legalization |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init |

  - The 10 HLS 200-885 are the same kind as in run 00: two per loop on
    `VITIS_LOOP_269_24` .. `VITIS_LOOP_273_28` (the LOAD_PARAMS loops,
    lines 269-273; lines 239-243 in run 00). These are `gmem` bus-request
    II violations, and those loops still finish at II=3.
- **ZERO_BORDERS / `zero_border` (`ZB_*`): absent from the synthesized
  design, so no latency is reported for them.** The reports alone do not
  show where they went; the front-end database below does.
  - `csynth_design_size.rpt` lists `zero_border<3,96,96>`,
    `<16,48,48>`, `<32,24,24>`, `<64,12,12>` and `<64,6,6>`
    (pcam_infer.cpp:129). Each has 148 instructions at Compile/Link and
    nothing in any later phase.
  - No report, instance, loop table or log message names `ZB_*`,
    `ZERO_BORDERS` or a `VITIS_LOOP` at lines 129-140 or 283-289.
  - `pcam_infer.verbose.sched.rpt` has no operation at those lines. The
    only constant-0 stores at top level are loop-counter inits.
  - **The front end deleted the border stores.**
    - The five `zero_border` calls and their stores are present in
      `.autopilot/db/pcam_infer.pp.0.cpp` and in `a.g.ld.5.gdce.bc`.
    - They are absent from `a.o.1.tmp.bc`. No `store i8 0` remains there;
      the only stores to `p1p`..`p4p` are pool interior stores, and the
      only stores to the `x0p` banks are LOAD_TILE stores.
    - `cmplx.3.000.fe.link.json` lists `zero_border` with 4 stores per
      instance, but `cmplx.3.001.fe.unroll-raw.json` does not list it.
    - There is no HLS 214-178 inline message for `zero_border`.
    - So the front end deleted the stores before Unroll/Inline step 1, and
      no tool message says why. The reports above are consistent with
      this; they do not explain it.
    - Inference: the arrays are zero-initialised statics, and every other
      store writes only the interior `[y+1][x+1]`. Storing 0 to the border
      is therefore provably redundant.
    - The deleted stores were outside `TILE_LOOP`, so they could not
      affect Cycles/tile.
  - **Hardware contract (verified from RTL):**
    - The `p1p`..`p4p` RAMs and the `x0p` bank module are initialised via
      `$readmemh` from all-zero `.dat` files: p1p 40,000, p2p 21,632,
      p3p 12,544, p4p 4,096 and x0p bank 1,089.
    - The RAM reset port is unused.
    - The `p*p` write enables are driven only by the four pool instances.
      The `x0p` bank write enables are driven only by LOAD_TILE.
    - So the borders are zero because of the bitstream-loaded BRAM initial
      contents. No logic ever writes them.
  - **Consequences (inference):**
    - Safe across repeated kernel invocations after one xclbin load.
    - Not valid under DATAFLOW, PIPO or streams: the producer must write
      the border itself.
    - Check URAM initialisation semantics before binding any `p*p` buffer
      to URAM.
  - RTL co-sim also loads the zero `.dat` files, so it cannot tell the
    two cases apart. The meaningful hardware check is several kernel
    invocations after a fresh xclbin load (Phase 3).
- **What the tool did unasked:**
  - Re-scheduled conv1: iteration latency 50 -> 26 (log Depth 51 -> 27)
    with 15 DSP.
  - Added a DSP to each conv2/conv3 inner pipeline and to `POOL_COL` and
    `POOL_COL1`.
  - Emitted no XFORM 203-561 bound updates.
  - Deleted the `zero_border` border stores in the front end, before
    Unroll/Inline step 1 (see above). This was not an inline; no
    HLS 214-178 names `zero_border`.
  - As in run 00, the `vitis` flow auto-pipelined `CONV_KW` / `CONV_COL`
    and the load/copy loops (HLS 214-376).
  - As in run 00 (x0 there), it partitions `x0p` into 27 banks (HLS
    214-248): complete on dim 1, cyclic factor 3 on dims 2 and 3.
  - The conv1 inner `CONV_IC`, `CONV_KH` and `CONV_KW` are completely
    unrolled (HLS 214-186).
- **Status:** dead end for performance (see Dead ends). The run stays in
  the table because its source (commit 1ee636a) is the base for later
  runs.

## Run 02 notes (`pcam_02_unroll_k`, 2026-11-29) — did not converge

- **Sources:** `run02_unroll_k_synth.log` (v++ console capture),
  `run02_unroll_k_csim.log` (vitis-run console capture) and
  `run02_unroll_k_csynth_design_size.rpt` (the partial design-size report
  the killed run left behind). Line numbers below follow Python
  `splitlines()`: each CRLF is one line break and each additional lone CR
  is another, giving 1,460 lines for the synth log. The two `.log` files
  contain `\r\r\n` sequences, so `grep -n` (LF only) gives smaller numbers.
- **Change:** clone of `pcam_01_padfix` (same source, 1ee636a) plus two
  directive lines, one paired change approved by the user:
  `syn.directive.unroll=location=conv3x3_requant/CONV_KH` and
  `syn.directive.unroll=location=conv3x3_requant/CONV_KW` (synth log 96,
  98, from `hls_config.cfg` lines 16-17). HLS 214-186 confirms both loops
  are completely unrolled with a factor of 3 in all five conv instances
  (synth log 146-164).
- **Bit-exact (C-level only):** csim with `-O2` printed `tiles : 1024`,
  `PASS: 1024/1024 tiles bit-exact against the golden model` and
  `CSim done with 0 errors` (csim log 163, 185, 187); 895.831 s (log 191).
  No RTL was produced, so nothing beyond the C model was verified.
- **Synthesis killed by the 60-min watchdog** (watchdog console output
  `ELAPSED_MIN: 60.0`; not in the archived logs). The run got past
  Architecture Synthesis (synth log 536) and into hardware synthesis
  (538). It had finished scheduling conv1-3 and was scheduling
  `conv3x3_requant_64_64_12_12_s` (conv4, the 4th of 5 convs) when it was
  killed (`Implementing module` at 1136; last line 1460 is
  `Pipelining loop 'CONV_OC_CONV_ROW_CONV_COL'`). There is no
  `pcam_infer_csynth.rpt`, so cycles/tile, II, resources and Fmax are all
  n/a. The watchdog's `WATCHDOG: 60 min reached` line was not written
  (Tee-Object IOException, file lock); the kill itself took effect.
  Operator observation (not in any log): no vitis/v++ processes remained
  afterwards.
- **KEY FINDING: the tool moved the pipeline outward and unrolled
  `CONV_IC` on its own.**
  - The `vitis` flow auto-pipelined `CONV_COL` (HLS 214-376, synth log
    190), then reported `Loop 'CONV_IC' is marked as complete unroll
    implied by the pipeline pragma` (HLS 214-291, log 232). HLS 214-186
    unrolled `CONV_IC` completely by 64/64/32/16/3 in conv5/conv4/conv3/
    conv2/conv1 (log 238-246).
  - `CONV_OC`, `CONV_ROW` and `CONV_COL` were made perfect and flattened
    (HLS 200-2061 log 440-458, XFORM 203-541 log 516-534). The pipelined
    loop is `CONV_OC_CONV_ROW_CONV_COL` in every conv (SCHED 204-61 at 812,
    922, 1111, 1460).
  - Each pipelined iteration therefore does C_in x 9 MACs:
    27/144/288/576/576 for conv1-5. XFORM 203-11 balanced exactly that many
    expressions per conv (log 376-384; line 374 is `pcam_infer`).
  - Explanation (inference, not printed by the tool): with `CONV_KH`/`CONV_KW`
    gone, `CONV_IC` (trip 3/16/32/64/64) is the innermost loop. The outward
    move is *consistent with* the default auto-pipeline threshold
    (`syn.compile.pipeline_loops`, default 64; the value is not printed in
    the log). It is not shown to follow a simple trip-count rule: conv4 and
    conv5 have trip exactly 64, and there is only one 214-376 message
    (log 190), because 214-376 is emitted once per source loop, not per
    template instance.
  - Corroboration from earlier runs: in run 00 and run 01, conv1 (IC x 9 =
    27 iterations) was pipelined outward at `CONV_OC_CONV_ROW_CONV_COL`,
    while conv2-5 (IC x 9 = 144-576) were pipelined at
    `CONV_IC_CONV_KH_CONV_KW` (`run01_padfix_synth.log` 88-89, 110-117,
    505, 543, 605, 658, 723; run 00 notes).
  - **Inferred array partitions (HLS 214-270, log 248-318; applied,
    HLS 214-248, log 320-348):**
    - `c1w`..`c5w`: complete on dims 2, 3 and 4.
    - `x0p`, `p1p`, `p2p`, `p3p`, `p4p`: complete on dim 1, cyclic factor 3
      on dims 2 and 3 (p1p has the same three as the others, log 290-294).
    - `a1`..`a4`: cyclic factor 2 on dim 2.
    - `a5`: complete on dims 2 and 3.
- **Design size** (`run02_unroll_k_csynth_design_size.rpt`, matching
  HLS 200-1995 at synth log 114-144):
  - Performance (3) array partition: **1,628,713** instructions, flagged
    `*` (over the 100,000 `design_size_maximum_warning` threshold;
    WARNING at log 138). After Performance (4) simplification: 78,211.
  - Per function, Performance column (the final Performance value; the
    `pcam_infer` row is 78,211): conv1 925, conv2 4,552, conv3 9,016,
    conv4 17,944, conv5 18,171. All five are 170 after Array/Struct.
- **Scheduler results reached (scheduler messages, not a csynth report):**

  | Conv | `CONV_OC_CONV_ROW_CONV_COL` | Scheduling time | Log line |
  |---|---|---|---|
  | conv1 | II=1, Depth 27 | 1.652 s | 814, 816 |
  | conv2 | II=1, Depth 26 | 127.588 s | 923, 925 |
  | conv3 | II=1, Depth 24 | 803.718 s | 1112, 1114 |
  | conv4 | unfinished at kill | — | 1136-1460 |
  | conv5 | not reached | — | — |

  Scheduling time grows with the unrolled `CONV_IC` width. No cycles/tile,
  MAC/cycle or speedup is computed from these lines: there is no module
  latency for any conv, and conv4/conv5 were never scheduled.
- **Warnings (from `run02_unroll_k_synth.log`; counts are partial
  because the run was killed during scheduling):** 0 critical warnings,
  21 warnings in total.

  | ID | Run 01 | Run 02 (partial) | Kind |
  |---|---|---|---|
  | HLS 200-1016 | 7 | 1 | critical-path report (one per 200-871) |
  | HLS 200-871 | 7 | 1 | clock estimate over budget (2.808 ns, log 642) |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports (LOAD_PARAMS loops 269-273) |
  | HLS 200-960 | 5 | 1 | cannot flatten `FC_OC` only (log 512) |
  | HLS 200-1995 | 0 | 1 | design size over threshold (log 138) |
  | XFORM 203-561 | 0 | 0 | loop bound updates |
  | SYN 201-103 | 11 | 7 | name legalization |
  | RTGEN 206-101 | 5 | 0 | AXI reset/power-on init (RTL generation never reached) |

  - HLS 200-960 is emitted before hardware synthesis in both runs (run 02
    log 512 < 538), so its count is complete. The four `CONV_COL` 200-960
    warnings are gone because the conv nest was flattened (see above).
    The cause is the tool's flattening, not a source fix.
  - The 200-871/200-1016 counts cover only the modules scheduled before
    the kill.
- **Consequence for the ladder.** Planned run 03 (`partition_window`) is
  superseded; whether it is needed depends on where the pipeline lands, so
  revisit. In run 02 the tool itself partitioned the weights completely on
  dims 2, 3 and 4, and the padded inputs cyclic 3 on dims 2 and 3. Planned
  run 04 (`unroll_ic` factor 4) is superseded for the same reason: in run 02
  `CONV_IC` was already unrolled completely; revisit once the pipeline
  location is pinned. Proposed replacement run 03 is
  **`pcam_03_pipe_ic`**: `pcam_02_unroll_k` +
  `syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`. This pins
  the pipeline at the IC level, so KH x KW (9 MACs) is the per-cycle work
  and the flattening/IC unroll should stop. It is the run 02 intent made
  convergent. Everything below is expectation, not result:
  - **conv1 will likely regress.** The directive applies to all five
    template instances. conv1 was already pipelined at the flattened
    `CONV_OC_CONV_ROW_CONV_COL` II=1 (147,456 iterations) in runs 00 and
    01. Pinning at `CONV_IC` gives conv1 a trip-3 pipelined loop, with
    fill/drain plus the per-pixel `acc` init and requantize on every one of
    the 147,456 pixels. This is still one change; a per-instance fix would
    need a source change later.
  - **II=1 needs 9 weight + 9 input reads per iteration.** It depends on
    the tool re-inferring the partitions (weights complete on dims 3,4;
    padded inputs cyclic 3 on dims 2,3). If those are absent, expect II>1
    reported via HLS 200-885 on the conv loops, not non-convergence.
  - **Run 02 has no report**, so run 03's measured delta against run 01
    combines `unroll_k` + `pipe_ic`.
  - **Check in the run 03 log:**
    - HLS 200-1465 `Applying ini` for the pipeline directive (first use of
      the `pipeline=location=` form).
    - No HLS 214-291 on `CONV_IC`, and no 214-186 unrolling `CONV_IC`.
    - HLS 214-270 on `c1w`..`c5w` and on `x0p`/`p1p`..`p4p`.
    - HLS 200-960 on `CONV_COL` likely returns (about x5 total with
      `FC_OC`, as in runs 00/01).
- **Status:** dead end (did not converge). Row 02 stays in the table as a
  record; its config is the base for the proposed run 03.

## Run 03 notes (`pcam_03_pipe_ic`, 2026-11-29)

- **Sources:** `run03_pipe_ic_synth.log` (v++ console capture, total
  0h 1m 41s, log 1438), `run03_pipe_ic_csim.log` (vitis-run console
  capture), `run03_pipe_ic_pcam_infer_csynth.rpt`, `run03_pipe_ic_csynth.rpt`,
  `run03_pipe_ic_csynth_design_size.rpt`, and per conv the
  `run03_pipe_ic_conv3x3_requant_<inst>_s_csynth.rpt` (outer loop) and
  `run03_pipe_ic_conv3x3_requant_<inst>_Pipeline_CONV_IC_csynth.rpt`
  (inner pipeline), plus the conv2 verbose schedule
  `run03_pipe_ic_conv3x3_requant_16_32_48_48_s.verbose.sched.rpt` (copied
  from the component's `.autopilot/db/`). Log line numbers follow Python
  `splitlines()`, as in
  the run 02 notes (synth log 1,438 lines, csim log 201 lines; both contain
  `\r\r\n`, so `grep -n` gives smaller numbers). Report line numbers are
  plain line numbers. Baseline for comparisons: run 01 (`run01_padfix_*`
  and the run 01 notes).
- **Change:** clone of `pcam_02_unroll_k` (same source, 1ee636a) plus one
  directive line, `syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`
  (`hls_config.cfg` line 18). The two run 02 unroll lines (cfg 16-17) are
  unchanged.
- **Combined-attribution caveat:** run 02 has no csynth report, so every
  delta against run 01 below is the combined effect of `unroll_k` +
  `pipe_ic`. It cannot be split between them.
- **Bit-exact (C-level):** csim with `-O2` printed `tiles : 1024`,
  `PASS: 1024/1024 tiles bit-exact against the golden model` and
  `CSim done with 0 errors` (csim log 165, 187, 189); csim 851.152 s
  (log 193), vitis-run total 0h 14m 17s (log 201). RTL was generated but
  not co-simulated, so only the C model is verified bit-exact.
- **Directive application (run 02 checklist):**
  - HLS 200-1465 `Applying ini 'syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1'`
    at synth log 96 (also csim log 96). This is the first use of the
    `pipeline=location=` form; it was accepted.
  - **No HLS 214-291 and no HLS 214-186 on `CONV_IC`.** The only 214-291
    messages are `CONV_KH` and `CONV_KW` "marked as complete unroll implied
    by the pipeline pragma" (log 148, 150), which is expected under a
    pipelined `CONV_IC`. HLS 214-186 unrolls `CONV_KH`/`CONV_KW` by 3 in all
    five instances (log 152-170). The other 214-291/214-186 are `GAP_ROW`/
    `GAP_COL` (log 232-238), as in earlier runs.
  - XFORM 203-11 balanced 9 expressions in each conv instance (log
    348-356; run 02 balanced 27-576), consistent with 9 MACs per
    `CONV_IC` iteration.
  - Design size stays small: Performance (3) array partition 6,287
    instructions (log 140; design-size rpt line 27), against 1,628,713 in
    run 02. No HLS 200-1995 warning.
- **Inferred partitions (HLS 214-270, log 240-290; applied, HLS 214-248,
  log 292-320):**
  - `c1w`..`c5w`: complete on dims 3 and 4 (log 252-270). Run 02 also
    partitioned dim 2; run 03 does not.
  - `x0p`, `p1p`..`p4p`: cyclic factor 3 on dims 2 and 3 (log 272-290).
    `x0p` is no longer complete on dim 1 (runs 00/01 had 27 banks; Memory
    section now shows 9 `x0p` banks).
  - `a1`..`a4`: cyclic factor 2 on dim 2; `a5`: complete on dims 2 and 3
    (log 240-250), as in run 02.
  - Source attribution: the `c*w`, `x0p` and `p*p` messages cite
    `(directive:1:9)`, i.e. the config directive. The `a1`..`a5` messages
    cite source lines `pcam_infer.cpp:228-232`, not the directive.
- **II=1 reached in every conv** (HLS 200-1470 `Target II = 1, Final II = 1, Depth = 9, loop 'CONV_IC'`):
  conv1 log 786, conv2 832, conv3 902, conv4 971, conv5 1041. Each is
  preceded by `Discarding stage scheduling solution` (SCHED 204-61, log 785,
  831, 901, 970, 1040).
- **HLS 200-960 returned, x5 on `CONV_COL` + `FC_OC` = x6:** `FC_OC` log
  464; `CONV_COL` in `<64,64,12,12>` 468, `<64,128,6,6>` 476,
  `<32,64,24,24>` 484, `<3,16,96,96>` 492, `<16,32,48,48>` 500. Unlike runs
  00/01, conv1 now also fires: it is no longer flattened into a single II=1
  loop. `CONV_ROW` and `CONV_OC` are flattened (XFORM 203-541, log
  472-506), so the outer loop is `CONV_OC_CONV_ROW_CONV_COL` with
  `CONV_IC` as a separate pipelined sub-module.
- **HLS 200-885 x10 are not on conv loops.** All ten are on the LOAD_PARAMS
  loops `VITIS_LOOP_269_24` .. `VITIS_LOOP_273_28`, two each (log 662-736),
  which finish at II=3 (log 666, 684, 702, 720, 738), as in runs 00/01.
- **Cycles/tile:** `TILE_LOOP` iteration latency 13,716,378
  (`run03_pipe_ic_pcam_infer_csynth.rpt` line 74; `Pipelined no`). Versus
  run 01 (31,770,498): -18,054,120 (-56.8%). Speedup vs 00 2.30x; 2.42
  MAC/cycle; 21.87 tiles/s at 300 MHz (not timing-closed).
- **Per-layer conv results.** CONV_IC columns from
  `..._Pipeline_CONV_IC_csynth.rpt` line 44; outer loop from
  `..._s_csynth.rpt` line 49 (`CONV_OC_CONV_ROW_CONV_COL`, `Pipelined no`);
  module latency from `run03_pipe_ic_pcam_infer_csynth.rpt` lines 55-63.
  MACs = C_in x C_out x H x W x 9. Overhead/pixel is definition (a)
  below: outer iteration latency - `CONV_IC` loop latency.

  | Conv | `CONV_IC` trip / latency / II | Outer trip | Outer iter. latency | Outer loop latency | Module latency | MACs | MAC/cycle | Overhead/pixel |
  |---|---|---|---|---|---|---|---|---|
  | conv1 (3→16 @96×96) | 3 / 10 / 1 | 147,456 | 41 | 6,045,706 | 6,045,707 | 3,981,312 | 0.66 | 31 |
  | conv2 (16→32 @48×48) | 16 / 23 / 1 | 73,728 | 52 | 3,833,865 | 3,833,866 | 10,616,832 | 2.77 | 29 |
  | conv3 (32→64 @24×24) | 32 / 39 / 1 | 36,864 | 66 | 2,433,032 | 2,433,033 | 10,616,832 | 4.36 | 27 |
  | conv4 (64→64 @12×12) | 64 / 71 / 1 | 9,216 | 96 | 884,743 | 884,744 | 5,308,416 | 6.00 | 25 |
  | conv5 (64→128 @6×6) | 64 / 71 / 1 | 4,608 | 92 | 423,942 | 423,943 | 2,654,208 | 6.26 | 21 |

  - `CONV_IC` loop latency = trip + Depth - 2 = trip + 7 in every conv
    (Depth 9), so the pipeline fill/drain is inside the `CONV_IC` latency
    column. The `CONV_IC` instance latency is 2 cycles more:
    12 / 25 / 41 / 73 / 73 (`_s` rpt line 41). These 2 cycles are the
    child module's own entry/exit.
  - Two overhead definitions are used below:
    - **(a)** outer iteration latency - `CONV_IC` loop latency =
      31 / 29 / 27 / 25 / 21. This includes the 2 child entry/exit cycles.
    - **(b)** outer iteration latency - `CONV_IC` instance latency =
      29 / 27 / 25 / 23 / 19.
    - Check: trip + 7 + (a) = outer iteration latency, i.e. 3+7+31 = 41,
      16+7+29 = 52, 32+7+27 = 66, 64+7+25 = 96, 64+7+21 = 92.
  - Conv layers total 13,621,293 cycles (99.31% of the tile). The other
    95,085 cycles are load, pools, GAP, FC and parameter loads.
- **Per-layer comparison with run 01** (module latency; run 01 from the run
  01 notes, `run01_padfix_pcam_infer_csynth.rpt` lines 55-63):

  | Stage | Run 01 | Run 03 | Delta | Run 01 / Run 03 |
  |---|---|---|---|---|
  | conv1 | 147,482 | 6,045,707 | +5,898,225 | 0.024x (41.0x slower) |
  | conv2 | 12,017,667 | 3,833,866 | -8,183,801 | 3.13x |
  | conv3 | 11,317,251 | 2,433,033 | -8,884,218 | 4.65x |
  | conv4 | 5,465,091 | 884,744 | -4,580,347 | 6.18x |
  | conv5 | 2,727,939 | 423,943 | -2,303,996 | 6.43x |
  | pools (4) | 66,837 | 66,854 | +17 | — |

  The conv deltas sum to -18,054,137; with the pools' +17 that is exactly
  the -18,054,120 `TILE_LOOP` delta. Load, GAP, FC and the parameter loads
  are unchanged (pcam_infer rpt lines 41-54, 64-66 vs run 01).
  - Per output pixel, run 01's conv2-5 iteration latencies were 163 / 307 /
    593 / 592 (run 01 notes); run 03's are 52 / 66 / 96 / 92.
  - **conv1 regressed, as predicted in the run 02 notes.** In run 01 it was
    pipelined at the flattened `CONV_OC_CONV_ROW_CONV_COL`, II=1 over
    147,456 iterations (iteration latency 26). Now that loop is not
    pipelined: each of the 147,456 pixels costs 41 cycles, for a trip-3
    `CONV_IC`. conv1 went 147,482 -> 6,045,707 (+5,898,225 cycles, 41.0x)
    and is now the largest stage (44.08% of the tile).
  - Pools: depths 6/6/6/5 (`run01_padfix_synth.log` 775, 837, 898, 951) -> 12/10/9/8
    (run 03 log 812, 868, 938, 1007), still II=1; latencies +6/+5/+3/+3.
    Inference, not shown by the reports: the pools now write into the
    cyclic-3 partitioned `p1p`..`p4p`.
- **Where the cycles go:**
  - The outer `CONV_OC_CONV_ROW_CONV_COL` is not pipelined in any conv (`_s`
    rpt line 49), and `TILE_LOOP` is not pipelined (pcam_infer rpt line
    74). So per-pixel work outside `CONV_IC` is serialised with it.
  - Overhead (a) x outer trip: 4,571,136 + 2,138,112 + 995,328 + 230,400 +
    96,768 = **8,031,744 cycles/tile (58.56%)**. The `CONV_IC` loop latency
    x outer trip is 5,589,504 (40.75%).
  - Cycles in which a `CONV_IC` iteration issues (outer trip x IC trip) total
    3,686,400 = 33,177,600 / 9, i.e. 26.88% of the tile. Every other cycle
    issues no MAC. Per pixel that is the 7 fill/drain cycles inside the
    `CONV_IC` loop latency (trip + 7) plus the 21-31 overhead (a) cycles.
  - **Three sequential dividers per conv.** Each `_s` rpt lists three
    `urem_*_seq` instances (lines 95-97):

    | Conv | Divider module | Instances | Latency (name suffix) |
    |---|---|---|---|
    | conv1 | `urem_7ns_3ns_2_11_seq_1` | U186, U190, U191 | 11 |
    | conv2 | `urem_6ns_3ns_2_10_seq_1` | U296, U300, U301 | 10 |
    | conv3 | `urem_5ns_3ns_2_9_seq_1` | U406, U410, U411 | 9 |
    | conv4 | `urem_4ns_3ns_2_8_seq_1` | U516, U520, U521 | 8 |
    | conv5 | `urem_3ns_3ns_2_7_seq_1` | U626, U630, U631 | 7 |

    Reading the last name field as latency is confirmed for conv2 by its
    10-step schedule (below). For the other convs it is read from the name
    only.
  - **conv2 outer body, from the verbose schedule**
    (`run03_pipe_ic_conv3x3_requant_16_32_48_48_s.verbose.sched.rpt`):
    28 FSM states (line 73), with the loop back-edge `28 --> 2` (line 105).
    State 1 is one-time setup (line 109), so one pixel is states 2-28: 27
    states, plus the child's 25-cycle instance latency, giving 52.
    - States 2-11 (10): `urem_ln65 = urem i6 %y_5, i6 3`, i.e. y mod 3
      (lines 127-176; `[10/10]` at 127, `[1/10]` at 176).
    - States 12-21 (10): a second wave, `urem_ln65_5` (the next-row y, mod
      3) and `urem_ln68` (x mod 3), in parallel with each other but serial
      after the first wave (lines 206-207 `[10/10]`, 268 and 276 `[1/10]`).
    - States 22-23 (2): `call_ln63` to `..._Pipeline_CONV_IC` (lines 291,
      299). This is the parent hand-off; the child's own entry/exit is the
      instance-minus-loop 2 cycles counted in (a).
    - States 24-28 (5): requantize (inlined, source line 86) and the store
      to `a2` (`store_ln86`, lines 365, 367), then the loop-counter
      updates (lines 372-376).
    - 10 + 10 + 2 + 5 = 27 = overhead (b) for conv2.
  - **Across convs:** (b) - 2 x divider latency = 29-22, 27-20, 25-18,
    23-16, 19-14 = 7 / 7 / 7 / 7 / 5. So two serial `urem` waves make up
    22 / 20 / 18 / 16 / 14 of the 29 / 27 / 25 / 23 / 19 cycles of (b).
    conv1-4 leave 7 cycles, the conv2 call + requantize/store figure.
    conv5 leaves 5. Only conv2's schedule is archived, so the conv5
    difference is not explained here.
  - **INFERENCE (consistent with, not proven by, the reports):** the
    `urem ..., 3` are the bank selects for the inferred cyclic-3
    partitions of `x0p`/`p1p`..`p4p` on dims 2 (row) and 3 (column).
    Because `CONV_ROW` and `CONV_COL` were flattened into `CONV_OC`
    (XFORM 203-541, log 472-506), the row/column indices are recomputed,
    with a fresh mod 3, for every output pixel. Mod 3 matching cyclic
    factor 3 supports this reading, but no report states it.
  - Reducing this serialised per-pixel cost, and the `urem` chain in
    particular, is now the dominant lever.
- **Resources** (pcam_infer rpt line 95 vs run 01):

  | Resource | Run 01 | Run 03 | Delta |
  |---|---|---|---|
  | DSP | 29 | 31 | +2 |
  | BRAM_18K | 297 | 326 | +29 |
  | LUT | 61,405 | 68,510 | +7,105 (+11.6%) |
  | FF | 272,953 | 276,722 | +3,769 (+1.4%) |
  | URAM | 0 | 0 | 0 |

  - DSP: every conv instance is 5 DSP, all in its `Pipeline_CONV_IC`
    (pcam_infer rpt lines 112-116; `_s` rpt line 85). Each `CONV_IC` binds
    its 9 products as 5 DSP `mac_muladd_8ns_8s_*` plus 4 LUT
    `mul_8ns_8s_16_1_1` (`..._Pipeline_CONV_IC_csynth.rpt` lines 80-114,
    the same in all five). Run 01 conv DSP was
    15 / 2 / 2 / 1 / 1. The pool modules went to 0 DSP (were 1 each for
    `POOL_COL` and `POOL_COL1`; pcam_infer rpt lines 122-123).
  - BRAM: all of the +29 is in the Memory section (267 -> 296; Instance
    stays 30). Per array (BRAM_18K, from the Memory sections): `c2w` 4 ->
    9; `p1p` 20 -> 36; `p2p` 11 -> 18; `p3p` 6 -> 9; `p4p` 2 -> 9; `x0p` 27
    -> 18 (27 banks -> 9); `c3w`/`c4w`/`c5w` and `a1`..`a4` unchanged. That
    sums to +29. Per-SLR BRAM is 24% (pcam_infer rpt line 99; was 22%).
- **Timing:** top-level estimate unchanged at 2.808 ns (pcam_infer rpt line
  23), Fmax 356.13 MHz (HLS 200-789, log 1401). It is still set by the FC
  weight-load module `pcam_infer_Pipeline_VITIS_LOOP_264_21_VITIS_LOOP_265_22`
  (HLS 200-871/1016, log 624-626). **Not timing-closed.** HLS 200-871
  lists eight modules over the 2.431 ns budget:
  - FC weight load 2.808 ns (log 624).
  - conv2-5 `Pipeline_CONV_IC`: 2.582, 2.572, 2.562, 2.552 ns (log 833,
    903, 972, 1042). Run 01's conv2/conv3 inner pipelines were 2.793/2.794
    and conv4 was 2.474; conv5 is newly flagged.
  - `POOL_COL1` 2.606 (log 869; was 2.692), `POOL_COL2` 2.663 (log 939;
    newly flagged), `POOL_COL3` 2.453 (log 1008; was 2.608).
  - No longer flagged: `POOL_COL`. Not flagged: conv1 `Pipeline_CONV_IC`
    (2.245 ns est., its rpt line 23).
  - HLS 200-790 `All loop constraints were NOT satisfied` (log 1400), as in
    run 01 (`run01_padfix_synth.log`).
- **Warnings (from `run03_pipe_ic_synth.log`):** 0 critical warnings, 49
  warnings in total (run 01: 45).

  | ID | Run 01 | Run 03 | Kind |
  |---|---|---|---|
  | HLS 200-1016 | 7 | 8 | critical-path report (one per 200-871) |
  | HLS 200-871 | 7 | 8 | clock estimate over budget (see Timing) |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports (LOAD_PARAMS loops 269-273) |
  | HLS 200-960 | 5 | 6 | cannot flatten `CONV_COL` x5 (now incl. conv1) / `FC_OC` x1 |
  | XFORM 203-561 | 0 | 0 | loop bound updates |
  | SYN 201-103 | 11 | 12 | name legalization (log 514-536) |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init (log 1359-1370) |

  - SYN 201-103 +1: there are now five `..._Pipeline_CONV_IC` modules plus
    five `..._s` modules (log 518-536). In run 01, conv1 had no inner
    pipeline module.
- **Status:** best result so far (2.30x vs 00), but 2.42 MAC/cycle is far
  from the ~1,100 MAC/cycle target. The serialised per-pixel overhead and
  conv1 are the largest costs (see above).

## Run 04 notes (`pcam_04_noflat_col`, 2026-11-29)

- **Sources:** `run04_noflat_col_synth.log` (v++ console capture, total
  0h 1m 40s, log 1395), `run04_noflat_col_csim.log` (vitis-run console
  capture), `run04_noflat_col_pcam_infer_csynth.rpt`,
  `run04_noflat_col_csynth.rpt`, `run04_noflat_col_csynth_design_size.rpt`,
  and per conv the `run04_noflat_col_conv3x3_requant_<inst>_s_csynth.rpt`
  (outer nest) and
  `run04_noflat_col_conv3x3_requant_<inst>_Pipeline_CONV_IC_csynth.rpt`
  (inner pipeline), plus all five verbose schedules
  `run04_noflat_col_conv3x3_requant_<inst>_s.verbose.sched.rpt` (copied
  from the component's `.autopilot/db/`). Log line numbers follow Python
  `splitlines()`, as in the run 02/03 notes (synth log 1,395 lines, csim log
  203 lines; both contain `\r\r\n`, so `grep -n` gives smaller numbers).
  Report line numbers are plain line numbers. Baseline for comparisons:
  run 03 (`run03_pipe_ic_*` and the run 03 notes).
- **Change:** clone of `pcam_03_pipe_ic` (same source, 1ee636a) plus one
  directive line,
  `syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`
  (`hls_config.cfg` line 19). Lines 16-18 are unchanged; a `diff` against
  `pcam_03_pipe_ic/hls_config.cfg` shows only the added line.
- **Directive applied:** HLS 200-1465
  `Applying ini 'syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off'`
  citing `hls_config.cfg(19)`, synth log 96 (also csim log 96). The three
  run 03 directives follow at log 98, 100, 102.
- **Bit-exact (C-level):** csim in release mode (csim log 116-117) printed
  `tiles : 1024`, `PASS: 1024/1024 tiles bit-exact against the golden model`
  and `CSim done with 0 errors` (csim log 167, 189, 191); csim 970.655 s
  (log 195), vitis-run total 0h 16m 16s (log 203). RTL was generated but
  not co-simulated, so only the C model is verified bit-exact.
- **Cycles/tile:** `TILE_LOOP` iteration latency 8,412,210
  (`run04_noflat_col_pcam_infer_csynth.rpt` line 74; `Pipelined no`). Versus
  run 03 (13,716,378): -5,304,168 (-38.67%), 1.63x. Speedup vs 00 3.75x;
  3.94 MAC/cycle; 35.66 tiles/s at 300 MHz (not timing-closed). The run 03
  ladder stop rule (gain < 10%) is not triggered.
- **Run 03 ladder checklist, item by item:**
  - *HLS 200-1465 for `loop_flatten`:* yes, log 96 (above).
  - *XFORM 203-541 flatten involving `CONV_COL` gone:* yes. Run 04 has 26
    XFORM 203-541 (log 414-464), every one `in function 'pcam_infer'`
    (the `VITIS_LOOP_258`..`264` parameter-load nests, `LOAD_TILE`, and the
    four `POOL_ROW`/`POOL_C` pairs). Run 03 had 36: the same 26 plus
    `CONV_ROW` and `CONV_OC` in each of the five conv instances (run 03 log
    472-506). No HLS 200-2061 names a conv loop in either run (26 each, all
    `pcam_infer`). The directive names only `CONV_COL`, but `CONV_ROW` and
    `CONV_OC` are no longer flattened either.
  - *Separate `CONV_COL` loop in the `_s` rpts:* yes, in all five (lines
    49-51: `- CONV_OC`, `+ CONV_ROW`, `++ CONV_COL`, all `Pipelined no`;
    numbers in the per-layer table below).
  - *One `urem` wave in the `CONV_COL` body:* **failed favourably: zero
    `urem` waves, not one**; see "Dividers" below.
  - *`Pipeline_CONV_IC` unchanged (II=1, Depth 9):* yes. HLS 200-1470
    `Target II = 1, Final II = 1, Depth = 9, loop 'CONV_IC'` at log 748
    (conv1), 794 (conv2), 864 (conv3), 933 (conv4), 1003 (conv5), each
    preceded by SCHED 204-61 `Discarding stage scheduling solution` (log 747,
    793, 863, 932, 1002). `CONV_IC` loop latency 10 / 23 / 39 / 71 / 71,
    iteration latency 9, II 1, trip 3 / 16 / 32 / 64 / 64
    (`..._Pipeline_CONV_IC_csynth.rpt` line 44); instance latency
    12 / 25 / 41 / 73 / 73 (same rpt line 32; `_s` rpt line 41), identical
    to run 03. Each `Pipeline_CONV_IC` module is FF -1 vs run 03 (e.g. conv2
    988 -> 987, rpt line 64); LUT, DSP (5) and BRAM (0) are unchanged. The
    remaining rpt differences are instance numbering.
  - *Resources about unchanged:* BRAM_18K, DSP and URAM unchanged; LUT
    -4,678 (-6.8%), FF -1,479 (-0.5%). See Resources.
  - Not on the checklist but unchanged: the inferred partitions (HLS 214-270
    log 242-292, applied HLS 214-248 log 294-322) are the same arrays, types
    and dims as run 03. The `c*w`/`x0p`/`p*p` messages now cite
    `(directive:2:9)` (run 03: `directive:1:9`). Design size Performance (3)
    6,287 instructions (log 142; design-size rpt line 27), as in run 03; no
    HLS 200-1995 warning.
- **Dividers: all three `urem_*_seq` per conv are gone.**
  - Each run 04 `_s` rpt instance table (lines 87-91) lists the
    `Pipeline_CONV_IC` child and four LUT-only multipliers, and no
    `urem_*_seq`. Run 03 conv2 had three `urem_6ns_3ns_2_10_seq_1` and nine
    `mul_6ns_8ns_13_1_1` (`run03_pipe_ic_..._16_32_48_48_s_csynth.rpt` lines
    85-97).

    | Conv | Multiplier module (x4, 0 DSP) | Constant in schedule | `phi_urem*` / `phi_mul` registers (`_s` rpt) |
    |---|---|---|---|
    | conv1 | `mul_7ns_9ns_15_1_1` | 171 | `phi_mul23_reg`, `phi_mul_reg`, `phi_urem25_reg`, `phi_urem_reg` (lines 182-185) |
    | conv2 | `mul_6ns_8ns_13_1_1` | 86 | `phi_mul22_reg`, `phi_mul_reg`, `phi_urem24_reg`, `phi_urem_reg` (lines 181-184) |
    | conv3 | `mul_5ns_7ns_11_1_1` | 43 | `phi_mul22_reg`, `phi_mul_reg`, `phi_urem24_reg`, `phi_urem_reg` (lines 181-184) |
    | conv4 | `mul_4ns_6ns_9_1_1` | 22 | `phi_mul22_reg`, `phi_mul_reg`, `phi_urem24_reg`, `phi_urem_reg` (lines 181-184) |
    | conv5 | `mul_3ns_5ns_7_1_1` | 11 | `phi_mul18_reg`, `phi_mul_reg`; no `phi_urem*` (lines 282-283) |

    The constants come from the four `mul iN ..., C` ops in each archived
    `run04_noflat_col_conv3x3_requant_<inst>_s.verbose.sched.rpt`: conv1
    lines 173, 176, 195, 198; conv2, conv3 and conv4 lines 171, 174, 193,
    196; conv5 lines 195, 198, 218, 221.
  - None of the five archived run 04 `_s` verbose schedules contains a
    `= urem` or `= udiv` operation.
  - The **checklist item "one `urem` wave in the `CONV_COL` body" failed
    favourably:** zero waves, not one.
  - The `urem_*_1` cores still generated (RTGEN 206-100, log 1173, 1198,
    1223, 1248, 1273; 2 instances each) are instantiated in `LOAD_TILE`
    (7ns) and the four `POOL_*` modules (6ns/5ns/4ns/3ns). This was checked
    against the generated Verilog in the workspace component's
    `hls/impl/verilog/`, which is not archived; it cannot be re-checked
    after the workspace is cleaned up. Run 03
    generated the same five (run 03 log 1211, 1237, 1263, 1289, 1315) plus
    the five `urem_*_seq` cores, 3 instances each (run 03 log 1229, 1255,
    1281, 1307, 1333). Those are the ones removed.
  - **What replaced them (conv2 schedule, shown directly):**
    - Column (`phi_urem`, line 183): once per pixel the schedule shows
      `add %phi_urem, 1`, `icmp_ult ..., 3`, `select ..., 0` (ops 139-141,
      lines 246-248, state 13). Reading this as x mod 3 is INFERENCE (see
      below).
    - Row (`phi_urem24`, line 152): the same `add 1` / `icmp_ult 3` /
      `select 0` pattern, predicated on `icmp_ln67`, i.e. on the `CONV_COL`
      exit (ops 105-107, lines 198-200, state 6). Reading this as y mod 3
      is INFERENCE.
    - Row/column index terms: `mul i13 ..., 86` followed by a `partselect` of
      bits 8-12, result names `udiv_ln16_cast`/`udiv_ln18_cast` (rows:
      `mul3`, `mul_ln67`, state 5, lines 171-175; columns: `mul13`,
      `mul_ln71`, state 6, lines 193-197). `phi_mul22`/`phi_mul` step by
      `add ..., 86` (lines 153, 184) and feed `udiv_ln_cast`/`udiv_ln17_cast`
      (bits 8-11, lines 168, 191). The four `mul` ops match the four
      `mul_6ns_8ns_13_1_1` instances (`_s` rpt lines 88-91).
    - **INFERENCE (not stated by any report):** the add / compare-with-3 /
      wrap-to-0 pattern is an incremental mod-3 counter, i.e. the tool
      strength-reduced `% 3` on the loop induction variables. `(n x 86) >> 8`
      is a reciprocal-multiply `n / 3`; the `udiv_*` op names support this
      reading. Why this was only possible once `CONV_COL` stayed a loop is
      also inference: in run 03's flattened `CONV_OC_CONV_ROW_CONV_COL`,
      y and x were no longer the plain induction variables of their own
      loops. No log message says so.
  - **conv2 FSM, from the verbose schedule:** 13 FSM states (line 75);
    transitions `5 --> 6 2`, `6 --> 7 5`, `13 --> 6` (lines 84, 85, 92).
    - State 1: one-time setup (lines 96-100).
    - States 2-4 (3, per output channel): `oc` exit test, loads of `c2s`
      (shift), `c2b` (`acc` bias), `c2m` (`m0`), rounding-constant
      precompute (lines 102-147).
    - State 5 (1, per row): `y` exit test, row base address, (y+1) x 86 and
      (y+2) x 86 (lines 149-178).
    - **Per output pixel, states 6-13 (8 states):**
      - State 6 (1): `CONV_COL` header: `x` exit test, output address,
        (x+1) x 86 and (x+2) x 86 (lines 180-201).
      - States 7-8 (2): `call_ln63` to `..._Pipeline_CONV_IC` (lines 205,
        208). That the child's 25-cycle instance latency is added on top of
        these two states is a reading of the arithmetic (8 + 25 = 33, as
        27 + 25 = 52 in run 03), not something the schedule states.
      - States 9-13 (5): requantize (inlined, source line 86): 64-bit
        `prod = mul` over states 9-10 (lines 213, 216), add/shift (lines
        220-222), clamp (lines 225-233), store to `a2`/`a2_2` plus the
        x mod-3 update (lines 242-248).
      - 1 + 2 + 5 = 8 = overhead (b) for conv2; 8 + 25 = 33 = the
        `CONV_COL` iteration latency (`_s` rpt line 51).
    - Versus run 03 conv2 (27 states per pixel: 10 urem(y) + 10
      urem(y+1)/urem(x) + 2 call + 5 requantize/store): both 10-state
      divider waves are gone and one header state is added, 27 -> 8.
  - conv5, from `run04_noflat_col_conv3x3_requant_64_128_6_6_s.verbose.sched.rpt`:
    12 FSM states (line 75); per pixel states 6-12 (state 6 line 204,
    call states 7-8 from line 225, requantize from state 9 line 231) = 1
    header + 2 call + 4 requantize, with the clamp and the 36 predicated
    `store_ln86` to the complete-partitioned `a5` banks in one state (12,
    line 245; stores lines 259-339) = 7 = overhead (b) for conv5.
- **Per-layer conv results.** `CONV_IC` from `..._Pipeline_CONV_IC_csynth.rpt`
  line 44; loop nest from `..._s_csynth.rpt` lines 49-51; module latency
  from `run04_noflat_col_pcam_infer_csynth.rpt` lines 55-63. Overhead (a) =
  `CONV_COL` iteration latency - `CONV_IC` loop latency; (b) = `CONV_COL`
  iteration latency - `CONV_IC` instance latency (definitions as in the
  run 03 notes, with `CONV_COL` replacing the flattened outer loop). Row
  cost = `CONV_ROW` iteration latency - W x `CONV_COL` iteration latency. OC
  cost = `CONV_OC` iteration latency - H x `CONV_ROW` iteration latency.

  | Conv | `CONV_IC` trip / latency / II | `CONV_COL` trip x iter. (run 03 outer iter.) | Overhead (a) run 03 -> 04 | Overhead (b) | `CONV_ROW` iter. (row cost) | `CONV_OC` trip x iter. (OC cost) | Module latency | MAC/cycle | Delta vs run 03 | Run 03 / Run 04 |
  |---|---|---|---|---|---|---|---|---|---|---|
  | conv1 (3→16 @96×96) | 3 / 10 / 1 | 96 x 20 (41) | 31 -> 10 | 8 | 1,922 (2) | 16 x 184,516 (4) | 2,952,257 | 1.35 | -3,093,450 (-51.2%) | 2.05x |
  | conv2 (16→32 @48×48) | 16 / 23 / 1 | 48 x 33 (52) | 29 -> 10 | 8 | 1,586 (2) | 32 x 76,132 (4) | 2,436,225 | 4.36 | -1,397,641 (-36.5%) | 1.57x |
  | conv3 (32→64 @24×24) | 32 / 39 / 1 | 24 x 49 (66) | 27 -> 10 | 8 | 1,178 (2) | 64 x 28,276 (4) | 1,809,665 | 5.87 | -623,368 (-25.6%) | 1.34x |
  | conv4 (64→64 @12×12) | 64 / 71 / 1 | 12 x 81 (96) | 25 -> 10 | 8 | 974 (2) | 64 x 11,692 (4) | 748,289 | 7.09 | -136,455 (-15.4%) | 1.18x |
  | conv5 (64→128 @6×6) | 64 / 71 / 1 | 6 x 80 (92) | 21 -> 9 | 7 | 482 (2) | 128 x 2,896 (4) | 370,689 | 7.16 | -53,254 (-12.6%) | 1.14x |

  - Module latency = `CONV_OC` trip x iteration + 1 in every conv (`CONV_OC`
    loop latency, `_s` rpt line 49, is exactly trip x iteration).
  - Per pixel saved vs run 03: 21 / 19 / 17 / 15 / 12 cycles.
  - Row cost 2 and OC cost 4 are consistent with the conv2 FSM: state 5
    plus the exiting pass through state 6 per row; states 2-4 plus the
    exiting pass through state 5 per output channel. This mapping is a
    reading of the transitions, not a report figure.
  - **Reconciliation with run 03:** per conv, delta = -(pixels x per-pixel
    saving) + rows x 2 + output channels x 4 - k, where k = run 03 outer
    loop latency - trip x iteration latency = 10 / 9 / 8 / 7 / 6 (run 03
    `_s` rpt line 49 and the run 03 table). E.g. conv1:
    -147,456 x 21 + 1,536 x 2 + 16 x 4 - 10 = -3,093,450. All five match
    the table. The conv deltas sum to -5,304,168, exactly the `TILE_LOOP`
    delta; a full diff of the two `pcam_infer_csynth.rpt` files shows no
    other latency change (load, pools, GAP, FC and parameter loads
    unchanged).
- **Projection vs actual.** The run 03 ladder projected saving one divider
  latency per pixel, 2,797,056 cycles, to about 10,919,322 (~10.9M). Actual
  saving 5,304,168 (1.90x the projection; actual cycles 8,412,210, 2,507,112
  below the projection).
  - The projection assumed the per-pixel urem(x) wave would remain. The
    schedule shows both waves gone: run 03's two serial waves were 22 / 20 /
    18 / 16 / 14 cycles per pixel (run 03 notes); the measured per-pixel
    saving is 21 / 19 / 17 / 15 / 12, i.e. both waves minus the new
    `CONV_COL` header state (1 cycle, conv2 state 6).
  - conv5 saves 2 less than both waves: run 03 left 5 cycles of (b) after
    the waves (unexplained there; no run 03 conv5 schedule archived), run 04
    (b) is 7. The run 04 side is explained above (1 + 2 + 4); the run 03
    side is not.
  - Row and OC overhead added by the un-flattened nest is small: 6,144 rows
    x 2 + 304 output channels x 4 = 13,504 cycles/tile.
- **Where the cycles go now:**
  - Conv layers total 8,317,125 cycles (98.87% of the tile). The other
    95,085 cycles (load, pools, GAP, FC, parameter loads) are the same as in
    run 03.
  - **conv1 is 2,952,257 cycles, 35.09% of the tile**, still the largest
    stage (conv2 28.96%, conv3 21.51%, conv4 8.90%, conv5 4.41%).
  - Over the 271,872 output pixels per tile:
    - `CONV_IC` loop latency x pixels = 5,589,504 (66.45%), unchanged from
      run 03. Inside it, the 7 fill/drain cycles per pixel are 1,903,104
      (22.62%).
    - Overhead (a) x pixels = 1,474,560 + 737,280 + 368,640 + 92,160 +
      41,472 = 2,714,112 (32.26%; run 03: 8,031,744).
    - Row cost 12,288 + OC cost 1,216 + 5 module entries = 13,509.
    - These sum to 8,317,125.
  - MAC-issuing cycles (pixels x IC trip) are 3,686,400 = 33,177,600 / 9,
    i.e. **43.82% of the tile** (run 03: 26.88%). Per pixel the MAC-issuing
    fraction is IC trip / `CONV_COL` iteration latency = 3/20 (15.0%),
    16/33 (48.5%), 32/49 (65.3%), 64/81 (79.0%), 64/80 (80.0%) for
    conv1-5.
  - conv1 is the worst case: 3 MAC-issuing cycles out of 20 per pixel.
    The fixed per-pixel cost (7 fill/drain + overhead (a)) is 17 cycles
    (16 in conv5) in every conv, so it dominates where `CONV_IC` is short.
- **Resources** (pcam_infer rpt line 95 vs run 03):

  | Resource | Run 03 | Run 04 | Delta |
  |---|---|---|---|
  | DSP | 31 | 31 | 0 |
  | BRAM_18K | 326 | 326 | 0 |
  | LUT | 68,510 | 63,832 | -4,678 (-6.8%) |
  | FF | 276,722 | 275,243 | -1,479 (-0.5%) |
  | URAM | 0 | 0 | 0 |

  - All of the change is in the five conv `_s` instances (pcam_infer rpt
    lines 112-116): LUT 4,546 / 4,458 / 4,336 / 4,195 / 4,015 -> 3,463 /
    3,443 / 3,391 / 3,330 / 3,245 (conv1-5; sum -4,678); FF 2,092 / 2,036 /
    1,964 / 1,895 / 1,842 -> 1,661 / 1,647 / 1,627 / 1,599 / 1,816 (sum
    -1,479). Instance subtotal LUT 55,595 -> 50,917, FF 271,928 -> 270,449
    (line 90). Memory section unchanged.
  - conv5 is asymmetric (FF only -26): its `_s` Instance FF 1,110 -> 971
    (-139) matches the three removed `urem_3ns_3ns_2_7_seq_1` (46 FF each,
    run 03 `_s` rpt lines 95-97) plus the -1 in `Pipeline_CONV_IC`, but its
    Register FF rose 732 -> 845 (+113; run 04 `_s` rpt line 69 vs run 03
    line 67), while conv1-4 Register FF fell. The register increase is not
    explained.
  - Utilisation: LUT 4.9%, FF 10.6%, BRAM_18K 8.1%, DSP 0.3%, URAM 0.0% of
    the device; per-SLR LUT 14% (was 15%), BRAM 24%, FF 31%, DSP 1% (line
    99).
- **Timing:** top-level estimate unchanged at 2.808 ns (pcam_infer rpt line
  23), Fmax 356.13 MHz (HLS 200-789, log 1358). **Not timing-closed.**
  HLS 200-871 lists the same eight modules with the same estimates as run
  03: FC weight load 2.808 ns (log 586); conv2-5 `Pipeline_CONV_IC` 2.582,
  2.572, 2.562, 2.552 ns (log 795, 865, 934, 1004); `POOL_COL1` 2.606 (log
  831), `POOL_COL2` 2.663 (log 901), `POOL_COL3` 2.453 (log 970). conv1
  `Pipeline_CONV_IC` is not flagged (2.245 ns, its rpt line 23). HLS 200-790
  `All loop constraints were NOT satisfied` (log 1357), as in run 03.
- **Warnings (from `run04_noflat_col_synth.log`):** 0 critical warnings, 44
  warnings in total (run 03: 49).

  | ID | Run 03 | Run 04 | Kind |
  |---|---|---|---|
  | HLS 200-1016 | 8 | 8 | critical-path report (one per 200-871; log 588, 797, 833, 867, 903, 936, 972, 1006) |
  | HLS 200-871 | 8 | 8 | clock estimate over budget (see Timing) |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports (LOAD_PARAMS loops 269-273, log 624-698) |
  | HLS 200-960 | 6 | 1 | cannot flatten `FC_OC` only (log 466); the five `CONV_COL` messages are gone |
  | XFORM 203-561 | 0 | 0 | loop bound updates |
  | SYN 201-103 | 12 | 12 | name legalization (log 476-498) |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init (log 1316-1327) |

  - HLS 200-960 drop: the tool no longer tries to flatten `CONV_COL`, so
    it no longer reports that it cannot. This is an inference from the
    directive; no message says it.
- **Status:** best result so far (3.75x vs 00, 3.94 MAC/cycle), still far
  from the ~1,100 MAC/cycle target. The remaining per-pixel cost outside
  the MACs (9-10 cycles of (a) + 7 fill/drain) and conv1 (35.09% of the tile
  at 1.35 MAC/cycle) are the largest costs.

## Run 05 notes (`pcam_05_unroll_ic4`, 2026-11-29)

- **Sources:** `run05_unroll_ic4_synth.log` (v++ console capture, total
  0h 2m 12s, log 1461), `run05_unroll_ic4_csim.log` (vitis-run console
  capture), `run05_unroll_ic4_pcam_infer_csynth.rpt`,
  `run05_unroll_ic4_csynth.rpt`, `run05_unroll_ic4_csynth_design_size.rpt`,
  and per conv the `run05_unroll_ic4_conv3x3_requant_<inst>_s_csynth.rpt`
  (outer nest) and the inner-pipeline rpt:
  `run05_unroll_ic4_conv3x3_requant_<inst>_Pipeline_CONV_IC_csynth.rpt` for
  conv2-5, and
  `run05_unroll_ic4_conv3x3_requant_3_16_96_96_Pipeline_CONV_COL_csynth.rpt`
  for conv1 (conv1 has no `Pipeline_CONV_IC` module in this run). Also all
  five verbose schedules
  `run05_unroll_ic4_conv3x3_requant_<inst>_s.verbose.sched.rpt` plus
  `run05_unroll_ic4_conv3x3_requant_3_16_96_96_Pipeline_CONV_COL.verbose.sched.rpt`
  and the four conv2-5
  `run05_unroll_ic4_conv3x3_requant_<inst>_Pipeline_CONV_IC.verbose.sched.rpt`
  (copied from the component's `.autopilot/db/`), and
  `run05_unroll_ic4_pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL3_csynth.rpt`. Log line numbers follow
  Python `splitlines()`, as in the run 02-04 notes (synth log 1,461 lines,
  csim log 205 lines; both contain `\r\r\n`, so `grep -n` gives smaller
  numbers). Report line numbers are plain line numbers. Baseline for
  comparisons: run 04 (`run04_noflat_col_*` and the run 04 notes).
- **Change:** clone of `pcam_04_noflat_col` (same source, 1ee636a) plus one
  directive line,
  `syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=4`
  (`hls_config.cfg` line 20). Lines 16-19 are unchanged; a `diff` against
  `pcam_04_noflat_col/hls_config.cfg` shows only the added line.
- **Directive applied:** HLS 200-1465
  `Applying ini 'syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=4'`
  citing `hls_config.cfg(20)`, synth log 104 (also csim log 104). The four
  run 04 directives precede it at log 96, 98, 100, 102.
- **Bit-exact (C-level):** csim in release mode (csim log 118-119) printed
  `tiles : 1024`, `PASS: 1024/1024 tiles bit-exact against the golden model`
  and `CSim done with 0 errors` (csim log 169, 191, 193); csim 1056.75 s
  (log 197), vitis-run total 0h 17m 42s (log 205). RTL was generated but
  not co-simulated, so only the C model is verified bit-exact. csim does
  not depend on the directives, so this PASS verifies the C model only and
  says nothing about the unrolled / auto-pipelined RTL (no cosim yet).
- **Cycles/tile:** `TILE_LOOP` iteration latency 3,325,170
  (`run05_unroll_ic4_pcam_infer_csynth.rpt` line 74; `Pipelined no`).
  Versus run 04 (8,412,210): -5,087,040 (-60.47%), 2.53x. Speedup vs 00
  9.49x; 9.98 MAC/cycle; 90.22 tiles/s at 300 MHz (not timing-closed).
- **UNREQUESTED TOOL ACTION (conv1): `CONV_IC` unrolled completely, its
  pipeline directive dropped, and `CONV_COL` auto-pipelined.** The
  directive asked for a partial unroll by 4. conv1's `CONV_IC` has trip 3.
  - HLS 214-359 (log 180): `Unrolling loop 'CONV_IC' ... in function
    'conv3x3_requant<3, 16, 96, 96>': changing partial unrolling into
    complete unrolling since the unrolling factor (=3) is no less than the
    loop trip count (=3).` The message prints the factor as 3, not 4.
  - HLS 214-186 (log 182): `Unrolling loop 'CONV_IC'
    (pcam_infer.cpp:71:17) in function 'conv3x3_requant<3, 16, 96, 96>'
    completely with a factor of 3`.
  - **WARNING HLS 214-189 (log 184):** `Pipeline directive for loop
    'CONV_IC' (C:/GitRepos/PCAMCNN/phase2_hls/src/pcam_infer.cpp:71:17) in
    function 'conv3x3_requant<3, 16, 96, 96>' has been removed because the
    loop is unrolled completely
    (C:/GitRepos/PCAMCNN/phase2_hls/src/pcam_infer.cpp:61:0)`.
  - The `vitis` flow then pipelined `CONV_COL` on its own: HLS 214-376
    `automatically set the pipeline for Loop< CONV_COL> at
    pcam_infer.cpp:67:13` (log 214). The message does not name the
    instance, but only conv1 has a `..._Pipeline_CONV_COL` module (HLS
    200-42 log 768). SCHED 204-61 `Pipelining loop 'CONV_COL'` /
    `Discarding stage scheduling solution` (log 786-787), then HLS 200-1470
    `Pipelining result : Target II = NA, Final II = 1, Depth = 14, loop
    'CONV_COL'` (log 788).
  - **Result: conv1 2,952,257 -> 173,825 cycles** (-2,778,432, 16.98x;
    pcam_infer rpt line 55), 22.90 MAC/cycle.
  - Loop structure for conv1 now (no `CONV_IC` loop left):
    `CONV_OC` (trip 16, iteration 10,864; `_s` rpt line 49) ->
    `CONV_ROW` (trip 96, iteration 113; line 50) ->
    `Pipeline_CONV_COL` instance (latency 110; `_s` rpt line 41), whose
    `CONV_COL` loop has trip 96, II 1, iteration latency 14, loop latency
    108 (`..._Pipeline_CONV_COL_csynth.rpt` line 44; verbose schedule line
    70: `II = 1, depth = 14`).
  - 27 multiplier instances in `Pipeline_CONV_COL`: 15 DSP
    `mac_muladd_8ns_8s_*` (rpt DSP section lines 156-170) plus 12 LUT
    `mul_8ns_8s_16_1_1` (rpt instance table). DSP 15 (rpt line 64). 27
    MACs per cycle follows from II=1.
  - Weights: HLS 214-270 no longer names `c1w` (run 04 inferred complete
    dims 3,4, run 04 log 254-256 and 312). `c1w` is one bank, 1 BRAM_18K
    (pcam_infer rpt line 162; run 04: 9 LUTRAM banks). The `_s` verbose
    schedule loads the 27 weights `c1w_load` .. `c1w_load_26` two per state
    in states 2-16, once per output channel (lines 108-295), and passes
    them as scalar arguments to the `Pipeline_CONV_COL` call (line 351).
  - Inputs: `x0p` is now complete on dim 1 plus cyclic 3 on dims 2,3, i.e.
    27 banks (HLS 214-248 log 326), and the `Pipeline_CONV_COL` verbose
    schedule references 27 distinct `x0p` banks. Reading this as one bank
    per tap of the 3x3x3 window is INFERENCE.
  - Row cost = 113 - 110 = 3; OC cost = 10,864 - 96 x 113 = 16. In the
    `_s` schedule (19 FSM states, line 74; transition `17 --> 18 2`, line
    95), state 17 is the row header (line 309) and states 18-19 the call
    (lines 341, 353); states 2-16 are the weight loads. Mapping 3 = states
    17-19 and 16 = states 2-16 plus the exiting pass through state 17 is a
    reading of the transitions, not a report figure.
  - **Compared with run 01** (flattened `CONV_OC_CONV_ROW_CONV_COL`, II=1,
    147,482 cycles, 27.0 MAC/cycle): run 05 conv1 is +26,343. 173,825 =
    147,456 pixels + 1,536 rows x 17 + 16 x 16 + 1 = 147,456 + 26,112 +
    256 + 1. That the 17 per row is the 14-cycle `CONV_COL` fill (instance
    latency 110 - trip 96) plus the 3 row states is INFERENCE; run 01 paid
    the fill once per layer.
  - **Consequence:** the conv1 specialisation source change (run 02 notes:
    "a per-instance fix would need a source change later"; ladder 04 stop
    rule: "worth about 5.9M cycles") is now unnecessary. The remaining gap
    to run 01 is 26,343 cycles (0.79% of the tile).
- **Ladder 05 checklist, item by item:**
  - *HLS 200-1465 for the unroll directive:* yes, log 104 (above).
  - *HLS 214-186 unrolling `CONV_IC` by factor 4, and what happens for
    conv1:* conv2-5 yes, but the ID is **HLS 214-188**, not 214-186:
    `Unrolling loop 'CONV_IC' ... partially with a factor of 4` for conv5,
    conv4, conv3, conv2 (log 156, 162, 168, 174). No 214-186 names
    `CONV_IC` for conv2-5. conv1: complete unroll plus 214-189, above.
  - *HLS 214-270/214-248 channel-dim partitions:* yes, all inferred.
    - `c2w`..`c5w`: cyclic 4 on dim 2 plus complete on dims 3,4 (214-270
      log 272-294; applied 214-248 log 336-342). Run 04: complete dims 3,4
      only.
    - `p1p`..`p4p`: cyclic 4 on dim 1 plus cyclic 3 on dims 2,3 (214-270
      log 296-318; 214-248 log 328-334).
    - `x0p`: complete on dim 1 plus cyclic 3 on dims 2,3 (214-270 log
      320-324; 214-248 log 326). **The source cite differs:** the `x0p`
      messages cite `(pcam_infer.cpp:227:0)`, the array declaration, while
      every `c*w`/`p*p` message (and run 04's `x0p`) cites
      `(directive:2:9)`. INFERENCE: the `x0p` partition was inferred from
      conv1's auto-pipelined `CONV_COL`, not from the `CONV_IC` pipeline
      directive. The feature-map arrays `a1`..`a5`, whose partitions also
      come from auto-pipelined loops, cite their declaration lines as well
      (log 260-270), in both runs.
    - `c1w`: no partition (see above). `a1`..`a5`: unchanged.
  - *HLS 200-1470 `CONV_IC` Final II and Depth:* `Target II = 1, Final II =
    1, Depth = 10, loop 'CONV_IC'` in conv2-5 (log 858, 933, 1007, 1078;
    modules from HLS 200-42 at log 833, 908, 982, 1053), each preceded by
    SCHED 204-61 `Discarding stage scheduling solution` (log 857, 932,
    1006, 1077). **Depth is 10, not 9** (run 04: 9). conv1 has no
    `CONV_IC` pipeline (`CONV_COL` Depth 14, above).
  - *No new HLS 200-885 on conv loops; no HLS 200-1995:* yes. HLS 200-885
    x10, all LOAD_PARAMS `VITIS_LOOP_269_24`..`273_28` (log 654-728), as in
    run 04. The 16 HLS 200-1995 lines are INFO (log 120-150), no WARNING.
    Design size grew: Performance (3) array partition 25,565 instructions
    (log 144; design-size rpt line 27; run 04: 6,287), HW Transforms (2)
    10,182 (rpt line 32; run 04: 4,059). Converged in 0h 2m 12s (log 1461;
    run 04: 0h 1m 40s).
  - *DSP and BRAM growth:* DSP 31 -> 101, BRAM_18K 326 -> 408. See
    Resources.
  - *The HLS 200-871 list:* 5 modules (run 04: 8). See Timing.
- **Why Depth 10 (conv2-5).** The depth is from the log. The cause is
  INFERENCE from the archived conv2 schedule
  `run05_unroll_ic4_conv3x3_requant_16_32_48_48_Pipeline_CONV_IC.verbose.sched.rpt`:
  `II = 1, depth = 10` (line 70); the 36 products feed an `add_ln80_*`
  adder tree that widens to i22 by state 9 (`add_ln80_165 = add i22`, line
  1669), and the `acc_10 = add i32` accumulate is in state 10 (line 1680).
  Reading this as "one more adder level than with 9 products (run 04)" is
  the inference. XFORM 203-11
  balanced 36 expressions in each of conv2-5 and 27 in conv1 (log
  380-388); run 04 balanced 9 in each.
- **Per-layer conv results.** Inner loop from
  `..._Pipeline_CONV_IC_csynth.rpt` / `..._Pipeline_CONV_COL_csynth.rpt`
  line 44; loop nest from `..._s_csynth.rpt` lines 49-51; module latency
  from `run05_unroll_ic4_pcam_infer_csynth.rpt` lines 55-63. Overhead (a),
  (b), row cost and OC cost as defined in the run 04 notes.

  | Conv | Inner pipeline trip / latency / II (iter. latency) | `CONV_COL` trip x iter. (run 04 iter.) | Overhead (a) run 04 -> 05 | Overhead (b) | `CONV_ROW` iter. (row cost) | `CONV_OC` trip x iter. (OC cost) | Module latency | MAC/cycle (run 04) | Delta vs run 04 | Run 04 / Run 05 |
  |---|---|---|---|---|---|---|---|---|---|---|
  | conv1 (3→16 @96×96) | `CONV_COL` 96 / 108 / 1 (14); `CONV_IC` fully unrolled | pipelined, see inner (20) | 10 -> n/a | n/a | 113 (3) | 16 x 10,864 (16) | 173,825 | 22.90 (1.35) | -2,778,432 (-94.11%) | 16.98x |
  | conv2 (16→32 @48×48) | `CONV_IC` 4 / 12 / 1 (10) | 48 x 22 (33) | 10 -> 10 | 8 | 1,058 (2) | 32 x 50,788 (4) | 1,625,217 | 6.53 (4.36) | -811,008 (-33.29%) | 1.50x |
  | conv3 (32→64 @24×24) | `CONV_IC` 8 / 16 / 1 (10) | 24 x 26 (49) | 10 -> 10 | 8 | 626 (2) | 64 x 15,028 (4) | 961,793 | 11.04 (5.87) | -847,872 (-46.85%) | 1.88x |
  | conv4 (64→64 @12×12) | `CONV_IC` 16 / 24 / 1 (10) | 12 x 34 (81) | 10 -> 10 | 8 | 410 (2) | 64 x 4,924 (4) | 315,137 | 16.84 (7.09) | -433,152 (-57.89%) | 2.37x |
  | conv5 (64→128 @6×6) | `CONV_IC` 16 / 24 / 1 (10) | 6 x 33 (80) | 9 -> 9 | 7 | 200 (2) | 128 x 1,204 (4) | 154,113 | 17.22 (7.16) | -216,576 (-58.43%) | 2.41x |

  - `Pipeline_CONV_IC` instance latency 14 / 18 / 26 / 26 (conv2-5; its rpt
    line 32 and `_s` rpt line 41). Overhead (b) = `CONV_COL` iteration -
    instance latency.
  - Module latency = `CONV_OC` trip x iteration + 1 in every conv.
  - conv2-5 overheads (a), (b), row cost and OC cost are identical to run
    04. The `_s` FSMs are unchanged: 13 states for conv2-4, 12 for conv5
    (verbose schedule line 75), transitions `5 --> 6 2` and `6 --> 7 5`
    (lines 84-85). None of the five `_s` schedules contains a `= urem` or
    `= udiv` op.
  - Per pixel saved in conv2-5: 11 / 23 / 47 / 47 = run 04 `CONV_IC` loop
    latency (23 / 39 / 71 / 71) - run 05 (12 / 16 / 24 / 24).
  - **Reconciliation with run 04:** conv2-5 delta = -(pixels x per-pixel
    saving), since rows and output channels cost the same: 73,728 x 11 =
    811,008; 36,864 x 23 = 847,872; 9,216 x 47 = 433,152; 4,608 x 47 =
    216,576. conv1: 16 x (184,516 - 10,864) = 2,778,432. The conv deltas
    sum to -5,087,040, exactly the `TILE_LOOP` delta. In
    `pcam_infer_csynth.rpt` the only other latency changes are
    `VITIS_LOOP_258_1...` 509 -> 510 and `VITIS_LOOP_259_5...` 4,685 ->
    4,684 (line 41-42; parameter loads), net 0; load, pools, GAP and FC are
    unchanged.
- **Projection vs actual.** The run 04 ladder PROJECTION (`CONV_IC` Depth
  unchanged at 9, conv1 held at 2,952,257) was conv2 1,551,489 / conv3
  924,929 / conv4 305,921 / conv5 149,505, ~5.98M cycles/tile (5,979,186
  with the 95,085 non-conv cycles). Actual 3,325,170, 2,654,016 below.
  - conv2-5 each come in exactly one cycle per pixel above the projection:
    +73,728 / +36,864 / +9,216 / +4,608 = +124,416, the Depth 9 -> 10 step.
    The projection's own note ("each +1 of pipeline depth adds ~0.12M
    (124,416 conv2-5 pixels)") covers this; overheads (a), (b), row and OC
    came in as projected (unchanged).
  - conv1 came in 2,778,432 below its held value (the unrequested
    auto-pipeline above).
  - Net: -2,778,432 + 124,416 = -2,654,016.
  - Run 05 (3.33M cycles) already beats the ~4.7M config-only ceiling
    PROJECTION, which assumed conv1 unspecialised; that figure no longer
    applies.
- **Where the cycles go now:**
  - Conv layers total 3,230,085 cycles (97.14% of the tile). The other
    95,085 cycles (2.86%; load, pools, GAP, FC) are the same as in run 04.
  - **conv2 is now the largest stage: 1,625,217 cycles, 48.88% of the
    tile** (conv3 28.92%, conv4 9.48%, conv1 5.23%, conv5 4.63%).
  - Over the 124,416 conv2-5 output pixels:
    - `CONV_IC` loop latency x pixels = 1,806,336 (54.32%). Inside it, the
      8 fill/drain cycles per pixel (loop latency - trip) are 995,328
      (29.93%).
    - Overhead (a) x pixels = 737,280 + 368,640 + 92,160 + 41,472 =
      1,239,552 (37.28%).
    - Row cost 9,216 + OC cost 1,152 + 4 module entries = 10,372.
    - These sum to 3,056,260, the conv2-5 total.
  - conv1: 147,456 of its 173,825 cycles issue one pixel (27 MACs) each;
    26,369 (0.79% of the tile) are fill, row and OC overhead.
  - MAC-issuing cycles: conv2-5 pixels x IC trip = 811,008 (36 MACs each)
    plus conv1 147,456 = 958,464, **28.82% of the tile** (run 04: 43.82%).
    Per pixel the MAC-issuing fraction in conv2-5 is 4/22 (18.2%), 8/26
    (30.8%), 16/34 (47.1%), 16/33 (48.5%).
  - **The fixed per-pixel cost now dominates:** 8 fill/drain + 10 overhead
    (a) = 18 cycles per conv2-5 pixel (17 in conv5), 2,234,880 cycles,
    **67.21% of the tile**. conv2 is the worst case: 4 MAC-issuing cycles
    out of 22.
- **Resources** (pcam_infer rpt line 95 vs run 04):

  | Resource | Run 04 | Run 05 | Delta |
  |---|---|---|---|
  | DSP | 31 | 101 | +70 |
  | BRAM_18K | 326 | 408 | +82 (+25.2%) |
  | LUT | 63,832 | 92,215 | +28,383 (+44.5%) |
  | FF | 275,243 | 287,162 | +11,919 (+4.3%) |
  | URAM | 0 | 0 | 0 |

  - **DSP +70, all in the conv instances** (pcam_infer rpt lines 112-116):
    conv1 5 -> 15, conv2-5 5 -> 20 each. conv2-5 `Pipeline_CONV_IC`: 20 DSP
    `mac_muladd_8ns_8s_*` (conv2 rpt DSP section lines 176-195) plus 16 LUT
    `mul_8ns_8s_16_1_1` = 36 multipliers (run 04: 5 DSP + 4 LUT = 9). conv1
    `Pipeline_CONV_COL`: 15 DSP + 12 LUT = 27 (run 04 `Pipeline_CONV_IC`:
    9). The rest of the design is unchanged (`mul_32s_32s_64_2_1` 4,
    `FC_IC` 1, `VITIS_LOOP_258` 1).
  - **BRAM_18K +82, all in Memory** (Instance BRAM 30, `gmem_m_axi`,
    unchanged). Per array from the Memory sections (run 05 rpt lines
    147-533, Total line 532; run 04 lines 147-307, Total line 306),
    run 04 -> run 05:
    - `c1w` 0 (9 LUTRAM banks) -> 1 (1 bank, line 162): +1.
    - `c2w` 9 -> 0: 36 banks of 128 words, now LUTRAM (e.g. line 179): -9.
    - `c3w` 9 -> 36: +27. `c4w` 18 -> 36: +18. `c5w` 36 -> 36: 0.
    - `x0p` 18 (9 banks) -> 27 (27 banks, e.g. line 504): +9.
    - `p1p` 36 -> 36: 0. `p2p` 18 -> 36: +18. `p3p` 9 -> 36: +27.
    - `p4p` 9 -> 0: 36 banks of 144 words, now LUTRAM (e.g. line 468): -9.
    - `a1`..`a5` and the parameter arrays: unchanged.
    - Sum +82. Banks 154 -> 380; words unchanged at 521,547 (Total lines).
      Memory FF 952 -> 1,456 and LUT 1,529 -> 3,248 (LUTRAM banks).
  - **LUT +28,383:** Instance +18,293 (50,917 -> 69,210, line 90),
    Multiplexer +8,371 (7,641 -> 16,012, line 92), Memory +1,719,
    Expression unchanged (3,745).
    - Conv `_s` instances (lines 112-116), conv1-5: 3,463 / 3,443 / 3,391 /
      3,330 / 3,245 -> 6,082 / 7,241 / 7,186 / 7,137 / 7,054, sum +17,828.
      Inside each conv2-5 `Pipeline_CONV_IC`, `sparsemux_7_2_8` instances
      went 18 -> 72 and Multiplexer LUT 531 -> 1,989 (conv2, rpt line 61).
    - The other +465: `LOAD_TILE` +103, the four pool modules +38 net, the
      five parameter-load pipelines (`VITIS_LOOP_258`..`262`) +324 net.
      Attributing these to the re-banked arrays they write is INFERENCE.
  - **FF +11,919:** Instance +11,415 (270,449 -> 281,864): conv `_s`
    1,661 / 1,647 / 1,627 / 1,599 / 1,816 -> 2,761 / 4,105 / 4,084 / 4,056 /
    4,272 (sum +10,928); `LOAD_TILE` +145, pools +213, parameter loads +129.
    Memory +504. Register unchanged (3,842).
  - Utilisation: LUT 7.1%, FF 11.0%, BRAM_18K 10.1%, DSP 1.1%, URAM 0.0% of
    the device; per-SLR BRAM 30%, DSP 3%, FF 33%, LUT 21% (line 99).
  - **Plausibility (INFERENCE):** the deltas split into two sources.
    - conv1-driven (unrequested auto-pipeline): `c1w` 9 LUTRAM banks -> 1
      BRAM bank (+1) and `x0p` 9 -> 27 banks (+9), i.e. +10 BRAM_18K;
      conv1 multipliers x3 (9 -> 27), DSP 5 -> 15, i.e. +10 DSP.
    - conv2-5 4x lanes (the requested change): multipliers 9 -> 36 per
      conv, DSP +60; `c2w`..`c5w` and `p1p`..`p4p` re-banked 9 -> 36 banks,
      BRAM_18K +72 net (smallest banks moved to LUTRAM; words unchanged).
    - Both are consistent with the multiplier-lane changes. LUT grew most
      in relative terms (+44.5%), mostly in the conv instances and
      multiplexers.
- **Timing:** top-level estimate unchanged at 2.808 ns (pcam_infer rpt line
  23), Fmax 356.13 MHz (HLS 200-789, log 1424). **Not timing-closed.**
  HLS 200-871 now lists five modules (run 04: eight):
  - FC weight load `VITIS_LOOP_264_21_VITIS_LOOP_265_22` 2.808 ns (log
    616), unchanged.
  - conv1 `Pipeline_CONV_COL` 2.553 ns (log 789), a new module. Critical
    path (HLS 200-1016, log 791-795): `x` load -> `add_ln68_4` -> 15-bit
    `mul_ln81` (1.460 ns); reading it as an index multiply is INFERENCE.
  - `POOL_COL1` 2.606 ns (log 885), `POOL_COL2` 2.663 ns (log 960),
    unchanged.
  - conv4 `Pipeline_CONV_IC` 2.514 ns (log 1008; run 04 2.562). Critical
    path (log 1010-1015): `ic` load -> three adds from source line 81.
  - No longer flagged: conv2, conv3 and conv5 `Pipeline_CONV_IC` (2.245 ns
    each now, their rpt line 23; run 04 2.582 / 2.572 / 2.552) and
    `POOL_COL3` (2.287 ns,
    `run05_unroll_ic4_pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL3_csynth.rpt`
    line 23; run 04 2.453).
  - HLS 200-790 `All loop constraints were NOT satisfied` (log 1423), as in
    run 04.
- **Warnings (from `run05_unroll_ic4_synth.log`):** 0 critical warnings, 39
  warnings in total (run 04: 44).

  | ID | Run 04 | Run 05 | Kind |
  |---|---|---|---|
  | HLS 214-189 | 0 | 1 | pipeline directive on conv1 `CONV_IC` removed (log 184; see above) |
  | HLS 200-1016 | 8 | 5 | critical-path report (one per 200-871; log 618, 791, 887, 962, 1010) |
  | HLS 200-871 | 8 | 5 | clock estimate over budget (see Timing; log 616, 789, 885, 960, 1008) |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports (LOAD_PARAMS loops 269-273, log 654-728) |
  | HLS 200-960 | 1 | 1 | cannot flatten `FC_OC` (log 496) |
  | HLS 200-1995 (WARNING) | 0 | 0 | 16 INFO lines only (log 120-150) |
  | SYN 201-103 | 12 | 12 | name legalization (log 506-528) |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init (log 1383-1394) |

  - 200-871/200-1016 modules, run 04 -> run 05: dropped conv2, conv3,
    conv5 `Pipeline_CONV_IC` and `POOL_COL3`; added conv1
    `Pipeline_CONV_COL`; kept the FC weight load, `POOL_COL1`, `POOL_COL2`
    and conv4 `Pipeline_CONV_IC`.
  - XFORM 203-541 x26 (log 444-494) and HLS 200-2061 x26 (log 392-442),
    all `in function 'pcam_infer'`, as in run 04. RTGEN 206-100 generates
    the same five `urem_*_1` cores, 2 instances each (log 1238, 1265,
    1290, 1315, 1340), and no `urem_*_seq`.
- **Status:** best result so far (9.49x vs 00, 9.98 MAC/cycle), still about
  110x short of the ~1,100 MAC/cycle target. conv2 (48.88% of the tile)
  and the fixed 17-18 cycles per conv2-5 pixel (67.21% of the tile) are
  the largest costs.

## Run 06 notes (`pcam_06_unroll_ic16`, 2026-11-29)

- **Sources:** `run06_unroll_ic16_synth.log` (v++ console capture, total
  0h 18m 30s, log 1671), `run06_unroll_ic16_csim.log` (vitis-run console
  capture), `run06_unroll_ic16_pcam_infer_csynth.rpt`,
  `run06_unroll_ic16_csynth.rpt`, `run06_unroll_ic16_csynth_design_size.rpt`,
  and per conv the `run06_unroll_ic16_conv3x3_requant_<inst>_s_csynth.rpt`
  (outer nest) and the inner-pipeline rpt:
  `run06_unroll_ic16_conv3x3_requant_<inst>_Pipeline_CONV_COL_csynth.rpt`
  for conv1 and conv2, and
  `run06_unroll_ic16_conv3x3_requant_<inst>_Pipeline_CONV_IC_csynth.rpt`
  for conv3-5. Verbose schedules (copied from the component's
  `.autopilot/db/`): all five
  `run06_unroll_ic16_conv3x3_requant_<inst>_s.verbose.sched.rpt`,
  `run06_unroll_ic16_conv3x3_requant_16_32_48_48_Pipeline_CONV_COL.verbose.sched.rpt`,
  `run06_unroll_ic16_conv3x3_requant_32_64_24_24_Pipeline_CONV_IC.verbose.sched.rpt`
  and
  `run06_unroll_ic16_conv3x3_requant_3_16_96_96_Pipeline_CONV_COL.verbose.sched.rpt`
  (487,045 B). Per the archive rule (see **Archive** at the top), the
  conv4 and conv5 `Pipeline_CONV_IC.verbose.sched.rpt` (2,548,960 B and
  2,629,641 B) were not archived because nothing in these notes cites
  them; they stay in the gitignored
  `workspace/pcam_06_unroll_ic16/pcam_06_unroll_ic16/hls/.autopilot/db/`
  and are lost on cleanup. Also archived for the timing citations:
  `run06_unroll_ic16_pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL1_csynth.rpt`
  and `..._POOL_COL2_csynth.rpt`. Log line numbers follow Python
  `splitlines()`, as in the run 02-05 notes (synth log 1,671 lines, csim
  log 205 lines; both contain `\r\r\n`, so `grep -n` gives smaller
  numbers). Report line numbers are plain line numbers. Baseline for
  comparisons: run 05 (`run05_unroll_ic4_*` and the run 05 notes).
- **Change:** clone of `pcam_05_unroll_ic4` (same source, 1ee636a) with
  `hls_config.cfg` line 20 edited in place from `factor=4` to
  `factor=16`:
  `syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=16`.
  A `diff` against `pcam_05_unroll_ic4/hls_config.cfg` shows only line 20
  (`20c20`). Lines 16-19 are unchanged.
- **Directive applied:** HLS 200-1465
  `Applying ini 'syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=16'`
  citing `hls_config.cfg(20)`, synth log 104 (also csim log 104). The four
  other directives are at log 96, 98, 100, 102.
- **Bit-exact (C-level):** csim in release mode (csim log 118-119) printed
  `tiles : 1024`, `PASS: 1024/1024 tiles bit-exact against the golden model`
  and `CSim done with 0 errors` (csim log 169, 191, 193); csim 963.598 s
  (log 197), vitis-run total 0h 16m 9s (log 205). RTL was generated but
  not co-simulated. csim does not depend on the directives, so this PASS
  verifies the C model only and says nothing about the unrolled /
  auto-pipelined RTL (no cosim yet).
- **Cycles/tile:** `TILE_LOOP` iteration latency 1,533,362
  (`run06_unroll_ic16_pcam_infer_csynth.rpt` line 74; `Pipelined no`).
  Versus run 05 (3,325,170): -1,791,808 (-53.89%), 2.17x. Speedup vs 00
  20.58x; 21.64 MAC/cycle; 195.65 tiles/s at 300 MHz (not timing-closed).
- **conv2: `CONV_IC` unrolled completely, its pipeline directive dropped,
  `CONV_COL` auto-pipelined.** This is a tool action, but it is the one
  the run was designed to trigger (ladder 06: "Expect the conv1 mechanism
  (HLS 214-359, 214-189, 214-376 auto-pipeline of `CONV_COL`)"), so it is
  not logged as unrequested.
  - HLS 214-359 (log 174): `Unrolling loop 'CONV_IC' ... in function
    'conv3x3_requant<16, 32, 48, 48>': changing partial unrolling into
    complete unrolling since the unrolling factor (=16) is no less than
    the loop trip count (=16).`
  - HLS 214-186 (log 176): `... completely with a factor of 16`.
  - **WARNING HLS 214-189 (log 178):** `Pipeline directive for loop
    'CONV_IC' (...pcam_infer.cpp:71:17) in function
    'conv3x3_requant<16, 32, 48, 48>' has been removed because the loop is
    unrolled completely`.
  - conv1 repeats the run 05 sequence: HLS 214-359 (log 184, factor
    printed as 3), 214-186 (log 186), WARNING 214-189 (log 188).
  - HLS 214-376 `automatically set the pipeline for Loop< CONV_COL> at
    pcam_infer.cpp:67:13` appears once (log 218), as in run 05, and does
    not name the instance. Two `..._Pipeline_CONV_COL` modules exist (HLS
    200-42 log 764 conv1, log 829 conv2). Reading the single message as
    covering both instances is INFERENCE.
  - conv2: SCHED 204-61 `Pipelining loop 'CONV_COL'` (log 913), then HLS
    200-1470 `Pipelining result : Target II = NA, Final II = 1, Depth =
    15, loop 'CONV_COL'` (log 914). No `Discarding stage scheduling
    solution` line for conv2 (conv1 has one, log 783).
  - **Result: conv2 1,625,217 -> 103,745 cycles** (-1,521,472, 15.67x;
    pcam_infer rpt line 57), 102.34 MAC/cycle.
  - Loop structure: `CONV_OC` (trip 32, iteration 3,242; `_s` rpt line 49)
    -> `CONV_ROW` (trip 48, iteration 66; line 50) -> `Pipeline_CONV_COL`
    instance (latency 63; `_s` rpt line 41), whose `CONV_COL` loop has
    trip 48, II 1, iteration latency 15, loop latency 61
    (`..._16_32_48_48_Pipeline_CONV_COL_csynth.rpt` line 44; verbose
    schedule line 70: `II = 1, depth = 15`).
  - 144 multipliers in `Pipeline_CONV_COL`: 81 DSP `mac_muladd_8ns_8s_*`
    (rpt DSP section lines 441-521) plus 63 LUT `mul_8ns_8s_16_1_1` (rpt
    instance lines 82-144). DSP 81 (rpt line 64). 144 = 16 x 9 MACs per
    II=1 iteration.
  - Weights: no HLS 214-270 names `c2w` (run 05: cyclic 4 dim 2 plus
    complete 3,4, run 05 log 272-276). `c2w` is now one bank, 4 BRAM_18K
    (pcam_infer rpt line 164; run 05: 36 LUTRAM banks). The conv2 `_s`
    verbose schedule has 77 FSM states (line 74) and loads 2 `c2w` words
    per state in states 2-73 (lines 164-1143), i.e. 144 weights per output
    channel, passed to the `Pipeline_CONV_COL` call (states 76-77, lines
    1210, 1215). Same pattern as conv1's `c1w` in run 05.
  - Inputs: `p1p` complete on dim 1 plus cyclic 3 on dims 2,3 (HLS 214-270
    log 294-298, citing `pcam_infer.cpp:228:0`, not `directive:2:9`; HLS
    214-248 log 332), 144 banks. INFERENCE, as for `x0p` in run 05: the
    partition comes from the auto-pipelined `CONV_COL`, not from the
    `CONV_IC` directive. The conv2 `CONV_COL` schedule issues 1,296 `p1p`
    loads in state 2, in nine predicated groups of 144 (predicates on
    `trunc_ln68` and `tmp_2982` = 0/1/2), so 144 fire per iteration.
    Reading the predicates as y mod 3 and x mod 3 is INFERENCE.
  - Row cost = 66 - 63 = 3; OC cost = 3,242 - 48 x 66 = 74. In the `_s`
    FSM (transitions `75 --> 76 2`, `77 --> 75`; lines 153, 155), states
    75-77 are the row loop and states 2-74 precede it (2-73 weight loads,
    74 output-address setup, line 1144). Mapping 74 = states 2-74 plus the
    exiting pass through state 75 is a reading of the transitions, not a
    report figure.
  - 103,745 = 73,728 pixels + 1,536 rows x 18 + 32 x 74 + 1. That the 18
    per row is the 15-cycle `CONV_COL` fill (63 - 48) plus the 3 row states
    is INFERENCE.
- **Ladder 06 checklist, item by item:**
  - *HLS 200-1465 citing `hls_config.cfg(20)` with `factor=16`:* yes, log
    104 (above).
  - *HLS 214-188 factor 16 for conv3-5:* yes, `Unrolling loop 'CONV_IC'
    ... partially with a factor of 16` for conv5, conv4, conv3 (log 156,
    162, 168).
  - *conv2: HLS 214-359 / 214-189 / 214-376, and HLS 200-1470 `Target II =
    NA, Final II = 1` on `CONV_COL`:* yes, log 174 / 178 / 218 / 914
    (Depth 15, inside the projected 14-16).
  - *HLS 214-270 cyclic 16 on `p*p` dim 1 and `c*w` dim 2:* **only partly.**
    Exactly as reported (214-270 log 264-322; applied 214-248 log
    324-348):
    - `c4w`, `c5w`: cyclic 16 on dim 2 plus complete on dims 3,4 (log
      282-292; 214-248 log 336, 334).
    - `c3w`: **complete** on dims 2, 3 and 4 (log 276-280; 214-248 log 338:
      `Complete partitioning on dimension 2. Complete partitioning on
      dimension 3. Complete partitioning on dimension 4.`), not cyclic 16.
      Dim 2 of `c3w` is 32.
    - `c2w`: no partition (above). `c1w`: no partition (as run 05).
    - `p3p`, `p4p`: cyclic 16 on dim 1 plus cyclic 3 on dims 2,3 (log
      306-316; 214-248 log 328, 326).
    - `p2p`: **complete** on dim 1 plus cyclic 3 on dims 2,3 (log 300-304,
      `directive:2:9`; 214-248 log 330). Dim 1 of `p2p` is 32.
    - `p1p`: complete on dim 1 plus cyclic 3 on dims 2,3, from the conv2
      auto-pipeline (log 294-298, declaration cite; 214-248 log 332).
    - `x0p`: complete dim 1 plus cyclic 3 on dims 2,3, unchanged (log
      318-322; 214-248 log 324).
    - `a1`..`a4` cyclic 2 dim 2, `a5` complete dims 2,3 (log 264-274):
      unchanged from run 05 (run 05 log 260-270).
  - *No HLS 200-885 on conv loops:* yes. HLS 200-885 x10, all LOAD_PARAMS
    `VITIS_LOOP_269_24`..`273_28` (log 650-724; II = 3, log 654, 672, 690,
    708, 726), as in run 05.
  - *HLS 200-1995 Performance (3) instruction count:* **234,888, printed as
    a WARNING** (log 144; design-size rpt line 27, marked `*` = "Exceeded
    design size warning message threshold", line 34). Run 05 25,565
    (9.19x more), run 02 1,628,713 (run 06 is 14.4% of run 02). The other
    15 HLS 200-1995 lines are INFO (log 120-150). Performance (4) fell back
    to 36,073 (log 146) and HW Transforms (2) ended at 36,285 (log 150;
    rpt line 32; run 05 10,182). The per-function table (rpt lines 46-58)
    gives end-of-Performance-phase values, i.e. after step (4)
    simplification (`pcam_infer` 36,073, line 40), not a split of the
    step (3) 234,888: conv1 925, conv2 4,552, **conv3 8,303**, conv4 4,589,
    conv5 4,816 (run 05: 925 / 1,217 / 1,217 / 1,217 / 1,444).
    Converged, so not the run 02 signature, but the largest count of any
    converged run.
  - *Pipeline depths:* conv1 `CONV_COL` 14 (log 784), conv2 `CONV_COL` 15
    (log 914), conv3 `CONV_IC` 8 (log 1043), conv4 `CONV_IC` 10 (log 1163),
    conv5 `CONV_IC` 11 (log 1283). All II = 1; conv3-5 `Target II = 1`.
  - *The HLS 200-871 list:* 3 modules (run 05: 5). See Timing.
  - *BRAM (up to 144 banks per layer):* BRAM_18K 408 -> 484. `c5w` and
    `p1p` have 144 BRAM banks each; `c3w` and `p2p` have 288 banks each
    but in LUTRAM. See Resources.
  - *Synthesis-time risk (run 02: a 144-MAC body scheduled in 128 s; four
    here):* the four 144-MAC bodies scheduled in 49.201 s (conv2
    `CONV_COL`, log 925), 31.787 s (conv3, log 1045), 90.679 s (conv4, log
    1165) and 64.222 s (conv5, log 1285), each under 128 s. The total run
    time was dominated by other phases; see Synthesis cost.
  - *Fallback (did not converge -> factor 8):* not triggered.
- **conv3-5: partial unroll by 16.** `CONV_IC` trip 2 / 4 / 4, II 1,
  iteration latency (Depth) 8 / 10 / 11, loop latency 8 / 12 / 13
  (`..._Pipeline_CONV_IC_csynth.rpt` line 44), instance latency 10 / 14 /
  15 (its rpt line 32; `_s` rpt line 41). 144 multipliers each: 80 DSP
  `mac_muladd_8ns_8s_*` plus 64 LUT `mul_8ns_8s_16_1_1` (conv3 rpt lines
  1304-1383 and 80-143; conv4 and conv5 lines 440-519 and 80-143).
  - conv4 and conv5 behave like run 05 with shorter `CONV_IC` loops:
    overhead (a) 10 / 9 and row cost 2 unchanged, `_s` FSMs 13 / 12 states
    (verbose schedule line 75), as in run 05.
  - **conv3 does not.** Overhead (a) = `CONV_COL` iteration - `CONV_IC` loop
    latency = 23 - 8 = 15 (run 05: 26 - 16 = 10). Row cost 555 - 24 x 23 =
    3 (run 05: 2). The `CONV_IC` loop got 8 cycles shorter (16 -> 8), but
    the pixel only 3 cycles shorter (26 -> 23).
- **Why conv3's overhead (a) rose 10 -> 15.** The state counts and load
  counts are from the archived `_s` schedule
  (`run06_unroll_ic16_conv3x3_requant_32_64_24_24_s.verbose.sched.rpt`);
  the explanation is INFERENCE.
  - The FSM has 19 states (line 75; run 05: 13). The per-pixel loop is
    states 7-19 (transitions `7 --> 8 5` and `19 --> 7`, lines 86 and 98),
    13 states, versus states 6-13, 8 states, in run 05 (run 05 lines 85 and
    92: `6 --> 7 5`, `13 --> 6`). In both runs `CONV_COL` iteration = per-pixel states +
    `CONV_IC` instance latency: 13 + 10 = 23, 8 + 18 = 26. Overhead (b) =
    13 (run 05: 8).
  - States 7-12 (lines 1059-8888) are new. They contain 2,592 `p2p` loads
    per pixel, issued 288 / 576 / 576 / 576 / 576 in states 7-11 and
    completed in states 8-12 (two-cycle `[2/2]`/`[1/2]` loads). 2,304 of
    the issues have `Predicate = true` and 288 have `(!icmp_ln67)`. The
    loaded values are passed as scalar arguments to the
    `Pipeline_CONV_IC` call in states 13-14 (line 8889 onward). The run 05
    conv3 `_s` schedule has no `p2p` load.
  - States 15-19 are the requantize and store, as in run 05 states 9-13.
    State 6 is a new state between the row header (state 5) and the pixel
    loop, which matches the row cost going 2 -> 3 (INFERENCE from the
    transitions `5 --> 6 2`, `6 --> 7`, lines 84-85).
  - INFERENCE: `p2p` is now complete on dim 1 (32 channel banks) x cyclic 3
    x cyclic 3 = 288 banks (214-248 log 330). 2,592 = 288 x 9: every bank
    appears to be read 9 times per pixel, and the conv3 `CONV_IC` schedule
    selects among them with `sparsemux` on two 2-bit indices (e.g.
    `run06_unroll_ic16_conv3x3_requant_32_64_24_24_Pipeline_CONV_IC.verbose.sched.rpt`
    lines 2987-2991). 576 per state is exactly 288 banks x 2 ports (RAM
    cores `<Ports = 2>`, e.g. line 1655). Not all 5 issue states are
    port-limited, though: the load addresses become ready over states 7-9.
    - The column terms come from the two `x 43` multiplies `mul16` and
      `mul_ln71` (1.27 ns each, state 7, lines 1363 and 1366), each
      followed by a `partselect` (the in-bank address, a reciprocal /3).
      State 7's delay is 1.97 ns (line 1059) = 1.27 + 0.70.
    - The nine address adds `add_ln81_28`..`add_ln81_36` (source line 81)
      fall in states 7 / 8 / 9 as 1 / 2 / 6: line 1072; lines 1663 and
      1954; lines 3110-3693. States 10-12 hold none.
    - So state 7 issues only the loads whose address is ready (288), and
      from state 8 on the issue rate is the port bound. Overall this is a
      ceil(9 addresses x 288 banks / (288 banks x 2 ports))-type bound
      (2,592 / 576 = 4.5), giving 5 issue states.
    - The `x 43` multiply + `partselect` is not new: run 05's conv3 `_s`
      has the same `mul13`/`mul_ln71` and `partselect` in its per-pixel
      state 6 (run 05 schedule lines 192-196). What is new is the 2,592
      loads that depend on it.
    - The extra states are therefore the cost of the tool hoisting an
      unpredicated 32-channel window gather out of the pipeline. In
      conv2's pipelined `CONV_COL` the same 9-way pattern is predicated, so
      only 144 loads fire per iteration (above).
  - INFERENCE: the hoist also explains why conv3's `CONV_IC` Depth is 8,
    shorter than conv4/conv5 (10/11): its operands arrive as arguments, so
    the pipeline has no load stages. Why the tool chose complete dim-1
    partitioning of `p2p` (and dim 2 of `c3w`) for trip 2 rather than
    cyclic 16 is not stated in the log.
  - conv3 `_s` resources support the hoist: 41,097 LUT / 26,513 FF, of
    which `Pipeline_CONV_IC` is 22,815 / 2,775 (`_s` rpt lines 71, 87), so
    18,282 LUT and 23,738 FF sit in the `_s` module itself (conv4 `_s`
    minus its pipeline: 1,614 LUT / 616 FF, lines 71, 87).
- **Per-layer conv results.** Inner loop from
  `..._Pipeline_CONV_IC_csynth.rpt` / `..._Pipeline_CONV_COL_csynth.rpt`
  line 44; loop nest from `..._s_csynth.rpt` lines 49-51; module latency
  from `run06_unroll_ic16_pcam_infer_csynth.rpt` lines 55-63. Overhead (a),
  (b), row cost and OC cost as defined in the run 04 notes.

  | Conv | Inner pipeline trip / latency / II (iter. latency) | `CONV_COL` trip x iter. (run 05 iter.) | Overhead (a) run 05 -> 06 | Overhead (b) | `CONV_ROW` iter. (row cost) | `CONV_OC` trip x iter. (OC cost) | Module latency | MAC/cycle (run 05) | Delta vs run 05 | Run 05 / Run 06 |
  |---|---|---|---|---|---|---|---|---|---|---|
  | conv1 (3→16 @96×96) | `CONV_COL` 96 / 108 / 1 (14); `CONV_IC` fully unrolled | pipelined, see inner (pipelined) | n/a | n/a | 113 (3) | 16 x 10,864 (16) | 173,825 | 22.90 (22.90) | 0 | 1.00x |
  | conv2 (16→32 @48×48) | `CONV_COL` 48 / 61 / 1 (15); `CONV_IC` fully unrolled | pipelined, see inner (22) | 10 -> n/a | n/a | 66 (3) | 32 x 3,242 (74) | 103,745 | 102.34 (6.53) | -1,521,472 (-93.62%) | 15.67x |
  | conv3 (32→64 @24×24) | `CONV_IC` 2 / 8 / 1 (8) | 24 x 23 (26) | 10 -> **15** | 13 | 555 (3) | 64 x 13,324 (4) | 852,737 | 12.45 (11.04) | -109,056 (-11.34%) | 1.13x |
  | conv4 (64→64 @12×12) | `CONV_IC` 4 / 12 / 1 (10) | 12 x 22 (34) | 10 -> 10 | 8 | 266 (2) | 64 x 3,196 (4) | 204,545 | 25.95 (16.84) | -110,592 (-35.09%) | 1.54x |
  | conv5 (64→128 @6×6) | `CONV_IC` 4 / 13 / 1 (11) | 6 x 22 (33) | 9 -> 9 | 7 | 134 (2) | 128 x 808 (4) | 103,425 | 25.66 (17.22) | -50,688 (-32.89%) | 1.49x |

  - Module latency = `CONV_OC` trip x iteration + 1 in every conv.
  - conv1 is unchanged from run 05 (same latencies, DSP 15, LUT 6,082, FF
    2,761; pcam_infer rpt line 114).
  - Per pixel saved: conv4 12 = run 05 `CONV_IC` loop latency 24 - 12;
    conv5 11 = 24 - 13; conv3 3 = (16 - 8) - 5 (overhead (a) +5).
  - **Reconciliation with run 05:** conv2: 32 x (50,788 - 3,242) =
    1,521,472. conv3: 36,864 pixels x 3 - 1,536 rows x 1 = 109,056. conv4:
    9,216 x 12 = 110,592. conv5: 4,608 x 11 = 50,688. The conv deltas sum
    to -1,791,808, exactly the `TILE_LOOP` delta. In `pcam_infer_csynth.rpt`
    the only other latency changes are the parameter loads
    `VITIS_LOOP_259_5...` 4,684 -> 4,685, `VITIS_LOOP_260_9...` 18,509 ->
    18,508 and `VITIS_LOOP_261_13...` 36,941 -> 36,940 (lines 42-44; net
    -1). Since the conv deltas alone equal the `TILE_LOOP` delta, these
    are outside `TILE_LOOP` (INFERENCE, consistent with them being
    parameter loads). Load, pools, GAP and FC are unchanged; non-conv
    cycles in the tile are 95,085, as in run 05.
- **Projection vs actual.** The ladder 06 PROJECTION was conv2 ~100-103k,
  conv3 ~741-777k, conv4 ~205-214k, conv5 ~99-103k, ~1.41-1.47M
  cycles/tile, with conv1 173,825 and non-conv 95,085 held. Actual
  1,533,362: ~0.06-0.12M above the range.
  - Reconstruction (INFERENCE; the ladder does not state its formula): the
    run 05 cost model with `CONV_IC` loop latency = trip + D - 2, D = 10-11,
    overheads (a) 10/10/9, row cost 2, OC cost 4, and conv2 = 32 x (48 x
    (48 + D + 3) + 16) + 1 with D = 14-16 (conv1's row and OC costs)
    reproduces the ranges: conv2 100,353-103,425, conv3 740,609-777,473,
    conv4 204,545-213,761, conv5 98,817-103,425, total 1,413,234-1,466,994.
  - conv2 103,745: 320 above the high end. Depth 15 is inside 14-16; the OC
    cost is 74, not 16 (+58 x 32 = +1,856 against the reconstruction at
    D = 15, 101,889).
  - **conv3 852,737: 75,264 above the high end, the miss.** Depth 8 is
    better than the assumed 10-11, but overhead (a) is 15, not 10, and the
    row cost 3, not 2. With overhead (a) 10 and row cost 2 at Depth 8 the
    same formula gives 666,881 (INFERENCE, arithmetic only).
  - conv4 204,545: the low end exactly (Depth 10). conv5 103,425: the high
    end exactly (Depth 11).
  - Against the 1,466,994 high end: conv2 +320, conv3 +75,264, conv4
    -9,216, conv5 0, total +66,368.
- **Where the cycles go now:**
  - Conv layers total 1,438,277 cycles (93.80% of the tile). The other
    95,085 cycles (6.20%; load, pools, GAP, FC) are the same as in run 05.
  - **conv3 is now the largest stage: 852,737 cycles, 55.61% of the
    tile** (conv4 13.34%, conv1 11.34%, conv2 6.77%, conv5 6.74%).
  - Over the 50,688 conv3-5 output pixels:
    - `CONV_IC` loop latency x pixels = 294,912 + 110,592 + 59,904 =
      465,408 (30.35%).
    - Overhead (a) x pixels = 552,960 + 92,160 + 41,472 = 686,592
      (44.78%). **conv3's overhead (a) alone is 552,960, 36.06% of the
      tile.**
    - Row cost 7,680 + OC cost 1,024 + 3 module entries.
    - These sum to 1,160,707, the conv3-5 total.
  - conv1 and conv2 issue one pixel per cycle for 147,456 and 73,728
    cycles; their fill, row and OC overhead is 26,369 and 30,017.
  - MAC-issuing cycles: conv3-5 pixels x IC trip = 129,024 (144 MACs each)
    plus conv2 73,728 (144 MACs) plus conv1 147,456 (27 MACs) = 350,208,
    **22.84% of the tile** (run 05: 28.82%). Per pixel in conv3-5: 2/23
    (8.7%), 4/22 (18.2%), 4/22 (18.2%). conv3 issues MACs in 73,728 of its
    852,737 cycles (8.65%).
- **Resources** (pcam_infer rpt line 95 vs run 05):

  | Resource | Run 05 | Run 06 | Delta |
  |---|---|---|---|
  | DSP | 101 | 342 | +241 |
  | BRAM_18K | 408 | 484 | +76 (+18.6%) |
  | LUT | 92,215 | 226,214 | +133,999 (+145.3%) |
  | FF | 287,162 | 338,147 | +50,985 (+17.8%) |
  | URAM | 0 | 0 | 0 |

  - **DSP +241, all in the conv instances** (pcam_infer rpt lines 112-116):
    conv2 20 -> 81, conv3-5 20 -> 80 each, conv1 15 unchanged. conv2-5
    inner pipelines: 144 multipliers each (above; run 05: 36). The rest is
    unchanged (`mul_32s_32s_64_2_1` 4, `FC_IC` 1, `VITIS_LOOP_258` 1).
  - **BRAM_18K +76, all in Memory** (Memory 378 -> 454, line 91; Instance
    BRAM 30, `gmem_m_axi`, unchanged). Per array from the Memory sections
    (run 06 rpt lines 147-1541, Total line 1541; run 05 lines 147-532),
    run 05 -> run 06:
    - `c2w` 0 (36 LUTRAM banks) -> 4 (1 bank of 4,608 words, line 164): +4.
    - `c3w` 36 -> 0: 288 banks of 64 words, now LUTRAM (e.g. line 216): -36.
    - `c4w` 36 -> 0: 144 banks of 256 words, LUTRAM (e.g. line 504): -36.
    - `c5w` 36 -> 144: 144 banks of 512 words, 1 BRAM_18K each (e.g. line
      649): +108.
    - `p1p` 36 -> 144: 144 banks of 289 words (e.g. line 793): +108.
    - `p2p` 36 -> 0: 288 banks of 81 words, LUTRAM (e.g. line 937): -36.
    - `p3p` 36 -> 0: 144 banks of 100 words, LUTRAM (e.g. line 1225): -36.
    - `p4p` 0 -> 0: 36 -> 144 LUTRAM banks of 36 words (e.g. line 1369).
    - `c1w`, `x0p`, `a1`..`a5` and the parameter arrays: unchanged.
    - Sum +76. Banks 380 -> 1,389; words unchanged at 521,547 (Total
      lines). Memory FF 1,456 -> 8,944 and LUT 3,248 -> 17,432 (LUTRAM).
  - **LUT +133,999:** Instance +79,881 (69,210 -> 149,091, line 90),
    Multiplexer +39,934 (16,012 -> 55,946, line 92), Memory +14,184,
    Expression unchanged (3,745).
    - Conv `_s` instances (lines 112-116), conv2-5: 7,241 / 7,186 / 7,137 /
      7,054 -> 24,149 / 41,097 / 20,047 / 22,536, sum +79,211. conv3 is the
      largest (see the hoist above).
    - The other +670: parameter-load pipelines `VITIS_LOOP_259`..`262`
      -114 / +472 / +216 / +216, the four pool modules -120 net.
  - **FF +50,985:** Instance +43,497 (281,864 -> 325,361): conv `_s`
    4,105 / 4,084 / 4,056 / 4,272 -> 11,045 / 26,513 / 8,282 / 14,138 (sum
    +43,461); parameter loads +118, pools -82. Memory +7,488. Register
    unchanged (3,842).
  - Utilisation: LUT 17.4%, FF 13.0%, BRAM_18K 12.0%, DSP 3.8%, URAM 0.0% of
    the device; per-SLR BRAM 36%, DSP 11%, FF 38%, **LUT 52%** (line 99),
    the first per-SLR figure above half in this ladder.
  - **Plausibility (INFERENCE):**
    - DSP and multipliers scale with the lanes: 36 -> 144 multipliers per
      conv2-5 instance (4x), DSP 20 -> 80/81 (4x).
    - BRAM grew only 18.6% for 4x the lanes because most of the new banks
      are small enough to go to LUTRAM (c3w, c4w, p2p, p3p, p4p); only the
      512-word `c5w` and 289-word `p1p` banks are BRAM. That moved cost
      into LUT and FF (Memory LUT +14,184, FF +7,488).
    - LUT grew most (+145.3%): conv `_s` instances +79,211 and top-level
      multiplexers +39,934, the latter consistent with muxing 1,389 banks
      (run 05: 380). The conv3 window gather adds ~18k LUT and ~24k FF in
      the conv3 `_s` alone.
- **Timing:** top-level estimate unchanged at 2.808 ns (pcam_infer rpt line
  23), Fmax 356.13 MHz (HLS 200-789, log 1634). **Not timing-closed.**
  HLS 200-871 now lists three modules (run 05: five):
  - FC weight load `VITIS_LOOP_264_21_VITIS_LOOP_265_22` 2.808 ns (log
    612), unchanged.
  - conv1 `Pipeline_CONV_COL` 2.553 ns (log 785), unchanged.
  - conv2 `Pipeline_CONV_COL` 2.643 ns (log 915), new. Critical path (HLS
    200-1016, log 917-921): `x` load -> `add_ln68_5` -> 13-bit `mul_ln81`
    (1.550 ns), the same shape as conv1's (log 787-791); reading it as an
    index multiply is INFERENCE.
  - No longer flagged: conv4 `Pipeline_CONV_IC` (2.405 ns, its rpt line 23;
    run 05 2.514), `POOL_COL1` (2.327 ns,
    `run06_unroll_ic16_pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL1_csynth.rpt`
    line 23; run 05 2.606) and `POOL_COL2` (2.276 ns, `..._POOL_COL2_csynth.rpt`
    line 23; run 05 2.663). Why the pool estimates fell is not stated in
    the log; that it follows from the re-banked `p*p` arrays they write is
    INFERENCE.
  - conv3 and conv5 `Pipeline_CONV_IC`: 2.393 ns and 2.245 ns (rpt line 23),
    not flagged.
  - HLS 200-790 `All loop constraints were NOT satisfied` (log 1633), as in
    run 05.
- **Synthesis cost.** This matters for the 60-min watchdog cap on run 07.
  - v++ total **0h 18m 30s** (log 1671; run 05 0h 2m 12s, log 1461).
    vitis_hls total 1106.76 s, peak memory 2.093 GB (log 1669; run 05
    128.101 s, 995.035 MB, log 1459).
  - `csynth_design` 512.184 s (log 1635; run 05 92.456 s, log 1425), 5.5x.
  - **`export_design` 591.745 s (log 1667; run 05 33.376 s, log 1457),
    17.7x, the larger half of the run.** The log gives no breakdown inside
    it (Vivado IP packaging, log 1636-1666).
  - Inside csynth, phases over 20 s: Compiling Optimization and Transform
    27.446 s (log 352; run 05 17.35 s), Loop, function and other
    optimizations 42.343 s (log 386; run 05 5.313 s), Architecture
    Synthesis 27.216 s (log 496; run 05 8.152 s). Scheduling: conv2
    `Pipeline_CONV_COL` 49.201 s (log 925), conv3 `Pipeline_CONV_IC`
    31.787 s (log 1045), conv4 `Pipeline_CONV_IC` 90.679 s (log 1165),
    conv5 `Pipeline_CONV_IC` 64.222 s (log 1285), 235.889 s together.
    RTL generation of conv3 `Pipeline_CONV_IC` 52.358 s (log 1511).
  - HLS 200-1995 Performance (3): 234,888 (WARNING, log 144) vs 25,565 (run
    05) vs 1,628,713 (run 02, did not converge).
  - INFERENCE for planning: run 02's scheduler-time precedent (128 s /
    804 s per 144- / 288-MAC body) does not cover `export_design`, which
    took more wall time than all of csynth here and grew 17.7x for a 2.45x
    LUT increase. A run 07 time budget needs to count both.
- **Warnings (from `run06_unroll_ic16_synth.log`):** 0 critical warnings, 37
  warnings in total (run 05: 39).

  | ID | Run 05 | Run 06 | Kind |
  |---|---|---|---|
  | HLS 214-189 | 1 | 2 | pipeline directive on `CONV_IC` removed: conv2 (log 178, new) and conv1 (log 188) |
  | HLS 200-1016 | 5 | 3 | critical-path report (one per 200-871; log 614, 787, 917) |
  | HLS 200-871 | 5 | 3 | clock estimate over budget (see Timing; log 612, 785, 915) |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports (LOAD_PARAMS loops 269-273, log 650-724) |
  | HLS 200-960 | 1 | 1 | cannot flatten `FC_OC` (log 492) |
  | HLS 200-1995 (WARNING) | 0 | 1 | Performance (3) 234,888 instructions (log 144); 15 INFO lines (log 120-150) |
  | SYN 201-103 | 12 | 12 | name legalization (log 502-524) |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init (log 1594-1605) |

  - 200-871/200-1016 modules, run 05 -> run 06: dropped conv4
    `Pipeline_CONV_IC`, `POOL_COL1` and `POOL_COL2`; added conv2
    `Pipeline_CONV_COL`; kept the FC weight load and conv1
    `Pipeline_CONV_COL`.
  - XFORM 203-541 x26 (log 440-490) and HLS 200-2061 x26 (log 388-438),
    all `in function 'pcam_infer'`, as in run 05. RTGEN 206-100 generates
    the same five `urem_*_1` cores, 2 instances each (log 1443, 1470, 1498,
    1525, 1550), and no `urem_*_seq`.
  - XFORM 203-11 balanced 144 expressions in each of conv2-5 and 27 in
    conv1 (log 376-384); run 05 balanced 36 and 27.
  - HLS 200-486 (`Changing DSP latency ... to 3`, INFO) x338 (run 05 x97).
- **Status:** best result so far (20.58x vs 00, 21.64 MAC/cycle), still
  about 51x short of the ~1,100 MAC/cycle target. conv3 (55.61% of the
  tile) and specifically its 15-cycle per-pixel overhead (36.06% of the
  tile) is the largest single cost; the conv3-5 fixed per-pixel cost
  (overhead (a)) is 44.78% of the tile.

## Run 07 notes (`pcam_07_unroll_ic32`, 2026-11-29)

- **Sources:** `run07_unroll_ic32_synth.log` (v++ console capture, 1,905
  lines; ends at log 1905 `Exporting RTL as a Vivado IP`, no v++ total
  line), `run07_unroll_ic32_csim.log` (vitis-run console capture),
  `run07_unroll_ic32_watchdog.txt` (the watchdog's one-line kill record),
  `run07_unroll_ic32_pcam_infer_csynth.rpt`, `run07_unroll_ic32_csynth.rpt`,
  `run07_unroll_ic32_csynth_design_size.rpt`, and per conv the
  `run07_unroll_ic32_conv3x3_requant_<inst>_s_csynth.rpt` (outer nest) and
  the inner-pipeline rpt:
  `run07_unroll_ic32_conv3x3_requant_<inst>_Pipeline_CONV_COL_csynth.rpt`
  for conv1-3, and
  `run07_unroll_ic32_conv3x3_requant_<inst>_Pipeline_CONV_IC_csynth.rpt`
  for conv4-5. Also archived for the timing citation:
  `run07_unroll_ic32_pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL3_csynth.rpt`.
  Verbose schedules (copied from the component's `.autopilot/db/`), the
  four the notes cite:
  `run07_unroll_ic32_conv3x3_requant_32_64_24_24_s.verbose.sched.rpt`,
  `run07_unroll_ic32_conv3x3_requant_32_64_24_24_Pipeline_CONV_COL.verbose.sched.rpt`,
  `run07_unroll_ic32_conv3x3_requant_64_64_12_12_s.verbose.sched.rpt` and
  `run07_unroll_ic32_conv3x3_requant_64_128_6_6_s.verbose.sched.rpt`. Per
  the archive rule, the conv1/conv2 schedules and the conv4/conv5
  `Pipeline_CONV_IC.verbose.sched.rpt` (3,987,661 B and 4,029,847 B) are
  not archived; they stay in the gitignored
  `workspace/pcam_07_unroll_ic32/pcam_07_unroll_ic32/hls/.autopilot/db/`
  and are lost on cleanup. Log line numbers follow Python `splitlines()`,
  as in the run 02-06 notes (synth log 1,905 lines, csim log 205 lines;
  both contain `\r\r\n`, so `grep -n` gives smaller numbers). Report line
  numbers are plain line numbers. Baseline for comparisons: run 06
  (`run06_unroll_ic16_*` and the run 06 notes).
- **Change:** clone of `pcam_06_unroll_ic16` (same source, 1ee636a) with
  `hls_config.cfg` line 20 edited in place from `factor=16` to
  `factor=32`:
  `syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=32`.
  A `diff` against `pcam_06_unroll_ic16/hls_config.cfg` shows only line 20
  (`20c20`). Lines 16-19 are unchanged.
- **Directive applied:** HLS 200-1465
  `Applying ini 'syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=32'`
  citing `hls_config.cfg(20)`, synth log 104 (also csim log 104). The four
  other directives are at log 96, 98, 100, 102.
- **Bit-exact (C-level):** csim in release mode (csim log 118-119) printed
  `tiles : 1024`, `PASS: 1024/1024 tiles bit-exact against the golden model`
  and `CSim done with 0 errors` (csim log 169, 191, 193); csim 860.269 s
  (log 197), vitis-run total 0h 14m 26s (log 205). RTL was generated but
  not co-simulated. csim does not depend on the directives, so this PASS
  verifies the C model only and says nothing about the unrolled /
  auto-pipelined RTL (no cosim yet).
- **Run status: csynth converged; the .xo export did not complete.** This
  is not a "did not converge" run like run 02.
  - v++ started at 19:42:40 (log 8). `csynth_design` finished: `Finished
    Command csynth_design CPU user time: 961 seconds. CPU system time: 79
    seconds. Elapsed time: 1169.58 seconds; current allocated memory:
    3.747 GB` (log 1903), after HLS 200-790 / 200-789 (log 1901-1902) and
    Verilog/VHDL generation (log 1899-1900). All reports used below were
    written by then (`pcam_infer_csynth.rpt` header `Date: Sun Nov 29
    20:01:51 2026`).
  - `export_design -flow none -format xo` started (HLS 200-1510, log 1904;
    `IMPL 213-8 Exporting RTL as a Vivado IP`, log 1905, the last line). The
    log has no further output. The watchdog killed the process tree at
    the 60-min cap: `WATCHDOG: 60 min reached at 2026-11-29T20:42:39,
    killing PID 61008 tree` (`run07_unroll_ic32_watchdog.txt`). Synth exit
    code 1 is from the kill (operator-reported; the `EXIT:` line goes to
    the watchdog console, not to an archived file).
  - So `export_design` ran for about 40 min (log quiet from ~20:02 to
    20:42:39) and did not finish; run 06's whole `export_design` took
    591.745 s. No `.xo` exists anywhere under the component.
    `hls/impl/ip/` holds 156 files (HDL copies, created 20:27:46) and empty
    `constraints/` and `doc/` directories: a partial IP package. Phase 3
    cannot use this run until an export completes.
- **Cycles/tile:** `TILE_LOOP` iteration latency 762,930
  (`run07_unroll_ic32_pcam_infer_csynth.rpt` line 74; `Pipelined no`).
  Versus run 06 (1,533,362): -770,432 (-50.24%), 2.01x. Speedup vs 00
  41.35x; 43.49 MAC/cycle; 393.22 tiles/s at 300 MHz (not timing-closed).
- **conv3: `CONV_IC` unrolled completely, its pipeline directive dropped,
  `CONV_COL` auto-pipelined.** This is the mechanism ladder 07 was designed
  to trigger (the run 06 conv2 mechanism), so it is not logged as
  unrequested.
  - HLS 214-359 (log 168): `Unrolling loop 'CONV_IC' ... in function
    'conv3x3_requant<32, 64, 24, 24>': changing partial unrolling into
    complete unrolling since the unrolling factor (=32) is no less than
    the loop trip count (=32).`
  - HLS 214-186 (log 170): `... completely with a factor of 32`.
  - **WARNING HLS 214-189 (log 172):** `Pipeline directive for loop
    'CONV_IC' (...pcam_infer.cpp:71:17) in function
    'conv3x3_requant<32, 64, 24, 24>' has been removed because the loop is
    unrolled completely`.
  - conv2 and conv1 repeat the run 06 sequence: HLS 214-359 (log 178,
    factor 16; log 188, factor printed as 3), 214-186 (log 180, 190),
    WARNING 214-189 (log 182, 192).
  - HLS 214-376 `automatically set the pipeline for Loop< CONV_COL> at
    pcam_infer.cpp:67:13` appears once (log 222), as in runs 05/06, and
    does not name the instance. Three `..._Pipeline_CONV_COL` modules exist
    (HLS 200-42 log 760 conv1, 825 conv2, 955 conv3). Reading the single
    message as covering all three instances is INFERENCE.
  - conv3: SCHED 204-61 `Pipelining loop 'CONV_COL'` (log 1119), then HLS
    200-1470 `Pipelining result : Target II = NA, Final II = 1, Depth =
    14, loop 'CONV_COL'` (log 1120). No `Discarding stage scheduling
    solution` line for conv3 (conv1 has one, log 779).
  - **Result: conv3 852,737 -> 72,321 cycles** (-780,416, 11.79x;
    pcam_infer rpt line 59), 146.80 MAC/cycle.
  - Loop structure: `CONV_OC` (trip 64, iteration 1,130; `_s` rpt line 49)
    -> `CONV_ROW` (trip 24, iteration 41; line 50) -> `Pipeline_CONV_COL`
    instance (latency 38; `_s` rpt line 41), whose `CONV_COL` loop has
    trip 24, II 1, iteration latency 14, loop latency 36
    (`..._32_64_24_24_Pipeline_CONV_COL_csynth.rpt` line 44; verbose
    schedule line 70: `II = 1, depth = 14`).
  - 288 multipliers in `Pipeline_CONV_COL`: 161 DSP `mac_muladd_8ns_8s_*`
    (127 x `16s_17`, 33 x `17s_18`, 1 x `32s_32`; rpt DSP section lines
    793-953) plus 127 LUT `mul_8ns_8s_16_1_1` (rpt instance lines
    82-208). DSP 161 (rpt line 64). 288 = 32 x 9 MACs per II=1 iteration.
  - Inputs: the conv3 `CONV_COL` schedule issues 2,592 `p2p` loads in
    state 2 and completes them in state 3, in nine predicated groups of 288
    (predicates on `trunc_ln68` and `tmp_2332` = 0/1/2), so 288 fire per
    iteration. Same shape as run 06 conv2 (nine groups of 144). Reading
    the predicates as y mod 3 and x mod 3 is INFERENCE. The conv3 `_s`
    schedule has no `p2p` load (run 06: 2,592 per pixel), so the run 06
    window-gather hoist is gone from conv3.
  - Weights: no HLS 214-270 names `c3w` (run 06: complete on dims 2,3,4,
    run 06 log 276-280). `c3w` is now one bank of 18,432 words, 9 BRAM_18K
    (pcam_infer rpt line 171). The conv3 `_s` verbose schedule has 149 FSM
    states (line 74) and loads 2 `c3w` words per state in states 2-145
    (issue `[2/2]`; 288 weights per output channel), passed to the
    `Pipeline_CONV_COL` call (states 148-149, lines 2240, 2252). Same
    pattern as conv2's `c2w` in run 06, with twice the weights.
  - Row cost = 41 - 38 = 3. **OC cost = 1,130 - 24 x 41 = 146** (run 06
    conv2: 74). In the `_s` FSM (transitions `147 --> 148 2`, `149 -->
    147`; lines 225, 227), states 147-149 are the row loop and states
    2-146 precede it. Mapping 146 = states 2-146 plus the exiting pass
    through state 147 is a reading of the transitions, not a report
    figure. The 144 two-per-state weight-load states are the bulk of it:
    64 x 146 = 9,344 cycles/tile (1.22%).
  - 72,321 = 36,864 pixels + 1,536 rows x 17 + 64 x 146 + 1. That the 17
    per row is the 14-cycle `CONV_COL` fill (38 - 24) plus the 3 row states
    is INFERENCE.
- **conv4/conv5: partial unroll by 32, and the run 06 conv3 hoist moved
  here.** `CONV_IC` trip 2 / 2, II 1, iteration latency (Depth) 8 / 8,
  loop latency 8 / 8 (`..._Pipeline_CONV_IC_csynth.rpt` line 44; HLS
  200-1470 `Target II = 1, Final II = 1, Depth = 8`, log 1331, 1543),
  instance latency 10 / 10 (`_s` rpt line 41). HLS 214-188 `partially with
  a factor of 32` for conv5 and conv4 (log 156, 162). 288 multipliers each:
  `mac_muladd_8ns_8s_16s_17_4_1` x128 + `mac_muladd_8ns_8s_17s_18_4_1` x32
  (160 DSP, rpt line 64) plus `mul_8ns_8s_16_1_1` x128 (RTGEN log
  1825-1827 for conv5).
  - Per-pixel cost (report figures): conv4 `CONV_COL` iteration 22 -> 23,
    conv5 22 -> 22 (`_s` rpt line 51). `CONV_IC` loop latency 12 -> 8 and
    13 -> 8, but overhead (a) 10 -> **15** and 9 -> **14**; overhead (b)
    13 and 12. conv4 row cost 2 -> 3 (279 - 12 x 23); conv5 row cost 2
    (134 - 6 x 22). OC cost 4 in both.
  - **Why conv4 regressed +9,984:** per pixel -4 (`CONV_IC`) +5 (overhead
    (a)) = +1 over 9,216 pixels, plus +1 row cost over 768 rows: 9,216 +
    768 = 9,984. **conv5 is unchanged** (103,425) because its -5 and +5
    cancel exactly and its row cost stays 2.
  - **The FSM (from the archived `_s` schedules):**
    - conv4 `_s`: 19 FSM states (line 75; run 06: 13). Per-pixel loop
      states 7-19 (transitions `7 --> 8 5` and `19 --> 7`, lines 86 and
      98), 13 states; 13 + `CONV_IC` instance latency 10 = 23. State 6 is
      a new state between the row header (state 5) and the pixel loop
      (`5 --> 6 2`, `6 --> 7`, lines 84-85), matching the row cost 2 -> 3
      (INFERENCE from the transitions). This is exactly the run 06 conv3
      FSM shape (19 states, pixel loop 7-19, state 6).
    - conv5 `_s`: 17 FSM states (line 75; run 06: 12). Per-pixel loop
      states 6-17 (`6 --> 7 5`, `17 --> 6`, lines 85 and 96), 12 states;
      12 + 10 = 22. No extra row state (`5 --> 6 2`, line 84).
    - Window gather: conv4 issues 5,184 `p3p` loads per pixel, 576 in state
      7 (lines 1923 onward) and 1,152 in each of states 8-11, completed in
      states 8-12 (two-cycle `[2/2]`/`[1/2]` loads). 4,608 have `Predicate
      = true` and 576 are predicated. conv5 does the same with `p4p` in
      states 6-10 (issue) / 7-11 (complete), lines 1944-17547. 5,184 = 576
      banks x 9; 1,152 per state = 576 banks x 2 ports. Run 06 conv4/conv5
      `_s` had no window gather (run 06 notes).
    - Weights: state 3 issues 578 loads per output channel (576 `c4w` /
      `c5w` + bias + M0), completed in state 4; the shift (`c4s`/`c5s`)
      issues in state 2 (conv4 lines 115-1880, conv5 lines 113-1909). All
      outside the pixel loop.
    - The `Pipeline_CONV_IC` call (conv4 state 13, line 17531) passes 5,760
      `i8` arguments: 576 weights + 5,184 window values.
  - INFERENCE: with `p3p`/`p4p` now complete on dim 1 (64 channel banks x
    cyclic 3 x cyclic 3 = 576 banks) and trip 2, the tool hoisted the whole
    64-channel window out of the `CONV_IC` pipeline into the `_s` FSM, as
    it did for conv3 (32 channels, trip 2) in run 06. The pipeline then
    has no load stages, which is consistent with Depth 8 (conv3 in run 06
    also had Depth 8). The trade is 5 gather states per pixel for 4-5 fewer
    `CONV_IC` cycles. The log does not say why the tool chose complete
    partitioning instead of cyclic 32.
  - INFERENCE: the gather is also where conv4/conv5 LUT and FF went. conv4
    `_s` 80,142 LUT / 52,171 FF, of which `Pipeline_CONV_IC` is 45,520 /
    5,432 (`_s` rpt line 87; `_s` Total line 71), so 34,622 LUT and 46,739 FF sit in the
    `_s` module itself (run 06 conv4 `_s`: 20,047 / 8,282 in total). Inside
    the conv4/conv5 `Pipeline_CONV_IC` modules, the Instance row (their
    sub-instances) is 37,376 LUT each (`..._Pipeline_CONV_IC_csynth.rpt`
    line 59; module Total 45,520, line 64); RTGEN builds 2,304 `sparsemux_7_2_8_1_1` instances in the conv5
    one (log 1828).
- **Ladder 07 checklist, item by item:**
  - *HLS 200-1465 citing `hls_config.cfg(20)` with `factor=32`:* yes, log
    104 (above).
  - *conv3: HLS 214-359 / 214-189 / 214-376, and HLS 200-1470 Final II and
    Depth:* yes, log 168 / 172 / 222 / 1120 (Final II = 1, Depth 14).
  - *conv4/conv5: HLS 214-188 factor 32, trip 2, depths:* yes, log 162 /
    156; trip 2, Depth 8 both (log 1331, 1543).
  - *HLS 200-1995 instruction count:* **855,507 at Performance (3), printed
    as a WARNING** (log 144; design-size rpt line 27, marked `*`). Run 06
    234,888 (3.64x more); run 02 1,628,713 (run 07 is 52.5% of it). Below
    the ladder 07 kill criterion (~1M). Performance (4) fell back to
    72,683 (log 146) and HW Transforms (2) ended at 72,948 (log 150; rpt
    line 32; run 06 36,285). Per-function end-of-Performance values (rpt
    lines 46-58): conv1 925, conv2 4,552, conv3 9,016, **conv4 16,511,
    conv5 16,738** (run 06: 925 / 4,552 / 8,303 / 4,589 / 4,816).
  - *HLS 214-270/214-248 partitions* (214-270 log 268-320; applied 214-248
    log 322-344). Changes vs run 06:
    - `c4w`, `c5w`: **complete** on dims 2, 3 and 4 (log 280-290,
      `directive:2:9`; 214-248 log 334, 332). Run 06: cyclic 16 on dim 2.
      Dim 2 is 64.
    - `c3w`: **no partition** (run 06: complete on dims 2,3,4). Same as
      `c2w` in run 06 and `c1w` since run 05.
    - `p3p`, `p4p`: **complete** on dim 1 plus cyclic 3 on dims 2,3 (log
      304-314, `directive:2:9`; 214-248 log 326, 324). Run 06: cyclic 16 on
      dim 1.
    - `p2p`: complete dim 1 plus cyclic 3 on dims 2,3, unchanged in shape,
      but the 214-270 messages now cite `pcam_infer.cpp:229:0` (log
      298-302), not `directive:2:9` as in run 06. INFERENCE: the partition
      now comes from the auto-pipelined conv3 `CONV_COL`, as `p1p`'s did
      from conv2's in run 06.
    - `p1p`, `x0p`, `a1`..`a5`: unchanged from run 06.
  - *No HLS 200-885 on conv loops:* yes. HLS 200-885 x10, all LOAD_PARAMS
    `VITIS_LOOP_269_24`..`273_28` (log 646-720; II = 3, log 650, 668, 686,
    704, 722), as in run 06.
  - *Resources; the HLS 200-871 list:* see Resources and Timing.
  - *Kill criteria:* Performance (3) 855,507 < ~1M; slowest conv module
    scheduling 216.658 s (< 900 s); manual decision at ~40-45 min: not
    exercised, because `csynth_design` had already completed at 1,169.58 s
    (~19.5 min), so at 40-45 min only `export_design` was running; no
    manual check was made. The 60-min watchdog then killed the export,
    after csynth had finished.
  - *Fallback (did not converge):* not applicable; csynth converged.
- **Per-layer conv results.** Inner loop from
  `..._Pipeline_CONV_IC_csynth.rpt` / `..._Pipeline_CONV_COL_csynth.rpt`
  line 44; loop nest from `..._s_csynth.rpt` lines 49-51; module latency
  from `run07_unroll_ic32_pcam_infer_csynth.rpt` lines 55-63. Overhead (a),
  (b), row cost and OC cost as defined in the run 04 notes.

  | Conv | Inner pipeline trip / latency / II (iter. latency) | `CONV_COL` trip x iter. (run 06 iter.) | Overhead (a) run 06 -> 07 | Overhead (b) | `CONV_ROW` iter. (row cost) | `CONV_OC` trip x iter. (OC cost) | Module latency | MAC/cycle (run 06) | Delta vs run 06 | Run 06 / Run 07 |
  |---|---|---|---|---|---|---|---|---|---|---|
  | conv1 (3→16 @96×96) | `CONV_COL` 96 / 108 / 1 (14); `CONV_IC` fully unrolled | pipelined, see inner (pipelined) | n/a | n/a | 113 (3) | 16 x 10,864 (16) | 173,825 | 22.90 (22.90) | 0 | 1.00x |
  | conv2 (16→32 @48×48) | `CONV_COL` 48 / 61 / 1 (15); `CONV_IC` fully unrolled | pipelined, see inner (pipelined) | n/a | n/a | 66 (3) | 32 x 3,242 (74) | 103,745 | 102.34 (102.34) | 0 | 1.00x |
  | conv3 (32→64 @24×24) | `CONV_COL` 24 / 36 / 1 (14); `CONV_IC` fully unrolled | pipelined, see inner (23) | 15 -> n/a | n/a | 41 (3) | 64 x 1,130 (146) | 72,321 | 146.80 (12.45) | -780,416 (-91.52%) | 11.79x |
  | conv4 (64→64 @12×12) | `CONV_IC` 2 / 8 / 1 (8) | 12 x 23 (22) | 10 -> **15** | 13 | 279 (3) | 64 x 3,352 (4) | 214,529 | 24.74 (25.95) | **+9,984 (+4.88%)** | 0.95x |
  | conv5 (64→128 @6×6) | `CONV_IC` 2 / 8 / 1 (8) | 6 x 22 (22) | 9 -> **14** | 12 | 134 (2) | 128 x 808 (4) | 103,425 | 25.66 (25.66) | 0 | 1.00x |

  - Module latency = `CONV_OC` trip x iteration + 1 in every conv.
  - conv1 and conv2 are unchanged from run 06 (same latencies; DSP 15 /
    81, LUT 6,082 / 24,149, FF 2,761 / 11,045; pcam_infer rpt lines 114,
    112).
  - **Reconciliation with run 06:** conv3: 852,737 - 72,321 = 780,416.
    conv4: +9,984 (above). conv5: 0. The conv deltas sum to -770,432,
    exactly the `TILE_LOOP` delta. Load (27,725), pools (36,875 / 18,442 /
    9,225 / 2,312), GAP and FC are unchanged (pcam_infer rpt lines 41-66);
    non-conv cycles in the tile are 95,085, as in runs 05 and 06.
- **Projection vs actual.** The ladder 07 PROJECTION was conv3 ~68-70k,
  conv4 ~186-195k, conv5 ~94-99k, ~0.72-0.74M cycles/tile, with conv1,
  conv2 and non-conv held. Actual 762,930: 25,344 above the high end.
  - Reconstruction (INFERENCE; the ladder does not state its formula): with
    run 06's per-pixel overheads held (conv4 (a) 10, conv5 (a) 9, row cost
    2, OC cost 4), `CONV_IC` loop latency = Depth D for trip 2, D = 10-11
    (conv4) and 11-12 (conv5), and conv3 = 64 x (24 x (24 + D + 3) + 74) + 1
    with D = 14-16 (conv2's run 06 row and OC costs): conv3 67,713-70,785,
    conv4 186,113-195,329, conv5 94,209-98,817, total 720,690-737,586.
    This reproduces the ladder ranges.
  - conv3 72,321: 1,536 above the high end. Depth 14 is at the low end; the
    OC cost is 146, not 74 (+72 x 64 = +4,608 against the reconstruction at
    D = 14, 67,713). conv3 has twice conv2's weights per output channel and
    loads them 2 per state.
  - **conv4 214,529: 19,200 above the high end, the main miss.** Depth 8 is
    better than the assumed 10-11, but overhead (a) is 15, not 10, and the
    row cost 3, not 2: the run 06 conv3 hoist repeated itself here, which
    the projection did not model.
  - conv5 103,425: 4,608 above the high end (Depth 8, but overhead (a) 14,
    not 9).
  - Against the 737,586 high end: conv3 +1,536, conv4 +19,200, conv5
    +4,608, total +25,344.
- **Where the cycles go now:**
  - Conv layers total 667,845 cycles (87.54% of the tile). The other
    95,085 cycles (12.46%; load, pools, GAP, FC) are the same as in run 06.
  - **conv4 is now the largest stage: 214,529 cycles, 28.12% of the
    tile** (conv1 22.78%, conv2 13.60%, conv5 13.56%, conv3 9.48%).
  - Over the 13,824 conv4-5 output pixels (the only non-pipelined
    `CONV_COL` loops left):
    - `CONV_IC` loop latency x pixels = 73,728 + 36,864 = 110,592
      (14.50%).
    - Overhead (a) x pixels = 138,240 + 64,512 = 202,752 (26.58%).
    - Row cost 2,304 + 1,536, OC cost 256 + 512, plus 2 module entries.
    - These sum to 317,954, the conv4-5 total.
  - conv1, conv2 and conv3 issue one pixel per cycle for 147,456, 73,728
    and 36,864 cycles; their fill, row and OC overhead is 26,369, 30,017
    and 35,457.
  - MAC-issuing cycles: conv4-5 pixels x IC trip = 27,648 (288 MACs each)
    plus conv3 36,864 (288 MACs) plus conv2 73,728 (144) plus conv1
    147,456 (27) = 285,696, **37.45% of the tile** (run 06: 22.84%). Per
    pixel in conv4/conv5: 2/23 (8.7%), 2/22 (9.1%).
- **Resources** (pcam_infer rpt line 95 vs run 06):

  | Resource | Run 06 | Run 07 | Delta |
  |---|---|---|---|
  | DSP | 342 | 583 | +241 |
  | BRAM_18K | 484 | 349 | **-135 (-27.9%)** |
  | LUT | 226,214 | 422,231 | +196,017 (+86.7%) |
  | FF | 338,147 | 419,120 | +80,973 (+23.9%) |
  | URAM | 0 | 0 | 0 |

  - **DSP +241, all in the conv instances** (pcam_infer rpt lines 112-116):
    conv3 80 -> 161, conv4 80 -> 160, conv5 80 -> 160; conv1 15 and conv2
    81 unchanged. conv3-5 inner pipelines: 288 multipliers each (above;
    run 06: 144).
  - **BRAM_18K -135, all in Memory** (Memory 454 -> 319, line 91; Instance
    BRAM 30, `gmem_m_axi`, unchanged). Per array from the Memory sections
    (run 07 rpt lines 149-2982, Total line 2982; run 06 lines 147-1541),
    run 06 -> run 07. **Explained by the HLS 214-270/214-248 changes
    above:**
    - `c5w` 144 -> 0: 144 banks of 512 words (1 BRAM_18K each) -> 576 banks
      of 128 words, LUTRAM (e.g. line 757): -144. Cyclic 16 -> complete on
      dim 2.
    - `c3w` 0 -> 9: 288 LUTRAM banks of 64 words -> 1 bank of 18,432 words
      (line 171): +9. Partition dropped.
    - `c4w` 0 -> 0: run 06 144 LUTRAM banks x 256 words (run 06 line 504)
      -> run 07 576 LUTRAM banks x 64 words (e.g. line 181).
    - `p3p` 0 -> 0: run 06 144 LUTRAM banks x 100 words (run 06 line 1225)
      -> run 07 576 LUTRAM banks x 25 words (e.g. line 1802).
    - `p4p` 0 -> 0: run 06 144 LUTRAM banks x 36 words (run 06 line 1369)
      -> run 07 576 LUTRAM banks x 9 words (e.g. line 2378).
    - `p1p` (144 BRAM banks of 289 words, e.g. line 1370), `p2p`, `c1w`,
      `c2w`, `x0p`, `a1`..`a5` and the parameter arrays: unchanged.
    - Sum -135. Banks 1,389 -> 2,830; words unchanged at 521,547 (Total
      lines). Memory FF 8,944 -> 21,616 and LUT 17,432 -> 31,688 (LUTRAM).
  - **LUT +196,017:** Instance +120,659 (149,091 -> 269,750, line 90),
    **Multiplexer +61,102 (55,946 -> 117,048, line 92)**, Memory +14,256,
    Expression unchanged (3,745).
    - Conv `_s` instances (lines 112-116), conv3/4/5: 41,097 / 20,047 /
      22,536 -> 43,322 / 80,142 / 80,057, sum +119,841. conv4 and conv5
      are the two largest modules in the design (see the gather above).
    - The other +818: parameter-load pipelines `VITIS_LOOP_260`..`262`
      -588 / +832 / +832, `POOL_COL2` -120, `POOL_COL3` -138.
  - **FF +80,973:** Instance +68,301 (325,361 -> 393,662): conv `_s`
    26,513 / 8,282 / 14,138 -> 12,846 / 52,171 / 52,376 (sum +68,460;
    conv3 -13,667 as its gather left); parameter loads +266, pools -425.
    Memory +12,672. Register unchanged (3,842).
  - Utilisation: LUT 32.4%, FF 16.1%, BRAM_18K 8.7%, DSP 6.5%, URAM 0.0% of
    the device.
  - **FLAG: per-SLR LUT is 97%.** The report's `Utilization SLR (%)` row
    (pcam_infer rpt line 99) gives BRAM 25%, DSP 19%, FF 48%, **LUT 97%**:
    422,231 of the 434,560 LUT in one SLR (97.16%). Run 06: 52%. These are
    HLS estimates, not post-place figures, and the U280 has three SLRs
    (1,303,680 LUT on the device), but (INFERENCE) a kernel this size would
    have to span SLRs, and any further LUT growth exceeds one SLR. Multiplexer LUT
    alone is 117,048 (27.7% of the total LUT).
  - **Plausibility (INFERENCE):**
    - DSP and multipliers scale with the lanes: 144 -> 288 multipliers per
      conv3-5 instance (2x), DSP 80 -> 160/161 (2x).
    - BRAM fell although lanes doubled because the channel-dim partitions
      went from cyclic 16 to complete, which makes the `c5w` banks small
      enough (128 words) to land in LUTRAM; only `c3w` went the other way.
      That moved cost into LUT and FF (Memory LUT +14,256, FF +12,672).
    - LUT grew most (+86.7%): the conv4/conv5 `_s` modules (+117,616
      together, window-gather registers and the `sparsemux` selection in
      their `CONV_IC` pipelines) and top-level multiplexers (+61,102),
      the latter consistent with muxing 2,830 banks (run 06: 1,389).
- **Timing:** top-level estimate unchanged at 2.808 ns (pcam_infer rpt line
  23), Fmax 356.13 MHz (HLS 200-789, log 1902). **Not timing-closed.**
  HLS 200-871 now lists five modules (run 06: three):
  - FC weight load `VITIS_LOOP_264_21_VITIS_LOOP_265_22` 2.808 ns (log
    608), unchanged.
  - conv1 `Pipeline_CONV_COL` 2.553 ns (log 781), unchanged.
  - conv2 `Pipeline_CONV_COL` 2.643 ns (log 911), unchanged.
  - conv3 `Pipeline_CONV_COL` 2.466 ns (log 1121), new. Critical path (HLS
    200-1016, log 1123-1129): `phi_urem` load -> `add_ln67` -> `icmp_ln67_2`
    -> `select_ln67` -> `phi_urem` store, i.e. the incremental mod-3 column
    counter from source line 67 (reading it as mod-3 is INFERENCE, as in
    the run 04 notes).
  - `POOL_COL3` 2.608 ns (log 1358), newly flagged (run 06 2.287 ns from the run 06
    workspace rpt line 23, not archived; run 05 2.287 ns, `run05_unroll_ic4_pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL3_csynth.rpt`
    line 23; run 07
    `run07_unroll_ic32_pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL3_csynth.rpt`
    line 23). Critical path (log 1360-1367): flattened loop counter
    `indvar_flatten328` -> `icmp_ln103` -> `select_ln101` -> `add_ln103_1`
    -> `select_ln103_2` -> `y` store. That the change follows from `p4p`,
    which `POOL_COL3` writes, going from 144 to 576 banks is INFERENCE.
  - conv4 and conv5 `Pipeline_CONV_IC`: 2.393 ns each (rpt line 23), not
    flagged.
  - HLS 200-790 `All loop constraints were NOT satisfied` (log 1901), as in
    run 06.
- **Synthesis cost.**
  - `csynth_design` **1169.58 s** (log 1903; run 06 512.184 s), 2.28x,
    highest `current allocated memory` in the log 3.910 GB (log 1898; run 06
    vitis_hls peak 2.093 GB). `export_design` did not finish in ~40 min (run 06
    591.745 s). There is no vitis_hls or v++ total line.
  - Inside csynth, phases over 20 s: Compiling Optimization and Transform
    47.427 s (log 348; run 06 27.446 s), Standard Transforms 21.374 s
    (log 354), Checking Synthesizability 22.123 s (log 358), Loop, function
    and other optimizations 127.919 s (log 382; run 06 42.343 s),
    Architecture Synthesis 64.026 s (log 492; run 06 27.216 s).
  - Scheduling: conv2 `Pipeline_CONV_COL` 40.913 s (log 921), **conv3
    `Pipeline_CONV_COL` 216.658 s** (log 1133), conv4 `Pipeline_CONV_IC`
    116.754 s (log 1333), conv5 `Pipeline_CONV_IC` 121.131 s (log 1545),
    495.456 s together (run 06's four: 235.889 s). conv4/conv5 `_s`
    15.007 s / 16.829 s (log 1345, 1557).
  - RTL generation: conv4 `Pipeline_CONV_IC` 81.736 s (log 1802), conv5
    `Pipeline_CONV_IC` 64.529 s (log 1830).
  - HLS 200-1995 Performance (3): 855,507 (WARNING, log 144) vs 234,888 (run
    06) vs 1,628,713 (run 02, did not converge).
  - Against the ladder 07 PROJECTION (~26-55 min, `export_design` the main
    uncertainty): csynth alone took 19.5 min; `export_design` was the part
    that did not fit in the 60-min cap.
- **Warnings (from `run07_unroll_ic32_synth.log`):** 0 critical warnings, 42
  warnings in total (run 06: 37). All are from csynth; the killed export
  printed none.

  | ID | Run 06 | Run 07 | Kind |
  |---|---|---|---|
  | HLS 214-189 | 2 | 3 | pipeline directive on `CONV_IC` removed: conv3 (log 172, new), conv2 (log 182), conv1 (log 192) |
  | HLS 200-1016 | 3 | 5 | critical-path report (one per 200-871; log 610, 783, 913, 1123, 1360) |
  | HLS 200-871 | 3 | 5 | clock estimate over budget (see Timing; log 608, 781, 911, 1121, 1358) |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports (LOAD_PARAMS loops 269-273, log 646-720) |
  | HLS 200-960 | 1 | 1 | cannot flatten `FC_OC` (log 488) |
  | HLS 200-1995 (WARNING) | 1 | 1 | Performance (3) 855,507 instructions (log 144); 15 INFO lines (log 120-150) |
  | SYN 201-103 | 12 | 12 | name legalization (log 498-520) |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init (log 1862-1873) |

  - 200-871/200-1016 modules, run 06 -> run 07: added conv3
    `Pipeline_CONV_COL` and `POOL_COL3`; kept the FC weight load and conv1/
    conv2 `Pipeline_CONV_COL`.
  - XFORM 203-541 x26 and HLS 200-2061 x26, all `in function
    'pcam_infer'`, as in run 06.
  - XFORM 203-11 balanced 288 expressions in each of conv3-5, 144 in conv2
    and 27 in conv1 (log 372-380); run 06 balanced 144 and 27.
  - HLS 200-486 (`Changing DSP latency ... to 3`, INFO) x579 (run 06 x338).
  - Messages present in run 06 but absent here (`Common 17-206` x2,
    `HLS 200-112`, `HLS 200-802`, `v++ 60-791`) belong to the export and
    v++ wrap-up that the kill cut off.
- **Status:** best cycle count so far (41.35x vs 00, 43.49 MAC/cycle), still
  about 25x short of the ~1,100 MAC/cycle target, and **not usable for
  Phase 3 as-is**: no .xo was exported, and the LUT estimate is 97% of one
  SLR. conv4 (28.12% of the tile) is the largest stage; the conv4/conv5
  window-gather overhead (a) is 26.58% of the tile.

## Run 08 notes (export of run 06, `pcam_06_unroll_ic16`, 2026-11-29) — export-only, not a new design point

- **Superseded as the shipping candidate (user decision D2, 2026-11-29,
  operator-reported).** The shipping candidate is now run 09's `.xo`
  (see "Hardware handoff" below). Run 06's `.xo` is kept as the fallback.
  Its archive and the facts below are unchanged.
- **Purpose:** an insurance `.xo` for Phase 3. Run 06 is the best design
  that exported: 1,533,362 cycles/tile, 20.58x vs 00, LUT 226,214 (17.4% of
  the device). Run 07 is faster but has no `.xo` (export killed by the
  watchdog) and its LUT estimate is 97% of one SLR (run 07 notes).
- **No re-export was run.** Run 06's own synthesis already produced the
  `.xo`:
  - The archived `run06_unroll_ic16_synth.log` ends with
    `INFO: [HLS 200-802] Generated output file pcam_06_unroll_ic16/pcam_infer.xo`
    and `Finished Command export_design ... Elapsed time: 591.745 seconds`
    (log 1667), v++ total 0h 18m 30s (log 1671), 2026-11-29 19:08:19.
  - The source (`phase2_hls/src/pcam_infer.cpp`) and the run 06
    `hls_config.cfg` are unchanged since commit acce6b6 (`git diff` empty).
  - `cpu_sources/pcam_infer.cpp` inside the `.xo` has SHA-256
    `5A9DFFE7CB43E0F3D96F9D7212A9E8E16FB018C1BBED6940123952EBB7B09DD2`,
    identical to the committed source.
  - Provenance of the untracked include `artifacts/weights/params.h`
    (`pcam_infer.hpp:15`; not embedded in the `.xo`): SHA-256
    `3E18302E7535598896D186E8D784C5B640955C956E0D5FA94F4BE7C4D2025181`,
    734 B, mtime 2026-10-28T18:42:48 (before run 06).
  - A re-export would reproduce the same design (same source, config and
    tool version), though not a byte-identical file, since `.xo` archives
    embed timestamps and paths. So it was not repeated.
    Every number in row 08 is therefore "= run 06"; nothing was newly
    measured.
- **Archived** at `phase3_cloud/xo/pcam_06_unroll_ic16/pcam_infer.xo`,
  9,305,981 bytes, SHA-256
  `527E55A6114D49FD9E0AE94BDC2C02F915C9360DCCBEC21CCA277578AF2210BC`.
  Source copy:
  `phase2_hls/workspace/pcam_06_unroll_ic16/pcam_06_unroll_ic16/pcam_infer.xo`.
  **Not committed:** `*.xo` is gitignored (`.gitignore` line 9) and
  CLAUDE.md §1 forbids committing `.xo`.
- **Kernel interface (from `kernel.xml` in the `.xo`):**
  - Kernel `pcam_infer`, vlnv `xilinx.com:hls:pcam_infer:1.0`.
  - One `M_AXI_GMEM` master, 512-bit data width, carrying all four pointer
    arguments: `w_blob` (offset 0x10), `p_blob` (0x1C), `tiles` (0x28),
    `scores` (0x34).
  - `S_AXI_CONTROL` (range 0x48) with `n_tiles` at 0x40 (`unsigned int`).
  - **Note for the v++ link:** all four pointers share one m_axi bundle
    (`gmem`), so they map to the same HBM bank(s) unless the source is
    changed to split the bundle. This matters for HBM bank mapping in the
    `--connectivity.sp` settings.
- **Caveat: not timing-closed.** Run 06 has HLS 200-871 (2.808 ns estimate
  + 0.90 ns uncertainty vs the 3.33 ns target). Its 195.65 tiles/s assumes
  an undemonstrated 300 MHz clock. The actual post-link Fmax is unknown
  until a v++ link on the OCT build machine. **No v++ link has been run.**
- **Hardware caveat: zero borders.** Verified by the reviewer on the run 06
  RTL inside the archived `.xo`:
  - (a) All five `zero_border<...>` instances (`pcam_infer.cpp:129`) appear
    in `hls/syn/report/csynth_design_size.rpt` (lines 41-45 of the run 06
    workspace copy) with 148 instructions at Compile only and nothing in
    later phases. `ZERO_BORDERS` is deleted by the front end, as run 01
    recorded. No RTL file mentions `zero_border` or `ZB_*`.
  - (b) In `hdl/verilog/pcam_infer.v`, every `we0` of the `x0p` and
    `p1p`..`p4p` banks is driven only by `POOL_COL` / `POOL_COL1` /
    `POOL_COL2` / `POOL_COL3`, by `LOAD_TILE_VITIS_LOOP_303_30_..._304_31`,
    or by `1'b0`. All of these write interiors only
    (`pcam_infer.cpp:112`, `305`).
  - (c) The RAM modules
    `pcam_infer_p_ZZ10pcam_inferE3{p1p,p2p,p3p,p4p,x0p}_0_0_0_RAM_AUTO_1R1W.v`
    load via `$readmemh` from all-zero `.dat` files (289 / 81 / 100 / 36 /
    1,089 entries) packaged in the `.xo`.
  - **Conclusion:** the run 06 hardware gets its zero borders only from
    configuration-time memory contents. Repeated invocations are fine,
    because no logic writes a border cell.
  - RTL cosim also loads the `.dat` files, so it cannot detect an init
    problem; only hardware can. The Phase 3 test (run 01 notes, hardware
    contract): several kernel invocations after a fresh xclbin load, with
    scores bit-exact against the golden model.
  - The source comments at `pcam_infer.cpp:19-21` and `:278-281` ("zeroed
    once per invocation by ZERO_BORDERS") describe the C model, not the
    RTL.
- **Exchange rate:** n/a (export-only; no new design point, standing
  rule 3).
- ~~**OPEN (user decision, not resolved here): how the `.xo` reaches the OCT
  build VM.** CLAUDE.md names `artifacts/` as the only GPU-box -> OCT
  handoff, and `artifacts/` is off-limits to the DSE. The transfer path for
  `phase3_cloud/xo/` is for the user to decide.~~ *Decided 2026-11-29 (D2):*
  only the `.xo` is copied to the OCT build machine; the repo is not
  synced. This departs from CLAUDE.md §1 ("`artifacts/` is the only
  directory that crosses from the GPU box to the OCT build VM"): it makes
  `phase3_cloud/xo/<component>/pcam_infer.xo` a handoff. CLAUDE.md is not
  edited (the user's call). The transfer itself, and how the host program,
  weights and golden scores reach the OCT side, are still open (see
  "Hardware handoff").

## Run 09 notes (`pcam_09_icperlayer`, 2026-11-29)

- **Not timing-closed** (HLS 200-871 present; standing rule 2). **No .xo**
  (export skipped by policy; standing rule 1).
- **Sources:** `run09_icperlayer_synth.log` (v++ console capture, 1,723
  lines, ends at log 1723 `Exporting RTL as a Vivado IP`, no v++ total
  line), `run09_icperlayer_csim.log` (vitis-run console capture, 203 lines),
  `run09_icperlayer_watchdog.txt` (the watchdog's one-line kill record),
  `run09_icperlayer_pcam_infer_csynth.rpt`, `run09_icperlayer_csynth.rpt`,
  `run09_icperlayer_csynth_design_size.rpt`, and per conv the
  `run09_icperlayer_conv3x3_requant_<inst>_s_csynth.rpt` (outer nest) and
  the inner-pipeline rpt:
  `run09_icperlayer_conv3x3_requant_<inst>_Pipeline_CONV_COL_csynth.rpt`
  for conv1-3 and
  `run09_icperlayer_conv3x3_requant_<inst>_Pipeline_CONV_IC_csynth.rpt` for
  conv4-5. Module and report names now carry the `IC_UNROLL` template
  argument (e.g. `conv3x3_requant_64_64_12_12_16_s`). **No verbose schedule
  is archived:** these notes cite none. Every module equals an existing
  measurement in the csynth reports, so the schedules archived for runs 06
  and 07 cover the FSM structure. The run 09 schedules stay in the
  gitignored `workspace/pcam_09_icperlayer/pcam_09_icperlayer/hls/.autopilot/db/`.
  Log line numbers follow Python `splitlines()`, as in the run 02-07 notes
  (`wc -l` gives 1,459 / 131). Report line numbers are plain line numbers.
  Baselines: run 07 (predecessor design point) and run 06 (the exported
  design).
- **Change (source commit 8557d67).** This is the run the user specified
  as one run (mechanism move + per-layer values). The user's run 09 brief
  (2026-11-29, in session, operator-reported) said: "make the CONV_IC
  unroll factor a template parameter ... and choose it per layer at the
  call site".
  - Source: `conv3x3_requant` gains a fifth template parameter `IC_UNROLL`
    (`pcam_infer.cpp:63`), with `#pragma HLS UNROLL factor=IC_UNROLL` as
    the first statement of `CONV_IC` (`:81`) and a `static_assert` that the
    factor is >= `CIN` or divides it (`:70`). Call-site factors (`:318`,
    `:321`, `:324`, `:327`, `:330`): conv1 32, conv2 32, conv3 32, conv4 16,
    conv5 16. Arithmetic, rounding and clamps unchanged.
  - Config: `pcam_09_icperlayer` is a clone of `pcam_07_unroll_ic32`. A
    `diff` against `pcam_07_unroll_ic32/hls_config.cfg` shows only the
    deleted line 20
    (`syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=32`).
    Lines 16-19 are unchanged.
  - Source line numbers moved by about +9/+10 against 1ee636a (`CONV_COL`
    67 -> 76, `CONV_IC` 71 -> 80, `zero_border` 129 -> 139, `LOAD_TILE`
    loops 303/304 -> 313/314).
- **Architect's self-check (the reasoning behind the prediction):** each
  conv instance sees a `CIN` / factor pair that has already been measured:
  conv1-3 at factor 32 as in run 07, conv4/conv5 at factor 16 as in run 06.
  So every layer was predicted to equal an existing measurement, and the
  tile to equal 173,825 + 103,745 + 72,321 + 204,545 + 103,425 + 95,085
  (non-conv) = 752,946. **The result matches exactly, for every layer**
  (see below).
  - **Provenance of the prediction (and of all run 09 predictions):** the
    architect's plan produced it before synthesis started (v++ session
    created 22:30:07, log 8). It was recorded only in the session's
    planning hand-off and **was not committed to the repo before the
    run**, so the "hit" cannot be verified from the repo alone. From run
    10 on, predictions are committed first (Flow section).
- **Directives applied:** HLS 200-1465 lists four directives, synth log 96,
  98, 100, 102 (csim log the same lines): `loop_flatten` `CONV_COL` off
  (cfg 19), `pipeline` `CONV_IC` II=1 (cfg 18), `unroll` `CONV_KH` (cfg
  16), `unroll` `CONV_KW` (cfg 17). **No `CONV_IC` factor directive is
  listed** (runs 05-07 had one, citing cfg line 20). The source `UNROLL`
  takes effect through the unroll results below. No duplicate- or
  conflicting-pragma warning appears anywhere in the log.
- **Bit-exact (C-level):** csim in release mode (csim log 116-117) printed
  `tiles : 1024`, `PASS: 1024/1024 tiles bit-exact against the golden model`
  and `CSim done with 0 errors` (csim log 167, 189, 191); csim 1594.01 s
  (log 195), vitis-run total 0h 26m 54s (log 203; run 07: 860.269 s, 0h 14m
  26s). RTL was generated but not co-simulated. Unlike runs 05-07, this csim
  compiles the changed source, so the PASS also covers the new template
  argument and the `static_assert`. It still says nothing about the RTL (no
  cosim yet).
- **Run status: csynth converged; export skipped by policy.**
  - v++ session created at 22:30:07 (log 8). `Finished Command csynth_design CPU
    user time: 853 seconds. CPU system time: 47 seconds. Elapsed time:
    1905.5 seconds; current allocated memory: 1.725 GB` (log 1721), after
    HLS 200-790 / 200-789 (log 1719-1720). `pcam_infer_csynth.rpt` header:
    `Date: Sun Nov 29 23:01:45 2026`.
  - `export_design -flow none -format xo` started (HLS 200-1510, log 1722;
    `IMPL 213-8 Exporting RTL as a Vivado IP`, log 1723, the last line).
    The watchdog then killed the tree: `WATCHDOG: csynth_design finished at
    2026-11-29T23:02:27 (32.1 min); export skipped by policy, killing PID
    19944 tree` (`run09_icperlayer_watchdog.txt`). So the kill came after
    `export_design` had started (log 1722-1723) but before any .xo was
    written; none exists under the component. This is the first run to
    use the standing rule 1 mechanism. The v++ exit code is not in an
    archived file.
- **Cycles/tile:** `TILE_LOOP` iteration latency 752,946
  (`run09_icperlayer_pcam_infer_csynth.rpt` line 74; `Pipelined no`).
  - Vs run 07 (762,930): -9,984 (-1.31%), 1.013x.
  - Vs run 06 (1,533,362): -780,416 (-50.90%), 2.04x.
  - Speedup vs 00 41.90x; 44.06 MAC/cycle; 398.43 tiles/s at 300 MHz (not
    timing-closed).
- **Unroll messages (log):**
  - conv3 `<32, 64, 24, 24, 32>`: HLS 214-359 (log 166; factor 32 >= trip
    32), 214-186 (log 168), **WARNING 214-189** (log 170).
  - conv2 `<16, 32, 48, 48, 32>`: HLS 214-359 (log 176; message prints
    factor 16 = trip 16), 214-186 (log 178), WARNING 214-189 (log 180).
  - conv1 `<3, 16, 96, 96, 32>`: HLS 214-359 (log 186), 214-186 (log 188),
    WARNING 214-189 (log 190). The 214-359 text prints `unrolling factor
    (=3)` although the call site passes 32. Run 07 (cfg factor 32) printed
    the same. INFERENCE: the message reports the factor clamped to the
    trip count.
  - conv4 `<64, 64, 12, 12, 16>` and conv5 `<64, 128, 6, 6, 16>`: HLS
    214-188 `partially with a factor of 16` (log 160, 154).
  - HLS 214-376 `automatically set the pipeline for Loop< CONV_COL> at
    pcam_infer.cpp:76:13` appears once (log 220), as in runs 05-07.
  - HLS 200-1470 `CONV_COL` Target II = NA, Final II = 1: Depth 14 (conv1,
    log 778, after `Discarding stage scheduling solution` at log 777),
    Depth 15 (conv2, log 908), Depth 14 (conv3, log 1118).
  - HLS 200-1470 `CONV_IC` Target II = 1, Final II = 1: Depth 10 (conv4,
    log 1249), Depth 11 (conv5, log 1369).
  - These are the run 07 messages for conv1-3 and the run 06 messages for
    conv4/conv5.
- **Per-layer conv results.** Module latency from
  `run09_icperlayer_pcam_infer_csynth.rpt` lines 55-63; loop nest from
  `run09_icperlayer_csynth.rpt` lines 52-86; instance resources from
  `run09_icperlayer_pcam_infer_csynth.rpt` lines 112-116.

  | Conv | `IC_UNROLL` | Inner pipeline trip / latency / II (iter. latency) | Module latency | Equals | DSP / LUT / FF (`_s` instance) | MAC/cycle | Share of tile |
  |---|---|---|---|---|---|---|---|
  | conv1 (3→16 @96×96) | 32 (>= 3, complete) | `CONV_COL` 96 / 108 / 1 (14) | 173,825 | run 07 (and 05, 06) | 15 / 6,082 / 2,761 | 22.90 | 23.09% |
  | conv2 (16→32 @48×48) | 32 (>= 16, complete) | `CONV_COL` 48 / 61 / 1 (15) | 103,745 | run 07 (and 06) | 81 / 24,149 / 11,045 | 102.34 | 13.78% |
  | conv3 (32→64 @24×24) | 32 (= 32, complete) | `CONV_COL` 24 / 36 / 1 (14) | 72,321 | run 07 | 161 / 43,322 / 12,846 | 146.80 | 9.61% |
  | conv4 (64→64 @12×12) | 16 (trip 4) | `CONV_IC` 4 / 12 / 1 (10) | 204,545 | run 06 | 80 / 20,047 / 8,282 | 25.95 | 27.17% |
  | conv5 (64→128 @6×6) | 16 (trip 4) | `CONV_IC` 4 / 13 / 1 (11) | 103,425 | run 06 | 80 / 22,536 / 14,138 | 25.66 | 13.74% |

  - **Identity check:** for each of the ten conv reports
    (`_s` and `Pipeline_*`), the timing summary, latency, loop and
    utilisation tables match `run07_unroll_ic32_*` (conv1-3) or
    `run06_unroll_ic16_*` (conv4/conv5) line for line, apart from the
    added template argument in module names. The remaining diff lines are
    instance/`U` numbering and source line numbers.
  - Loop nests: conv1-3 `CONV_OC` x `CONV_ROW` around the auto-pipelined
    `CONV_COL` (OC iteration 10,864 / 3,242 / 1,130; row 113 / 66 / 41).
    conv4/conv5 `CONV_OC` -> `CONV_ROW` -> `CONV_COL` (iteration 22 / 22,
    row 266 / 134, OC 3,196 / 808) around `Pipeline_CONV_IC` (instance
    latency 14 / 15). These are the run 07 and run 06 figures.
  - **Reconciliation:** vs run 07, conv4 214,529 -> 204,545 (-9,984); all
    other convs, load, pools, GAP and FC unchanged. Vs run 06, conv3
    852,737 -> 72,321 (-780,416); all else unchanged. Conv total 657,861
    (87.37%); non-conv 95,085 (12.63%), as in runs 05-07.
  - **conv4 is still the largest stage** (27.17% of the tile), now at its
    run 06 value.
- **HLS 200-1995:** **234,099 at Performance (3), printed as a WARNING**
  (log 142; design-size rpt line 27, marked `*`). Run 07 855,507; run 06
  234,888. Performance (4) 35,119 (log 144). HW Transforms (2) 35,328 (log
  148; rpt line 32; run 07 72,948, run 06 36,285). Per-function
  end-of-Performance values (rpt lines 46-58): conv1 925, conv2 4,552,
  conv3 9,016 (= run 07), conv4 4,589, conv5 4,816 (= run 06).
- **Partitions (HLS 214-270 log 266-318; applied 214-248 log 320-342):**
  - `c4w`, `c5w`: cyclic 16 on dim 2, complete on dims 3 and 4 (log
    278-288, `directive:2:9`; 214-248 log 332, 330). Same as run 06.
  - `p3p`, `p4p`: cyclic 16 on dim 1, cyclic 3 on dims 2 and 3 (log
    302-312, `directive:2:9`; 214-248 log 324, 322). Same as run 06.
  - `c3w`: no partition (as run 07). `p2p`: complete dim 1 plus cyclic 3 on
    dims 2,3, citing `pcam_infer.cpp:239:0` (log 296-300), as in run 07.
  - `p1p`, `x0p`, `a1`..`a5`: unchanged.
  - No HLS 200-885 on conv loops: HLS 200-885 x10, all LOAD_PARAMS
    `VITIS_LOOP_279_24`..`283_28` (log 644-718; II = 3, log 648-720).
- **Resources** (`run09_icperlayer_pcam_infer_csynth.rpt` line 95):

  | Resource | Run 06 | Run 07 | Run 09 | vs run 06 | vs run 07 |
  |---|---|---|---|---|---|
  | DSP | 342 | 583 | 423 | +81 | -160 |
  | BRAM_18K | 484 | 349 | 493 | +9 | +144 |
  | LUT | 226,214 | 422,231 | 212,057 | -14,157 (-6.3%) | -210,174 (-49.8%) |
  | FF | 338,147 | 419,120 | 321,720 | -16,427 (-4.9%) | -97,400 (-23.2%) |
  | URAM | 0 | 0 | 0 | 0 | 0 |

  - Utilisation: LUT 16.3%, FF 12.3%, BRAM_18K 12.2%, DSP 4.7%, URAM 0.0%
    of the device. `Utilization SLR (%)` (line 99): BRAM 36, DSP 14, FF 37,
    **LUT 48** (run 07 97, run 06 52).
  - **Vs run 06, explained from the report breakdown:**
    - DSP +81 and BRAM +9: conv3 `_s` 80 -> 161 DSP (line 113), and `c3w`
      as one 18,432-word bank in 9 BRAM_18K (line 171), as in run 07.
    - LUT -14,157 = Instance +1,637 (149,091 -> 150,728, line 90) +
      Multiplexer -13,202 (55,946 -> 42,744, line 92) + Memory -2,592
      (17,432 -> 14,840, line 91); Expression unchanged (3,745).
      - Instance: conv3 `_s` 41,097 -> 43,322 (+2,225, the run 07 value);
        parameter-load pipeline `VITIS_LOOP_270_9..` 3,501 -> 2,913 (-588,
        line 129; run 07 recorded the same -588 for its line-260
        equivalent).
      - Multiplexer (section lines 1295-4634): `c3w` 864 entries / 10,656
        LUT -> 4 entries / 46 LUT (-10,610); `p2p` 1,152 entries / 13,248
        LUT -> 864 / 10,656 (-2,592; still 288 banks, 4 -> 3 entries per
        bank). The new `p2p` figure equals run 07's, which fits conv3 (the
        sole reader of `p2p`) having its run 07 shape. Nothing else
        changed.
      - Memory: `c3w` 288 LUTRAM banks (2,592 LUT, 2,304 FF) -> 1 BRAM bank.
        Banks 1,389 -> 1,102; words unchanged at 521,547 (Total line 1254).
    - FF -16,427 = Instance -14,123 (conv3 `_s` 26,513 -> 12,846, the run
      07 value; `VITIS_LOOP_270_9..` -456) + Memory -2,304 (`c3w`).
  - **Vs run 07:**
    - DSP -160: conv4 and conv5 `_s` 160 -> 80 each.
    - BRAM +144: `c5w` 576 LUTRAM banks -> 144 BRAM banks (as run 06).
    - LUT -210,174 = Instance -119,022 (conv4 `_s` -60,095, conv5 `_s`
      -57,521, parameter loads 271/272 -832 each, `POOL_COL2` +120,
      `POOL_COL3` +138) + Multiplexer -74,304 (`p3p`/`p4p` -21,168 each,
      `c4w`/`c5w` -15,984 each: 576 -> 144 banks) + Memory -16,848.
    - FF -97,400 = Instance -82,424 (conv4 -43,889, conv5 -38,238,
      parameter loads -369/-353, pools +175/+250) + Memory -14,976.
- **Predictions vs actual.** The predictions are INFERENCE from the
  architect's plan. They were produced before synthesis started but
  recorded only in the session's planning hand-off, not committed to the
  repo, so the hit/miss column is not verifiable from the repo alone (see
  the self-check above):

  | Quantity | Predicted | Actual | Result |
  |---|---|---|---|
  | `TILE_LOOP` cycles | 752,946 | 752,946 | **hit (exact)** |
  | Per-layer latencies | conv1-3 = run 07, conv4/5 = run 06 | same | **hit (exact)** |
  | DSP | 423 | 423 | **hit** |
  | BRAM_18K | ~493 | 493 | **hit** |
  | LUT | ~228k (222-234k) | 212,057 | **miss, 9,943 below the low end** |
  | FF | ~325-337k | 321,720 | **miss, 3,280 below the low end** |
  | Multiplexer LUT | ~52-56k | 42,744 | **miss, 9,256 below the low end** |

  - **Why LUT, FF and Multiplexer came in low (explained from the
    breakdown above):** the predicted ~228k is about run 06's LUT plus the
    conv3 `_s` increase (226,214 + 2,225 = 228,439; reading the prediction
    this way is INFERENCE). That keeps run 06's `c3w` cost, but with
    `CONV_IC` fully unrolled in conv3 the tool does not partition `c3w`
    (as in run 07). Its 288 LUTRAM banks became one BRAM bank, removing
    10,610 Multiplexer LUT and 2,592 Memory LUT. Another 2,592 Multiplexer
    LUT went from `p2p`. The +9 BRAM of the same change was predicted. FF
    is low for the same reason: conv3 `_s` FF dropped to its run 07 value
    (-13,667), and `c3w` LUTRAM FF (-2,304) is gone.
- **Exchange rate (standing rule 3).**
  - **Vs run 07 (the predecessor design point):** speedup ratio 762,930 /
    752,946 = 1.0133x. LUT 422,231 -> 212,057 (-49.8%), rate **-3,754% LUT
    per 1x**. DSP 583 -> 423 (-27.4%), rate **-2,070% DSP per 1x**.
    - Interpretation: the rule measures what a speedup costs. Here
      cycles, LUT, DSP and FF all fall, so the speedup costs nothing:
      **run 09 dominates run 07 on cycles, LUT, DSP and FF, at +144
      BRAM_18K** (349 -> 493, 36% of one SLR). The negative values come
      from dividing a cost reduction by a 1.3% speedup. Their size means
      nothing and they are not comparable with run 07's 85.8% / 69.8%. A
      negative rate is not a "worse rate" signal under rule 3 (see A1,
      2026-11-30).
  - **Vs run 06 (the exported design):** speedup ratio 1,533,362 /
    752,946 = 2.0365x. LUT 226,214 -> 212,057 (-6.26%), rate **-6.04% LUT
    per 1x** (no LUT cost). DSP 342 -> 423 (+23.68%), rate **22.85% DSP
    per 1x** (run 06 -> 07: 69.8%; run 05 -> 06: 204.2%). BRAM_18K +9
    (+1.9%), FF -16,427 (-4.9%).
- **Timing:** top-level estimate 2.808 ns (pcam_infer rpt line 23), Fmax
  356.13 MHz (HLS 200-789, log 1720). **Not timing-closed.** HLS 200-871
  lists four modules (run 07: five):
  - FC weight load `VITIS_LOOP_274_21_VITIS_LOOP_275_22` 2.808 ns (log
    606), unchanged.
  - conv1 `Pipeline_CONV_COL` 2.553 ns (log 779), conv2
    `Pipeline_CONV_COL` 2.643 ns (log 909), conv3 `Pipeline_CONV_COL`
    2.466 ns (log 1119), all as in run 07. Conv3 critical path (HLS
    200-1016, log 1121-1127): `phi_urem` load -> `add_ln76` ->
    `icmp_ln76_2` -> `select_ln76` -> `phi_urem` store, the run 07 path at
    the new source line 76.
  - **`POOL_COL3` is no longer flagged:** slack 0.14 ns in
    `run09_icperlayer_csynth.rpt` line 79. The estimate is 2.287 ns (line
    23 of the workspace `pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL3_csynth.rpt`,
    not archived), as in runs 05 and 06 (run 07: 2.608 ns). This fits the run 07 INFERENCE that the flag came
    from `p4p` going to 576 banks: `p4p` is back at 144.
  - conv4 / conv5 `Pipeline_CONV_IC`: 2.405 / 2.245 ns (line 23 of their
    rpts), not flagged.
  - HLS 200-790 `All loop constraints were NOT satisfied` (log 1719).
- **Synthesis cost.** Measured figures only:
  - csynth_design: elapsed 1905.5 s vs CPU 853 s user + 47 s system (log
    1721).
  - conv3 `Pipeline_CONV_COL` scheduling: 1292.49 s elapsed vs 364 s CPU
    user (log 1131).
  - csim: 1594.01 s elapsed (csim log 195) vs run 07's 860.269 s elapsed.
    The csim log's CPU figures (0 s for `csim_design`, total 4 s; csim log
    195, 199) exclude the simulation child process, so csim CPU time was
    not measured.
  - Cause of the elapsed/CPU gap: not recorded. INFERENCE: competing load
    on the build machine.
  - **CPU time itself also rose** (reviewer's point): conv3 scheduling took
    364 s CPU vs 200 s in run 07, and conv2 73 s vs 37 s, so the gap does
    not explain all of the increase.
  - Detail:
  - `csynth_design`: elapsed 1905.5 s, CPU user 853 s, system 47 s (log
    1721). Run 07: elapsed 1169.58 s, CPU user 961 s. Highest `current
    allocated memory` in the log 1.889 GB (log 1716; run 07 3.910 GB).
  - Scheduling, elapsed / CPU user:
    - conv2 `Pipeline_CONV_COL`: 79.372 s / 73 s (log 919). Run 07:
      40.913 s / 37 s.
    - **conv3 `Pipeline_CONV_COL`: 1292.49 s / 364 s (log 1131).** Run 07:
      216.658 s / 200 s.
    - conv4 `Pipeline_CONV_IC`: 135.63 s / 127 s (log 1251). Run 06:
      90.679 s / 83 s.
    - conv5 `Pipeline_CONV_IC`: 69.333 s / 65 s (log 1371). Run 06:
      64.222 s / 58 s.
  - Run 09 had no recorded kill criteria. Under ladder 07's kill criterion
    (any conv module scheduling > 900 s elapsed), conv3 scheduling at
    1292.49 s would have triggered a kill. The run was not stopped and
    completed.
  - Other phases over 20 s: Compiling Optimization and Transform 45.352 s
    (log 346), Loop, function and other optimizations 65.306 s (log 380),
    Architecture Synthesis 45.66 s (log 490), conv3 binding 25.338 s (log
    1137).
- **Warnings (from `run09_icperlayer_synth.log`):** 0 critical warnings,
  40 warnings in total (run 07: 42). All are from csynth.

  | ID | Run 07 | Run 09 | Kind |
  |---|---|---|---|
  | HLS 214-189 | 3 | 3 | pipeline directive on `CONV_IC` removed: conv3 (log 170), conv2 (log 180), conv1 (log 190) |
  | HLS 200-1016 | 5 | 4 | critical-path report (one per 200-871; log 608, 781, 911, 1121) |
  | HLS 200-871 | 5 | 4 | clock estimate over budget (see Timing; log 606, 779, 909, 1119) |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports (LOAD_PARAMS loops 279-283, log 644-718) |
  | HLS 200-960 | 1 | 1 | cannot flatten `FC_OC` (log 486) |
  | HLS 200-1995 (WARNING) | 1 | 1 | Performance (3) 234,099 instructions (log 142); 15 INFO lines (log 118-148) |
  | SYN 201-103 | 12 | 12 | name legalization (log 496-518) |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init (log 1681-1692) |

  - No duplicate-pragma, conflicting-directive or ignored-pragma warning:
    the source `UNROLL` and the cfg `pipeline` on `CONV_IC` coexist without
    a message, as the cfg `unroll` + `pipeline` did in runs 05-07.
  - XFORM 203-541 x26 and HLS 200-2061 x26, as in run 07. XFORM 203-11
    balanced 288 expressions in conv3, 144 in conv2/conv4/conv5 and 27 in
    conv1 (log 370-378). HLS 200-486 (INFO) x419 (run 07 x579, run 06 x338).
- **Zero-border re-check (required by ladder item 09).** Checked on the
  run 09 RTL in the workspace (`hls/syn/verilog/`, 86 files; not archived,
  gitignored). No `.xo` exists for this run.
  - (a) `run09_icperlayer_csynth_design_size.rpt` lines 41-45: all five
    `zero_border<...>` instances (`pcam_infer.cpp:139`) have 148
    instructions at Compile/Link and nothing in any later phase.
    `ZERO_BORDERS` is still deleted by the front end. No RTL file mentions
    `zero_border`, `ZB_` or `ZERO_BORDER`.
  - (b) In `pcam_infer.v`, resolving the `.we0` port of every padded-buffer
    RAM instance to its driving assignments: `x0p` (27 instances) is driven
    only by `pcam_infer_Pipeline_LOAD_TILE_VITIS_LOOP_313_30_VITIS_LOOP_314_31`
    or `1'b0`; `p1p` (144) only by `POOL_COL`; `p2p` (288) only by
    `POOL_COL1`; `p3p` (144) only by `POOL_COL2`; `p4p` (144) only by
    `POOL_COL3`. No conv module drives any `we0`. There is no `we1`. The
    `ce0` ports are additionally driven by the consuming conv `_s` (reads).
    All writers write interiors only (`pcam_infer.cpp:122`, `315`).
  - (c) `pcam_infer_p_ZZ10pcam_inferE3{p1p,p2p,p3p,p4p,x0p}_0_0_0_RAM_AUTO_1R1W.v`
    load via `$readmemh` from all-zero `.dat` files with 289 / 81 / 100 /
    36 / 1,089 entries (= `AddressRange`; every entry `0`).
  - **Same as run 06** (run 08 notes): same deletion, same writer set
    (module names differ only by the shifted source lines), same `.dat`
    sizes and contents. The run 09 source change did not alter the
    zero-border mechanism. The hardware caveat and the Phase 3 test in the
    run 08 notes still apply.
- **Status:** best cycle count so far (41.90x vs 00, 44.06 MAC/cycle) and
  smaller than run 07 on everything except BRAM, but **no .xo** (export
  skipped by policy) and **not timing-closed**. Run 06 remains the only
  exported design. conv4 (27.17%) is the largest stage. The per-layer
  factor mechanism now allows each conv to be set independently.
  - *Update 2026-11-29 (after this run):* a package-only step on this
    run's existing synthesis produced run 09's `.xo`, which is now the
    shipping candidate (user decision D2; see "Hardware handoff"). Row 09
    is unchanged; no re-synthesis was run.

## Run 10 notes (`pcam_10_uram`, 2026-11-29)

- **Not timing-closed** (HLS 200-871 present; standing rule 2). **No .xo**
  (export skipped by policy; standing rule 1). **Slower than run 09.**
  **Three stop-and-report thresholds tripped** (cycles, URAM, new HLS
  200-871 modules; see Predictions vs actual). **Not carried forward:**
  run 11's parent is run 09 (user decision D4).
- **Sources:** `run10_uram_synth.log` (v++ console capture, 2,237 lines,
  ends at log 2237 `Exporting RTL as a Vivado IP`), `run10_uram_csim.log`
  (vitis-run console capture, 215 lines), `run10_uram_watchdog.txt`,
  `run10_uram_pcam_infer_csynth.rpt`, `run10_uram_csynth.rpt`,
  `run10_uram_csynth_design_size.rpt`, the `_s` and `Pipeline_CONV_COL`
  rpts of conv1-3 (the modules whose latency changed), and the pool1/pool2
  rpts (`pcam_infer_Pipeline_POOL_C_POOL_ROW_POOL_COL` and `..._COL1`, both
  newly flagged by HLS 200-871). conv4/conv5 rpts are not archived: their
  latency, loop and resource figures equal run 09. **No verbose schedule
  is archived;** these notes cite none. Log line numbers follow Python
  `splitlines()`, as before. Baseline: run 09.
- **Change (one change under D1):** the only thing about the design that
  differs from run 09 is the URAM binding of the non-padded large arrays.
  It is written as six cfg lines (20-25)
  `syn.directive.bind_storage=location=pcam_infer variable=<X> type=ram_2p impl=uram`
  for `a1`, `a2`, `a3`, `a4`, `c2w`, `c3w`. The arrays were selected as
  every non-padded array with a per-bank depth >= 4,096 words. The padded
  buffers `x0p`, `p1p`..`p4p` are excluded (zero-border init hazard;
  ladder item 10). cfg lines 1-19 are as in run 09.
  - **Source: 8557d67, unchanged** (`git diff 8557d67 c0aa913` on
    `phase2_hls/src` and `tb` is empty). Evidence that csynth read the
    8557d67 source and not the run 11 edit (e4dcf72): every
    `pcam_infer.cpp` line number cited in the run 10 synth log and
    design-size rpt matches 8557d67 and not e4dcf72. Checked lines 35, 64,
    72, 76, 80, 96, 108, 116, 139, 212, 238, 241, 270, 319 and 322. For
    example, line 238 is the `a1` declaration in 8557d67 but a comment in
    e4dcf72. Line 270 is `LOAD_CONV_W(c3w, ...)` in 8557d67 but the `a3`
    declaration in e4dcf72. Lines 319 and 322 are the `maxpool2x2` calls
    in 8557d67 but comments in e4dcf72.
  - Timing: vitis_hls started at 23:35:54 (synth log 30). It analysed the
    source at log 124-126 (`Analyzing design file ...pcam_infer.cpp`,
    then source analysis finished after 3.453 s). The run 11 edit landed
    at 23:47:23 (operator-reported). The csim (session 23:18:47, csim
    log 8) also predates the edit.
  - **Prediction provenance:** the ladder 10 prediction was committed in
    c0aa913 (23:22:46), after csim had started (23:18:47) but before
    csynth started (23:35:49), so it is verifiable from the repo.
- **Directives applied:** HLS 200-1465 lists all six `bind_storage`
  lines, synth log 96, 98, 100, 102, 104, 106 (cfg 20-25), and the four
  run 09 directives at log 108-114 (cfg 19, 18, 16, 17); the csim log has
  the same lines. No error or critical warning. URAM in the report is 126
  (> 0), the accepted evidence that `bind_storage` applied (Flow, D3).
  **WARNING HLS 200-2042** `Usage of URAM can potentially cause worse II as
  Vitis HLS does not exploit read-first mode for URAMs. Consider using
  BRAMs instead.` first at log 568, 466 times in all.
- **Bit-exact (C-level):** csim in release mode (csim log 128-129) printed
  `tiles : 1024`, `PASS: 1024/1024 tiles bit-exact against the golden model`
  and `CSim done with 0 errors` (csim log 179, 201, 203); csim 1013.24 s
  (log 207), vitis-run total 0h 16m 59s (log 215). **csim does not
  exercise `bind_storage`**, and the source is run 09's, so this PASS
  re-confirms the run 09 C model only. RTL was generated but not
  co-simulated (cosim deferred to the final design, D3). Bit-exact column:
  "= run 09 C model; csim does not exercise bind_storage; RTL cosim
  deferred".
- **Run status: csynth converged; export skipped by policy.**
  `Finished Command csynth_design CPU user time: 516 seconds. CPU system
  time: 46 seconds. Elapsed time: 665.814 seconds` (log 2235), after HLS
  200-790 / 200-789 (log 2233-2234). `export_design -flow none -format xo`
  started (log 2236-2237); the watchdog then killed the tree:
  `WATCHDOG: csynth_design finished at 2026-11-29T23:47:39 (11.7 min);
  export skipped by policy, killing PID 41748 tree`
  (`run10_uram_watchdog.txt`). No .xo. `pcam_infer_csynth.rpt` header:
  `Date: Sun Nov 29 23:46:53 2026`.
- **Cycles/tile:** `TILE_LOOP` iteration latency 756,242
  (`run10_uram_pcam_infer_csynth.rpt` line 74; `Pipelined no`).
  - Vs run 09 (752,946): **+3,296 (+0.44%), 0.9956x.**
  - Speedup vs 00 41.72x; 43.87 MAC/cycle; 396.70 tiles/s at 300 MHz (not
    timing-closed).
- **Per-layer results** (module latency `run10_uram_pcam_infer_csynth.rpt`
  lines 55-63; loop nest `run10_uram_csynth.rpt` lines 53-84; pipeline
  depth from HLS 200-1470):

  | Module | Run 09 | Run 10 | Δ | Where (measured) |
  |---|---|---|---|---|
  | conv1 `_s` | 173,825 | 175,361 | +1,536 | `CONV_COL` Depth 14 -> 15 (log 811; run 09 log 778), II 1; row 113 -> 114, OC iteration 10,864 -> 10,960 (= +1 per row x 96 rows x 16 OC) |
  | conv2 `_s` | 103,745 | 105,313 | +1,568 | `CONV_COL` Depth 15 -> 16 (log 954; run 09 log 908), II 1; row 66 -> 67, OC iteration 3,242 -> 3,291 (+48 from rows, +1 outside the row loop, x 32 OC) |
  | conv3 `_s` | 72,321 | 72,513 | +192 | `CONV_COL` Depth 14 unchanged (log 1323), row 41 unchanged; OC iteration 1,130 -> 1,133 (+3 outside the row loop, x 64 OC) |
  | conv4 / conv5 `_s` | 204,545 / 103,425 | same | 0 | `CONV_IC` Depth 10 / 11 (log 1753, 1881), as run 09 |
  | pools 1-4 | 36,875 / 18,442 / 9,225 / 2,312 | same | 0 | Depth 12 / 10 / 9 / 8 (log 848, 1137, 1659, 1787), as run 09 |
  | load, GAP, FC | unchanged | | 0 | |

  - Conv total 661,157 (87.43%); non-conv 95,085, unchanged. conv1-3 MAC/
    cycle 22.70 / 100.81 / 146.41. conv4 is still the largest stage
    (27.05%).
  - The parameter-load loop `VITIS_LOOP_270_9..` went 18,509 -> 18,510
    (Depth 77 -> 78, log 585). It runs once per call, outside
    `TILE_LOOP`.
  - **II did not change anywhere** (every HLS 200-1470 Final II equals run
    09; HLS 200-885 still x10, LOAD_PARAMS only). The cost is pipeline
    depth and per-OC overhead. The HLS 200-1016 critical paths of the
    affected modules end on URAM accesses: conv1 `CONV_COL` store to
    `p_ZZ10pcam_inferE2a1_0_0` 2.668 ns (log 815-816; run 09: `mul_ln91`
    path, 2.553 ns, run 09 log 782-785), conv3 `_s` load of `c3w` 2.550 ns
    (log 1638-1639). Reading the extra stages as URAM access latency is
    INFERENCE. HLS 200-2042 speaks of II, which did not move, so it is a
    warning about the same URAMs, not the measured cause.
- **Memory binding** (`run10_uram_pcam_infer_csynth.rpt` Memory section,
  lines 158-187; Total line 1262):

  | Array | Run 09 | Run 10 |
  |---|---|---|
  | `a1` | 2 banks x 73,728 words, 36 BRAM_18K each (72) | 4 banks x 36,864, `RAM_2P_URAM_3R2W`, 16 URAM each (64) |
  | `a2` | 2 x 36,864, 18 BRAM each (36) | 4 x 18,432, `3R2W`, 8 URAM each (32) |
  | `a3` | 2 x 18,432, 9 BRAM each (18) | 4 x 9,216, `RAM_2P_URAM_1R1W`, 4 URAM each (16) |
  | `a4` | 2 x 4,608, 4 BRAM each (8) | 4 x 2,304, `1R1W`, 1 URAM each (4) |
  | `c2w` | 1 x 4,608, 4 BRAM | 1 x 4,608, `RAM_2P_URAM_1R1W`, 2 URAM |
  | `c3w` | 1 x 18,432, 9 BRAM | 1 x 18,432, `RAM_2P_URAM_3R2W`, 8 URAM |
  | **Total** | 147 BRAM_18K, 0 URAM | 0 BRAM_18K, **126 URAM** |

  - **Why 4 banks:** HLS 214-270 now infers `cyclic factor=2 dim=3` as
    well as `dim=2` for `a1`..`a4` "due to pipeline pragma" (log 278-292;
    applied 214-248 log 356-362). Run 09 inferred `dim=2` only (run 09 log
    266-272, 336-342). Why the URAM binding changed the inferred partition
    is not reported by the tool.
  - The padded buffers stay `RAM_AUTO_1R1W` (BRAM/LUTRAM), as intended.
  - Banks 1,102 -> 1,110; words unchanged at 521,547.
- **Resources** (`run10_uram_pcam_infer_csynth.rpt` line 95):

  | Resource | Run 09 | Run 10 | Δ |
  |---|---|---|---|
  | DSP | 423 | 423 | 0 |
  | BRAM_18K | 493 | 346 | -147 |
  | LUT | 212,057 | 212,528 | +471 (+0.22%) |
  | FF | 321,720 | 324,225 | +2,505 (+0.78%) |
  | URAM | 0 | 126 | +126 |

  - Utilisation: LUT 16.3%, FF 12.4%, BRAM_18K 8.6%, DSP 4.7%, URAM 13.1%
    of the device. `Utilization SLR (%)` (line 99): BRAM 25, DSP 14, FF
    37, LUT 48, URAM 39 (run 09: 36 / 14 / 37 / 48 / 0).
  - LUT +471 = Memory +680 (URAM wrappers: `a1` 4 x 88, `a2` 4 x 44, `a3`
    4 x 22, `c3w` 44, `c2w` 20) + Multiplexer +64 (42,744 -> 42,808) +
    Instance -273 (conv1/2/3 `_s` +30/+36/+46, conv4 `_s` -2, pools
    -47/-171/-39/-126).
  - FF +2,505 = Instance +2,425 (conv1/2/3 `_s` +82/+871/+1,838, mostly
    Register: conv2 1,860 -> 2,650, conv3 3,425 -> 5,185 in their `_s`
    rpts; pools +24/-243/+25/-174; `VITIS_LOOP_270_9..` +2) + Memory +80.
- **Predictions vs actual** (ladder item 10, committed in c0aa913):

  | Quantity | Predicted | Actual | Result |
  |---|---|---|---|
  | BRAM_18K | ~346 (stop outside 346 ± 15) | 346 | **hit (exact)** |
  | URAM | 75 (stop outside 70-80) | 126 | **miss; stop threshold tripped** |
  | `TILE_LOOP` cycles | ~752,970 (stop > 753,946) | 756,242 | **miss; stop threshold tripped** (2,296 over) |
  | Per-layer cycles | pool depth +1 possible; conv2/conv3 weight-read depth up to a few thousand | pools unchanged; conv2 +1,568, conv3 +192, **conv1 +1,536** | conv2/conv3 within the stated allowance; conv1 (`a1` write path) not predicted |
  | LUT | about unchanged, ±1% (stop > 2%) | +0.22% | **hit** |
  | FF / DSP | about unchanged | +0.78% / 0 | **hit** |
  | Performance (3) | ~234k | 234,381 | **hit** |
  | New II violation | none | none | **hit** |
  | New HLS 200-871 module | none (stop if any) | four new | **miss; stop threshold tripped** |
  | Zero-border re-check | pass | pass (below) | **hit** |
  | BRAM_18K freed per URAM | ~1.96 | 1.17 | **miss** (follows from URAM) |

  - **URAM miss, cause (measured):** the binding came with a 4-bank split
    of `a1`..`a4` (above). The prediction assumed run 09's 2 banks.
    `a1` alone is 64 URAM vs 36 predicted, `a2` 32 vs 18.
  - **Reporting:** the cycles and URAM thresholds were reported to the
    user before this entry (operator-reported). The new-HLS-200-871
    threshold was found while writing this entry; it is reported with this
    entry and was not part of the earlier report.
- **Verdict:** valid design point (directives applied, URAM > 0, csim
  PASS on the unchanged C model). Not carried forward: run 11's parent is
  run 09 (D4: run 10 frees BRAM, run 11 needs LUT; run 10 is not a
  prerequisite for run 11).
- **Exchange rate (standing rule 3): no speedup** (0.9956x; cycles
  +0.44%). Rule 3 gives no rate. **147 BRAM_18K freed for 126 URAM = 1.17
  BRAM_18K per URAM** (predicted 147 / 75 = 1.96).
- **Timing:** top-level estimate 2.808 ns (rpt line 23), Fmax 356.13 MHz
  (HLS 200-789, log 2234). **Not timing-closed.** HLS 200-790 `All loop
  constraints were NOT satisfied` (log 2233). HLS 200-871 lists **eight
  modules (run 09: four)**:
  - Unchanged from run 09: FC weight load `VITIS_LOOP_274_21_..` 2.808 ns
    (log 635), conv2 `Pipeline_CONV_COL` 2.643 ns (log 955), conv3
    `Pipeline_CONV_COL` 2.466 ns (log 1324).
  - Changed: conv1 `Pipeline_CONV_COL` 2.553 -> **2.668 ns** (log 812;
    path ends on the `a1` bank store, log 815-816).
  - **New:** parameter load `VITIS_LOOP_270_9..` 2.550 ns (log 586; `c3w`
    store, log 589-590); pool1 `POOL_COL` 2.668 ns (log 849; `a1` bank
    load, log 852-853; rpt line 23 of the archived pool1 rpt); pool2
    `POOL_COL1` 2.550 ns (log 1138; `a2` bank load, log 1141-1142); conv3
    `_s` 2.550 ns (log 1635; `c3w` load, log 1638-1639).
  - Every new or changed path ends on a URAM access (measured from the
    HLS 200-1016 text).
- **Synthesis cost:** csynth_design 665.814 s elapsed vs 516 s user + 46 s
  system CPU (log 2235); run 09 1905.5 s / 853 + 47 s. Peak `current
  allocated memory` 1.904 GB (log 2230). Scheduling, elapsed / CPU user:
  conv2 `CONV_COL` 49.156 s / 43 s (log 965), conv3 `CONV_COL` 207.128 s /
  193 s (log 1336), conv4 `CONV_IC` 75.793 s / 71 s (log 1755), conv5
  `CONV_IC` 57.747 s / 52 s (log 1883); none near the 900 s figure used in
  earlier kill criteria. The run 09 package step (its log: 23:39:16 to
  23:46:07) ran during this csynth (23:35:49 to 23:47:39); its effect on
  the elapsed times was not measured.
- **Warnings (from `run10_uram_synth.log`):** 0 critical warnings, 514
  warnings (run 09: 40).

  | ID | Run 09 | Run 10 | Kind |
  |---|---|---|---|
  | HLS 200-2042 | 0 | **466** | URAM may worsen II (no read-first mode); first at log 568 |
  | HLS 200-871 | 4 | **8** | clock estimate over budget (see Timing) |
  | HLS 200-1016 | 4 | **8** | critical-path report, one per 200-871 |
  | HLS 214-189 | 3 | 3 | pipeline directive on `CONV_IC` removed (conv1-3) |
  | HLS 200-885 | 10 | 10 | II violation from gmem ports (LOAD_PARAMS only) |
  | HLS 200-960 | 1 | 1 | cannot flatten `FC_OC` |
  | HLS 200-1995 (WARNING) | 1 | 1 | Performance (3) 234,381 instructions (log 154; design-size rpt line 27) |
  | SYN 201-103 | 12 | 12 | name legalization |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init |

- **Zero-border re-check (required by ladder item 10).** Checked on the
  run 10 RTL in the workspace (`hls/syn/verilog/`, 90 files; not archived,
  gitignored).
  - (a) `run10_uram_csynth_design_size.rpt` lines 41-45: all five
    `zero_border<...>` instances (`pcam_infer.cpp:139`) have 148
    instructions at Compile/Link and nothing later. No RTL file mentions
    `zero_border`, `ZB_` or `ZERO_BORDER`.
  - (b) In `pcam_infer.v`, the `.we0` of every padded-buffer RAM instance
    is driven only by: `x0p` (27 instances) `LOAD_TILE_VITIS_LOOP_313_30_..`
    or `1'b0`; `p1p` (144) `POOL_COL` or `1'b0`; `p2p` (288) `POOL_COL1` or
    `1'b0`; `p3p` (144) `POOL_COL2` or `1'b0`; `p4p` (144) `POOL_COL3` or
    `1'b0`. No `we1`.
  - (c) `pcam_infer_p_ZZ10pcam_inferE3{p1p,p2p,p3p,p4p,x0p}_0_0_0_RAM_AUTO_1R1W.v`
    load via `$readmemh` from all-zero `.dat` files with 289 / 81 / 100 /
    36 / 1,089 entries (= `AddressRange`).
  - **Same as run 09.** The padded buffers were excluded from URAM and are
    still `RAM_AUTO_1R1W`; the run 08 hardware caveat still applies.
- **Status:** valid design point, slower than run 09 (+0.44%), BRAM_18K
  -147 for URAM +126, four new HLS 200-871 modules. Not carried forward.

## Run 11 notes (`pcam_11_oc_conv1`, 2026-11-30)

- **INVALID run, not a design point** (stop rule committed in ladder item
  11: "conv1 `CONV_COL` Final II != 1 (an invalid run ...)"). Measured
  Final II = 14. The row is kept as a record; it has no speedup or
  exchange rate (n/a, invalid run). The rerun is run 11b (ladder item
  11b). **Not timing-closed** (HLS 200-871 present; standing rule 2).
  **No .xo** (export skipped by policy; standing rule 1).
- **Sources:** `run11_oc_conv1_synth.log` (v++ console capture, 1,803
  lines, ends at log 1803 `Exporting RTL as a Vivado IP`),
  `run11_oc_conv1_csim.log` (vitis-run console capture, 203 lines),
  `run11_oc_conv1_watchdog.txt`, `run11_oc_conv1_pcam_infer_csynth.rpt`,
  `run11_oc_conv1_csynth.rpt`, `run11_oc_conv1_csynth_design_size.rpt`,
  and the conv1 `_s` and `Pipeline_CONV_COL` rpts
  (`run11_oc_conv1_conv3x3_requant_3_16_96_96_32_4_{s,Pipeline_CONV_COL}_csynth.rpt`;
  conv1 is the only module whose latency changed). **No verbose schedule
  is archived;** these notes cite none. Log line numbers follow Python
  `splitlines()`, as before. Baseline: run 09 (`run09_icperlayer_*`).
- **Change (one change under D1):** source e4dcf72. `conv3x3_requant`
  gains the template argument `OC_UNROLL`; `CONV_OC` steps over groups of
  `OC_UNROLL` channels, and inside `CONV_KW` one input read
  (`const px_t xv = in[ic][y + kh][x + kw];`, pcam_infer.cpp:110) feeds
  `OC_UNROLL` unrolled MAC copies (`CONV_U`); `acc[]` is partitioned
  completely; `CONV_BIAS`/`CONV_REQ` are unrolled. Call sites conv1 = 4,
  conv2-5 = 1. The cfg is identical to run 09 (`diff` of the two
  `hls_config.cfg` files is empty).
  - Evidence that csynth read e4dcf72: the 200-885 text cites
    `pcam_infer.cpp:110` (`xv`, which exists only in e4dcf72); the 214-270
    lines cite `pcam_infer.cpp:268` for `a1` (the `a1` declaration in
    e4dcf72; line 238 in 8557d67); HLS 214-186 unrolls `CONV_U`,
    `CONV_BIAS` and `CONV_REQ` with factor 4 in
    `conv3x3_requant<3, 16, 96, 96, 32, 4>` (log 212, 224, 226) and factor
    1 in conv2-5 (log 156-210).
  - **Prediction provenance:** the ladder 11 prediction was committed in
    e4dcf72 (2026-11-29 23:50:08), before the csim session (23:50:41,
    csim log 8) and csynth (vitis_hls started 2026-11-30 00:09:15, synth
    log 30), so it is verifiable from the repo.
- **Directives applied:** HLS 200-1465 lists the four run 09 cfg
  directives at synth log 96-102 (cfg 19, 18, 16, 17); the csim log has
  the same lines (96-102). No error or critical warning. conv1:
  `CONV_IC` unrolled completely (HLS 214-359/214-186, log 214-216), its
  pipeline directive removed (HLS 214-189, log 218), `CONV_COL`
  auto-pipelined (HLS 214-376, log 250), as in run 09.
- **Bit-exact (C-level):** csim in release mode (csim log 116-117)
  printed `PASS: 1024/1024 tiles bit-exact against the golden model` and
  `CSim done with 0 errors` (csim log 189, 191); csim 1105.26 s (log
  195), vitis-run total 0h 18m 31s (log 203). This covers the e4dcf72 C
  model. RTL generated, not co-simulated (D3).
- **Run status: csynth converged; export skipped by policy.**
  `Finished Command csynth_design CPU user time: 552 seconds. CPU system
  time: 45 seconds. Elapsed time: 683.609 seconds` (log 1801), after HLS
  200-790 / 200-789 (log 1799-1800). `export_design -flow none -format xo`
  started (log 1802-1803); the watchdog then killed the tree:
  `WATCHDOG: csynth_design finished at 2026-11-30T00:21:05 (11.7 min);
  export skipped by policy, killing PID 8420 tree`
  (`run11_oc_conv1_watchdog.txt`). No .xo. `pcam_infer_csynth.rpt`
  header: `Date: Mon Nov 30 00:20:29 2026`.
- **Cycles/tile:** `TILE_LOOP` iteration latency 1,103,506
  (`run11_oc_conv1_pcam_infer_csynth.rpt` line 74; `Pipelined no`).
  - Vs run 09 (752,946): +350,560 (+46.56%); 0.682x. Arithmetic only,
    not a design-point figure: 30.07 MAC/cycle, 28.59x vs 00, 271.86
    tiles/s at 300 MHz. Speedup: **n/a (invalid run).**
- **Per-layer results** (module latency
  `run11_oc_conv1_pcam_infer_csynth.rpt` instance table; conv1 loop nest
  from its `_s` rpt lines 49-50 and `Pipeline_CONV_COL` rpt line 44):

  | Module | Run 09 | Run 11 | Δ | Where (measured) |
  |---|---|---|---|---|
  | conv1 `_s` | 173,825 | 524,385 | +350,560 | `CONV_OC` trip 16 -> 4, iteration 10,864 -> 131,096; `CONV_ROW` 113 -> 1,365 (pipeline instance 1,361 + 4); `CONV_COL` II 1 -> **14**, Depth 14 -> **30** (log 868; run 09 log 778); per-OC overhead 16 -> 56 |
  | conv2 / conv3 `_s` | 103,745 / 72,321 | same | 0 | `CONV_COL` II 1, Depth 15 / 14 (log 989, 1199), as run 09 |
  | conv4 / conv5 `_s` | 204,545 / 103,425 | same | 0 | `CONV_IC` Depth 10 / 11 (log 1330, 1450), as run 09 |
  | load, pools 1-4, GAP, FC | 27,725; 36,875 / 18,442 / 9,225 / 2,312; 136; 133 | same | 0 | pools Depth 12 / 10 / 9 / 8 (log 894, 1024, 1236, 1356) |

  - Non-conv1 total 579,121 = run 09 (752,946 - 173,825 = 1,103,506 -
    524,385). conv1 is 47.52% of the tile at 7.59 MAC/cycle (run 09
    22.90).
  - conv1 `_s` = 4 x 131,096 + 1; 131,096 = 96 x 1,365 + 56.
- **Why it is invalid: the `x0p` partition was not inferred (measured).**
  - HLS 200-885 in `conv3x3_requant_3_16_96_96_32_4_Pipeline_CONV_COL`:
    `Unable to schedule 'load' operation 8 bit ('xv', pcam_infer.cpp:110)
    on array 'x0p' due to limited memory ports` at II = 1, 2, 3, 4, 11 and
    13 (synth log 856, 858, 860, 862, 864, 866), then HLS 200-1470
    `Target II = NA, Final II = 14, Depth = 30, loop 'CONV_COL'` (log
    868).
  - The HLS 214-270 / 214-248 list (log 296-364) contains no `x0p` entry.
    It does contain `a1`..`a4` (cyclic 2 d2), `a5`, `c4w`/`c5w`, `p1p`..
    `p4p`, all as in run 09. Run 09 inferred, for `x0p`, complete d1
    (run 09 log 314), cyclic 3 d3 (316), cyclic 3 d2 (318), applied at
    log 320.
  - Memory section (`run11_oc_conv1_pcam_infer_csynth.rpt` line 1226):
    `x0p_U` (`x0p_RAM_AUTO_1R1W`), **1 bank x 28,812 words** (= 3 x 98 x
    98), 8 bits, 14 BRAM_18K. Run 09: 27 banks
    (`p_ZZ10pcam_inferE3x0p_*_U`) x 1,089 words, 1 BRAM_18K each (run 09
    rpt lines 1226-1252). The RTL RAM (`pcam_infer_x0p_RAM_AUTO_1R1W.v`)
    has port 0 read/write and port 1 read-only.
  - The conv1 `Pipeline_CONV_COL` interface has only `x0p_address0` and
    `x0p_address1` (rpt lines 801, 804); run 09's had 27 `address0` ports,
    one per bank. One `CONV_COL` iteration reads the full 3 x 3 x 3 window
    = 27 `x0p` loads, so 27 loads / 2 ports = 13.5 -> **II 14**.
  - **Why the inference was lost is not reported by the tool.**
    INFERENCE: the added `CONV_U` nest (the `xv` load now feeds an inner
    unrolled loop instead of a single MAC) changed what the automatic
    partitioner saw; this is not demonstrated.
  - **The committed fallback did not name the actual cause.** Ladder 11's
    fallback for a Final II != 1 was "an explicit `a1` partition". The
    measured limit is `x0p`; no 200-885 names `a1`.
  - **Latent `a1` write-port limit (INFERENCE, masked by II 14).** The four
    copies write `out[oc0 * 4 + u][y][x]` for u = 0..3 in the same
    iteration. `a1` is cyclic 2 on dim 2 (the row, log 296 / 364), so all
    four writes go to the same row-parity bank; each bank (`a1_U`,
    `a1_82_U`, 2 x 73,728 words, rpt lines 151-152) has one write port
    (`a1_we0`, `a1_82_we0` only, Pipeline rpt interface). Four writes per
    iteration to one write port would force II >= 4 even with `x0p`
    partitioned. The tool reports no 200-885 on `a1`, because II was
    already 14 by then.
- **Weights hoisted (measured).** The conv1 `_s` rpt has 108 `c1w_load_*`
  registers (line 300 on) plus 4 each of `c1b_load*`, `c1m_load*`,
  `c1s_load*` (lines 288-299); the `Pipeline_CONV_COL` module takes them
  as `ap_none` scalars. 108 = 4 OC x 27 weights. Per-OC overhead outside
  the row loop is 56 cycles (131,096 - 96 x 1,365) vs 16 in run 09; 56 =
  108 / 2 + 2 is consistent with loading 108 weights over the 2 ports of
  `c1w` (INFERENCE on the +2).
- **The four MAC copies were built (measured).** conv1
  `Pipeline_CONV_COL` DSP 72 (rpt line 64; 60 DSP + 12 in instances) vs
  15 in run 09 (`run09_icperlayer_..._Pipeline_CONV_COL_csynth.rpt` line
  64). conv1 `_s` total DSP 72 vs 15.
- **Memory binding** (Memory section, Total line 1228): BRAM_18K in
  memories 463 -> 450 (-13, all `x0p`: 27 -> 14); banks 1,102 -> 1,076;
  words 521,547 -> 520,956 (-591 = 27 x 1,089 - 28,812). `a1` unchanged
  (2 banks x 73,728 words, 36 BRAM_18K each). URAM 0.
- **Resources** (`run11_oc_conv1_pcam_infer_csynth.rpt` line 95):

  | Resource | Run 09 | Run 11 | Δ |
  |---|---|---|---|
  | DSP | 423 | 481 | +58 (+13.71%) |
  | BRAM_18K | 493 | 480 | -13 |
  | LUT | 212,057 | 216,855 | +4,798 (+2.26%) |
  | FF | 321,720 | 325,816 | +4,096 (+1.27%) |
  | URAM | 0 | 0 | 0 |

  - Utilisation: LUT 16.6%, FF 12.5%, BRAM_18K 11.9%, DSP 5.3%, URAM 0.0%
    of the device. `Utilization SLR (%)` (line 99): BRAM 35, DSP 15, FF
    37, LUT 49, URAM 0 (run 09: 36 / 14 / 37 / 48 / 0).
  - By instance (instance resource table): conv1 `_s` DSP 15 -> 72, FF
    2,761 -> 7,373, LUT 6,082 -> 12,222; `LOAD_TILE` DSP 0 -> 1, FF 21,498
    -> 20,982, LUT 3,591 -> 3,175; every other instance unchanged.
    Multiplexer LUT 42,744 -> 41,818 (-926). LUT +4,798 = +6,140 - 416 -
    926; FF +4,096 = +4,612 - 516. DSP +58 = conv1 +57, `LOAD_TILE` +1.
- **Predictions vs actual** (ladder item 11, committed in e4dcf72):

  | Quantity | Predicted | Actual | Result |
  |---|---|---|---|
  | conv1 `CONV_COL` II / Depth | 1 / ~14-16 | 14 / 30 | **miss; invalid-run rule** |
  | conv1 `_s` | 43,617 (43,457-44,001); stop outside 43,400-44,600 | 524,385 | **miss; stop threshold tripped** |
  | `TILE_LOOP` | 622,738 (622,578-623,122); stop outside 622,000-624,000, > 690,000 = mechanism failed | 1,103,506 | **miss; stop threshold tripped (> 690,000)** |
  | conv2-5 | unchanged (stop if > 1%) | unchanged | **hit** |
  | LUT | ~221.5k (219-225k); stop < 215k or > 235k | 216,855 | below range; inside stop band |
  | FF | ~328k | 325,816 | about as predicted |
  | DSP | ~480 (468-484); stop outside 460-495 | 481 | **hit** |
  | BRAM_18K | 493-497; stop outside 490-500 | 480 | **miss; stop threshold tripped** (`x0p` 27 -> 14) |
  | Multiplexer LUT | +0.3-1.0k | -926 | miss |
  | `a1` banks | 8 if inferred | 2 | not inferred |
  | Performance (3) | ~237-245k; stop > 300k | 234,013 | below range; inside stop band |
  | Top-level Fmax estimate | 2.808 ns | 2.808 ns | **hit** |
  | New HLS 200-871 module | none (stop if any) | `LOAD_TILE` (new) | **miss; stop threshold tripped** |
  | csim | 1024/1024 | 1024/1024 | **hit** |
  | Kill: Performance (3) > 1M; conv1 scheduling > 900 s; 60 min | not triggered | 234,013; 5.838 s elapsed / 1 s CPU (log 870); 11.7 min | not triggered |
  | Exchange rate vs run 09 | LUT ~21% per 1x, DSP 51-64% per 1x | n/a (invalid run) | n/a |

  - The invalid-run rule governs; the other trips follow from it (cycles,
    conv1 `_s`, BRAM_18K) or from the same unpartitioned `x0p` (new
    `LOAD_TILE` 200-871, below).
- **Exchange rate (standing rule 3): n/a (invalid run).**
- **Timing:** top-level estimate 2.808 ns (rpt line 23), Fmax 356.13 MHz
  (HLS 200-789, log 1800). **Not timing-closed.** HLS 200-790 `All loop
  constraints were NOT satisfied` (log 1799). HLS 200-871 lists four
  modules (run 09: four), but the set changed:
  - Unchanged from run 09: FC weight load `VITIS_LOOP_304_21_..` 2.808 ns
    (log 632), conv2 `Pipeline_CONV_COL` 2.643 ns (log 990), conv3
    `Pipeline_CONV_COL` 2.466 ns (log 1200).
  - **New:** `LOAD_TILE_VITIS_LOOP_343_30_VITIS_LOOP_344_31` 2.692 ns (log
    776); HLS 200-1016 path `add_ln345_3` -> `mul_ln344` on a DSP (log
    778-780), the `x0p` store address. INFERENCE: with `x0p` one flat bank
    the store needs a full address multiply (the +1 DSP), where run 09's
    27-bank layout did not.
  - **Gone:** conv1 `Pipeline_CONV_COL` (run 09 2.553 ns); now 2.410 ns
    (its rpt line 23), under the 2.431 ns budget.
- **Synthesis cost:** csynth_design 683.609 s elapsed vs 552 s user + 45 s
  system CPU (log 1801); run 09 1905.5 s / 853 + 47 s; run 10 665.8 s.
  Peak `current allocated memory` 1.907 GB (log 1796). Scheduling,
  elapsed / CPU user: conv1 `CONV_COL` 5.838 s / 1 s (log 870), conv2
  `CONV_COL` 43.234 s / 36 s (log 1000), conv3 `CONV_COL` 241.019 s /
  222 s (log 1212), conv4 `CONV_IC` 87.302 s / 79 s (log 1332), conv5
  `CONV_IC` 62.155 s / 56 s (log 1452).
- **Warnings (from `run11_oc_conv1_synth.log`):** 0 critical warnings, 46
  warnings (run 09: 40).

  | ID | Run 09 | Run 11 | Kind |
  |---|---|---|---|
  | HLS 200-885 | 10 | **16** | 10 gmem (LOAD_PARAMS, log 670-744) + **6 `x0p` memory ports in conv1 `CONV_COL`** (log 856-866) |
  | HLS 200-871 | 4 | 4 | clock estimate over budget; set changed (see Timing) |
  | HLS 200-1016 | 4 | 4 | critical-path report, one per 200-871 |
  | HLS 214-189 | 3 | 3 | pipeline directive on `CONV_IC` removed (conv1-3) |
  | HLS 200-960 | 1 | 1 | cannot flatten `FC_OC` (log 512) |
  | HLS 200-1995 (WARNING) | 1 | 1 | Performance (3) 234,013 instructions (log 142; design-size rpt line 27) |
  | SYN 201-103 | 12 | 12 | name legalization |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init |

- **Zero-border re-check** (done on the run 11 RTL anyway). Checked in
  the workspace (`hls/syn/verilog/`, 90 files; not archived,
  gitignored).
  - (a) `run11_oc_conv1_csynth_design_size.rpt` lines 41-45: all five
    `zero_border<...>` instances (`pcam_infer.cpp:169`) have 148
    instructions at Compile/Link and nothing later. No RTL file mentions
    `zero_border`, `ZB_` or `ZERO_BORDER`.
  - (b) In `pcam_infer.v`, the `.we0` of every padded-buffer RAM instance
    is driven only by: `x0p` (**1 instance**)
    `LOAD_TILE_VITIS_LOOP_343_30_..` or `1'b0`; `p1p` (144) `POOL_COL` or
    `1'b0`; `p2p` (288) `POOL_COL1` or `1'b0`; `p3p` (144) `POOL_COL2` or
    `1'b0`; `p4p` (144) `POOL_COL3` or `1'b0`. No `we1`.
  - (c) `pcam_infer_x0p_RAM_AUTO_1R1W.v` loads via `$readmemh` from an
    all-zero `.dat` with **28,812 entries** (= `AddressRange`);
    `pcam_infer_p_ZZ10pcam_inferE3{p1p,p2p,p3p,p4p}_0_0_0_RAM_AUTO_1R1W.v`
    from all-zero `.dat` files with 289 / 81 / 100 / 36 entries.
  - **Pass.** Same mechanism as run 09; only the `x0p` layout differs (1
    bank instead of 27 x 1,089). The run 08 hardware caveat still applies.
- **Status:** invalid run, not a design point; not carried forward. Rerun
  as 11b (`pcam_11b_oc_conv1_part`): same source, run 11 cfg plus explicit
  `x0p` and `a1` `array_partition` lines (ladder item 11b).

## Run 11b notes (`pcam_11b_oc_conv1_part`, 2026-11-30)

- **Design point (one change under D1; agent's reading per user A2,
  2026-11-30).** New best design (622,738 cycles/tile, 50.66x) and the
  parent for any later run. Both questions below are resolved: (a) by A2
  (the agent's call, ONE change; reasoning in the Flow section, D1), (b)
  by A3 (Flow, standing rule 4), which 11b satisfies retroactively (fix
  and reason committed in 871f12c at 00:34:50, before csim 00:35:09 and
  csynth 00:52:57).
- *Historical:* 11b was logged as PROVISIONAL until A2/A3. It had been
  launched without user approval of either point; the numbers below were
  measured then and are unchanged. The original open questions:
  - (a) **D1:** does conv1 `OC_UNROLL=4` plus the `a1` dim-1 split count
    as one change? Vs run 09, 11b changes conv1's OC parallelism (source
    e4dcf72) and `a1`'s layout (cyclic 4 d1 + cyclic 2 d2, 8 banks; run 09
    inferred cyclic 2 d2 only, 2 banks). The three `x0p` lines restore run
    09's inferred layout (measured below: same 214-248 text, same 27 banks
    x 1,089 words), so `x0p` has no net change vs run 09. The ladder 11b
    item records the one-change reading as the agent's, not the user's.
  - (b) **Fallback scope:** run 11's committed fallback for a Final II !=
    1 named only an explicit `a1` partition. 11b also adds the `x0p` lines
    (the measured run 11 cause). Whether a rerun may go beyond the
    committed fallback without asking was not put to the user.
  - (Until A2/A3 the row was not counted as a design point and was not the
    parent of any later run; both are now answered.)
- **Valid run (none of the committed invalid-run conditions):** all five
  lines have an HLS 200-1465; `x0p` 214-248 is complete d1 + cyclic 3 d2 +
  cyclic 3 d3; conv1 `CONV_COL` Final II = 1; no HLS 200-885 on `x0p` or
  `a1`. **Not timing-closed** (HLS 200-871 present; standing rule 2).
  ~~**No .xo** (export skipped by policy; standing rule 1).~~
  *Update 2026-11-30:* the `.xo` was exported afterwards by the package
  step alone (no re-synthesis); see Hardware handoff, "Run 11b `.xo`
  provenance".
- **Sources:** `run11b_oc_conv1_part_synth.log` (v++ console capture,
  1,805 lines, ends at log 1805 `Exporting RTL as a Vivado IP`),
  `run11b_oc_conv1_part_csim.log` (vitis-run console capture, 213 lines),
  `run11b_oc_conv1_part_watchdog.txt`,
  `run11b_oc_conv1_part_pcam_infer_csynth.rpt`,
  `run11b_oc_conv1_part_csynth.rpt`,
  `run11b_oc_conv1_part_csynth_design_size.rpt`, and the conv1 `_s` and
  `Pipeline_CONV_COL` rpts
  (`run11b_oc_conv1_part_conv3x3_requant_3_16_96_96_32_4_{s,Pipeline_CONV_COL}_csynth.rpt`;
  conv1 is the only conv module whose latency changed). **No verbose
  schedule is archived;** these notes cite none. Log line numbers follow
  Python `splitlines()`, as before. Baseline: run 09
  (`run09_icperlayer_*`).
- **Change:** source e4dcf72, unchanged from run 11 (`OC_UNROLL` template
  argument; call sites conv1 = 4, conv2-5 = 1; see run 11 notes). The cfg
  is run 11's (= run 09's) plus five lines, cfg lines 20-24:
  `x0p` complete dim 1, cyclic 3 dim 2, cyclic 3 dim 3; `a1` cyclic 4 dim
  1, cyclic 2 dim 2. Neither the cfg nor `phase2_hls/src/` differs from
  commit 871f12c (`git diff 871f12c` on both is empty).
  - Evidence that csynth read e4dcf72: HLS 214-186 unrolls `CONV_U`,
    `CONV_BIAS` and `CONV_REQ` with factor 4 in
    `conv3x3_requant<3, 16, 96, 96, 32, 4>` (log 222, 234, 236) and
    factor 1 in conv2-5 (log 166-220).
  - **Prediction provenance:** the ladder 11b prediction, invalid-run
    conditions and stop rules were committed in 871f12c (2026-11-30
    00:34:50), before the csim session (00:35:09, csim log 30) and
    csynth (vitis_hls started 00:52:57, synth log 30; v++ summary 00:52:55,
    log 8). Verifiable from the repo.
- **Directives applied:** HLS 200-1465 lists the five new lines at synth
  log 96, 98, 100, 102, 104 (cfg 20, 21, 22, 23, 24) and the four run 09
  directives at log 106-112 (cfg 19, 18, 16, 17); the csim log has the
  same lines (96-112). No error or critical warning.
  - HLS 214-248 `Applying array_partition to '_ZZ10pcam_inferE3x0p':
    Complete partitioning on dimension 1. Cyclic partitioning with factor
    3 on dimension 2. Cyclic partitioning with factor 3 on dimension 3.`
    (log 260), the same partition run 09 inferred (run 09 log 314-320).
  - HLS 214-248 `Applying array_partition to '_ZZ10pcam_inferE2a1':
    Cyclic partitioning with factor 4 on dimension 1. Cyclic partitioning
    with factor 2 on dimension 2.` (log 262). No 214-270 inference names
    `a1` (log 310-354 list `a2`..`a5`, `c4w`, `c5w`, `p1p`..`p4p`, as in
    run 09).
  - conv1: `CONV_IC` unrolled completely (HLS 214-359/214-186, log
    224-226), its pipeline directive removed (HLS 214-189, log 228),
    `CONV_COL` auto-pipelined (HLS 214-376, log 264), as in runs 09 and 11.
- **Bit-exact (C-level): 32,768/32,768 test tiles — the full test split
  (overnight Task A, 2026-11-30 04:39-05:11).** Every tile's kernel score
  equals `test_golden_scores.i32` exactly; 32,768 tiles actually compared
  (counted from 256 shard logs, each with `compared : 128 tiles` and
  `PASS: 128/128`; recounted independently; 0 FAIL/ERROR lines). Archives:
  `run11b_full32768_summary.txt` (`RESULT : PASS: 32768/32768 tiles
  bit-exact against the golden model`), `run11b_full32768_shards.log`.
  - *What was run:* the 11b C source (`pcam_infer.cpp` SHA-256
    8F8F67F1…297E = e4dcf72 = the 11b `.xo` embedded source) with
    `tb_top.cpp` at 390715a (SHA-256 9458A231…5B30), compiled natively by
    `build_native.bat` — MinGW g++ 8.3.0 shipped with Vitis HLS 2023.2 ~~(the
    csim compiler)~~ *(correction 2026-11-30: not the csim compiler; csim
    uses MSYS2 g++ 6.2.0 — run 12 notes, Bit-exact)*, `g++ -O2 -std=c++14 -static -I<Vitis_HLS>/include
    -Isrc -I../artifacts/weights src/pcam_infer.cpp tb/tb_top.cpp`
    (exe SHA-256 1D444997…AE6E) — run by `scripts/run_full_split.ps1` as
    256 independent shards of 128 tiles (`tb_native.exe 128 <art>
    <first>`), 22 in parallel. Each shard is one `pcam_infer(..., 128)`
    call; the kernel has no cross-call state in C (weights reloaded and
    borders zeroed per call), so the shard boundary hides nothing a single
    32,768-tile call would test.
  - *Why native, not vitis-run csim:* the native build runs at csim speed
    (~0.92 s/tile), so the 7.5 h single-process estimate stood. Diagnosis
    (390715a): `ap_int` arithmetic in the 2023.2 csim headers costs ~27 ns
    per MAC under g++ 8.3.0 -O2 vs ~0.3 ns for native `int` (microbench:
    33.5M MACs 0.914 s vs 0.010 s); `-O3 -march=native` and `-DNDEBUG`
    change nothing; the process is compute-bound (user CPU 3.22 s of
    3.69 s wall). Not fixable by flags without changing the code under
    test, so the fix was parallelism, not a different build.
  - *Scope:* C-level only. RTL not co-simulated (D3: cosim once on the
    final design); hardware not run. Pre-synthesis gate (rule): csim
    1024/1024 via vitis-run (csim log 199, 201; csim_design 1058.55 s).
- **Run status: csynth converged; export skipped by policy.**
  `Finished Command csynth_design CPU user time: 568 seconds. CPU system
  time: 42 seconds. Elapsed time: 693.177 seconds` (log 1803), after HLS
  200-790 / 200-789 (log 1801-1802). `export_design -flow none -format xo`
  started (log 1804-1805); the watchdog then killed the tree:
  `WATCHDOG: csynth_design finished at 2026-11-30T01:05:07 (12.0 min);
  export skipped by policy, killing PID 51144 tree`
  (`run11b_oc_conv1_part_watchdog.txt`). No .xo in the component.
  *(Update 2026-11-30: true at the time of this run; the `.xo` was
  exported later from this synthesis by the package step — Hardware
  handoff, "Run 11b `.xo` provenance".)*
  `pcam_infer_csynth.rpt` header: `Date: Mon Nov 30 01:04:22 2026`.
- **Cycles/tile:** `TILE_LOOP` iteration latency 622,738
  (`run11b_oc_conv1_part_pcam_infer_csynth.rpt` line 74; `Pipelined no`).
  - Vs run 09 (752,946): -130,208 (-17.29%); **1.209x**.
  - 53.28 MAC/cycle; **50.66x vs 00**; 481.74 tiles/s at 300 MHz
    (**not timing-closed**: assumes an undemonstrated 300 MHz clock).
  - Vs run 11 (invalid): -480,768.
- **Per-layer results** (module latency
  `run11b_oc_conv1_part_pcam_infer_csynth.rpt` instance table lines
  41-66; conv1 loop nest from its `_s` rpt lines 49-50 and
  `Pipeline_CONV_COL` rpt line 44):

  | Module | Run 09 | Run 11b | Δ | Where (measured) |
  |---|---|---|---|---|
  | conv1 `_s` | 173,825 | 43,617 | -130,208 | `CONV_OC` trip 16 -> 4, iteration 10,864 -> 10,904; `CONV_ROW` 113 x 96 = 10,848 (unchanged; pipeline instance 110); `CONV_COL` II 1, Depth 14 (log 859; run 09 log 778) |
  | conv2 / conv3 `_s` | 103,745 / 72,321 | same | 0 | `CONV_COL` II 1, Depth 15 / 14 (log 989, 1199), as run 09 |
  | conv4 / conv5 `_s` | 204,545 / 103,425 | same | 0 | `CONV_IC` Depth 10 / 11 (log 1330, 1450), as run 09 |
  | `LOAD_TILE` | 27,725 | same | 0 | Depth 77 (log 784) |
  | pools 1-4, GAP, FC | 36,875 / 18,442 / 9,225 / 2,312; 136; 133 | same | 0 | pools Depth 12 / 10 / 9 / 8 (log 894, 1024, 1236, 1356) |

  - Non-conv1 total 579,121 = run 09 (622,738 - 43,617 = 752,946 -
    173,825).
  - conv1 `_s` = 4 x 10,904 + 1; 10,904 = 96 x 113 + 56. The per-OC
    overhead is 56 (run 09 16, run 11 56), paid 4 times instead of 16.
  - conv1 is 7.00% of the tile (run 09 23.09%) at 91.28 MAC/cycle (run 09
    22.90). conv4 (204,545) is now the largest module, 32.85% of the tile.
- **Memory layout (measured).**
  - `x0p`: 27 banks `p_ZZ10pcam_inferE3x0p_{0..2}_{0..2}_{0..2}_U` x
    1,089 words x 8 bits, 1 BRAM_18K each (rpt lines 1232-1258), = run 09
    (run 09 rpt lines 1226-1252). The conv1 `Pipeline_CONV_COL` interface
    has 27 `x0p_*_address0` ports (e.g.
    `run11b_oc_conv1_part_conv3x3_requant_3_16_96_96_32_4_Pipeline_CONV_COL_csynth.rpt`
    line 877), as in run 09; run 11
    had 2.
  - `a1`: 8 banks `p_ZZ10pcam_inferE2a1_{0..3}_{0,1}_U` x **18,432 words**
    x 8 bits, **9 BRAM_18K each, 72 total** (rpt lines 170-177; module
    `c3w_RAM_AUTO_1R1W`, shared geometry). Run 09: 2 banks x 73,728
    words, 36 BRAM_18K each, 72 total. Same capacity and BRAM, 4x the
    banks.
  - The conv1 `Pipeline_CONV_COL` interface has one `we0` per `a1` bank,
    8 in all (same Pipeline_CONV_COL rpt, lines 863-875, 960-972). The four copies write
    `out[oc0 * 4 + u][y][x]`; with cyclic 4 on dim 1, each `u` has its own
    dim-1 bank, which is consistent with the II = 1 result (the ladder
    11b rationale; not otherwise demonstrated).
  - Memory section Total (line 1260): BRAM_18K 463, words 521,547 (both =
    run 09), banks 1,108 (run 09 1,102: +6 = `a1` 2 -> 8). URAM 0.
- **The four MAC copies (measured).** conv1 `Pipeline_CONV_COL` DSP 72
  (rpt line 56: 60 in the DSP row; line 59: 12 in instances), vs 15 in run
  09, 72 in run 11. RTGEN for the module (synth log 1617-1622): 48
  `mac_muladd_8ns_8s_16s_17_4_1`, 12 `mac_muladd_8ns_8s_17s_18_4_1`, 48
  `mul_8ns_8s_16_1_1`, 4 `mul_32s_32s_64_2_1`. 48 + 12 + 48 = 108 = 4 OC
  x 27 multiplies per iteration. conv1 `_s` total DSP 72 (`_s` rpt line
  65/70).
- **Resources** (`run11b_oc_conv1_part_pcam_infer_csynth.rpt` line 95):

  | Resource | Run 09 | Run 11b | Δ |
  |---|---|---|---|
  | DSP | 423 | 480 | +57 (+13.48%) |
  | BRAM_18K | 493 | 493 | 0 |
  | LUT | 212,057 | 220,454 | +8,397 (+3.96%) |
  | FF | 321,720 | 326,610 | +4,890 (+1.52%) |
  | URAM | 0 | 0 | 0 |

  - Utilisation: LUT 16.9%, FF 12.5%, BRAM_18K 12.2%, DSP 5.3%, URAM 0.0%
    of the device. `Utilization SLR (%)` (line 99): BRAM 36, DSP 15, FF
    37, LUT 50, URAM 0 (run 09: 36 / 14 / 37 / 48 / 0).
  - By instance (instance resource table, lines 111-139): conv1 `_s` DSP
    15 -> 72, FF 2,761 -> 7,511, LUT 6,082 -> 14,039; pool1
    `POOL_C_POOL_ROW_POOL_COL` FF 795 -> 935, LUT 914 -> 1,051 (latency
    unchanged; INFERENCE: it now reads `a1` from 8 banks instead of 2);
    every other instance unchanged, including `LOAD_TILE` (DSP 0, FF
    21,498, LUT 3,591; run 11 had DSP 1). Summary rows (lines 88-93):
    Instance LUT 150,728 -> 158,822 (+8,094), Multiplexer 42,744 -> 43,047
    (+303), Expression / Memory / Register unchanged. LUT +8,397 = +7,957
    + 137 + 303; FF +4,890 = +4,750 + 140; DSP +57 = conv1 only.
- **Predictions vs actual** (ladder item 11b, committed in 871f12c):

  | Quantity | Predicted | Actual | Result |
  |---|---|---|---|
  | conv1 `CONV_COL` II / Depth | 1 / 14-16 | 1 / 14 (log 859) | **hit** |
  | conv1 `_s` | 43,617-44,769 (43,617 at Depth 14); stop outside 43,400-44,800 | 43,617 | **hit** (= the Depth-14 value) |
  | conv2-5 | = run 09; stop if any differs by > 1% | = run 09 | **hit** |
  | Non-conv1 total | 579,121 exactly | 579,121 | **hit** |
  | `TILE_LOOP` | 622,738-623,890 (to ~624,660 if pool1 gains 1 depth); stop outside 622,000-625,000 | 622,738 | **hit** (= the Depth-14 value) |
  | Speedup vs 00 | ~50.5-50.7x | 50.66x | **hit** |
  | MAC/cycle | ~53.2 | 53.28 | about as predicted |
  | BRAM_18K | 493 (491-497); stop outside 490-500 | 493 | **hit** |
  | LUT | ~217-223k; stop < 215k or > 235k | 220,454 | **hit** |
  | FF | ~322-332k | 326,610 | **hit** |
  | DSP | 481-493; stop outside 460-495 | 480 | **miss by 1 (below range); inside the stop band** |
  | Banks `x0p` / `a1` | 27 / 8 | 27 / 8 | **hit** |
  | Performance (3) | 234-245k; stop > 300k | 234,868 | **hit** |
  | `LOAD_TILE` cycles | = run 09; stop if not | 27,725 = run 09 | **hit** |
  | Top-level Fmax estimate | stop if != 2.808 ns | 2.808 ns | not tripped |
  | New HLS 200-871 module | stop if any | none | not tripped |
  | Zero-border re-check | stop if it fails | pass (below) | not tripped |
  | csim (stop rule added after commit 871f12c, review NIT) | 1024/1024 | 1024/1024 | not tripped |
  | Invalid-run conditions | none | none | not triggered |
  | Kill: Performance (3) > 1M; conv1 scheduling > 900 s; 60 min | not triggered | 234,868; 4.68 s elapsed / 1 s CPU (log 870); 12.0 min | not triggered |

  - **DSP miss (measured cause):** 480 = run 09's 423 + 57 (conv1 only).
    The prediction's 481 lower bound equals run 11's total, which
    included `LOAD_TILE`'s +1 DSP from the flat `x0p` address multiply
    (run 11 notes); with `x0p` partitioned again, `LOAD_TILE` is back to 0
    DSP (rpt line 121).
  - **No committed stop threshold tripped.**
- **Exchange rate (standing rule 3), vs run 09** (the last design point;
  run 10 was not carried forward, run 11 is invalid). Speedup ratio
  752,946 / 622,738 = 1.209x.
  - LUT 212,057 -> 220,454 (+3.96%): **18.9% LUT per 1x**.
  - DSP 423 -> 480 (+13.48%): **64.4% DSP per 1x**.
  - BRAM_18K 493 -> 493: **0 per 1x**.
  - For comparison: 06 -> 07 85.8% LUT / 69.8% DSP per 1x; 05 -> 06
    124.4% / 204.2%. 11b is cheaper than both on LUT (about 4.5x and 6.6x
    cheaper) and on DSP (5.4 and 139.8 points lower). The ladder 11
    prediction (e4dcf72) had been LUT ~21%, DSP 51-64% per 1x; 11b lands
    at 18.9% / 64.4%.
  - Run 09's own rate vs run 07 was negative (no cost; run 09 notes).
    Read literally, the earlier rule 3 wording compared each run with its
    predecessor's rate, so any positive rate would have been "worse" than
    a negative one. **Resolved by user decision A1 (2026-11-30):** the
    comparison rate is that of the most recent step with a positive LUT
    delta, currently 06 -> 07 (85.8% LUT per 1x). 11b at 18.9% is the
    cheapest positive-cost step in the ladder (vs 85.8% and 124.4%) and
    **does not trip rule 3**.
- **Timing:** top-level estimate 2.808 ns (rpt line 23), Fmax 356.13 MHz
  (HLS 200-789, log 1802). **Not timing-closed.** HLS 200-790 `All loop
  constraints were NOT satisfied` (log 1801). HLS 200-871 lists four
  modules, **the same set and estimates as run 09** (run 09 log 606, 779,
  909, 1119):
  - FC weight load `VITIS_LOOP_304_21_VITIS_LOOP_305_22` 2.808 ns (log
    642; run 09 `VITIS_LOOP_274_21_..`, renumbered by the source shift).
  - conv1 `Pipeline_CONV_COL` 2.553 ns (log 860; = run 09; run 11 2.410);
    HLS 200-1016 path (log 862-866): `x` store 0.387 ns, `add_ln89_4`
    0.706 ns, `mul_ln110` (15-bit, pcam_infer.cpp:110) 1.460 ns.
  - conv2 `Pipeline_CONV_COL` 2.643 ns (log 990), conv3
    `Pipeline_CONV_COL` 2.466 ns (log 1200).
  - Run 11's new `LOAD_TILE` entry (2.692 ns) is gone.
- **Synthesis cost:** csynth_design 693.177 s elapsed vs 568 s user + 42 s
  system CPU (log 1803); run 11 683.6 s, run 10 665.8 s, run 09 1905.5 s.
  Peak `current allocated memory` 1.932 GB (log 1798). Scheduling,
  elapsed / CPU user: conv1 `CONV_COL` 4.68 s / 1 s (log 870), conv2
  `CONV_COL` 49.9 s / 45 s (log 1000), conv3 `CONV_COL` 237.943 s / 222 s
  (log 1212), conv4 `CONV_IC` 89.752 s / 84 s (log 1332), conv5 `CONV_IC`
  63.784 s / 59 s (log 1452).
- **Warnings (from `run11b_oc_conv1_part_synth.log`):** 0 critical
  warnings, 40 warnings (run 09: 40; run 11: 46).

  | ID | Run 09 | Run 11b | Kind |
  |---|---|---|---|
  | HLS 200-885 | 10 | 10 | gmem bus requests in LOAD_PARAMS `VITIS_LOOP_309_24`..`313_28`, 2 each (log 680-754); **none on `x0p` or `a1`** |
  | HLS 200-871 | 4 | 4 | clock estimate over budget; same set as run 09 (see Timing) |
  | HLS 200-1016 | 4 | 4 | critical-path report, one per 200-871 |
  | HLS 214-189 | 3 | 3 | pipeline directive on `CONV_IC` removed (conv1-3; log 196, 212, 228) |
  | HLS 200-960 | 1 | 1 | cannot flatten `FC_OC` (log 522) |
  | HLS 200-1995 (WARNING) | 1 | 1 | Performance (3) 234,868 instructions (log 152; design-size rpt line 27) |
  | SYN 201-103 | 12 | 12 | name legalization |
  | RTGEN 206-101 | 5 | 5 | AXI reset and power-on register init |

- **Zero-border re-check** (required by the 11b stop list). Checked in the
  workspace (`hls/syn/verilog/`, 88 files; not archived, gitignored).
  - (a) `run11b_oc_conv1_part_csynth_design_size.rpt` lines 41-45: all
    five `zero_border<...>` instances (`pcam_infer.cpp:169`) have 148
    instructions at Compile/Link and nothing later. No RTL file mentions
    `zero_border`, `ZB_` or `ZERO_BORDER`.
  - (b) In `pcam_infer.v`, the `.we0` of every padded-buffer RAM instance
    is driven only by: `x0p` (**27 instances**)
    `LOAD_TILE_VITIS_LOOP_343_30_..` or `1'b0`; `p1p` (144) `POOL_COL` or
    `1'b0`; `p2p` (288) `POOL_COL1` or `1'b0`; `p3p` (144) `POOL_COL2` or
    `1'b0`; `p4p` (144) `POOL_COL3` or `1'b0`. No `we1`.
  - (c) `pcam_infer_p_ZZ10pcam_inferE3{x0p,p1p,p2p,p3p,p4p}_0_0_0_RAM_AUTO_1R1W.v`
    load via `$readmemh` from all-zero `.dat` files with **1,089** / 289 /
    81 / 100 / 36 entries (each = its `AddressRange`).
  - **Pass.** Same mechanism and layout as run 09. The run 08 hardware
    caveat still applies.
- **Status:** design point (one change under D1; agent's reading per user
  A2, 2026-11-30); valid by the committed invalid-run conditions, no stop
  threshold tripped, rule 3 not tripped (A1). New best design and parent
  for any later run; none is planned (user decision P1, 2026-11-30; see
  the run ladder). Provisional until A2/A3.

## Run 12 notes (`pcam_12_oc_conv2_part`, 2026-11-30) — last run of the O1 series

- **Instruction:** overnight instruction O1, Task B (operator-reported,
  2026-11-30): extend 11b's output-channel unroll to conv2, then conv3 if
  run 12's exchange rate justifies it, then conv4/5 or a higher factor;
  stop when the exchange rate against the last positive-cost run gets
  worse or LUT nears a level that makes v++ linking risky.
- **Change (one semantic change under D1):** conv2 output-channel
  parallelism, `OC_UNROLL=4` at the conv2 call site, together with the
  five `array_partition` lines that exist only to serve it — `p1p`
  restating the inferred input layout (pinned because run 11 lost exactly
  this inference on `x0p`), `a2` cyclic 4 on dim 1 so each of the four
  copies has its own write bank, and cyclic 2 on dim 2 restating the
  pool-driven split — exactly as 11b's five lines served conv1.
- **Order of record:** prediction + thresholds dd672ba (before any run 12
  file existed); source + component + cfg + snapshot 5b5ab64; csim
  05:14-05:30 (`PASS: 1024/1024 tiles bit-exact against the golden model`,
  `CSim done with 0 errors`, csim log 135-136; vitis-run 0h 15m 55s, log
  142 — this csim also compiled the shared `tb/weights_split.hpp`
  quote-include introduced in 1744321, confirming it resolves in the
  2023.2 csim flow); csynth 05:30-05:42, 675.708 s elapsed (log 2050);
  export skipped by policy (the watchdog killed the tree 15 s after
  `Finished Command csynth_design`; synthesis exit code 1 is that kill).
- **Machine state:** the operator said the laptop might be switched to
  the ASUS "Silent" power profile during the overnight runs; the actual
  profile was not recorded. It does not affect cycles or resources; csynth
  wall time (675.7 s vs 11b's 693.2 s) is not comparable across runs as a
  result.
- **Result vs prediction:**

  | Quantity | Predicted (dd672ba) | Measured | Source |
  |---|---|---|---|
  | `TILE_LOOP` | 546,658 (546,658-547,100) | **546,658** | csynth.rpt |
  | conv2 `_s` | 27,665 (to 28,049) | **27,665** | csynth.rpt; `CONV_OC` 8 x 3,458 + 1 |
  | conv2 `CONV_COL` | II 1, Depth 15-16 | II 1, Depth 15 | synth log 1234 |
  | other modules | = 11b | = 11b | csynth.rpt |
  | LUT | ~260k (252-271k) | 250,070 | csynth.rpt |
  | FF | ~354k (345-363k) | 340,897 | csynth.rpt |
  | DSP | ~755 (720-796) | 723 | csynth.rpt |
  | BRAM_18K | ~497 (495-501) | 497 | csynth.rpt |
  | URAM | 0 | 0 | csynth.rpt |
  | Performance (3) | 400-700k | 216,568 | synth log 162 |
  | `p1p` / `a2` banks | 144 x 289 / 8 x 9,216 | 144 x 289 / 8 x 9,216 | csynth.rpt |

  The cycle model (groups x (rows x row_cost + weights/2 + 2) + 1) was
  exact again. Resources came in at or below the low edge of the predicted
  ranges.
- **Exchange rate (rule 3 per A1, vs 11b, the most recent positive-LUT
  step):** speedup 622,738 / 546,658 = 1.1392x. LUT +13.43% -> **96.5%
  per 1x**; DSP +50.6% -> **363.8% per 1x**; FF 31.4% per 1x; BRAM_18K
  5.8% per 1x. Predicted ~130% LUT (104-163%): the measured rate is
  better than predicted but still about 5x worse than 11b's 18.9% (and
  worse than 06 -> 07's 85.8%). Mechanism: conv2 was 16.7% of the 11b
  tile, so 432 extra MACs buy 76,080 cycles (~176 cycles per extra MAC vs
  ~1,607 for conv1 in 11b).
- **Series decision (user's stop rule, applied as written):** the
  exchange rate against the last positive-cost run got worse, so the
  series stops after run 12. Runs 13 (conv3, predicted ~288% LUT per 1x,
  1,152-MAC body) and 14 (conv4/5, needs 576 weight banks; LUT predicted
  at or over the 97% boundary) are **not run**. LUT after run 12 is 57.5%
  of one SLR, well inside the 97% cautionary boundary, so the LUT arm of
  the stop rule did not fire; the exchange-rate arm did.
- **Status of run 12 vs 11b:** run 12 is the fastest design point
  (546,658 cycles, 57.71x vs 00; 548.8 tiles/s at 300 MHz if timing
  closed, which it is not). 11b remains the **shipping candidate** with an
  exported `.xo` and a full-split bit-exact result; run 12 has no `.xo`
  (no export on exploration runs) and is bit-exact only on the 1,024-tile
  csim gate. Whether to ship run 12 instead (one uncapped export plus a
  full-split run, roughly 1 h on this machine, INFERENCE from runs 09/11b
  and Task A) is the user's decision: it buys 1.139x per CU for +29.6k
  LUT and +243 DSP per CU, which also reduces how many CUs fit per SLR
  for multi-instance.
  - *Update 2026-11-30 (user decision):* the user made run 12 the
    shipping design ("Run 12 is now the shipping design"). Its `.xo` is
    exported and its full split is bit-exact (above); 11b becomes the
    first fallback. See Hardware handoff.
- **Zero-border RTL re-check:** pass. `x0p` 27, `p1p` 144, `p2p` 288,
  `p3p` 144, `p4p` 144 instances; every `we0` driven only by its producer
  (LOAD_TILE / POOL1-4) or 1'b0; no `we1`; `.dat` init all zero
  (`p1p` 289 entries per bank).
- **Bit-exact (C-level): 32,768/32,768 test tiles — the full test split
  (user instruction, 2026-11-30 16:34-17:06).** This replaces the earlier
  claim here, "csim 1,024/1,024", which was the pre-synthesis gate only.
  Every tile's kernel score equals `test_golden_scores.i32` exactly;
  32,768 tiles actually compared (256 shard logs, each with `compared :
  128 tiles` and `PASS: 128/128`; recounted independently from the shard
  logs: 32,768 compared, 256 passing shards, 0 FAIL/ERROR lines).
  Archives: `run12_full32768_summary.txt` (`RESULT : PASS: 32768/32768
  tiles bit-exact against the golden model`), `run12_full32768_shards.log`.
  11b's full-split result does not transfer to run 12 (different source);
  this is run 12's own.
  - *What was run:* the run 12 C source (`pcam_infer.cpp` SHA-256
    C4FD4BD3…8FB = 5b5ab64 = the run 12 `.xo` embedded source) with
    `tb_top.cpp` SHA-256 DFB7478A…A82B (1744321: shared
    `tb/weights_split.hpp`, SHA-256 946C96DD…34DA), compiled by
    `build_native.bat` with the same MinGW g++ 8.3.0 command line as the
    11b check (exe SHA-256 9C5D4EF7…2503); `scripts/run_full_split.ps1
    -Workers 22 -Shard 128 -Total 32768`, the same 256 x 128-tile shards
    as 11b. 32 min 08 s wall.
  - *Compiler (correction, applies to the 11b check too):* g++ 8.3.0 is
    **not** the csim compiler. `vitis-run` csim in 2023.2 builds with the
    MSYS2 g++ 6.2.0 at `<Vitis_HLS>/tps/win64/msys64/mingw64/bin`
    (component `csim/build/csim.mk`, `AP_GCC_PATH`; csim log "CSIM will
    launch GCC as the compiler"). Both compile the same deterministic
    integer C++; the 1,024-tile csim gate (g++ 6.2.0) and the full split
    (g++ 8.3.0) are therefore two compilers agreeing, not one.
  - *Scope:* C-level only. RTL not co-simulated (D3); hardware not run.

## Runs 13-28 notes (branch `dataflow13`) — short form

Full detail for every run below is in `reports/DATAFLOW_NOTES.md`; one-table overview in `reports/DESIGN_SUMMARY.md`.
Logs and reports are `reports/runNN_*`.

### Run 13 `pcam_13_dataflow` — did not finish
- **Changed:** array design replaced by a streamed one: every layer is a
  process passing one pixel (all channels) per stream element, with
  DATAFLOW over the ten processes.
- **Failed:** killed at the 60-min cap. HLS pipelined the pixel loop and
  fully unrolled the loops inside it (conv3: 18,432 MACs per iteration).
  This is the run 02 mechanism again.
- **Uncapped retry (2026-12-01):** still in code transformations after
  138 min (instructions peaked at 422,568). Memory reached 83.65 GB, the
  machine's commit limit, and froze other jobs, so it was stopped. No
  report: the design is too large for HLS to finish on this machine.

### Run 14 `pcam_14_flatconv` — does not fit
- **Changed:** each conv's inner loops flattened into one pipelined loop
  (`SC_STEP`), so there is nothing above it for HLS to unroll.
- **Improved:** synthesis in 4 min; all stages II=1; per-stage cycles
  within 3% of prediction (conv4 slowest, 39,949).
- **Failed:** LUT 179.6%. The byte-select helper `chan(v, c)` was not
  inlined, so `c` became a runtime port and each call a full-width
  shifter (2,171 LUT each). 992 of them were 88.6% of the LUT.

### Run 15 `pcam_15_inline` — tool failure
- **Changed:** `#pragma HLS INLINE` on the helpers.
- **Failed:** HLS front end out of memory (0.7 -> 60 GB in 81 s), twice.

### Run 16 `pcam_16_fixedsel` — tool failure
- **Changed:** helpers deleted; every byte position written as a constant
  in source; no pragma.
- **Failed:** same out-of-memory, so the pragma was not the cause.
  Synthesizing each stage alone showed the trigger: part-select writes
  (`x.range(..) = v`) inside the pool loop, at any channel count.

### Run 17 `pcam_17_poolcat` — fits
- **Changed:** pool output packed by shift-and-concatenate instead.
- **Improved:** LUT 2,342,018 -> 235,529 (18.1%); pool3 559,639 -> 3,743,
  conv4 333,959 -> 17,792. Not timing-closed (conv4/5 3.432 ns).

### Run 18 `pcam_18_cosim` — first cosim
- **Changed:** m_axi depths declared (cosim refuses to run without them).
  RTL unchanged.
- **Result:** RTL matches golden bit-exactly (2/2, 4/4 tiles). Measured
  interval 83,177 cycles/tile: the stages overlap (0.40x the 205,931
  stage sum) but not fully (2.08x conv4's 39,949).
- **Why not fully:** with depth-2 FIFOs, a stage that is blocked writing
  stalls its whole pipeline, so neighbours run in lockstep.

### Run 19 `pcam_19_fifo` — FIFO depths from auto-sizing
- **Changed:** five FIFO depths from cosim's FIFO-sizing pass (load->conv1
  1,001; pool1->conv2 3; pool2->conv3 41; pool3->conv4 14; pool4->conv5 3).
  +9 BRAM_18K (HLS estimate), +621 LUT. Timing unchanged.
- **Result:** RTL cosim 3/3 and 4/4 bit-exact. Measured interval **60,599 cycles/tile** (run 18: 83,177; conv4: 39,949).
- **Limit:** the load stage reads a whole tile before emitting any of
  it; a 1,001-entry FIFO covers only ~4K cycles of that, so conv1 and
  everything after it still wait ~24K cycles per tile. Auto-sizing ran
  on 2 tiles, too few to see this.

### Run 20 `pcam_20_fifo_tile` — load FIFO = one tile
- **Changed:** load->conv1 FIFO 1,001 -> 9,216 (one tile).
- **Result:** RTL cosim 3/3 and 4/4 bit-exact. Measured interval
  **39,952 cycles/tile**, conv4's own stage time (39,949) + 3: the
  overlap is now complete. 13.68x run 12, 0.66x run 19.
- **Channel monitor:** load->conv1 never write-blocked (peak 8,157 of
  9,216); conv4's input waits only during the first tile's fill.
- **Next limit:** conv4 itself. More speed needs more MACs per stage
  (unroll), not FIFO depth.
- **BRAM note:** HLS lists this FIFO as 1 BRAM_18K ("Vivado Default
  RAMs", not counted). 221,184 bits need at least 12, so the real total
  is ~209-214 BRAM_18K (5.2-5.3%). Same issue, smaller, in run 19.

### Run 21 `pcam_21_oc2_conv4` — conv4 output channels x2
- **Changed:** conv4 `OC_UNROLL` 1 -> 2 (source, one line). conv4 stage
  39,949 -> 19,981 cycles.
- **Result:** csim 1,024/1,024 and RTL cosim 3/3, 4/4 bit-exact.
  Measured interval **38,434 cycles/tile** = conv3's stage (38,425) + 9,
  as predicted. 1.04x run 20. conv4: DSP 87 -> 172, LUT 17.8K -> 32.0K.
  Est. Fmax unchanged (291.39 MHz).
- **Next limit:** conv3 (38,425), then conv1 (37,345), then the load
  stage (~36,870: 27,651 byte reads + 9,219 emits).

### Run 22 `pcam_22_oc2_conv3` — conv3 output channels x2
- **Changed:** conv3 `OC_UNROLL` 1 -> 2 (source, one line). conv3 stage
  38,425 -> 19,225 cycles.
- **Result:** csim 1,024/1,024 and RTL cosim 3/3, 4/4 bit-exact.
  Measured interval **37,345 cycles/tile** = conv1's stage exactly, as
  predicted. 1.03x run 21. conv3: DSP 167 -> 332, LUT 24.6K -> 43.6K.
  Est. Fmax unchanged (291.39 MHz).
- **Next limit:** conv1 (37,345), then the load stage (~36,870).

### Run 23 `pcam_23_oc8_conv1` — conv1 output channels x2
- **Changed:** conv1 `OC_UNROLL` 4 -> 8 (source, one line). conv1 stage
  37,345 -> 18,721 cycles.
- **Result:** csim 1,024/1,024 and RTL cosim 3/3, 4/4 bit-exact.
  Measured interval **36,872 cycles/tile** = the load stage, as
  predicted. 1.01x run 22. conv1: DSP 78 -> 154, LUT 10.5K -> 20.8K.
  Est. Fmax unchanged (291.39 MHz).
- **Next limit:** the load stage reads the tile one byte per cycle
  (27,651) before emitting it (9,219). Every conv is now <= 21,511.

### Run 24 `pcam_24_load8` — load stage reads 8 bytes per cycle
- **Changed:** the tile read loop is unrolled x8 and the tile buffer
  split cyclically by 8; HLS widens the 8 byte reads to one 64-bit
  access ("Widened" on `LS_READ_P`). Same addresses, byte order and
  layout.
- **Result:** csim 1,024/1,024 and RTL cosim 3/3, 4/4 bit-exact. Read
  loop 27,651 -> 3,532 cycles (II=1); load stage 36,870 -> 12,755.
  Measured interval **26,521 cycles/tile**: 1.39x run 23, 11,311.8
  tiles/s at 300 MHz. Est. Fmax unchanged (291.39 MHz).
- **Prediction missed:** expected 21.5-23K (conv5-bound). The interval
  is 5,010 above conv5's 21,511 and matches no single stage. The
  cosim logs carry no stall data, so the cause is not identified.
  Candidates: the FIFO depths (sized in run 19 when the load stage
  set a 60K pace) or m_axi read stalls in the cosim memory model.
- **First csynth attempt** crashed in clang (HLS 200-1715, 13 s); the
  unchanged component synthesized normally on retry. See
  `DATAFLOW_NOTES.md`.

### Run 25 `pcam_25_oc2_conv5` — conv5 output channels x2 (no gain)
- **Changed:** conv5 `OC_UNROLL` 1 -> 2 (source, one line). conv5
  stage 21,511 -> 10,759 in csynth.
- **Result:** csim 1,024/1,024 and RTL cosim 3/3, 4/4 bit-exact.
  Measured interval **26,510 cycles/tile**, 11 better than run 24.
  conv5: DSP 87 -> 172, LUT 18.3K -> 32.6K. Est. Fmax unchanged.
- **What it shows:** run 24's excess over the csynth stage times is
  not in conv5. The slowest csynth stage is now conv4 (19,981), and
  the interval sits 6,529 above it. The remaining candidates are the
  load stage's memory reads and FIFO coupling upstream of conv5.
  Kept as the base for run 26: conv5 would set the pace again once
  that excess is removed.

### Run 26 `pcam_26_wload8` — 8-byte weight reads (regression, reverted)
- **Changed:** `LOAD_CONV_W` became one flat loop over the same byte
  addresses, unrolled x8, to cut the per-call weight copy (134,445
  cycles) for single-tile latency.
- **Result (csynth only):** reads widened to 64 bits, but the 8 stores
  per iteration serialise. The arrays are banked by (kh, kw) (run 25
  storage report), but each unrolled copy's bank comes from `p % 9` at
  run time, so HLS cannot prove the 8 stores hit different banks
  (likely cause, not confirmed). conv1 copy 508 -> 128; conv3/4/5 II=8, latency
  unchanged; conv2 copy not pipelined, 4,684 -> 71,424. Total
  134,445 -> **200,801** cycles. LUT 296,669 -> 439,803 (33.7%), FF
  +67K, DSP +48 (index arithmetic and write muxes). csim 1,024/1,024
  bit-exact; Fmax est. unchanged.
- **Decision (user, 2026-12-02):** cosim stopped during the 3-tile run;
  source reverted to run 25 (SHA `4DAC0849…`). Keeping the weights
  on chip between calls remains the other way to cut this cost; it
  changes the kernel interface and host, so it needs a decision.

### Run 27 `pcam_27_fifo_x2` — pool1 -> conv2 FIFO from 4-tile sizing
- **Changed:** cfg only, `s_x2` depth 3 -> 49. A 4-tile FIFO-sizing
  cosim on run 25 (`reports/run27_fifosizing/`) found s_x2 the only
  undersized FIFO (it "blocks producer and consumer in pairs").
- **Result:** csim 1,024/1,024 and RTL cosim 3/3, 4/4 bit-exact.
  Measured interval **24,585 cycles/tile** (run 25: 26,510), 12,202.6
  tiles/s at 300 MHz. +233 LUT. Est. Fmax unchanged.
- **Remaining:** 4,604 above conv4's csynth stage time (19,981); FIFO
  depths are now all at or above the sizing tool's minimum.

### Run 28 `pcam_28_rd_outst64` — 64 outstanding m_axi reads
- **Found by:** the run 27 bus probe (`reports/run27_probe/`). Every
  read reached the bus as a single-beat request; with 16 outstanding
  and a 65-cycle latency they completed one per 4.44 cycles. The tile
  read took 15,346 cycles (csynth: 3,532), and the weight load ~612K
  (csynth: ~136K).
- **Changed:** cfg only, `num_read_outstanding=64` on the gmem bundle.
- **Result:** csim 1,024/1,024 and RTL cosim 3/3, 4/4 bit-exact.
  Measured interval **19,987 cycles/tile** = conv4's stage time + 6;
  15,009.8 tiles/s at 300 MHz (1.23x run 27). One-tile call **182,055
  cycles (≈607 µs)**, was 639,864. Resources unchanged (+2 LUT; m_axi
  BRAM unchanged at 30). Est. Fmax unchanged.
- **Now:** the design is compute-bound again: conv4 19,981, conv3
  19,225, conv2 18,865, conv1 18,721, load ~12.8K, conv5 10,759.

### Run 30 `pcam_30_fcload` — FC weight read not widened (hang fix attempt)
- **Found by:** run 27 on the card at 150 MHz with AIM counters
  (`DATAFLOW_NOTES.md`, "Run 27 counters-only relink at 150 MHz"): at
  `n_tiles = 0` the kernel read all 134,064 conv weight bytes (one beat
  each), then stopped with 5 reads of the FC weight load outstanding.
  The FC loop was the only widened `w_blob` access (16-byte, from
  0x20BB0, not 64 B aligned). Run 12 has the same widened loop and works,
  so this is a test of the widened read as cause, not a proven fix.
- **Changed:** source only, FC weight copy loop order (`ic` outer). Base
  run 27 (cfg unchanged) so the card result compares with the probed run
  27 build. `src/` first restored to the run 27/28 source (removing the
  run 29 pragma).
- **Result:** csim 1,024/1,024; RTL cosim 3/3, 4/4; full split
  32,768/32,768 (g++ 6.2.0), all bit-exact. FC read "Fail — Stride is
  incompatible" (not widened, no burst). Interval **24,585** (= run 27);
  one-call latency +814 cycles; FF -9,893, LUT -175; est. Fmax unchanged.
- **Next:** export `.xo`, OCT link as `link27c150` (150 MHz, counters),
  pc172 `n_tiles = 0` probe.
- **Hardware result (2026-12-12):** the fix works. link30c150 completes
  at `n_tiles = 0` and passes the full README section 5 sequence,
  32,768/32,768 bit-exact on every pass; median kernel exec 7,489.2
  tiles/s at 150 MHz. See Hardware handoff, "Status 2026-12-12".
  At 200 MHz (link30c200, no monitors): all pass, median kernel exec
  9,979.97 tiles/s.
  At 250 MHz (link30c250, no monitors): all pass, median kernel exec
  11,800.80 tiles/s (above the 10,000 tiles/s target).

### Cosim testbench fix (applies to runs 19-20)
- With fewer than 4 tiles, cosim failed after the testbench passed
  ("COSIM 212-360"): the wrapper copies the declared m_axi depth (4
  tiles) from buffers sized for n_tiles. `tb_top.cpp` now pads its
  buffers to 4 tiles; only n_tiles are run and compared.

## Hardware handoff (Phase 3, user decision D2, 2026-11-29, operator-reported)

- **Phase 3 starts in parallel with the ladder.**
- **What is copied:** only the `.xo` goes to the OCT build machine. The
  repo is not synced. `artifacts/vectors/test_tiles.bin` (864 MiB) is not
  copied; it is regenerated there with `data.py --dump-bin`.
- **Departure from CLAUDE.md §1.** CLAUDE.md §1 says "`artifacts/` is the
  only directory that crosses from the GPU box to the OCT build VM". D2
  departs from it: it makes
  `phase3_cloud/xo/<component>/pcam_infer.xo` a handoff. CLAUDE.md is not
  edited; whether to edit it is the user's call.
- **Reference copy for the regenerated tiles:** the local
  `artifacts/vectors/test_tiles.bin` is 905,969,664 B (864 MiB), mtime
  2026-10-28 18:43:37 -0400, SHA-256
  `3CE4BC8EBCCF2A881AC43017188AB08FD81157589A02F5AEAC324201317D9F57`
  (`certutil -hashfile ... SHA256`, 2026-11-30, read-only; the file was
  not modified or moved). The copy regenerated on the OCT side should
  match this byte for byte.
- **OPEN (D2 does not cover these):** how the OCT side gets:
  - the host program (`phase3_cloud/host/`);
  - `artifacts/weights/` (`w_blob` / `p_blob`);
  - the golden reference scores for the bit-exact hardware test.
  Also, `data.py --dump-bin` on the OCT side needs the PCam HDF5 files and
  the `pcam` environment there.
- **Shipping candidate: run 09** (`pcam_09_icperlayer`), not run 06. The
  user's reason: faster than run 07 at half the LUT. Run 06's `.xo` (run
  08 notes) is kept as the fallback.
  - **Update 2026-11-30 (A2, P1):** the shipping candidate becomes **run
    11b** (`pcam_11b_oc_conv1_part`, the new best design point) once its
    `.xo` is exported. ~~11b has no `.xo` yet (csynth only, standing rule
    1); run 09's `.xo` remains the shipping candidate until then.~~
  - **Update 2026-11-30 (11b exported):** run 11b's `.xo` now exists
    (provenance below). ~~**Shipping candidate: run 11b.** Fallback: run
    09's `.xo`. Second fallback: run 06's `.xo`.~~
  - **Update 2026-11-30 (user decision, run 12):** "Run 12 is now the
    shipping design." **Shipping design: run 12**
    (`pcam_12_oc_conv2_part`; provenance below). Fallbacks in order:
    run 11b, run 09, run 06. All four `.xo` files have the same kernel
    interface. The self-contained OCT handoff (files, checksums, link,
    host build, run sequence) is `phase3_cloud/README.md`.
  - **Update 2026-12-03 (user decision, run 28):** "ok lets export this
    run to get done on the OCT". **Shipping design: run 28**
    (`pcam_28_rd_outst64`; provenance below). Fallbacks in order: run 12,
    run 11b, run 09, run 06. All five `.xo` files have the same kernel
    interface. `phase3_cloud/README.md` and `phase3_cloud/xclbin/README.md`
    updated to point at run 28.
  - **Status 2026-12-08 (hardware, pc172):** run 28 (155 MHz) and run 27
    (224.7 MHz) both link but **hang on the card** (CU starts, never
    `ap_done`, even at `n_tiles = 0`). Run 12, the first fallback,
    linked at **278 MHz** (3 h 5 min, `.xclbin` SHA-256 `185614ed…db2269a6`)
    and **passes the full README section 5 sequence**: two cold-load
    full-split passes and 5 timed passes, all 32,768/32,768 bit-exact;
    both negative tests exit 1. Median kernel exec **533.16 tiles/s**,
    run_kernel total 530.90 tiles/s. Details and logs:
    `DATAFLOW_NOTES.md`, sections "Run 28 on the U280", "Run 27 — OCT
    v++ link" and "Run 12 — OCT v++ link". The shipping designation is
    unchanged pending a user decision.
  - **Status 2026-12-12 (hardware, pc172): run 30 works.** link30c150
    (run 30 `.xo` `89bb8b5b…7ebc`, 150 MHz, AIM/AM counters; routed WNS
    +0.016, WHS +0.006; `.xclbin` SHA-256 `aef8c8f1…86fd`, UUID
    `9e2ffc9e-2922-dab3-bd40-be058e2fb70b`) **passes the full README
    section 5 sequence**: two cold-load full-split passes and 1 warm-up
    + 5 timed passes, all 32,768/32,768 bit-exact; sweep n = 1/64/1024/8192
    all bit-exact; both negative tests fail as intended. Median kernel
    exec **7,489.2 tiles/s** (14.05× run 12), run_kernel total 7,068.4,
    pass wall 6,677.1. The `n_tiles = 0` probe completes in 331,392
    cycles with 0 reads outstanding, so the run 27 hang was the widened
    FC weight read. On-card ~19,989 cycles/tile (cosim interval 24,585).
    Details: `DATAFLOW_NOTES.md`, "Run 30 counters-only link at 150 MHz"
    and the pc172 sections after it. Raw logs on OCT in
    `/proj/.../pcam_oct/results_run30/` (not in the repo). Next:
    link30c200 (200 MHz, no monitors). The shipping designation is
    unchanged pending a user decision.
  - **Status 2026-12-12 (hardware, pc172): run 30 at 200 MHz.**
    link30c200 (same `.xo`, `--kernel_frequency 200`, no monitors;
    achieved 200 MHz, WNS +0.016, WHS +0.006, 0 failing; `.xclbin`
    SHA-256 `2021d6df…3e2a`, UUID `8eb667f2-c922-e286-b089-9494fe75a093`)
    **passes the full README section 5 sequence**: two cold-load
    full-split passes and 1 warm-up + 5 timed passes, all 32,768/32,768
    bit-exact; sweep all bit-exact; both negative tests fail as intended.
    Median kernel exec **9,979.97 tiles/s** (99.8% of the 10,000 tiles/s
    target; 18.72× run 12; 3.56× FP32 CPU; 7.84× int8 CPU; 0.205× GPU),
    run_kernel total 9,257.9, pass wall 8,624.3. Predicted ~9,985.
    Details: `DATAFLOW_NOTES.md`, "pc172, link30c200 README §5
    sequence". Raw logs on OCT in `/proj/.../results_run30c200/`. The
    shipping designation is unchanged pending a user decision.
  - **Status 2026-12-12 (hardware, pc172): run 30 at 250 MHz exceeds the
    target.** link30c250 (same `.xo`, `--kernel_frequency 250`, no
    monitors; achieved 250 MHz, 0 failing endpoints; link 3 h 29 min;
    `.xclbin` SHA-256 `b27bd0c8…525d`, UUID
    `2e49a57b-a4cf-b3e1-5b93-35ef456d57be`) **passes the full README
    section 5 sequence**: two cold-load full-split passes and 1 warm-up +
    5 timed passes, all 32,768/32,768 bit-exact; sweep all bit-exact;
    both negative tests fail as intended. Median kernel exec
    **11,800.80 tiles/s** (1.18× the 10,000 tiles/s target; 22.13× run
    12; 4.22× FP32 CPU; 9.27× int8 CPU; 0.243× GPU), run_kernel total
    10,827.8, pass wall 10,014.3. 21,185 cycles/tile on the card (20,040
    at 200 MHz). Details: `DATAFLOW_NOTES.md`, "pc172, link30c250 README
    §5 sequence". Raw logs on OCT in `/proj/.../results_run30c250/`. The
    shipping designation is unchanged pending a user decision.
  - **Status 2026-12-12 (hardware, two nodes): run 30 @250 MHz on two
    U280s.** pc170 (tiles 0-16,383) and pc171 (16,384-32,767), link30c250
    on each, timed runs started within 14 ms of each other. Every pass on
    both nodes bit-exact (fresh load + 1 warm-up + 5 timed each), so all
    32,768 tiles. Combined median kernel exec **23,589.7 tiles/s**
    (1.999× one card, 2.36× the target), run_kernel total 21,653.2, pass
    wall 20,013.2. Two host processes side by side, not one host driving
    two cards. Details: `DATAFLOW_NOTES.md`, "Two-node run".
- **Run 28 OCT v++ link (2026-12-03, operator-run, read from operator screenshots;
  the report files are in `/proj/octfpga-PG0/timtran/pcam_oct/link/` on OCT,
  not yet in the repo):**
  - Build machine `fpga-tools` (OCT build VM), Vitis 2023.2 at
    `/fpga/Xilinx/Vitis/2023.2`, XRT 2.16.204 (2023.2 branch), 8 cores,
    62 GB RAM. Platform `xilinx_u280_gen3x16_xdma_1_202211_1` confirmed
    by `platforminfo -l`. No card on the build machine (0 devices).
  - Command = `phase3_cloud/README.md` section 3.3 (`--kernel_frequency 300`,
    `link.cfg` unchanged: one CU, `m_axi_gmem` on HBM[0], SLR0). Total
    elapsed 6 h 57 min; 0 `ERROR` lines; `pcam_infer.xclbin` 56,512,216 B.
    Linked `.xo` SHA-256 = run 28's (`055510029...3dddd`, `link_hashes.txt`).
  - **Timing not met at 300 MHz; v++ scaled the kernel clock to 155 MHz**
    (`AUTO-FREQ-SCALING-04`; `xclbinutil --info`: `ulp_ucs_aclk_kernel_00`
    requested 300, achieved 155 MHz; `hbm_aclk` 450 MHz;
    `aclk_kernel_01` 500 MHz). Routed timing at the 300 MHz constraint:
    WNS -3.115 ns, TNS -200,273.969 ns, 238,303 of 1,210,873 endpoints
    failing; WHS +0.006 ns.
  - **Worst path** (`impl_1_hw_bb_locked_timing_summary_routed.rpt`
    line 2133): inside conv4 (`conv3x3_stream_64_64_12_12_16_2`,
    `SC_TILE_SC_ROW_SC_STEP` pipeline), from a pipeline control register
    (`icmp_ln242_reg_15013_pp0_iter16_reg`) to the clock enable of a `c4w`
    weight-bank output register (`p_ZZ10pcam_inferE3c4w_1_2_0_U/q1_reg[4]/CE`).
    Data path 6.071 ns: logic 0.534 ns, route 5.537 ns (91.2%), 4 logic
    levels. Reading (INFERENCE, one path seen): the pipeline's stall
    enable fans out to every weight bank's read register; the wire, not
    the logic, sets the clock.
  - **Post-route kernel utilization** (`impl_1_kernel_util_routed.rpt`):
    LUT 108,320 (9.16%), LUTAsMem 38,161, REG 135,457 (5.55%), BRAM 114
    (6.27%), URAM 0, DSP 2,021 (22.41%). HLS estimated LUT 296,904, FF
    475,295, BRAM 207, DSP 1,177. SLR0 (whole design incl. shell) CLB
    55.15%, LUT 32.04%; SLR0<->SLR1 SLLs 7,236 (31.41%). SLR0 is not
    full, so congestion is not the first suspect.
  - **Predicted at 155 MHz** (not measured on the card): 155e6 / 19,987 =
    7,755 tiles/s; one-tile call 182,055 cycles = 1.17 ms. Below the
    10,000 tiles/s target, which needs >= 199.9 MHz.
  - Host (`run_kernel_xrt.cpp`) compiled against XRT 2.16 with no source
    change; the link line needs `-luuid` (XRT headers reference
    `uuid_clear`). README and Makefile not yet updated.
  - No hardware run yet.
- **Link / implementation status (2026-11-30):**
  - No v++ link has been attempted anywhere, for any run.
  - No place-and-route data exists; every Fmax in this log is an HLS
    estimate.
  - This machine has no U280 platform installed:
    `C:\Xilinx\Vitis\2023.2\base_platforms` has only vck190 / vek280 /
    vmk180 / zcu102 / zcu104. The link must run on the OCT build machine.
- **Run 28 `.xo` provenance:**
  - Exported with
    `vitis-run --mode hls --package --config hls_config.cfg --work_dir pcam_28_rd_outst64`
    from the run 28 component directory: the package step only
    (`export_design -flow none`, log line 121), on the existing run 28
    synthesis; no re-synthesis. 2026-12-03 00:25:48 -> 00:41:20, 15 min
    30 s (the full split below ran at the same time). Archived log
    `phase2_hls/reports/run28_rd_outst64_export.log` (185 lines):
    `Generated output file pcam_28_rd_outst64/pcam_infer.xo` (line 173),
    `Finished Command export_design ... Elapsed time: 922.563 seconds`
    (line 175), `Total elapsed time: 0h 15m 30s` (line 183); exit code 0.
    No ERROR or CRITICAL WARNING lines.
  - Archived at `phase3_cloud/xo/pcam_28_rd_outst64/pcam_infer.xo`,
    10,078,136 B, SHA-256
    `055510029CDD0D9A2D78F7F897C74C954F96E1220583CD5BD2319D842CF3DDDD`
    (equal to the component's own copy). Gitignored (`*.xo`); not
    committed.
  - Embedded `cpu_sources/pcam_infer.cpp` SHA-256
    `4DAC0849F87E1A6D4C7309C1F4A47168F4F9C9F64807D6935EB1149D30847438`
    = `phase2_hls/src/pcam_infer.cpp` = the component's copy = the source
    the full split verified.
  - The packaged RTL instantiates the gmem m_axi adapter with
    `NUM_READ_OUTSTANDING(64)` (run 28's one change).
  - `kernel.xml` ports and args identical to run 12 (port, arg and
    control-protocol elements compared; the instance hierarchy differs,
    as expected): one `M_AXI_GMEM`, 512-bit, `w_blob` / `p_blob` /
    `tiles` / `scores` at 0x10 / 0x1C / 0x28 / 0x34; `S_AXI_CONTROL`
    range 0x48, `n_tiles` at 0x40; `ap_ctrl_chain`. `link.cfg` and the
    host apply unchanged.
  - **Full test split, C-level: PASS 32,768/32,768** (256 x 128 shards,
    18 workers, 00:26 -> 01:16, 50 min). Native build of the same
    `tb_top.cpp` / `pcam_infer.cpp` with the csim compiler (MSYS2 g++
    6.2.0, `build_native_csim.bat`); the MinGW g++ 8.3.0 build
    (`build_native.bat`) no longer compiles: its win32 thread model has
    no `std::mutex`, which `hls_stream.h` needs. Archived
    `phase2_hls/reports/run28_full32768_summary.txt` and
    `run28_full32768_shards.log`. RTL cosim 3/3 and 4/4 tiles (row 28).
  - Not timing-closed (HLS estimate 291.39 MHz vs 300 MHz target). No
    v++ link has been run; post-link Fmax unknown.
  - **Zero border:** produced by logic in `conv3x3_stream` (literal 0
    for taps outside the image); weights reloaded every call. No known
    dependence on bitstream-initialised memory; the fresh-load hardware
    test is kept as the check (`phase3_cloud/README.md` section 5).
- **Run 12 `.xo` provenance:**
  - Exported with
    `vitis-run --mode hls --package --config hls_config.cfg --work_dir pcam_12_oc_conv2_part`
    from the run 12 component directory: the package step only, on the
    existing run 12 synthesis (05:30-05:42); no re-synthesis, no time cap.
    `phase2_hls/src/pcam_infer.cpp` and the run 12 cfg unchanged since
    5b5ab64 (`git diff 5b5ab64 HEAD` empty for both; source SHA-256 equal
    to the 5b5ab64 snapshot). 2026-11-30 16:24:04 -> 16:32, 8 min 23 s.
    Archived log `phase2_hls/reports/run12_oc_conv2_part_export.log`
    (92 lines): `Generated output file pcam_12_oc_conv2_part/pcam_infer.xo`
    (line 87), `Finished Command export_design ... Elapsed time: 493.984
    seconds` (line 88), `Total elapsed time: 0h 8m 23s` (line 92); exit
    code 0. No ERROR or CRITICAL WARNING lines.
  - Archived at `phase3_cloud/xo/pcam_12_oc_conv2_part/pcam_infer.xo`,
    9,589,303 B, SHA-256
    `C7C07D85B5BB03C5B25B43A834145C8F79E84DA5A48BCC847A604B5111975393`
    (equal to the component's own copy). Gitignored (`*.xo`); not
    committed.
  - Embedded `cpu_sources/pcam_infer.cpp` SHA-256
    `C4FD4BD3B108480407F79C29C302CC0CD2D675EF5D778F5670FB94252E5DD8FB`
    = 5b5ab64 = the source the full split verified.
  - `kernel.xml` ports and args identical to run 11b (diffed with
    compileOptions excluded): one `M_AXI_GMEM`, 512-bit, `w_blob` /
    `p_blob` / `tiles` / `scores` at 0x10 / 0x1C / 0x28 / 0x34;
    `S_AXI_CONTROL` range 0x48, `n_tiles` at 0x40. `link.cfg` and the
    host apply unchanged.
  - Not timing-closed (row 12; same four HLS 200-871 modules as 11b,
    2.808 ns worst estimate). No v++ link has been run; post-link Fmax
    unknown.
  - Bit-exact on the full test split, C-level (run 12 notes). RTL not
    co-simulated (D3).
  - **Zero-border hardware caveat:** same as 11b (run 12 notes,
    zero-border RTL re-check: pass). The fresh-load hardware test applies
    (`phase3_cloud/README.md` section 5).
- **Run 11b `.xo` provenance:**
  - Exported with
    `vitis-run --mode hls --package --config hls_config.cfg --work_dir pcam_11b_oc_conv1_part`
    from the 11b component directory
    (`phase2_hls/workspace/pcam_11b_oc_conv1_part`): the package step
    only, on the existing run 11b synthesis; no re-synthesis. 2026-11-30
    01:20:46 -> 01:27:44, 7 min 0 s. Archived log
    `phase2_hls/reports/run11b_oc_conv1_part_export.log`. Physical line
    numbers (86 physical lines, 177 under Python `splitlines()`, as with
    the run 09 export log): build summary session created 01:20:46
    (line 8), `Generated output file pcam_11b_oc_conv1_part/pcam_infer.xo`
    (line 81), `Finished Command export_design ... Elapsed time: 412.731
    seconds` (line 82), vitis_hls exit 01:27:44 (line 85), `Total elapsed
    time: 0h 7m 0s` (line 86).
  - Archived at `phase3_cloud/xo/pcam_11b_oc_conv1_part/pcam_infer.xo`,
    8,587,376 B, SHA-256
    `2EB9B15FC3BB88114C2827BE2011B822C4C21EBDDD2F5DEAA4901B4277F719B3`.
    Gitignored (`*.xo`); not committed.
  - Embedded `cpu_sources/pcam_infer.cpp` SHA-256
    `8F8F67F1CAC6FE356E0B675E0471775617AE8CC7754BB35939D360A6DC8E297E`,
    equal to the working-tree `phase2_hls/src/pcam_infer.cpp`;
    `git diff e4dcf72 -- phase2_hls/src` is empty.
  - `kernel.xml` interface identical to run 09 (ports and args compared
    with compileOptions excluded): one `M_AXI_GMEM`, 512-bit, carrying
    `w_blob` / `p_blob` / `tiles` / `scores` at 0x10 / 0x1C / 0x28 /
    0x34; `S_AXI_CONTROL` range 0x48, `n_tiles` at 0x40 (`unsigned int`
    in kernel.xml; the C signature is `int`); `ap_ctrl_chain`.
  - Not timing-closed (row 11b; 2.808 ns estimate). No v++ link has been
    run; post-link Fmax unknown.
  - **Zero-border hardware caveat:** same as run 09 (run 11b notes,
    zero-border re-check: pass). The Phase 3 hardware test in the run 08
    notes applies.
- **Run 09 `.xo` provenance:**
  - Exported with
    `vitis-run --mode hls --package --config hls_config.cfg --work_dir pcam_09_icperlayer`:
    the package step only, on the existing run 09 synthesis; no
    re-synthesis. 2026-11-29 23:39:13 -> 23:46:07, 6 min 53 s
    (operator-reported; user limit 2 h). Archived log
    `phase2_hls/reports/run09_icperlayer_export.log`. Its line numbers here
    are physical lines: the file has 81 physical lines but 167 under
    Python `splitlines()`, unlike the synth/csim logs. Session created
    23:39:16 (line 8), `Generated output file pcam_09_icperlayer/pcam_infer.xo`
    (line 76), vitis_hls exit 23:46:07 (line 80), `Total elapsed time: 0h
    6m 53s` (line 81).
  - Archived at `phase3_cloud/xo/pcam_09_icperlayer/pcam_infer.xo`,
    8,323,690 B, SHA-256
    `349F740F83F7A6EF1A1344BA030782D53B50723A01327DE0B304C56C99357CC8`.
    Gitignored (`.gitignore` line 9, `*.xo`); not committed.
  - Embedded `cpu_sources/pcam_infer.cpp` SHA-256
    `82D1BABD36BAB00E662A90A333117CC0304BDA858C0AF713D6F372511E9DCDE3`,
    equal to `phase2_hls/src/pcam_infer.cpp` at 8557d67.
  - `kernel.xml` interface identical to run 06 (run 08 notes): one
    `M_AXI_GMEM`, 512-bit, carrying `w_blob` / `p_blob` / `tiles` /
    `scores` at 0x10 / 0x1C / 0x28 / 0x34; `S_AXI_CONTROL` range 0x48,
    `n_tiles` at 0x40.
  - Not timing-closed (row 09; 2.808 ns estimate + 0.90 ns uncertainty).
    No v++ link has been run; post-link Fmax unknown.
  - **Zero-border hardware caveat:** same as run 08 (verified on the run
    09 RTL; run 09 notes, zero-border re-check). The Phase 3 hardware test
    in the run 08 notes applies.
- **TRANSFER STATUS: NOT transferred (OPEN).** `ssh oct-build`
  (build1.cloudlab.umass.edu, port 27010) refused the connection at 23:38
  and again at about 23:47 (`banner exchange: Connection to UNKNOWN port
  -1: Connection refused`). Destination path on the build machine: TBD.

## Dead ends

Pipelining an outer loop forces complete unrolling of every loop inside it,
which put the whole network into one scheduling region; the ladder therefore
starts at inner loops.

### Classic-flow `sol2`: PIPELINE on TILE_LOOP (outside the pcam_NN numbering)

Original row, as logged:

| Run | What changed | Latency (cycles/tile) | II | LUT | FF | BRAM_18K | URAM | DSP | Fmax (est.) | Bit-exact | Notes |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 2 (**reverted**) | `#pragma HLS PIPELINE` on TILE_LOOP | — | — | — | — | — | — | — | — | yes (1,024 tiles, csim -O2) | Front end stalled past 45 min at 9,568 instructions after Compile/Link; killed with no schedule produced. Whole-network pipelining is infeasible while the five convolutions share static feature-map arrays, since tile n+1 cannot overlap tile n. Motivates the structural change to streamed line buffers plus DATAFLOW. Pragma reverted; source back to zero pragmas. See run 2 notes below. |

Run 2 notes (2026-11-24, PIPELINE on TILE_LOOP):

- **Change:** one line, `#pragma HLS PIPELINE`, as the first statement in
  the `TILE_LOOP` body (pcam_infer.cpp:254). No other pragmas or
  directives. Solution `sol2`, run with `-tclargs synth sol=sol2`.
- **Result: synthesis did not complete.** The 16-tile debug csim passed:
  `PASS: 16/16 tiles bit-exact against the golden model`, with csim
  elapsed time 69.572 s. Then `csynth_design` started at about 20:47 and
  passed the Compile/Link phase:
  `INFO: [HLS 200-1995] There were 9,568 instructions in the design after the 'Compile/Link' phase of compilation.`
  It printed nothing more until a watchdog killed `vitis_hls` and its
  child processes at 21:32:50, after 45 min in csynth. The last log line
  is the HLS 200-1995 line above. The run printed no error, critical
  warning, `Unable to enforce`, II-violation, unroll, or partition
  message before the kill.
- **Where it stalled:** the partial `sol2/syn/report/csynth_design_size.rpt`
  says (the run 2 csim then reset `sol2`, so this file was deleted; it
  was only kept in a temporary backup) `* C-Synthesis has not completed!` and lists the `Unroll/Inline`
  phase as `pending`. Every phase after that is blank. PIPELINE on an
  outer loop asks the tool to fully unroll every loop nested inside it.
  Here that covers all five convolutions, about 33.2 MMAC per tile. The
  tool never got past that unroll.
- **Memory:** tree private memory peaked at 1.24 GB and grew slowly, by
  about 0.1 GB every 7 min. It was nowhere near the 32 GB kill limit, so
  the time limit stopped the run, not memory.
- **No II, latency, utilization or Fmax numbers exist for this run.** The
  tool never produced `pcam_infer_csynth.rpt`.
- **Finding:** with a coarse-grained PIPELINE on `TILE_LOOP`, 2023.2 did
  not get past Unroll/Inline in 45 min. The loop body works on whole feature maps in
  shared on-chip arrays, so pipelining at tile level has nothing to
  overlap. All it does is force a full unroll of the per-tile compute.
- **Bit-exact:** csim on the source with the pragma, run with
  `-tclargs csim 1024 O sol=sol2`, printed
  `PASS: 1024/1024 tiles bit-exact against the golden model` and
  `CSim done with 0 errors` (988.073 s).
- **Reverted (2026-11-24):** the pragma was removed from `TILE_LOOP`, and
  `phase2_hls/src/` again has zero pragmas. The run 1 baseline
  (`sol1`) remains the reference for the next run.

### Run 01 `pcam_01_padfix`: no speedup, -0.70%; did not fix 200-960

Padded conv inputs removed the `CONV_KW` bounds branch but made conv2/conv3
slower: the inner pipeline is 2 stages deeper, +221,160 cycles/tile, 0.993x.
HLS 200-960 still fires on `CONV_COL` in conv2-5, so the branch (which was
inside the inner pipelined nest) was not the cause. Hypothesis: the
pre-loop logic is the `acc` bias load/init.
Gains: DSP 69 -> 29 (conv1). Row 01 stays in the table, and its source
(1ee636a) remains the base for later runs. See run 01 notes.

### Run 02 `pcam_02_unroll_k`: did not converge (killed at 60 min)

Unrolling `CONV_KH` + `CONV_KW` left `CONV_IC` as the innermost loop. The
`vitis` auto-pipeline went to the flattened `CONV_OC_CONV_ROW_CONV_COL`
and unrolled `CONV_IC` completely (27-576 MACs per iteration). Performance
(3) reached 1,628,713 instructions. Scheduling slowed with each conv
(conv3 803.7 s) and the 60-min watchdog killed the run in conv4. No csynth
report. C-level bit-exact only. See run 02 notes; replacement is run 03
`pcam_03_pipe_ic`.

### Out of scope (user decision, 2026-11-29)

- **DATAFLOW and a streamed line-buffer rewrite** are out of scope until
  hardware results exist. This supersedes, for now, the `sol2` note above
  ("Motivates the structural change to streamed line buffers plus
  DATAFLOW") and the run 01 DATAFLOW caveat, which stay as records.
- **No alternative toolchains.** Vitis HLS 2023.2 only (see the top of
  this log and CLAUDE.md §3).
- **Update (2026-11-30):** the user has now requested DATAFLOW as run 13
  (Task B). That work is on branch `dataflow13` only; run 12 on `main`
  stays the shipping design.

### Run 13 `pcam_13_dataflow`: did not converge (killed at 60 min; branch `dataflow13`)

Pixel-major streamed conv loop (ROW -> COL -> OC -> IC). For conv1-3,
`SC_IC` is fully unrolled, so the `vitis` auto-pipeline went to `SC_COL`
and unrolled `SC_OC` completely (conv3 64 x 32 x 9 = 18,432 MACs per
iteration). Performance (2) reached 377,334 instructions and the tool
never left code transformations. This is the run 02 mechanism. The
replacement is run 14 (flattened, explicitly pipelined conv loop).

### (next dead end goes here)

## Run ladder (02-11b run; closed — Phase 3 priority, 2026-11-30)

**Closed (user priority decision P1, 2026-11-30, operator-reported):**
Phase 3 now outranks the ladder; no further ladder runs are planned. Run
11b is the final design point and the best design.

Runs 02, 03, 04, 05, 06, 07, 09, 10, 11 and 11b have been run (run 11 is
an invalid run, not a design point; run 11b, its rerun, is a design point
under D1 per user A2, 2026-11-30 — provisional until A2/A3, see run 11b
notes); run 08 is the export-only archive of run 06. The forward plan is the
2026-11-29 sequence 08-12 below, which supersedes earlier forward items
(struck through where they appear). Each design-point run is one semantic
change (D1, Flow section): only one thing about the design differs from
the previous run, whether it lands in the config or in the source; a
source change and a config change are equivalent. Run 12 is not an HLS
component change.

- **02 `unroll_k`** — unroll `CONV_KH` + `CONV_KW` (one logical change, two
  directive lines). **Run 2026-11-29: did not converge** (see run 02 notes).
- **03 `pipe_ic`** (replacement, proposed after run 02) —
  `pcam_02_unroll_k` + `syn.directive.pipeline=location=conv3x3_requant/CONV_IC II=1`.
  Pin the pipeline at `CONV_IC` so the per-cycle work is KH x KW = 9 MACs
  and the tool stops flattening the outer nest and unrolling `CONV_IC`.
  Expected caveats (see run 02 notes): conv1 will likely regress, because
  the directive hits all five instances and conv1 was already II=1 at the
  flattened `CONV_OC_CONV_ROW_CONV_COL` (147,456 iterations). A
  per-instance fix needs a later source change. II=1 relies on re-inferred
  weight/input partitions; if they are missing, expect II>1 (HLS 200-885),
  not non-convergence. HLS 200-960 on `CONV_COL` likely returns (~x5). The
  delta against run 01 combines `unroll_k` + `pipe_ic`.
  **Run 2026-11-29: converged; 13,716,378 cycles/tile, 2.30x vs 00,
  2.42 MAC/cycle; `CONV_IC` II=1 in all five convs; conv1 regressed to
  6,045,707 cycles** (see run 03 notes).
- ~~**03 `partition_window`** — partition the weight array dims 3,4 complete
  and the input dims 2,3 cyclic 3. Planned; may be adjusted from run 02's
  report.~~ *Superseded by run 02:* the tool inferred weight partitions
  complete on dims 2,3,4 and input cyclic 3 on dims 2,3 by itself.
  Revisit later if run 03 `pipe_ic` drops these inferred partitions.
  *Status after run 03:* run 03 kept weights complete on dims 3,4 and inputs
  cyclic 3 on dims 2,3, but dropped the dim-2 weight partition that run 02
  inferred (see run 03 notes).
- ~~**04 `unroll_ic`** — unroll `CONV_IC` factor 4.~~ *Superseded by
  run 02:* `CONV_IC` was already unrolled completely. Revisit later on top
  of run 03 `pipe_ic`.
- **04 `noflat_col`** (proposed after run 03) — `pcam_04_noflat_col` =
  `pcam_03_pipe_ic` +
  `syn.directive.loop_flatten=location=conv3x3_requant/CONV_COL off`.
  `off` is a `PresentFormat` flag of `loop_flatten`
  (`C:\Xilinx\Vitis_HLS\2023.2\data\hls\HLSPragma.json` line 960).
  - Rationale: the `urem` finding in the run 03 notes. The conv2 schedule
    runs two serial divider waves per pixel: urem(y), then urem(y+1) and
    urem(x). With `CONV_COL` kept as its own loop, urem(y) and urem(y+1)
    should be hoisted out of the pixel loop, leaving one urem(x) wave per
    pixel.
  - **PROJECTION (arithmetic, not a synthesis result):** saving one
    divider latency per pixel is 11 x 147,456 + 10 x 73,728 + 9 x 36,864 +
    8 x 9,216 + 7 x 4,608 = 2,797,056 cycles. That would take the tile from
    13,716,378 to about 10,919,322 cycles (~10.9M).
  - Check in the run 04 log and reports:
    - HLS 200-1465 `Applying ini` for the `loop_flatten` directive.
    - The XFORM 203-541 flatten involving `CONV_COL` is gone.
    - A separate `CONV_COL` loop appears in the `_s` rpts.
    - One `urem` wave in the `CONV_COL` body (verbose schedule).
    - `Pipeline_CONV_IC` unchanged (II=1, Depth 9).
    - Resources about unchanged.
  - Fallback: unroll `CONV_IC` factor=4.
  - **Stop rule:** if run 04 gains less than 10%, stop and ask the user
    about source restructures. A conv1 specialisation is worth about
    5.9M cycles (run 01 conv1 147,482 vs run 03 6,045,707).
  - **Run 2026-11-29: converged; 8,412,210 cycles/tile (-38.67% vs run
    03), 3.75x vs 00, 3.94 MAC/cycle. All three `urem_*_seq` dividers per
    conv removed (projection assumed one wave would remain: projected
    ~10.9M, actual 8.41M). `Pipeline_CONV_IC` unchanged; conv1 2,952,257
    cycles (35.09% of the tile). Stop rule not triggered** (see run 04
    notes).
- **05 `unroll_ic4`** (proposed after run 04) — `pcam_05_unroll_ic4` =
  `pcam_04_noflat_col` +
  `syn.directive.unroll=location=conv3x3_requant/CONV_IC factor=4`. One
  change; no `skip_exit_check`, because conv1's `CONV_IC` trip of 3 is not
  divisible by 4.
  - Rationale: the `CONV_IC` loop latency is most of each conv's per-pixel
    time in conv2-5: 23/33 (70%), 39/49 (80%), 71/81 (88%), 71/80 (89%)
    (run 04 per-layer table).
  - Needs channel-dim partitions: cyclic 4 on dim 1 of `x0p`/`p*p` and on
    dim 2 of `c*w`. Whether the tool infers them is unverified.
  - **PROJECTION (arithmetic, not a synthesis result; `CONV_IC` Depth
    unchanged, conv1 held at 2,952,257):** conv2 1,551,489 / conv3 924,929 /
    conv4 305,921 / conv5 149,505, giving ~5.98M cycles/tile (~1.41x vs run
    04). Each +1 of pipeline depth adds ~0.12M (124,416 conv2-5 pixels).
  - Check in the run 05 log and reports:
    - HLS 200-1465 `Applying ini` for the unroll directive.
    - HLS 214-186 unrolling `CONV_IC` by factor 4, and what happens for
      conv1 (trip 3).
    - HLS 214-270/214-248 channel-dim partitions.
    - HLS 200-1470 `CONV_IC` Final II and Depth.
    - No new HLS 200-885 on conv loops; no HLS 200-1995.
    - DSP and BRAM growth; the HLS 200-871 list.
  - Fallback: if II>1 or the partitions are not inferred (an effective
    factor-2 result, PROJECTION ~6.79M), log it; the next candidate is
    `unroll CONV_COL factor=2`.
  - **Config-only ceiling (PROJECTION):** ~4.7M cycles/tile (~7
    MAC/cycle), i.e. 271,872 pixels x the ~17 fixed cycles/pixel (7
    fill/drain + ~10 overhead (a)) + 95,085 non-conv cycles, as the
    `CONV_IC` issue cycles go to zero with conv1 not specialised. Going
    beyond that needs source changes (user approval).
  - **Run 2026-11-29: converged; 3,325,170 cycles/tile (-60.47% vs run
    04, 2.53x), 9.49x vs 00, 9.98 MAC/cycle. conv2-5 `CONV_IC` partially
    unrolled by 4 (reported as HLS 214-188), II=1, Depth 10 (projection
    assumed 9: +124,416 cycles); channel-dim partitions inferred.
    Unrequested tool action: conv1 `CONV_IC` (trip 3) unrolled completely,
    its pipeline directive removed (HLS 214-189 WARNING), and `CONV_COL`
    auto-pipelined II=1, so conv1 went 2,952,257 -> 173,825. Actual is
    2,654,016 below the ~5.98M projection. DSP 31 -> 101, BRAM_18K 326 ->
    408. conv2 is now the largest stage (48.88%)** (see run 05 notes).
  - The conv1 specialisation source change (stop rule under 04 above; run
    02 notes) is no longer needed: conv1 173,825 vs run 01 147,482.
  - Run 05 (3.33M cycles) already beats the ~4.7M config-only ceiling
    PROJECTION above, which assumed conv1 unspecialised; it is superseded.
- **06 `unroll_ic16`** (proposed after run 05) — `pcam_06_unroll_ic16` =
  `pcam_05_unroll_ic4` with line 20 edited in place, `factor=4` ->
  `factor=16`. Replace, not append: two unroll directives on one loop have
  unverified precedence, so editing the one factor is the single change.
  - Rationale: conv2 (48.9% of run 05) has `CONV_IC` trip 16 = factor, so
    it should unroll completely. Expect the conv1 mechanism (HLS 214-359,
    214-189, 214-376 auto-pipeline of `CONV_COL`), removing conv2's ~18
    fixed cycles per pixel. conv3/4/5 get trip 2/4/4 at 144 MACs per
    iteration.
  - **PROJECTION (arithmetic, not a synthesis result; child depth D 10-11,
    conv2 `CONV_COL` depth 14-16; conv1 173,825 and non-conv 95,085
    held):** conv2 ~100-103k, conv3 ~741-777k, conv4 ~205-214k, conv5
    ~99-103k, giving ~1.41-1.47M cycles/tile (~23 MAC/cycle, ~2.3x vs run
    05).
  - Check in the run 06 log and reports:
    - HLS 200-1465 `Applying ini` citing `hls_config.cfg(20)` with
      `factor=16`.
    - HLS 214-188 factor 16 for conv3-5.
    - conv2: HLS 214-359 / 214-189 / 214-376, and HLS 200-1470
      `Target II = NA, Final II = 1` on `CONV_COL`.
    - HLS 214-270 cyclic 16 on `p*p` dim 1 and `c*w` dim 2.
    - No HLS 200-885 on conv loops.
    - HLS 200-1995 Performance (3) instruction count (run 05 25,565; run
      02 1,628,713; a blow-up is the run 02 signature).
    - Pipeline depths; the HLS 200-871 list; BRAM (up to 144 banks per
      layer).
  - Synthesis-time risk low-moderate: in run 02 a 144-MAC body scheduled
    in 128 s; there are four such bodies here.
  - Fallback: if it does not converge, log it as a dead end; run 07 =
    factor 8 (PROJECTION ~2.9-3.0M).
  - Next after 06: factor 32 (moderate risk; run 02's 288-MAC body took
    804 s); ~~factor 64 high risk (run 02's 576-MAC body never
    scheduled).~~ *Superseded 2026-11-29 by the 08-12 sequence below.*
  - **Run 2026-11-29: converged in 0h 18m 30s (csynth 512 s, export_design
    592 s); 1,533,362 cycles/tile (-53.89% vs run 05, 2.17x), 20.58x vs 00,
    21.64 MAC/cycle. conv2 `CONV_IC` unrolled completely and `CONV_COL`
    auto-pipelined as predicted (Depth 15): 1,625,217 -> 103,745. conv3-5
    partially unrolled by 16 (HLS 214-188), Depth 8/10/11; conv4/conv5 came
    in at the projection, but conv3's overhead (a) rose 10 -> 15 (its `_s`
    FSM now gathers the 32-channel window, 2,592 loads per pixel), so
    conv3 852,737 (55.61% of the tile) vs the ~741-777k projection and the
    total is ~0.06-0.12M above ~1.41-1.47M. HLS 200-1995 WARNING, 234,888
    instructions at Performance (3). DSP 342, BRAM_18K 484, LUT 226,214
    (52% of one SLR)** (see run 06 notes).
- **07 `unroll_ic32`** (proposed after run 06) — `pcam_07_unroll_ic32` =
  `pcam_06_unroll_ic16` with `hls_config.cfg` line 20 edited in place,
  `factor=16` -> `factor=32` (one change).
  - Rationale: conv3 (55.6% of run 06) has `CONV_IC` trip 32 = factor, so
    it should unroll completely and get the conv2 mechanism (HLS
    214-359/214-189/214-376, `CONV_COL` auto-pipelined II=1), removing its
    15 cycles/pixel overhead. conv4/conv5 go to trip 2 with a 288-MAC
    child.
  - **PROJECTION (arithmetic, not a synthesis result; conv1, conv2 and
    non-conv held):** conv3 ~68-70k, conv4 ~186-195k, conv5 ~94-99k,
    giving ~0.72-0.74M cycles/tile (~45 MAC/cycle, ~2.1x vs run 06). If
    conv3 lands at II=2, ~0.78M.
  - **Resources PROJECTION:** DSP ~580, LUT ~310-330k, BRAM_18K up to
    ~900-1,000 if the banks go to BRAM.
  - **Synthesis-time PROJECTION:** ~26-55 min (central ~35-40);
    `export_design` scaling is the main uncertainty.
  - Kill criteria: Performance (3) above ~1M instructions; any conv
    module scheduling above 900 s; manual decision at ~40-45 min; 60-min
    watchdog.
  - Check in the run 07 log and reports:
    - HLS 200-1465 citing `hls_config.cfg(20)` with `factor=32`.
    - conv3: HLS 214-359 / 214-189 / 214-376, and HLS 200-1470 Final II and
      Depth.
    - conv4/conv5: HLS 214-188 factor 32, trip 2, depths.
    - HLS 200-1995 instruction count.
    - HLS 214-270/214-248 partitions.
    - No HLS 200-885 on conv loops.
    - Resources; the HLS 200-871 list.
  - ~~Fallback: if it does not converge, log it as a dead end; then either
    the per-instance source change (needs user approval) or `CONV_COL`
    factor=2.~~ *Not triggered (csynth converged); superseded 2026-11-29 by
    the 08-12 sequence below.*
  - **Run 2026-11-29: csynth converged (1169.58 s); `export_design` (.xo)
    was killed by the 60-min watchdog, no .xo. 762,930 cycles/tile
    (-50.24% vs run 06, 2.01x), 41.35x vs 00, 43.49 MAC/cycle. conv3
    `CONV_IC` unrolled completely and `CONV_COL` auto-pipelined as
    predicted (II=1, Depth 14): 852,737 -> 72,321. conv4/conv5 partially
    unrolled by 32 (HLS 214-188), trip 2, Depth 8, but overhead (a) rose to
    15 / 14 (their `_s` FSMs now issue 5,184 window loads per pixel, read
    as the run 06 conv3 window-gather hoist: INFERENCE): conv4
    204,545 -> 214,529 (+9,984, now the largest stage, 28.12%), conv5
    unchanged at 103,425. Total 25,344 above the ~0.72-0.74M projection.
    HLS 200-1995 WARNING, 855,507 instructions at Performance (3). DSP 583
    (projection ~580), BRAM_18K 349 (down from 484; projection up to
    ~900-1,000), LUT 422,231 (projection ~310-330k; 97% of one SLR)**
    (see run 07 notes).
- **08 `export run 06`** (user sequence, 2026-11-29) — archive run 06's
  `.xo` (`pcam_06_unroll_ic16`) as the Phase 3 insurance kernel; not a new
  design point. **Done 2026-11-29:** run 06's own synthesis had already
  exported the `.xo`, so no re-export was run; archived at
  `phase3_cloud/xo/pcam_06_unroll_ic16/pcam_infer.xo` (not committed). No
  v++ link run (see run 08 notes).
- **09 per-layer `CONV_IC` unroll factor** — make the `CONV_IC` unroll
  factor a template parameter of `conv3x3_requant`, so each conv instance
  gets its own factor (a source change). Plan pending. First run without
  `export_design` (standing rule 1); report the exchange rate against its
  predecessor (standing rule 3).
  - **Zero-border re-check (required):** re-verify from the RTL whether
    `ZERO_BORDERS` is present or absent, and which modules drive the
    `we0` of the padded buffers (`x0p`, `p1p`..`p4p`). The front-end
    deletion is undocumented tool behaviour and may change with source
    edits (run 08 notes, hardware caveat).
  - **Run 2026-11-29 (`pcam_09_icperlayer`, source 8557d67): csynth
    converged; export skipped by policy (no .xo); not timing-closed.**
    `IC_UNROLL` template argument with call-site factors 32/32/32/16/16;
    the cfg `CONV_IC factor=32` line deleted. **752,946 cycles/tile,
    equal to the architect's prediction** (-9,984 vs run 07, 1.013x; -780,416 vs run 06,
    2.04x), 41.90x vs 00, 44.06 MAC/cycle. Every layer equals an existing
    measurement (conv1-3 = run 07, conv4/conv5 = run 06), as the
    architect's self-check predicted. DSP 423 and BRAM_18K 493 as predicted.
    LUT 212,057 (48% of one SLR), FF 321,720 and Multiplexer LUT 42,744
    came in below the predicted ranges, because `c3w` left its 288 LUTRAM
    banks. Dominates run 07 on cycles, LUT, DSP and FF at +144 BRAM_18K.
    Exchange rate vs run 07 is negative (no cost). HLS 200-1995 WARNING,
    234,099 instructions at Performance (3). csynth 1905.5 s elapsed vs
    853 + 47 s CPU; conv3 `CONV_COL` scheduling 1292.49 s elapsed vs 364 s
    CPU; csim 1594 s elapsed (run 07 860 s); cause not recorded
    (INFERENCE: competing load on the build machine). CPU time itself
    also rose (conv3 scheduling 364 s vs 200 s in run 07). Run 09 had no
    recorded kill criteria; under ladder 07's (> 900 s elapsed per conv
    module) the conv3 scheduling would have triggered a kill. The run was
    not stopped and completed. The predictions were not committed before
    the run (see run 09 notes).
    **Zero-border re-check: same as run 06** (`ZERO_BORDERS` deleted at
    Compile; padded-buffer `we0` driven only by `LOAD_TILE`/`POOL_COL*`/
    `1'b0`; all-zero `.dat` init, 289/81/100/36/1,089 entries) (see run 09
    notes).
- **10 `bind_storage` to URAM** — bind the largest buffers / weight arrays
  to URAM (0 of 960 used in every run so far) to free BRAM and LUT. Little
  speed change expected. Check URAM initialisation semantics first for any
  padded buffer, `x0p` as well as `p1p`..`p4p` (run 01 notes and run 08
  hardware caveat: the padded borders rely on zero BRAM init). URAM preload
  capability is unverified; check UG573 before run 10.
  - **Zero-border re-check (required):** as for run 09, re-verify from the
    RTL whether `ZERO_BORDERS` is present or absent, and which modules
    drive the padded-buffer write enables.
  - **Prediction (architect plan, recorded 2026-11-29 before run 10
    synthesis finished; INFERENCE).**
    - *Change, one stated rule:* bind every non-padded array with a
      per-bank depth >= 4,096 words to URAM: `a1`, `a2`, `a3`, `a4`,
      `c2w`, `c3w`. The cfg gets six lines of the form
      `syn.directive.bind_storage=location=pcam_infer variable=<X> type=ram_2p impl=uram`.
    - *Excluded:* the padded buffers `x0p`, `p1p`..`p4p` (zero-border init
      hazard; URAM init semantics cannot be checked locally because UG573
      is not installed). `c4w`/`c5w` were rejected (144 URAM each).
    - *Predicted BRAM_18K:* 493 -> ~346 (`a1` -72, `a2` -36, `a3` -18,
      `c3w` -9, `a4` -8, `c2w` -4 = -147).
    - *Predicted URAM:* 0 -> 75 (`a1` 36, `a2` 18, `a3` 10, `c3w` 5, `a4`
      4, `c2w` 2).
    - *Predicted LUT/FF/DSP:* about unchanged (LUT ±1%). None of these
      arrays uses LUT, so run 10 frees BRAM, not LUT, contrary to the
      brief's expectation.
    - *Predicted cycles:* 752,946 -> ~752,970 (pool depth +1 possible). The
      conv2/conv3 weight-read depth could add up to a few thousand.
    - *Predicted Performance (3):* ~234k.
    - *Bit-exact:* csim does not exercise `bind_storage`, so the column
      will read "= run 09 (csim unaffected, no cosim)".
    - *Invalid run* (fix and rerun; do not log it as a design point) if the
      directive is rejected or URAM stays 0.
    - *Stop and report* if any of these happen:
      - cycles > 753,946
      - URAM outside 70-80
      - BRAM_18K outside 346 ± 15
      - LUT moves more than 2%
      - a new II violation or a new HLS 200-871 module
      - the zero-border re-check fails
    - *Exchange rate:* "no speedup"; report BRAM_18K freed per URAM used
      (~1.96).
  - **Run 2026-11-29 (`pcam_10_uram`, source 8557d67, config c0aa913):
    csynth converged (665.8 s); export skipped by policy (no .xo); not
    timing-closed. Valid design point; three stop-and-report thresholds
    tripped; not carried forward.** 756,242 cycles/tile (+3,296 vs run 09,
    +0.44%, 0.9956x), 41.72x vs 00, 43.87 MAC/cycle: II unchanged, conv1
    and conv2 `CONV_COL` Depth +1 (14 -> 15, 15 -> 16), conv2 +1 and
    conv3 +3 cycles per OC. BRAM_18K 346 as predicted; **URAM 126 vs
    predicted 75**: `a1`..`a4` were split into 4 banks each (cyclic 2 on
    dims 2 and 3) as `3R2W`/`1R1W` URAM modules. **Four new HLS 200-871
    modules** (parameter load, pool1, pool2, conv3 `_s`), all ending on
    URAM accesses; WARNING HLS 200-2042 x466. LUT +0.22%, FF +0.78%, DSP
    unchanged; Performance (3) 234,381. Exchange rate: no speedup; 1.17
    BRAM_18K freed per URAM (predicted ~1.96). **Zero-border re-check:
    same as run 09.** Run 10 frees BRAM, run 11 needs LUT, so run 10 is
    not a prerequisite for run 11 (user decision D4); run 11's parent is
    run 09 (see run 10 notes).
- **11 partial `CONV_OC` unroll (conv1 only, `OC_UNROLL=4`)** —
  `pcam_11_oc_conv1`, parent `pcam_09_icperlayer` (8557d67). Source change,
  one semantic change: per-layer `OC_UNROLL` template argument with the
  OC-copy loop inside `CONV_COL`/`CONV_KW`, so the copies share one window
  read. Call sites conv1 = 4, conv2-5 = 1. cfg identical to run 09. Run 10
  is not a prerequisite (user decision 2026-11-29).
  - **Prediction (architect plan, committed before run 11 synthesis;
    INFERENCE).**
    - *Cycles:* conv1 173,825 -> 43,617 (43,457-44,001), `CONV_OC` trip 4,
      `CONV_COL` II=1, Depth ~14-16. `TILE_LOOP` 752,946 -> 622,738
      (622,578-623,122); 50.66x vs 00; 53.28 MAC/cycle. conv2-5 unchanged
      (103,745 / 72,321 / 204,545 / 103,425).
    - *Resources:* LUT ~221.5k (219-225k) = 51% of one SLR; FF ~328k; DSP
      ~480 (468-484); BRAM_18K 493-497; Multiplexer LUT +0.3-1.0k; `a1` = 8
      banks if inferred.
    - *Performance (3):* ~237-245k instructions.
    - *Exchange rate vs run 09:* LUT ~21% per 1x (16-30%), DSP 51-64% per
      1x.
    - *Alternatives:* k=2 would give 666,138 cycles; k=8 rejected (~164%
      LUT per 1x). Other layers at k=2: conv4 ~84% LUT per 1x (a later run;
      needs a weight re-partition), conv2 ~140%, conv5 ~160%, conv3 ~460%
      (rejected).
  - **Assumed placement ceiling:** 70% of one SLR's LUT = 304k (an
    assumption; there is no post-route data in the repo).
  - **Kill:**
    - Performance (3) > 1M instructions.
    - Scheduling of a module changed by this run (conv1) > 900 s elapsed.
      Record CPU time too. The rule no longer applies to unchanged modules,
      because run 09's unchanged conv3 took 1,292 s elapsed / 364 s CPU
      under machine load.
    - 60-min cap.
  - **Stop and report** if any of these happen:
    - `TILE_LOOP` outside 622,000-624,000 (> 690,000 = the mechanism
      failed).
    - conv1 `CONV_COL` Final II != 1 (an invalid run; fallback: an explicit
      `a1` partition).
    - conv1 `_s` outside 43,400-44,600.
    - any of conv2-5 differs from run 09 by > 1%.
    - LUT > 235k or < 215k.
    - DSP outside 460-495.
    - BRAM_18K outside 490-500.
    - top-level Fmax estimate != 2.808 ns, or a new HLS 200-871 module.
    - Performance (3) > 300k.
    - csim != 1024/1024.
  - **Bit-exact:** csim on 1,024 tiles (RTL not co-simulated; cosim is
    deferred to the final design).
  - **Run 2026-11-30 (`pcam_11_oc_conv1`, source e4dcf72): INVALID (stop
    rule: conv1 `CONV_COL` Final II = 14 ≠ 1), not a design point; see
    run 11 notes.**
- **11b `oc_conv1_part`** — `pcam_11b_oc_conv1_part`, parent run 09 (`pcam_09_icperlayer`); source e4dcf72 (identical to run 11); cfg = run 11 cfg + 5 `array_partition` lines (x0p: complete dim 1, cyclic 3 dim 2, cyclic 3 dim 3; a1: cyclic 4 dim 1, cyclic 2 dim 2). One semantic change under D1: conv1 `OC_UNROLL=4` (the x0p lines restore run 09's inferred layout, so there is no net x0p change vs run 09; the a1 dim-1 split is required by OC parallelism — 4 writes/iteration to one bank would otherwise force II >= 4, INFERENCE). This D1 reading is the agent's, applied under the ratified D1 wording.
  - **Prediction (INFERENCE; arithmetic from run 09 and run 11 values).** conv1 `CONV_COL` II=1, Depth 14-16; conv1 `_s` 43,617-44,769 (43,617 / 44,001 / 44,385 for Depth 14 / 15 / 16; up to ~44,769 if CONV_ROW overhead is 4 as in run 11); conv2-5 = run 09; non-conv1 579,121 exactly; `TILE_LOOP` 622,738-623,890 (to ~624,660 if pool1 gains 1 depth) *[INFERENCE: the ~624,660 assumes +1 cycle per pool row; pool1 is one flattened pipeline, `POOL_C_POOL_ROW_POOL_COL` (36,875 = 36,864 + Depth 12 - 1), so +1 Depth would add +1 cycle in total; the run 10 precedent (conv1 +1 per row) applies to `CONV_COL`, which is re-entered per row, not to pool1. Annotation added after commit 871f12c, review NIT; the committed numbers are unchanged.]*; ~50.5-50.7x vs 00, ~53.2 MAC/cycle. BRAM_18K 493 (491-497); LUT ~217-223k; FF ~322-332k; DSP 481-493; banks x0p 27, a1 8; Performance (3) 234-245k; LOAD_TILE cycles = run 09.
  - **Invalid run (rerun, not a design point):** any of the 5 lines lacks an HLS 200-1465; `x0p` 214-248 is not complete d1 + cyclic 3 d2 + cyclic 3 d3; conv1 `CONV_COL` Final II != 1; any HLS 200-885 on `x0p`/`a1`.
  - **Stop and report:** `TILE_LOOP` outside 622,000-625,000; conv1 `_s` outside 43,400-44,800; any conv2-5 differs from run 09 by > 1%; LUT < 215k or > 235k; DSP outside 460-495; BRAM_18K outside 490-500; Fmax est != 2.808 ns; new HLS 200-871 module; Performance (3) > 300k; zero-border re-check fails (x0p `we0` only LOAD_TILE/1'b0, `ZERO_BORDERS` status, all-zero .dat 1,089 entries/bank); LOAD_TILE cycles != run 09; *csim != 1024/1024 (added after commit 871f12c, review NIT)*.
  - **Kill:** Performance (3) > 1M; conv1 scheduling > 900 s elapsed (record CPU too); 60-min cap. A second failure stops and goes to the user — no third attempt without approval.
  - **Bit-exact:** 1,024-tile csim re-run (same source as run 11; csim does not exercise directives); cosim deferred (D3).
  - **Exchange rate vs run 09:** report LUT %, DSP %, BRAM per 1x.
  - **Run 2026-11-30 (`pcam_11b_oc_conv1_part`, source e4dcf72, cfg
    871f12c): design point (one change under D1; agent's reading per user
    A2, 2026-11-30); new best design.** Provisional until A2/A3 (it had
    been launched without user approval of the D1 reading or of the fix
    beyond run 11's committed fallback; A3 is satisfied retroactively by
    871f12c). Rule 3 not tripped under A1. Measured: valid (no invalid-run condition), conv1
    `CONV_COL` II 1 / Depth 14, conv1 43,617, `TILE_LOOP` 622,738 (1.209x
    vs run 09, 50.66x vs 00), no stop threshold tripped (DSP 480 is 1 below
    the predicted range, inside the stop band); exchange rate 18.9% LUT /
    64.4% DSP / 0 BRAM_18K per 1x; not timing-closed. See run 11b notes.
- **12 multi-instance** — **not an HLS run** (user decision P1,
  2026-11-30). Multi-instance (one kernel per SLR, each with its own HBM
  banks, the host splitting tiles across them) and multi-card are v++ link
  and host changes, i.e. Phase 3 work; no `pcam_NN` component, no entry
  in the comparison tables.
  *[Annotation 2026-11-30, overnight instruction O1: the number 12 is
  reused below for an HLS run. This multi-instance item stays Phase 3 work
  and is renamed "P3 multi-instance"; it is not a `pcam_NN` run.]*

**Reopened (user overnight instruction O1, 2026-11-30, operator-reported):**
Task B of the overnight instruction reopens the ladder for a short
OC_UNROLL series cloned from 11b, numbered 12-14: "Run 12 — OC_UNROLL=4
on conv2 as well, conv3-5 still 1. Run 13 — extend to conv3, if run 12's
exchange rate justifies it. Run 14 — extend to conv4 and conv5, or raise
conv1/conv2's factor, whichever the data points at." Series stop rule
(user): stop when the exchange rate against the last positive-cost run
gets worse, or when LUT approaches a level that makes v++ linking risky
(run 07 at 97% of one SLR could not export: cautionary boundary). Under
A1 the bar for run 12 is 11b vs 09: **18.9% LUT / 64.4% DSP per 1x**
(the "currently 06 -> 07, 85.8%" sentence in the Flow section predates
11b and is stale; both bars are reported). Run 12 is run as instructed
even though the prediction below trips the bar; the measured rate decides
whether 13 runs.

- **12 `oc_conv2_part`** — `pcam_12_oc_conv2_part`, parent 11b. Source:
  conv2 call site `<CONV1_OUT, CONV2_OUT, H2, H2, 32, 1>` ->
  `<..., 32, 4>` (static_asserts: 32 % 4 = 0; IC_UNROLL 32 >= CIN 16).
  cfg = 11b cfg + 5 lines:
  ```
  syn.directive.array_partition=location=pcam_infer variable=p1p type=complete dim=1
  syn.directive.array_partition=location=pcam_infer variable=p1p type=cyclic factor=3 dim=2
  syn.directive.array_partition=location=pcam_infer variable=p1p type=cyclic factor=3 dim=3
  syn.directive.array_partition=location=pcam_infer variable=a2 type=cyclic factor=4 dim=1
  syn.directive.array_partition=location=pcam_infer variable=a2 type=cyclic factor=2 dim=2
  ```
  **D1:** one semantic change — conv2 output-channel parallelism
  (`OC_UNROLL=4`) together with the five partition lines that exist only to
  serve it: `p1p` restates the layout inferred today (11b synth log
  171-173, 186: complete d1 + cyclic 3 d2 + cyclic 3 d3, 144 banks of 289
  words), pinned because run 11 lost exactly this inference on `x0p`; `a2`
  cyclic 4 d1 gives each copy its own write bank, cyclic 2 d2 restates the
  pool-driven split (11b log 160, 192). `c2w` is not partitioned: with
  CONV_IC fully unrolled its reads are hoisted out of the pipeline (conv2
  per-group overhead 74 = 144/2 + 2); losing the hoist is an invalid-run
  condition, not a pre-added line.
  - **Prediction (INFERENCE, from 11b/09 measurements; architect).**
    Cycle model groups x (rows x row_cost + weights/2 + 2) + 1 (fits conv1
    09/11b and conv3): conv2 8 x (48 x 66 + 288 + 2) + 1 = **27,665**
    (28,049 if CONV_COL Depth 15 -> 16). All other modules = 11b (conv1
    43,617; pool1 36,875; pool2 18,442; conv3 72,321; pool3 9,225; conv4
    204,545; pool4 2,312; conv5 103,425; GAP 136; FC 133; LOAD_TILE
    27,725). **TILE_LOOP 546,658 (546,658-547,100)**; 57.71x vs 00;
    1.139x vs 11b; 60.69 MAC/cycle; 548.8 tiles/s at 300 MHz (not
    timing-closed).
    LUT ~260k (252-271k, ~60% of one SLR); FF ~354k (345-363k); DSP ~755
    (720-796); BRAM_18K ~497 (495-501; a2 2x18 -> 8x5); URAM 0;
    Performance (3) ~400-700k instructions. pool2 LUT +100-250, cycles
    unchanged. Timing: same four HLS 200-871 modules expected.
  - **Predicted exchange rate vs 11b:** **~130% LUT per 1x (104-163%)**,
    ~412% DSP per 1x, ~5.8 BRAM_18K per 1x — i.e. predicted to be worse
    than 11b's 18.9% (and than 06 -> 07's 85.8%). Reason: conv2 is 16.7% of
    the 11b tile, so 432 extra MACs buy 76,080 cycles (~176 cycles per
    extra MAC vs ~1,607 for conv1 in 11b). Consistent with the run 11
    alternatives line (conv2 k=2 ~140%). If measured as predicted, the
    series stop rule ends the series after run 12.
  - **Invalid run (fix under A3, not a design point):** any of the 5 lines
    lacks HLS 200-1465; `p1p` 214-248 not complete d1 + cyclic 3 d2 +
    cyclic 3 d3; `a2` 214-248 not cyclic 4 d1 + cyclic 2 d2; conv2
    `CONV_COL` Final II != 1; any HLS 200-885 on `p1p`/`a2`/`c2w`.
  - **Stop and report:** TILE_LOOP outside 545,500-550,000 (> 690,000 =
    mechanism failed); conv2 `_s` outside 27,000-29,000; any other module
    differs from 11b by > 1%; pool2 > 18,500; LUT < 245k or > 285k; DSP
    outside 690-830; FF outside 335-375k; BRAM_18K outside 490-505; URAM >
    0; top-level estimate != 2.808 ns, a new HLS 200-871 module, or conv2
    estimate > 2.808 ns; Performance (3) > 700k; `p1p` not 144 banks x 289
    words or `a2` not 8 banks x 9,216 words; zero-border re-check on `p1p`
    fails; csim != 1024/1024.
  - **Kill:** Performance (3) > 1M; conv2 scheduling > 900 s elapsed
    (record CPU time); 60-min cap.
  - **Synthesis-time risk (INFERENCE):** conv2's pipelined body becomes 576
    MACs, the size run 02 never scheduled; run 09's 288-MAC conv3 took
    1,292 s elapsed. A cap hit is a plausible outcome and is logged as such.
  - **Forward look (INFERENCE):** run 13 (conv3 k=4) ~288% LUT per 1x,
    1,152-MAC body (convergence doubtful), LUT ~331k (~76% SLR, above the
    assumed 304k placement ceiling). Run 14 (conv4+conv5) needs c4w/c5w
    cyclic 4 d1 (576 weight banks, the run 07 LUTRAM pattern), LUT ~407-507k
    = at or over the 97% boundary. conv1 k=8 instead: ~135% LUT per 1x.
  - **Bit-exact:** 1,024-tile csim before synthesis (new source).
  - **Run 2026-11-30 (`pcam_12_oc_conv2_part`, source/cfg 5b5ab64):
    design point; `TILE_LOOP` 546,658 = prediction; no invalid-run or stop
    condition; exchange rate vs 11b 96.5% LUT / 363.8% DSP per 1x, worse
    than 11b's 18.9% / 64.4%. **Series stop rule fires: runs 13 and 14 are
    not run; the O1 series is closed after run 12.** ~~11b stays the
    shipping candidate (see run 12 notes).~~ *Update 2026-11-30 (user
    decision): run 12 is the shipping design (Hardware handoff).*
- ~~**05 `partition_fm`** — *stale (predates runs 02-03; re-plan after run
  04).* Partition feature maps cyclic 4 on the channel dimension.~~
  *Superseded by run 05 `unroll_ic4`*, whose channel-dim partitions are a
  check item, not a separate run.
- ~~**06 `pipeline_col`** — *stale (predates runs 02-03; re-plan after run
  04).* Pipeline `CONV_COL` II=1.~~ *Superseded.* With `CONV_COL` now its
  own loop, pipelining it fully unrolls `CONV_IC` (the run 02 exposure:
  HLS 214-291 complete unroll implied by the pipeline, 27-576 MACs per
  iteration, did not converge). *After run 05:* a pipelined `CONV_COL`
  with `CONV_IC` fully unrolled did converge for conv1 at 27 MACs per
  iteration; the non-convergence risk applies to conv2-5 at 144-576 MACs.

The architect's arithmetic projects a ceiling of ~90 MAC/cycle for this
ladder (arithmetic, not a synthesis result). ~~Load (27,725 cycles), pools
(66,854 cycles in run 03) and conv1 are post-06 targets.~~
*After run 05:* conv1 is no longer a target (173,825 cycles; see run 05
notes). *Superseded 2026-11-29:* the forward plan is the 08-12 sequence
above; load and pools are not on it.
