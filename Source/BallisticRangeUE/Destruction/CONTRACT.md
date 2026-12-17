# Destruction contract (2026-11-26)

User request: "add destructible environments ... any object in the game should have some physics based destruction, so
when I shoot it breaks, deforms. But realistic." Realistic = driven by the material and the real impact energy / calibre
from the ballistics solver (a 9 mm does not blow apart a concrete barrier; .50 BMG does far more than 5.56; hard steel
plate rings and craters rather than shreds). Damage accumulates over repeated hits. No cartoon explosions.

Project: C:\Users\confido_employee\BallisticRangeUE (UE 5.8, RTX 4090 Laptop). The game runs UNCOOKED from
UnrealEditor.exe -game /Game/Maps/Range_Main, so editor mesh source data (MeshDescription) is available at runtime
(WITH_EDITOR); guard it so non-editor builds still compile. Meshes may be Nanite with millions of triangles (Poly
Haven trees, rocks): handle that (lowest suitable LOD / reduction / local-only processing), a shot must not hitch
noticeably (target < 30 ms worst, < 8 ms typical, once an object has been converted).

No content (.uasset / .umap) edits are needed. No git: never delete or rewrite files you do not own.
Sydney* source files / maps / SydneyScan were deleted at the user's request (2026-11-29).

