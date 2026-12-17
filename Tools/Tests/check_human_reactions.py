"""Check human_reactions.txt from an empty scripted range with one human."""
import re
import sys
from pathlib import Path


def check(log):
    def require(ok, reason):
        if not ok:
            raise SystemExit("FAIL " + reason)

    require("s: quit" in log and not re.search(r"Fatal error|Ensure condition failed|: Error:|BRBODYPHYS .* diverged:", log),
            "incomplete run or a physics failure")
    hits = re.findall(r"BRBODYPHYS (\S+) hit #\d+ .*? bone (\S+) .*? startle (.*?) mode (\S+)", log)
    require(len(hits) == 7 and len({hit[0] for hit in hits}) == 1, "expected seven impacts on the same person")
    require([hit[2] for hit in hits[4:]] == ["none"] * 3, "startle after loss of consciousness")
    contacts = re.findall(r"BRBODYPHYS \S+ withdrawal (\S+) group (\d+) forward (\S+) right (\S+) twist (\S+) gain (\S+)", log)
    require(len(contacts) == 4 and len({hit[1] for hit in contacts}) == 4, "expected separate left/right arm, torso and leg reactions")
    require(float(contacts[0][4]) * float(contacts[1][4]) < 0, "left and right hits should twist the shoulders in opposite directions")
    require(float(contacts[1][5]) < float(contacts[0][5]), "repeated impact did not soften the reflex")
    require(log.count(" hit-react ") == 2, "a burst should trigger one clip followed by a second clip after recovery")
    require(log.count(" -> flaccid (") == 1 and "mode flaccid -> down" in log, "expected a single completed fall")
    require(re.search(r"mode (?:down|settled) bodies \d+ controls \d+ .*? cns 1 ", log), "did not remain grounded")
    print("PASS seven impacts, four localized reactions, two reflex clips, one fall")


if __name__ == "__main__":
    check(Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace"))
