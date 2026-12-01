// Diagnostic pool variants (scratch only; the repo source is not changed).
#include "pcam_infer.cpp"
// A: the run 16 pool at small C.
void d_pool8 (hls::stream<ap_uint<64> >  &in, hls::stream<ap_uint<64> >  &out, int n) { maxpool2x2_stream<8, 24, 24>(in, out, n); }
void d_pool16(hls::stream<ap_uint<128> > &in, hls::stream<ap_uint<128> > &out, int n) { maxpool2x2_stream<16, 24, 24>(in, out, n); }
// B: one combinational byte-wise max, no stream/loop around it.
void d_bmax64(ap_uint<512> p, ap_uint<512> q, ap_uint<512> &r) {
    ap_uint<512> t = 0;
    for (int c = 0; c < 64; c++) {
#pragma HLS UNROLL
        const px_t a = p.range(c * 8 + 7, c * 8), b = q.range(c * 8 + 7, c * 8);
        t.range(c * 8 + 7, c * 8) = a > b ? a : b;
    }
    r = t;
}
// C: pool, packing by shift-concatenation instead of part-set writes.
template <int C, int H, int W>
static void pool_cat(hls::stream<ap_uint<C * 8> > &in, hls::stream<ap_uint<C * 8> > &out, int n_tiles) {
    typedef ap_uint<C * 8> pix_t;
    pix_t rowbuf[W / 2];
    pix_t left = 0;
    for (int t = 0; t < n_tiles; t++)
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const pix_t v = in.read();
                if ((x & 1) == 0) { left = v; }
                else {
                    const pix_t up = rowbuf[x / 2];
                    pix_t pair = 0, res = 0;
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
void d_poolcat64(hls::stream<ap_uint<512> > &in, hls::stream<ap_uint<512> > &out, int n) { pool_cat<64, 24, 24>(in, out, n); }
