// tb_top.cpp — whole-network testbench.
//
// Reads the same files the golden model wrote and compares the kernel's
// int32 scores against test_golden_scores.i32. The pass criterion is
// exact equality on every tile. There is no tolerance and no "close
// enough" — a single differing LSB is a failure, because bit-exactness
// against the golden model is the project's definition of correctness.
//
// Build inputs (paths relative to the repo root, overridable by argv):
//   artifacts/weights/weights.bin
//   artifacts/vectors/test_tiles.bin
//   artifacts/vectors/test_golden_scores.i32
//
// Usage:
//   tb_top [n_tiles] [artifacts_dir] [first_tile]
//
// first_tile (default 0) selects the slice [first_tile, first_tile+n_tiles)
// of the test split, so the full split can be checked as independent
// shards in parallel. Tile indices printed are global indices.
//
// Start with a small n_tiles while debugging. A mismatch on tile 0 means
// something structural; a mismatch on tile 4,137 only means rounding.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>

#include "pcam_infer.hpp"
#include "weights_split.hpp"   // same directory; no extra -I needed

static std::vector<unsigned char> read_file(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) {
        printf("ERROR: cannot open %s\n", path.c_str());
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> buf(n);
    if (fread(buf.data(), 1, n, f) != (size_t)n) {
        printf("ERROR: short read on %s\n", path.c_str());
        exit(2);
    }
    fclose(f);
    return buf;
}

// Size of a file in bytes, without reading it. ftell() returns long, which
// is 32-bit on Windows; test_tiles.bin (32,768 x 27,648 B = 906 MB) fits.
static long file_size(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) {
        printf("ERROR: cannot open %s\n", path.c_str());
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}

// Read n bytes starting at byte offset off (caller has checked
// off + n <= size). 64-bit seek so offsets past 2 GiB stay correct.
static std::vector<unsigned char> read_range(const std::string &path,
                                             long long off, size_t n) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) {
        printf("ERROR: cannot open %s\n", path.c_str());
        exit(2);
    }
#ifdef _WIN32
    if (_fseeki64(f, off, SEEK_SET) != 0) {
#else
    if (fseeko(f, (off_t)off, SEEK_SET) != 0) {
#endif
        printf("ERROR: seek to %lld failed on %s\n", off, path.c_str());
        exit(2);
    }
    std::vector<unsigned char> buf(n);
    if (fread(buf.data(), 1, n, f) != n) {
        printf("ERROR: short read on %s\n", path.c_str());
        exit(2);
    }
    fclose(f);
    return buf;
}

// The weights.bin -> w_blob / p_blob split lives in weights_split.hpp
// (same directory), shared with the Phase 3 host so there is exactly one
// implementation. It works on raw int8/int32; this testbench converts to
// the kernel's ap types below. The layout constants must agree with the
// kernel's own offsets in pcam_infer.hpp.
static_assert(pcam::kWTotal == W_TOTAL, "weights_split.hpp vs pcam_infer.hpp W_TOTAL");
static_assert(pcam::kPTotal == P_TOTAL, "weights_split.hpp vs pcam_infer.hpp P_TOTAL");

static void split_weights(const std::vector<unsigned char> &bin,
                          std::vector<wt_t> &w_blob,
                          std::vector<acc_t> &p_blob) {
    std::vector<std::int8_t>  w_raw;
    std::vector<std::int32_t> p_raw;
    pcam::split_weights(bin, w_raw, p_raw);   // prints, exits 2 on mismatch
    w_blob.assign(w_raw.size(), wt_t(0));
    p_blob.assign(p_raw.size(), acc_t(0));
    for (size_t i = 0; i < w_raw.size(); i++) w_blob[i] = (wt_t)w_raw[i];
    for (size_t i = 0; i < p_raw.size(); i++) p_blob[i] = (acc_t)p_raw[i];
}

