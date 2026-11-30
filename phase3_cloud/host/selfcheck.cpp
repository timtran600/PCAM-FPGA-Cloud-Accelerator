// selfcheck.cpp — CPU-only checks of the Phase 3 host data path.
//
// Two build modes from this one file:
//
//   selfcheck  (default)      no XRT, no ap_int.h, no kernel.
//     - weights.bin -> w_blob / p_blob sizes and layer constants
//     - test_tiles.bin / test_golden_scores.i32 sizes, last-tile read
//     - compare() catches a deliberately flipped LSB, and refuses a
//       short comparison
//     - run_batches() fails tiles whose output still holds the sentinel
//       ("not written"), using fake kernels
//     - cu_slice() covers every tile exactly once for several K / n
//     - optional --dump-blobs DIR writes w_blob.bin / p_blob.bin
//
//   emul  (-DPCAM_EMUL, links phase2_hls/src/pcam_infer.cpp)
//     Runs N tiles through the same run_batches() (sentinel pre-fill,
//     "not written" check, scoring, compare) / split_weights() /
//     TileFile / score_of() / compare() code the hardware host uses, with
//     the C++ kernel source standing in for the FPGA. Prints
//       PASS: N/N tiles bit-exact against the golden model
//     only if all N compared equal. --skip-kernel is a negative test: the
//     kernel is not called, the output keeps the sentinel, and the run
//     must FAIL with "not written".
//
// Usage:
//   selfcheck --artifacts DIR [--dump-blobs DIR]
//   emul      --artifacts DIR [--tiles N] [--batch B] [--skip-kernel]
//
// Exit: 0 all checks pass / 1 mismatch or failed check / 2 I/O-size error.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "pcam_blobs.hpp"

#ifdef PCAM_EMUL
#include "pcam_infer.hpp"     // ap_int types + kernel top + POFF_* macros

// The kernel header and this host must agree on the blob layout.
static_assert(W_TOTAL == pcam::kWTotal, "W_TOTAL mismatch with kernel");
static_assert(P_TOTAL == pcam::kPTotal, "P_TOTAL mismatch with kernel");
static_assert(WOFF_FC == pcam::kWTotal - pcam::kWFc, "WOFF_FC mismatch");
static_assert(POFF_CONV2 == pcam::kPoffConv2 && POFF_CONV3 == pcam::kPoffConv3 &&
              POFF_CONV4 == pcam::kPoffConv4 && POFF_CONV5 == pcam::kPoffConv5 &&
              POFF_GAP == pcam::kPoffGap && POFF_FC == pcam::kPoffFc,
              "POFF_* mismatch with kernel");
#endif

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

int main(int argc, char **argv) {
    std::string art = "../../artifacts";
    std::string dump_dir;
    long long n_emul = 64;
    long long batch = 8192;
    bool skip_kernel = false;   // emul: negative test, kernel never called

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
        else if (a == "--tiles")      n_emul = std::atoll(next("--tiles").c_str());
        else if (a == "--batch")      batch = std::atoll(next("--batch").c_str());
        else if (a == "--skip-kernel") skip_kernel = true;
        else {
            std::printf("usage: %s --artifacts DIR [--dump-blobs DIR]"
                        " [--tiles N] [--batch B] [--skip-kernel]\n", argv[0]);
            return 2;
        }
    }

    const std::string w_path = art + "/weights/weights.bin";
    const std::string t_path = art + "/vectors/test_tiles.bin";
    const std::string g_path = art + "/vectors/test_golden_scores.i32";

#ifdef PCAM_EMUL
    std::printf("=== pcam host emul (C++ kernel stand-in) ===\n");
#else
    std::printf("=== pcam host selfcheck (CPU only) ===\n");
