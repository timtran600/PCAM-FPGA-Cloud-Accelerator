# phase3_cloud/xclbin — v++ link

**Status: nothing here has been linked or measured yet.** No v++ link
has run for any design point, and no place-and-route data exists. Every
Fmax in `phase2_hls/reports/DSE_LOG.md` is an HLS estimate.

The link runs on the OCT build VM (Vitis 2023.2, U280 platform
installed). This machine has no U280 platform. Ask before starting a link
(CLAUDE.md §5). A link is expected to take hours, not minutes; nothing
has been measured yet.

## Inputs

- `pcam_infer.xo`. **The link target is run 28:**
  `phase3_cloud/xo/pcam_28_rd_outst64/pcam_infer.xo`, 10,078,136 B,
  SHA-256 `055510029CDD0D9A2D78F7F897C74C954F96E1220583CD5BD2319D842CF3DDDD`.
  It is the shipping design (user decision, 2026-12-03; DSE_LOG.md
  "Hardware handoff").
  - Fallback: run 12, `phase3_cloud/xo/pcam_12_oc_conv2_part/pcam_infer.xo`
    (SHA-256 `C7C07D85B5BB03C5B25B43A834145C8F79E84DA5A48BCC847A604B5111975393`).
  - Further fallbacks: run 11b, `phase3_cloud/xo/pcam_11b_oc_conv1_part/pcam_infer.xo`
    (SHA-256 `2EB9B15FC3BB88114C2827BE2011B822C4C21EBDDD2F5DEAA4901B4277F719B3`);
    run 09, `phase3_cloud/xo/pcam_09_icperlayer/pcam_infer.xo`;
    run 06, `phase3_cloud/xo/pcam_06_unroll_ic16/pcam_infer.xo`.
  - All five have the same kernel interface, so `link.cfg` applies
    unchanged.
  - Record the SHA-256 of the `.xo` actually linked next to the results.
  - The self-contained handoff, with every file and command, is
    `phase3_cloud/README.md`.
- `link.cfg` — connectivity (one CU, all four pointers on HBM[0], SLR0).
  Its comments list what is still TBC.

## Platform

Expected `xilinx_u280_gen3x16_xdma_1_202211_1`. Confirm on the VM:

```
platforminfo -l
xbutil examine            # shell installed on the card
```

The platform used at link time must match the shell on the card.

## Link command

```
v++ -l -t hw \
    --platform xilinx_u280_gen3x16_xdma_1_202211_1 \
    --kernel_frequency 300 \
    --config link.cfg \
    --save-temps \
    --report_level 2 \
    -o pcam_infer.xclbin \
    pcam_infer.xo
```

Keep the full console log (`2>&1 | tee link.log`).

## What to read after the link

| Item | Where |
|---|---|
| Achieved kernel clock | `xclbinutil --info -i pcam_infer.xclbin`, section "Clocks" (the kernel clock entry, e.g. `DATA_CLK`); also in the v++ log if the clock was scaled down |
| Argument -> memory bank mapping | `xclbinutil --info -i pcam_infer.xclbin`, "Kernels" / connectivity section |
| Utilization (LUT, FF, BRAM, URAM, DSP) | `_x/reports/link/imp/*_util_routed.rpt` |
| Timing / WNS | `_x/reports/link/imp/*_timing_summary_routed.rpt` ("Design Timing Summary", WNS and TNS) |

If timing fails at 300 MHz, v++ scales the kernel clock down
automatically. Whatever happens, the achieved clock comes from
`xclbinutil --info`, not from the `--kernel_frequency` request.

**Every tiles/s figure quoted anywhere (report, results logs, DSE
comparisons) must be stated with the post-link achieved clock**, not the
300 MHz target and not an HLS estimate. Cycle-to-time conversions use
the achieved clock too.
