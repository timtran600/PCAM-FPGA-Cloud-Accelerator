// pcam_blobs.hpp — host-side data plumbing shared by every Phase 3 host
// build (selfcheck, emul, and the XRT hardware host).
//
// Header-only. No XRT, no ap_int.h, no float. Everything here is the host
// half of the contract the Phase 2 testbench (phase2_hls/tb/tb_top.cpp)
// already exercises in C simulation:
//
//   weights.bin  -> split_weights() -> w_blob (int8) + p_blob (int32)
//   test_tiles.bin -> tile i = bytes [i*27648, (i+1)*27648), untouched
//   kernel scores  -> score_i = out[2i+1] - out[2i]
//   compare()      -> exact int32 equality against test_golden_scores.i32
//
// If any of these disagrees with tb_top.cpp, tb_top.cpp is right: it is
// the path that has been proven bit-exact against golden.py.
//
// C++14-compatible on purpose: the emul build compiles it next to
// phase2_hls/src/pcam_infer.cpp with the same -std=c++14 the HLS csim uses.

#ifndef PCAM_BLOBS_HPP
#define PCAM_BLOBS_HPP

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

// Dimensions-only header written by export.py (artifacts/weights/params.h).
// It is pure #defines, no ap_int. It is included only to cross-check the
// hard-coded table below; nothing here reads a value from it at run time.
#include "params.h"

