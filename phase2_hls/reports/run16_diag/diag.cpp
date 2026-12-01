// Diagnostic tops: one stage of the run 16 source each (source unchanged).
#include "pcam_infer.cpp"
void d_pool64(hls::stream<ap_uint<512> > &in, hls::stream<ap_uint<512> > &out, int n) {
    maxpool2x2_stream<64, 24, 24>(in, out, n);
}
void d_pool32(hls::stream<ap_uint<256> > &in, hls::stream<ap_uint<256> > &out, int n) {
    maxpool2x2_stream<32, 48, 48>(in, out, n);
}
void d_head(hls::stream<ap_uint<GAP_CH * 8> > &in, const acc_t gpb[GAP_CH], const acc_t gpm[GAP_CH],
            const acc_t gps[GAP_CH], const wt_t fcw[FC_OUT][FC_IN], const acc_t fcb[FC_OUT],
            score_t *scores, int n) {
    head_stream(in, gpb, gpm, gps, fcw, fcb, scores, n);
}
void d_conv4(hls::stream<ap_uint<512> > &in, const wt_t w[64][64][3][3], const acc_t b[64],
             const acc_t m[64], const acc_t s[64], hls::stream<ap_uint<512> > &out, int n) {
    conv3x3_stream<64, 64, 12, 12, 16, 1>(in, w, b, m, s, out, n);
}
void d_conv1(hls::stream<ap_uint<24> > &in, const wt_t w[16][3][3][3], const acc_t b[16],
             const acc_t m[16], const acc_t s[16], hls::stream<ap_uint<128> > &out, int n) {
    conv3x3_stream<3, 16, 96, 96, 32, 4>(in, w, b, m, s, out, n);
}
