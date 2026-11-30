// pcam_host.cpp — XRT host for the pcam_infer kernel on the Alveo U280.
//
// Same data path as the emul build (selfcheck.cpp -DPCAM_EMUL), with the
// FPGA in place of the C++ kernel. Shared with emul via pcam_blobs.hpp:
// split_weights(), TileFile slicing, run_batches() (sentinel pre-fill,
// "not written" detection, score_of(), compare()) and cu_slice(). Every
// kernel call whose output is checked — full passes, kernel-only passes,
// fresh-load invocations, every sweep call — goes through run_batches(),
// so its scores BO is overwritten with a sentinel and synced to the
// device first, and a tile the kernel did not write fails. There is no
// tolerance.
//
// Usage:
//   pcam_host --xclbin F --artifacts DIR [--tiles F] [--golden F]
//             [--batch N] [--reps R] [--device I] [--ncu K]
//             [--timeout-s S] [--fresh-load-test] [--sweep]
//
//   --tiles / --golden default to DIR/vectors/test_tiles.bin and
//   DIR/vectors/test_golden_scores.i32. --batch defaults to 8192 tiles
//   (8192 x 27,648 B = 216 MiB of tile buffer), --reps to 5, --timeout-s
//   (per kernel wait) to 600.
//
// Exit codes:
//   0  every compared tile bit-exact
//   1  mismatch or tile not written (first tile index printed)
//   2  I/O or size error (missing file, wrong size, bad argument,
//      host out of memory)
//   3  XRT runtime error (exception from the XRT API, kernel not
//      COMPLETED within --timeout-s)
//
// Timing: std::chrono::steady_clock. One untimed warm-up pass, then R
// timed reps, median reported. Raw seconds and tile counts are printed
// next to every tiles/s figure so the number can be re-derived. Any
// throughput quoted in the report must be paired with the post-link
// achieved kernel clock (xclbinutil --info), not the 300 MHz target.
//
// XRT usage is confined to this file; pcam_blobs.hpp has none.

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

#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"

#include "pcam_blobs.hpp"

namespace {

using clk = std::chrono::steady_clock;

double seconds_since(clk::time_point t0) {
    return std::chrono::duration<double>(clk::now() - t0).count();
}

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return (n % 2) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

struct Args {
    std::string xclbin, artifacts, tiles, golden;
    long long batch = 8192;
    int reps = 5;
    int device = 0;
    int ncu = 1;
    int timeout_s = 600;
    bool fresh_load_test = false;
    bool sweep = false;
};

[[noreturn]] void usage(const char *prog) {
    std::printf("usage: %s --xclbin F --artifacts DIR [--tiles F] [--golden F]\n"
                "          [--batch N] [--reps R] [--device I] [--ncu K]\n"
                "          [--timeout-s S] [--fresh-load-test] [--sweep]\n", prog);
    std::exit(2);
}

Args parse(int argc, char **argv) {
    Args a;
    for (int i = 1; i < argc; i++) {
        const std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) usage(argv[0]);
            return argv[++i];
        };
        if (s == "--xclbin")               a.xclbin = next();
        else if (s == "--artifacts")       a.artifacts = next();
        else if (s == "--tiles")           a.tiles = next();
        else if (s == "--golden")          a.golden = next();
        else if (s == "--batch")           a.batch = std::atoll(next().c_str());
        else if (s == "--reps")            a.reps = std::atoi(next().c_str());
        else if (s == "--device")          a.device = std::atoi(next().c_str());
        else if (s == "--ncu")             a.ncu = std::atoi(next().c_str());
        else if (s == "--timeout-s")       a.timeout_s = std::atoi(next().c_str());
        else if (s == "--fresh-load-test") a.fresh_load_test = true;
        else if (s == "--sweep")           a.sweep = true;
        else usage(argv[0]);
    }
    if (a.xclbin.empty() || a.artifacts.empty()) usage(argv[0]);
    if (a.tiles.empty())  a.tiles  = a.artifacts + "/vectors/test_tiles.bin";
    if (a.golden.empty()) a.golden = a.artifacts + "/vectors/test_golden_scores.i32";
    // The kernel's n_tiles argument is a 32-bit int (pcam_infer.hpp).
    if (a.batch < 1 || a.batch > 0x7fffffffLL || a.reps < 1 || a.ncu < 1 ||
        a.device < 0 || a.timeout_s < 1) {
        std::printf("ERROR: --batch, --reps, --ncu, --timeout-s must be >= 1;"
                    " --device >= 0\n");
        std::exit(2);
    }
    return a;
}

