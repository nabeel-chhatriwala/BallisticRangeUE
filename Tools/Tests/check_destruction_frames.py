"""Check the Range_Main scripts destruction_frames.txt and destruction_first_blast.txt.

Run each with br-test in a disposable project using --lab --headless and
--extra "-BRWarmup=0 -BRNoMenu -BRScriptWorld -NoVSync". For the second run,
disable preconvert.enabled in that copy's Config/BRData/destruction.json.
Pass the two game.log paths to this script in the order shown above.
"""
import argparse
import re
from pathlib import Path


def require(ok, message):
    if not ok:
        raise SystemExit("FAIL " + message)


def read_log(path, resets):
    log = path.read_text(encoding="utf-8", errors="replace")
    error = re.search(r"Fatal error|Ensure condition failed|: Error:|BRCOVTEST no legs|leg split .*failed", log)
    require(not error, f"{path} contains a game error or a failed cut")
    require("s: quit" in log, f"{path} did not finish")
    phases = log.split("s: br.Reset")
    require(len(phases) == resets + 1, f"{path} expected {resets} resets")
    require("s: br.cov.Struct" in phases[-1] and " GONE" not in phases[-1] and "/stub" not in phases[-1],
            f"{path} left missing members or duplicate feet after reset")
    return phases


def check_frames(path):
    shots, blasts, props, table, reset = read_log(path, 4)
    for kind, count, legs in (("paper_frame", 5, 2), ("bench", 7, 4), ("rules_sign", 1, 2),
                              ("barricade", 2, 2), ("notice_board", 1, 2)):
        groups = set(re.findall(rf"structure {kind} '([^']+)': members .*?, {legs} leg\(s\)", shots))
        require(len(groups) >= count, f"missing independent supports on {kind}")

    first, _, grouped = shots.partition("all 0 62 0.8")
    require("HIT 25 m paper" in first and "leg 0 station" in first and "cut through" not in first,
            "the first paper and post hits must leave the stand upright")
    for stand in ("paper_frame_0602_48", "paper_frame_100_266"):
        require(re.search(rf"{stand}_\w+ leg 0 cut through", grouped), f"missing cut on {stand}")
        require(re.search(rf"structure paper_frame '{stand}_\w+': 1 of 2 legs cut.*?\b\d{{1,3}} cm outside .*fall free", grouped),
                f"{stand} failed to tip about the remaining foot")
    require("attached to falling frame (1 holes), scoring collision off" in grouped, "lost the punched sheet")
    heights = re.findall(r"BRFRAG piece .*?mat=pine r=([\d.]+).*?at=[^,]+,[^,]+,([-\d.]+)", grouped)
    require(any(float(r) > 70 and float(z) < 55 for r, z in heights), "the frame did not fall")
    old_position = shots.partition("s: br.Fire p17 2250 -360")[2].partition("s: br.cov.FireLeg")[0]
    require("| MISS" in old_position and "BRCOV paper hit" not in old_position, "the empty target still scores")
    require("paper_frame hit paper_frame_060_269" in grouped and not re.search(r"paper_frame_060_269.* GONE", grouped),
            "damage spread to the other spare frame")

    weak, _, strong = blasts.partition("s: br.Blast 2500")
    require("HIT 25 m paper" in weak and "blast severed" not in weak, "weak wave broke a fresh frame")
    require(strong.count("attached to falling frame") == 2 and
            len(re.findall(r"structure paper_frame .*all 2 supports cut .*fall free", strong)) == 2,
            "both loaded stands must fall with their sheets")
    for kind in ("bench", "rules_sign", "barricade", "notice_board"):
        require(re.search(rf"structure {kind} .*supports cut .*fall free", props), f"missing collapse on {kind}")
    stable, _, tipped = table.partition("roof down at")
    require("it stands" in stable and "tip over the hinge" in stable, "incorrect support response on the table")
    # The second shot should go through the first hole in the tilted tabletop.
    impacts = tipped.split("s: br.Fire p17 -351 40")
    require(len(impacts) == 3 and "hit gun_table_20_gun_table_top" in impacts[1] and
            "hit gun_table_20_gun_table_top" not in impacts[2] and
            "hit gun_table_20_gun_table_frame" in impacts[2], "hole in the tilted table did not persist")
    require("HIT 25 m paper" in reset and "HIT 100 m paper" in reset, "reset did not restore scoring")
    print("PASS frame damage, falling paper, scoring, separate props, table and resets")


def check_first_blast(path):
    wave, _ = read_log(path, 1)
    require("BRDEST blast 1 waiting for" in wave, "no uncached meshes exercised")
    bags = re.findall(r"BRDEST blast load (\S*target_sandbag/target_sandbag) .*id=1 .*break=1 throw=1", wave)
    require(len(bags) == len(set(bags)) == 2, "both sandbags must react exactly once to the first blast")
    require(re.search(r"BRDEST blast 1\.00 kg TNT .*\d+ converted", wave), "wave stalled on mesh conversion")
    require("scoring collision off" in wave, "untouched target did not release on first blast")
    print("PASS first blast on uncached props and untouched target")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("frames", type=Path)
    parser.add_argument("first_blast", type=Path)
    args = parser.parse_args()
    check_frames(args.frames)
    check_first_blast(args.first_blast)
