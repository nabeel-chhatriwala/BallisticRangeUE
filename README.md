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

**Not included:** `Content/` (about 11 GB of models, textures and maps), plus build output and caches. The code builds without it, but the game needs the content to run.

## Build

Requires UE 5.8.4 and Visual Studio 2022 (Windows).

```
"<UE_5.8>\Engine\Build\BatchFiles\Build.bat" BallisticRangeUEEditor Win64 Development -Project="<path>\BallisticRangeUE.uproject"
```