// ---------------------------------------------------------------------
// One loaded xclbin: device, K compute units, and per-CU buffers.
// Destroying a Session releases every BO and kernel handle, which is what
// --fresh-load-test relies on before it reloads.
// ---------------------------------------------------------------------
struct Cu {
    xrt::kernel krn;
    xrt::bo w, p, tiles, scores;
    unsigned char *tiles_map = nullptr;
    std::int32_t *scores_map = nullptr;
    long long cap = 0;           // tiles this CU's buffers hold
};

class Session {
public:
    Session(const Args &a, const std::vector<std::int8_t> &w_blob,
            const std::vector<std::int32_t> &p_blob)
        : dev_(a.device), timeout_(std::chrono::milliseconds(1000LL * a.timeout_s)) {
        const auto t0 = clk::now();
        uuid_ = dev_.load_xclbin(a.xclbin);
        std::printf("xclbin      : %s loaded on device %d in %.3f s\n",
                    a.xclbin.c_str(), a.device, seconds_since(t0));

        // Each CU gets a contiguous slice of every batch (cu_slice); size
        // the buffers for the largest slice.
        const long long cap = pcam::cu_cap(a.batch, a.ncu);
        for (int k = 1; k <= a.ncu; k++) {
            Cu cu;
            const std::string name = (a.ncu == 1)
                ? std::string("pcam_infer")
                : "pcam_infer:{pcam_infer_" + std::to_string(k) + "}";
            cu.krn = xrt::kernel(dev_, uuid_, name);
            cu.cap = cap;
            // Buffers bound to the memory bank of each argument, as
            // connected by link.cfg (sp=). Arg order: 0 w_blob, 1 p_blob,
            // 2 tiles, 3 scores, 4 n_tiles.
            cu.w      = xrt::bo(dev_, pcam::kWBlobBytes, cu.krn.group_id(0));
            cu.p      = xrt::bo(dev_, pcam::kPBlobBytes, cu.krn.group_id(1));
            cu.tiles  = xrt::bo(dev_, (std::size_t)cap * pcam::kTileBytes,
                                cu.krn.group_id(2));
            cu.scores = xrt::bo(dev_, (std::size_t)cap * pcam::kFcOut * 4,
                                cu.krn.group_id(3));
            // Weights and params are persistent: written once per load.
            cu.w.write(w_blob.data());
            cu.p.write(p_blob.data());
            cu.w.sync(XCL_BO_SYNC_BO_TO_DEVICE);
            cu.p.sync(XCL_BO_SYNC_BO_TO_DEVICE);
            cu.tiles_map  = cu.tiles.map<unsigned char *>();
            cu.scores_map = cu.scores.map<std::int32_t *>();
            std::printf("CU %d        : %s, %lld tiles/slice (%zu B tile BO)\n",
                        k, name.c_str(), cap, (std::size_t)cap * pcam::kTileBytes);
            cus_.push_back(std::move(cu));
        }
    }

    int ncu() const { return (int)cus_.size(); }