#endif
    std::printf("artifacts   : %s\n\n", art.c_str());

    // ---- sizes ---------------------------------------------------------
    std::printf("file sizes:\n");
    pcam::require_size(w_path, pcam::kWeightsBinBytes);
    std::printf("  weights.bin            %10zu B OK\n", pcam::kWeightsBinBytes);
    pcam::require_size(t_path, pcam::kTestTilesBytes);
    std::printf("  test_tiles.bin         %10llu B OK\n", pcam::kTestTilesBytes);
    pcam::require_size(g_path, pcam::kGoldenBytes);
    std::printf("  test_golden_scores.i32 %10zu B OK\n\n", pcam::kGoldenBytes);

    // ---- blobs ---------------------------------------------------------
    std::vector<std::int8_t>  w_blob;
    std::vector<std::int32_t> p_blob;
    pcam::split_weights(pcam::read_file(w_path), w_blob, p_blob);
    std::printf("\nconstants:\n");
    check(w_blob.size() == (std::size_t)pcam::kWTotal, "w_blob = 134,320 int8");
    check(p_blob.size() == (std::size_t)pcam::kPTotal, "p_blob = 1,298 int32");
    check(w_blob.size() + 4 * p_blob.size() == pcam::kWeightsBinBytes,
          "w_blob + 4*p_blob = 139,512 B = weights.bin");
    check(pcam::kPoffFc + pcam::kFcOut == pcam::kPTotal, "POFF_FC + FC_OUT = P_TOTAL");
    // Shifts must be usable as a right-shift amount (round-half-up needs
    // shift >= 1). A garbage value here means the split is misaligned.
    {
        bool shifts_ok = true;
        const int offs[] = {pcam::kPoffConv1, pcam::kPoffConv2, pcam::kPoffConv3,
                            pcam::kPoffConv4, pcam::kPoffConv5, pcam::kPoffGap};
        const int nch[]  = {16, 32, 64, 64, 128, 128};
        for (int l = 0; l < 6; l++)
            for (int c = 0; c < nch[l]; c++) {
                const std::int32_t s = p_blob[(std::size_t)(offs[l] + 2 * nch[l] + c)];
                if (s < 1 || s > 62) shifts_ok = false;
            }
        check(shifts_ok, "every requant shift in [1, 62] (alignment sanity)");
    }

    // ---- tiles / golden -----------------------------------------------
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
        check(!flip.ok && flip.bad == 1 && flip.first_bad == 37,
              "flipped LSB at tile 37 -> fail, first bad tile 37");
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

    // ---- run_batches(): sentinel / "not written" detection ---------------
    // No kernel here: fake run_fns stand in for it, over 10 tiles in
    // batches of 4 (so the last batch is partial).
    std::printf("\nrun_batches() self-test:\n");
    {
        const long long n = 10, b = 4;
        std::vector<unsigned char> dummy((std::size_t)n * pcam::kTileBytes, 0);
        std::vector<std::int32_t> sc;

        // Writes logits whose difference is the golden score.
        long long base = 0;
        auto good = [&](const unsigned char *, int m, std::int32_t *lg) {
            for (int i = 0; i < m; i++) {
                lg[2 * i]     = 0;
                lg[2 * i + 1] = gold[(std::size_t)(base + i)];
            }
            base += m;
        };
        const pcam::CompareResult rg = pcam::run_batches(dummy.data(), n, b, gold, sc, good, false);
        check(rg.ok && rg.not_written == 0 && rg.compared == n,
              "fake kernel writing golden logits -> pass");

        // Never touches the output: every tile must fail as not written.
        auto skip = [&](const unsigned char *, int, std::int32_t *) {};
        std::printf("  (expect a 'not written' line)\n");
        const pcam::CompareResult rs = pcam::run_batches(dummy.data(), n, b, gold, sc, skip, true);
        check(!rs.ok && rs.not_written == n && rs.first_not_written == 0,
              "skipped kernel -> fail, 10/10 not written, first tile 0");

        // Writes every batch except tile 6 (2nd batch, 3rd tile).
        base = 0;
        auto miss6 = [&](const unsigned char *, int m, std::int32_t *lg) {
            for (int i = 0; i < m; i++) {
                if (base + i == 6) continue;
                lg[2 * i]     = 0;
                lg[2 * i + 1] = gold[(std::size_t)(base + i)];
            }
            base += m;
        };
        std::printf("  (expect a 'not written' line for tile 6)\n");
        const pcam::CompareResult rm = pcam::run_batches(dummy.data(), n, b, gold, sc, miss6, true);
        check(!rm.ok && rm.not_written == 1 && rm.first_not_written == 6,
              "one unwritten tile -> fail, first not written = 6");
    }

    // ---- cu_slice(): multi-CU split ---------------------------------------
    std::printf("\ncu_slice() self-test:\n");
    {
        struct Case { long long batch, n; int K; };
        const Case cases[] = {{8192, 8192, 3}, {8192, 5, 3}, {8192, 1, 2},
                              {8192, 8192, 1}, {8192, 8191, 3}};
        for (const Case &c : cases) {
            const long long cap = pcam::cu_cap(c.batch, c.K);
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
    std::printf("\nSELFCHECK OK: sizes, constants, slicing and compare() verified\n");

#ifdef PCAM_EMUL
    // ---- emulation run -------------------------------------------------
    if (n_emul < 1 || n_emul > tf.n_tiles()) {
        std::printf("ERROR: --tiles must be in [1, %lld]\n", tf.n_tiles());
        return 2;
    }
    if (batch < 1) {
        std::printf("ERROR: --batch must be >= 1\n");
        return 2;
    }
    std::printf("\nemul: %lld tiles, batch %lld%s\n", n_emul, batch,
                skip_kernel ? "  [--skip-kernel: kernel NOT called; must FAIL]" : "");

    std::vector<unsigned char> tiles((std::size_t)n_emul * pcam::kTileBytes);
    tf.read(0, n_emul, tiles.data());

    // The kernel takes ap_int pointers; convert once, as tb_top.cpp does.
    // (ap_int<N> is not guaranteed layout-compatible with intN_t in csim.)
    std::vector<wt_t>  w_ap(w_blob.size());
    std::vector<acc_t> p_ap(p_blob.size());
    for (std::size_t i = 0; i < w_blob.size(); i++) w_ap[i] = (wt_t)w_blob[i];
    for (std::size_t i = 0; i < p_blob.size(); i++) p_ap[i] = (acc_t)p_blob[i];

    const long long cap = batch < n_emul ? batch : n_emul;
    std::vector<px_t>    tin((std::size_t)cap * pcam::kTileBytes);
    std::vector<score_t> out((std::size_t)cap * pcam::kFcOut);

    auto run_fn = [&](const unsigned char *bt, int n, std::int32_t *logits) {
        for (std::size_t i = 0; i < (std::size_t)n * pcam::kTileBytes; i++)
            tin[i] = (px_t)bt[i];
        // Pre-fill the kernel's output with the sentinel run_batches put
        // in logits — the emul equivalent of the hardware host writing
        // the scores BO and syncing it to the device before the run.
        for (std::size_t i = 0; i < (std::size_t)n * pcam::kFcOut; i++)
            out[i] = (score_t)logits[i];
        if (!skip_kernel)
            pcam_infer(w_ap.data(), p_ap.data(), tin.data(), out.data(), n);
        for (std::size_t i = 0; i < (std::size_t)n * pcam::kFcOut; i++)
            logits[i] = (std::int32_t)out[i].to_int();
        std::printf("  batch of %d tiles done\n", n);
        std::fflush(stdout);
    };

    std::vector<std::int32_t> scores;
    const pcam::CompareResult r =
        pcam::run_batches(tiles.data(), n_emul, cap, gold, scores, run_fn);

    std::printf("\n");
    if (r.ok) {
        std::printf("PASS: %lld/%lld tiles bit-exact against the golden model\n",
                    n_emul, n_emul);
        return 0;
    }
    if (r.not_written > 0) {
        std::printf("FAIL: %lld/%lld tiles not written by the kernel (first at %lld)\n",
                    r.not_written, n_emul, r.first_not_written);
        return 1;
    }
    if (r.compared != n_emul) {
        std::printf("FAIL: compared %lld of %lld tiles\n", r.compared, n_emul);
        return 1;
    }
    std::printf("FAIL: %lld/%lld tiles differ (first at %lld)\n",
                r.bad, n_emul, r.first_bad);
    return 1;
#else
    (void)n_emul;
    (void)batch;
    (void)skip_kernel;
    return 0;
#endif
}