namespace pcam {

// ---------------------------------------------------------------------
// Layer table (hard-coded; cross-checked against params.h below)
// ---------------------------------------------------------------------
constexpr int kTileC = 3, kTileH = 96, kTileW = 96;
constexpr std::size_t kTileBytes = 27648;          // CHW, contiguous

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
// phase2_hls/src/pcam_infer.hpp.
constexpr int kPoffConv1 = 0;
constexpr int kPoffConv2 = kPoffConv1 + 3 * 16;    //   48
constexpr int kPoffConv3 = kPoffConv2 + 3 * 32;    //  144
constexpr int kPoffConv4 = kPoffConv3 + 3 * 64;    //  336
constexpr int kPoffConv5 = kPoffConv4 + 3 * 64;    //  528
constexpr int kPoffGap   = kPoffConv5 + 3 * 128;   //  912
constexpr int kPoffFc    = kPoffGap   + 3 * 128;   // 1296
constexpr int kPTotal    = kPoffFc + 2;            // 1298 int32

constexpr std::size_t kWBlobBytes   = kWTotal;                 // 134,320
constexpr std::size_t kPBlobBytes   = 4u * kPTotal;            //   5,192
constexpr std::size_t kWeightsBinBytes = kWBlobBytes + kPBlobBytes; // 139,512

constexpr int kTestTiles = 32768;
constexpr unsigned long long kTestTilesBytes =
    (unsigned long long)kTestTiles * kTileBytes;               // 905,969,664
constexpr std::size_t kGoldenBytes = 4u * kTestTiles;          // 131,072

// ---- cross-check against params.h ---------------------------------
static_assert(TILE_C == kTileC && TILE_H == kTileH && TILE_W == kTileW,
              "params.h tile shape changed");
static_assert(TILE_BYTES == (int)kTileBytes, "params.h TILE_BYTES changed");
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
static_assert(kTestTilesBytes == 905969664ULL, "test_tiles.bin size");

// ---------------------------------------------------------------------
// File helpers. 64-bit offsets throughout (std::streamoff), so nothing
// depends on long being 64-bit (it is 32-bit on Windows).
// ---------------------------------------------------------------------

// Size in bytes, or -1 if the file cannot be opened.
inline long long file_size(const std::string &path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return -1;
    const std::streamoff n = f.tellg();
    return (long long)n;
}

// Whole file. Exits 2 on any I/O problem.
inline std::vector<unsigned char> read_file(const std::string &path) {
    const long long n = file_size(path);
    if (n < 0) {
        std::printf("ERROR: cannot open %s\n", path.c_str());
        std::exit(2);
    }
    std::vector<unsigned char> buf((std::size_t)n);
    std::ifstream f(path, std::ios::binary);
    if (n > 0 && !f.read(reinterpret_cast<char *>(buf.data()), (std::streamsize)n)) {
        std::printf("ERROR: short read on %s\n", path.c_str());
        std::exit(2);
    }
    return buf;
}

// Expect an exact size; exit 2 otherwise.
inline void require_size(const std::string &path, unsigned long long expected) {
    const long long n = file_size(path);
    if (n < 0) {
        std::printf("ERROR: cannot open %s\n", path.c_str());
        std::exit(2);
    }
    if ((unsigned long long)n != expected) {
        std::printf("ERROR: %s is %lld B, expected %llu B\n",
                    path.c_str(), n, expected);
        std::exit(2);
    }
}

// ---------------------------------------------------------------------
// split_weights — byte-for-byte port of tb_top.cpp::split_weights.
// ---------------------------------------------------------------------
// weights.bin is written per layer as [weights int8][bias int32]
// [m0 int32][shift int32], in the order conv1..conv5, gap, fc. GAP has no
// weight array; FC has no m0 or shift. This must mirror
// export.py::write_bin exactly. Every byte must be consumed, and both
// blobs must come out at exactly W_TOTAL / P_TOTAL, or the run aborts
// with exit code 2.
//
// int32 values are copied with memcpy from the file's bytes, i.e. in host
// byte order — the same as tb_top.cpp. export.py writes little-endian and
// every host this runs on (x86-64) is little-endian.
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

// ---------------------------------------------------------------------
// Tile file: tile i = bytes [i*27648, (i+1)*27648). Bytes are passed
// through untouched (uint8, CHW) — no reordering, no normalization.
// ---------------------------------------------------------------------
class TileFile {
public:
    explicit TileFile(const std::string &path) : path_(path) {
        const long long n = file_size(path);
        if (n < 0) {
            std::printf("ERROR: cannot open %s\n", path.c_str());
            std::exit(2);
        }
        if ((unsigned long long)n % kTileBytes != 0) {
            std::printf("ERROR: %s is %lld B, not a multiple of %zu B/tile\n",
                        path.c_str(), n, kTileBytes);
            std::exit(2);
        }
        n_tiles_ = (long long)((unsigned long long)n / kTileBytes);
        f_.open(path, std::ios::binary);
        if (!f_) {
            std::printf("ERROR: cannot open %s\n", path.c_str());
            std::exit(2);
        }
    }

    long long n_tiles() const { return n_tiles_; }

