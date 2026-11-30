# phase2_hls — HLS kernel, unified Vitis 2023.2 component flow

The kernel source is `src/pcam_infer.{cpp,hpp}`. Its pragmas are the
`CONV_IC` unroll, whose factor is a per-layer template argument of
`conv3x3_requant` since DSE run 09, and the output-channel copy unrolls and
accumulator partition driven by the per-layer `OC_UNROLL` template argument
since DSE run 11 (see "What is shared" below). The
whole-network C simulation testbench is `tb/tb_top.cpp`, and it compares
every tile bit-exactly against `artifacts/vectors/test_golden_scores.i32`.

Each design point (the baseline and every DSE variant) is its own **HLS
component** in the unified Vitis workspace `workspace/`. A component is
configured by an `hls_config.cfg` file, not by a Tcl script.

```
phase2_hls/
  src/                      shared kernel source (all components compile it)
  tb/                       shared testbench
  workspace/                unified Vitis workspace  (vitis -w workspace)
    pcam_base/              baseline component, run 00, no directives
      hls_config.cfg        the component's configuration (tracked)
      vitis-comp.json       component descriptor (tracked)
      pcam_base/            build output (work_dir, gitignored)
    pcam_NN_shortname/      one directory per DSE run (e.g. pcam_01_padfix)
  reports/DSE_LOG.md        one row per synthesis run
  scripts/run_hls.tcl       DEPRECATED classic Tcl flow (kept for reference)
```

## Environment

Use Vitis **2023.2** only (CLAUDE.md §3). Open a shell where it is set up:

```
call C:\Xilinx\Vitis\2023.2\settings64.bat
```

Do this in a plain shell, not one with the Python `pcam_env` venv activated.

Open the workspace in the IDE: `vitis -w C:\GitRepos\PCAMCNN\phase2_hls\workspace`.
Every command below also works headless and edits the same files the IDE uses.

## The baseline component (`workspace/pcam_base/hls_config.cfg`)

| Key | Value | Why |
|---|---|---|
| `part` | `xcu280-fsvh2892-2L-e` | U280 |
| `clock` | `3.33ns` | 300 MHz target |
| `flow_target` | `vitis` | **Must be set.** The unified default is `vivado`, which changes interface defaults and the numbers. |
| `syn.top` | `pcam_infer` | |
| `syn.file` / `tb.file` | `../../src/pcam_infer.cpp`, `../../tb/tb_top.cpp` | Relative to the config file's own directory, so they point at the shared source. |
| `syn.file_cflags` | `-I…/phase2_hls/src -I…/artifacts/weights -std=c++14` | Absolute `-I` paths, because compiles run from deep build directories. |
| `syn.file_csimflags` | `-O2` | Applies to C simulation only. It does not reach synthesis. |
| `tb.file_cflags` | same as `syn.file_cflags`, plus `-O2` | The testbench is only ever compiled for csim. |
| `csim.O` | `true` | Optimized csim build ("release mode"). |
| `csim.argv` | `16 C:/GitRepos/PCAMCNN/artifacts` | Tile count, then the absolute artifacts path. |
| `package.output.format` / `package.output.syn` | `xo` / `true` | Tool defaults. `v++ -c` packages an `.xo` after synthesis. |

`-O2` comes from the csim flags. `csim.O` alone is not enough: in 2023.2 the
generated csim makefile drops the optimisation level, so without `-O2` the
build runs at gcc's `-O0`.

The baseline has **no `syn.directive.*` lines**. It must stay that way.

## Run csim (bit-exact check against the golden model)

From the component directory:

```
cd /d C:\GitRepos\PCAMCNN\phase2_hls\workspace\pcam_base
vitis-run --mode hls --csim --config hls_config.cfg --work_dir pcam_base
```

- **Pass:** `PASS: N/N tiles bit-exact against the golden model` and
  `CSim done with 0 errors`.
- **Fail:** any `FAIL` line. Stop and report the first divergent tile. Never relax the
  comparison.
- **Tile count:** edit the first token of `csim.argv`. 16 is for quick checks.
  1,024 takes about 14 min at -O2.

