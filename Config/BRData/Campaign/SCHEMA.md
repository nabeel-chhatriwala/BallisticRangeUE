# Campaign data language (LEAD wave 13, 2026-12-05)

CORE implements this language in `Source/BallisticRangeUE/Campaign/Runtime/**`. MISSIONS writes it. ADD-only: CORE may add
verbs and conditions, documented here in the "Additions" section at the end. Never change the meaning of an existing one.
Unknown verbs, conditions or fields log a `BRCAMPAIGN` warning naming the file, the phase and the key. They never crash.
Every file hot-reloads at the next mission start.

```
Config/BRData/Campaign/
  campaign.json          LEAD: title, chapter order, characters, scoring defaults, endings, codex, prologue
  dialogue.json          LEAD: every story line: speaker, text, channel
  dialogue_act1.json     MISSIONS-A: extra lines / overrides for m1-m3 (same format; an id defined here REPLACES the base one)
  dialogue_act23.json    MISSIONS-B: the same for m4-m6
                         (CORE and VOICE load dialogue.json, then every dialogue_*.json except dialogue_audio.json, in name order)
  dialogue_audio.json    VOICE (generated, never hand-edited): id -> asset, dur, vis, env
  hostile.json           HOSTILE: timings, accuracy and damage per weapon and difficulty; prop meshes
  missions/<id>.json     MISSIONS-A (m1..m3), MISSIONS-B (m4..m6)
Config/BRData/Spawnables/campaign/*.json   MISSIONS: props (podium, barriers, crates, evidence locker, vehicles...)
Saved/BRData/campaign.json                 CORE: progress (never in Config)
```

## Units and positions
Distances are in **metres**, angles in **degrees** and times in **seconds**. The bench is the PlayerStart tagged "Bench",
`BRModes::Station`. Down-range is +X. A positive bearing turns right, toward +Y.

A position (`Pos`) takes one of these forms:
- `"bench"`: the shooting station.
- `{"dist": 140, "bearing": 5}`: metres from the bench along the bearing.
- `{"x": 120.0, "y": -8.5}`: world metres. World cm / 100, from the world origin.
- `{"target": "steel-300"}`: a range target's position. Ids are in Weapon/BRRangeTargets.cpp: steel-7 .. steel-2000, paper-25, paper-100.
- `{"near": "<actor>", "dx": 1.5, "dy": -2}`: offset in metres from a mission actor's spawn position, in world axes.

Optional fields on any position:
- `"z"`: metres above the ground. The default snaps to the ground.
- `"jitter"`: random radius in metres, seeded per mission attempt.

