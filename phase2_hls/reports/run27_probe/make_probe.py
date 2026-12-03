# Writes probe_elab.bat and probe.tcl into a component's sim/verilog dir.
# usage: make_probe.py <sim/verilog dir> <run_time or 'all'> <vcd path>
import sys, re, os
d, rt, vcd = sys.argv[1], sys.argv[2], sys.argv[3]
top = open(os.path.join(d, "pcam_infer.v"), encoding="utf-8", errors="replace").read()
inst = re.search(r"\b(grp_run_tiles_fu_\d+)\b", top).group(1)
bat = open(os.path.join(d, "run_xsim.bat"), encoding="utf-8").read()
xelab = [l for l in bat.splitlines() if "xelab" in l][0].replace("-s pcam_infer", "--debug typical -s pcam_infer_dbg")
open(os.path.join(d, "probe_elab.bat"), "w").write("@echo off\nset PATH=\n" + xelab + "\necho XELAB_EXIT=%ERRORLEVEL%\n")
base = "/apatb_pcam_infer_top/AESL_inst_pcam_infer/" + inst
fifos = ["s_x1", "s_c1", "s_x2", "s_c2", "s_x3", "s_c3", "s_x4", "s_c4", "s_x5", "s_c5"]
sigs = [f"{base}/{f}_U/{s}" for f in fifos for s in ("if_full_n", "if_empty_n")]
sigs += ["/apatb_pcam_infer_top/AESL_inst_pcam_infer/ap_clk"] if False else []
tcl = [f"open_vcd {{{vcd}}}"] + [f"log_vcd [get_objects {{{s}}}]" for s in sigs]
tcl += [f"log_vcd [get_objects {{{base}/ap_start}}]", f"log_vcd [get_objects {{{base}/ap_done}}]"]
tcl += ["run all" if rt == "all" else f"run {rt}", "close_vcd", "quit"]
open(os.path.join(d, "probe.tcl"), "w").write("\n".join(tcl) + "\n")
print(inst); print(xelab[:200])