## Ownership (exclusive)
- SUBSTRATE: Destruction/BRDestructionSubsystem.{h,cpp} (+ BRDestructionSubsystem_*.cpp, BRDestructionClassify*),
  Weapon/BRShotSubsystem.{h,cpp}, any edit needed elsewhere in Weapon/** (e.g. targets, reset key).
- OPS: Destruction/BRMeshOps*.{h,cpp} (may ADD to BRMeshOps.h, keep existing signatures).
- FXTEST: Destruction/BRDestructionFx.cpp, Destruction/BRDestructionTest*.{h,cpp}, Weapon/BRFxSubsystem.{h,cpp}.
- LEAD: BRDestructionTypes.h, BRDestructionFx.h, Build.cs, .uproject, this file. Ask (in your report or via the board).

## Notes
- Debris: simulated physics, collides with world, not with the player; sleeps; budgeted (cap count, oldest removed or
  frozen). Small chips are FX particles, not rigid bodies.
- Everything must be destructible-or-damageable: structures, props, targets' stands/frames, clutter and detail ISMs,
  boulders, trees (trunks/branches; leaves don't stop bullets), terrain/berms (Soil: crater FX/decal, no mesh edit).
  Existing swinging steel plates keep their swing/scoring behaviour.
- Reset (key H) restores everything.
- Autotest: FXTEST defines `-BRDestTest [-BRDestOut=<dir>]` which, in -game, shoots a list of objects of every material
  with several guns, writes before/after screenshots and per-hit timing to the log, then quits.

## Building (the REAL project DLL is locked: the user is playing. Never close / kill their game, never build the real tree)
Use your own shadow copy: C:\Users\confido_employee\ue_shadow_dest_<area>\BallisticRangeUE with Source/ Config/ .uproject
rsynced from the real tree and Content as an NTFS junction (copy the method of ue_scripts/weapons/shadow_build.sh).
Edit sources in the REAL tree (your files only), rsync, build the shadow. Others edit their files concurrently: if the
build fails in a file you don't own, wait and re-sync, or restore the stub version in YOUR SHADOW ONLY.
NEVER `rm -rf` a shadow folder: Content is a junction into the real project (remove with cmd rmdir on the junction first).
Offscreen -game runs: -RenderOffScreen -unattended -NoSound; no windows on the user's desktop, no sound. Run at most
one heavy UE process per agent and check free memory first.

## Board
~/.cache/ue_destruction/BOARD.md (append-only, short notes for the other agents).

## ADDENDUM (user, same day): lake, explosives, watermelons
"add in a lake in the middle of the map, detailed water physics. Also add in some explosions to shoot, watermelon
targets, with accurate physics."

- LAKE owns Water/** (+ new content only under /Game/BRWater/**, scripts in C:\Users\confido_employee\ue_scripts\lake).
- BOOM owns Boom/** (+ new content only under /Game/BRBoom/** if needed). Targets are spawned at runtime from C++.
- SUBSTRATE wires them: ShotSubsystem calls, per bullet segment, Water->TestBulletSegment (handles ricochet), then per
  solid hit Boom->TryBulletHit, then the existing target logic, then Destruction->ApplyBulletHit (continue the bullet on
  bPerforated). Key H calls ResetAll / Boom->Reset / Water->Reset. SUBSTRATE implements ApplyBlast.
- BOOM calls Destruction->ApplyBlast and Water->AddDisturbance / RegisterFloater. LAKE floats what is registered;
  SUBSTRATE registers its debris with Water->RegisterFloater.
- Lake placement: "middle of the map" = mid-range between the shooting position and the far targets. It must be clearly
  visible from the bench, and must not drown any target stand, structure or the shooter's path (move the lake, not the
  targets; targets are visible across it). The lake needs a real basin with a shoreline (terrain edit), not a plane on
  flat ground. Vegetation / grass / clutter inside the basin must not poke through.
- Terrain/map content: the user's game is running and holds the maps open, and Content is shared through the junction.
  LAKE must NOT modify existing assets under the real Content. Develop against a PRIVATE FULL COPY of Content in its
  shadow (no junction), and deliver an idempotent apply script the LEAD runs on the real project after the game is
  closed, with a backup step for every asset it changes.
- Realism: explosive targets are binary-exploding-target style (Tannerite: only a high-velocity rifle impact
  detonates it; 9 mm just punches a hole). Fuel / gas containers do not explode from ordinary hits (leak / vent).
  Watermelons: pistol = through-and-through holes, cracks, juice; rifle = hydrostatic burst; .50 = obliterated.
  Red flesh, rind, seeds, chunks as physics bodies, juice decals.

## Heavy processes
Memory is limited (the user's game is running and holds ~7 GB; this machine has crashed from memory exhaustion before).
Run EVERY UnrealEditor / UnrealEditor-Cmd launch (not builds) through
  ~/.cache/ue_destruction/heavy.sh <timeout_s> cmd.exe /c <your.bat>
(one at a time across all agents, waits for >= 8 GB free). Keep runs short and do not hold the lock while idle.
Offscreen runs also take GPU from the user's game: prefer -nullrhi when you do not need pixels.
Keep a STATUS.md in ~/.cache/ue_destruction/<area>/ as a checkpoint (usage limits may cut agents off): what is done,
what is verified, what is next. Put scratch files there too (not /tmp).
Shadow builds: ~/.cache/ue_destruction/shadow_build.sh <area> (serialized across agents).

## Gameplay facts
Guns (ids): p17 = 9x19 pistol, ar15 = 5.56, m700 = .308 bolt, m82 = .50 BMG. Mass / diameter / speed come from
UBallisticsSubsystem::FindGun / FindCaliber (see Weapon/BRShotSubsystem.cpp Finish()). Range: bench at the origin area,
targets downrange along +X (UE) at 7 m ... 2000 m (ue_scripts/range/dump/targets.json, Godot coords: -z = downrange).
Levels streamed into Range_Main: Range_Terrain (landscapes, light, PPV, ToD), Range_Structures (structures, props,
targets), Range_Detail (ISM), Range_Veg (trees / shrubs HISM; currently IGNORED by bullet traces), Range_Clutter (HISM,
collision OFF), Range_W3Hero (Nanite boulders). In -game the sublevels arrive ~frame 60.
Board history of the earlier agents (useful gotchas): ~/.cache/ue_migration/BOARD.md.

## Shared conventions
- Actor tags: BOOM's melons "BRMelon", explosives "BRExplosive"; LAKE's water actor(s) "BRLake". Destruction skips
  actors tagged BRMelon / BRExplosive (Boom handles them first).
- SUBSTRATE adds a console command `br.Fire <gun> <fromX> <fromY> <fromZ> <toX> <toY> <toZ>` (world cm, aims the bore at
  the point, fires through UBRShotSubsystem::Fire, the real path) so everyone can script shots with -ExecCmds.
- The user's game is UnrealEditor.exe (PID 25548 at launch). NEVER `taskkill /IM UnrealEditor.exe` or kill any UE
  process you did not start; kill only by your own PID. Never bring a window to the user's desktop, never play sound.
- New content only in new folders: /Game/BRDestruction/** (SUBSTRATE / OPS / FXTEST), /Game/BRBoom/**, /Game/BRWater/**.

## DATA-DRIVEN CORE (user, same day — BINDING for every area)
User: "abstract those parts away so eventually it can be very quick to modify the game ... 'spawn in another red metal
sphere or spawn in a dragon' shouldn't become complete rewrites."
LEAD added Source/BallisticRangeUE/Data/ (read the headers, they document the formats):
- BRGameData.h: JSON registry under Config/BRData/ (hot-reloaded in the running game ~1 s after a file changes).
  Materials/*.json merged per id: base.json LEAD (archetype, density, strength, thicknessCm, interiorColor, look),
  classify.json SUBSTRATE, penetration.json OPS, fx.json FXTEST; other areas add their own file (boom.json, water.json…).
  FBRDestHit::MaterialId carries the material; resolve with BRData::ResolveMaterial(Id, Archetype).
- BRBehaviour.h: UBRBehaviour components (OnBulletHit / OnBlast / OnReset / Configure(json)) registered by name with
  BR_REGISTER_BEHAVIOUR("name", UClass); BR_REGISTER_GENERATOR("name", fn) for procedural meshes; BRBlast::Peak.
- BRSpawnSubsystem.h: spawnable specs (Spawnables/**.json, "extends" inheritance), Layout/*.json placements spawned
  when the levels are in and on reset, Attach/*.json behaviours for existing level actors, DispatchBulletHit /
  DispatchBlast, console br.Spawn / br.Despawn / br.Respawn / br.Reload / br.List, and the live inbox
  (Saved/BRLive/inbox.txt; from WSL: ~/tools/bin/br-live [--project <dir>] "<console command>").
Rules:
1. Tunable numbers (thresholds, sizes, colours, densities, FX counts, wave params…) go in Config/BRData JSON, read at
   use time (or cached per BRData::Version()), not as C++ constants. Keep sane code defaults when a key is missing.
2. A new kind of object = a spawnable JSON using existing behaviours / generators. Object-specific logic = a behaviour.
   Do not write one-off spawn code or hard-coded object lists in a subsystem.
3. Shot pipeline: per segment Water->TestBulletSegment; per solid hit Spawn->DispatchBulletHit (behaviours) BEFORE
   targets / generic destruction. Classification order: actor tag "BRMat=<id>" (spawned / attached), then
   BRData::ClassifyByNames (classify.json keywords), then fallbacks. Actors tagged BRNoDestruct skip generic damage.
4. Every area keeps its own JSON files; never edit another area's file. LEAD owns base.json, Spawnables/basic.json.

## ADDENDUM: in-game "ask Claude" console + Lua scripting (user, same day) — area ASK
User: an in-game console connected to Claude for natural-language requests that change the running game; generated
logic must run without restarts. Decisions (user): Claude Code bridge on the user's Claude Code MAX PLAN login —
headless `claude -p`, NO API key, never the Anthropic API; embedded Lua scripting for generated logic; built now in
parallel with the other areas.
- ASK owns: Source/BallisticRangeUE/Script/** (Lua runtime, bindings, UBRScriptBehaviour "script"),
  Source/BallisticRangeUE/Ask/** (in-game chat UI + ask plumbing), Lua sources (ThirdParty inside Script/ or a
  separate module), Config/BRData/Scripts/** + Config/BRData/ask.json, ~/tools/bin/br-ask-bridge (+ helpers),
  ~/.cache/ue_destruction/ask/. May add Build.cs lines marked `// ASK` (module deps / Lua defines) — nothing else there.
  Must NOT edit Weapon/** (HUD / input): use its own Slate widget + input preprocessor.
- Max plan only: the bridge must unset ANTHROPIC_API_KEY / ANTHROPIC_AUTH_TOKEN / ANTHROPIC_BASE_URL /
  CLAUDE_CODE_USE_BEDROCK / CLAUDE_CODE_USE_VERTEX (and any apiKeyHelper) before running claude, must not use any
  mode that bypasses the OAuth login, and must verify at startup (stream-json init message / auth status) that the
  subscription login is in use — refuse and say so in game otherwise.
- Safety: never --dangerously-skip-permissions. The bridge's claude may write only Config/BRData/** (data + Lua) and
  run ~/tools/bin/br-live (+ read the project / logs / screenshots). C++ edits + rebuild are a later opt-in mode, off.
  Lua is sandboxed: game API only (no io / os / package / debug / loadlib / dofile), instruction-count and memory
  limits, errors reported back, a bad script can never crash the game.

# WAVE 2 (2026-11-26 evening) — "most advanced destruction", REAL-TIME CUTTING, phases 0-7
User: destruction is visible but "still not good enough"; asked for research on the most advanced methods, then:
"I want you to do realtime cutting ... we have no restriction" (single-player, offline, RTX 4090 laptop) and chose
to build phases 0-7 of the research plan now. READ FIRST: /home/confido_employee/reports/Advanced game destruction
methods.md (the plan is its last section; sources in /home/confido_employee/research_notes/Advanced game destruction
methods/). Pre-fracture only as an optional complement, never instead of runtime cutting.
Measured baseline (user's own session + real-project harness): median ~9 ms per hit, 10-20 % of hits > 30 ms, peaks
80-100 ms; merged meshes (P_WindFlags_000 = all flag poles in one mesh) ~30 ms per hit; 1 kg blast ~100 ms stall;
cut edges read "too clean / CG".

## Areas (exclusive ownership; ADD-only on LEAD headers where stated)
- PIPE  (phases 0+1, integrator): Destruction/BRDestructionSubsystem*.{h,cpp}, BRDestructionClassify.cpp,
  Weapon/BRShotSubsystem.*, Weapon/BRWeaponCharacter.* (only if needed), Config/BRData/destruction.json, classify.json.
  Async cut pipeline (snapshot -> worker -> time-sliced apply, deferred / async collision, hit coalescing + version
  checks, pending-carve list so rapid fire passes through fresh holes, per-member splitting of merged meshes at
  conversion, pre-conversion / pooling, blast fan-out with a rigid-body cap), stat scopes for every hit stage, and
  the INTEGRATION of BRStress / BRPlastic / BRDamageSurface / BRMeshOps::SplitAtPlane / TearAt into the hit path
  (sag = breakable physics constraints).
- QA    (phase 0 benchmark + realism review): Destruction/BRDestructionTest*.{h,cpp}, ue_scripts/destruction_fxtest/**,
  ue_scripts/destruction_bench/**. Deterministic replayable benchmark (fixed shot list incl. the flag-pole mesh,
  bursts, a 1 kg blast) reporting per-hit game-thread p50/p90/p99 + worst frame; regression suites; reference photo
  set; side-by-side review sheets; findings on the board.
- SURFACE (phase 2): Destruction/BRDamageSurface*.cpp (+ADD to .h), new content /Game/BRDestruction/Surface/**,
  Config/BRData/surface.json. Damaged halos / bands around cuts, interior triplanar cut-face materials, depth decals
  (POM + pixel depth offset on the nearest N), see-through holes on thin panels. Takes over impact decals from
  BRDestFx (coordinate with VFX on the board).
- VFX   (phase 3): Destruction/BRDestructionFx.cpp, Weapon/BRFxSubsystem.*, Config/BRData/Materials/fx.json,
  new content /Game/BRDestruction/VFX/**. Debris + dust tiers (GPU), one destruction profile per material.
- MATERIALS (phases 4+6): Destruction/BRMeshOps*.{h,cpp} incl. the new BRMeshOpsBreak.cpp (SplitAtPlane / TearAt,
  declared by LEAD in BRMeshOps.h), Config/BRData/Materials/penetration.json. Physics-calibrated glass + metal
  patterns, grain-aware wood, aggregate concrete; everything on FMaterialParams worker-thread safe.
- STRESS (phase 5): Destruction/BRStress*.cpp (+ADD to BRStress.h), Config/BRData/stress.json.
- PLASTIC (phase 7): Destruction/BRPlastic*.cpp (+ADD to BRPlastic.h), Config/BRData/plastic.json.
- LEAD: Data/**, the WAVE 2 headers (BRStress.h, BRPlastic.h, BRDamageSurface.h, the WAVE 2 block of BRMeshOps.h),
  Build.cs, .uproject, this file; finished areas Boom/**, Water/**, Script/**, Ask/** (request changes on the board).

## Rules (in addition to everything above)
- The user is PLAYING the real game while you work: build / run only your shadow (shadow_build.sh <area>), never
  save existing assets in the real Content (they are loaded by the user's game); new content only in your new folder;
  any edit to existing assets goes into an apply script the LEAD runs later (back up, hash-check, like apply_lake.sh).
- heavy.sh is the only way to start UE processes (memory: the user's game uses ~7 GB). Prefer -nullrhi /
  automation tests when no pixels are needed. Its timeout does not kill Windows processes: stop yours by PID.
- Library code (BRStress / BRPlastic / BRMeshOps with FMaterialParams / BRDamageSurface's pure helpers) must be
  worker-thread safe: no UObject, no registry, no UE_LOG floods; resolve params on the game thread.
- Targets for the whole wave (report, phase 1 exit criteria): <= ~2 ms game-thread work per hit at p99; geometry
  visible within 3 frames; no frame > 25 ms during a 1 kg blast; 44 ballistics reference checks still pass, also
  under 10-round bursts. Every area keeps its own cost inside that (measure with QA's benchmark).
- Status / scratch: ~/.cache/ue_destruction/wave2/<area>/STATUS.md (checkpoint; usage limits will cut agents off).
  Board: ~/.cache/ue_destruction/BOARD.md (prefix your notes with "W2 <AREA>").
- BODY (added 2026-11-26 ~20:40; user: "the hand gripping the gun looks weird and unnatural fix that, and also the
  shadow only seems to render the hands, the whole body shadow isn't appearing"): Weapon/BRArmsComponent.*,
  Weapon/BRViewmodelComponent.*, Weapon/BRWeaponTypes.* (framing / grip tables), Weapon/BRWeaponCharacter.* (moved
  from PIPE: PIPE requests changes there on the board), new Weapon/BRBody*.{h,cpp}, content /Game/Characters/**
  (engine template mannequin copied in) + /Game/BRBody/**, blender/arms_hero/**, C:\Users\confido_employee\ue_assets_arms\.
  Existing /Game/BRWeapons/** assets: edits only via an apply script (every agent's test game loads them).

# WAVE 3 (2026-11-27) — INFINITE DESTRUCTION: every object and every piece breaks again; terrain digs
User: "When I shoot the watermelon, it breaks, but when I shoot the broken part, they don't break again. I want every
object in the game to have dynamic destructible parts" + "every object in the game should have this infinite
destructible property" + "it is OK if FPS and quality drop to medium and 30 FPS". User decisions: REAL terrain
deformation; pieces stay until the budget forces them out (smallest / oldest / farthest / out-of-view first, turned to
DUST, never silently vanishing).
READ FIRST: the approved plan ~/.claude/plans/keen-meandering-hamming-of-cf6ede83-ba9d-496a-926b-62132e60997d.md
(context, why pieces are terminal today with file:line, performance budget, per-area scope, verification).

## Definition of done (binding)
- Every piece produced by any break (generic fragments, melon shells / flesh chunks, explosive jar shards, stand boards,
  soil clumps, tree branches, paper shreds ...) is HITTABLE by bullets (blocks ECC_Visibility) and BREAKS AGAIN, recursively,
  down to its material's frag.dustCm; below frag.promoteCm a hit pulverizes it (dust / crumbs FX) or, for metals / rubber
  (frag.pulverize false), dents / pushes it. No terminal debris type may remain.
- Every object family on the map has real destruction: terrain + berms dig, trees lose branches / are felled, AR500 plates
  crater / dent (perforate only when the penetration model says so), paper targets tear, chain-link wire gets cut, clutter
  >= 1 cm is hittable, structures collapse (shed roof falls when its posts are cut), no "mesh unchanged" triangle cap.
- Performance floor: 30 FPS at Medium (the governor may step Cinematic -> Medium, never below; then budgets shrink).

## Areas (exclusive ownership; LEAD headers ADD-only)
- CORE: Destruction/BRDestructionSubsystem*.{h,cpp} incl. the new BRDestructionSubsystem_Fragments.cpp (replace LEAD's
  stubs), BRDestructionClassify.cpp, Weapon/BRShotSubsystem.*, Config/BRData/destruction.json + Materials/classify.json.
  Order: (1) stable record handles + active lists as a PURE refactor (no behaviour change, verified by BR.* tests + bench
  before going on), (2) lazy promotion of fragments (PromoteDebris; bullets + blasts), hibernation, (3) dustCm / promoteCm
  / pulverize, mass update after splits, unified piece budget + eviction-to-dust, (4) triangle cap -> BRMeshOps::Decimate,
  (5) the public fragment API (RegisterFragment latent / SpawnFragment / IsFragment / OnFragmentReplaced), (6) the hooks
  requested by the other areas (below). Integrator of the wave.
- MATS: Destruction/BRMeshOps*.{h,cpp} (ADD to BRMeshOps.h; implement the WAVE 3 block: Decimate in the new
  BRMeshOpsDecimate.cpp), new BRMeshOpsPulp.cpp (soft / organic "pulp" response: hole -> split 2-3 -> burst into chunks
  -> pulp to particles, energy tiers like Boom's burst_fruit), the Soil crater / dig generator for soil MESHES (berms),
  Config/BRData/Materials/penetration.json and the new Materials/frag.json (frag.* for every material).
- BOOM: Boom/**, Config/BRData/boom.json, Materials/boom.json (add melon_rind / melon_flesh), Spawnables/boom/**. Melon
  shells (BuildShells -> FDynamicMesh3 via FBuilder::ToDynamicMesh), flesh chunks, charge shards, stand boards -> bodies
  that block ECC_Visibility + RegisterFragment (latent); TryBulletHit must not claim registered fragments; FX follow
  OnFragmentReplaced; jar shells after detonation and stand stubs hittable.
- TERRAIN: new TerrainDig/** (UBRTerrainDigSubsystem, declared by LEAD), Config/BRData/terrain.json, Materials/terrain.json
  (soil_clump ...), new content /Game/BRTerrain/**, scripts C:\Users\confido_employee\ue_scripts\terrain_dig\**. Spike
  first (S1 Chaos heightfield hole swap from game code, S2 masked landscape + hole-mask RT GPU cost at Medium, S3 one
  patch under 200 rounds + 5 blasts, S4 look match), then deformable patches. Existing landscape / material assets:
  develop against a PRIVATE FULL Content copy in your shadow (7.7 GB, no junction) and deliver an idempotent apply script
  with backups (like ue_scripts/lake/apply_lake.sh) that LEAD runs when the user's game is closed. The old Terrain/**
  editor libraries (RangeTerrainEditorLibrary, RangeEnv2Library, RangeVegLibrary) are LEAD's: read, do not edit.
- COVERAGE: new Destruction/BRCoverage*.{h,cpp} (tree / plate / paper / wire / clutter policies as pure or game-thread
  helpers), Destruction/BRStress*.cpp (+ADD to BRStress.h), Config/BRData/stress.json, new Config/BRData/coverage.json.
  Trees (branch snap, trunk sever + fall), AR500 cratering / dents (+perforation per the penetration model, swing and
  scoring kept), paper tearing, chain-link wire cuts (probabilistic interception by wire coverage), clutter >= 1 cm
  hittable, multi-part STRESS assemblies (shed, gun table, marker post + board; shed posts get a structural model).
- QA: Perf/** (UBRPerfGovernor, declared by LEAD), Config/BRData/perf.json, Destruction/BRDestructionTest*.{h,cpp},
  ue_scripts/destruction_bench/**, ue_scripts/destruction_fxtest/**. Governor + new bench scenarios (recursion >= 5
  generations on melon / concrete / pine / glass / drum, sustained 600 rounds + 3 blasts, terrain, coverage, 10-min soak)
  + realism review with screenshots.
- LEAD: Data/**, BRDestructionTypes.h, BRDestructionFx.h, the WAVE 3 declarations (fragment API block of
  BRDestructionSubsystem.h, WAVE 3 block of BRMeshOps.h, TerrainDig/BRTerrainDigSubsystem.h, Perf/BRPerfGovernor.h),
  Build.cs, .uproject, this file; finished areas Water/**, Script/**, Ask/**, Weapon/** except BRShotSubsystem.

## Hooks into CORE's files (the only shared-file protocol)
CORE's files change heavily during its refactor, so nobody else edits them. An area that needs a call from the hit / blast
/ classify / trace path writes the exact hook (where, what, why, a tested diff against CORE's current file) to
~/.cache/ue_destruction/wave3/<area>/HOOKS.md and notes it on the board; CORE applies hooks after its step 2 (earlier if
trivial) and answers on the board. To test before that, apply your hook in YOUR SHADOW ONLY. Known hooks: TERRAIN
(soil hits on landscapes / patches -> UBRTerrainDigSubsystem::OnSoilHit, blasts near ground -> OnBlast, key H -> ResetAll,
traces through landscape holes), COVERAGE (Foliage no longer local-only + tree policy, target-plate path, pass-through
wire interception in BRShotSubsystem, PrepareWorld clutter collision >= 1 cm, STRESS Parts at Pipe.cpp ~245-281), QA
(BudgetDebris / caps read UBRPerfGovernor::GetBudgetScale()).

## Rules (in addition to everything above; WAVE 2 rules still apply)
- The user's game is RUNNING (UnrealEditor.exe PID 14728 at wave start): shadows only (shadow_build.sh <area>), never
  build the real tree, never save existing assets in the real Content, never kill a process you did not start.
- Every new UDynamicMeshComponent: UBRDestructionSubsystem::SetupDrawPath(C, bFrequentUpdates) BEFORE RegisterComponent
  (cached static draw + rigid VSM caching; LEAD measured the effect at wave start, br.dest.StaticDraw 0/1 for A/B).
- Data keys (read at use time, sane code defaults): frag.dustCm, frag.promoteCm, frag.crushJPerKg, frag.pulverize per
  material (Materials/frag.json, MATS). Budgets in destruction.json (CORE): awake bodies 250, live pieces 1500, active
  promoted records 200, VFX 4000; terrain patches 64 (terrain.json). All scaled by the governor at the Medium floor.
- Performance (per area, measured with QA's bench, Medium and Cinematic): no new per-hit game-thread cost above wave 2's
  (p50 ~2.5 ms, p99 ~17 ms); sustained fire keeps FPS 1 % low >= 30 with the governor never below Medium; no frame > 50 ms
  except blast frames. Heavy work on workers; game-thread work time-sliced.
- Status / scratch: ~/.cache/ue_destruction/wave3/<area>/STATUS.md (checkpoint; usage limits will cut agents off).
  Board: ~/.cache/ue_destruction/BOARD.md (prefix "W3 <AREA>"). Source backup of the wave start:
  ~/backups/BallisticRangeUE-src-2026-11-27-wave3-start.tgz. Baseline bench tags: w3_base (wave-2 code), w3_staticdraw.

# WAVE 4 (2026-11-27 evening) — HUMAN TARGETS: realistic bodies, wound ballistics, blood physics, gore
User: "also lets add in some human targets with advanced gore, blood physics". Decisions: REALISTIC GENERATED HUMANS
(fictional adults generated with CC0 tools - never a scan / likeness of a real person; the Sydney* / SydneyScan content was
deleted 2026-11-29 at the user's request); "custom realistic body physics - research online the best. I want accurate blood
splatter from gun wounds, bending, movement when hit, and probability that the hit would kill instantly, and have accurate
blood loss"; FULL calibre-realistic gore (entry/exit wounds, cavity damage, spray / spatter / pooling / bleeding, limb
severing and head destruction at high energy; severed parts and gore chunks are destructible fragments like everything
else - wave 3's infinite-destruction rule applies).
Research report (LEAD, in progress): /home/confido_employee/reports/ (title "Realistic gunshot wound simulation" or
similar) - the code areas start from it.

## Areas
- HUMANASSET: the bodies. New content ONLY under /Game/BRHuman/** (never edit existing assets), scripts
  C:\Users\confido_employee\ue_scripts\human\**, sources C:\Users\confido_employee\ue_assets_human\**, status
  ~/.cache/ue_destruction/wave4/humanasset/. Spec below.
- (after the research) WOUND (anatomy hit model, tissue ballistics, incapacitation, blood-loss physiology, dismemberment),
  BLOOD (blood particle / spatter / pooling / bleeding physics + rendering), BODYPHYS (hit reactions, physical animation,
  ragdoll, collapse). New code under Source/BallisticRangeUE/Human/**, data Config/BRData/human*.json.

## HUMANASSET spec (binding for the code areas)
- 6 variants minimum: male and female, different builds / ages (adults 20-60) / skin tones, clothing sets (casual, work,
  tactical-range), hair. Realistic skin (UE Subsurface Profile), eyes, teeth / mouth interior.
- Skeleton: UE5-mannequin-compatible (same bone names / hierarchy as /Game/Characters/Mannequins SK_Mannequin, or a
  shared skeleton + IK Retargeter) so the template animations (idle etc.) drive it. LODs.
- UV0 of the BODY (skin) must be a single non-overlapping atlas (wounds are painted into render targets in UV0 space);
  clothing has its own non-overlapping UV0.
- Materials expose (material parameters, names fixed): texture params "WoundMask" and "BloodMask" (render targets
  owned by WOUND / BLOOD at runtime; channel meanings defined by WOUND/BLOOD later; default = black textures), scalar
  "Wetness". Clothing materials the same ("WoundMask" = holes / torn fabric, "BloodMask" = soaked blood).
- Interior / cut-face materials (cut caps, wound channels, dismemberment stumps): skin+fat+muscle layered flesh, cortical
  bone + marrow, generic organ tissue; triplanar, no UV dependence.
- Physics asset per body: bodies per major bone with segment masses from published anthropometric tables (de Leva 1996 /
  Dempster), anatomical joint limits, collision for the bullet trace (ECC_Visibility block, query+physics).

## WAVE 4 code areas (research done: /home/confido_employee/reports/Realistic gunshot wound simulation.md - READ IT; its
## last section "Seven phases" is the plan, its tables are the acceptance targets)
Shared, LEAD-written (ADD-only, board note): Human/BRHumanTypes.h (FBRWoundEvent, FBRWoundSegment, FBRBleed, FBRVitals,
delegates), Human/BRHumanTarget.{h,cpp} (actor: skin Body + Leader-Pose sections from Config/BRData/Human/variants.json,
area components created from Human/human.json "components" by class name, Vitals, OnWound / OnIncap / OnDeath / OnSever,
WorldToRefPose / RefPoseToWorld / NearestBone; ownership passes to BODYPHYS), spawner "shape.type": "class" +
IBRSpawnConfigurable (Data/BRSpawnSubsystem.h). Key H respawns spawned actors (a fresh target). Areas never include each
other's headers: they talk through ABRHumanTarget (vitals, delegates, helpers).
Hit flow: UBRShotSubsystem -> UBRSpawnSubsystem::DispatchBulletHit -> behaviour "human" (WOUND) on the target ->
FBRHitResponse (bPerforated + exit point / dir / speed: the bullet continues through) ; blasts -> behaviour OnBlast.
Human targets carry "destructible": false (BRNoDestruct: generic destruction never touches them).
- WOUND (phases 1+2): Human/BRWound*.{h,cpp} (UBRWoundComponent + the "human" behaviour), Human/BRVitals*.{h,cpp}
  (UBRVitalsComponent: physiology), Config/BRData/Human/{tissues,anatomy,cartridges,physiology}.json. Anatomy hit map,
  tissue dE/dx integrator (neck / yaw / fragmentation / bone strike, calibrated to the report's gelatin anchors), wound
  channel + bleeds, pressure-driven leak model + baroreflex + ATLS classes + consciousness, the four-clock incapacitation
  sampler (CNS / circulatory oxygen reserve / hypovolemia / psychological), multi-hit combination, blast injury.
- BODYPHYS (phase 3): Human/BRHumanTarget.{h,cpp} (from LEAD), Human/BRBodyPhys*.{h,cpp} (UBRBodyPhysComponent),
  Config/BRData/Human/reactions.json. Physics Control powered ragdoll (plugin enabled, Build.cs dep added), real bullet
  momentum, local tone drop, startle 70-120 ms, protective response, structural give-way, CNS flaccid collapse,
  circulatory collapse keyed to vitals (fall 0.67-1.0 s, never < 0.5 s), idle animation drive.
- BLOOD (phases 4+5): Human/BRBlood*.{h,cpp} (UBRBloodComponent per target + a world blood subsystem), content
  /Game/BRHuman/Blood/** (+ takes ownership of HUMANASSET's wound / blood material functions), Config/BRData/Human/blood.json.
  Two-population spatter (back ~24 m/s, forward ~47 m/s) with drag + cloud factor, Weber-gated stain shapes, CPU-collision
  decal emitter + world blood render target, arterial emitter driven by HR / MAP, external bleeding volume = vitals
  ExternalBleedMlMin exactly, pools (15-30 min spread) + drying / HbO2 colour ageing, per-character wound + blood masks via
  bind-pose position maps (R wound depth, G bruise / abrasion, B blood wetness, A burn / stipple), layered tissue material
  (<= 12 texture samples), clothing holes + soak / wicking, entry / exit wound plugs, drips read from the mask.
- GORE (phase 6, starts when HUMANASSET's modular sections + caps exist): Human/BRGore*.{h,cpp}, gore.json, /Game/BRHuman/Gore/**.
  Energy-gated severing at the authored sever points, limb physics, severed parts handed to the destruction pipeline as
  flesh / bone fragments (UBRDestructionSubsystem::RegisterFragment / SpawnFragment: infinite destructibility applies),
  gore level setting (Human/human.json goreLevel).
- QA (phase 7, wave-3 QA continues): human benches + soak + realism review against the report's anchors.
Rules: everything in CONTRACT.md + ~/.cache/ue_destruction/wave3/BRIEF_COMMON.md applies (shadows, heavy.sh with
-Multiprocess, never the real tree build, STATUS.md in ~/.cache/ue_destruction/wave4/<area>/, board prefix "W4 <AREA>").
Every number from the report goes into the Human/*.json data with its source; values the literature lacks are labelled
"(design)" and bounded as the report says (orifice leak capped by vessel baseline flow; tone ramps inside the fall window).

# WAVE 6 (2026-11-28) — GAME: menu, range modes, loadout, polish (user: "Add a proper game menu, shooting range modes, humans, selectable guns, and whatever polishes needed to make it more playable a simulator game")

Three Sonnet agents in parallel with WAVE 5 (FLOAT, MOTION, BLOODFX, LOOK). The common brief is ~/.cache/ue_destruction/wave5/BRIEF_COMMON.md (same rules). Status: ~/.cache/ue_destruction/wave6/<ui|modes|armory>/STATUS.md; board prefix "W6 <AREA>".

## Interfaces (LEAD headers, ADD-only; stubs compile, each owner replaces its stub .cpp)
- `Game/BRGameTypes.h`: FBRModeOption, FBRModeInfo, FBRHudLine, FBRModeResult, FBRGunInfo, FBRLoadoutSlot, FBRLoadout, FBRSettings.
- `Game/BRModeSubsystem.h` (MODES): modes list / start / restart / end, HUD lines, centre prompt, human setup options, HandleKey, OnModeFinished / OnModeChanged.
- `Game/BRLoadoutSubsystem.h` (ARMORY): gun catalogue, loadout get / set / apply, OnLoadoutChanged.
- `UI/BRGameFlowSubsystem.h` (UI): screens (Main, Modes, Loadout, Humans, Settings, Controls, Pause, Results), ShowResults, Toast; UBRSettingsSubsystem (settings get / set / persist, OnSettingsChanged).
- `Weapon/BRShotSubsystem.h`: OnShotFired(FBRShotRequest) and OnShotFinished(FBRShotOutcome: card, gun, times, hit actor / component / bone, range-target id, perforated actors). LEAD wired the broadcasts; ARMORY owns the file from now on and must keep them firing.

## Ownership
- **UI**:
  - `UI/**`: Slate menus and the game HUD overlay (mode panel, centre prompt, toasts, FPS), with input mode / cursor / pause handling.
  - The main-menu fly-by camera.
  - `Config/BRData/ui.json`.
  - Minimal Esc-precedence edits in `Ask/**`: the chat keeps Esc while it is open.
- **MODES**:
  - `Game/BRModeSubsystem.cpp`, `Game/Modes/**`, `Weapon/BRRangeTargets.{h,cpp}`.
  - `Config/BRData/Modes/**`, `Config/BRData/Layout/humans.json`.
  - Mode sounds and assets in `/Game/BRGame/**`.
  - Scores in `Saved/BRData/scores.json`.
- **ARMORY**:
  - `Weapon/**` except `BRRangeTargets.*`, plus `Game/BRLoadoutSubsystem.cpp` and `Ballistics/**`.
  - `Config/BRData/body.json`, `Config/BRData/Guns/**`.
  - New gun assets in `/Game/Guns/**`.
  - One minimal, documented edit where WOUND picks the cartridge for a hit: use the shot's ammo id when one is set.
- **Still WAVE 5's:** `Human/**`, `Destruction/**`, `Boom/**`, `TerrainDig/**`.
- **LEAD:** `Data/**`, `Game/BRGameTypes.h`, `Build.cs`, `.uproject`, the Default*.ini files.

## Binding rules
- **Automation must not see the menu.** When the command line contains -BRScript, -BRDestTest, -BRLab, -nullrhi, -unattended, -BRNoMenu or -ExecCmds, the game starts straight into play: no menu, with Free Range or the current behaviour. Every agent's tests and benches depend on this.
- **Esc behaviour:** Esc opens Pause while playing and goes back one screen inside a menu. While the Shift+C chat is open, the chat keeps Esc.
- **Free Range** keeps today's sandbox: layout humans, melons, explosives, every key, and key H resets the range.
- **Fiction and realism rules from waves 4 and 5 still apply.** Human targets are generated fictional adults.

# WAVE 7 (2026-11-28) — MELEE (katana) + human cutting / innards + THIRD-PERSON (user: "Add complete melee mechanics as well, first weapon is a katana, add detailed cutting mechanics, gore, accurate human innards when cutting." + "add third person mode")

Three Sonnet agents. Common brief: ~/.cache/ue_destruction/wave5/BRIEF_COMMON.md. Status: ~/.cache/ue_destruction/wave7/<melee|slice|tps>/STATUS.md. Board prefix: "W7 <AREA>".

## Interfaces (LEAD headers; ADD-only; LEAD stubs compile)
- `Weapon/BRCharacterExtension.h`: UBRCharacterExtension components on the player.
  - Input goes to them first: HandleKey / HandlePrimary / HandleSecondary / HandleLook / GetMoveScale.
  - OwnsHands / OwnsCamera.
  - The character creates them from body.json "extensions". W6 ARMORY wires this into ABRWeaponCharacter.
  - Key 5 and F5 are reserved for extensions.
- `Melee/BRMeleeTypes.h`: FBRBladeCut (contact point, edge, motion, plane, speed, energy, effective mass, edge alignment / sharpness / geometry, thrust) and FBRBladeCutResult (cut, severed, stuck, deflected, depth, energy used, stopped by).
- `UBRDestructionSubsystem::ApplyBladeCut(Comp, Cut, Out)`.
  - Declared in BRDestructionSubsystem.h.
  - IMPLEMENTED by W7 MELEE in the NEW file `Destruction/BRDestructionSubsystem_Blade.cpp` (member function; it may use CORE internals read-only).
  - W5 FLOAT still owns every other Destruction file. Ask FLOAT on the board for anything inside them.
- `UBRWoundComponent::ComputeBladeWound(Cut, HitBone, Out)`.
  - Declared in BRWoundComponent.h.
  - IMPLEMENTED by W7 SLICE in the NEW file `Human/BRWoundBlade.cpp`: an incised / stab wound through WOUND's anatomy; publish it with Apply(Out).

## Ownership
- **MELEE**:
  - `Melee/**` (except `BRMeleeTypes.h`, LEAD's) and `Destruction/BRDestructionSubsystem_Blade.cpp`.
  - `Config/BRData/Melee/**`, the katana assets in `/Game/Melee/**`.
  - Tameshigiri targets as spawnables in `Config/BRData/Spawnables/melee/**`.
  - It adds "BRMeleeComponent" to body.json "extensions" (one-line edit; ARMORY owns the file and is told).
- **SLICE**:
  - `Human/BRSlice*.{h,cpp}` (new), `Human/BRWoundBlade.cpp`.
  - `/Game/BRHuman/Slice/**`, `Config/BRData/Human/slice.json`.
  - It adds its component to `Config/BRData/Human/human.json` (LEAD data; one entry, ADD-only).
  - It uses BLOODFX's blood API, GORE's sever events and LOOK's meshes as they are: read-only, with requests on the board.
- **TPS**:
  - `Weapon/BRThirdPerson*.{h,cpp}` (new) and `Weapon/BRBody.{h,cpp}` (moved from ARMORY).
  - `Config/BRData/thirdperson.json`.
  - It adds "BRThirdPersonComponent" to body.json "extensions".

## Rules
- Melee dispatch on a blade contact:
  1. the actor has UBRSliceComponent → its cut API;
  2. else `UBRDestructionSubsystem::ApplyBladeCut`;
  3. else deflect (sparks / sound by material).
- Everything stays physically grounded:
  - cut depth from the edge energy vs the material's cutting resistance (J/cm²) × edge alignment × sharpness;
  - bone and wood can stop the blade;
  - cite the sources.
- Human innards are anatomically accurate (WOUND's anatomy model and the research report) and generated fictional bodies only.

# WAVE 13 (2026-12-05): CAMPAIGN "MANDATE"
See Source/BallisticRangeUE/Campaign/CAMPAIGN_CONTRACT.md (headers, ownership, binding rules), Config/BRData/Campaign/{STORY,SCHEMA}.md and ~/.cache/ue_destruction/wave13/BRIEF_COMMON.md.
