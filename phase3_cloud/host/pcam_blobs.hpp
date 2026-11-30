// pcam_blobs.hpp — host-side data plumbing for the Phase 3 host program
// (host.cpp, both backends) and its CPU self-tests (selfcheck.cpp).
//
// Header-only. No XRT, no ap_int.h, no float. Everything here is the host
// half of the contract the Phase 2 testbench (phase2_hls/tb/tb_top.cpp)
// already exercises in C simulation:
//
//   weights.bin    -> split_weights() -> w_blob (int8) + p_blob (int32)
//                     phase2_hls/tb/weights_split.hpp: the SAME function
//                     tb_top.cpp calls. There is no host-side copy.
//   test_tiles.bin -> tile i = bytes [i*27648, (i+1)*27648), untouched
//   kernel scores  -> score_i = out[2i+1] - out[2i]
//   compare        -> exact int32 equality against test_golden_scores.i32
//
// C++14 on purpose: the CPU host build compiles next to
// phase2_hls/src/pcam_infer.cpp with the same -std=c++14 the HLS csim uses.

#ifndef PCAM_BLOBS_HPP
#define PCAM_BLOBS_HPP

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

// The shared split: layer table (static_asserted against params.h) and
// split_weights(). Found via -I phase2_hls/tb (Makefile TB_DIR,
// build_local.bat). It includes params.h (-I artifacts/weights).
#include "weights_split.hpp"

namespace pcam {

constexpr int kTileC = 3, kTileH = 96, kTileW = 96;
constexpr std::size_t kTileBytes = 27648;          // CHW, contiguous

constexpr int kTestTiles = 32768;
constexpr unsigned long long kTestTilesBytes =
    (unsigned long long)kTestTiles * kTileBytes;   // 905,969,664
constexpr std::size_t kGoldenBytes = 4u * kTestTiles;   // 131,072

static_assert(TILE_C == kTileC && TILE_H == kTileH && TILE_W == kTileW,
              "params.h tile shape changed");
static_assert(TILE_BYTES == (int)kTileBytes, "params.h TILE_BYTES changed");
static_assert(kTestTilesBytes == 905969664ULL, "test_tiles.bin size");

// ---------------------------------------------------------------------
// I/O errors
// ---------------------------------------------------------------------
// Every helper below prints its ERROR line and then throws IoError; none
// of them calls std::exit. host.cpp catches IoError, releases the backend
// (backend_close) if it is open, and returns exit code 2. That matters
// because TileFile::read runs after backend_open: exiting from inside it
// would leave the XRT device, kernel and BOs to static destruction, which
// can hang or crash in XRT. (weights_split.hpp still exits 2 directly, but
// split_weights() only runs before backend_open.)
struct IoError : std::runtime_error {
    explicit IoError(const std::string &what) : std::runtime_error(what) {}
};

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
        throw IoError(path);
    }
    std::vector<unsigned char> buf((std::size_t)n);
    std::ifstream f(path, std::ios::binary);
    if (n > 0 && !f.read(reinterpret_cast<char *>(buf.data()), (std::streamsize)n)) {
        std::printf("ERROR: short read on %s\n", path.c_str());
        throw IoError(path);
    }
    return buf;
}

