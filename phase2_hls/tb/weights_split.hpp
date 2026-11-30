// weights_split.hpp — the ONE implementation of the weights.bin split.
//
// export.py writes weights.bin; the kernel takes two blobs, w_blob (all
// int8 weights, layer order) and p_blob (all int32 bias/m0/shift, layer
// order). split_weights() below turns the first into the second. It is
// used by:
//
//   phase2_hls/tb/tb_top.cpp         csim / native testbench
//   phase3_cloud/host/host.cpp       the U280 host (via pcam_blobs.hpp)
//   phase3_cloud/host/selfcheck.cpp  CPU self-tests of the split
//
// There is deliberately no second copy anywhere. A wrong split produces
// garbage scores that look like a kernel bug or a bad HBM mapping, so the
// testbench that has been proven bit-exact against golden.py and the
// hardware host must run the same bytes-to-blobs code.
//
// Location: this file sits next to tb_top.cpp on purpose. tb_top.cpp is
// compiled by the HLS csim flow (component hls_config.cfg tb.file_cflags,
// run_hls.tcl add_files -tb) with only -I phase2_hls/src and
// -I artifacts/weights, and those cfgs must not change. A quote-include
// searches the including file's own directory first (gcc and cl), so
// `#include "weights_split.hpp"` from tb_top.cpp resolves here with no new
// -I flag. The Phase 3 host builds add -I phase2_hls/tb (Makefile TB_DIR,
// build_local.bat).
//
// Constraints: header-only, C++14 (MinGW g++ 8.3.0 -std=c++14, the csim
// compiler), raw integer types only — no ap_int.h, no XRT, no float. The
// only project include is params.h (pure #defines, written by export.py).

#ifndef PCAM_WEIGHTS_SPLIT_HPP
#define PCAM_WEIGHTS_SPLIT_HPP

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "params.h"

