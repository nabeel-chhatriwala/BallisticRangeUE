"""Check rendered BRScript logs from a disposable development copy.

Use br-test with --render --lab and the flags at the top of each script.
Leave -BRMenuNoPause off. The boot test records an attempt in the copy.
Run this checker with the two game.log paths in menu-return, boot order.
Run BR.Campaign for the separate save recovery and preload path checks.
"""

import argparse
from pathlib import Path


def check(path, events):
    log = path.read_text(encoding="utf-8-sig", errors="replace")
    for failure in ("Fatal error:", "Ensure condition failed:", " commands of segment ",
                    "LogBRTravel: Error:", "LogBRCampaignCore: Error:", "LogBRUI: Error:",
                    "LogBRCampUI: Error:", "LogProperty: Error:", "struct type mismatch",
                    "Could not find Glyph Index", "-BRMenuNoPause"):
        if failure in log:
            raise SystemExit(f"{path}: unexpected {failure!r}")
    start = 0
    for event in (*events, "LogExit: Exiting."):
        match = log.find(event, start)
        if match < 0:
            raise SystemExit(f"{path}: missing or out of order: {event!r}")
        start = match + len(event)
    print(f"PASS {path}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("menu_return", type=Path)
    parser.add_argument("boot", type=Path)
    parser.add_argument("--overlap", type=Path, help="log from campaign_start_overlap.txt")
    parser.add_argument("--arrival", type=Path, help="log from campaign_pause_after_load.txt")
    args = parser.parse_args()
    playing = "BRUI screen=0 stack=0 mainFlow=0 paused=0 ui=1 demo=0 flyCam=0"
    check(args.menu_return, (
        "BRTRAVEL loaded Range_Main",
        "BRUI press Escape",
        playing,
        "BRTRAVEL done menu Range_Main: ready",
        "BRTRAVEL return screen Briefing m1_qualification opened on Range_Main",
        "BRUI screen=10 stack=2 mainFlow=1 paused=0 ui=1 demo=0 flyCam=1",
        "BRUI press Escape handled=1 -> screen=9",
        "BRUI screen=9 stack=1 mainFlow=1 paused=0",
        "BRUI press Escape handled=1 -> screen=1",
        "BRUI screen=1 stack=0 mainFlow=1 paused=0",
    ))
    check(args.boot, (
        "BRUI press Escape",
        playing,
        "BRCAMPAIGN BEGIN _test_map_home",
        "BRTRAVEL -BRMission=_test_map_home -> started",
        playing,
        "BRCAMPAIGN END _test_map_home SUCCESS",
    ))
    if args.overlap:
        check(args.overlap, (
            playing,
            "BRTRAVEL -BRMission=_qa_missing -> REFUSED",
            "BRUI screen=1 stack=0 mainFlow=1 paused=0",
            "BRTRAVEL begin mission: Range_Main -> Campaign_Test",
            "BRCAMPAIGN start _test_map_home refused: map travel in progress",
            "BRTRAVEL done mission Campaign_Test: ready",
            playing,
        ))
    if args.arrival:
        check(args.arrival, (
            "BRTRAVEL begin mission: Range_Main -> Campaign_Test",
            "BRTRAVEL -BRMission=_test_map -> started",
            "BRTRAVEL loaded Campaign_Test",
            "BRUI press Escape handled=0 -> screen=0 stack=0 mainFlow=0 paused=0",
            playing,
            "BRTRAVEL done mission Campaign_Test: ready",
            "BRCAMPAIGN _test_map released by the loading screen: mission clock starts (0 people still queued)",
            playing,
            "BRUI press Escape handled=1 -> screen=7 stack=0 mainFlow=0 paused=1",
        ))


if __name__ == "__main__":
    main()