    // Copy tiles [first, first+count) into dst (count * 27648 bytes).
    void read(long long first, long long count, unsigned char *dst) {
        if (first < 0 || count < 0 || first + count > n_tiles_) {
            std::printf("ERROR: tile range [%lld, %lld) outside %s (%lld tiles)\n",
                        first, first + count, path_.c_str(), n_tiles_);
            std::exit(2);
        }
        const std::streamoff off = (std::streamoff)first * (std::streamoff)kTileBytes;
        const std::streamsize len = (std::streamsize)count * (std::streamsize)kTileBytes;
        f_.clear();
        f_.seekg(off, std::ios::beg);
        if (!f_ || !f_.read(reinterpret_cast<char *>(dst), len)) {
            std::printf("ERROR: short read on %s at tile %lld\n", path_.c_str(), first);
            std::exit(2);
        }
    }

private:
    std::string path_;
    std::ifstream f_;
    long long n_tiles_ = 0;
};

// Golden scores: exactly one int32 per tile in the tiles file (same check
// as tb_top.cpp). Exits 2 on a length mismatch.
inline std::vector<std::int32_t> read_golden(const std::string &path,
                                             long long tiles_in_file) {
    const std::vector<unsigned char> raw = read_file(path);
    if ((unsigned long long)raw.size() != 4ULL * (unsigned long long)tiles_in_file) {
        std::printf("ERROR: %s is %zu B, expected %llu B\n"
                    "       (4 B x %lld tiles in the tiles file). The vector\n"
                    "       files are out of sync; regenerate both from one export.\n",
                    path.c_str(), raw.size(),
                    4ULL * (unsigned long long)tiles_in_file, tiles_in_file);
        std::exit(2);
    }
    std::vector<std::int32_t> g(raw.size() / 4);
    for (std::size_t i = 0; i < g.size(); i++)
        std::memcpy(&g[i], &raw[4 * i], 4);
    return g;
}

// ---------------------------------------------------------------------
// Score derivation — identical to tb_top.cpp line ~200:
//     got = (int)out[2*i+1] - (int)out[2*i]
// The kernel emits two int32 logits per tile; the golden file holds their
// difference. The subtraction is done in uint32 and cast back so a
// wrap-around (never observed; logits are far from 2^31) is defined
// two's-complement behaviour instead of signed-overflow UB.
// ---------------------------------------------------------------------
inline std::int32_t score_of(const std::int32_t *out, std::size_t i) {
    const std::uint32_t hi = (std::uint32_t)out[2 * i + 1];
    const std::uint32_t lo = (std::uint32_t)out[2 * i];
    return (std::int32_t)(hi - lo);
}

// ---------------------------------------------------------------------
// "Not written" sentinel for the kernel's output buffer.
// ---------------------------------------------------------------------
// Before every kernel call whose output is compared, the host fills the
// call's slice of the scores buffer with this logit pair (and, on
// hardware, syncs it to the device). If a tile's pair still equals the
// sentinel after the call, the kernel did not write it — e.g. it
// COMPLETED with n_tiles = 0, or the buffer still holds an earlier call's
// (or an earlier process's) scores. That tile is a failure, independent of
// what score_of() of the pair happens to be: score_of(sentinel) = -1 (mod
// 2^32) could collide with a real golden score, so the check is on the
// raw pair, never on the derived score.
//
// A genuine output equal to the sentinel pair would be reported as "not
// written" — a false FAIL, never a false PASS. Both values sit at the
// int32 extremes, far outside any logit golden.py has produced.
constexpr std::int32_t kSentinelLo = 0x7FFFFFFF;            // out[2i]
constexpr std::int32_t kSentinelHi = (std::int32_t)0x80000001;  // out[2i+1]

inline void fill_sentinel(std::int32_t *logits, std::size_t n_tiles) {
    for (std::size_t i = 0; i < n_tiles; i++) {
        logits[2 * i]     = kSentinelLo;
        logits[2 * i + 1] = kSentinelHi;
    }
}

inline bool is_sentinel(const std::int32_t *logits, std::size_t i) {
    return logits[2 * i] == kSentinelLo && logits[2 * i + 1] == kSentinelHi;
}

// ---------------------------------------------------------------------
// Multi-CU slicing: batch of n tiles split over K compute units into
// contiguous, near-equal slices. CU k gets [off, off+len); the first
// n % K CUs get one extra tile. Every tile is covered exactly once.
// ---------------------------------------------------------------------
inline void cu_slice(long long n, int K, int k, long long &off, long long &len) {
    const long long base = n / K, rem = n % K;
    off = k * base + (k < rem ? k : rem);
    len = base + (k < rem ? 1 : 0);
}

// Tiles each CU's buffers must hold for batches of up to `batch` tiles.
inline long long cu_cap(long long batch, int K) {
    return (batch + K - 1) / K;
}

// ---------------------------------------------------------------------
// compare — exact int32 equality. No tolerance, ever.
// ---------------------------------------------------------------------
// got[i] is the score for absolute tile index (first_tile + i); gold is
// indexed by absolute tile index. n_expected is how many tiles the caller
// meant to compare; comparing fewer is a failure (a vacuous PASS is not a
// PASS). Prints up to 10 diffs and the first bad absolute tile index.
struct CompareResult {
    long long compared = 0;
    long long bad = 0;
    long long first_bad = -1;          // absolute tile index
    long long not_written = 0;         // tiles whose logits kept the sentinel
    long long first_not_written = -1;  // absolute tile index
    bool ok = false;
};

inline CompareResult compare(const std::int32_t *got, long long n_got,
                             const std::vector<std::int32_t> &gold,
                             long long first_tile, long long n_expected,
                             bool verbose = true) {
    CompareResult r;
    for (long long i = 0; i < n_got; i++) {
        const long long t = first_tile + i;
        if (t < 0 || t >= (long long)gold.size()) break;
        r.compared++;
        if (got[i] != gold[(std::size_t)t]) {
            if (r.first_bad < 0) r.first_bad = t;
            if (verbose && r.bad < 10)
                std::printf("  tile %6lld: got %12d  golden %12d\n",
                            t, (int)got[i], (int)gold[(std::size_t)t]);
            r.bad++;
        }
    }
    r.ok = (r.bad == 0 && r.compared == n_expected && n_expected > 0);
    if (verbose && r.compared != n_expected)
        std::printf("FAIL: compared %lld of %lld tiles\n", r.compared, n_expected);
    return r;
}

// ---------------------------------------------------------------------
// run_batches — the batching / sentinel / scoring / comparing loop shared
// by the emul build and the hardware host (full passes, kernel-only
// passes, fresh-load invocations and sweep calls all go through it).
// ---------------------------------------------------------------------
// tiles  : host copy of tiles [0, n_total), n_total * 27648 bytes
// run_fn : void(const unsigned char *batch_tiles, int n, std::int32_t *logits)
//          On entry logits[0, 2n) holds the sentinel pair for every tile.
//          run_fn must put exactly those values into the kernel's output
//          buffer before starting the kernel (hardware: copy into the
//          scores BO and sync to device), run the kernel on n tiles, and
//          copy the kernel's 2n int32 logits back into logits.
// Scores for every tile are written to scores_out (size n_total). Any
// tile whose logit pair is still the sentinel fails as "not written";
// then the whole set is compared exactly against gold.
template <class RunFn>
CompareResult run_batches(const unsigned char *tiles, long long n_total,
                          long long batch,
                          const std::vector<std::int32_t> &gold,
                          std::vector<std::int32_t> &scores_out,
                          RunFn run_fn, bool verbose = true) {
    scores_out.assign((std::size_t)n_total, 0);
    std::vector<std::int32_t> logits((std::size_t)(batch * kFcOut));
    long long not_written = 0, first_not_written = -1;
    for (long long b0 = 0; b0 < n_total; b0 += batch) {
        const long long n = (n_total - b0 < batch) ? (n_total - b0) : batch;
        fill_sentinel(logits.data(), (std::size_t)n);
        run_fn(tiles + (std::size_t)b0 * kTileBytes, (int)n, logits.data());
        for (long long i = 0; i < n; i++) {
            if (is_sentinel(logits.data(), (std::size_t)i)) {
                if (first_not_written < 0) first_not_written = b0 + i;
                not_written++;
            }
            scores_out[(std::size_t)(b0 + i)] = score_of(logits.data(), (std::size_t)i);
        }
    }
    if (verbose && not_written > 0)
        std::printf("FAIL: %lld/%lld tiles not written by the kernel "
                    "(output still the sentinel; first at tile %lld)\n",
                    not_written, n_total, first_not_written);
    CompareResult r = compare(scores_out.data(), n_total, gold, 0, n_total,
                              verbose && not_written == 0);
    r.not_written = not_written;
    r.first_not_written = first_not_written;
    if (not_written > 0) r.ok = false;
    return r;
}

}  // namespace pcam

#endif  // PCAM_BLOBS_HPP
