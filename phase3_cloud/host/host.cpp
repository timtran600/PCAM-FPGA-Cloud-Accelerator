// host.cpp — the Phase 3 host program for the pcam_infer kernel.
//
// One program, two builds. Every line in this file runs identically in
//
//   host_cpu   linked with run_kernel_cpu.cpp: the kernel is
//              phase2_hls/src/pcam_infer.cpp called as a C++ function
//   host       linked with run_kernel_xrt.cpp: the kernel is the U280
//              (XRT alloc / transfer / launch / readback)
//
// The kernel is reached only through run_kernel() (run_kernel.hpp), plus
// one backend_open() before the first call and one backend_close() after
// the last. Those three function bodies are the ONLY difference between
// the builds, so a host_cpu PASS exercises every other line of the
// program that runs on the card: the weights.bin split (the same
// weights_split.hpp tb_top.cpp uses), block reads of test_tiles.bin at
// 64-bit offsets, the sentinel pre-fill, scoring, the exact compare, the
// timing and the exit codes.
//
// Steps:
//   1. weights.bin -> split_weights() -> w_blob (134,320 int8) +
//      p_blob (1,298 int32)
//   2. test_tiles.bin read in blocks of --block tiles into one host buffer
//      laid out as HBM holds it: tiles contiguous, 27,648 B each, CHW
//   3. run_kernel() per block (scores pre-filled with the sentinel)
//   4. score = logit[1] - logit[0] per tile, compared with
//      test_golden_scores.i32 by exact int32 equality; count compared and
//      first divergence (global tile index, got, golden) reported
//   5. run_kernel() timed; file reads and buffer setup timed separately
//      and printed as outside the timed region (sentinel fill and compare
//      are outside it too, but not timed on their own)
//
// Usage:
//   host[_cpu] --artifacts DIR [--xclbin F] [--tiles-file F] [--golden F]
//              [--first T] [--n-tiles N] [--block B] [--warmup W] [--reps R]
//              [--sweep] [--fresh-load-test] [--device I] [--ncu K]
//              [--timeout-s S] [--test-skip-kernel] [--test-corrupt-golden T]
//
//   --xclbin          required by the XRT build, ignored by host_cpu
//   --first/--n-tiles slice [T, T+N) of the tiles file (default: all)
//   --block           tiles per run_kernel() call (default 8192: 216 MiB
//                     of tile buffer; must fit the HBM bank, see link.cfg)
//   --warmup          untimed passes before the timed ones (default 0;
//                     still compared exactly)
//   --reps            timed passes (default 1; median reported, with a
//                     warning below 3 that the figure is not stable)
//   --sweep           per-call time for n_tiles in {1, 64, 1024, 8192}
//                     (each <= --block and the slice), every call compared
//   --fresh-load-test exactly one checked pass, no warm-up, no sweep: the
//                     run to make right after a cold load (README step 5)
//   --test-skip-kernel      negative test: run_kernel() is not called;
//                           the run must FAIL as "not written"
//   --test-corrupt-golden T negative test: flips the LSB of golden[T] in
//                           memory (files untouched); the run must FAIL
//                           with first divergence at tile T
//
// Exit codes:
//   0  every compared tile bit-exact
//   1  mismatch or tile not written (first tile index printed)
//   2  I/O or size error, bad argument, host out of memory
//   3  backend / XRT runtime error, kernel not COMPLETED within --timeout-s

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <string>
#include <vector>

#include "pcam_blobs.hpp"
#include "run_kernel.hpp"