    // Host -> device, before a run: tiles into each CU's tile BO, and the
    // logits buffer run_batches() handed us (the sentinel pair for every
    // tile) into each CU's scores BO, so a tile the kernel does not write
    // is detectable afterwards. Both synced to the device.
    void upload(const unsigned char *bt, int n, const std::int32_t *sentinel_logits) {
        for (int k = 0; k < ncu(); k++) {
            long long off, len;
            pcam::cu_slice(n, ncu(), k, off, len);
            if (len == 0) continue;
            std::memcpy(cus_[k].tiles_map, bt + (std::size_t)off * pcam::kTileBytes,
                        (std::size_t)len * pcam::kTileBytes);
            cus_[k].tiles.sync(XCL_BO_SYNC_BO_TO_DEVICE,
                               (std::size_t)len * pcam::kTileBytes, 0);
            const std::size_t sbytes = (std::size_t)len * pcam::kFcOut * 4;
            std::memcpy(cus_[k].scores_map,
                        sentinel_logits + (std::size_t)off * pcam::kFcOut, sbytes);
            cus_[k].scores.sync(XCL_BO_SYNC_BO_TO_DEVICE, sbytes, 0);
        }
    }

    // Start every CU on its slice, wait for all (bounded by --timeout-s).
    void run(int n) {
        std::vector<xrt::run> runs;
        for (int k = 0; k < ncu(); k++) {
            long long off, len;
            pcam::cu_slice(n, ncu(), k, off, len);
            if (len == 0) continue;
            Cu &c = cus_[k];
            runs.push_back(c.krn(c.w, c.p, c.tiles, c.scores, (int)len));
        }
        for (auto &r : runs) {
            const ert_cmd_state st = r.wait(timeout_);
            if (st != ERT_CMD_STATE_COMPLETED) {
                std::printf("ERROR: kernel run not COMPLETED within %lld s "
                            "(ert_cmd_state %d: timeout or error)\n",
                            (long long)(timeout_.count() / 1000), (int)st);
                std::exit(3);
            }
        }
    }

    // Device -> host: sync scores back and stitch by tile index.
    void download(int n, std::int32_t *logits) {
        for (int k = 0; k < ncu(); k++) {
            long long off, len;
            pcam::cu_slice(n, ncu(), k, off, len);
            if (len == 0) continue;
            const std::size_t bytes = (std::size_t)len * pcam::kFcOut * 4;
            cus_[k].scores.sync(XCL_BO_SYNC_BO_FROM_DEVICE, bytes, 0);
            std::memcpy(logits + (std::size_t)off * pcam::kFcOut,
                        cus_[k].scores_map, bytes);
        }
    }

private:
    xrt::device dev_;
    xrt::uuid uuid_;
    std::chrono::milliseconds timeout_;
    std::vector<Cu> cus_;
};

// Report a result; exit 1 on mismatch or unwritten tiles.
void require_ok(const pcam::CompareResult &r, long long n, const char *what) {
    if (r.ok) {
        std::printf("  %-34s PASS: %lld/%lld tiles bit-exact\n", what, n, n);
        return;
    }
    if (r.not_written > 0)
        std::printf("FAIL (%s): %lld/%lld tiles not written by the kernel, "
                    "first at tile %lld\n", what, r.not_written, n, r.first_not_written);
    else if (r.compared != n)
        std::printf("FAIL (%s): compared %lld of %lld tiles\n", what, r.compared, n);
    else
        std::printf("FAIL (%s): %lld/%lld tiles differ, first divergent tile %lld\n",
                    what, r.bad, n, r.first_bad);
    std::exit(1);
}

// Tiles [0, n) in batches of `batch`, through run_batches(). Per batch:
// upload tiles + sentinel, run, download, then shared scoring/compare.
// If t_kernel is non-null, only the start->wait interval is accumulated
// into it (kernel-only timing); everything else is untimed by this
// function — the caller times the whole call for end-to-end.
pcam::CompareResult pass(Session &s, const unsigned char *tiles, long long n,
                         long long batch, const std::vector<std::int32_t> &gold,
                         std::vector<std::int32_t> &scores,
                         double *t_kernel = nullptr) {
    return pcam::run_batches(tiles, n, batch, gold, scores,
        [&](const unsigned char *bt, int m, std::int32_t *logits) {
            s.upload(bt, m, logits);
            const auto t0 = clk::now();
            s.run(m);
            if (t_kernel) *t_kernel += seconds_since(t0);
            s.download(m, logits);
        });
}

