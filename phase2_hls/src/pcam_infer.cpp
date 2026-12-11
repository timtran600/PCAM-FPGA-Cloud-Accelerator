// pcam_infer.cpp — PCam INT8 CNN inference kernel, streamed version
// (branch `dataflow13`: DSE run 13 DATAFLOW, run 14 flattened conv loop,
// run 16 fixed-position byte selection).
//
// Every layer is a function that reads and writes hls::stream channels of
// packed pixels; there are no feature-map arrays. The arithmetic is the
// one of phase1_software/golden.py, unchanged from the array version that
// runs 00-12 used: the same int32 accumulation, the same round-half-up
// requantization, the same clamp, the same max. Only how data moves
// changed. golden.py is the authority on every result.
//
// Every loop carries a label; the labels are the handles for the
// directives in each component's hls_config.cfg. The pragmas in this file
// are the ones whose factor is a per-layer template argument (IC_UNROLL,
// OC_UNROLL, set at the call sites, as since DSE runs 09 / 11) and the
// partitions of the per-function line buffer, window and accumulators.
//
// Correctness rules this file must not break:
//   1. Rounding is round-half-up: (acc * M0 + (1 << (shift-1))) >> shift.
//      Half-even rounding mismatches golden.py on a handful of tiles out
//      of 32,768, which is painful to find.
//   2. The requantization product uses mul_t (64 bits). A 32-bit
//      intermediate wraps silently.
//   3. Zero padding is a literal integer zero, supplied by the window
//      logic of conv3x3_stream for every tap outside the image. Valid only
//      because the activation zero-point is 0.
//   4. ReLU is the lower clamp of the requantization, not a separate
//      stage.
//   5. The FC output is NOT requantized. Two raw int32 accumulators leave
//      the kernel.
//   6. The tile layout in memory is CHW (27,648 B per tile). It is the
//      host's and golden.py's layout and is not changed; load_tile_stream
//      transposes to pixel order internally.

#include "pcam_infer.hpp"
#include <hls_stream.h>

static_assert(ACT_MIN == 0, "zero padding assumes activation zero-point 0");
static_assert(H1 == TILE_H && H1 == TILE_W, "conv1 is sized by H1 but fed TILE_H x TILE_W pixels");

// ---------------------------------------------------------------------
// Requantize one accumulator to a uint8 activation.
// ---------------------------------------------------------------------
static px_t requantize(acc_t acc, acc_t m0, acc_t shift) {
    const mul_t prod  = (mul_t)acc * (mul_t)m0;
    const mul_t round = ((mul_t)1) << (shift - 1);
    const mul_t val   = (prod + round) >> shift;

    // Clamp to [0, 255]. The lower bound is the ReLU.
    if (val < (mul_t)ACT_MIN) return (px_t)ACT_MIN;
    if (val > (mul_t)ACT_MAX) return (px_t)ACT_MAX;
    return (px_t)val;
}

// ---------------------------------------------------------------------
// Stream element: one pixel, all C channels, packed in ap_uint<C*8>.
// Channel c occupies bits [8c+7 : 8c]. Pixels in raster order (y outer,
// x inner) within a tile; tiles back to back.
//
// Byte selection (since run 16): every v.range(c*8+7, c*8) in this file is
// written directly in the body of a fully unrolled loop whose index c is a
// compile-time constant after unrolling, so each is a fixed bit selection
// (wires). There is no byte-select helper function: in run 14 the helper
// `chan(v, c)` was not inlined, c became a module port, and each call was a
// runtime shifter over the whole word (2,171 LUT for 512 bits; 1,450,240
// LUT in 768 instances, 62% of the run 14 design), and its INLINE pragma
// crashed the front end in run 15. A runtime channel index appears only in
// the conv chunk select (conv4/5), where it is an explicit NIC:1 mux over
// constant ranges.
// ---------------------------------------------------------------------

