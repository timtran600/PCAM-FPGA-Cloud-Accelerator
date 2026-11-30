// pcam_infer.cpp — PCam INT8 CNN inference kernel, bring-up version.
//
// A deliberately literal transcription of phase1_software/golden.py. No
// dataflow, no streaming, full feature maps held in on-chip arrays. It
// will synthesize badly and that is fine — the only thing this version
// has to do is produce the same int32 scores as the golden model on all
// 32,768 test tiles in C simulation.
//
// Read before optimizing: every loop here carries a label. Those labels
// are the handles for the directives added during design space
// exploration, and each DSE run changes exactly one of them. The pragmas
// in this file are the CONV_IC unroll, whose factor is a per-layer
// template argument of conv3x3_requant since DSE run 09 (IC_UNROLL), and,
// since DSE run 11, the output-channel copy unrolls and accumulator
// partition driven by the per-layer OC_UNROLL template argument. Both are
// set at the call sites. All other directives live in each component's
// hls_config.cfg.
//
// Correctness rules this file must not break:
//   1. Rounding is round-half-up: (acc * M0 + (1 << (shift-1))) >> shift.
//      Half-even rounding mismatches golden.py on a handful of tiles out
//      of 32,768, which is painful to find.
//   2. The requantization product uses mul_t (64 bits). A 32-bit
//      intermediate wraps silently.
//   3. Zero padding is a literal zero, stored in a one-pixel border
//      around every conv input buffer (zeroed once per invocation by
//      ZERO_BORDERS). Valid only because the activation zero-point is 0.
//   4. ReLU is the lower clamp of the requantization, not a separate
//      stage.
//   5. The FC output is NOT requantized. Two raw int32 accumulators leave
//      the kernel.

