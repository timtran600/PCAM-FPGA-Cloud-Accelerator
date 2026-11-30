// run_kernel_xrt.cpp — XRT backend of the run_kernel() seam (host, OCT).
//
// The U280 in place of the C++ kernel. See run_kernel.hpp for the
// contract; this file and run_kernel_cpu.cpp are the only difference
// between the two host builds. Ported from the former pcam_host.cpp
// Session class.
//
// STATUS: written, NOT compiled against real XRT headers and never run on
// a card (there is no XRT on the Windows machine). It has only been
// syntax-checked against minimal stub headers that declare the XRT calls
// used here. Expect possible API-signature fixes on the first OCT build.
//
// XRT native C++ API (xrt::device / xrt::kernel / xrt::bo / xrt::run).
// Requires C++17 (XRT headers).
//
// Buffers are allocated ONCE in backend_open() for calls of up to
// opts.max_tiles tiles, and reused by every run_kernel() call. Per call:
//
//   prep : memcpy w, p, the tiles and the caller's scores (the sentinel)
//          into the mapped BOs of every CU that has tiles in this call
//   h2d  : bo.sync(XCL_BO_SYNC_BO_TO_DEVICE) of those four buffers
//          (w and p are uploaded on every call — 139,512 B — so the
//          kernel never runs on stale weights; the kernel itself reloads
//          them from memory on every call anyway)
//   exec : start one run per CU, then wait on each against ONE deadline
//          (--timeout-s for the whole call); anything other than
//          ERT_CMD_STATE_COMPLETED throws (host closes the backend, exits 3)
//   d2h  : scores.sync(XCL_BO_SYNC_BO_FROM_DEVICE)
//   post : memcpy scores out, stitched by tile index
//
// Multi-CU (--ncu K): each call is split into contiguous slices with
// cu_slice() (pcam_blobs.hpp); CU k gets its own w/p/tiles/scores BOs in
// the bank its arguments are connected to (krn.group_id). Needs a link
// with K CUs (nk=pcam_infer:K:...), which link.cfg does not set up.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"

#include "pcam_blobs.hpp"
#include "run_kernel.hpp"