Facing (`"face"`) is one of:
- `"bench"`;
- `"player"` (the player's position at spawn time);
- `"<actor>"`;
- a number, the world yaw in degrees (0 = +X).

Map facts:
- Lake box: x 106-294 m, y -30..52 m, water level -0.45 m. The near shore is ~106 m and the far shore ~294 m.
- Near bay: steel and paper at 7, 15 and 25 m, around y -3..-6 m.
- Long-range steel: 100-2000 m, positions in BRRangeTargets.cpp.
- Scout everything else with renders: the sheds, treelines and berms.

## Mission file `missions/<id>.json`
```jsonc
{
  "id": "m4_lakeside",
  "title": "Lakeside",                          // chapter title
  "subtitle": "Counter-sniper overwatch",
  "act": 2,
  "date": "10 days before the election",
  "location": "Ridgeline Lake, east shore",
  "briefing": {
    "summary": "Paragraphs.\n\nSeparated by blank lines.",
    "objectives": ["Protect Senator Varga during her speech", "..."],
    "facts": [["Protectee", "Sen. Elena Varga"], ["Your post", "Counter-sniper, bench tower"], ["Wind", "4 m/s from 3 o'clock"]],
    "lines": ["reyes_m4_brief_01", "reyes_m4_brief_02"],   // voiced on the briefing screen (2D)
    "intel": ["cardinal_group"]                          // codex ids shown (unlocked when the briefing opens)
  },
  "variants": [ {"when": "flag:m2_witness=dead", "summary_append": "The only witness from the open day is dead."} ],
  "loadout": {"slots": [{"gun": "m700", "optic": "scope_5_25", "ammo": "308_smk175", "zero": 100}, {"gun": "p17"}], "locked": true},
  "start": {"at": "bench", "yaw": 0, "pitch": -1},
  "env": {"wind": 4.0, "windFrom": 90, "gust": 0.25, "layout": false},
  "combat": true,                       // player can be hit (UBRPlayerAgentComponent::SetCombatEnabled); default false
  "commandRadius": 250,                 // metres the verbal command carries (tower loudhailer / PA); default 40 (UBRPlayerAgentComponent::SetCommandRadius)
  "actors": { "<name>": ActorSpec, ... },
  "phases": [ Phase, ... ],             // the first phase starts when the mission starts
  "fail": [ {"when": Cond, "reason": "The protectee was hit.", "line": "reyes_fail_vip"} ],
  "score": ScoreSpec,                   // optional overrides of campaign.json "score"
  "debrief": [ {"when": Cond, "text": "After-action narrative...", "lines": ["reyes_m4_06"],
                 "headline": "AGENT HALTS RIFLE ATTACK AT LAKESIDE RALLY", "ticker": "...", "news": ["anchor_..."]} ],  // first match wins
  "unlock": ["codex_id", "..."],        // codex entries unlocked on success
  "codex": [ {"id": "...", "title": "...", "category": "Evidence", "body": "...", "unlock": "flag:x=y"} ],  // extra entries (merged with campaign.json's)
  "next": "m5_custody"                  // next mission (unlocked on success); absent = the campaign ends -> ending
}
```

### ActorSpec
```jsonc
"h1": {
  "spawn": "human_m02",            // a spawnable id (Spawnables/**). Humans: human_m01 .. human_f03h (see Spawnables/human)
  "at": Pos, "face": "bench",
  "role": "hostile",               // "civilian" | "vip" | "agent" | "suspect" | "hostile" | "none" (props: default none)
  "label": "Man in the grey jacket",  // judgment / debrief text
  "speaker": "varga",              // optional: this actor voices the character's "world" lines (lip sync)
  "group": "crowd",                // optional: for group conditions and group actions
  "auto": true,                    // spawn at mission start (default true; false = only by a "spawn" action)
  "arm": HostileSpec,              // people only: passed to UBRHostileComponent::Arm (HOSTILE owns the meaning)
  "state": "calm",                 // initial brain state: calm | alert | afraid | surrender | cower (people)
  "overrides": { }                 // passed to UBRSpawnSubsystem::Spawn (props: size, material, ...)
}
```
Every person gets a `UBRHostileComponent` (role and prop), even civilians and the VIP. CORE calls `Arm(H, arm, role, difficulty)`.
Name the actors in lower case. `player` and `vip` are reserved aliases: `vip` is the first actor whose role is "vip".

### HostileSpec ("arm"; HOSTILE defines the details and the defaults in hostile.json)
```jsonc
{
  "weapon": "pistol",        // "pistol" | "rifle" | "sniper" | "none"
  "prop": "phone",           // for unarmed people: "phone" | "camera_long" | "radio" | "wallet" | "tool" | "none"
  "carry": "concealed",      // "concealed" | "holstered" | "low_ready" | "slung" | "aimed"
  "target": "player",        // "player" | "<actor name>" (e.g. "vip")
  "behaviour": "attack",     // "attack" | "standdown" (complies when commanded / aimed at, by chance) | "passive" | "flee"
  "trigger": "auto",         // "auto": runs telegraph -> draw by itself after "delay"; "manual": waits for {"threat": name}
  "delay": [2, 5],           // auto: seconds after spawn (or after the phase that spawned it) before the telegraph
  "telegraph": [0.8, 2.0],   // pre-attack cues duration
  "standdown": 0.0,          // 0..1 chance per command / per 2 s aimed at, to stand down (suspects)
  "stance": "stand",         // "stand" | "kneel" | "prone"
  "accuracy": 1.0            // multiplier on hostile.json accuracy
}
```
Draw, aim and fire times come from hostile.json, by weapon and difficulty. Missions only scale them with `"speed": 1.0`.

### Phase
```jsonc
{
  "id": "speech",
  "objective": {"id": "protect", "text": "Protect Senator Varga"},     // optional shortcut for an "objective" action
  "do": [ Action, ... ],            // runs on enter, in order; {"wait": s} pauses the rest of this list
  "on": [ {"when": Cond, "do": [Action, ...], "once": true} ],          // checked every tick while in the phase (once defaults true)
  "next": [ {"when": Cond, "go": "phase_id"} ]                          // first match wins; checked after "on"
}
```
`go` targets:
- `"<phase id>"`;
- `"@success"`: the mission is complete, with debrief and scoring;
- `"@fail"`: the fail reason comes from `"reason"`.

### Actions (one verb per object; extra keys are its arguments)
| verb | example | meaning |
|---|---|---|
| say | `{"say": "reyes_m4_05"}` `{"say": "...", "interrupt": true}` | queue a dialogue line (UBRCampaignDialogue::Play) |
| wait | `{"wait": 2.5}` | delay the rest of this action list |
| wait_lines | `{"wait_lines": true}` | delay until the dialogue queue is empty |
| spawn | `{"spawn": "h1"}` `{"spawn": ["c1","c2"]}` `{"spawn_group": "wave2"}` | spawn non-auto actors |
| despawn | `{"despawn": "h1"}` `{"despawn_group": "crowd"}` | remove actors |
| objective | `{"objective": {"id": "o1", "text": "...", "count": 3, "optional": false}}` | add / replace an objective |
| complete / fail_objective | `{"complete": "o1"}` `{"fail_objective": "o1"}` | set its state |
| progress | `{"progress": "o1", "by": 1}` | count up |
| threat | `{"threat": "h1"}` | UBRHostileComponent::StartThreat (manual trigger) |
| surrender | `{"surrender": "morrow"}` | scripted stand-down |
| hold / release | `{"hold": "h1"}` `{"release": "h1"}` | freeze / resume hostile behaviour |
| target | `{"target": "sniper", "at": "vip"}` | change whom an armed person aims at |
| move | `{"move": "vip", "to": Pos, "speed": "walk"}` | "walk" / "run" / a number in m/s |
| state | `{"state": "c1", "value": "cower"}` | force a brain state (calm, alert, afraid, surrender, plead, flee, cower) |
| hold_prop | `{"hold_prop": "c3", "value": "phone"}` | change what someone holds |
| flag | `{"flag": "m4_shooter", "value": "dead"}` | campaign flag (persisted on success) |
| stat | `{"stat": "evac_time", "set": 12.5}` `{"stat": "x", "add": 1}` | mission stat (debrief / conditions) |
| timer | `{"timer": {"id": "shot", "s": 40, "label": "Sniper settling"}}` | visible countdown; `{"timer_stop": "shot"}` |
| prompt | `{"prompt": "STANDBY", "s": 2}` | big centre prompt |
| toast | `{"toast": "Evidence secured"}` | short top message |
| tone | `{"tone": "start"}` | timer beep (start / stop / fail), BRModes::PlayTone |
| course | `{"course": CourseSpec}` | run a qualification string of fire (below) |
| loadout | `{"loadout": {"slots": [...]}}` | swap the player's guns mid-mission |
| teleport | `{"teleport": Pos, "yaw": 0}` | move the player |
| wind | `{"wind": 6, "from": 70}` | change the wind |
| boom | `{"boom": "charge1"}` | detonate an explosive prop (BRBoom) |
| sound | `{"sound": "/Game/BRCampaign/Sfx/siren", "at": "car1", "volume": 0.7}` | one-shot sound (2D if no "at") |
| combat | `{"combat": false}` | enable / disable hits on the player |
| range_reset | `{"range_reset": true}` | UBRShotSubsystem::ResetRange (marks, damage) |
| end | `{"end": "success"}` `{"end": "fail", "reason": "..."}` | same as next -> @success / @fail |

### CourseSpec (qualification strings; CORE scores them like the Drills mode)
```jsonc
{"id": "s3", "label": "Stage 3 — 7 m, draw, 2 rounds, 3.0 s",
 "targets": ["q1"],               // mission actors (spawn "mode_ipsc_paper" / "mode_ipsc_steel" / "mode_plate_8" from Spawnables/modes, or MISSIONS' own qualification targets) or range target ids
 "rounds": 2, "par": 3.0,         // shots after the par time do not count (and are logged)
 "start": "beep",                 // "beep" (random 1-3 s delay after "Standby") | "now"
 "from": "holster"}               // label only
```
Scoring: paper A 5, C 4, D 2, miss 0. Steel hit 5. The course percentage = points / (rounds × 5). The result is kept as stats
`course:<id>` (points) and `qual` (running total %). Read them with the conditions below.

### Conditions (strings)
Combine with `&&`, `||`, `!` and parentheses. Comparisons use `== != >= <= > <`.
| condition | true when |
|---|---|
| `true` / `false` | always / never |
| `t>12` / `mt>300` | seconds in the phase / in the mission |
| `lines_done` / `line_done:<id>` | dialogue queue empty / that line finished |
| `down:<a>` | the person is incapacitated, unconscious or dead |
| `neutralized:<a>` | down, surrendered or disarmed |
| `surrendered:<a>` / `threat:<a>` / `fired:<a>` | hostile state now: surrendered / weapon presented / has fired |
| `hit:<a>` | the player hit that person at least once |
| `aimed:<a>` | the player's aim has been on them past the brain dwell (UBRHumanBrainComponent::IsAimedAt) |
| `all_down:<sel>` / `all_neutralized:<sel>` / `any_threat:<sel>` | over a selector: `role=hostile`, `group=wave2`, or `a,b,c` |
| `count_neutralized:<sel>>=2` | counting form |
| `shots>=N` / `phase_shots>=N` | the player's trigger pulls |
| `rt_hit:<rangeTargetId>` / `rt_hits:<id>>=N` | range target hits (steel-300 ...) |
| `course_done:<id>` / `course:<id>>=N` / `qual>=80` | qualification strings |
| `objective_done:<id>` / `objectives_done` | non-optional objectives done |
| `timer_done:<id>` | the countdown reached 0 |
| `flag:<k>` / `flag:<k>=<v>` | campaign flag set / equal (flags of earlier missions included) |
| `flags:<prefix><op><n>` | number of campaign flags whose key starts with prefix and whose value is set and not "0", e.g. `flags:ev_>=4` (evidence) |
| `stat:<k><op><n>` | mission stats: civ_hits, unjustified, premature, surrendered_hits, excessive, vip_hit, agent_hits, player_hits, hostiles_down, threats_before_fire, shots, hits, plus any `stat` you set |
| `total:<k><op><n>` | campaign totals of the same stats over all completed missions |
| `player_down` / `vip_hit` | the player's health reached 0 / a hostile hit the protectee |
| `near:<a><=<m>` | the player is within m metres of the actor |
| `key:<Key>` | that key was pressed this phase (EKeys name, e.g. `key:Enter`) |
| `difficulty>=1` | 0 Recruit, 1 Agent, 2 Veteran |

### Judgment (CORE, automatic)
CORE rules on every player shot that reaches a person, including through over-penetration (`FBRShotOutcome::Through`). The
ruling uses the role, and for armed people the hostile state at the trigger pull (`UBRHostileComponent::GetThreatStateAt(FireWorldTimeS)`).
| ruling | when | default points |
|---|---|---|
| Justified | threat state Drawing / Aiming / Firing, no shot fired yet | +100 |
| JustifiedLate | a threat that had already fired | +50 |
| Premature | armed, but the weapon was not presented yet (Concealed / LowReady / Telegraph) | -150 |
| Surrendered | StandingDown / Surrendered / Disarmed | -300 |
| Excessive | already Down (grace `score.excessiveGraceS`, default 1.0 s from the moment the person went Down: ~0.31 s stop time plus seeing the person drop) | -100 |
| Civilian | an unarmed bystander | -250 |
| Agent | a friendly agent | -400 |
| Vip | the protectee | -1000, and the mission fails |

Each ruling fires `OnJudgment` once per shot and person; follow-up hits of the same burst share it. The stats `civ_hits`,
`unjustified` (Premature + Surrendered + Civilian + Agent), `premature`, `surrendered_hits` and `excessive` add up.
"One hit counts" has no exception, because realism is the point.

### Score and grade (campaign.json "score", missions override keys)
`score = Σ rulings + Σ course points × courseWeight + timeBonus + objectiveBonus - playerHits × 25`

Grades come from thresholds, with mission overrides: `"grades": {"S": 1200, "A": 900, "B": 600, "C": 300}`. Below C is D.
Any Civilian / Agent / Vip ruling caps the grade at C.

## dialogue.json
```jsonc
{"lines": {
  "reyes_m4_05": {"speaker": "reyes", "text": "Six, Overwatch has glint on the far treeline.", "channel": "radio"},
  "varga_m4_02": {"speaker": "varga", "text": "...", "channel": "world"},      // plays from the actor with "speaker": "varga"
  "anchor_pro_01": {"speaker": "anchor", "text": "...", "channel": "news"},
  "player_cmd_drop_1": {"speaker": "player", "text": "Protective Service! Drop the weapon!", "channel": "player"}
}}
```
Channels are `radio`, `world`, `news`, `briefing` and `player`. A "world" line with no bound actor plays 2D. Ids are
`<speaker>_<mission>_<nn>`; barks use `<speaker>_bark_<what>_<n>`. MISSIONS adds and overrides lines only in its own dialogue_act*.json.

## Evidence (campaign.json "evidence")
Evidence pieces are flags named `ev_*`. A mission sets them with `{"flag": "ev_witness", "value": "1"}` when the piece is
secured, and with `"0"` when it is lost. The ending screen's evidence board lists every piece: collected, lost (with its
"lost" text) or never found. Mission flags of a run are persisted only on success.