// Expect an exact size; exit 2 otherwise.
inline void require_size(const std::string &path, unsigned long long expected) {
    const long long n = file_size(path);
    if (n < 0) {
        std::printf("ERROR: cannot open %s\n", path.c_str());
        throw IoError(path);
    }
    if ((unsigned long long)n != expected) {
        std::printf("ERROR: %s is %lld B, expected %llu B\n",
                    path.c_str(), n, expected);
        throw IoError(path);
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
            throw IoError(path);
        }
        if ((unsigned long long)n % kTileBytes != 0) {
            std::printf("ERROR: %s is %lld B, not a multiple of %zu B/tile\n",
                        path.c_str(), n, kTileBytes);
            throw IoError(path);
        }
        n_tiles_ = (long long)((unsigned long long)n / kTileBytes);
        f_.open(path, std::ios::binary);
        if (!f_) {
            std::printf("ERROR: cannot open %s\n", path.c_str());
            throw IoError(path);
        }
    }

    long long n_tiles() const { return n_tiles_; }

    // Copy tiles [first, first+count) into dst (count * 27648 bytes).
    void read(long long first, long long count, unsigned char *dst) {
        if (first < 0 || count < 0 || first > n_tiles_ || count > n_tiles_ - first) {
            std::printf("ERROR: tile range [%lld, %lld) outside %s (%lld tiles)\n",
                        first, first + count, path_.c_str(), n_tiles_);
            throw IoError(path_);
        }
        const std::streamoff off = (std::streamoff)first * (std::streamoff)kTileBytes;
        const std::streamsize len = (std::streamsize)count * (std::streamsize)kTileBytes;
        f_.clear();
        f_.seekg(off, std::ios::beg);
        if (!f_ || !f_.read(reinterpret_cast<char *>(dst), len)) {
            std::printf("ERROR: short read on %s at tile %lld\n", path_.c_str(), first);
            throw IoError(path_);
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
        throw IoError(path);
    }
    std::vector<std::int32_t> g(raw.size() / 4);
    for (std::size_t i = 0; i < g.size(); i++)
        std::memcpy(&g[i], &raw[4 * i], 4);
    return g;
}

// ---------------------------------------------------------------------
// Score derivation — identical to tb_top.cpp:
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
// call's scores buffer with this logit pair, and the backend puts it in
// the kernel's output buffer before the kernel starts (hardware: copy into
// the scores BO and sync to the device). If a tile's pair still equals the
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
constexpr std::int32_t kSentinelLo = 0x7FFFFFFF;                // out[2i]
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
// Multi-CU slicing: a call of n tiles split over K compute units into
// contiguous, near-equal slices. CU k gets [off, off+len); the first
// n % K CUs get one extra tile. Every tile is covered exactly once.
// Used inside the XRT backend; unit-tested by selfcheck.
// ---------------------------------------------------------------------
inline void cu_slice(long long n, int K, int k, long long &off, long long &len) {
    const long long base = n / K, rem = n % K;
    off = k * base + (k < rem ? k : rem);
    len = base + (k < rem ? 1 : 0);
}

// Tiles each CU's buffers must hold for calls of up to `block` tiles.
inline long long cu_cap(long long block, int K) {
    return (block + K - 1) / K;
}

// ---------------------------------------------------------------------
// compare — exact int32 equality. No tolerance, ever.
// ---------------------------------------------------------------------
// Accumulates over blocks: compare_block() per block, then finish() once
// with the number of tiles the caller meant to compare. Comparing fewer is
// a failure (a vacuous PASS is not a PASS), and so is any tile whose
// output still held the sentinel ("not written").
struct CompareResult {
    long long compared = 0;
    long long bad = 0;
    long long first_bad = -1;          // absolute tile index
    std::int32_t first_got = 0;        // score at first_bad
    std::int32_t first_gold = 0;       // golden score at first_bad
    long long not_written = 0;         // tiles whose logits kept the sentinel
    long long first_not_written = -1;  // absolute tile index
    bool ok = false;
};

// got[i] is the score for absolute tile index (first_tile + i); gold is
// indexed by absolute tile index. If written is non-null, tiles with
// written[i] == 0 are counted as compared but not diffed (the caller has
// already counted them as not written; their score is meaningless).
// Prints up to 10 diff lines over the whole accumulation.
inline void compare_block(const std::int32_t *got, long long n_got,
                          const std::vector<std::int32_t> &gold,
                          long long first_tile, CompareResult &r,
                          const unsigned char *written = nullptr,
                          bool verbose = true) {
    for (long long i = 0; i < n_got; i++) {
        const long long t = first_tile + i;
        if (t < 0 || t >= (long long)gold.size()) break;
        r.compared++;
        if (written && !written[i]) continue;
        if (got[i] != gold[(std::size_t)t]) {
            if (r.first_bad < 0) {
                r.first_bad  = t;
                r.first_got  = got[i];
                r.first_gold = gold[(std::size_t)t];
            }
            if (verbose && r.bad < 10)
                std::printf("  tile %6lld: got %12d  golden %12d\n",
                            t, (int)got[i], (int)gold[(std::size_t)t]);
            r.bad++;
        }
    }
}