namespace {

using clk = std::chrono::steady_clock;

double since(clk::time_point t0) {
    return std::chrono::duration<double>(clk::now() - t0).count();
}

double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return (n % 2) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

double rate(long long n, double s) { return s > 0 ? (double)n / s : 0.0; }

// Backend lifetime. After backend_open() succeeds, EVERY way out of the
// program goes through close_backend(): normal PASS, FAIL (exit 1), an
// I/O error (pcam::IoError, exit 2), out of memory (exit 2) and a backend
// / XRT error or kernel timeout (exit 3). Nothing after backend_open()
// calls std::exit: leaving the XRT device, kernel and BOs to static
// destruction can hang or crash in XRT. After a timeout the kernel may
// still be running when close_backend() releases the handles; README
// section 6 says what to do with the card after exit 3.
bool g_backend_open = false;

void close_backend() {
    if (!g_backend_open) return;
    g_backend_open = false;
    try {
        pcam::backend_close();
    } catch (const std::exception &e) {
        std::printf("ERROR: backend_close failed: %s\n", e.what());
    } catch (...) {
        std::printf("ERROR: backend_close failed\n");
    }
}

struct Args {
    std::string artifacts, xclbin, tiles_file, golden;
    long long first = 0;
    long long n_tiles = -1;          // -1: to the end of the file
    long long block = 8192;
    int warmup = 0;
    int reps = 1;
    bool sweep = false;
    bool fresh_load_test = false;
    int device = 0;
    int ncu = 1;
    int timeout_s = 600;
    bool test_skip_kernel = false;
    long long test_corrupt_golden = -1;
};

[[noreturn]] void usage(const char *prog) {
    std::printf(
        "usage: %s --artifacts DIR [--xclbin F] [--tiles-file F] [--golden F]\n"
        "          [--first T] [--n-tiles N] [--block B] [--warmup W] [--reps R]\n"
        "          [--sweep] [--fresh-load-test] [--device I] [--ncu K]\n"
        "          [--timeout-s S] [--test-skip-kernel] [--test-corrupt-golden T]\n",
        prog);
    std::exit(2);
}

// Strict integer parse: the whole string must be a decimal integer.
long long to_ll(const std::string &s, const char *opt) {
    char *end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (s.empty() || !end || *end != '\0') {
        std::printf("ERROR: %s expects an integer, got '%s'\n", opt, s.c_str());
        std::exit(2);
    }
    return v;
}

Args parse(int argc, char **argv) {
    Args a;
    for (int i = 1; i < argc; i++) {
        const std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) usage(argv[0]);
            return argv[++i];
        };
        if      (s == "--artifacts")        a.artifacts = next();
        else if (s == "--xclbin")           a.xclbin = next();
        else if (s == "--tiles-file")       a.tiles_file = next();
        else if (s == "--golden")           a.golden = next();
        else if (s == "--first")            a.first = to_ll(next(), "--first");
        else if (s == "--n-tiles")          a.n_tiles = to_ll(next(), "--n-tiles");
        else if (s == "--block")            a.block = to_ll(next(), "--block");
        else if (s == "--warmup")           a.warmup = (int)to_ll(next(), "--warmup");
        else if (s == "--reps")             a.reps = (int)to_ll(next(), "--reps");
        else if (s == "--sweep")            a.sweep = true;
        else if (s == "--fresh-load-test")  a.fresh_load_test = true;
        else if (s == "--device")           a.device = (int)to_ll(next(), "--device");
        else if (s == "--ncu")              a.ncu = (int)to_ll(next(), "--ncu");
        else if (s == "--timeout-s")        a.timeout_s = (int)to_ll(next(), "--timeout-s");
        else if (s == "--test-skip-kernel") a.test_skip_kernel = true;
        else if (s == "--test-corrupt-golden")
            a.test_corrupt_golden = to_ll(next(), "--test-corrupt-golden");
        else usage(argv[0]);
    }
    if (a.artifacts.empty()) usage(argv[0]);
    if (a.tiles_file.empty()) a.tiles_file = a.artifacts + "/vectors/test_tiles.bin";
    if (a.golden.empty())     a.golden = a.artifacts + "/vectors/test_golden_scores.i32";
    // The kernel's n_tiles argument is a 32-bit int (pcam_infer.hpp).
    if (a.block < 1 || a.block > 0x7fffffffLL || a.reps < 1 || a.warmup < 0 ||
        a.ncu < 1 || a.device < 0 || a.timeout_s < 1 || a.first < 0 ||
        a.n_tiles == 0 || a.n_tiles < -1) {
        std::printf("ERROR: --block, --reps, --ncu, --timeout-s, --n-tiles must be"
                    " >= 1; --warmup, --device, --first >= 0\n");
        std::exit(2);
    }
    if (a.fresh_load_test) {         // one checked pass, nothing else
        a.warmup = 0;
        a.reps = 1;
        a.sweep = false;
    }
    return a;
}