namespace pcam {

// ---------------------------------------------------------------------
// Layer table (hard-coded; cross-checked against params.h below)
// ---------------------------------------------------------------------
constexpr int kConvIn[5]  = {3, 16, 32, 64, 64};
constexpr int kConvOut[5] = {16, 32, 64, 64, 128};
constexpr int kGapCh = 128;
constexpr int kFcIn  = 128;
constexpr int kFcOut = 2;

constexpr int kWConv1 = 432;
constexpr int kWConv2 = 4608;
constexpr int kWConv3 = 18432;
constexpr int kWConv4 = 36864;
constexpr int kWConv5 = 73728;
constexpr int kWFc    = 256;
constexpr int kWTotal = 134320;                    // int8 weights

// p_blob: each conv layer and GAP contribute bias, m0, shift (3 x OUT
// int32); FC contributes bias only. Same layout as POFF_* in
// phase2_hls/src/pcam_infer.hpp (selfcheck static_asserts the two agree).
constexpr int kPoffConv1 = 0;
constexpr int kPoffConv2 = kPoffConv1 + 3 * 16;    //   48
constexpr int kPoffConv3 = kPoffConv2 + 3 * 32;    //  144
constexpr int kPoffConv4 = kPoffConv3 + 3 * 64;    //  336
constexpr int kPoffConv5 = kPoffConv4 + 3 * 64;    //  528
constexpr int kPoffGap   = kPoffConv5 + 3 * 128;   //  912
constexpr int kPoffFc    = kPoffGap   + 3 * 128;   // 1296
constexpr int kPTotal    = kPoffFc + 2;            // 1298 int32

constexpr std::size_t kWBlobBytes      = kWTotal;                   // 134,320
constexpr std::size_t kPBlobBytes      = 4u * kPTotal;              //   5,192
constexpr std::size_t kWeightsBinBytes = kWBlobBytes + kPBlobBytes; // 139,512

// ---- cross-check against params.h ---------------------------------
static_assert(CONV1_IN == kConvIn[0] && CONV1_OUT == kConvOut[0] && CONV1_K == 3,
              "params.h conv1 changed");
static_assert(CONV2_IN == kConvIn[1] && CONV2_OUT == kConvOut[1] && CONV2_K == 3,
              "params.h conv2 changed");
static_assert(CONV3_IN == kConvIn[2] && CONV3_OUT == kConvOut[2] && CONV3_K == 3,
              "params.h conv3 changed");
static_assert(CONV4_IN == kConvIn[3] && CONV4_OUT == kConvOut[3] && CONV4_K == 3,
              "params.h conv4 changed");
static_assert(CONV5_IN == kConvIn[4] && CONV5_OUT == kConvOut[4] && CONV5_K == 3,
              "params.h conv5 changed");
static_assert(GAP_CH == kGapCh && FC_IN == kFcIn && FC_OUT == kFcOut,
              "params.h GAP/FC changed");
static_assert(kWConv1 == CONV1_OUT * CONV1_IN * 9, "W_CONV1");
static_assert(kWConv2 == CONV2_OUT * CONV2_IN * 9, "W_CONV2");
static_assert(kWConv3 == CONV3_OUT * CONV3_IN * 9, "W_CONV3");
static_assert(kWConv4 == CONV4_OUT * CONV4_IN * 9, "W_CONV4");
static_assert(kWConv5 == CONV5_OUT * CONV5_IN * 9, "W_CONV5");
static_assert(kWFc    == FC_OUT * FC_IN,           "W_FC");
static_assert(kWTotal == kWConv1 + kWConv2 + kWConv3 + kWConv4 + kWConv5 + kWFc,
              "W_TOTAL");
static_assert(kPTotal == 3 * (CONV1_OUT + CONV2_OUT + CONV3_OUT + CONV4_OUT +
                              CONV5_OUT + GAP_CH) + FC_OUT,
              "P_TOTAL");
static_assert(kWeightsBinBytes == 139512, "weights.bin size");

// ---------------------------------------------------------------------
// split_weights
// ---------------------------------------------------------------------
// weights.bin is written per layer as [weights int8][bias int32]
// [m0 int32][shift int32], in the order conv1..conv5, gap, fc. GAP has no
// weight array; FC has no m0 or shift. This function must mirror
// export.py::write_bin exactly — if the two disagree, every score is
// wrong and the cause looks like a kernel bug.
//
// Every byte must be consumed and both blobs must come out at exactly
// W_TOTAL / P_TOTAL, or this prints the error and exits 2 (tb_top.cpp's
// historical behaviour and the host's I/O-error exit code). A file too
// short for the next layer exits 2 the same way instead of reading past
// the end.
//
// int32 values are copied with memcpy from the file's bytes, i.e. in host
// byte order. export.py writes little-endian and every machine this runs
// on (x86-64 csim, x86-64 OCT host) is little-endian.
//
// verbose prints the three lines tb_top.cpp has always printed; their
// text is part of the tb's output contract (shard logs are grepped).
inline void split_weights(const std::vector<unsigned char> &bin,
                          std::vector<std::int8_t> &w_blob,
                          std::vector<std::int32_t> &p_blob,
                          bool verbose = true) {
    struct Layer { int n_w, n_ch; bool has_w, has_req; };
    const Layer layers[] = {
        {kWConv1, kConvOut[0], true,  true },
        {kWConv2, kConvOut[1], true,  true },
        {kWConv3, kConvOut[2], true,  true },
        {kWConv4, kConvOut[3], true,  true },
        {kWConv5, kConvOut[4], true,  true },
        {0,       kGapCh,      false, true },
        {kWFc,    kFcOut,      true,  false},
    };

    w_blob.clear();
    p_blob.clear();
    std::size_t off = 0;

    for (const Layer &L : layers) {
        if (L.has_w) {
            if (off + (std::size_t)L.n_w > bin.size()) {
                std::printf("ERROR: weights.bin truncated (%zu B)\n", bin.size());
                std::exit(2);
            }
            for (int i = 0; i < L.n_w; i++)
                w_blob.push_back((std::int8_t)(signed char)bin[off + i]);
            off += L.n_w;
        }
        // bias always present
        const int n_p = L.has_req ? 3 : 1;      // bias [, m0, shift]
        for (int k = 0; k < n_p; k++) {
            if (off + 4 * (std::size_t)L.n_ch > bin.size()) {
                std::printf("ERROR: weights.bin truncated (%zu B)\n", bin.size());
                std::exit(2);
            }
            for (int i = 0; i < L.n_ch; i++) {
                std::int32_t v;
                std::memcpy(&v, &bin[off + 4 * i], 4);
                p_blob.push_back(v);
            }
            off += 4 * (std::size_t)L.n_ch;
        }
    }

    if (verbose) {
        std::printf("weights.bin : %zu B consumed of %zu\n", off, bin.size());
        std::printf("w_blob      : %zu int8  (expected %d)\n", w_blob.size(), kWTotal);
        std::printf("p_blob      : %zu int32 (expected %d)\n", p_blob.size(), kPTotal);
    }

    if (off != bin.size() || (int)w_blob.size() != kWTotal ||
        (int)p_blob.size() != kPTotal) {
        std::printf("ERROR: weights.bin layout does not match params.h.\n"
                    "       Re-run export.py, or reconcile split_weights()\n"
                    "       with export.py::write_bin.\n");
        std::exit(2);
    }
}

}  // namespace pcam

#endif  // PCAM_WEIGHTS_SPLIT_HPP