inline void finish(CompareResult &r, long long n_expected, bool verbose = true) {
    r.ok = (r.bad == 0 && r.not_written == 0 && r.compared == n_expected &&
            n_expected > 0);
    if (verbose && r.compared != n_expected)
        std::printf("FAIL: compared %lld of %lld tiles\n", r.compared, n_expected);
}

// One-shot form: compare n_got scores, expecting n_expected.
inline CompareResult compare(const std::int32_t *got, long long n_got,
                             const std::vector<std::int32_t> &gold,
                             long long first_tile, long long n_expected,
                             bool verbose = true) {
    CompareResult r;
    compare_block(got, n_got, gold, first_tile, r, nullptr, verbose);
    finish(r, n_expected, verbose);
    return r;
}

// ---------------------------------------------------------------------
// run_pass — the block loop of the host program.
// ---------------------------------------------------------------------
// Tiles [first, first + n_total) in blocks of up to `block` tiles (the
// last block may be partial). Per block:
//   1. read_fn(first_tile, n, tile_buf)  tiles into the host block buffer,
//                                        laid out exactly as HBM holds
//                                        them: n x 27,648 B, CHW,
//                                        contiguous
//   2. fill_sentinel(logit_buf, n)       "not written" marker
//   3. run_fn(tile_buf, n, logit_buf)    the kernel call. On entry
//                                        logit_buf holds the sentinel; the
//                                        backend must put it in the
//                                        kernel's output buffer before
//                                        starting, and copy the kernel's
//                                        2n int32 logits back after.
//   4. sentinel check, score_of(), compare_block() against gold
// tile_buf must hold block * 27,648 B, logit_buf block * 2 int32. The
// caller times read_fn and run_fn; nothing in here is timed.
template <class ReadFn, class RunFn>
CompareResult run_pass(long long first, long long n_total, long long block,
                       const std::vector<std::int32_t> &gold,
                       unsigned char *tile_buf, std::int32_t *logit_buf,
                       ReadFn read_fn, RunFn run_fn, bool verbose = true) {
    CompareResult r;
    std::vector<std::int32_t> sc((std::size_t)block);
    std::vector<unsigned char> wr((std::size_t)block);
    for (long long b0 = 0; b0 < n_total; b0 += block) {
        const long long n = (n_total - b0 < block) ? (n_total - b0) : block;
        read_fn(first + b0, n, tile_buf);
        fill_sentinel(logit_buf, (std::size_t)n);
        run_fn(tile_buf, (int)n, logit_buf);
        for (long long i = 0; i < n; i++) {
            const bool w = !is_sentinel(logit_buf, (std::size_t)i);
            wr[(std::size_t)i] = w ? 1 : 0;
            if (!w) {
                if (r.first_not_written < 0) r.first_not_written = first + b0 + i;
                r.not_written++;
            }
            sc[(std::size_t)i] = score_of(logit_buf, (std::size_t)i);
        }
        compare_block(sc.data(), n, gold, first + b0, r, wr.data(), verbose);
    }
    if (verbose && r.not_written > 0)
        std::printf("FAIL: %lld/%lld tiles not written by the kernel "
                    "(output still the sentinel; first at tile %lld)\n",
                    r.not_written, n_total, r.first_not_written);
    finish(r, n_total, verbose);
    return r;
}

}  // namespace pcam

#endif  // PCAM_BLOBS_HPP
