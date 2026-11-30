# phase3_cloud — U280 runbook

Phase 3 takes the Phase 2 `.xo`, links it into an `.xclbin` on the OCT
build VM, and runs the full PCam test split (32,768 tiles) on the U280. A
hardware run passes only if every tile's score equals
`artifacts/vectors/test_golden_scores.i32` exactly. There is no
tolerance.

**Status: nothing on hardware has been run or measured.** No link, no
`.xclbin`, no throughput figures exist yet.

```
phase3_cloud/
  host/
    pcam_blobs.hpp    weights.bin split, tile slicing, scoring, exact compare (no XRT)
    selfcheck.cpp     CPU-only checks; -DPCAM_EMUL builds the emul target
    pcam_host.cpp     XRT native-API host for the U280
    Makefile          selfcheck / emul / host (Linux, OCT VM)
    build_local.bat   selfcheck + emul on this Windows machine
  xclbin/
    link.cfg          v++ connectivity (HBM[0], SLR0), TBCs in comments
    README.md         link command, where clock/util/WNS are read
  xo/                 exported .xo per design point
  results/            one log per hardware run (see step 7)
```

`split_weights()` is a port of `phase2_hls/tb/tb_top.cpp`. Tile `i` is
the bytes `[i*27648, (i+1)*27648)` of `test_tiles.bin`, and the score is
`out[2i+1] - out[2i]`.

What emul and the hardware host share is the code in `pcam_blobs.hpp`:

- `split_weights()`;
- `TileFile` (slicing at 64-bit offsets);
- `read_golden()`;
- `run_batches()`: batching, the sentinel pre-fill of the output, the
  "not written" check, `score_of()` and the exact `compare()`;
- `cu_slice()` / `cu_cap()`. The hardware host uses these to split
  batches over CUs. emul has no CUs, so selfcheck unit-tests them
  instead.

What is **not** shared is the device I/O in `pcam_host.cpp`: BO
allocation, memcpy and sync, kernel start and wait, and the timeouts. An
emul pass says nothing about that code.

Blob sizes: `w_blob` = 134,320 int8 and `p_blob` = 1,298 int32 (5,192 B).
Together they make up weights.bin, 139,512 B.

## 1. Local: build and run selfcheck / emul (Windows)

```
C:\GitRepos\PCAMCNN\phase3_cloud\host\build_local.bat
```

This uses the MinGW g++ 8.3.0 that ships with Vitis HLS 2023.2, by full
path (`C:\Xilinx\Vitis_HLS\2023.2\tps\mingw\8.3.0\win64.o\nt\bin\g++.exe`).
The compile lines it runs are:

```
g++ -std=c++14 -O2 -Wall -static -I<repo>\artifacts\weights ^
    host\selfcheck.cpp -o host\build\selfcheck.exe

g++ -std=c++14 -O2 -static -DPCAM_EMUL ^
    -I<repo>\phase2_hls\src -I<repo>\artifacts\weights ^
    -IC:\Xilinx\Vitis_HLS\2023.2\include ^
    host\selfcheck.cpp <repo>\phase2_hls\src\pcam_infer.cpp -o host\build\emul.exe
```

Run:

```
host\build\selfcheck.exe --artifacts C:\GitRepos\PCAMCNN\artifacts [--dump-blobs DIR]
host\build\emul.exe      --artifacts C:\GitRepos\PCAMCNN\artifacts --tiles 1024 [--batch B]
host\build\emul.exe      --artifacts C:\GitRepos\PCAMCNN\artifacts --tiles 8 --skip-kernel
```

- selfcheck checks the file sizes, the blob sizes and the layer
  constants, and reads the last tile at its 64-bit offset. It also checks
  that:
  - `compare()` catches a flipped LSB, a short comparison, and a
    zero-tile comparison;
  - `run_batches()` fails tiles that a fake kernel left at the sentinel
    ("not written");
  - `cu_slice()` covers every tile exactly once, contiguously and within
    the cap, for K = 1, 2 and 3.

  `--dump-blobs DIR` writes `w_blob.bin` and `p_blob.bin`.