`--work_dir` must equal the `work_dir` in that component's `vitis-comp.json`,
which is the component name. That way the IDE and the command line share
one build directory.

## Synthesize

```
cd /d C:\GitRepos\PCAMCNN\phase2_hls\workspace\pcam_base
v++ -c --mode hls --config hls_config.cfg --work_dir pcam_base
```

The report lands in `<component>/<work_dir>/hls/syn/report/pcam_infer_csynth.rpt`.
Copy the numbers from there into `reports/DSE_LOG.md`.

## Creating DSE variant N

Each variant is a copy of its parent component that differs **only** by
directives in its own `hls_config.cfg`. CLAUDE.md allows one change per
synthesis run. Name variants `pcam_NN_shortname` (e.g. `pcam_01_padfix`),
where `NN` is the DSE_LOG run number. Runs are numbered from 00, which is
`pcam_base`. Each run is cloned from the previous run's component.

### 1. Clone the parent

The clone copies the parent's build directory into `<clone>/<parent>/`
(observed with `clone_component` on 2023.2). Delete that directory after
every clone. Then set the clone's `csim.argv` tile count to 1024, so that
its csim is the 1,024-tile verification run. Clone and config
behaviour below was verified with the 2023.2 Python CLI. The IDE's own clone
menu entry was not tested.

- **Headless (verified):** run `vitis -s clone.py` with:

  ```python
  import vitis
  c = vitis.create_client()
  c.set_workspace(r"C:/GitRepos/PCAMCNN/phase2_hls/workspace")
  c.clone_component(name="pcam_base", new_name="pcam_01_padfix")
  vitis.dispose()
  ```

  The clone receives its own copy of `hls_config.cfg`, and a
  `vitis-comp.json` with its own `name` and `work_dir`. `vitis.dispose()`
  can leave a `RigelApp` Java server running that holds `workspace/.lock`.
  If a later `vitis` run reports the workspace "already in use", end that
  process.

- **By hand:** this is equivalent. Copy `hls_config.cfg` and `vitis-comp.json` into
  `workspace/pcam_NN_shortname/`, and set `"name"` and `"work_dir"` in the JSON to
  `pcam_NN_shortname`. Do not copy the parent's build directory.

### 2. Add exactly one change

Add a `syn.directive.*` line to the variant's `hls_config.cfg`. The value
syntax is the one the installed IDE schema documents. For example:

```
syn.directive.pipeline=location=conv3x3_requant/CONV_COL II=1
```

Locations use the loop labels in `src/pcam_infer.cpp` (`CONV_OC`, `CONV_ROW`,
`CONV_COL`, `CONV_IC`, `CONV_KH`, `CONV_KW`, `TILE_LOOP`, `LOAD_TILE`, …).
The directive lives only in that variant's config. Every other component is
unaffected.

Check the first synthesis log of each new variant for its `Applying ini
'syn.directive…'` line. Then check the effect it should have, such as the
loop's pipelining result. As of the migration, the directive syntax was
confirmed to be accepted by the config parser, but its effect has not yet
been confirmed in a synthesis run.

### 3. Run csim, then synthesize

Use the two commands above with `--work_dir pcam_NN_shortname`. A directive must
never change results. Re-verify with csim (1,024 tiles) and record
bit-exact yes or no in the log.

### 4. Log the row

Add the row to `reports/DSE_LOG.md`:
- the component name;
- its parent;
- the directive line, verbatim;
- the source revision it was built from.

## What is shared, and what that implies

All components read the **same** `src/` and `tb/` at build time. Nothing is
copied. As a result:

- **A directive change is private to one variant.** That is why DSE knobs go
  in `syn.directive.*` rather than as a `#pragma` in the shared source, with
  one exception.
- **Exception (since DSE run 09): the `CONV_IC` unroll factor** is a
  per-layer template argument of `conv3x3_requant` in `src/pcam_infer.cpp`
  (`#pragma HLS UNROLL factor=IC_UNROLL`, set at the five call sites),
  because a cfg directive on `conv3x3_requant/CONV_IC` applies one factor to
  all five conv instances. Components from run 09 on must not also carry a
  `syn.directive.unroll` on `CONV_IC`.