// Seconds accumulated over one pass.
struct PassTimes {
    double file_read = 0.0;     // OUTSIDE: TileFile::read of each block
    double call = 0.0;          // INSIDE:  wall time of the run_kernel() calls
    pcam::KernelTiming k;       // INSIDE:  sums of run_kernel()'s own parts
    double wall = 0.0;          // whole pass, incl. reads, sentinel, compare
};

class Host {
public:
    Host(const Args &a, pcam::TileFile &tf, const std::vector<std::int32_t> &gold,
         const std::vector<std::int8_t> &w, const std::vector<std::int32_t> &p,
         unsigned char *tile_buf, std::int32_t *logit_buf)
        : a_(a), tf_(tf), gold_(gold), w_(w), p_(p),
          tile_buf_(tile_buf), logit_buf_(logit_buf) {}

    // One checked pass over [first, first+n) in blocks of `block`.
    pcam::CompareResult pass(long long first, long long n, long long block,
                             PassTimes &pt, bool progress) {
        const auto tp = clk::now();
        pcam::CompareResult r = pcam::run_pass(
            first, n, block, gold_, tile_buf_, logit_buf_,
            [&](long long t0, long long cnt, unsigned char *dst) {
                const auto t = clk::now();
                tf_.read(t0, cnt, dst);
                pt.file_read += since(t);
            },
            [&](const unsigned char *tiles, int m, std::int32_t *logits) {
                if (a_.test_skip_kernel) return;          // negative test
                const auto t = clk::now();
                const pcam::KernelTiming kt =
                    pcam::run_kernel(w_.data(), p_.data(), tiles, logits, m);
                const double c = since(t);
                pt.call += c;
                pt.k.prep_s += kt.prep_s;
                pt.k.h2d_s  += kt.h2d_s;
                pt.k.exec_s += kt.exec_s;
                pt.k.d2h_s  += kt.d2h_s;
                pt.k.post_s += kt.post_s;
                if (progress) {
                    std::printf("    block of %d tiles: run_kernel %.6f s "
                                "(exec %.6f s)\n", m, c, kt.exec_s);
                    std::fflush(stdout);
                }
            });
        pt.wall = since(tp);
        return r;
    }

private:
    const Args &a_;
    pcam::TileFile &tf_;
    const std::vector<std::int32_t> &gold_;
    const std::vector<std::int8_t> &w_;
    const std::vector<std::int32_t> &p_;
    unsigned char *tile_buf_;
    std::int32_t *logit_buf_;
};

// Print the verdict of a failed pass and return exit code 1.
int report_fail(const pcam::CompareResult &r, long long first, long long n,
                const char *what) {
    std::printf("\ncompared    : %lld tiles (global %lld..%lld)\n",
                r.compared, first, first + n - 1);
    if (r.not_written > 0)
        std::printf("FAIL (%s): %lld/%lld tiles not written by the kernel "
                    "(output still the sentinel), first at tile %lld\n",
                    what, r.not_written, n, r.first_not_written);
    if (r.bad > 0)
        std::printf("FAIL (%s): %lld/%lld tiles differ; first divergence at "
                    "tile %lld: got %d golden %d\n",
                    what, r.bad, n, r.first_bad, (int)r.first_got, (int)r.first_gold);
    if (r.not_written == 0 && r.bad == 0)
        std::printf("FAIL (%s): compared %lld of %lld tiles\n", what, r.compared, n);
    return 1;
}

