# Makefile — Phase 3 host builds.
#
#   make selfcheck                     CPU only: no XRT, no ap_int.h
#   make emul HLS_INC=<dir>            C++ kernel stand-in (needs ap_int.h)
#   make host                          XRT hardware host (needs $XILINX_XRT)
#
# Linux-oriented (OCT build VM). On the local Windows machine use
# build_local.bat, which runs the same compile lines with the MinGW g++
# that ships with Vitis HLS 2023.2.
#
# The weights header (params.h) lives in artifacts/weights/, which is the
# one directory that crosses to the OCT VM, so ART must point at the copy
# of artifacts/ on whatever machine this runs on.

REPO    ?= ../..
ART     ?= $(REPO)/artifacts
HLS_SRC ?= $(REPO)/phase2_hls/src
# ap_int.h. Vitis HLS 2023.2 only (CLAUDE.md §3). Override on the command line.
HLS_INC ?= /tools/Xilinx/Vitis_HLS/2023.2/include
XILINX_XRT ?= /opt/xilinx/xrt

CXX      ?= g++
OUT      ?= build
CXXFLAGS ?= -O2 -Wall

# -std=c++14 for anything compiled with the kernel source: the same flags
# as the HLS csim build of tb_top.cpp (hls_config.cfg tb.file_cflags).
SELF_FLAGS = -std=c++14 $(CXXFLAGS) -I$(ART)/weights
EMUL_FLAGS = -std=c++14 -O2 -DPCAM_EMUL -I$(HLS_SRC) -I$(ART)/weights -I$(HLS_INC)
# XRT native API headers require C++17.
HOST_FLAGS = -std=c++17 $(CXXFLAGS) -I$(ART)/weights -I$(XILINX_XRT)/include
HOST_LIBS  = -L$(XILINX_XRT)/lib -lxrt_coreutil -pthread

.PHONY: all selfcheck emul host clean
all: selfcheck

selfcheck: $(OUT)/selfcheck
emul: $(OUT)/emul
host: $(OUT)/pcam_host

$(OUT):
	mkdir -p $(OUT)

$(OUT)/selfcheck: selfcheck.cpp pcam_blobs.hpp | $(OUT)
	$(CXX) $(SELF_FLAGS) selfcheck.cpp -o $@

$(OUT)/emul: selfcheck.cpp pcam_blobs.hpp $(HLS_SRC)/pcam_infer.cpp $(HLS_SRC)/pcam_infer.hpp | $(OUT)
	@test -f $(HLS_INC)/ap_int.h || { echo "ERROR: ap_int.h not in HLS_INC=$(HLS_INC)"; exit 1; }
	$(CXX) $(EMUL_FLAGS) selfcheck.cpp $(HLS_SRC)/pcam_infer.cpp -o $@

$(OUT)/pcam_host: pcam_host.cpp pcam_blobs.hpp | $(OUT)
	@test -f $(XILINX_XRT)/include/xrt/xrt_kernel.h || { echo "ERROR: XRT headers not under XILINX_XRT=$(XILINX_XRT) (source /opt/xilinx/xrt/setup.sh)"; exit 1; }
	$(CXX) $(HOST_FLAGS) pcam_host.cpp -o $@ $(HOST_LIBS)

clean:
	rm -rf $(OUT)
