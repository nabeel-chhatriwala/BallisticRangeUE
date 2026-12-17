# Ballistic Range (Unreal Engine 5.8)

A single-player, first-person shooting range built in C++ on Unreal Engine 5.8.4:

- **Ballistics:** real ballistics for each weapon and cartridge.
- **Destruction:** a destructible world, where every object and every piece breaks again, plus diggable terrain and explosives.
- **Human targets:** realistic generated humans with wound ballistics, blood physics, gore and AI behaviour. All targets are fictional generated adults, not scans or likenesses of real people.
- **Faces and clothing:** MetaHuman faces fitted to the generated bodies, and photoreal clothing.

> Contains graphic violence (gunshot wounds, blood, dismemberment).

## What is in this repo

| Path | What |
|---|---|
| [`Tools/Ask/`](Tools/Ask/) | Shift+C assistant, model selection and WSL bridge installation |
| `Tools/Tests/` | Scripted range scenarios and log checks |
| `Source/` | All C++ game code (module `BallisticRangeUE`, plus `BallisticCore`) |
| `Config/` | Engine config and `Config/BRData/**`, the data-driven tuning: weapons, materials, destruction, humans, faces, clothing and more, hot-reloaded at runtime |
| `BallisticRangeUE.uproject` | Project file (plugins: MetaHumanCharacter, RigLogic, HairStrands, PhysicsControl, PCG, Water, ...) |
| `Pipeline/ue_scripts/` | Asset-pipeline sources: Blender / UE Python / shell scripts that generate the humans, MetaHuman faces, clothing, weapons, terrain and so on. Text sources only; refresh with `Tools/sync_pipeline.sh` |

## Restore game assets

The game needs `Content/` to run. The editor assets for commit `8de9f99` are stored in the `content-8de9f99` draft in [GitHub Releases](https://github.com/nabeel-chhatriwala/BallisticRangeUE/releases). Draft access requires push permission on this repository. A public clone contains the source, configuration and build scripts. It excludes editor assets, compiled binaries and caches.

Close Unreal Editor and allow 15 GiB of free space for the restored files and one temporary archive. Use Python 3.10 or newer and the GitHub CLI signed in to an account with access. From the project root in Windows PowerShell, run

```powershell
py -3 Tools/restore_content.py
```

In WSL, run `python3 Tools/restore_content.py`. The helper verifies a pinned manifest and each download, then installs missing files. It downloads one ZIP at a time and removes that temporary ZIP after extraction. Re-run the command to resume. Existing files with different checksums are reported and left untouched.

- To check an existing installation, add `--verify`. This only downloads the checksum manifest.
- For an offline restore, put `ContentManifest.json` and all 18 ZIP files in one folder and add `--from-dir <folder>`. The release also includes `SHA256SUMS` for manual ZIP checks.
- Each ZIP starts at `Content/`. If extracting by hand, extract all 18 into the directory containing `BallisticRangeUE.uproject`. Keep the accompanying credits.

## Build

Requires UE 5.8.4 and Visual Studio 2022 (Windows).

```
"<UE_5.8>\Engine\Build\BatchFiles\Build.bat" BallisticRangeUEEditor Win64 Development -Project="<path>\BallisticRangeUE.uproject"
```