void print_rate(const char *what, long long tiles, double sec) {
    std::printf("  %-26s %lld tiles in %.6f s = %.3f tiles/s\n",
                what, tiles, sec, rate(tiles, sec));
}

int run_main(int argc, char **argv) {
    const Args a = parse(argc, argv);

    std::printf("=== pcam_infer host ===\n");
    std::printf("artifacts   : %s\n", a.artifacts.c_str());
    std::printf("tiles file  : %s\n", a.tiles_file.c_str());
    std::printf("golden      : %s\n", a.golden.c_str());

    // ---- setup (all OUTSIDE the timed region; each timed on its own) ----
    const auto t_w = clk::now();
    const std::string w_path = a.artifacts + "/weights/weights.bin";
    pcam::require_size(w_path, pcam::kWeightsBinBytes);
    std::vector<std::int8_t>  w_blob;
    std::vector<std::int32_t> p_blob;
    pcam::split_weights(pcam::read_file(w_path), w_blob, p_blob);
    const double s_weights = since(t_w);

    const auto t_g = clk::now();
    pcam::TileFile tf(a.tiles_file);
    std::vector<std::int32_t> gold = pcam::read_golden(a.golden, tf.n_tiles());
    const double s_golden = since(t_g);

    const long long first = a.first;
    // Checked without forming first + n, which could overflow for a huge
    // --first / --n-tiles: first < file and n <= file - first.
    if (first >= tf.n_tiles()) {
        std::printf("ERROR: --first %lld, only %lld tiles in %s\n",
                    first, tf.n_tiles(), a.tiles_file.c_str());
        return 2;
    }
    const long long n = (a.n_tiles < 0) ? tf.n_tiles() - first : a.n_tiles;
    if (n < 1 || n > tf.n_tiles() - first) {
        std::printf("ERROR: --n-tiles %lld from tile %lld exceeds the %lld tiles in %s\n",
                    n, first, tf.n_tiles(), a.tiles_file.c_str());
        return 2;
    }
    const long long block = std::min(a.block, n);   // also the buffer capacity
    std::printf("slice       : %lld tiles (global %lld..%lld) of %lld in file\n",
                n, first, first + n - 1, tf.n_tiles());
    std::printf("block       : %lld tiles/call (%lld calls/pass, last %lld tiles)\n",
                block, (n + block - 1) / block,
                n % block ? n % block : block);
    std::printf("passes      : %d warm-up (untimed), %d timed%s%s\n",
                a.warmup, a.reps, a.sweep ? ", sweep" : "",
                a.fresh_load_test ? "  [--fresh-load-test: one checked pass]" : "");

    if (a.test_corrupt_golden >= 0) {
        if (a.test_corrupt_golden < first || a.test_corrupt_golden >= first + n) {
            std::printf("ERROR: --test-corrupt-golden %lld outside the slice\n",
                        a.test_corrupt_golden);
            return 2;
        }
        gold[(std::size_t)a.test_corrupt_golden] ^= 1;
        std::printf("TEST        : golden[%lld] LSB flipped in memory (files "
                    "untouched); this run must FAIL at tile %lld\n",
                    a.test_corrupt_golden, a.test_corrupt_golden);
    }
    if (a.test_skip_kernel)
        std::printf("TEST        : run_kernel() is NOT called; this run must "
                    "FAIL as not written\n");
    if (a.fresh_load_test)
        std::printf("NOTE        : the host cannot detect whether the card was "
                    "actually\n              reprogrammed; see README step 5 for "
                    "the cold-start procedure.\n");

    const auto t_a = clk::now();
    std::vector<unsigned char> tile_buf((std::size_t)block * pcam::kTileBytes);
    std::vector<std::int32_t>  logit_buf((std::size_t)block * pcam::kFcOut);
    const double s_alloc = since(t_a);

    pcam::BackendOpts bo;
    bo.xclbin = a.xclbin;
    bo.device = a.device;
    bo.ncu = a.ncu;
    bo.max_tiles = block;
    bo.timeout_s = a.timeout_s;
    const auto t_o = clk::now();
    const pcam::BackendInfo bi = pcam::backend_open(bo);
    g_backend_open = true;
    const double s_open = since(t_o);
    std::printf("backend     : %s\n", bi.name.c_str());

    std::printf("\nsetup (outside the timed region):\n");
    std::printf("  weights.bin read + split   %.6f s\n", s_weights);
    std::printf("  tiles file open + golden   %.6f s\n", s_golden);
    std::printf("  host buffer allocation     %.6f s (%zu B tiles, %zu B scores)\n",
                s_alloc, tile_buf.size(), logit_buf.size() * 4);
    std::printf("  backend_open               %.6f s\n", s_open);

    Host h(a, tf, gold, w_blob, p_blob, tile_buf.data(), logit_buf.data());

    // ---- warm-up (untimed, still checked) ------------------------------
    for (int i = 0; i < a.warmup; i++) {
        std::printf("\nwarm-up pass %d:\n", i + 1);
        PassTimes pt;
        const pcam::CompareResult r = h.pass(first, n, block, pt, true);
        if (!r.ok) { close_backend(); return report_fail(r, first, n, "warm-up"); }
        std::printf("  PASS: %lld/%lld tiles bit-exact\n", n, n);
    }

    // ---- timed passes ---------------------------------------------------
    std::vector<PassTimes> times;
    pcam::CompareResult last;
    for (int i = 0; i < a.reps; i++) {
        std::printf("\ntimed pass %d:\n", i + 1);
        PassTimes pt;
        last = h.pass(first, n, block, pt, true);
        if (!last.ok) { close_backend(); return report_fail(last, first, n, "timed pass"); }
        std::printf("  PASS: %lld/%lld tiles bit-exact; run_kernel %.6f s, "
                    "exec %.6f s, file read %.6f s, pass wall %.6f s\n",
                    n, n, pt.call, pt.k.exec_s, pt.file_read, pt.wall);
        times.push_back(pt);
    }

    // ---- timing report --------------------------------------------------
    std::vector<double> v_call, v_exec, v_prep, v_h2d, v_d2h, v_post, v_read, v_wall;
    for (const PassTimes &pt : times) {
        v_call.push_back(pt.call);   v_exec.push_back(pt.k.exec_s);
        v_prep.push_back(pt.k.prep_s); v_h2d.push_back(pt.k.h2d_s);
        v_d2h.push_back(pt.k.d2h_s); v_post.push_back(pt.k.post_s);
        v_read.push_back(pt.file_read); v_wall.push_back(pt.wall);
    }
    std::printf("\ntimed region definition:\n");
    std::printf("  INSIDE  'kernel exec'      : exec part of each run_kernel() call.\n"
                "                               GPU pairing: device-resident timing (data\n"
                "                               already on the device). Excludes H2D/D2H;\n"
                "                               includes per-call launch/completion latency\n"
                "                               (XRT) and the kernel's per-call reload of\n"
                "                               all weights from device memory.\n");
    std::printf("  INSIDE  'run_kernel total' : each whole run_kernel() call =\n"
                "                               prep + h2d + exec + d2h + post.\n"
                "                               GPU pairing: the GPU figure that includes\n"
                "                               host<->device copies. Pessimistic for the\n"
                "                               FPGA: includes an extra host memcpy into the\n"
                "                               mapped BOs (prep), and transfers and compute\n"
                "                               are not overlapped (one block at a time).\n");
    std::printf("  backend parts              : %s\n", bi.timing_note.c_str());
    std::printf("  OUTSIDE both, timed apart  : reading test_tiles.bin blocks ('file read'),\n"
                "                               weights.bin read + split, tiles file open +\n"
                "                               golden read, host buffer allocation,\n"
                "                               backend_open (each under 'setup')\n");
    std::printf("  OUTSIDE both, not timed    : sentinel fill, score = logit[1]-logit[0]\n"
                "                               and exact compare (counted only in 'pass\n"
                "                               wall'), backend_close\n");
    std::printf("\ntiming (median of %d timed pass%s, %lld tiles, block %lld):\n",
                a.reps, a.reps == 1 ? "" : "es", n, block);
    if (a.reps < 3)
        std::printf("  WARNING: %d timed pass%s: the 'median' below is %s, not a\n"
                    "           stable figure. Use --reps 3 or more for quoted numbers.\n",
                    a.reps, a.reps == 1 ? "" : "es",
                    a.reps == 1 ? "a single sample" : "the mean of two samples");
    std::printf("  run_kernel parts           prep %.6f s, h2d %.6f s, exec %.6f s,"
                " d2h %.6f s, post %.6f s\n",
                median(v_prep), median(v_h2d), median(v_exec), median(v_d2h),
                median(v_post));
    std::printf("  outside: file read         %.6f s\n", median(v_read));
    print_rate("kernel exec", n, median(v_exec));
    print_rate("run_kernel total", n, median(v_call));
    print_rate("pass wall (incl. outside)", n, median(v_wall));

    // ---- sweep: per-call cost vs n_tiles --------------------------------
    // Every call gets a fresh sentinel and is compared. The kernel reloads
    // all weights on every call, so the fixed per-call cost is the
    // intercept.
    if (a.sweep) {
        std::printf("\nsweep (median of %d calls each after 1 untimed call; "
                    "run_kernel total / exec):\n", a.reps);
        const long long sizes[] = {1, 64, 1024, 8192};
        for (long long m : sizes) {
            if (m > n || m > block) {
                std::printf("  n_tiles %5lld skipped (exceeds the slice or --block)\n", m);
                continue;
            }
            std::vector<double> tc, te;
            for (int r = 0; r < a.reps + 1; r++) {
                PassTimes pt;
                const pcam::CompareResult rr = h.pass(first, m, m, pt, false);
                if (!rr.ok) { close_backend(); return report_fail(rr, first, m, "sweep"); }
                if (r > 0) { tc.push_back(pt.call); te.push_back(pt.k.exec_s); }
            }
            const double mc = median(tc), me = median(te);
            std::printf("  n_tiles %5lld: run_kernel %.6f s/call (%.3f tiles/s), "
                        "exec %.6f s/call (%.3f tiles/s); all calls bit-exact\n",
                        m, mc, rate(m, mc), me, rate(m, me));
        }
    }

    close_backend();

    std::printf("\ncompared    : %lld tiles (global %lld..%lld)\n",
                last.compared, first, first + n - 1);
    std::printf("PASS: %lld/%lld tiles bit-exact against the golden model\n", n, n);
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    // Every handler releases the backend before returning (close_backend
    // is a no-op if it was never opened or is already closed).
    try {
        return run_main(argc, argv);
    } catch (const pcam::IoError &) {
        close_backend();            // the helper already printed the ERROR line
        return 2;
    } catch (const std::bad_alloc &) {
        std::printf("ERROR: host out of memory (a block needs --block x 27,648 B\n"
                    "       of tile buffer); use a smaller --block\n");
        close_backend();
        return 2;
    } catch (const std::exception &e) {
        std::printf("ERROR (backend/XRT runtime): %s\n", e.what());
        close_backend();
        return 3;
    } catch (...) {
        std::printf("ERROR (backend/XRT runtime): unknown exception\n");
        close_backend();
        return 3;
    }
}
