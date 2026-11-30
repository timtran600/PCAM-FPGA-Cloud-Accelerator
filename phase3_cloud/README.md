# phase3_cloud — U280 runbook

Phase 3 takes the Phase 2 `.xo`, links it into an `.xclbin` on the OCT
build VM, and runs the full PCam test split (32,768 tiles) on the U280. A
hardware run passes only if every tile's score equals
`artifacts/vectors/test_golden_scores.i32` exactly. There is no
tolerance.

**Status: nothing on hardware has been run or measured.** No link, no
`.xclbin`, no throughput figures exist yet. The XRT backend
(`host/run_kernel_xrt.cpp`) is written but has never been compiled
against real XRT headers or run.

```
phase3_cloud/
  host/
    host.cpp            THE host program: CLI, file I/O, blocks, sentinel,
                        compare, timing, report, exit codes
    run_kernel.hpp      the seam: backend_open / run_kernel / backend_close
    run_kernel_cpu.cpp  CPU backend: calls pcam_infer() (phase2_hls/src)
    run_kernel_xrt.cpp  XRT backend: device, xclbin, BOs, sync, run, wait
    pcam_blobs.hpp      tile slicing, golden read, scoring, sentinel, exact
                        compare, run_pass() block loop, cu_slice (no XRT)
    selfcheck.cpp       CPU self-tests (split vs kernel offsets, compare,
                        run_pass, cu_slice)
    Makefile            selfcheck / host_cpu / host (Linux, OCT VM)
    build_local.bat     selfcheck + host_cpu on this Windows machine
  xclbin/
    link.cfg            v++ connectivity (HBM[0], SLR0), TBCs in comments
    README.md           link command, where clock/util/WNS are read
  xo/                   exported .xo per design point
  results/              one log per hardware run (see step 7)

phase2_hls/tb/weights_split.hpp   the ONE weights.bin -> w_blob/p_blob split,
                                  used by tb_top.cpp AND host.cpp
phase2_hls/src/pcam_infer.hpp     kernel signature and blob offsets
```

## What the CPU build proves about the hardware build

`host.cpp` is compiled into two programs that differ only in which
`run_kernel_*.cpp` is linked:

| target | kernel |
|---|---|
| `host_cpu` | `run_kernel_cpu.cpp`: `pcam_infer()` from `phase2_hls/src/pcam_infer.cpp`, called as a C++ function (raw types copied element-by-element into `ap_int` vectors; `sizeof(ap_int<8>) == 1` is not assumed) |
| `host` | `run_kernel_xrt.cpp`: XRT native API on the U280 |

The only code that differs is the bodies of `backend_open()`,
`run_kernel()` and `backend_close()` (`run_kernel.hpp`). Everything else
— the weights split, block reads, sentinel fill, scoring, exact compare,
timing and exit codes — is the same compiled source. A `host_cpu` PASS
therefore exercises every line of the hardware program except the XRT
device I/O (BO allocation, memcpy/sync, kernel start and wait, timeout).

