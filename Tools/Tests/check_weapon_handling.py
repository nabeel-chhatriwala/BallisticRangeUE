"""Check a Range_Main log from weapon_handling.txt."""
from pathlib import Path
import re
import sys


def check(log):
    def require(condition, reason):
        if not condition:
            raise SystemExit("FAIL " + reason)

    require("s: quit" in log and not re.search(r"Fatal error|Ensure condition failed|: Error:", log),
            "weapon scenario did not complete cleanly")
    reloads = re.findall(r"BRHANDLING (\w+) reload (tactical|empty) queued=([01]) duration=([\d.]+)", log)
    ready = re.findall(r"BRHANDLING (\w+) ready mag=(\d+) chamber=(\d+)", log)
    weapons = [("p17", 17, "9x19"), ("m700", 5, "308"), ("ar15", 30, "556"), ("m82", 10, "50bmg")]
    require(len(reloads) == 9 and len(ready) == 8, "duplicate reload, missing reload or failed cancellation")
    for i, (gun, capacity, report) in enumerate(weapons):
        tactical, empty = reloads[i*2:i*2+2]
        require(tactical[:2] == (gun, "tactical") and empty[:2] == (gun, "empty"), gun + " reload order")
        require(0 < float(tactical[3]) < float(empty[3]), gun + " reload timing")
        require(ready[i*2:i*2+2] == [(gun, str(capacity), "1"), (gun, str(capacity-1), "1")],
                gun + " magazine or chamber count")
        require("2D report shot_" + report + " " in log, gun + " shot sound missing")
    require(reloads[2][2] == "1", "bolt action did not buffer R while cycling")
    require(reloads[-1][:2] == ("m82", "tactical"), "expected final M82 reload")
    after_switch = log.rpartition("s: br.input.Key One")[2]
    require("2D report shot_9x19 " in after_switch and "BRHANDLING" not in after_switch,
            "switching to the pistol during the M82 reload failed")
    print("PASS eight reloads, four shot reports, queued bolt-action reload and mid-reload weapon switch")


if __name__ == "__main__":
    check(Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace"))
