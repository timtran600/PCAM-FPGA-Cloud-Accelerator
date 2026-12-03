# PCam INT8 CNN on the Alveo U280 — hardware handoff

This document is self-contained. It assumes only the files listed in
section 1, a Linux shell on the OCT build machine and FPGA node, Vitis
2023.2 with the U280 platform installed on the build machine, and XRT on
the FPGA node. It does not assume access to the source repository or its
history.

**What this is.** `pcam_infer` is an HLS kernel that classifies 96x96 RGB
histopathology tiles (PatchCamelyon test split, 32,768 tiles) with a
5-layer INT8 CNN. For every tile it writes two raw int32 logits; the score
is `logit[1] - logit[0]`. The reference for correctness is a pure-integer
model whose score for every tile is stored in `test_golden_scores.i32`.
**A hardware run passes only if every tile's score equals the golden
score exactly. There is no tolerance.** A run that is not bit-exact is a
failed run, whatever its speed.

**Status when this was written (2026-12-03).** Nothing has run on
hardware. No v++ link has been attempted for any version of this kernel,
so no achieved clock, utilization or timing figure exists. The XRT host
backend (`run_kernel_xrt.cpp`) has never been compiled against real XRT
headers; the first build may need small API fixes, and those belong in
that file only. The kernel's C++ source is bit-exact on all 32,768 test
tiles in C simulation, and its RTL is bit-exact in RTL co-simulation on
3-tile and 4-tile calls (the RTL simulator is too slow for more).

---

## 1. Files to carry

Create this layout on the OCT side (any parent directory; it is called
`$P` below). Every command in this document assumes it.

```
$P/
  xo/pcam_infer.xo                     the kernel (link input)
  link/link.cfg                        v++ connectivity (section 3)
  artifacts/weights/weights.bin        int8 weights + int32 requant params
  artifacts/weights/params.h           layer dimensions (host compile)
  artifacts/vectors/test_golden_scores.i32   golden scores, 32,768 x int32
  artifacts/vectors/test_tiles.bin     REGENERATED on the OCT side (section 2)
  host/host.cpp                        host program (CLI, I/O, compare, timing)
  host/run_kernel.hpp                  the kernel-call seam
  host/run_kernel_xrt.cpp              XRT backend (device, xclbin, buffers, run)
  host/pcam_blobs.hpp                  tile slicing, golden read, exact compare
  host/Makefile                        optional; section 4 gives the raw g++ line
  tb/weights_split.hpp                 weights.bin -> w_blob / p_blob split
  tools/data.py                        regenerates test_tiles.bin
  data/camelyonpatch_level_2_split_test_x.h5   PCam test images (HDF5)
  data/camelyonpatch_level_2_split_test_y.h5   PCam test labels (HDF5)
```

Copy each file from the source location below, then check its SHA-256
on the OCT side with `sha256sum <file>` before using it. A different
hash means a different file; stop and find out why.

| Put at `$P/...` | Copy from (source repo path) | Size (B) | SHA-256 |
|---|---|---:|---|
| `xo/pcam_infer.xo` | `phase3_cloud/xo/pcam_28_rd_outst64/pcam_infer.xo` | 10,078,136 | `055510029CDD0D9A2D78F7F897C74C954F96E1220583CD5BD2319D842CF3DDDD` |
| `artifacts/weights/weights.bin` | `artifacts/weights/weights.bin` | 139,512 | `35A4E7EA5509094696D2B2D6326B7E571CD07EBE043B6CD2A7B0E9AF2F277B65` |
| `artifacts/weights/params.h` | `artifacts/weights/params.h` | 734 | `3E18302E7535598896D186E8D784C5B640955C956E0D5FA94F4BE7C4D2025181` |
| `artifacts/vectors/test_golden_scores.i32` | `artifacts/vectors/test_golden_scores.i32` | 131,072 | `A4C0EA1B62BC9EB0F155957BDD6A4B5769788600806BF5B48291067B83F0291B` |
| `host/host.cpp` | `phase3_cloud/host/host.cpp` | 23,350 | `CAEB35D210B81DAAF6DD781279D2BC9D55BEC585951FA0DBC085C942075F47F7` |
| `host/run_kernel.hpp` | `phase3_cloud/host/run_kernel.hpp` | 4,232 | `05475CA470CA6704A3A46984563D1DE0FCAC544C979756CD579FA66F405E5CC4` |
| `host/run_kernel_xrt.cpp` | `phase3_cloud/host/run_kernel_xrt.cpp` | 9,772 | `9F9A1B3CB5D45233E37484F27D0767A548CFF5109862106152ECFFC686D9A99E` |
| `host/pcam_blobs.hpp` | `phase3_cloud/host/pcam_blobs.hpp` | 16,280 | `E32965D42C36D706E68275FC7493735FDB534E456B388A5C8C5EFC749F9C39C4` |
| `host/Makefile` | `phase3_cloud/host/Makefile` | 2,945 | `9F152FBE770CF1FFDAFC6334727605374FBA0A1226CEF8BD792A1AA346EA1F58` |
| `tb/weights_split.hpp` | `phase2_hls/tb/weights_split.hpp` | 8,327 | `946C96DDC2AE277174B7256420915341B7206A3CF196BCD6143D508E098034DA` |
| `link/link.cfg` | `phase3_cloud/xclbin/link.cfg` (or type it from section 3.2) | 2,700 | `0A8AC599CB4F9C8431902D1A85662C3803B26289C86ABADC1BA059049814B542` |
| `tools/data.py` | `phase1_software/data.py` | 6,545 | `2920F0D8E51FD5717395878C862AE2DA6120722A4DFB077C7E9815C79DB69DD1` |