#include "pcam_infer.hpp"
#include <hls_stream.h>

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
// 3x3 stride-1 pad-1 convolution, fused with requantization.
// ---------------------------------------------------------------------
// Templated on dimensions so every array bound is a compile-time
// constant, which synthesis requires. The same body serves all five
// convolutions — one piece of hardware to optimize rather than five.
//
// in   [CIN][H+2][W+2] uint8 activations, zero border of width 1 already
//                      in place, so the window never leaves the array and
//                      the inner loop has no padding branch
// w    [COUT][CIN][3][3] int8
// out  [COUT][H][W]    uint8 activations (unpadded)
//
// IC_UNROLL is the CONV_IC unroll factor, a per-layer template argument
// since DSE run 09 (a cfg directive on conv3x3_requant/CONV_IC applies one
// factor to all five instances). A factor >= CIN unrolls CONV_IC fully.
//
// OC_UNROLL is the number of output channels computed together, a
// per-layer template argument since DSE run 11. CONV_OC steps over groups
// of OC_UNROLL channels; inside CONV_KW each input pixel is read once and
// fed to OC_UNROLL unrolled MAC copies (CONV_U), so the copies share one
// input-window read. acc[] is partitioned completely so each copy has its
// own register. OC_UNROLL = 1 is the pre-run-11 loop nest. The int32
// accumulation order changes with OC_UNROLL only across channels, never
// within one channel's sum, so results are bit-identical.
// All other directives live in the component's hls_config.cfg.
template <int CIN, int COUT, int H, int W, int IC_UNROLL, int OC_UNROLL>
static void conv3x3_requant(const px_t  in[CIN][H + 2][W + 2],
                            const wt_t  w[COUT][CIN][3][3],
                            const acc_t bias[COUT],
                            const acc_t m0[COUT],
                            const acc_t shift[COUT],
                            px_t        out[COUT][H][W]) {
    static_assert(IC_UNROLL >= 1 && (IC_UNROLL >= CIN || CIN % IC_UNROLL == 0), "IC_UNROLL must be >= CIN or divide CIN");
    static_assert(OC_UNROLL >= 1 && COUT % OC_UNROLL == 0, "OC_UNROLL must divide COUT");
CONV_OC:
    for (int oc0 = 0; oc0 < COUT / OC_UNROLL; oc0++) {
    CONV_ROW:
        for (int y = 0; y < H; y++) {
        CONV_COL:
            for (int x = 0; x < W; x++) {
                acc_t acc[OC_UNROLL];
#pragma HLS ARRAY_PARTITION variable=acc complete
            CONV_BIAS:
                for (int u = 0; u < OC_UNROLL; u++) {
#pragma HLS UNROLL
                    acc[u] = bias[oc0 * OC_UNROLL + u];
                }

            CONV_IC:
                for (int ic = 0; ic < CIN; ic++) {
#pragma HLS UNROLL factor=IC_UNROLL
                CONV_KH:
                    for (int kh = 0; kh < 3; kh++) {
                    CONV_KW:
                        for (int kw = 0; kw < 3; kw++) {
                            // Padded coordinates: output (y, x) centres
                            // on in[ic][y+1][x+1]. Border taps read the
                            // stored zero, which is exact (see
                            // zero_border). One read serves all
                            // OC_UNROLL copies.
                            const px_t xv = in[ic][y + kh][x + kw];
                        CONV_U:
                            for (int u = 0; u < OC_UNROLL; u++) {
#pragma HLS UNROLL
                                acc[u] += (acc_t)w[oc0 * OC_UNROLL + u][ic][kh][kw] *
                                          (acc_t)xv;
                            }
                        }
                    }
                }

            CONV_REQ:
                for (int u = 0; u < OC_UNROLL; u++) {
#pragma HLS UNROLL
                    const int oc = oc0 * OC_UNROLL + u;
                    out[oc][y][x] = requantize(acc[u], m0[oc], shift[oc]);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------
// Streamed data movement (DSE run 13 branch). Arithmetic is unchanged:
// the same requantize(), the same int32 accumulator, the same max.
// ---------------------------------------------------------------------
// Stream element: one pixel, all C channels, packed. Channel c occupies
// bits [8c+7 : 8c]. Pixels in raster order (y outer, x inner) per tile.

// Byte c of a packed pixel word.
template <int C>
static px_t chan(const ap_uint<C * 8> &v, int c) {
    return (px_t)v.range(c * 8 + 7, c * 8);
}

// ---------------------------------------------------------------------
// 3x3 stride-1 pad-1 convolution on a pixel stream, line buffer of three
// rows, fused requantization. Same MACs and requantization as
// conv3x3_requant; only the loop order (pixel-major) and the source of
// the zero taps (a condition instead of a stored border) differ.
// ---------------------------------------------------------------------
// The window lags the input by one row and one column, so the loop runs
// (H+1) x (W+1): output (yy-1, xx-1) is emitted at iteration (yy, xx),
// when its bottom-right input (yy, xx) has just arrived. Row yy = H and
// column xx = W read nothing (they are the zero padding below and to the
// right); row 0 and column 0 emit nothing.
//
// Zero taps: a tap outside the image is a literal integer 0, the same
// value the run 01 padded buffer stored. Valid only because the
// activation zero-point is 0 (static_assert(ACT_MIN == 0) above).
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

    in_t lb[3][W];      // rows yy%3: the last three input rows
    in_t win[3][3];     // win[kh][kw], kh = row oy-1+kh, kw = col ox-1+kw

SC_TILE:
    for (int t = 0; t < n_tiles; t++) {
    SC_ROW:
        for (int yy = 0; yy <= H; yy++) {
        SC_COL:
            for (int xx = 0; xx <= W; xx++) {
                const bool in_row = yy < H;
                const bool in_col = xx < W;

                in_t pix = 0;
                if (in_row && in_col) pix = in.read();

                // New right-hand column of the window: input column xx,
                // rows yy-2, yy-1, yy. Out-of-image rows/cols are 0.
                in_t top = 0, mid = 0, bot = 0;
                if (in_col) {
                    if (yy >= 2) top = lb[(yy - 2) % 3][xx];
                    if (yy >= 1) mid = lb[(yy - 1) % 3][xx];
                    bot = pix;                       // 0 when yy == H
                }
                if (in_row && in_col) lb[yy % 3][xx] = pix;

                // Column -1 is padding: start every row from a zero window.
                if (xx == 0) {
                    for (int r = 0; r < 3; r++)
                        for (int c = 0; c < 3; c++) win[r][c] = 0;
                }
                for (int r = 0; r < 3; r++) {
                    win[r][0] = win[r][1];
                    win[r][1] = win[r][2];
                }
                win[0][2] = top;
                win[1][2] = mid;
                win[2][2] = bot;

                if (yy >= 1 && xx >= 1) {
                    out_t o = 0;
                SC_OC:
                    for (int oc0 = 0; oc0 < COUT / OC_UNROLL; oc0++) {
                        acc_t acc[OC_UNROLL];
                    SC_BIAS:
                        for (int u = 0; u < OC_UNROLL; u++)
                            acc[u] = bias[oc0 * OC_UNROLL + u];
                    SC_IC:
                        for (int ic = 0; ic < CIN; ic++) {
                        SC_KH:
                            for (int kh = 0; kh < 3; kh++) {
                            SC_KW:
                                for (int kw = 0; kw < 3; kw++) {
                                    const px_t xv = chan<CIN>(win[kh][kw], ic);
                                SC_U:
                                    for (int u = 0; u < OC_UNROLL; u++)
                                        acc[u] += (acc_t)w[oc0 * OC_UNROLL + u][ic][kh][kw] *
                                                  (acc_t)xv;
                                }
                            }
                        }
                    SC_REQ:
                        for (int u = 0; u < OC_UNROLL; u++) {
                            const int oc = oc0 * OC_UNROLL + u;
                            o.range(oc * 8 + 7, oc * 8) = requantize(acc[u], m0[oc], shift[oc]);
                        }
                    }
                    out.write(o);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------
// Adapters between array stages and stream stages (temporary: each goes
// away when its neighbour is converted).
// ---------------------------------------------------------------------
// Interior of a padded [C][H+2][W+2] buffer -> pixel stream.
template <int C, int H, int W>
static void padded_to_stream(const px_t in[C][H + 2][W + 2],
                             hls::stream<ap_uint<C * 8> > &s) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            ap_uint<C * 8> v = 0;
            for (int c = 0; c < C; c++) v.range(c * 8 + 7, c * 8) = in[c][y + 1][x + 1];
            s.write(v);
        }
}

// Pixel stream -> unpadded [C][H][W] array.
template <int C, int H, int W>
static void stream_to_array(hls::stream<ap_uint<C * 8> > &s,
                            px_t out[C][H][W]) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const ap_uint<C * 8> v = s.read();
            for (int c = 0; c < C; c++) out[c][y][x] = chan<C>(v, c);
        }
}

// ---------------------------------------------------------------------
// 2x2 stride-2 max pool. A comparator tree, no arithmetic.
// ---------------------------------------------------------------------
// out is the next conv's padded input buffer: results go to the interior
// out[c][1..H/2][1..W/2]; the zero border is left untouched.
template <int C, int H, int W>
static void maxpool2x2(const px_t in[C][H][W],
                       px_t       out[C][H / 2 + 2][W / 2 + 2]) {
POOL_C:
    for (int c = 0; c < C; c++) {
    POOL_ROW:
        for (int y = 0; y < H / 2; y++) {
        POOL_COL:
            for (int x = 0; x < W / 2; x++) {
                px_t a = in[c][2 * y][2 * x];
                px_t b = in[c][2 * y][2 * x + 1];
                px_t d = in[c][2 * y + 1][2 * x];
                px_t e = in[c][2 * y + 1][2 * x + 1];
                px_t m = a > b ? a : b;
                px_t n = d > e ? d : e;
                out[c][y + 1][x + 1] = m > n ? m : n;
            }
        }
    }
}

// ---------------------------------------------------------------------
// 2x2 stride-2 max pool, stream to stream. Same comparisons as
// maxpool2x2: max(max(a, b), max(d, e)) per channel.
// ---------------------------------------------------------------------
// Even input row: the pair max of (a, b) for output column x/2 goes into
// a W/2-entry row buffer. Odd input row: max(rowbuf, max(d, e)) is
// emitted. One row of pair maxima is all that has to be held.
template <int C>
static ap_uint<C * 8> bytewise_max(const ap_uint<C * 8> &p, const ap_uint<C * 8> &q) {
    ap_uint<C * 8> r = 0;
    for (int c = 0; c < C; c++) {
        const px_t a = chan<C>(p, c);
        const px_t b = chan<C>(q, c);
        r.range(c * 8 + 7, c * 8) = a > b ? a : b;
    }
    return r;
}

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
                    const pix_t pair = bytewise_max<C>(left, v);   // max(a,b) or max(d,e)
                    if ((y & 1) == 0) rowbuf[x / 2] = pair;
                    else              out.write(bytewise_max<C>(rowbuf[x / 2], pair));
                }
            }
        }
    }
}

