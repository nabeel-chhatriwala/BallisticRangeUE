"""Check the game.log produced by blood_runoff.txt on an empty lab range."""
import re
import sys
from pathlib import Path


def check(log):
    def require(ok, reason):
        if not ok:
            raise SystemExit("FAIL " + reason)

    require("s: quit" in log and not re.search(r"Fatal error|Ensure condition failed|: Error:", log),
            "range test did not complete cleanly")
    require("BRBLOOD runoff " in log, "no wound runoff")
    wet, _, cleared = log.partition("s: br.blood.Clear")
    pools = [int(n) for n in re.findall(r"BRBLOOD stats: .*?pools (\d+)", wet)]
    require(len(pools) == 4 and pools[0] == 0 and pools[-1] > 0, "no ground pools after impact")
    volume = [float(v) for v in re.findall(r"BRBLOOD stats: .*?pools [0-9]+ \(([\d.]+) mL liquid", wet)]
    require(len(volume) == 4 and volume[-1] > volume[1] > 0, "ground volume did not grow after impact")
    radii = [float(r) for r in re.findall(r"wet footprint \d+ radius ([\d.]+) cm", wet)]
    require(radii and max(radii) > 3, "visible footprint did not spread")
    runoff = [float(r) for r in re.findall(r"impact runoff ([\d.]+) mL", wet)]
    require(len(runoff) >= 3 and 0 < runoff[-2] < runoff[-1] <= 360, "runoff did not increase within its limit")
    require(re.search(r"BRBLOOD stats: drops 0 .*?decals 0, pools 0 ", cleared), "clear left drops, decals or pools")
    print(f"PASS {runoff[-1]:.1f} mL impact runoff, {volume[-1]:.1f} mL on the ground in {pools[-1]} pools, largest footprint radius {max(radii):.1f} cm")


if __name__ == "__main__":
    check(Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace"))
