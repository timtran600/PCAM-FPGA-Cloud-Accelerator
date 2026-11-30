// run_kernel.hpp — the seam between the host program and the kernel.
//
// host.cpp is the whole host program. It is linked against exactly one of
//
//   run_kernel_cpu.cpp   calls pcam_infer() (phase2_hls/src) as a C++
//                        function — the local self-test build, host_cpu
//   run_kernel_xrt.cpp   XRT alloc / transfer / launch / readback on the
//                        U280 — the OCT build, host
//
// and the two builds share every other line. The ONLY code that differs
// between them is the bodies of the three functions declared here:
//
//   backend_open()   one-time setup. XRT: open the device, load the
//                    xclbin, create the kernel handle(s), allocate the
//                    buffers once for calls of up to max_tiles tiles.
//                    CPU: nothing to set up; returns its description.
//   run_kernel()     one kernel invocation on n_tiles tiles.
//   backend_close()  one-time teardown (XRT: release buffers, kernels,
//                    device). CPU: releases its conversion buffers.
//
// That is the only permitted divergence. Anything else that differs
// between the two builds would mean the CPU self-test no longer proves
// anything about the program that runs on the card.
//
// The seam is on raw types on purpose: host.cpp never sees ap_int (CPU)
// or xrt::bo (XRT).

#ifndef PCAM_RUN_KERNEL_HPP
#define PCAM_RUN_KERNEL_HPP

#include <cstdint>
#include <string>

namespace pcam {

// Options for backend_open(). The CPU backend ignores xclbin / device /
// ncu / timeout_s.
struct BackendOpts {
    std::string xclbin;          // XRT: path to pcam_infer.xclbin
    int device = 0;              // XRT: device index
    int ncu = 1;                 // XRT: compute units; a call is split over
                                 //      them with cu_slice() (pcam_blobs.hpp)
    long long max_tiles = 1;     // largest n_tiles any run_kernel() call uses
    int timeout_s = 600;         // XRT: deadline for each run_kernel() call
                                 //      (all CUs together)
};

// What backend_open() reports, so host.cpp can print it without knowing
// which backend it was linked with.
struct BackendInfo {
    std::string name;            // one line
    std::string timing_note;     // what prep / h2d / exec / d2h / post mean
};

// Wall-clock seconds spent in each part of ONE run_kernel() call. The sum
// is (to timer resolution) the wall time of the call.
//
//   prep_s  host-side copies INTO the backend's buffers.
//           CPU: raw -> ap_int conversion of w, p, tiles and the sentinel.
//           XRT: memcpy of w, p, tiles, sentinel into the mapped BOs.
//   h2d_s   host -> device transfer. CPU: 0. XRT: bo.sync(TO_DEVICE).
//   exec_s  the kernel itself.
//           CPU: wall time of the pcam_infer() call only.
//           XRT: kernel start -> run.wait() returned COMPLETED, over all
//                CUs (includes XRT launch / completion latency; not a
//                device cycle count).
//   d2h_s   device -> host transfer. CPU: 0. XRT: bo.sync(FROM_DEVICE).
//   post_s  host-side copies OUT of the backend's buffers.
//           CPU: score_t -> int32. XRT: memcpy from the mapped scores BO.
struct KernelTiming {
    double prep_s = 0.0;
    double h2d_s  = 0.0;
    double exec_s = 0.0;
    double d2h_s  = 0.0;
    double post_s = 0.0;
};

BackendInfo backend_open(const BackendOpts &opts);

// One kernel invocation.
//   w       134,320 int8   (w_blob, from split_weights)
//   p       1,298 int32    (p_blob, from split_weights)
//   tiles   n_tiles * 27,648 uint8, CHW, contiguous
//   scores  n_tiles * 2 int32. IN: the contents the kernel's output
//           buffer must hold when the kernel starts (host.cpp puts the
//           "not written" sentinel here). OUT: the kernel's output buffer
//           after it finished — 2 logits per tile.
//   n_tiles 1 .. opts.max_tiles
// Errors throw std::exception (host exits 3).
KernelTiming run_kernel(const std::int8_t *w, const std::int32_t *p,
                        const std::uint8_t *tiles, std::int32_t *scores,
                        int n_tiles);

void backend_close();

}  // namespace pcam

#endif  // PCAM_RUN_KERNEL_HPP