- **Exception (since DSE run 11): the output-channel unroll `OC_UNROLL`** is
  a second per-layer template argument of `conv3x3_requant` (set at the five
  call sites; run 11: conv1 = 4, conv2-5 = 1; run 12: conv1 = conv2 = 4,
  conv3-5 = 1). `CONV_OC` steps over groups
  of `OC_UNROLL` channels, and the in-source `#pragma HLS UNROLL` on
  `CONV_BIAS`, `CONV_U` and `CONV_REQ` plus `#pragma HLS ARRAY_PARTITION
  variable=acc complete` build the copies, which share one input-window
  read inside `CONV_KW`. It is in source for the same reason as
  `IC_UNROLL`: the copy loop is a code-structure change and its factor is
  per layer. Components from run 11 on must not carry cfg directives on
  `CONV_OC`, `CONV_BIAS`, `CONV_U` or `CONV_REQ`.
- **Reproducing rows 00-10:** every row before 09 used source without the
  in-source UNROLL, and rows 00-10 used source without `OC_UNROLL`, so
  rebuilding any of them from the current source does not reproduce its
  DSE_LOG row (rows 09-10: rebuild from `8557d67`, which has `IC_UNROLL`
  but not `OC_UNROLL`). Rows 05-07 would stack the source UNROLL on
  their cfg unroll, and rows 00-04 would pick up the source UNROLL too.
  - To rebuild a row, check out that row's own commit: row 00 from
    `4cacb5c` (source); the components were added in their run commits,
    e.g. 05 `fb88abc`, 06 `acce6b6`, 07 `826eac6`.
  - Alternatively, use any commit before `8557d67` that contains both the
    old source and the component cfg, such as `ff526e1`.
  - `1ee636a` alone has the old source but lacks the 05-07 components.
- **A source edit changes every component the next time it is built**, past
  variants included. Re-synthesizing an old variant after the source has
  changed does **not** reproduce its DSE_LOG row.
- **Structural source changes** (line buffers, DATAFLOW restructuring) need care:
  commit the source first, and record the commit hash in each DSE_LOG row.
  To reproduce an old row, check out that commit and rebuild the component.
- **Per-run source snapshots (read-only, for diffing).** Each run component
  folder holds `pcam_infer.cpp` / `pcam_infer.hpp` extracted byte-for-byte
  (`git show <commit>:phase2_hls/src/...`) from the source commit that run
  was synthesized with. They are **not compiled**: every cfg still points at
  `../../src/pcam_infer.cpp`, so editing a snapshot changes nothing. Compare
  runs with e.g. `git diff --no-index pcam_07_unroll_ic32/pcam_infer.cpp
  pcam_09_icperlayer/pcam_infer.cpp` (from `workspace/`).

  | Components | Source commit | cpp SHA-256 (prefix) |
  |---|---|---|
  | `pcam_base` (00) | `4cacb5c` | `3fc919bc5c9c` |
  | `pcam_01` .. `pcam_07` | `1ee636a` | `5a9dffe7cb43` |
  | `pcam_09`, `pcam_10` | `8557d67` | `82d1babd36ba` |
  | `pcam_11`, `pcam_11b` | `e4dcf72` | `8f8f67f1cac6` (= 11b `.xo` embedded source) |
  | `pcam_12_oc_conv2_part` | run 12 source commit (conv2 `OC_UNROLL=4`) | see DSE_LOG run 12 |

  `pcam_infer.hpp` is identical in all of them (unchanged since `7b6f826`).
  `pcam_conv_col_pipeline` is not a ladder run and has no snapshot. Run 08
  was export-only (run 06's component). A future run that edits `src/` must
  add its own snapshot in the same commit.

## Classic flow (deprecated)

`scripts/run_hls.tcl` and its `scripts/pcam_infer_prj/` (`sol1` = run 00
baseline) still work, and are kept only as the reference the migration was
verified against. Use the components above for new work.