## campaign.json (LEAD)
It holds:
- title and tagline;
- `chapters` (mission ids in order, act titles);
- `characters` (id -> name, callsign, colour, voice design);
- `score` defaults;
- `prologue` {lines, text};
- `endings` [{id, title, when, text, lines}], first match wins;
- `codex` [{id, title, category, body}].

## Additions (CORE / HOSTILE / VOICE append here, dated)

### HOSTILE (2026-12-05, W13 HOSTILE) — the "arm" spec, as implemented (Human/BRHostile*.cpp, Config/BRData/Campaign/hostile.json)
- Role defaults when a field is missing: hostile = pistol, concealed, attack, trigger auto; suspect = pistol, holstered,
  standdown 0.6, trigger manual; agent = pistol, holstered, passive, manual; civilian / vip / none = unarmed (a "weapon" is
  ignored with a warning). A long gun (rifle / sniper) with carry "concealed" becomes "slung".
- `"standdownAim": 0..1` (ADD): the chance per 2 s aimed at (hostile.json aimedEveryS). Default = standdown x aimedFactor (0.5).
  `"standdownAim": 0` = only verbal commands make the person comply. Alias: `"aimStanddown"`.
- `"behaviour": "brandish"` (ADD, MISSIONS-A m2): {"threat"} -> Telegraph -> Drawing -> Aiming (a threat: Justified) and the
  muzzle sweeps across the crowd / up; it never fires, and a verbal command still rolls "standdown" while it waves the gun.
  A suspect talked down by a COMMAND drops the weapon and kneels, hands up.
