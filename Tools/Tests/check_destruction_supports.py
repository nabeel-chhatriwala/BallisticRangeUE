"""Run from the project root with a compiled test copy named recut.

~/tools/bin/br-test recut --lab --headless --tag supports --extra "-BRWarmup=0 -BRNoMenu -BRScriptWorld" --script Tools/Tests/destruction_supports.txt
python3 Tools/Tests/check_destruction_supports.py ../ue_shadow_dest_recut/out/supports/game.log
"""
from pathlib import Path
import re
import sys


def check(log):
    def require(ok, message):
        if not ok:
            raise SystemExit("FAIL " + message)

    require(not re.search(r"Fatal error|Ensure condition failed|: Error:|BRCOVTEST no legs|leg split .*failed", log),
            "engine error, missing support or invalid cut")
    require("s: quit" in log, "test did not finish")
    phases = log.split("s: br.Reset")
    require(len(phases) == 3, "expected two resets")
    shots, blasts, restored = phases
    marker = "marker_post_276_marker_post"
    pole = "P_WindFlags_017__MeshInstance3D_525"
    require(f"{marker} leg 0 cut through" in shots and f"{marker}/stub leg 0 cut through" in shots,
            "the marker must break at two heights")
    require("BRDEST hit CovStub" not in log, "a foot received cosmetic damage only")
    exits = re.findall(r"bullet #(\d+) continues \(\d+\) from (.*?) dir ", shots)
    require(exits and len(exits) == len(set(exits)), "a continued shot repeated the same exit")
    before, _, grouped = shots.partition("s: br.Fire p17 4800 2448 88")
    require(before.count(f"windflag hit {pole} [") == 3 and f"{pole} leg 0 cut" not in before,
            "three separated hits must leave the pole standing")
    require(f"{pole} leg 0 cut through" in grouped and f"windflag hit {pole}/stub [" in grouped,
            "the pole must fall and leave a hittable foot")
    require("1 flag parts attached to falling pole" in grouped, "missing flag on the falling section")
    heights = re.findall(r"BRFRAG piece .*?mat=sheet_steel .*?at=[^,]+,[^,]+,([-0-9.]+) .*?name=sheet_steel/d1", grouped)
    require(any(float(z) < 50 for z in heights), "released pole did not reach the ground")
    weak, _, strong = blasts.partition("s: br.Blast 4960 2450 50 1")
    require(f"windflag hit {pole} [" in weak and f"marker hit {marker} [" in weak and "blast severed" not in weak,
            "reset or weak blast damaged a fresh support")
    for name in (pole, marker, "gun_table_20_gun_table_frame"):
        require("blast severed " + name in strong, f"missing blast response on {name}")
    require("1 flag parts attached to falling pole" in strong, "flag did not reset with its pole")
    for kind in ("gun_table", "marker", "windflag"):
        require(re.search(rf"structure {kind} .*supports cut .*fall free", strong),
                f"blast did not release the {kind} assembly")
    require("s: br.cov.Struct" in restored and " GONE" not in restored and "/stub" not in restored,
            "reset left missing members or duplicate feet")
    print("PASS repeated cuts, shot continuation, pole collapse, flag attachment, blasts and reset")


if __name__ == "__main__":
    check(Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace"))
