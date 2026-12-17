"""Check a Range_Main log produced by blade_physics.txt."""
from pathlib import Path
import re
import sys


def check(log):
    def require(condition, reason):
        if not condition:
            raise SystemExit("FAIL " + reason)

    require("s: quit" in log, "blade scenario did not finish")
    require(not re.search(r"Fatal error|Ensure condition failed|: Error:|non-finite solve|br.melee.Swing: busy", log),
            "engine error, invalid arm pose or rejected swing")
    require("katana EQUIPPED phase Ready" in log and "katana EQUIPPED phase Guard" in log and
            "katana holstered phase Holstered" in log, "draw, guard or sheathe failed")
    def after(command):
        phase = log.partition("s: " + command)[2]
        return phase.partition("s: br.melee.Status")[0]

    for view, material in (("387 -400 136", "tatami_omote"), ("377 -560 133", "bamboo_green"),
                           ("1375 460 98", "watermelon"), ("352 -400 130", "tatami_omote")):
        swing = after("br.LookAt " + view)
        require(re.search(rf"BRMELEE blade on .*\[{material}\].*cut 1 severed 1", swing),
                f"{material} did not split from {view}")
    thrust = after("br.LookAt 377 -480 89")
    require("thrust through" in thrust and "cut 1 severed 0" in thrust, "tip did not puncture the fruit")
    wall = after("br.LookAt 387 -400 39")
    require(wall.count("BRMELEE contact") == 1 and "deflected 1" in wall, "expected one hard impact and rebound")
    print("PASS katana input, guard, cuts, live fruit, thrust, rebound, reset and sheathing")


if __name__ == "__main__":
    check(Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace"))