- A suspect aimed at (not yet complying) grabs at its weapon, nervous: a cue only, the state stays Concealed / LowReady.
- Unarmed people with `"prop"` and `"carry": "concealed"` keep the prop in a pocket; {"threat": <civilian>} = the reach (hand
  under the lapel 1.5-2 s, then the prop comes out); the state stays Unarmed. `"target": "<actor>"` points a camera / phone.
- `"prop": "charge"` (ADD, MISSIONS-B m5): a LIVE demolition charge (BOOM's bet_10lb_pail: a rifle-velocity hit detonates it)
  carried against the chest with both hands. The carrier is an armed role whose "weapon" is the charge: StartThreat runs
  Telegraph -> Drawing ("starts the run") -> Aiming (= presenting: a threat for the judgment) and it never fires. The charge
  drops (still live) when the carrier goes down.
- `"stance": "prone"` lies the person down (propped on the elbows, rifle forward); `"kneel"` kneels on the strong knee.
- `"trigger": "manual"` never escalates by itself; `"auto"` starts the telegraph `delay` seconds after Arm (the spawn).
  `"carry": "aimed"` starts in Aiming (weapon on the target); its first shot comes `aim` seconds after the trigger.
- Verbal commands: suspects / armed non-attackers roll `standdown` per command (x commandFactor); a heard command also stops
  their scripted move and makes them hesitate 2-3.5 s (their auto trigger waits). Attackers ignore commands from Telegraph on.
  Civilians: "drop" / "hands" = hands up (60 % drop what they hold on "drop"), "down" = get down, 7-11 s. VIP / agents ignore.
- Surrendered people kneel on "down".
- `{"move": ...}` (MoveTo) works in every state except StandingDown / Surrendered / Disarmed / Down; shooting on the move costs
  accuracy. A person that reaches its goal stays there (new home).
- Down = the vitals (unconscious / dead) or the body (collapse, give-way, kneel, down): a held weapon falls as a physics prop.
  Disarmed = the strong arm is hit out of use (the weapon falls), then empty hands up.
- OnHostileShot is broadcast when the round arrives (time of flight): `Target` = whom it HIT (bHit), else whom it was aimed
  at. A bystander hit in the line of fire is reported as the Target with bHit = true (they collapse without a wound, like the
  VIP and agents).
- UBRPlayerAgentComponent::ApplyHit: `BaseDamage` is a multiplier on hostile.json player.damage[weapon][zone] for the three
  weapons (pass 1.0); for any other Weapon it is the damage of an unprotected hit (vest x0.3, limb x0.6, head x3).
- (batch 2) A round striking an attacker during Telegraph / Drawing / Aiming / Firing makes it FLINCH: the gun comes off the
  target and its next step / shot waits hostile.json hitFlinchS (0.45-0.8 s) + 0.25 s per kJ deposited, per hit.
- (batch 2) A hostile round that misses and strikes cover / the ground goes through the normal destruction path (holes, chips,
  dust, digs; hostile.json "roundsDamageWorld"). People are never wounded by hostile rounds (they collapse without a wound).
- (batch 2) `"stance": "prone"` people never turn in place or walk (MoveTo is ignored); give them their facing with "face".
- (batch 2) An agent can engage: `"role": "agent", "arm": {"behaviour": "attack", "trigger": "manual", "target": "<hostile>"}` +
  {"threat": "<agent>"}: it draws and fires at that person, who collapses without a wound when hit.
- (2026-12-06) `"lookAt": "<actor>"` (ADD, optional): a calm person watches that mission actor (head look most of the time, a
  glance around every 9-11 s) and turns to face it past 25 deg; afraid / surrendering people look at the threat instead. For
  the m2 / m4 crowds round Varga. No cost when absent.
- (2026-12-06) Scripted moves give up instead of hanging: no 30 cm of progress for 4 s (while the move may run: not held /
  standing down / knocked over), or longer than max(8 s, 3 x distance / speed) of active moving -> log
  `BRHOSTILE move blocked <who> (...)`, IsMoving false, the person stays there (hostile.json moveStallS / moveTimeoutK /
  moveTimeoutMinS). What a person carries (the charge, any held item) is never an obstacle to its own mover; a scripted move
  keeps the side it steps round an obstacle on (no left / right dither in front of a target stand). Hostile rounds pass the
  shooter's own side (no friendly fire; an agent's rounds pass agents / the VIP / bystanders).
