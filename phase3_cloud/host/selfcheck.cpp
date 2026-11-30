// selfcheck.cpp — CPU-only checks of the Phase 3 host data path.
//
// No XRT, no kernel call. It includes phase2_hls/src/pcam_infer.hpp (so it
// needs ap_int.h on the include path) only for the kernel's own layout
// macros (W_TOTAL, WOFF_*, POFF_*, PB/PM/PS): the split is checked against
// the offsets the kernel actually indexes with, not against itself.
//
// Checks:
//   - file sizes: weights.bin, test_tiles.bin, test_golden_scores.i32
//   - the shared split (phase2_hls/tb/weights_split.hpp — the function
//     tb_top.cpp and host.cpp both call):
//       * constants agree with pcam_infer.hpp (static_assert)
//       * synthetic weights.bin, written here independently following
//         export.py::write_bin (per layer: _w int8, _bias, _m0, _shift
//         int32; conv1..conv5, gap, fc; absent arrays skipped), with every
//         value encoding (layer, array, index). After the split, every
//         element must sit exactly where the kernel reads it: weights at
//         w_blob[WOFF_<L> + i], bias/m0/shift at p_blob[PB/PM/PS(POFF_<L>)
//         + c]. A wrong split is the most likely hardware failure that
//         looks like a kernel bug or a bad HBM mapping.
//       * real weights.bin: sizes, and every requant shift in [1, 62]
//   - last tile read at its 64-bit offset
//   - compare(): catches a flipped LSB (and reports index, got, golden),
//     refuses a short and a zero-tile comparison
//   - run_pass() (host.cpp's block loop) with fake kernels over a 10-tile
//     slice starting at global tile 100, blocks of 4 (last block partial):
//     right block reads; golden logits pass; a kernel that writes nothing
//     fails "not written"; one unwritten tile fails at the right index; one
//     wrong score fails with the right index, got and golden
//   - cu_slice() covers every tile exactly once for several K / n
//   - optional --dump-blobs DIR writes w_blob.bin / p_blob.bin
//
// Usage:   selfcheck --artifacts DIR [--dump-blobs DIR]
// Exit:    0 all checks pass / 1 a check failed / 2 I/O-size error.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "pcam_blobs.hpp"
#include "pcam_infer.hpp"     // kernel layout macros (and ap_int types, unused)

// The kernel header and the shared split must agree on the blob layout.
static_assert(W_TOTAL == pcam::kWTotal, "W_TOTAL mismatch with kernel");
static_assert(P_TOTAL == pcam::kPTotal, "P_TOTAL mismatch with kernel");
static_assert(WOFF_FC == pcam::kWTotal - pcam::kWFc, "WOFF_FC mismatch");
static_assert(POFF_CONV2 == pcam::kPoffConv2 && POFF_CONV3 == pcam::kPoffConv3 &&
              POFF_CONV4 == pcam::kPoffConv4 && POFF_CONV5 == pcam::kPoffConv5 &&
              POFF_GAP == pcam::kPoffGap && POFF_FC == pcam::kPoffFc,
              "POFF_* mismatch with kernel");
static_assert(TILE_BYTES == (int)pcam::kTileBytes, "TILE_BYTES");

static int g_fail = 0;

static void check(bool ok, const char *what) {
    std::printf("  [%s] %s\n", ok ? " OK " : "FAIL", what);
    if (!ok) g_fail = 1;
}

static void write_bytes(const std::string &path, const void *p, std::size_t n) {
    std::ofstream f(path, std::ios::binary);
    if (!f || !f.write(static_cast<const char *>(p), (std::streamsize)n)) {
        std::printf("ERROR: cannot write %s\n", path.c_str());
        std::exit(2);
    }
    std::printf("  wrote %s (%zu B)\n", path.c_str(), n);
}

// ---------------------------------------------------------------------
// Synthetic weights.bin, following export.py::write_bin, with the
// kernel-side location of every element (from pcam_infer.hpp macros).
// ---------------------------------------------------------------------
struct SynLayer {
    const char *name;
    int n_w;          // 0: no _w array (gap)
    int n_ch;         // OUT channels
    bool has_req;     // _m0 and _shift present (not fc)
    int woff;         // kernel WOFF_<L>
    int poff;         // kernel POFF_<L>
};

static const SynLayer kSyn[] = {
    {"conv1", W_CONV1, CONV1_OUT, true,  WOFF_CONV1, POFF_CONV1},
    {"conv2", W_CONV2, CONV2_OUT, true,  WOFF_CONV2, POFF_CONV2},
    {"conv3", W_CONV3, CONV3_OUT, true,  WOFF_CONV3, POFF_CONV3},
    {"conv4", W_CONV4, CONV4_OUT, true,  WOFF_CONV4, POFF_CONV4},
    {"conv5", W_CONV5, CONV5_OUT, true,  WOFF_CONV5, POFF_CONV5},
    {"gap",   0,       GAP_CH,    true,  -1,         POFF_GAP},
    {"fc",    W_FC,    FC_OUT,    false, WOFF_FC,    POFF_FC},
};

