#!/usr/bin/env python3
"""Restore the Ballistic Range Content snapshot without overwriting existing files."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

PROJECT = Path(__file__).resolve().parent.parent
REPOSITORY = "nabeel-chhatriwala/BallisticRangeUE"
TAG = "content-8de9f99"
MANIFEST_SHA256 = "0e9be3414eca20e793d1a9c10b26dc7170abb3caad01485f9fd52d465c6a04c3"


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        while chunk := source.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def fetch(name, digest, folder, local):
    path = folder / name
    if not local:
        if not shutil.which("gh"):
            raise RuntimeError("Install GitHub CLI and run gh auth login, or use --from-dir.")
        print("Downloading", name, flush=True)
        command = ["gh", "release", "download", TAG, "--repo", REPOSITORY,
                   "--pattern", name, "--dir", str(folder)]
        if subprocess.run(command).returncode:
            raise RuntimeError(f"Could not download {name}. Check your GitHub login and push "
                               "access to this draft, then re-run to resume.")
    if sha256(path) != digest:
        raise RuntimeError(f"SHA-256 mismatch for {path}. Download a fresh copy.")
    return path


def destination(project, name):
    path = project / name
    # The manifest is pinned. Also reject redirects in an existing checkout.
    if not name.startswith("Content/") or ".." in path.parts or path.resolve() != path:
        raise RuntimeError(f"Unsafe path or redirected asset directory at {path}")
    return path


def install(archive, name, target, size, expected):
    if archive.getinfo(name).file_size != size:
        raise RuntimeError(f"Unexpected size for {name}")
    target.parent.mkdir(exist_ok=True, parents=True)
    # Keep an interrupted write outside the final filename. The hard link
    # publishes the complete file only if the destination is still unused.
    with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as temp:
        tmp = Path(temp.name)
        try:
            digest = hashlib.sha256()
            with archive.open(name) as data:
                while chunk := data.read(1024 * 1024):
                    temp.write(chunk)
                    digest.update(chunk)
            temp.close()
            if digest.hexdigest() != expected:
                raise RuntimeError(f"SHA-256 mismatch for {name}")
            os.link(tmp, target)
        finally:
            temp.close()
            tmp.unlink(missing_ok=True)


def restore(project, folder, local, verify):
    manifest = fetch("ContentManifest.json", MANIFEST_SHA256, folder, local)
    parts = json.loads(manifest.read_bytes())["archives"]
    missing = []
    conflicts = []
    matched = installed = 0
    for index, (filename, part) in enumerate(parts.items(), 1):
        print(f"[{index}/{len(parts)}] Checking {filename}", flush=True)
        needed = {}
        for name, (size, digest) in part["files"].items():
            target = destination(project, name)
            if not os.path.lexists(target):
                if verify:
                    missing.append(name)
                else:
                    needed[name] = (target, size, digest)
            elif not target.is_file() or target.stat().st_size != size or sha256(target) != digest:
                conflicts.append(name)
            else:
                matched += 1
        if not needed:
            continue
        path = fetch(filename, part["sha256"], folder, local)
        with zipfile.ZipFile(path) as archive:
            for name, (target, size, digest) in needed.items():
                install(archive, name, target, size, digest)
                installed += 1
        if not local:
            path.unlink()
    print(f"{matched} matched, {installed} restored, {len(missing)} missing, "
          f"{len(conflicts)} different existing files left unchanged.")
    for label, paths in (("Missing", missing), ("Different", conflicts)):
        for name in paths[:10]:
            print(f"{label}  {name}")
    return 1 if missing or conflicts else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify", action="store_true", help="Check existing files without writing to Content.")
    parser.add_argument("--from-dir", type=Path, help="Use a local directory of release files instead of GitHub.")
    args = parser.parse_args()
    if not (PROJECT / "BallisticRangeUE.uproject").is_file():
        raise RuntimeError("Place this script in the project's Tools directory.")
    if args.from_dir:
        return restore(PROJECT, args.from_dir, True, args.verify)
    with tempfile.TemporaryDirectory(prefix="br-content-") as staging:
        return restore(PROJECT, Path(staging), False, args.verify)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, KeyError, zipfile.BadZipFile) as error:
        print(f"Restore stopped. {error}", file=sys.stderr)
        sys.exit(2)
