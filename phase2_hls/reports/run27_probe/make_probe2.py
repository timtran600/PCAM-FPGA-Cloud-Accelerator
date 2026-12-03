# Bus probe: top-level m_axi gmem read channel + clock + s_x1 flags. usage: <sim/verilog dir> <vcd>
import sys, os
d, vcd = sys.argv[1], sys.argv[2]
T = "/apatb_pcam_infer_top/AESL_inst_pcam_infer/"
sigs = ["ap_clk", "m_axi_gmem_ARVALID", "m_axi_gmem_ARREADY", "m_axi_gmem_ARLEN", "m_axi_gmem_ARADDR",
        "m_axi_gmem_RVALID", "m_axi_gmem_RREADY", "m_axi_gmem_RLAST"]
tcl = [f"open_vcd {{{vcd}}}"] + [f"log_vcd [get_objects {{{T}{s}}}]" for s in sigs] + ["run all", "close_vcd", "quit"]
open(os.path.join(d, "probe2.tcl"), "w").write("\n".join(tcl) + "\n")
