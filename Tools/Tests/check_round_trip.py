"""Check the rendered campaign_round_trip.txt test in a disposable game copy."""

import argparse
import re
from pathlib import Path


def check(path):
    log = path.read_text(encoding="utf-8-sig", errors="replace")
    for line in log.splitlines():
        if any(problem in line for problem in (
            ": Error:", "Ensure condition failed:", "Fatal error", "GPU timeout:",
            "Failed to compile Material for platform", " commands of segment ", "no menu is open",
            "no such row", "struct type mismatch", "Could not find Glyph Index",
        )):
            raise SystemExit(f"{path}: {line[:260]}")
    if "LogExit: Exiting." not in log:
        raise SystemExit(f"{path}: incomplete run")

    def expect(label, actual, wanted):
        if actual != wanted:
            raise SystemExit(f"{path}: unexpected {label} {actual!r}, expected {wanted!r}")

    trips = re.findall(r"BRTRAVEL done (\w+) (\w+): (\w+)", log)
    expect("travel", trips, [("mission", "Campaign_Test", "ready"), ("menu", "Range_Main", "ready")] * 3)
    queues = re.findall(r"mission clock starts \((\d+) people still queued\)", log)
    expect("spawn queues on arrival", queues, ["0"] * 3)
    visits = log.split("BRCAMPAIGN BEGIN _test_map ")[1:]
    expect("test mission starts including the retry", len(visits), 4)
    for index, visit in enumerate(visits, 1):
        before_return = visit.partition("BRTRAVEL begin menu")[0]
        faces = re.findall(r"BRMH BRHumanTarget_\d+: ACTIVE variant (\w+)", before_return)
        expect(f"active faces on start {index}", sorted(faces), ["f02", "m01h"])
    clicks = re.findall(r"BRUI click '([^']+)' at .*? -> ", log)
    expect("clicks", clicks, [
        "Next mission", "Begin mission", "Next mission", "Begin mission",
        "Abort mission", "Abort mission", "Retry", "Campaign",
    ])
    outcomes = re.findall(r"BRCAMPAIGN END (_test_map(?:_home)?) (\w+)", log)
    expect("mission outcomes", outcomes, [
        ("_test_map", "SUCCESS"), ("_test_map_home", "SUCCESS"),
        ("_test_map", "FAIL"), ("_test_map", "FAIL"),
    ])
    screens = re.findall(r"BRUI screen=(\d+) stack=(\d+) mainFlow=(\d+) paused=(\d+)", log)
    expect("screen sequence", [int(row[0]) for row in screens], [0, 11, 10, 9, 12, 9, 1])
    expect("main menu", screens[-1], ("1", "0", "1", "0"))
    expect("Escape destinations", re.findall(r"BRUI press Escape handled=1 -> screen=(\d+)", log), ["7", "1"])

    script = Path(__file__).with_name("campaign_round_trip.txt").read_text(encoding="utf-8")
    shots = re.findall(r"@OUT@/(\w+\.png)", script)
    expect("distinct screenshot names", len(set(shots)), 18)
    for name in shots:
        shot = path.parent / name
        if not shot.is_file() or shot.stat().st_size < 32:
            raise SystemExit(f"{shot}: missing screenshot")
        with shot.open("rb") as file:
            expect(name, file.read(8), b"\x89PNG\r\n\x1a\n")
    print(f"PASS {path} ({len(trips)} transitions, {len(clicks)} clicks, {len(shots)} screenshots)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    check(parser.parse_args().log)