- (2026-12-06 b) The detail is trusted (hostile.json "detailTrustsAgent", default true): role vip / agent never treat the
  player or an agent as a threat: no fear from their aim / presence / gunfire, no surrender / pleading toward them (a loud
  shot or a close impact still makes them startle / duck for a moment). While a scripted move of the VIP runs she never
  cowers / surrenders / flees: the move always wins (hostile gunfire still frightens a VIP standing still). Civilians keep
  the realistic reactions to being aimed at. bAimedAt stays true for mission conditions (aimed_at:<vip> still works).
  Scripted-move steering probes stop at the goal (a wall just beyond the goal no longer blocks the last metre); small props
  are walked round (m2 podium 48 x 62 cm: behind it -> rope line 3.3 m in 3.0 s).
- Console: br.hostile.Spawn / Threat / Surrender / Hold / List / Cmd / Move / Held / Target / Pose / At / Despawn / HitTest /
  Perf / Cam / LookAt, br.player.God / Combat / Info / Hit / Cmd (header of Human/BRHostileConsole.cpp).

### CORE, 2026-12-05 (W13 CORE: Campaign/Runtime/**)
Lint everything with `br.campaign.Validate [missionId|all]` (`BRCAMPAIGN VALIDATE <file> OK|ERR ...`; `_`-prefixed keys are
comments). Self-test mission: `missions/_test.json` (every verb and condition).

**Semantics the table above leaves open**
- `next` is checked every tick, also while the phase's `do` list is still waiting. Gate on `do_done` (below) to wait for it.
  Entering a phase cancels the old phase's unfinished `do` / `on` lists.
- `on` with `"once": false` fires on every rising edge of its condition.
- Selectors (`role=`, `group=`, `spawn=`, `all`) cover the actors that have been spawned at least once; a despawned actor
  keeps its last down / neutralized state. A comma list names actors explicitly (unspawned ones count as not down).
  `all_*` over an empty set is false.
- `flag:<k>` alone = set and not `"0"` / `"false"`. Flag values are strings (`{"flag": "k"}` sets `"1"`).
- People default to role `civilian`, props to `none`. Initial `"state"` other than calm is held `"stateHold"` s (default 3600).
- Objectives with `"count"` complete themselves when the progress reaches the count. `objectives_done` needs at least one
  non-optional objective.
- Default fails (mission `"defaultFails": false` turns the first two off): `vip_hit` -> "The protectee was hit.",
  `player_down` -> "Agent down.". Always: a Vip ruling, the VIP killed, a civilian killed (`score.civilianDeathFails`).
  Mission `fail` rules are checked first, so their reason / line wins.