namespace pcam {

namespace {

using clk = std::chrono::steady_clock;

double since(clk::time_point t0) {
    return std::chrono::duration<double>(clk::now() - t0).count();
}

struct Cu {
    xrt::kernel krn;
    xrt::bo w, p, tiles, scores;
    std::int8_t   *w_map = nullptr;
    std::int32_t  *p_map = nullptr;
    unsigned char *tiles_map = nullptr;
    std::int32_t  *scores_map = nullptr;
};

struct Backend {
    xrt::device dev;
    xrt::uuid uuid;
    std::vector<Cu> cus;
    long long max_tiles = 0;
    std::chrono::milliseconds timeout{0};
};

// Owned here, released by backend_close(). host.cpp calls backend_close()
// on every exit path after backend_open(), so this is empty before static
// destruction runs (XRT objects destroyed there can hang or crash).
std::unique_ptr<Backend> g_be;

}  // namespace

BackendInfo backend_open(const BackendOpts &o) {
    if (o.xclbin.empty())
        throw std::runtime_error("--xclbin is required for the XRT backend");
    if (o.ncu < 1 || o.max_tiles < 1 || o.timeout_s < 1)
        throw std::runtime_error("backend_open: ncu, max_tiles, timeout_s must be >= 1");

    std::unique_ptr<Backend> be(new Backend);
    be->max_tiles = o.max_tiles;
    be->timeout = std::chrono::milliseconds(1000LL * o.timeout_s);

    const auto t0 = clk::now();
    be->dev = xrt::device((unsigned int)o.device);
    be->uuid = be->dev.load_xclbin(o.xclbin);
    std::printf("xclbin      : %s loaded on device %d in %.3f s\n",
                o.xclbin.c_str(), o.device, since(t0));

    // Each CU gets a contiguous slice of every call; size for the largest.
    const long long cap = cu_cap(o.max_tiles, o.ncu);
    for (int k = 1; k <= o.ncu; k++) {
        Cu cu;
        const std::string name = (o.ncu == 1)
            ? std::string("pcam_infer")
            : "pcam_infer:{pcam_infer_" + std::to_string(k) + "}";
        cu.krn = xrt::kernel(be->dev, be->uuid, name);
        // Arg order (pcam_infer.hpp): 0 w_blob, 1 p_blob, 2 tiles,
        // 3 scores, 4 n_tiles. Each BO goes in the bank its argument is
        // connected to (link.cfg sp=); with one m_axi_gmem port all four
        // are the same bank.
        cu.w      = xrt::bo(be->dev, kWBlobBytes, cu.krn.group_id(0));
        cu.p      = xrt::bo(be->dev, kPBlobBytes, cu.krn.group_id(1));
        cu.tiles  = xrt::bo(be->dev, (std::size_t)cap * kTileBytes, cu.krn.group_id(2));
        cu.scores = xrt::bo(be->dev, (std::size_t)cap * kFcOut * 4, cu.krn.group_id(3));
        cu.w_map      = cu.w.map<std::int8_t *>();
        cu.p_map      = cu.p.map<std::int32_t *>();
        cu.tiles_map  = cu.tiles.map<unsigned char *>();
        cu.scores_map = cu.scores.map<std::int32_t *>();
        std::printf("CU %d        : %s, up to %lld tiles/call (%zu B tile BO)\n",
                    k, name.c_str(), cap, (std::size_t)cap * kTileBytes);
        be->cus.push_back(std::move(cu));
    }
    g_be = std::move(be);

    BackendInfo bi;
    bi.name = "XRT: pcam_infer on device " + std::to_string(o.device) + ", " +
              std::to_string(o.ncu) + " CU(s), xclbin " + o.xclbin;
    bi.timing_note =
        "prep = memcpy of w, p, tiles, sentinel into mapped BOs; "
        "h2d = bo.sync TO_DEVICE of those; "
        "exec = kernel start -> run.wait() COMPLETED, all CUs (includes XRT "
        "launch/completion latency; not a device cycle count); "
        "d2h = scores bo.sync FROM_DEVICE; post = memcpy of scores out";
    return bi;
}

KernelTiming run_kernel(const std::int8_t *w, const std::int32_t *p,
                        const std::uint8_t *tiles, std::int32_t *scores,
                        int n_tiles) {
    if (!g_be) throw std::runtime_error("run_kernel called before backend_open");
    Backend &be = *g_be;
    if (n_tiles < 1 || n_tiles > be.max_tiles)
        throw std::runtime_error("run_kernel: n_tiles " + std::to_string(n_tiles) +
                                 " outside [1, " + std::to_string(be.max_tiles) + "]");
    const int K = (int)be.cus.size();
    KernelTiming t;

    // prep: host copies into the mapped BOs.
    auto t0 = clk::now();
    for (int k = 0; k < K; k++) {
        long long off, len;
        cu_slice(n_tiles, K, k, off, len);
        if (len == 0) continue;
        Cu &c = be.cus[k];
        std::memcpy(c.w_map, w, kWBlobBytes);
        std::memcpy(c.p_map, p, kPBlobBytes);
        std::memcpy(c.tiles_map, tiles + (std::size_t)off * kTileBytes,
                    (std::size_t)len * kTileBytes);
        std::memcpy(c.scores_map, scores + (std::size_t)off * kFcOut,
                    (std::size_t)len * kFcOut * 4);
    }
    t.prep_s = since(t0);

    // h2d: only the bytes this call uses.
    t0 = clk::now();
    for (int k = 0; k < K; k++) {
        long long off, len;
        cu_slice(n_tiles, K, k, off, len);
        if (len == 0) continue;
        Cu &c = be.cus[k];
        c.w.sync(XCL_BO_SYNC_BO_TO_DEVICE, kWBlobBytes, 0);
        c.p.sync(XCL_BO_SYNC_BO_TO_DEVICE, kPBlobBytes, 0);
        c.tiles.sync(XCL_BO_SYNC_BO_TO_DEVICE, (std::size_t)len * kTileBytes, 0);
        c.scores.sync(XCL_BO_SYNC_BO_TO_DEVICE, (std::size_t)len * kFcOut * 4, 0);
    }
    t.h2d_s = since(t0);

    // exec: start every CU on its slice, then wait for all.
    t0 = clk::now();
    std::vector<xrt::run> runs;
    for (int k = 0; k < K; k++) {
        long long off, len;
        cu_slice(n_tiles, K, k, off, len);
        if (len == 0) continue;
        Cu &c = be.cus[k];
        runs.push_back(c.krn(c.w, c.p, c.tiles, c.scores, (int)len));
    }
    // ONE deadline for the whole call, not --timeout-s per CU: the waits
    // are sequential, so a per-wait timeout would allow K x timeout.
    // Each wait gets what is left of the deadline, clamped to >= 1 ms
    // because a zero timeout means "wait forever" in XRT.
    const auto deadline = t0 + be.timeout;
    for (std::size_t i = 0; i < runs.size(); i++) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - clk::now());
        if (left < std::chrono::milliseconds(1)) left = std::chrono::milliseconds(1);
        const ert_cmd_state st = runs[i].wait(left);
        if (st != ERT_CMD_STATE_COMPLETED)
            // The run may still be executing. host.cpp catches this,
            // calls backend_close() and exits 3; README section 6 says
            // what to do with the card.
            throw std::runtime_error(
                "kernel run " + std::to_string(i + 1) + " of " +
                std::to_string(runs.size()) + " not COMPLETED within the " +
                std::to_string((long long)(be.timeout.count() / 1000)) +
                " s deadline for this call (ert_cmd_state " +
                std::to_string((int)st) + ": timeout or error)");
    }
    t.exec_s = since(t0);

    // d2h
    t0 = clk::now();
    for (int k = 0; k < K; k++) {
        long long off, len;
        cu_slice(n_tiles, K, k, off, len);
        if (len == 0) continue;
        be.cus[k].scores.sync(XCL_BO_SYNC_BO_FROM_DEVICE,
                              (std::size_t)len * kFcOut * 4, 0);
    }
    t.d2h_s = since(t0);

    // post: stitch by tile index.
    t0 = clk::now();
    for (int k = 0; k < K; k++) {
        long long off, len;
        cu_slice(n_tiles, K, k, off, len);
        if (len == 0) continue;
        std::memcpy(scores + (std::size_t)off * kFcOut, be.cus[k].scores_map,
                    (std::size_t)len * kFcOut * 4);
    }
    t.post_s = since(t0);
    return t;
}

void backend_close() {
    g_be.reset();   // releases every BO, kernel handle and the device
}

}  // namespace pcam
