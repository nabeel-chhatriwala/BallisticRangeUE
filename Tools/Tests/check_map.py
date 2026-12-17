"""Check the last br.map.CheckBounds scan and optionally the town_light.txt sequence."""

import argparse
import re
from pathlib import Path


def check(path, town):
    log = path.read_text(encoding="utf-8-sig", errors="replace")
    for issue in ("Ensure condition failed:", "Fatal error", "LogUnrealMath: Error:",
                  "LogBRMap: Error:", "FStaticMeshRenderData::Serialize found NaN",
                  "LogRenderer: Error:", "LogD3D12RHI: Error:", "LogD3D11RHI: Error:",
                  "GPU timeout:", "Failed to compile Material for platform", " commands of segment "):
        if issue in log:
            raise SystemExit(f"{path}: {issue}")
    scans = re.findall(r"BRBOUNDS components=.*", log)
    if not scans or "LogExit: Exiting." not in log:
        raise SystemExit(f"{path}: incomplete map test")
    result = dict(re.findall(r"(\w+)=(\d+)", scans[-1]))
    if not (int(result["meshes"]) and int(result["fields"])) or any(
        int(result[key]) for key in ("invalid", "affected", "invalidComponents", "pending")
    ):
        raise SystemExit(f"{path}: {scans[-1]}")
    if town:
        presets = re.findall(r"BRMAP info light: current '([^']*)'", log)
        factors = re.findall(r"BRMAP info MPC_Kit.NightFactor=([0-9.]+)", log)
        expected = [("day", 0.0), ("night", 1.0), ("day", 0.0)]
        if (len(presets) != len(factors) or
                [(p.lower(), float(v)) for p, v in zip(presets, factors)] != expected):
            raise SystemExit(f"{path}: presets {presets}, NightFactor values {factors}")
    print(f"PASS {path} ({result['meshes']} meshes, {result['fields']} distance fields)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--town", action="store_true", help="also verify day, night and day again")
    args = parser.parse_args()
    check(args.log, args.town)