- Judgment (2026-12-06):
  - A hostile / suspect in state Unarmed is ruled Civilian when its `arm.weapon` is `none`, else Premature.
  - Grace windows (data: `score.stopGraceS` 0.5, `score.excessiveGraceS` 1.0). A hit on a person who went Down less than
    `excessiveGraceS` before the trigger pull, from a threat state, is Justified (JustifiedLate if that threat had fired), not
    Excessive: officers cannot see incapacitation at once (stop time ~0.31 s plus seeing the body drop). A hit within
    `stopGraceS` of a StandingDown / Surrendered / Disarmed that followed a threat state is Justified.
  - JustifiedLate = the threat was Firing AT THE TRIGGER PULL (HOSTILE enters Firing with its first shot), never at impact.
  - "(over-penetration)" (FBRJudgmentEvent::bThrough) only when the bullet passed through someone or something else before
    this person; a through-and-through wound of the first person is not over-penetration.
  - A shot is ignored by the judgment when its `FBRShotRequest::Shooter` is not the player.
- Courses: actors spawned from the Drills target types (`mode_ipsc_paper`, `mode_ipsc_steel`, `mode_plate_*`) are placed as in
  the Drills mode: on a post, facing the bench (or `"face"`), `"z"` = the face centre height in m. Any other actor counts any
  hit as 5; a range target id counts its registered hit as 5. Points: `score.course` {`A` 5, `C` 4, `D` 2, `steel` 5}. Rounds
  not fired within par are misses. `qual` uses the latest run of each course id (re-shoots replace). Shots before the beep,
  after par or beyond `rounds` are logged and not scored. A plate falls when hit (`down:<plate>` is then true).
- Campaign totals (`total:`) = the sum of each mission's latest successful run (retries replace, never accumulate).
- Codex `"unlock"`: `"start"`, a mission id (completed), any condition (`flag:...`), or empty = only by a mission's `"unlock"`
  list or a briefing's `"intel"`. Ending `"fates"` entries may carry a `"when"`.
- Positions: `"dx"` / `"dy"` (m) offset every form; a string may also be an actor name, `"player"` or a range target id;
  `{"at": Pos}` nests. `"face"` may also be a position object.