The weights.bin split is `phase2_hls/tb/weights_split.hpp`, the same
function `tb_top.cpp` calls in csim. It sits next to `tb_top.cpp` so the
csim flow finds it with no new `-I` flag (quote-include searches the
including file's directory first); the host builds add
`-I phase2_hls/tb`. There is no second copy.

Tile `i` is the bytes `[i*27648, (i+1)*27648)` of `test_tiles.bin`, and
the score is `out[2i+1] - out[2i]`. Blob sizes: `w_blob` = 134,320 int8
and `p_blob` = 1,298 int32 (5,192 B), together weights.bin, 139,512 B.

## 1. Local: build and run selfcheck / host_cpu (Windows)

```
C:\GitRepos\PCAMCNN\phase3_cloud\host\build_local.bat
```

This uses the MinGW g++ 8.3.0 that ships with Vitis HLS 2023.2, by full
path (`C:\Xilinx\Vitis_HLS\2023.2\tps\mingw\8.3.0\win64.o\nt\bin\g++.exe`).
The compile lines it runs are:

```
g++ -std=c++14 -O2 -Wall -static ^
    -I<repo>\phase2_hls\tb -I<repo>\artifacts\weights -I<repo>\phase2_hls\src ^
    -isystem C:\Xilinx\Vitis_HLS\2023.2\include ^
    host\selfcheck.cpp -o host\build\selfcheck.exe

g++ -std=c++14 -O2 -static ^
    -I<repo>\phase2_hls\tb -I<repo>\artifacts\weights -I<repo>\phase2_hls\src ^
    -IC:\Xilinx\Vitis_HLS\2023.2\include ^
    host\host.cpp host\run_kernel_cpu.cpp <repo>\phase2_hls\src\pcam_infer.cpp ^
    -o host\build\host_cpu.exe
```

Run:

```
host\build\selfcheck.exe --artifacts C:\GitRepos\PCAMCNN\artifacts [--dump-blobs DIR]
host\build\host_cpu.exe  --artifacts C:\GitRepos\PCAMCNN\artifacts --n-tiles 1024
host\build\host_cpu.exe  --artifacts C:\GitRepos\PCAMCNN\artifacts --first 31768 --n-tiles 1000 --block 384
host\build\host_cpu.exe  --artifacts C:\GitRepos\PCAMCNN\artifacts --n-tiles 8 --block 3 --test-skip-kernel
host\build\host_cpu.exe  --artifacts C:\GitRepos\PCAMCNN\artifacts --first 200 --n-tiles 6 --block 4 --test-corrupt-golden 205
```

- selfcheck checks the file sizes and reads the last tile at its 64-bit
  offset. It checks the shared split two ways:
  - a synthetic weights.bin, written independently in
    `export.py::write_bin` order with every value encoding (layer,
    array, index), must land exactly where the kernel reads it
    (`WOFF_*`, `PB/PM/PS(POFF_*)` from `pcam_infer.hpp`);
  - on the real weights.bin, every requant shift must be in [1, 62].

  It also checks that `compare()` catches a flipped LSB and reports the
  index, got and golden, and refuses a short or zero-tile comparison;
  that `run_pass()` (host.cpp's block loop) reads the right blocks
  including a partial last one, and fails a kernel that writes nothing,
  one unwritten tile and one wrong score at the right index; and that
  `cu_slice()` covers every tile exactly once. `--dump-blobs DIR` writes
  `w_blob.bin` and `p_blob.bin`.
- host_cpu prints `PASS: N/N tiles bit-exact against the golden model`
  only if all N tiles were compared and matched. The single-threaded
  `ap_int` C model runs at about 1 tile/s, so 1,024 tiles take about
  17 min or longer on a loaded machine.
- `--test-skip-kernel` and `--test-corrupt-golden T` are the negative
  tests, and both must FAIL with exit 1. With `--test-skip-kernel`,
  `run_kernel()` is not called, so every tile stays at the sentinel and
  is reported as "not written". With `--test-corrupt-golden T`, the LSB
  of `golden[T]` is flipped in memory (no file is touched), and the run
  reports the first divergence at tile T.

On Linux the equivalent is `make selfcheck host_cpu HLS_INC=<Vitis_HLS 2023.2>/include`.

## 2. What goes to the OCT build VM

**OPEN: the transfer route is undecided.** CLAUDE.md §1 says
`artifacts/` is the only directory that crosses to the OCT VM. User
decision D2 (DSE_LOG.md "Hardware handoff") adds the `.xo` as a handoff
and says `test_tiles.bin` is regenerated on the OCT side, not copied. D2
leaves open how the host source (`phase3_cloud/host/` plus
`phase2_hls/tb/weights_split.hpp`), `artifacts/weights/` and the golden
scores get there. The user decides this. The list below is what the run
needs, whatever route it takes.

| File | Size (B) | SHA-256 |
|---|---:|---|
| `artifacts/weights/weights.bin` | 139,512 | `35A4E7EA5509094696D2B2D6326B7E571CD07EBE043B6CD2A7B0E9AF2F277B65` |
| `artifacts/weights/params.h` (needed to compile the host) | 734 | `3E18302E7535598896D186E8D784C5B640955C956E0D5FA94F4BE7C4D2025181` |
| `artifacts/vectors/test_tiles.bin` (**regenerate on OCT, do not copy**) | 905,969,664 | `3CE4BC8EBCCF2A881AC43017188AB08FD81157589A02F5AEAC324201317D9F57` |
| `artifacts/vectors/test_golden_scores.i32` | 131,072 | `A4C0EA1B62BC9EB0F155957BDD6A4B5769788600806BF5B48291067B83F0291B` |
| `phase3_cloud/xo/pcam_11b_oc_conv1_part/pcam_infer.xo` (**link target**) | 8,587,376 | `2EB9B15FC3BB88114C2827BE2011B822C4C21EBDDD2F5DEAA4901B4277F719B3` |
| `phase3_cloud/xo/pcam_09_icperlayer/pcam_infer.xo` (fallback) | 8,323,690 | `349F740F83F7A6EF1A1344BA030782D53B50723A01327DE0B304C56C99357CC8` |
| `phase3_cloud/xo/pcam_06_unroll_ic16/pcam_infer.xo` (second fallback) | 9,305,981 | `527E55A6114D49FD9E0AE94BDC2C02F915C9360DCCBEC21CCA277578AF2210BC` |
| `phase3_cloud/host/` (`host.cpp`, `run_kernel.hpp`, `run_kernel_cpu.cpp`, `run_kernel_xrt.cpp`, `pcam_blobs.hpp`, `selfcheck.cpp`, `Makefile`, `build_local.bat`) (**XRT build**) | small | — |
| `phase2_hls/tb/weights_split.hpp` (the shared split) (**XRT build**; `make TB_DIR=`) | small | — |
| `phase2_hls/src/pcam_infer.hpp` (only for `selfcheck` / `host_cpu`, not for the XRT build; `make HLS_SRC=`) | small | — |
| `phase2_hls/src/pcam_infer.cpp` (only for `host_cpu` on the VM) | small | — |

The XRT build (`make host`) needs only `phase3_cloud/host/`,
`phase2_hls/tb/weights_split.hpp` and `artifacts/weights/params.h`.
`selfcheck` and `host_cpu` also need `phase2_hls/src/pcam_infer.hpp`
and Vitis HLS `ap_int.h`, and `host_cpu` needs `pcam_infer.cpp` as well.

Link **run 11b's `.xo`**: it is the shipping candidate in DSE_LOG.md
"Hardware handoff" (run 11b `.xo` provenance). If 11b fails the link or
the hardware test, fall back to run 09, then to run 06. All three `.xo`
files have the same kernel interface: one `M_AXI_GMEM`, 512-bit, args at
0x10 / 0x1C / 0x28 / 0x34, `n_tiles` at 0x40. The host and `link.cfg`
work with any of them unchanged.

Regenerate `test_tiles.bin` on the OCT side, and check that its SHA-256
equals the value above before running anything against it:

```
python phase1_software/data.py --root ./data --dump-bin ./artifacts/vectors/test_tiles.bin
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
make selfcheck HLS_INC=<Vitis_HLS 2023.2>/include ART=<artifacts>  &&  ./build/selfcheck --artifacts <artifacts>
make host ART=<artifacts>
```

`make host` compiles `host.cpp run_kernel_xrt.cpp` with
`-std=c++17 -I$XILINX_XRT/include -I$(TB_DIR) -I$(ART)/weights` and links
with `-L$XILINX_XRT/lib -lxrt_coreutil -pthread`. It does not need
`ap_int.h`. `run_kernel_xrt.cpp` has never been compiled against real
XRT headers. It was only syntax-checked (g++ 8.3.0 `-std=c++17
-fsyntax-only`) against minimal stub headers on the Windows machine, so
expect possible API-signature fixes on the first build. Any such fix
belongs in `run_kernel_xrt.cpp` only.

If the VM has Vitis HLS 2023.2, `make host_cpu HLS_INC=...` followed by
a short `./build/host_cpu --artifacts <art> --n-tiles 16` checks the
regenerated `test_tiles.bin` and the copied weights/golden files with
the same program before the card is involved.

## 5. Fresh-load test

```
./build/host --xclbin pcam_infer.xclbin --artifacts <art> --fresh-load-test
```

`--fresh-load-test` runs exactly one checked pass over the slice, with
no warm-up, no timed reps and no sweep. It is meant as the first run
after a cold load. As before every call, the scores buffer is set to the
"not written" sentinel and synced to the device first, so the run cannot
pass on scores left over from an earlier process.

**The host cannot detect whether the card was actually reprogrammed.**
XRT skips the download when an xclbin with the same UUID is already
loaded. `xbutil program` with the same xclbin may be skipped as well;
confirm this on the OCT XRT version. "First load" is a cold start only if
the operator made it one:

1. Clear the card. Either run `xbutil reset --device <bdf>`, or program a
   **different** xclbin first.
2. Program `pcam_infer.xclbin`, or let `host` load it.
3. Confirm that the download happened. Check `xbutil examine --device
   <bdf>` for the loaded xclbin UUID, or `dmesg` for the xclbin download
   message.
4. Run the fresh-load test **before any other `host` run** on that load.

To check a second load, repeat steps 1-4.

## 6. Full run and timing

```
./build/host --xclbin pcam_infer.xclbin --artifacts <art> \
    --block 8192 --warmup 1 --reps 5 --device 0 [--sweep] 2>&1 | tee ../results/<run>.log
```

Each pass reads `test_tiles.bin` in blocks of `--block` tiles (default
8,192, which is 216 MiB) into one host buffer, laid out the way HBM
holds the tiles: contiguous, 27,648 B each, CHW. For each block, the
host fills the scores buffer with the sentinel, calls `run_kernel()`,
then scores and compares the tiles exactly. Warm-up passes are untimed
but still compared. Every timed pass is compared, and the median over
the timed passes is reported. Use `--reps 3` or more for any figure
that will be quoted. With fewer passes the host prints a warning that
the "median" is a single sample (or the mean of two).

**Timed region (printed by the host on every run):**

- **Inside `kernel exec`**: the `exec` part of each `run_kernel()` call.
  - XRT: kernel start to `run.wait()` returning COMPLETED, over all CUs.
    This includes XRT launch and completion latency. It is not a device
    cycle count.
  - CPU: the `pcam_infer()` call alone.
  - GPU pairing: device-resident timing, with the data already on the
    device. It excludes H2D and D2H. It includes the per-call XRT
    launch/completion latency and the kernel's per-call reload of all
    weights from device memory.
- **Inside `run_kernel total`**: each whole `run_kernel()` call, which is
  `prep + h2d + exec + d2h + post`.
  - XRT: `prep` is the memcpy of w, p, tiles and the sentinel into the
    mapped BOs. `h2d` is `bo.sync(TO_DEVICE)` of those four buffers (w
    and p are re-uploaded on every call, 139,512 B). `d2h` is the scores
    `bo.sync(FROM_DEVICE)`. `post` is the memcpy of the scores out.
  - CPU: `prep` and `post` are the raw-to-`ap_int` copies; `h2d` and
    `d2h` are 0.
  - GPU pairing: the GPU figure that includes host-to-device and
    device-to-host copies. This figure is pessimistic for the FPGA. It
    includes an extra host memcpy into the mapped BOs (`prep`), and the
    host does not overlap transfers with compute: blocks run one at a
    time.
- **Outside both, timed separately**: reading `test_tiles.bin` blocks
  (`file read`). The following are timed under `setup`: reading and
  splitting weights.bin, opening the tiles file and reading golden,
  host buffer allocation, and `backend_open` (device open, xclbin load
  and BO allocation on XRT).
- **Outside both, not timed on their own**: the sentinel fill,
  `score = logit[1] - logit[0]` and the exact compare. They are counted
  only in `pass wall`. `backend_close` is not timed.

A GPU comparison must say which of the two figures it is compared
against.

**Timer resolution.** On the Windows MinGW build (g++ 8.3.0),
`std::chrono::steady_clock` resolves only about 1 ms. Short intervals
such as prep, post and setup then read as 0 or 0.001 s. Windows CPU
timings are therefore for sanity only and must not be quoted. The OCT
Linux build has a nanosecond-resolution clock and is not affected.

Other options:

- `--sweep`: per-call time for n_tiles in {1, 64, 1024, 8192}, where
  each size is at most `--block` and the slice. Every call is compared.
  The kernel reloads all weights on every call, so the fixed per-call
  cost shows up as the intercept.
- `--first T --n-tiles N`: run the slice `[T, T+N)` instead of the whole
  file. Tile indices printed are global.
- `--ncu K`: each call is split into one contiguous slice per CU
  (`cu_slice`) inside the XRT backend, then stitched by tile index. This
  needs a link with K CUs (`nk=pcam_infer:K:...`), which is not set up.
- `--timeout-s S` (default 600): one deadline for each `run_kernel()`
  call, covering all CUs together, not S per CU. If any run is not
  COMPLETED by then, the host releases the backend and exits 3.

Exit codes:

- 0: bit-exact.
- 1: mismatch or tile not written. The host prints the count compared
  and the first divergent tile as global index, got and golden.
- 2: I/O or size error, bad argument, or the host is out of memory.
- 3: XRT/backend runtime error, or the kernel timed out.

On every exit path after `backend_open`, the host releases the device,
kernel and buffers (`backend_close`) before it returns. Nothing after
that point calls `exit()`, because XRT objects that are left to static
destruction can hang or crash.

**After exit 3**, the kernel may still be running, or it may have hung.
The handles were released while it was still in flight. Before you run
anything else on the card:

1. Run `xbutil examine --device <bdf>` (add `-r all` if needed). Check
   the device status and the loaded xclbin, and look in `dmesg` for
   XRT, ERT or CU errors.
2. Run `xbutil reset --device <bdf>`.
3. Run the fresh-load procedure again (section 5, steps 1-4), and do
   not trust any other run until it passes.
4. Keep the exit-3 log in `results/`, together with the `ert_cmd_state`
   the host printed.

If a hardware run is not bit-exact, stop. Report the first divergent
tile. Do not adjust anything to make it pass.

## 7. Results logging

Keep one log per run in `phase3_cloud/results/`, the full console output
via `tee`. Next to it, record:

- the `.xo` used and its SHA-256, and the `.xclbin` SHA-256;
- the platform name and the XRT version (`xbutil --version`);
- the achieved kernel clock from `xclbinutil --info`;
- utilization and WNS from the routed reports;
- the exact `host` command line.

Every tiles/s figure must be quoted with the achieved clock. Do not
quote a throughput figure that was not measured on the card.