// ---------------------------------------------------------------------
// Zero the one-pixel border of a padded [C][H+2][W+2] buffer.
// ---------------------------------------------------------------------
// Padding with 0 is exact: the activation zero-point is 0 (post-ReLU
// uint8 with ACT_MIN 0; conv1's input is the raw uint8 tile at scale
// 2^-8, also zero-point 0), so a border tap adds w * 0 = 0 to the integer
// accumulator. This matches golden.py's np.zeros padding bit for bit.
// Only border cells are written; the interior is overwritten every tile.
static_assert(ACT_MIN == 0, "zero padding assumes activation zero-point 0");
static_assert(H1 == TILE_H && H1 == TILE_W, "x0p is sized by H1 but filled by TILE_H/TILE_W");
template <int C, int H, int W>
static void zero_border(px_t buf[C][H + 2][W + 2]) {
ZB_C:
    for (int c = 0; c < C; c++) {
    ZB_ROW:
        for (int x = 0; x < W + 2; x++) {
            buf[c][0][x]     = 0;
            buf[c][H + 1][x] = 0;
        }
    ZB_COL:
        for (int y = 1; y < H + 1; y++) {
            buf[c][y][0]     = 0;
            buf[c][y][W + 1] = 0;
        }
    }
}

// ---------------------------------------------------------------------
// Global average pool: sum only, then requantize.
// ---------------------------------------------------------------------
// There is no division here. export.py folded the 1/GAP_DIVISOR into
// m0[] for this stage, so hardware sums and shifts. Bound: 36 * 255 =
// 9,180 per channel, nowhere near int32.
template <int C, int H, int W>
static void global_sum_requant(const px_t  in[C][H][W],
                               const acc_t bias[C],
                               const acc_t m0[C],
                               const acc_t shift[C],
                               px_t        out[C]) {
GAP_C:
    for (int c = 0; c < C; c++) {
        acc_t acc = bias[c];
    GAP_ROW:
        for (int y = 0; y < H; y++) {
        GAP_COL:
            for (int x = 0; x < W; x++) {
                acc += (acc_t)in[c][y][x];
            }
        }
        out[c] = requantize(acc, m0[c], shift[c]);
    }
}

