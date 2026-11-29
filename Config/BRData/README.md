# BRData — the game's data (hot-reloaded while the game runs)

Edit a file and save: the running game reloads it within ~1 s (or console `br.Reload`). No rebuild, no restart.

- `Materials/*.json`  physical materials, merged per id across files. base.json = archetype, density, strength,
  thickness, interior colour, default look. classify.json (keywords that map level objects to materials),
  penetration.json (terminal-ballistics knobs), fx.json (effects / sounds) are owned by the systems that read them.
  Archetypes: SteelPlate SheetMetal Wood Concrete Stone Glass Ceramic Plastic Rubber Soft Foliage Soil.
- `Spawnables/**.json` objects that can be spawned (spec format: Source/BallisticRangeUE/Data/BRSpawnSubsystem.h).
- `Layout/*.json`     objects placed in the world at start / on reset.
- `Attach/*.json`     behaviours / materials given to existing level objects by name.

Console (` in game):  br.Spawn red_metal_sphere   br.Spawn sphere color=blue radius=40 material=concrete dist=10
br.Spawn steel_drum count=5 spacing=1.2   br.Despawn [last|all|<id>]   br.Respawn   br.Reload   br.List