// int8 weight i of layer l: a value that differs between neighbours and
// between layers (so a shifted or swapped array cannot match).
static std::int8_t syn_w(int l, int i) {
    return (std::int8_t)(signed char)(unsigned char)((i * 7 + l * 31 + 1) & 0xFF);
}
// int32 element c of array kind (0 bias, 1 m0, 2 shift) of layer l.
static std::int32_t syn_p(int l, int kind, int c) {
    return (std::int32_t)(0x40000000u | ((unsigned)l << 20) |
                          ((unsigned)kind << 16) | (unsigned)c);
}

static std::vector<unsigned char> make_syn_bin() {
    std::vector<unsigned char> b;
    auto put32 = [&](std::int32_t v) {
        unsigned char x[4];
        std::memcpy(x, &v, 4);                      // little-endian host
        b.insert(b.end(), x, x + 4);
    };
    for (int l = 0; l < 7; l++) {
        const SynLayer &L = kSyn[l];
        for (int i = 0; i < L.n_w; i++) b.push_back((unsigned char)syn_w(l, i));
        for (int c = 0; c < L.n_ch; c++) put32(syn_p(l, 0, c));        // _bias
        if (L.has_req) {
            for (int c = 0; c < L.n_ch; c++) put32(syn_p(l, 1, c));    // _m0
            for (int c = 0; c < L.n_ch; c++) put32(syn_p(l, 2, c));    // _shift
        }
    }
    return b;
}