// ---------------------------------------------------------------------
// Fully connected. Raw int32 out, no requantization.
// ---------------------------------------------------------------------
template <int IN, int OUT>
static void dense(const px_t  in[IN],
                  const wt_t  w[OUT][IN],
                  const acc_t bias[OUT],
                  score_t     out[OUT]) {
FC_OC:
    for (int oc = 0; oc < OUT; oc++) {
        acc_t acc = bias[oc];
    FC_IC:
        for (int ic = 0; ic < IN; ic++) {
            acc += (acc_t)w[oc][ic] * (acc_t)in[ic];
        }
        out[oc] = (score_t)acc;
    }
}

// ---------------------------------------------------------------------
// Tile load: CHW bytes from memory -> HWC pixel stream (3 channels).
// ---------------------------------------------------------------------
// The tile layout in memory is CHW and stays CHW (the host and golden.py
// read the same bytes). The whole tile is read in address order into a
// local buffer, then emitted pixel by pixel.
static void load_tile_stream(const px_t *tiles,
                             hls::stream<ap_uint<TILE_C * 8> > &out,
                             int n_tiles) {
    px_t buf[TILE_C][TILE_H * TILE_W];
LS_TILE:
    for (int t = 0; t < n_tiles; t++) {
    LS_READ:
        for (int c = 0; c < TILE_C; c++)
            for (int p = 0; p < TILE_H * TILE_W; p++)
                buf[c][p] = tiles[(long)t * TILE_BYTES + c * TILE_H * TILE_W + p];
    LS_EMIT:
        for (int p = 0; p < TILE_H * TILE_W; p++) {
            ap_uint<TILE_C * 8> v = 0;
            for (int c = 0; c < TILE_C; c++) v.range(c * 8 + 7, c * 8) = buf[c][p];
            out.write(v);
        }
    }
}