**Do not copy `test_tiles.bin`** (864 MiB). Regenerate it (section 2) and
check its hash against the value there.

The HDF5 files are the public PCam release
(https://github.com/basveeling/pcam), gunzipped. Only the two `test`
files are needed.

### Which `.xo` this is

`pcam_infer.xo` is DSE run 28 (`pcam_28_rd_outst64`), the shipping
design: a streamed (DATAFLOW) pipeline of the five conv layers, with
`num_read_outstanding=64` on the memory port.

- HLS 2023.2, part `xcu280-fsvh2892-2L-e`, clock target 3.33 ns (300 MHz).
- RTL co-simulation: 19,987 cycles per tile in steady state, plus a
  fixed cost per kernel call of about 162,000 cycles (mostly the weight
  load, which runs on every call). At an assumed 300 MHz that is about
  15,000 tiles/s for one compute unit on large calls, and about 607 us
  for a one-tile call. **This is not timing-closed**: the HLS estimate
  is 291.39 MHz (3.432 ns), below the 300 MHz target. The real clock
  comes from the link.
- HLS resource estimate: LUT 296,904, FF 475,295, BRAM_18K 207, URAM 0,
  DSP 1,177 (22.8% of the device's LUTs).
- Fallback: run 12, `phase3_cloud/xo/pcam_12_oc_conv2_part/pcam_infer.xo`
  (9,589,303 B, SHA-256
  `C7C07D85B5BB03C5B25B43A834145C8F79E84DA5A48BCC847A604B5111975393`),
  about 549 tiles/s at 300 MHz by the HLS estimate, never co-simulated. Its
  interface is the same, so everything below applies unchanged.
- Kernel interface (from `kernel.xml` inside the `.xo`): one AXI master
  `M_AXI_GMEM`, 512-bit, carrying `w_blob` / `p_blob` / `tiles` / `scores`
  (arguments 0-3, control offsets 0x10 / 0x1C / 0x28 / 0x34); `n_tiles`
  (argument 4, 32-bit) at 0x40 on `S_AXI_CONTROL`; `ap_ctrl_chain`.

---

## 2. Regenerate `test_tiles.bin` (any Linux machine with Python 3.10)

`data.py` imports `torch` at module load, so it needs `torch`, `h5py` and
`numpy`. A CPU-only torch is enough; no GPU is used.

```
python3 -m venv $P/venv && . $P/venv/bin/activate
pip install torch --index-url https://download.pytorch.org/whl/cpu
pip install numpy h5py
cd $P
python tools/data.py --root ./data --dump-bin ./artifacts/vectors/test_tiles.bin
sha256sum artifacts/vectors/test_tiles.bin
```

Expected: `wrote ./artifacts/vectors/test_tiles.bin: 32768 tiles x 27648 B
= 864.0 MiB`, size 905,969,664 B, SHA-256
`3CE4BC8EBCCF2A881AC43017188AB08FD81157589A02F5AEAC324201317D9F57`.
It also writes `test_tiles.bin.labels.u8`, which the hardware test does
not use.

If the hash differs, stop: the golden scores apply only to these exact
bytes. Layout: tile `i` is bytes `[i*27648, (i+1)*27648)`, uint8, CHW
(3 x 96 x 96), contiguous.

---

## 3. Link (OCT build machine; expected to take hours)

### 3.1 Confirm the platform

```
source /tools/Xilinx/Vitis/2023.2/settings64.sh     # adjust to the install path
platforminfo -l | grep -i u280
```

The expected name is `xilinx_u280_gen3x16_xdma_1_202211_1`. **This name
has not been confirmed on OCT.** Use whatever U280 platform `platforminfo`
lists, and it must match the shell flashed on the card (on the FPGA
node, `xbutil examine` shows it). Below, `$PLATFORM` is that name.

### 3.2 Connectivity config

`$P/link/link.cfg` (comments omitted; the file from the repo has them):

```
[connectivity]
nk=pcam_infer:1:pcam_infer_1
sp=pcam_infer_1.m_axi_gmem:HBM[0]
slr=pcam_infer_1:SLR0
```

- One compute unit. The kernel has one AXI master, `m_axi_gmem`
  (512-bit), carrying all four buffer arguments, so all four must sit
  in the same memory bank.
- `HBM[0]` is one 256 MiB HBM pseudo-channel. Per call the host allocates
  weights (134,320 B), params (5,192 B), tiles (`--block` x 27,648 B; the
  default 8,192 tiles is 216 MiB) and scores (`--block` x 8 B). That fits
  one pseudo-channel at `--block 8192`. Above about 9,700 tiles it does
  not; use `HBM[0:1]` then.
- If HBM mapping fails, `DDR[0]` is the fallback: replace `HBM[0]` with
  `DDR[0]`.
- If v++ rejects the port-level `sp=` form, use the per-argument form
  with all four arguments on the same bank:

  ```
  sp=pcam_infer_1.w_blob:HBM[0]
  sp=pcam_infer_1.p_blob:HBM[0]
  sp=pcam_infer_1.tiles:HBM[0]
  sp=pcam_infer_1.scores:HBM[0]
  ```

### 3.3 Link command

```
cd $P/link
v++ -l -t hw \
    --platform $PLATFORM \
    --kernel_frequency 300 \
    --config link.cfg \
    --save-temps \
    --report_level 2 \
    -o pcam_infer.xclbin \
    ../xo/pcam_infer.xo 2>&1 | tee link.log
sha256sum pcam_infer.xclbin ../xo/pcam_infer.xo | tee link_hashes.txt
```

### 3.4 What to record from the link

| Item | Where |
|---|---|
| Achieved kernel clock | `xclbinutil --info -i pcam_infer.xclbin`, "Clocks" section (the kernel clock, e.g. `DATA_CLK`). v++ lowers the clock automatically if 300 MHz does not close; this value, not 300, is the clock. |
| Argument-to-bank mapping | `xclbinutil --info -i pcam_infer.xclbin`, kernel/connectivity section. All four arguments must be on the same bank. |
| Utilization | `_x/reports/link/imp/*_util_routed.rpt` |
| Timing (WNS, TNS) | `_x/reports/link/imp/*_timing_summary_routed.rpt`, "Design Timing Summary" |

**Every tiles/s figure must be quoted with the achieved clock** from
`xclbinutil --info`, never with the 300 MHz target or the HLS estimate.

---

## 4. Host build (against XRT)

The XRT host needs C++17 and nothing from Vitis HLS (no `ap_int.h`).

```
source /opt/xilinx/xrt/setup.sh          # sets $XILINX_XRT
cd $P/host
mkdir -p build
g++ -std=c++17 -O2 -Wall \
    -I../tb -I../artifacts/weights -I$XILINX_XRT/include \
    host.cpp run_kernel_xrt.cpp \
    -o build/host \
    -L$XILINX_XRT/lib -lxrt_coreutil -pthread
```

Equivalent with the Makefile:

```
make host ART=../artifacts TB_DIR=../tb
```

- `-I../tb` is for `weights_split.hpp`, and `-I../artifacts/weights` is
  for `params.h`. `pcam_blobs.hpp` includes `weights_split.hpp`, which
  includes `params.h`.
- If the first build fails on an XRT API signature, fix
  `run_kernel_xrt.cpp` only. Do not touch `host.cpp`, `pcam_blobs.hpp` or
  `weights_split.hpp`. Those are shared with the CPU build that verified
  the host logic.

---

## 5. Run on the FPGA node, in order

Do these in this order. Stop at the first step that fails, and keep its
log. `<bdf>` is the card's PCIe address from `xbutil examine`.

```
# 0. Environment
source /opt/xilinx/xrt/setup.sh
cd $P
mkdir -p results
xbutil --version            | tee results/env.txt
xbutil examine              | tee -a results/env.txt    # note <bdf> and the shell name

# 1. Cold start: clear the card so the next load is a real download
xbutil reset --device <bdf>
#    (or program a different xclbin first)

# 2. Program the kernel
xbutil program --device <bdf> --user link/pcam_infer.xclbin
xbutil examine --device <bdf> | tee results/after_program.txt   # loaded xclbin UUID must be pcam_infer's

# 3. Fresh-load test: one checked pass over all 32,768 tiles, no warm-up
host/build/host --xclbin link/pcam_infer.xclbin --artifacts artifacts \
    --device 0 --fresh-load-test 2>&1 | tee results/01_fresh_load.log
#    must print "PASS: 32768/32768 tiles bit-exact against the golden model" and exit 0

# 4. Negative tests: both MUST fail with exit 1, proving the check can fail
host/build/host --xclbin link/pcam_infer.xclbin --artifacts artifacts \
    --device 0 --n-tiles 8 --block 3 --test-skip-kernel 2>&1 | tee results/02_neg_skip.log
host/build/host --xclbin link/pcam_infer.xclbin --artifacts artifacts \
    --device 0 --first 200 --n-tiles 6 --block 4 --test-corrupt-golden 205 2>&1 | tee results/03_neg_corrupt.log

# 5. Full timed run: 1 warm-up, 5 timed passes, all compared
host/build/host --xclbin link/pcam_infer.xclbin --artifacts artifacts \
    --device 0 --block 8192 --warmup 1 --reps 5 2>&1 | tee results/04_full.log

# 6. Per-call sweep (n_tiles 1, 64, 1024, 8192)
host/build/host --xclbin link/pcam_infer.xclbin --artifacts artifacts \
    --device 0 --block 8192 --sweep 2>&1 | tee results/05_sweep.log

# 7. Second cold load: repeat steps 1-3 once, writing 06_fresh_load2.log
```

If the build machine and the FPGA node are different machines, copy
`link/pcam_infer.xclbin` and `host/build/host` to the node, and also the
`artifacts/` directory with the regenerated `test_tiles.bin`. Check the
`.xclbin` hash against `link_hashes.txt`.

### Why the cold start matters

In run 28 the zero padding is produced by logic (a literal 0 for every
tap outside the image), and the weights are reloaded on every call, so
no known part of the result depends on memory contents left from the
bitstream or from an earlier call. (The run 12 fallback does depend on
bitstream-zeroed padding memory.) The cold start is kept as a check of
that claim. The check that matters is several kernel invocations after a
fresh `.xclbin` load, every one bit-exact. XRT skips the
download if an `.xclbin` with the same UUID is already loaded, and
`xbutil program` with the same file may be skipped as well. Step 1
forces a real download, and step 2's `xbutil examine` (or `dmesg`)
confirms it. The host program cannot tell whether the card was
reprogrammed.

### Host exit codes

| Code | Meaning |
|---|---|
| 0 | Every compared tile bit-exact. |
| 1 | Mismatch, or a tile the kernel did not write. The first divergent tile is printed as global index, got and golden. |
| 2 | I/O or size error, or a bad argument. |
| 3 | XRT error, or the kernel was not COMPLETED within `--timeout-s` (default 600 s per call). |

**After exit 3** the kernel may still be running. Before anything else:

1. Run `xbutil examine --device <bdf> -r all` and check `dmesg` for
   XRT, ERT or CU errors.
2. Run `xbutil reset --device <bdf>`.
3. Redo steps 1-3, and trust no other run until step 3 passes.
4. Keep the exit-3 log.

**If any run is not bit-exact, stop.** Record the first divergent tile
index the host printed. Do not change anything to make it pass.

### What the host prints for timing

- `kernel exec`: kernel start to completion, summed over the calls of a
  pass. It includes XRT launch and completion latency, so it is not a
  device cycle count. Data is already on the device. This is the figure
  to compare with device-resident GPU timing.
- `run_kernel total`: the whole call, including the host memcpy into
  device buffers, the host-to-device sync, the kernel, and the scores
  readback. It is the figure to compare with GPU timing that includes
  copies, and it is pessimistic for the FPGA: blocks run one at a time
  and transfers do not overlap compute.
- File reads of `test_tiles.bin` and the setup are timed separately and
  sit outside both figures.
- The median over `--reps` timed passes is reported. Below 3 reps the
  host prints a warning that the median is not stable.

---

## 6. What to record and bring back

Keep the whole `results/` directory, the `link.log`, and
`link_hashes.txt`. Also record:

- the `.xo` SHA-256 (must equal section 1) and the `.xclbin` SHA-256;
- `$PLATFORM`, the XRT version, and the card's shell (`results/env.txt`);
- the achieved kernel clock (`xclbinutil --info`);
- utilization and WNS from the routed reports (section 3.4);
- the exact `host` command lines (they are in the logs above).

Every throughput figure quoted from this run uses the achieved clock and
comes from a log in `results/`. Do not quote a figure that was not
measured on the card.

---

## Appendix: repo-side builds (not needed on OCT)

Inside the source repository, `phase3_cloud/host/build_local.bat` builds
`selfcheck` and `host_cpu`, the CPU build of this same host program with
the kernel's C++ model, on the Windows development machine. The previous
version of this README (commit 15a420b) documents those local builds and
the host's timing fields in more detail.