static int selfcheck_main(int argc, char **argv) {
    std::string art = "../../artifacts";
    std::string dump_dir;

    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&](const char *opt) -> std::string {
            if (i + 1 >= argc) {
                std::printf("ERROR: %s needs a value\n", opt);
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--artifacts")       art = next("--artifacts");
        else if (a == "--dump-blobs") dump_dir = next("--dump-blobs");
        else {
            std::printf("usage: %s --artifacts DIR [--dump-blobs DIR]\n", argv[0]);
            return 2;
        }
    }

    const std::string w_path = art + "/weights/weights.bin";
    const std::string t_path = art + "/vectors/test_tiles.bin";
    const std::string g_path = art + "/vectors/test_golden_scores.i32";

    std::printf("=== pcam host selfcheck (CPU only) ===\n");
    std::printf("artifacts   : %s\n\n", art.c_str());

    // ---- sizes ---------------------------------------------------------
    std::printf("file sizes:\n");
    pcam::require_size(w_path, pcam::kWeightsBinBytes);
    std::printf("  weights.bin            %10zu B OK\n", pcam::kWeightsBinBytes);
    pcam::require_size(t_path, pcam::kTestTilesBytes);
    std::printf("  test_tiles.bin         %10llu B OK\n", pcam::kTestTilesBytes);
    pcam::require_size(g_path, pcam::kGoldenBytes);
    std::printf("  test_golden_scores.i32 %10zu B OK\n", pcam::kGoldenBytes);

    // ---- shared split: synthetic file vs the kernel's offsets ----------
    std::printf("\nsplit_weights() vs kernel offsets (synthetic weights.bin):\n");
    {
        const std::vector<unsigned char> syn = make_syn_bin();
        check(syn.size() == pcam::kWeightsBinBytes,
              "synthetic file (export.py::write_bin order) = 139,512 B");
        std::vector<std::int8_t>  w;
        std::vector<std::int32_t> p;
        pcam::split_weights(syn, w, p, false);
        check((int)w.size() == W_TOTAL && (int)p.size() == P_TOTAL,
              "split sizes = W_TOTAL / P_TOTAL");
        for (int l = 0; l < 7; l++) {
            const SynLayer &L = kSyn[l];
            bool ok_w = true, ok_b = true, ok_m = true, ok_s = true;
            for (int i = 0; i < L.n_w; i++)
                if (w[(std::size_t)(L.woff + i)] != syn_w(l, i)) ok_w = false;
            for (int c = 0; c < L.n_ch; c++) {
                if (p[(std::size_t)(PB(L.poff, L.n_ch) + c)] != syn_p(l, 0, c)) ok_b = false;
                if (L.has_req) {
                    if (p[(std::size_t)(PM(L.poff, L.n_ch) + c)] != syn_p(l, 1, c)) ok_m = false;
                    if (p[(std::size_t)(PS(L.poff, L.n_ch) + c)] != syn_p(l, 2, c)) ok_s = false;
                }
            }
            char what[128];
            std::snprintf(what, sizeof what,
                          "%-5s %sbias at PB%s every element where the kernel reads it",
                          L.name, L.n_w ? "weights at WOFF, " : "",
                          L.has_req ? ", m0 at PM, shift at PS:" : ":");
            check(ok_w && ok_b && ok_m && ok_s, what);
        }
    }

    // ---- shared split: the real file -----------------------------------
    std::printf("\nsplit_weights() on the real weights.bin:\n");
    std::vector<std::int8_t>  w_blob;
    std::vector<std::int32_t> p_blob;
    pcam::split_weights(pcam::read_file(w_path), w_blob, p_blob);
    check(w_blob.size() == (std::size_t)pcam::kWTotal, "w_blob = 134,320 int8");
    check(p_blob.size() == (std::size_t)pcam::kPTotal, "p_blob = 1,298 int32");
    check(w_blob.size() + 4 * p_blob.size() == pcam::kWeightsBinBytes,
          "w_blob + 4*p_blob = 139,512 B = weights.bin");
    // Shifts must be usable as a right-shift amount (round-half-up needs
    // shift >= 1). A garbage value here means the split is misaligned.
    {
        bool shifts_ok = true;
        const SynLayer *req[] = {&kSyn[0], &kSyn[1], &kSyn[2], &kSyn[3], &kSyn[4], &kSyn[5]};
        for (const SynLayer *L : req)
            for (int c = 0; c < L->n_ch; c++) {
                const std::int32_t s = p_blob[(std::size_t)(PS(L->poff, L->n_ch) + c)];
                if (s < 1 || s > 62) shifts_ok = false;
            }
        check(shifts_ok, "every requant shift (at PS) in [1, 62] (alignment sanity)");
    }

    // ---- tiles / golden -----------------------------------------------
    std::printf("\ntiles / golden:\n");
    pcam::TileFile tf(t_path);
    const std::vector<std::int32_t> gold = pcam::read_golden(g_path, tf.n_tiles());
    check(tf.n_tiles() == pcam::kTestTiles, "test_tiles.bin = 32,768 tiles");
    check((long long)gold.size() == tf.n_tiles(), "one golden score per tile");
    {
        std::vector<unsigned char> last(pcam::kTileBytes), raw(pcam::kTileBytes);
        tf.read(tf.n_tiles() - 1, 1, last.data());
        std::ifstream f(t_path, std::ios::binary);
        f.seekg((std::streamoff)(tf.n_tiles() - 1) * (std::streamoff)pcam::kTileBytes);
        f.read(reinterpret_cast<char *>(raw.data()), (std::streamsize)pcam::kTileBytes);
        check((bool)f && raw == last, "last tile slice = bytes [32767*27648, 32768*27648)");
    }

    // ---- compare() must catch one flipped LSB -------------------------
    std::printf("\ncompare() self-test:\n");
    {
        const long long n = 64;
        std::vector<std::int32_t> got(gold.begin(), gold.begin() + n);
        const pcam::CompareResult same = pcam::compare(got.data(), n, gold, 0, n, false);
        check(same.ok && same.bad == 0 && same.compared == n,
              "identical scores -> pass");

        got[37] ^= 1;   // flip the LSB of tile 37
        std::printf("  (expect one diff line for tile 37)\n");
        const pcam::CompareResult flip = pcam::compare(got.data(), n, gold, 0, n, true);
        check(!flip.ok && flip.bad == 1 && flip.first_bad == 37 &&
              flip.first_got == (gold[37] ^ 1) && flip.first_gold == gold[37],
              "flipped LSB at tile 37 -> fail, first bad 37, got/golden reported");
        got[37] ^= 1;

        std::printf("  (expect a 'compared 63 of 64' line)\n");
        const pcam::CompareResult shrt = pcam::compare(got.data(), n - 1, gold, 0, n, true);
        check(!shrt.ok, "fewer tiles compared than expected -> fail");

        const pcam::CompareResult none = pcam::compare(got.data(), 0, gold, 0, 0, false);
        check(!none.ok, "zero tiles compared -> fail (no vacuous PASS)");

        // score_of(): out[2i+1] - out[2i], same as tb_top.cpp.
        const std::int32_t out[4] = {10, 3, -5, 7};
        check(pcam::score_of(out, 0) == -7 && pcam::score_of(out, 1) == 12,
              "score_of = out[2i+1] - out[2i]");
    }

    // ---- run_pass(): host.cpp's block loop with fake kernels -----------
    std::printf("\nrun_pass() self-test (tiles 100..109, blocks of 4):\n");
    {
        const long long first = 100, n = 10, b = 4;
        std::vector<unsigned char> tbuf((std::size_t)b * pcam::kTileBytes);
        std::vector<std::int32_t> lbuf((std::size_t)b * pcam::kFcOut);

        std::vector<long long> reads;
        long long base = 0;
        auto rd = [&](long long t0, long long cnt, unsigned char *) {
            reads.push_back(t0);
            reads.push_back(cnt);
            base = t0;
        };
        // Fake kernel: writes logits whose difference is golden, except
        // tiles listed in skip (left alone) or bump (score + 1).
        auto fake = [&](long long skip, long long bump) {
            return [&, skip, bump](const unsigned char *, int m, std::int32_t *lg) {
                for (int i = 0; i < m; i++) {
                    const long long t = base + i;
                    if (t == skip) continue;
                    lg[2 * i]     = 5;
                    lg[2 * i + 1] = (std::int32_t)((std::uint32_t)gold[(std::size_t)t] + 5u +
                                                   (t == bump ? 1u : 0u));
                }
            };
        };

        const pcam::CompareResult rg =
            pcam::run_pass(first, n, b, gold, tbuf.data(), lbuf.data(), rd, fake(-1, -1), false);
        check(rg.ok && rg.not_written == 0 && rg.compared == n,
              "fake kernel writing golden logits -> pass");
        const std::vector<long long> want = {100, 4, 104, 4, 108, 2};
        check(reads == want, "block reads (100,4) (104,4) (108,2): partial last block");

        auto nothing = [&](const unsigned char *, int, std::int32_t *) {};
        std::printf("  (expect a 'not written' line, first at tile 100)\n");
        const pcam::CompareResult rs =
            pcam::run_pass(first, n, b, gold, tbuf.data(), lbuf.data(), rd, nothing, true);
        check(!rs.ok && rs.not_written == n && rs.first_not_written == 100 && rs.bad == 0,
              "kernel writes nothing -> fail, 10/10 not written, first tile 100");

        std::printf("  (expect a 'not written' line for tile 106)\n");
        const pcam::CompareResult rm =
            pcam::run_pass(first, n, b, gold, tbuf.data(), lbuf.data(), rd, fake(106, -1), true);
        check(!rm.ok && rm.not_written == 1 && rm.first_not_written == 106 && rm.bad == 0,
              "one unwritten tile -> fail, first not written = 106");

        std::printf("  (expect one diff line for tile 109)\n");
        const pcam::CompareResult rb =
            pcam::run_pass(first, n, b, gold, tbuf.data(), lbuf.data(), rd, fake(-1, 109), true);
        check(!rb.ok && rb.bad == 1 && rb.first_bad == 109 &&
              rb.first_got == (std::int32_t)((std::uint32_t)gold[109] + 1u) &&
              rb.first_gold == gold[109],
              "one score off by 1 in the partial block -> fail at 109, got/golden");
    }

    // ---- cu_slice(): multi-CU split ---------------------------------------
    std::printf("\ncu_slice() self-test:\n");
    {
        struct Case { long long block, n; int K; };
        const Case cases[] = {{8192, 8192, 3}, {8192, 5, 3}, {8192, 1, 2},
                              {8192, 8192, 1}, {8192, 8191, 3}};
        for (const Case &c : cases) {
            const long long cap = pcam::cu_cap(c.block, c.K);
            std::vector<int> hits((std::size_t)c.n, 0);
            long long next = 0;
            bool ok = true;
            for (int k = 0; k < c.K; k++) {
                long long off, len;
                pcam::cu_slice(c.n, c.K, k, off, len);
                if (off != next || len < 0 || len > cap) ok = false;
                for (long long t = off; t < off + len && t < c.n; t++) hits[(std::size_t)t]++;
                next = off + len;
            }
            if (next != c.n) ok = false;
            for (int h : hits) if (h != 1) ok = false;
            char what[96];
            std::snprintf(what, sizeof what,
                          "K=%d n=%lld: contiguous, each tile once, len <= cap %lld",
                          c.K, c.n, cap);
            check(ok, what);
        }
    }

    if (!dump_dir.empty()) {
        std::printf("\ndump blobs:\n");
        write_bytes(dump_dir + "/w_blob.bin", w_blob.data(), w_blob.size());
        write_bytes(dump_dir + "/p_blob.bin", p_blob.data(), 4 * p_blob.size());
    }

    if (g_fail) {
        std::printf("\nSELFCHECK FAIL\n");
        return 1;
    }
    std::printf("\nSELFCHECK OK: sizes, split vs kernel offsets, slicing, compare()"
                " and run_pass() verified\n");
    return 0;
}

int main(int argc, char **argv) {
    try {
        return selfcheck_main(argc, argv);
    } catch (const pcam::IoError &) {
        return 2;                   // the helper already printed the ERROR line
    }
}