// ---------------------------------------------------------------------
// Head: global sum + requantization, FC, score store. Same arithmetic as
// global_sum_requant + dense + STORE_SCORES.
// ---------------------------------------------------------------------
static void head_stream(hls::stream<ap_uint<GAP_CH * 8> > &in,
                        const acc_t gpb[GAP_CH], const acc_t gpm[GAP_CH],
                        const acc_t gps[GAP_CH],
                        const wt_t  fcw[FC_OUT][FC_IN], const acc_t fcb[FC_OUT],
                        score_t *scores, int n_tiles) {
HS_TILE:
    for (int t = 0; t < n_tiles; t++) {
        acc_t acc[GAP_CH];
        for (int c = 0; c < GAP_CH; c++) acc[c] = gpb[c];
    HS_SUM:
        for (int p = 0; p < H5 * H5; p++) {
            const ap_uint<GAP_CH * 8> v = in.read();
            for (int c = 0; c < GAP_CH; c++) acc[c] += (acc_t)chan<GAP_CH>(v, c);
        }
        px_t g[GAP_CH];
        for (int c = 0; c < GAP_CH; c++) g[c] = requantize(acc[c], gpm[c], gps[c]);
    HS_FC:
        for (int oc = 0; oc < FC_OUT; oc++) {
            acc_t a = fcb[oc];
            for (int ic = 0; ic < FC_IN; ic++) a += (acc_t)fcw[oc][ic] * (acc_t)g[ic];
            scores[(long)t * FC_OUT + oc] = (score_t)a;
        }
    }
}

// =====================================================================
// Top level
// =====================================================================
//
// Weights are copied from the blobs into on-chip arrays once, before any
// tile is processed. The full int8 weight set is 131.2 KB, which fits in
// BRAM/URAM on a U280, so the kernel never re-reads weights from memory
// no matter how many tiles it runs.
//
// Feature maps are declared static to keep them off the stack — csim
// segfaults otherwise, since conv1's output alone is 147 KB.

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

    // Feature maps are no longer arrays: every stage is a stream
    // (run 13 branch, step 7a). The line buffers and the pool row buffers
    // are local to their stage functions.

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

        for (int oc = 0; oc < FC_OUT; oc++)
            for (int ic = 0; ic < FC_IN; ic++)
                fcw[oc][ic] = w_blob[WOFF_FC + oc * FC_IN + ic];

        LOAD_PARAMS(c1b, c1m, c1s, POFF_CONV1, CONV1_OUT)
        LOAD_PARAMS(c2b, c2m, c2s, POFF_CONV2, CONV2_OUT)
        LOAD_PARAMS(c3b, c3m, c3s, POFF_CONV3, CONV3_OUT)
        LOAD_PARAMS(c4b, c4m, c4s, POFF_CONV4, CONV4_OUT)
        LOAD_PARAMS(c5b, c5m, c5s, POFF_CONV5, CONV5_OUT)
        LOAD_PARAMS(gpb, gpm, gps, POFF_GAP,   GAP_CH)

        for (int i = 0; i < FC_OUT; i++) fcb[i] = p_blob[POFF_FC + i];
    }

    // -----------------------------------------------------------------
    // One tile at a time (step 7a): every stage is a stream function
    // called with n_tiles = 1. Step 7b moves the tile loop into the
    // stages and makes this region a DATAFLOW region.
    // -----------------------------------------------------------------
TILE_LOOP:
    for (int t = 0; t < n_tiles; t++) {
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

        load_tile_stream(tiles + (long)t * TILE_BYTES, s_x1, 1);
        conv3x3_stream<TILE_C, CONV1_OUT, H1, H1, 32, 4>(s_x1, c1w, c1b, c1m, c1s, s_c1, 1);
        maxpool2x2_stream<CONV1_OUT, H1, H1>(s_c1, s_x2, 1);
        conv3x3_stream<CONV1_OUT, CONV2_OUT, H2, H2, 32, 4>(s_x2, c2w, c2b, c2m, c2s, s_c2, 1);
        maxpool2x2_stream<CONV2_OUT, H2, H2>(s_c2, s_x3, 1);
        conv3x3_stream<CONV2_OUT, CONV3_OUT, H3, H3, 32, 1>(s_x3, c3w, c3b, c3m, c3s, s_c3, 1);
        maxpool2x2_stream<CONV3_OUT, H3, H3>(s_c3, s_x4, 1);
        conv3x3_stream<CONV3_OUT, CONV4_OUT, H4, H4, 16, 1>(s_x4, c4w, c4b, c4m, c4s, s_c4, 1);
        maxpool2x2_stream<CONV4_OUT, H4, H4>(s_c4, s_x5, 1);
        conv3x3_stream<CONV4_OUT, CONV5_OUT, H5, H5, 16, 1>(s_x5, c5w, c5b, c5m, c5s, s_c5, 1);
        head_stream(s_c5, gpb, gpm, gps, fcw, fcb, scores + (long)t * FC_OUT, 1);
    }
}