- emul uses the C++ kernel (`phase2_hls/src/pcam_infer.cpp`) as the
  device. It prints `PASS: N/N tiles bit-exact against the golden model`
  only if all N tiles match. It runs at about 1 s/tile at -O2, so 1,024
  tiles takes about 17 min. `--skip-kernel` is the negative test: the
  kernel is not called, so the run must FAIL with "not written" and exit
  1.

On Linux the equivalent is `make selfcheck` and
`make emul HLS_INC=<Vitis_HLS 2023.2>/include`.

## 2. What goes to the OCT build VM

**OPEN: the transfer route is undecided.** CLAUDE.md §1 says
`artifacts/` is the only directory that crosses to the OCT VM. User
decision D2 (DSE_LOG.md "Hardware handoff") adds the `.xo` as a handoff
and says `test_tiles.bin` is regenerated on the OCT side, not copied. D2
leaves open how the host source, `artifacts/weights/` and the golden
scores get there. The user decides this. The list below is what the run
needs, whatever route it takes.

| File | Size (B) | SHA-256 |
|---|---:|---|
| `artifacts/weights/weights.bin` | 139,512 | `35A4E7EA5509094696D2B2D6326B7E571CD07EBE043B6CD2A7B0E9AF2F277B65` |
| `artifacts/weights/params.h` (needed to compile the host) | 734 | `3E18302E7535598896D186E8D784C5B640955C956E0D5FA94F4BE7C4D2025181` |
| `artifacts/vectors/test_tiles.bin` | 905,969,664 | `3CE4BC8EBCCF2A881AC43017188AB08FD81157589A02F5AEAC324201317D9F57` |
| `artifacts/vectors/test_golden_scores.i32` | 131,072 | `A4C0EA1B62BC9EB0F155957BDD6A4B5769788600806BF5B48291067B83F0291B` |
| `phase3_cloud/xo/pcam_11b_oc_conv1_part/pcam_infer.xo` (**link target**) | 8,587,376 | `2EB9B15FC3BB88114C2827BE2011B822C4C21EBDDD2F5DEAA4901B4277F719B3` |
| `phase3_cloud/xo/pcam_09_icperlayer/pcam_infer.xo` (fallback) | 8,323,690 | `349F740F83F7A6EF1A1344BA030782D53B50723A01327DE0B304C56C99357CC8` |
| `phase3_cloud/xo/pcam_06_unroll_ic16/pcam_infer.xo` (second fallback) | 9,305,981 | `527E55A6114D49FD9E0AE94BDC2C02F915C9360DCCBEC21CCA277578AF2210BC` |
| `phase3_cloud/host/` (3 sources: `pcam_blobs.hpp`, `selfcheck.cpp`, `pcam_host.cpp`; plus `Makefile` and `build_local.bat`) | small | — |

Link **run 11b's `.xo`**: it is the shipping candidate in DSE_LOG.md
"Hardware handoff" (run 11b `.xo` provenance). If 11b fails the link or
the hardware test, fall back to run 09, then to run 06. All three `.xo`
files have the same kernel interface: one `M_AXI_GMEM`, 512-bit, args at
0x10 / 0x1C / 0x28 / 0x34, `n_tiles` at 0x40. The host and `link.cfg`
work with any of them unchanged.

If `test_tiles.bin` is regenerated on the OCT side (`data.py --dump-bin`),
its SHA-256 must equal the value above before anything is run against
it:

```
sha256sum artifacts/vectors/test_tiles.bin
```

A different hash means different tiles, and the golden scores no longer
apply to them.

## 3. Link (OCT VM; ask first, expected to take hours)

See `xclbin/README.md`. In short:

```
v++ -l -t hw --platform xilinx_u280_gen3x16_xdma_1_202211_1 \
    --kernel_frequency 300 --config link.cfg --save-temps --report_level 2 \
    -o pcam_infer.xclbin pcam_infer.xo
```

Confirm the platform name with `platforminfo -l` before running the link.
Afterwards, record the achieved clock (`xclbinutil --info`), the
utilization and the WNS.

## 4. Host build (OCT VM)

```
source /opt/xilinx/xrt/setup.sh
cd phase3_cloud/host
make selfcheck ART=<path to artifacts>  &&  ./build/selfcheck --artifacts <path to artifacts>
make host ART=<path to artifacts>
```

