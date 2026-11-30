// run_kernel_cpu.cpp — CPU backend of the run_kernel() seam (host_cpu).
//
// The kernel is phase2_hls/src/pcam_infer.cpp, called as a C++ function —
// the same source the .xo was synthesized from. See run_kernel.hpp for the
// contract; this file and run_kernel_xrt.cpp are the only difference
// between the two host builds.
//
// The kernel takes ap_int pointers. ap_int<8> / ap_uint<8> / ap_int<32>
// are NOT assumed to be layout-compatible with int8_t / uint8_t / int32_t
// (in the C model they are classes whose size is implementation-defined),
// so every value is copied element by element into vectors of the kernel's
// own types, exactly as tb_top.cpp does. That conversion is reported as
// prep_s / post_s and is outside exec_s, which times the pcam_infer()
// call alone.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "pcam_infer.hpp"
#include "run_kernel.hpp"

namespace pcam {

namespace {

using clk = std::chrono::steady_clock;

double since(clk::time_point t0) {
    return std::chrono::duration<double>(clk::now() - t0).count();
}

// Conversion buffers, reused across calls (grown on demand).
std::vector<wt_t>    g_w;
std::vector<acc_t>   g_p;
std::vector<px_t>    g_tiles;
std::vector<score_t> g_out;

}  // namespace

BackendInfo backend_open(const BackendOpts &) {
    BackendInfo bi;
    bi.name = "CPU: pcam_infer() C++ model (phase2_hls/src/pcam_infer.cpp), "
              "single thread; --xclbin/--device/--ncu/--timeout-s ignored";
    bi.timing_note =
        "prep = raw -> ap_int copies of w, p, tiles and the sentinel; "
        "h2d = 0; exec = the pcam_infer() call only; d2h = 0; "
        "post = score_t -> int32 copy";
    return bi;
}

KernelTiming run_kernel(const std::int8_t *w, const std::int32_t *p,
                        const std::uint8_t *tiles, std::int32_t *scores,
                        int n_tiles) {
    KernelTiming t;
    const std::size_t nt = (std::size_t)n_tiles;
    const std::size_t n_px = nt * (std::size_t)TILE_BYTES;
    const std::size_t n_sc = nt * (std::size_t)FC_OUT;

    auto t0 = clk::now();
    if (g_w.size() != (std::size_t)W_TOTAL) g_w.resize(W_TOTAL);
    if (g_p.size() != (std::size_t)P_TOTAL) g_p.resize(P_TOTAL);
    if (g_tiles.size() < n_px) g_tiles.resize(n_px);
    if (g_out.size() < n_sc) g_out.resize(n_sc);
    for (std::size_t i = 0; i < (std::size_t)W_TOTAL; i++) g_w[i] = (wt_t)w[i];
    for (std::size_t i = 0; i < (std::size_t)P_TOTAL; i++) g_p[i] = (acc_t)p[i];
    for (std::size_t i = 0; i < n_px; i++) g_tiles[i] = (px_t)tiles[i];
    // The output buffer starts with whatever the caller put in scores
    // (the sentinel), as the scores BO does on hardware.
    for (std::size_t i = 0; i < n_sc; i++) g_out[i] = (score_t)scores[i];
    t.prep_s = since(t0);

    t0 = clk::now();
    pcam_infer(g_w.data(), g_p.data(), g_tiles.data(), g_out.data(), n_tiles);
    t.exec_s = since(t0);

    t0 = clk::now();
    for (std::size_t i = 0; i < n_sc; i++) scores[i] = (std::int32_t)g_out[i].to_int();
    t.post_s = since(t0);
    return t;
}

void backend_close() {
    std::vector<wt_t>().swap(g_w);
    std::vector<acc_t>().swap(g_p);
    std::vector<px_t>().swap(g_tiles);
    std::vector<score_t>().swap(g_out);
}

}  // namespace pcam
