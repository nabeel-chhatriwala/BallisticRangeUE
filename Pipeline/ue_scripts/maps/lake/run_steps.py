# W14 LAKE: run several build scripts in ONE editor session (ue-py-gpu).  Script list: out/run_steps.txt (comma or newline
# separated file names in this folder, e.g. "build_lake_assets.py,build_lake_level.py,build_lake_props.py").
import os, sys, time, unreal
HERE = "C:/Users/confido_employee/ue_scripts/maps/lake"
sys.path.insert(0, HERE)
names = [n.strip() for n in open(HERE + "/out/run_steps.txt").read().replace("\n", ",").split(",") if n.strip()]
for n in names:
    t0 = time.time()
    unreal.log("LAKE_RUN >>> %s" % n)
    g = {"__name__": "__main__", "__file__": HERE + "/" + n}
    exec(compile(open(HERE + "/" + n).read(), HERE + "/" + n, "exec"), g)
    unreal.log("LAKE_RUN <<< %s %.1f s" % (n, time.time() - t0))
unreal.log("LAKE_RUN_ALL_DONE")