void print_rate(const char *what, long long tiles, double sec) {
    std::printf("  %-22s %lld tiles in %.6f s = %.1f tiles/s\n",
                what, tiles, sec, sec > 0 ? (double)tiles / sec : 0.0);
}

// --fresh-load-test body: 5 x the same 64-tile batch, then the full set.
// Each invocation's scores BO is reset to the sentinel first, so
// invocations 2-5 cannot pass on invocation 1's leftover scores.
void fresh_load_sequence(Session &s, const unsigned char *tiles, long long n_all,
                         long long batch, const std::vector<std::int32_t> &gold,
                         const char *tag) {
    std::printf("\nfresh-load test (%s):\n", tag);
    const long long n64 = std::min<long long>(64, n_all);
    std::vector<std::int32_t> scores;
    for (int i = 0; i < 5; i++) {
        const pcam::CompareResult r = pass(s, tiles, n64, batch, gold, scores);
        char what[64];
        std::snprintf(what, sizeof what, "invocation %d, tiles 0..%lld", i + 1, n64 - 1);
        require_ok(r, n64, what);
    }
    const pcam::CompareResult r = pass(s, tiles, n_all, batch, gold, scores);
    require_ok(r, n_all, "full set");
}

int run_main(int argc, char **argv) {
    const Args a = parse(argc, argv);

    std::printf("=== pcam_infer on U280 ===\n");
    std::printf("artifacts   : %s\n", a.artifacts.c_str());
    std::printf("tiles       : %s\n", a.tiles.c_str());
    std::printf("golden      : %s\n", a.golden.c_str());
    std::printf("batch       : %lld, reps %d, CUs %d, wait timeout %d s\n\n",
                a.batch, a.reps, a.ncu, a.timeout_s);

    // ---- host-side inputs (all size-checked; exit 2 on mismatch) -------
    const std::string w_path = a.artifacts + "/weights/weights.bin";
    pcam::require_size(w_path, pcam::kWeightsBinBytes);
    std::vector<std::int8_t>  w_blob;
    std::vector<std::int32_t> p_blob;
    pcam::split_weights(pcam::read_file(w_path), w_blob, p_blob);

    pcam::TileFile tf(a.tiles);
    const std::vector<std::int32_t> gold = pcam::read_golden(a.golden, tf.n_tiles());
    const long long n_all = tf.n_tiles();
    if (n_all != pcam::kTestTiles)
        std::printf("NOTE: %lld tiles in %s (test split is %d)\n",
                    n_all, a.tiles.c_str(), pcam::kTestTiles);

    // Whole tile set resident in host memory (906 MB for the test split),
    // so file I/O is outside every timed region.
    std::vector<unsigned char> tiles((std::size_t)n_all * pcam::kTileBytes);
    {
        const auto t0 = clk::now();
        tf.read(0, n_all, tiles.data());
        std::printf("tiles read  : %lld tiles (%zu B) in %.3f s\n\n",
                    n_all, tiles.size(), seconds_since(t0));
    }

    // ---- fresh-load test ------------------------------------------------
    // This host cannot tell whether load_xclbin() actually reprogrammed
    // the card: XRT skips the download when the same xclbin UUID is
    // already loaded. "First load" is only a cold start if the operator
    // made it one (README step 5: xbutil reset, or program a different
    // xclbin first, confirm the download, run this before any other
    // pcam_host run).
    if (a.fresh_load_test) {
        std::printf("NOTE: the host cannot detect whether the card was actually\n"
                    "      reprogrammed; see README step 5 for the cold-start procedure.\n");
        {
            Session s(a, w_blob, p_blob);
            fresh_load_sequence(s, tiles.data(), n_all, a.batch, gold, "first load");
        }   // every BO and kernel handle released here
        std::printf("\nreloading xclbin (same UUID: XRT may skip the download)\n");
        Session s(a, w_blob, p_blob);
        fresh_load_sequence(s, tiles.data(), n_all, a.batch, gold, "after reload");
    }

    Session s(a, w_blob, p_blob);
    std::vector<std::int32_t> scores;

    // ---- warm-up (untimed, still checked) ------------------------------
    std::printf("\nwarm-up:\n");
    require_ok(pass(s, tiles.data(), n_all, a.batch, gold, scores),
               n_all, "warm-up full set");

    // ---- timed reps -----------------------------------------------------
    // kernel-only: host-observed start->wait interval per call, summed
    //   over the batches. It includes XRT launch and completion latency;
    //   it is NOT a device cycle count. Tiles and the sentinel are
    //   uploaded outside the timed interval.
    // end-to-end: the whole pass — memcpy + sync to device (tiles and
    //   sentinel), run, sync back, score and compare — for every batch.
    std::vector<double> t_e2e, t_krn;
    for (int r = 0; r < a.reps; r++) {
        double tk = 0.0;
        require_ok(pass(s, tiles.data(), n_all, a.batch, gold, scores, &tk),
                   n_all, "kernel-only rep");
        t_krn.push_back(tk);

        const auto t0 = clk::now();
        const pcam::CompareResult re = pass(s, tiles.data(), n_all, a.batch, gold, scores);
        const double te = seconds_since(t0);
        require_ok(re, n_all, "end-to-end rep");
        t_e2e.push_back(te);
        std::printf("  rep %d: kernel-only %.6f s, end-to-end %.6f s\n", r + 1, tk, te);
    }

    std::printf("\ntiming (median of %d reps, %lld tiles, batch %lld, %d CU):\n",
                a.reps, n_all, a.batch, a.ncu);
    print_rate("kernel-only", n_all, median(t_krn));
    print_rate("end-to-end", n_all, median(t_e2e));

    // ---- sweep: per-call overhead (weight reload is inside every call) -
    // Every call (including the untimed first one) gets a fresh sentinel
    // and is compared.
    if (a.sweep) {
        std::printf("\nsweep (kernel-only start->wait, median of %d calls each):\n", a.reps);
        const long long sizes[] = {1, 64, 1024, 8192};
        for (long long n : sizes) {
            if (n > n_all || n > a.batch) {
                std::printf("  n_tiles %5lld skipped (exceeds tile set or --batch)\n", n);
                continue;
            }
            std::vector<double> t;
            for (int r = 0; r < a.reps + 1; r++) {
                double dt = 0.0;
                char what[64];
                std::snprintf(what, sizeof what, "sweep n_tiles=%lld call %d", n, r + 1);
                require_ok(pass(s, tiles.data(), n, n, gold, scores, &dt), n, what);
                if (r > 0) t.push_back(dt);     // first call untimed warm-up
            }
            const double med = median(t);
            std::printf("  n_tiles %5lld: %.6f s/call, %.3f us/tile, %.1f tiles/s\n",
                        n, med, 1e6 * med / (double)n, med > 0 ? (double)n / med : 0.0);
        }
    }

    std::printf("\nPASS: %lld/%lld tiles bit-exact against the golden model\n",
                n_all, n_all);
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    try {
        return run_main(argc, argv);
    } catch (const std::bad_alloc &) {
        std::printf("ERROR: host out of memory (the tile set needs %llu B of RAM,\n"
                    "       plus one batch of logits); free memory or use a\n"
                    "       smaller tiles file\n", pcam::kTestTilesBytes);
        return 2;
    } catch (const std::exception &e) {
        std::printf("ERROR (XRT/runtime): %s\n", e.what());
        return 3;
    }
}