int main(int argc, char **argv) {
    const int n_tiles = (argc > 1) ? atoi(argv[1]) : 16;
    const std::string art = (argc > 2) ? argv[2] : "../../../../../../artifacts";
    const int first = (argc > 3) ? atoi(argv[3]) : 0;

    // atoi() returns 0 on garbage; 0 tiles would be a vacuous PASS.
    if (n_tiles < 1) {
        printf("ERROR: n_tiles must be >= 1 (argv[1] = '%s')\n",
               argc > 1 ? argv[1] : "");
        return 2;
    }
    if (first < 0) {
        printf("ERROR: first_tile must be >= 0 (argv[3] = '%s')\n", argv[3]);
        return 2;
    }

    printf("=== pcam_infer C simulation ===\n");
    printf("tiles       : %d (global indices %d..%d)\n", n_tiles, first,
           first + n_tiles - 1);
    printf("artifacts   : %s\n\n", art.c_str());

    std::vector<wt_t>  w_blob;
    std::vector<acc_t> p_blob;
    split_weights(read_file(art + "/weights/weights.bin"), w_blob, p_blob);

    // avail comes from the file size; only the n_tiles under test are read.
    const std::string tiles_path = art + "/vectors/test_tiles.bin";
    const int avail = (int)(file_size(tiles_path) / TILE_BYTES);
    if ((long long)first + n_tiles > avail) {
        printf("ERROR: tiles %d..%d requested, only %d in test_tiles.bin\n",
               first, first + n_tiles - 1, avail);
        return 2;
    }
    printf("test_tiles  : %d tiles available\n", avail);

    std::vector<unsigned char> tiles =
        read_range(tiles_path, (long long)first * TILE_BYTES,
                   (size_t)n_tiles * TILE_BYTES);
    std::vector<unsigned char> gold_raw =
        read_file(art + "/vectors/test_golden_scores.i32");

    // Exactly one int32 golden score per tile in test_tiles.bin. A length
    // mismatch means the two vector files came from different export runs.
    // Together with first + n_tiles <= avail above, this also guarantees
    // gold_raw.size() >= 4 * (first + n_tiles) for the copy below.
    if (gold_raw.size() != 4 * (size_t)avail) {
        printf("ERROR: test_golden_scores.i32 is %zu B, expected %zu B\n"
               "       (4 B x %d tiles in test_tiles.bin). The vector files\n"
               "       are out of sync; regenerate both from one export.\n",
               gold_raw.size(), 4 * (size_t)avail, avail);
        return 2;
    }
    printf("golden      : %zu scores\n\n", gold_raw.size() / 4);

    // golden scores are the DIFFERENCE logit[1]-logit[0], one int32 each
    std::vector<int> gold(n_tiles);
    for (int i = 0; i < n_tiles; i++)
        memcpy(&gold[i], &gold_raw[4 * ((size_t)first + i)], 4);

    // The buffers are allocated for at least TB_MIN_TILES tiles (padding
    // zero-filled, never compared). C/RTL cosim copies `depth` elements of
    // each m_axi pointer, and the cosim components (DSE run 18 on) declare
    // depths for 4 tiles; with n_tiles < 4 a buffer of exactly n_tiles
    // would be read past its end by the cosim wrapper. The kernel is still
    // called with n_tiles, and only n_tiles results are compared.
    const int TB_MIN_TILES = 4;
    const int alloc_tiles = n_tiles > TB_MIN_TILES ? n_tiles : TB_MIN_TILES;
    std::vector<px_t> tin((size_t)alloc_tiles * TILE_BYTES, px_t(0));
    for (int i = 0; i < n_tiles * TILE_BYTES; i++) tin[i] = (px_t)tiles[i];

    std::vector<score_t> out((size_t)alloc_tiles * FC_OUT, score_t(0));

    printf("running kernel...\n");
    pcam_infer(w_blob.data(), p_blob.data(), tin.data(), out.data(), n_tiles);

    // -----------------------------------------------------------------
    // Compare. The kernel emits two logits; the golden file holds their
    // difference, which is what the host thresholds.
    // -----------------------------------------------------------------
    int bad = 0, first_bad = -1, compared = 0;
    for (int i = 0; i < n_tiles; i++) {
        compared++;
        const int got = (int)out[2 * i + 1] - (int)out[2 * i];
        if (got != gold[i]) {
            if (first_bad < 0) first_bad = first + i;
            if (bad < 10)
                printf("  tile %6d: got %12d  golden %12d  diff %d\n",
                       first + i, got, gold[i], got - gold[i]);
            bad++;
        }
    }

    printf("\ncompared    : %d tiles (global %d..%d)\n", compared, first,
           first + n_tiles - 1);
    // PASS only if every one of the n_tiles tiles was actually compared.
    if (bad == 0 && compared == n_tiles) {
        printf("PASS: %d/%d tiles bit-exact against the golden model\n",
               n_tiles, n_tiles);
        return 0;
    }

    if (compared != n_tiles) {
        printf("FAIL: compared %d of %d tiles\n", compared, n_tiles);
        return 1;
    }
    printf("FAIL: %d/%d tiles differ (first at %d)\n", bad, n_tiles, first_bad);
    printf("\nWhere to look, in order:\n");
    printf("  all tiles wrong, large diffs -> weights.bin layout; check\n"
           "    split_weights() against export.py::write_bin\n");
    printf("  all tiles wrong, small diffs -> rounding; requantize() must\n"
           "    be round-half-up: (acc*M0 + (1<<(shift-1))) >> shift\n");
    printf("  a few tiles wrong            -> mul_t too narrow, or a\n"
           "    clamp boundary off by one\n");
    printf("  first tile wrong only        -> weight load loop indexing\n");
    printf("\nRun the per-layer testbenches to localize before guessing.\n");
    return 1;
}