`make host` compiles with `-std=c++17 -I$XILINX_XRT/include` and links
with `-L$XILINX_XRT/lib -lxrt_coreutil -pthread`. `pcam_host.cpp` has
never been compiled against real XRT headers. It was only syntax-checked
against stub headers on the Windows machine, so expect possible
API-signature fixes on the first build.

## 5. Fresh-load test

```
./build/pcam_host --xclbin pcam_infer.xclbin --artifacts <art> --fresh-load-test --reps 1
```

The test loads the xclbin, then runs the same 64 tiles 5 times. Every run
must be bit-exact. It then runs the full set. Next it releases every
buffer and kernel handle, reloads the xclbin, and repeats the sequence.
Before every invocation, the scores buffer is reset to the "not written"
sentinel and synced to the device. Invocations 2-5 therefore cannot pass
on scores left over from invocation 1 or from an earlier process.

**The host cannot detect whether the card was actually reprogrammed.**
XRT skips the download when an xclbin with the same UUID is already
loaded. `xbutil program` with the same xclbin may be skipped as well;
confirm this on the OCT XRT version. "First load" is a cold start only if
the operator made it one:

1. Clear the card. Either run `xbutil reset --device <bdf>`, or program a
   **different** xclbin first.
2. Program `pcam_infer.xclbin`, or let `pcam_host` load it.
3. Confirm that the download happened. Check `xbutil examine --device
   <bdf>` for the loaded xclbin UUID, or `dmesg` for the xclbin download
   message.
4. Run the fresh-load test **before any other `pcam_host` run** on that
   load.

The "after reload" half of the test reloads the same UUID, so it is
probably not a cold start. It checks that releasing and re-creating every
buffer and kernel handle is clean.

## 6. Full run and timing

```
./build/pcam_host --xclbin pcam_infer.xclbin --artifacts <art> \
    --batch 8192 --reps 5 --device 0 [--sweep] 2>&1 | tee ../results/<run>.log
```

- All 32,768 tiles are read into host memory first, so file I/O is not
  timed.
- One untimed warm-up pass over the full set is bit-exact checked.
- Then R reps run. Each rep has two parts:
  - **kernel-only**: the tiles and the sentinel are uploaded untimed.
    The measured time is the host-observed start-to-wait interval,
    summed over the batches. That interval includes XRT launch and
    completion latency. It is **not** a device cycle count.
  - **end-to-end**: memcpy and sync to the device (tiles and sentinel),
    the run, sync back, scoring and compare.
  Every rep is compared exactly. The median is reported, together with
  the raw seconds and the tile count.
- Every kernel call whose output is checked first gets a fresh sentinel
  in its scores buffer, and a tile still holding the sentinel fails as
  "not written". This applies to full passes, reps, fresh-load
  invocations and every sweep call.
- `--sweep`: kernel-only time per call for n_tiles in {1, 64, 1024,
  8192}, and every call is compared. The kernel reloads all weights on
  every call, so the fixed per-call cost shows up as the intercept.
- `--ncu K`: one contiguous slice per CU (`cu_slice`), stitched by tile
  index. This needs a link with K CUs (`nk=pcam_infer:K:...`), which is
  not set up.
- `--timeout-s S` (default 600): the maximum wait for each kernel run.
  If the run is not COMPLETED by then, the host exits 3.
- Exit codes:
  - 0: bit-exact.
  - 1: mismatch or tile not written. The first such tile index is
    printed.
  - 2: I/O or size error, or the host is out of memory.
  - 3: XRT runtime error, or the kernel timed out.

If a hardware run is not bit-exact, stop. Report the first divergent
tile. Do not adjust anything to make it pass.

## 7. Results logging

Keep one log per run in `phase3_cloud/results/`, the full console output
via `tee`. Next to it, record:

- the `.xo` used and its SHA-256, and the `.xclbin` SHA-256;
- the platform name and the XRT version (`xbutil --version`);
- the achieved kernel clock from `xclbinutil --info`;
- utilization and WNS from the routed reports;
- the exact `pcam_host` command line.

Every tiles/s figure must be quoted with the achieved clock. Do not
quote a throughput figure that was not measured on the card.