- Ground (2026-12-06): the ground under a position and the stand-on-the-ground snap IGNORE the mission's own actors (a person
  placed near a table stands on the floor, "z" counts from the floor). `"onProp": true` on the position object or the actor spec
  stands it on mission props below (a podium, a barrier, a table). Either way the ground is the highest walkable surface at most
  1.5 m above the landscape there, so roofs and overhangs (the firing shed's roof over the bench area) are skipped; `"z"` counts
  from that floor. `"roof": true` (position or spec) takes the first surface instead (a rooftop spot).
- Shot card: actors named in a course / spotter `"targets"` list, the Drills target types and actors with `"target": true` carry
  the actor tag `BRTargetLabel=<label>`; the HUD shot card says `[DING!] HIT <label> (x cm R, y cm up)` for them, not MISS.
- Spotter vertical call (2026-12-06): the shot's bore elevation minus the elevation the ballistic solver needs for the target's
  distance (UBRShotSubsystem::ZeroAngle, sight height 0); the old vacuum-drop estimate called rounds low that passed at or above.
- `range_reset` despawns the live mission actors, runs UBRShotSubsystem::ResetRange, and spawns them again fresh.
- Staggered spawns (2026-12-05 22:30, `br.campaign.SpawnStagger`): people from `spawn` / `spawn_group` / auto actors spawn one at a
  time (about every 2-6 frames, after their assets preloaded from the briefing); props at once. While a person is queued or still
  building, actions aimed at it (threat, move, hold, state, target, ...) are kept and replayed when it is ready, in order;
  `spawned:<a>` turns true only then; it is not down / not neutralized; `role=` / `group=` / `all` selectors include it, so
  `all_down:group=x` waits for it; `moving:<a>` is already true while a `move` for it is waiting (so `wait_until !moving:x`
  waits for the real move); `surrendered:` / `threat:` become true when the deferred action has actually run. A group of N
  people is complete after roughly N x 0.1 s. Actors with `"speaker"` spawn first, and a `say` of a "world" line whose speaker is
  still queued / building waits for it (max 4 s, the rest of that list waits behind it), so it plays from the person with lip sync.
- A prop destroyed by the game (an exploded charge, a shattered object) counts as `down`. `hit:<a>` works on props too
  (any player bullet, over-penetration included) and on people (over-penetration included).
- A bystander / VIP death fails the mission once no bullet is in flight (max 3 s), so the shot that caused it is judged first.
- Mission `"commandRadius"` (m): CORE sets UBRPlayerAgentComponent::SetCommandRadius at the start and 40 at the end.
- ActorSpec `"pitch"` / `"roll"` (deg) rotate a prop (the Drills target types are rotated automatically).
- Courses: `"count": "first_hit"` = each target scores once (plate racks); `"reloadAfter": N` = the gun holds N rounds at the
  beep (a forced reload); `"par"` may be `[recruit, agent, veteran]`.
- `move` on a prop teleports it (on the ground). `state` takes `"s"` (hold seconds; default 3600, `calm` = release).

**Added verbs**
| verb | example | meaning |
|---|---|---|
| go | `{"go": "phase_id"}` / `"@success"` / `"@fail"` (+ `reason`, `line`) | phase change from an action list |
| wait_until | `{"wait_until": "course_done:s1"}` | delay the rest of this list until the condition holds |
| log | `{"log": "text"}` | `BRCAMPAIGN log text` (tests) |
| command | `{"command": "drop", "from": "agent1", "radius": 40}` | scripted verbal command (UBRHostileComponent::BroadcastCommand) |
| spotter | `{"spotter": {"targets": ["steel-600", "g1"], "speaker": "okafor", "prefix": "okafor_bark_", "toast": true}}` / `{"spotter": false}` | after each player shot: the listed target nearest the bore line; hit -> a random `<prefix>hit_*` line; miss -> the dominant axis `<prefix>short_*` / `long_*` / `left_*` / `right_*` + a toast "0.4 mil low, 0.1 mil right" |
| say `"2d"` | `{"say": "id", "2d": true}` | play a world line 2D |
| timer `"hidden"` | `{"timer": {"id": "x", "s": 5, "hidden": true}}` | a countdown the HUD does not show |
| course `"delay"` | `{"course": {..., "delay": 1.5}}` | fixed Standby -> beep delay (default random 1-3 s) |
| boom `"tnt"` | `{"boom": "car1", "tnt": 2}` | explosion size when the prop has no explosive behaviour |

**Added conditions**
| condition | true when |
|---|---|
| `do_done` | the phase's `do` list has finished (including its waits) |
| `commanded` / `commanded:<a>` | the player shouted a verbal command in this phase (with `<a>`: that person was within the command radius) |
| `course_live` | a course is in standby or live |
| `hits>=N`, `health<50` | scored player hits (people, course targets, range targets); the player's health |
| `line_started:<id>` | the mission queued that line |
| `dead:<a>`, `spawned:<a>`, `moving:<a>` | WOUND says dead; the actor is live; HOSTILE's scripted move runs |
| `phase:<id>`, `visited:<id>` | current phase / entered at least once |
| `ruled:<a>` / `ruled:<a>=<Ruling>` | the ledger has a ruling (of that kind) on the actor |
| `any_down:<sel>`, `any_hit:<sel>`, `any_aimed:<sel>`, `count_down:<sel>>=N`, `count_hit:<sel>>=N` | selector forms |
| `course_pct:<id>>=80` | that course's percentage |
| `timer_running:<id>`, `timer:<id><5` | countdown running / seconds left |
| `progress:<id>>=2`, `objective_failed:<id>` | objective progress / failed |
| `dist:<a><=m` | same as `near:` |
| `near:<a>,<b><=m` | 2D distance between two mission actors |

**Added stats**: `justified`, `justified_late`, `civ_deaths`, `agents_hit` (hostile hits on agents), `hostile_shots`,
`vip_shot` (the player hit the VIP), `course_points`, `course:<id>`, `course_pct:<id>`, `early_shots`, `late_shots`,
`spotter_hits`, `spotter_misses`, `spotter_dv` / `spotter_dh` (last miss, mrad). A stat that was never set reads 0. Totals also hold `score`, `missions`.

**Console** (log prefix BRCAMPAIGN): `br.campaign.Start <id> [diff=0|1|2] [phase=<id>] [seed=N]`, `Retry`, `Abort`,
`Phase <id>`, `Flag [k=v ...]`, `State`, `Judge`, `Win`, `Fail [reason]`, `Unlock all|<id>`, `Reset`, `Validate [id|all]`,
`Difficulty <n>`, `Screens [id]` (the whole screen API), `Ending [eval]`; tests only: `TestThreat <actor> <state>` (a threat
state override while HOSTILE is a stub), `Fire <gun> <actor> [dzCm] [dyCm]` (a real bullet from the player's eye).

### CORE, 2026-12-11 (W14 CORE: per-map profiles, Data/BRMapProfile.*)
Map profile `Config/BRData/Maps/<short map name>.json` (contract wave14/MAPS_CONTRACT.md section 2), as implemented. Read
when a map loads (re-read when the file changes, checked at most every 2 s; most systems use it at map load). No file =
Range_Main's behaviour; a missing key = Range_Main's value; `null` switches a feature off. `_`-keys are comments.
- `map` package path; `title`; `menuMap` (default false in a file; Range_Main true); `freeRange` (default = menuMap).
- `posts` {"id": [x, y, z] m}: informational - the PlayerStart whose PlayerStartTag (or an actor tag) is `BRPost_<id>` is
  the truth; `br.map.Info` flags posts missing in the map / off the profile by > 0.5 m / in the map but not the profile.
- `groundWindowM` [up, down] (default [30, 30] = the W13 campaign ground traces).
- `targets`: "range" (Range_Main's 16 plates) | "none" / null | {"id": [x, y, z] m} named points (no plate is bound).
- `layout`: [file names under Layout/] (absent or "all" = every file; [] / null = none). `freeHumans`: Modes/<file> or null.
- `lake`: null | "water.json" (water.json lake.*) | {"box": [x0, x1, y0, y1], "level": z, "probe": [x, y]} metres
  (ADDED: optional `probe` = where the bed must be >= 1 m below the level; default the box centre).
- `terrain`: {"dig": bool, "farCenterM": [x, y], "patchMaterial": "/Game/..."} (ADDED `patchMaterial`, TOWN 13:45: the dig
  patch material on this map; fallback terrain.json content.patchMaterial). The finest landscape is the "near" slot.
- `levels`: {"prepare", "clutter", "veg", "labDrop"} sublevel short names (matched by "contains"). ADDED `veg` (finer
  collision threshold for prepare + the coverage clutter index; default = the prepare names ending `_Veg`) and `labDrop`
  (dropped by -BRLab / br-test --lab; default veg + clutter). Absent `levels` = destruction.json prepare.levels, the
  Range_Clutter / Range_Detail / Range_Veg lists, testlab.json dropLevels.
- `lighting` {"default", "presets"}: `<M>_Light_<preset>` is streamed before the first level flush (no flash of an unlit
  world); `dress` [variants] = `<M>_Dress_<variant>` (streamed by br.map.Dress / missions' env.dress). Sublevels are found
  by name suffix (case-insensitive); Light / Dress sublevels must use the Blueprint streaming method, not initially loaded.
- `flyby` (ADDED keys): {"centerCm", "radiusCm", "heightCm", "lookCm", "speed", "sweepRad", "fov"} over ui.json flyby.*;
  null = ui.json. `timeOfDay`: false = no auto-spawned ABRTimeOfDay (the preset sublevel is all the lighting).
- Bench: PlayerStartTag or actor tag `Bench` (cooked-safe; name / editor label only as a Range_Main fallback). A campaign
  map without one logs `BRMAP <map>: NO BENCH` (Error) once.
- Console: `br.map.Info`, `br.map.Light <preset>`, `br.map.Dress <variant> [0|1]`, `br.map.Post <id>`,
  `br.map.Travel <short name> [post]`. Log prefix `BRMAP`.
- Readiness gates (spawn / destruction prepare / coverage index / destruction tests) use "every streaming level that should
  be loaded is loaded and visible" (no sublevels = ready). Rollback: `br.map.Profiles 0` / `-BRMapProfiles=0` (profiles
  ignored, old gates).
- Missions on their own maps (W14 CORE slice 2, Campaign/BRCampaignTravel.*; contract section 3):
  - mission `"map": "<short name>"` (default Range_Main). Starting a mission whose map or env differs from the current world
    travels there behind a loading screen (MoviePlayer during the load + a game-viewport overlay until the world is ready:
    streaming settled, layout spawned, warm-up done, the mission's spawn queue empty and no person still building; at most
    `br.campaign.TravelReadyCapS` 30 s after the load). The attempt is counted once, in the new world (start = route +
    commit). The mission begins HELD behind the screen: its people spawn, its first phase and its clock (mt) start at the
    release. The player cannot move / look while held.
  - `"post": "<id>"`: the mission's frame = the PlayerStart tagged `BRPost_<id>` (fallback: the profile's posts metres,
    with a warning). `"bench"`, `dist`/`bearing` AND `{"x", "y"}` are measured from the post (no post = world metres from
    the bench as before); ground traces run from the post's z within the profile's `groundWindowM`. A player move to the
    post itself stands on the post's own floor (a roof-terrace post stays on the terrace); "roof": true still picks the
    first surface for actors. Posts face +X (no frame rotation).
  - `"env": {"lighting": "<preset>", "dress": ["<variant>", ...]}` (ADDED keys next to wind / windFrom / gust / layout):
    streamed before the mission begins; default lighting = the profile's `lighting.default`, default dress = none. The same
    map with a different light / dress also travels (a fresh world).
  - The validator (`br.campaign.Validate`) reports an unknown map (no profile), a missing map package, a post not in the
    profile's posts and an env.lighting / env.dress the profile does not list as ERR. Range target ids are checked against
    the mission map's `targets` (range = Range_Main's ids, inline = their keys, none = none).
  - Back to Range_Main's menu: on a mission map (a profile with menuMap false) the Main menu, the Campaign screen and a
    briefing are opened on the menu map: Debrief "Next mission" (Campaign root + the next briefing) / "Campaign",
    MissionFailed "Briefing" / "Campaign", pause "Abort mission" (also br.campaign.Abort) and "Main menu" travel back and
    open that screen there. Retry / "Restart mission" / "Replay mission" stay in the mission's world. No start screen
    (-BRMenu=...) opens over a mission map or over a mission arriving through the loading screen.
  - Carried over a map travel: the loadout (the mission ends before the travel), the settings' pinned quality (re-applied
    in each world), the perf governor's start + current levels (no restore / re-apply on travel), the warm-up's held assets
    (released once the next world's warm-up is done).
  - Console: `br.travel.Info`, `br.travel.Menu [Main|Campaign|Briefing <mission>]`; `br.map.Travel <map> [post]` goes
    through the loading screen. `-BRMission=<id>` starts a mission (forced) once the boot map is ready (and travels).
    Log prefix `BRTRAVEL`; missions log `BRCAMPAIGN ... frame: post`, `held behind the loading screen`, `released`.
  - `-BRScript=<file>` now runs at the session level (survives map travel): the lines before the first `@map` run in the
    first world in world seconds (as before); `@map <short name>` starts a segment for the next world of that map, timed
    from the end of its loading screen (`@ready`, default) or from its begin play (`@load`). Lines of a segment that did
    not run before the world changed are dropped with a warning. `-BRScriptWorld` = the old per-world runner.
  - Rollback: `br.campaign.Travel 0` (missions ignore map / env.lighting / env.dress and run on the current map; a post
    not on that map falls back to the bench frame; screens are never routed).
