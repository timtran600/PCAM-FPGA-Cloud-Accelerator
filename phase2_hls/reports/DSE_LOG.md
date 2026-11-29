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
- **Directives** live in each component's `hls_config.cfg` and are quoted
  verbatim per row. One pragma/directive change per synthesis run
  (CLAUDE.md §1).
- **Bit-exact** = a 1,024-tile csim that compared 1,024 tiles against the
  golden model (`PASS: 1024/1024 tiles bit-exact against the golden model`).
- **User's stated target:** ~1,100 MAC/cycle, i.e. ~30.2k cycles/tile,
  ~10,000 tiles/s at 300 MHz.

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
- **Fmax** is the HLS estimate (`HLS 200-789`), not a post-route result.
  Rows whose report contains `HLS 200-871` (estimated clock over budget) are
  flagged **not timing-closed** on Fmax and Tiles/s.

## Comparison

| Run | Component | Change | Cycles/tile | II | MAC/cycle | LUT | FF | BRAM_18K | DSP | URAM | Fmax | Bit-exact |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 00 | `pcam_base` | Baseline, no pragmas or directives | 31,549,338 | not pipelined (= latency) | 1.05 | 63,254 (4.9%) | 276,350 (10.6%) | 292 (7.2%) | 69 (0.8%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 01 | `pcam_01_padfix` | Source: padded conv inputs [C][H+2][W+2], border zeroed once per call in the C model only (in RTL the border is zero from all-zero BRAM init; see run 01 notes); removes the CONV_KW bounds branch (affects all later runs) | 31,770,498 | not pipelined (= latency) | 1.04 | 61,405 (4.7%) | 272,953 (10.5%) | 297 (7.4%) | 29 (0.3%) | 0 (0.0%) | 356.13 MHz est. (2.808 ns est. vs 3.33 ns target) — **not timing-closed** (HLS 200-871) | yes (1,024 tiles, csim -O2) |
| 02 | `pcam_02_unroll_k` | `pcam_01_padfix` + unroll `CONV_KH` and `CONV_KW` completely (one paired change, user-approved, two directive lines). **Did not converge.** | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | n/a (no csynth report) | yes (1,024 tiles, csim -O2) |

| Run | Speedup vs 00 | Tiles/s @300 MHz | Source commit | Directives (verbatim) | Report note |
|---|---|---|---|---|---|
| 00 | 1.00x | 9.51 — **not timing-closed** | 4cacb5c | none | Numbers from classic flow `sol1` (2026-11-24), reproduced line-for-line by unified component `pcam_base` (2026-11-25). Warnings: HLS 200-871 x6 (clock over budget), HLS 200-885 x10 (II violation from gmem ports), HLS 200-960 x5 (cannot flatten `CONV_COL`/`FC_OC`). Default `vitis` auto-pipelining still applied: conv1 `CONV_OC_CONV_ROW_CONV_COL` II=1 with 59 DSP; several load/copy loops II=1; `VITIS_LOOP_239_24`/`VITIS_LOOP_240_25` II=3 (gmem-limited). |
| 01 | 0.993x | 9.44 — **not timing-closed** | 1ee636a | none | **Slower, +221,160 cycles/tile (+0.70%).** conv2 +147,456 and conv3 +73,728: inner `CONV_IC_CONV_KH_CONV_KW` depth 7 -> 9 (still II=1), so +2 cycles per output pixel. conv1 -24 (iteration latency 50 -> 26 (log Depth 51 -> 27), DSP 59 -> 15, no directive). conv4/conv5, load, pools unchanged. DSP 69 -> 29, BRAM_18K 292 -> 297, LUT -1,849, FF -3,397. HLS 200-960 x5 **still present** (`CONV_COL` in conv2-5 + `FC_OC`), so the padding did not make the nest perfect. Warnings: HLS 200-871 x7, 200-1016 x7, 200-885 x10, 200-960 x5, RTGEN 206-101 x5, SYN 201-103 x11; XFORM 203-561 x0 (was 27). `ZB_*` border stores deleted by the front end (border is zero via BRAM init). Archived as `run01_padfix_*`. See run 01 notes. |
| 02 | n/a (no csynth report) | n/a (no csynth report) | 1ee636a (source); config in this commit | `syn.directive.unroll=location=conv3x3_requant/CONV_KH`<br>`syn.directive.unroll=location=conv3x3_requant/CONV_KW` | **did not converge — killed at 60 min (watchdog console, not archived) scheduling conv4; auto-pipeline moved to `CONV_OC_CONV_ROW_CONV_COL` and fully unrolled `CONV_IC`.** No `pcam_infer_csynth.rpt`; no RTL. Performance (step 3) array partition reached 1,628,713 instructions (HLS 200-1995 WARNING). conv1-3 reached II=1 in scheduler messages only (not a report). Warnings (partial, run killed): HLS 200-885 x10, SYN 201-103 x7, 200-871 x1, 200-1016 x1, 200-960 x1 (`FC_OC` only; `CONV_COL` x4 gone), 200-1995 x1. Bit-exact is C-level only. Archived as `run02_unroll_k_*`. See run 02 notes. |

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

### (next dead end goes here)

## Run ladder (02 run; 03+ planned)

Run 02 has been run; 03 onward are planned, not yet run. Each is one
logical change in the next clone's `hls_config.cfg`.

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
- ~~**03 `partition_window`** — partition the weight array dims 3,4 complete
  and the input dims 2,3 cyclic 3. Planned; may be adjusted from run 02's
  report.~~ *Superseded by run 02:* the tool inferred weight partitions
  complete on dims 2,3,4 and input cyclic 3 on dims 2,3 by itself.
  Revisit later if run 03 `pipe_ic` drops these inferred partitions.
- ~~**04 `unroll_ic`** — unroll `CONV_IC` factor 4.~~ *Superseded by
  run 02:* `CONV_IC` was already unrolled completely. Revisit later on top
  of run 03 `pipe_ic`.
- **05 `partition_fm`** — partition feature maps cyclic 4 on the channel
  dimension.
- **06 `pipeline_col`** — pipeline `CONV_COL` II=1.

The architect's arithmetic projects a ceiling of ~90 MAC/cycle for this
ladder (arithmetic, not a synthesis result). Load (27,725 cycles), pools
(66,837 cycles) and conv1 are post-06 targets.