// ---------------------------------------------------------------------
// 3x3 stride-1 pad-1 convolution on a pixel stream, line buffer of three
// rows, fused requantization.
// ---------------------------------------------------------------------
// w    [COUT][CIN][3][3] int8, as in the array version.
//
// The window lags the input by one row and one column, so the loop runs
// (H+1) x (W+1): output (yy-1, xx-1) is emitted at iteration (yy, xx),
// when its bottom-right input (yy, xx) has just arrived. Row yy = H and
// column xx = W read nothing (they are the zero padding below and to the
// right); row 0 and column 0 emit nothing.
//
// Zero taps: a tap outside the image is a literal integer 0, the value
// the padded buffers of runs 01-12 stored. Valid only because the
// activation zero-point is 0 (static_assert above).
//
// Loop order is pixel-major (every output channel of one pixel before the
// next pixel), because a stream delivers each pixel once. The int32 sum
// of one channel is still taken over ic, kh, kw in the same order, and
// acc_t wraps modulo 2^32 in any case, so the result is order-independent.
//
// Since run 14 the compute is one loop per row, SC_STEP, pipelined from
// the cfg: one iteration = one (output-channel group, input-channel chunk)
// step of one pixel, ICU x 9 x OC_UNROLL MACs, fully unrolled inside. Run
// 13's nested pixel / SC_OC / SC_IC loops let the auto-pipeline land on the
// pixel loop and unroll SC_OC completely (DSE_LOG run 13); with a single
// pipelined loop there is nothing above it to pick.
//
// IC_UNROLL: input channels per step (>= CIN takes all), as since run 09.
// OC_UNROLL: output channels computed together, sharing one window read,
// as since run 11.
template <int CIN, int COUT, int H, int W, int IC_UNROLL, int OC_UNROLL>
static void conv3x3_stream(hls::stream<ap_uint<CIN * 8> >  &in,
                           const wt_t  w[COUT][CIN][3][3],
                           const acc_t bias[COUT],
                           const acc_t m0[COUT],
                           const acc_t shift[COUT],
                           hls::stream<ap_uint<COUT * 8> > &out,
                           int n_tiles) {
    static_assert(IC_UNROLL >= 1 && (IC_UNROLL >= CIN || CIN % IC_UNROLL == 0), "IC_UNROLL must be >= CIN or divide CIN");
    static_assert(OC_UNROLL >= 1 && COUT % OC_UNROLL == 0, "OC_UNROLL must divide COUT");
    typedef ap_uint<CIN * 8>  in_t;
    typedef ap_uint<COUT * 8> out_t;
    typedef ap_uint<IC_UNROLL >= CIN ? CIN * 8 : IC_UNROLL * 8> chunk_t;
    typedef ap_uint<OC_UNROLL * 8> group_t;
    // Work per output pixel: NOC output-channel groups x NIC input-channel
    // chunks, one (group, chunk) step per pipelined iteration.
    const int ICU = IC_UNROLL >= CIN ? CIN : IC_UNROLL;
    const int NIC = CIN / ICU;
    const int NOC = COUT / OC_UNROLL;
    const int J   = NOC * NIC;
    const int TRIP = 1 + W * J;

    in_t lb[3][W];      // rows yy%3: the last three input rows
#pragma HLS ARRAY_PARTITION variable=lb complete dim=1
    in_t win[3][3];     // win[kh][kw], kh = row oy-1+kh, kw = col ox-1+kw
#pragma HLS ARRAY_PARTITION variable=win complete dim=0
    acc_t acc[OC_UNROLL];
#pragma HLS ARRAY_PARTITION variable=acc complete
    out_t o = 0;

SC_TILE:
    for (int t = 0; t < n_tiles; t++) {
    SC_ROW:
        for (int yy = 0; yy <= H; yy++) {
            // Row trip count: column 0 takes one step, each emitting column
            // J steps. Row 0 emits nothing, so its W + 1 positions take one
            // step each and its remaining steps are idle (xx > W): a constant
            // trip count for every row, so csynth reports a fixed latency.
            int xx = 0, j = 0, oc0 = 0, icc = 0;
        SC_STEP:
            for (int it = 0; it < TRIP; it++) {
                const bool emit = (yy >= 1) && (xx >= 1);
                if (j == 0 && xx <= W) {
                    // First step at this position: take the pixel, slide
                    // the window. Identical to the run 13 window logic.
                    const bool in_row = yy < H;
                    const bool in_col = xx < W;
                    in_t pix = 0;
                    if (in_row && in_col) pix = in.read();
                    in_t top = 0, mid = 0, bot = 0;
                    if (in_col) {
                        if (yy >= 2) top = lb[(yy - 2) % 3][xx];
                        if (yy >= 1) mid = lb[(yy - 1) % 3][xx];
                        bot = pix;                       // 0 when yy == H
                    }
                    if (in_row && in_col) lb[yy % 3][xx] = pix;
                    if (xx == 0) {
                    SC_WZ:
                        for (int r = 0; r < 3; r++)
                            for (int c = 0; c < 3; c++) win[r][c] = 0;
                    }
                SC_WS:
                    for (int r = 0; r < 3; r++) {
                        win[r][0] = win[r][1];
                        win[r][1] = win[r][2];
                    }
                    win[0][2] = top;
                    win[1][2] = mid;
                    win[2][2] = bot;
                }
                if (emit) {
                    if (icc == 0) {
                    SC_BIAS:
                        for (int u = 0; u < OC_UNROLL; u++) {
#pragma HLS UNROLL
                            acc[u] = bias[oc0 * OC_UNROLL + u];
                        }
                    }
                    // One input-channel chunk: ICU x 3 x 3 window taps, each
                    // read once and fed to the OC_UNROLL copies. Within a
                    // channel the sum runs over ic, kh, kw in order, as before.
                    // Chunk select: the ICU channels icc*ICU .. icc*ICU+ICU-1
                    // of each tap, as an NIC:1 mux over constant ranges (no
                    // mux when NIC == 1). Channel i of the chunk is then a
                    // fixed byte of chk.
                    chunk_t chk[3][3];
#pragma HLS ARRAY_PARTITION variable=chk complete dim=0
                SC_CK:
                    for (int kh = 0; kh < 3; kh++) {
#pragma HLS UNROLL
                        for (int kw = 0; kw < 3; kw++) {
#pragma HLS UNROLL
                            chunk_t s = win[kh][kw].range(ICU * 8 - 1, 0);
                        SC_CQ:
                            for (int q = 1; q < NIC; q++) {
#pragma HLS UNROLL
                                if (icc == q) s = win[kh][kw].range(q * ICU * 8 + ICU * 8 - 1, q * ICU * 8);
                            }
                            chk[kh][kw] = s;
                        }
                    }
                SC_IC:
                    for (int i = 0; i < ICU; i++) {
#pragma HLS UNROLL
                        const int ic = icc * ICU + i;
                    SC_KH:
                        for (int kh = 0; kh < 3; kh++) {
#pragma HLS UNROLL
                        SC_KW:
                            for (int kw = 0; kw < 3; kw++) {
#pragma HLS UNROLL
                                const px_t xv = (px_t)chk[kh][kw].range(i * 8 + 7, i * 8);
                            SC_U:
                                for (int u = 0; u < OC_UNROLL; u++) {
#pragma HLS UNROLL
                                    acc[u] += (acc_t)w[oc0 * OC_UNROLL + u][ic][kh][kw] *
                                              (acc_t)xv;
                                }
                            }
                        }
                    }
                    if (icc == NIC - 1) {
                        // Output packing: groups finish in order oc0 = 0 ..
                        // NOC-1, each enters at the top of o and the word
                        // shifts down one group, so after the last group
                        // group g sits at bits [g*G*8 ...] (G = OC_UNROLL):
                        // channel oc at [8oc+7 : 8oc] as before, with every
                        // byte position fixed. Every byte of o is rewritten
                        // for each pixel.
                        group_t g = 0;
                    SC_REQ:
                        for (int u = 0; u < OC_UNROLL; u++) {
#pragma HLS UNROLL
                            const int oc = oc0 * OC_UNROLL + u;
                            g.range(u * 8 + 7, u * 8) = requantize(acc[u], m0[oc], shift[oc]);
                        }
                        if (NOC == 1) o = g;
                        else          o = (o >> (OC_UNROLL * 8)) | ((out_t)g << ((COUT - OC_UNROLL) * 8));
                    }
                    if (j == J - 1) out.write(o);
                }
                // Advance (oc0, icc) within the position, then the column.
                if (!emit || j == J - 1) {
                    j = 0; oc0 = 0; icc = 0; xx++;
                } else {
                    j++;
                    if (icc == NIC - 1) { icc = 0; oc0++; } else { icc++; }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------
// 2x2 stride-2 max pool, stream to stream. A comparator tree, no
// arithmetic: max(max(a, b), max(d, e)) per channel, as golden.py.
// ---------------------------------------------------------------------
// Even input row: the pair max of (a, b) for output column x/2 goes into
// a W/2-entry row buffer. Odd input row: max(rowbuf, max(d, e)) is
// emitted. One row of pair maxima is all that has to be held.
//
// The per-channel max needs each byte, so the element is taken apart per
// channel; with the channel a constant per unrolled copy (since run 16),
// taking it apart and putting it back together are fixed bit selections,
// and the cost is C 8-bit compare-and-selects per max. There is no helper
// function (see the byte-selection note above).
template <int C, int H, int W>
static void maxpool2x2_stream(hls::stream<ap_uint<C * 8> > &in,
                              hls::stream<ap_uint<C * 8> > &out,
                              int n_tiles) {
    typedef ap_uint<C * 8> pix_t;
    pix_t rowbuf[W / 2];
    pix_t left = 0;
SP_TILE:
    for (int t = 0; t < n_tiles; t++) {
    SP_ROW:
        for (int y = 0; y < H; y++) {
        SP_COL:
            for (int x = 0; x < W; x++) {
                const pix_t v = in.read();
                if ((x & 1) == 0) {
                    left = v;                          // a (even row) or d (odd row)
                } else {
                    // pair = max(a, b) or max(d, e); on an odd row, res =
                    // max(rowbuf, pair) = max(max(a, b), max(d, e)).
                    // Packing is by shift-and-concatenate, channel C-1
                    // first, so channel c ends at [8c+7 : 8c] as before.
                    // Part-set writes (pair.range(c*8+7, c*8) = m) here send
                    // the HLS 2023.2 front end out of memory at any C, even
                    // 8 (run 16 and its per-stage diagnostics); this form
                    // synthesizes pool3 alone in 17 s, 3,633 LUT, II=1.
                    const pix_t up = rowbuf[x / 2];
                    pix_t pair = 0, res = 0;
                SP_C:
                    for (int c = C - 1; c >= 0; c--) {
#pragma HLS UNROLL
                        const px_t a = left.range(c * 8 + 7, c * 8);
                        const px_t b = v.range(c * 8 + 7, c * 8);
                        const px_t m = a > b ? a : b;
                        const px_t u = up.range(c * 8 + 7, c * 8);
                        pair = (pair << 8) | (pix_t)m;
                        res  = (res << 8)  | (pix_t)(u > m ? u : m);
                    }
                    if ((y & 1) == 0) rowbuf[x / 2] = pair;
                    else              out.write(res);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------
// Tile load: CHW bytes from memory -> HWC pixel stream (3 channels).
// ---------------------------------------------------------------------
// The whole tile is read in address order into a local buffer, then
// emitted pixel by pixel.
//
// Since run 24 the read takes 8 consecutive bytes per iteration
// (one wider memory access instead of 8 byte reads), with buf
// split cyclically so those bytes are stored in the same cycle. The
// addresses, the byte order and the tile layout are unchanged.

static void load_tile_stream(const px_t *tiles,
                             hls::stream<ap_uint<TILE_C * 8> > &out,
                             int n_tiles) {
    px_t buf[TILE_C][TILE_H * TILE_W];
#pragma HLS ARRAY_PARTITION variable=buf complete dim=1
#pragma HLS ARRAY_PARTITION variable=buf cyclic factor=8 dim=2
LS_TILE:
    for (int t = 0; t < n_tiles; t++) {
    LS_READ:
        for (int c = 0; c < TILE_C; c++)
        LS_READ_P:
            for (int p = 0; p < TILE_H * TILE_W; p++) {
#pragma HLS UNROLL factor=8
                buf[c][p] = tiles[(long)t * TILE_BYTES + c * TILE_H * TILE_W + p];
            }
    LS_EMIT:
        for (int p = 0; p < TILE_H * TILE_W; p++) {
            ap_uint<TILE_C * 8> v = 0;
            for (int c = 0; c < TILE_C; c++) v.range(c * 8 + 7, c * 8) = buf[c][p];
            out.write(v);
        }
    }
}

// ---------------------------------------------------------------------
// Head: global sum + requantization, FC, score store.
// ---------------------------------------------------------------------
// There is no division in the global average pool: export.py folded the
// 1/GAP_DIVISOR into m0[] for this stage, so hardware sums and shifts.
// Bound: 36 * 255 = 9,180 per channel, nowhere near int32. The FC output
// is two raw int32 logits, not requantized.
static void head_stream(hls::stream<ap_uint<GAP_CH * 8> > &in,
                        const acc_t gpb[GAP_CH], const acc_t gpm[GAP_CH],
                        const acc_t gps[GAP_CH],
                        const wt_t  fcw[FC_OUT][FC_IN], const acc_t fcb[FC_OUT],
                        score_t *scores, int n_tiles) {
HS_TILE:
    for (int t = 0; t < n_tiles; t++) {
        acc_t acc[GAP_CH];
#pragma HLS ARRAY_PARTITION variable=acc complete
    HS_INIT:
        for (int c = 0; c < GAP_CH; c++) acc[c] = gpb[c];
    HS_SUM:
        for (int p = 0; p < H5 * H5; p++) {
            const ap_uint<GAP_CH * 8> v = in.read();
        HS_SUM_C:
            for (int c = 0; c < GAP_CH; c++) {
#pragma HLS UNROLL
                acc[c] += (acc_t)(px_t)v.range(c * 8 + 7, c * 8);
            }
        }
        px_t g[GAP_CH];
    HS_REQ:
        for (int c = 0; c < GAP_CH; c++) g[c] = requantize(acc[c], gpm[c], gps[c]);
    HS_FC:
        for (int oc = 0; oc < FC_OUT; oc++) {
            acc_t a = fcb[oc];
        HS_FC_IC:
            for (int ic = 0; ic < FC_IN; ic++) a += (acc_t)fcw[oc][ic] * (acc_t)g[ic];
            scores[(long)t * FC_OUT + oc] = (score_t)a;
        }
    }
}

// =====================================================================
// The tile pipeline: one DATAFLOW region, ten processes, nine streams
// between conv/pool stages plus the input and conv5 streams.
// =====================================================================
// Each process runs its own loop over all n_tiles, so consecutive tiles
// overlap across stages as well as rows within a tile. The chain is
// linear (no fork or join), each process reads one stream and writes
// one. Every weight array is read by exactly one process.
static void run_tiles(const px_t *tiles, score_t *scores, int n_tiles,
                      const wt_t c1w[CONV1_OUT][CONV1_IN][3][3],
                      const acc_t c1b[CONV1_OUT], const acc_t c1m[CONV1_OUT], const acc_t c1s[CONV1_OUT],
                      const wt_t c2w[CONV2_OUT][CONV2_IN][3][3],
                      const acc_t c2b[CONV2_OUT], const acc_t c2m[CONV2_OUT], const acc_t c2s[CONV2_OUT],
                      const wt_t c3w[CONV3_OUT][CONV3_IN][3][3],
                      const acc_t c3b[CONV3_OUT], const acc_t c3m[CONV3_OUT], const acc_t c3s[CONV3_OUT],
                      const wt_t c4w[CONV4_OUT][CONV4_IN][3][3],
                      const acc_t c4b[CONV4_OUT], const acc_t c4m[CONV4_OUT], const acc_t c4s[CONV4_OUT],
                      const wt_t c5w[CONV5_OUT][CONV5_IN][3][3],
                      const acc_t c5b[CONV5_OUT], const acc_t c5m[CONV5_OUT], const acc_t c5s[CONV5_OUT],
                      const acc_t gpb[GAP_CH], const acc_t gpm[GAP_CH], const acc_t gps[GAP_CH],
                      const wt_t fcw[FC_OUT][FC_IN], const acc_t fcb[FC_OUT]) {
#pragma HLS DATAFLOW
    hls::stream<ap_uint<TILE_C * 8> >    s_x1("s_x1");
    hls::stream<ap_uint<CONV1_OUT * 8> > s_x2("s_x2");
    hls::stream<ap_uint<CONV2_OUT * 8> > s_x3("s_x3");
    hls::stream<ap_uint<CONV3_OUT * 8> > s_x4("s_x4");
    hls::stream<ap_uint<CONV4_OUT * 8> > s_x5("s_x5");
    hls::stream<ap_uint<CONV1_OUT * 8> > s_c1("s_c1");
    hls::stream<ap_uint<CONV2_OUT * 8> > s_c2("s_c2");
    hls::stream<ap_uint<CONV3_OUT * 8> > s_c3("s_c3");
    hls::stream<ap_uint<CONV4_OUT * 8> > s_c4("s_c4");
    hls::stream<ap_uint<CONV5_OUT * 8> > s_c5("s_c5");

    load_tile_stream(tiles, s_x1, n_tiles);
    conv3x3_stream<TILE_C, CONV1_OUT, H1, H1, 32, 8>(s_x1, c1w, c1b, c1m, c1s, s_c1, n_tiles);
    maxpool2x2_stream<CONV1_OUT, H1, H1>(s_c1, s_x2, n_tiles);
    conv3x3_stream<CONV1_OUT, CONV2_OUT, H2, H2, 32, 4>(s_x2, c2w, c2b, c2m, c2s, s_c2, n_tiles);
    maxpool2x2_stream<CONV2_OUT, H2, H2>(s_c2, s_x3, n_tiles);
    conv3x3_stream<CONV2_OUT, CONV3_OUT, H3, H3, 32, 2>(s_x3, c3w, c3b, c3m, c3s, s_c3, n_tiles);
    maxpool2x2_stream<CONV3_OUT, H3, H3>(s_c3, s_x4, n_tiles);
    conv3x3_stream<CONV3_OUT, CONV4_OUT, H4, H4, 16, 2>(s_x4, c4w, c4b, c4m, c4s, s_c4, n_tiles);
    maxpool2x2_stream<CONV4_OUT, H4, H4>(s_c4, s_x5, n_tiles);
    conv3x3_stream<CONV4_OUT, CONV5_OUT, H5, H5, 16, 2>(s_x5, c5w, c5b, c5m, c5s, s_c5, n_tiles);
    head_stream(s_c5, gpb, gpm, gps, fcw, fcb, scores, n_tiles);
}

// =====================================================================
// Top level
// =====================================================================
//
// Weights are copied from the blobs into on-chip arrays once per
// invocation, before any tile is processed (131.2 KB of int8 weights fits
// on chip), so the kernel never re-reads weights per tile.

extern "C" void pcam_infer(const wt_t  *w_blob,
                           const acc_t *p_blob,
                           const px_t  *tiles,
                           score_t     *scores,
                           int          n_tiles) {

    // ---- on-chip weights -------------------------------------------
    static wt_t  c1w[CONV1_OUT][CONV1_IN][3][3];
    static wt_t  c2w[CONV2_OUT][CONV2_IN][3][3];
    static wt_t  c3w[CONV3_OUT][CONV3_IN][3][3];
    static wt_t  c4w[CONV4_OUT][CONV4_IN][3][3];
    static wt_t  c5w[CONV5_OUT][CONV5_IN][3][3];
    static wt_t  fcw[FC_OUT][FC_IN];

    static acc_t c1b[CONV1_OUT], c1m[CONV1_OUT], c1s[CONV1_OUT];
    static acc_t c2b[CONV2_OUT], c2m[CONV2_OUT], c2s[CONV2_OUT];
    static acc_t c3b[CONV3_OUT], c3m[CONV3_OUT], c3s[CONV3_OUT];
    static acc_t c4b[CONV4_OUT], c4m[CONV4_OUT], c4s[CONV4_OUT];
    static acc_t c5b[CONV5_OUT], c5m[CONV5_OUT], c5s[CONV5_OUT];
    static acc_t gpb[GAP_CH],    gpm[GAP_CH],    gps[GAP_CH];
    static acc_t fcb[FC_OUT];

    // -----------------------------------------------------------------
    // Load weights. Index arithmetic must match export.py's layer order
    // exactly: conv1..conv5, gap, fc; within a layer, bias then m0 then
    // shift.
    // -----------------------------------------------------------------
#define LOAD_CONV_W(DST, OFF, COUT, CIN)                                   \
    for (int oc = 0; oc < COUT; oc++)                                      \
        for (int ic = 0; ic < CIN; ic++)                                   \
            for (int kh = 0; kh < 3; kh++)                                 \
                for (int kw = 0; kw < 3; kw++)                             \
                    DST[oc][ic][kh][kw] =                                  \
                        w_blob[(OFF) + ((oc * (CIN) + ic) * 9) + kh * 3 + kw];

#define LOAD_PARAMS(B, M, S, OFF, N)                                       \
    for (int i = 0; i < N; i++) {                                          \
        B[i] = p_blob[PB(OFF, N) + i];                                     \
        M[i] = p_blob[PM(OFF, N) + i];                                     \
        S[i] = p_blob[PS(OFF, N) + i];                                     \
    }

LOAD_WEIGHTS:
    {
        LOAD_CONV_W(c1w, WOFF_CONV1, CONV1_OUT, CONV1_IN)
        LOAD_CONV_W(c2w, WOFF_CONV2, CONV2_OUT, CONV2_IN)
        LOAD_CONV_W(c3w, WOFF_CONV3, CONV3_OUT, CONV3_IN)
        LOAD_CONV_W(c4w, WOFF_CONV4, CONV4_OUT, CONV4_IN)
        LOAD_CONV_W(c5w, WOFF_CONV5, CONV5_OUT, CONV5_IN)

        // Run 30: ic outer, oc inner (was oc outer, ic inner). Same bytes
        // into the same fcw entries; only the read order changes. With ic
        // inner the 256 reads were contiguous and HLS widened them into a
        // 16-byte burst from 0x20BB0 (not 64 B aligned), the only widened
        // w_blob access. On the card (run 27, 150 MHz, AIM counters) the
        // kernel completed all 134,064 single-byte conv weight reads and
        // stalled with 5 reads of that burst outstanding. Strided reads
        // (256 B apart) are not widened, so FC weights are now read one
        // byte per request like every conv weight.
        for (int ic = 0; ic < FC_IN; ic++)
            for (int oc = 0; oc < FC_OUT; oc++)
                fcw[oc][ic] = w_blob[WOFF_FC + oc * FC_IN + ic];

        LOAD_PARAMS(c1b, c1m, c1s, POFF_CONV1, CONV1_OUT)
        LOAD_PARAMS(c2b, c2m, c2s, POFF_CONV2, CONV2_OUT)
        LOAD_PARAMS(c3b, c3m, c3s, POFF_CONV3, CONV3_OUT)
        LOAD_PARAMS(c4b, c4m, c4s, POFF_CONV4, CONV4_OUT)
        LOAD_PARAMS(c5b, c5m, c5s, POFF_CONV5, CONV5_OUT)
        LOAD_PARAMS(gpb, gpm, gps, POFF_GAP,   GAP_CH)

        for (int i = 0; i < FC_OUT; i++) fcb[i] = p_blob[POFF_FC + i];
    }

    run_tiles(tiles, scores, n_tiles,
              c1w, c1b, c1m, c1s, c2w, c2b, c2m, c2s, c3w, c3b, c3m, c3s,
              c4w, c4b, c4m, c4s, c5w, c5b, c5m, c5s,
              gpb, gpm, gps, fcw, fcb);
}
