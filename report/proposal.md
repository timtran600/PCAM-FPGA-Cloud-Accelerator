# Proposal: INT8 PCam CNN Inference Accelerator on the Alveo U280

EECE 5698, Fall 2026. Solo project.

This file records the commitments the hardware work is measured against.
It was written on 2026-11-30 from the list the author supplied, and
nothing has been inferred or added to that list. Topology, data path and
process rules live in `CLAUDE.md`. Measured results live in
`models/RESULTS.md`, `phase2_hls/reports/DSE_LOG.md` and
`phase3_cloud/results/`.

## Commitments

1. **Single-card throughput.** A single U280 sustains at least
   **10,000 tiles per second**.
2. **Multi-card scaling.** Two cards reach at least **1.7x** the
   single-card rate.
3. **Correctness.** Correctness means bit-exact agreement with the golden
   model (`phase1_software/golden.py`) on all **32,768** test tiles. It is
   not measured against dataset labels.
4. **Model quality.** INT8 model accuracy and AUC are within **1%** of the
   floating-point model.
5. **Characterization.** Performance is reported as:
   - single-tile latency
   - tiles per second
   - effective GOP/s
   - LUT, FF, BRAM, URAM and DSP utilization
   - achieved clock frequency
   - power

## Stretch goals (not commitments)

- Network attachment via OpenNIC.
- A VCK5000 Vitis AI comparison.
