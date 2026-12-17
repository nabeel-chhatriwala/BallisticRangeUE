# MANDATE — story bible (LEAD wave 13, 2026-12-05)

> *"Protect the candidate. Protect the count."*

A political thriller in six missions and three acts. It is set entirely at the Ridgeline Federal Training Range, which is
the game's one map. The country, the parties, the agencies and every person are fictional. There are no real people, real
parties or real events, and no left/right coding. The conflict is about the rule of law against an abuse of power.

The player is always on the protective side and never an assassin. The theme is RESTRAINT: the game rewards shooting only
when it is justified. Consequences follow the player's discipline, not their body count.

## The world
- **The Commonwealth of Arland** is a mid-sized parliamentary republic. It votes for a president in 30 days. The capital is
  Halden.
- **Acting President Conrad Hale** has been the caretaker since the late president's stroke 8 months ago. He is not running.
  He is weak and tired, but not a villain.
- **Senator Elena Varga** (the protectee) leads the Civic Renewal movement, a cross-party coalition. Her campaign has one big
  promise: let the Interior Security Directorate's "temporary" emergency powers expire, and audit its private security
  contracts. She is in her fifties, a former prosecutor, wry and unafraid, and decent to her detail.
- **The Interior Security Directorate (ISD)** is the internal security ministry. The Arland Protective Service sits under its
  budget, which is why the detail's oversight answers to the ISD.
- **Deputy Director Silas Morrow** (the antagonist) runs ISD operations. He has spent 30 years "keeping Arland safe" and
  believes the emergency powers are the only thing holding the country together. Under Varga, the audit would also expose
  the CARDINAL contracts and his part in them. He is calm, paternal and never raises his voice. He does not think of himself
  as a villain.
- **Cardinal Group** is a private security contractor of ex-ISD and ex-military staff. It does the ISD's deniable work.
- **Operation QUIET BALLOT** is Morrow's plan:
  1. Stage an attack on Varga and pin it on a fringe group.
  2. Invoke Article 9 of the Constitution (a state of emergency), which suspends elections "until order is restored".
  3. If Varga dies, she becomes a martyr whose movement is leaderless. If she survives, she is the reason the emergency is
     needed. He wins either way, unless the plot is proven.
- **The Arland Protective Service (APS)** protects officials and candidates. Its Candidate Protection Division is the
  player's unit.

## Cast (voices: VOICE designs them; character ids in brackets)
| id | name | role | voice |
|---|---|---|---|
| player | Special Agent (no name), callsign **WARDEN SIX** | the player, a newly qualified agent | only shouts verbal commands |
| reyes | **SAC Dana Reyes**, callsign **WARDEN ACTUAL** | the detail's leader and the player's handler on the radio | woman, mid-40s, low, calm, dry humour, clipped radio delivery |
| mendel | **Range Master Augustin "Gus" Mendel** | senior firearms instructor at Ridgeline | man, 60s, gravelly, unhurried, old-school, warm under the gruffness |
| varga | **Senator Elena Varga** | the protectee | woman, 50s, warm alto, an orator's cadence, a little hoarse from the campaign |
| okafor | **Agent Teo Okafor**, callsign **OVERWATCH** | counter-sniper spotter, the player's partner in Acts II-III | man, 30s, soft-spoken, precise, light humour |
| hollis | **Agent Mark Hollis**, callsign **WARDEN TWO** | deputy detail leader and the MOLE | man, 40s, friendly, confident, a "team guy"; brittle when cornered |
| morrow | **Deputy Director Silas Morrow** | ISD operations, the antagonist | man, 60s, measured, soft, paternal, cultured |
| anchor | **Priya Sandoval**, ANN (Arland National News) | news interludes | woman, 30s, crisp broadcast delivery |
| cardinal | Cardinal team leader, callsign **MAGPIE** | the enemy on intercepted radio | man, 40s, flat, professional |

## Act structure and missions
| # | id | title | act | gameplay core | key twist / beat |
|---|---|---|---|---|---|
| 1 | m1_qualification | Qualification | I The Detail | Pistol qualification course on paper and steel (no people) | You pass and are assigned to Varga. Morrow's office "vetted" every name except yours. |
| 2 | m2_open_day | Open Day | I | Rope-line shoot / don't-shoot in a crowd at the near bay | A hired "agitator" complies (witness). A real attacker draws from the crowd. Someone hired them. |
| 3 | m3_counterwatch | Counterwatch | I | Rifle: cold-bore, unknown-distance steel with the spotter, wind | Okafor joins. Hollis moved the counter-sniper post in the advance plan. Cardinal is on ISD's contracts. |
| 4 | m4_lakeside | Lakeside | II The Rally | Counter-sniper overwatch of the lakeside rally: find the real rifleman among a photographer and a groundskeeper on the far shore, then a two-man team | The shooter carries an ISD credential. "This came from inside." |
| 5 | m5_custody | Chain of Custody | II | Defend the evidence locker from a Cardinal assault across the field; range staff fleeing; stop Hollis | Hollis is the mole: arrest him or not |
| 6 | m6_article_nine | Article Nine | III Mandate | Election eve. Morrow invokes Article 9. ISD officers (lied to: stand down on command) mixed with Cardinal shooters. Morrow at the lake shed: he surrenders after a speech | Arrest Morrow or kill him. The broadcast goes out. |

Then a news epilogue and one of three endings.

### Mission 1: Qualification (30 days before the election)
**Gameplay.** The APS Pistol Qualification Course (MISSIONS-A models it on the research in
`~/reports/campaign_research/training.md`).
- 4-5 stages at 3 / 7 / 15 / 25 m on paper, from the holster, with par times.
- A steel "plate rack" finisher.
- 80 % passes; 90 % is "Distinguished", which sets the flag `m1_distinguished`.
- No people. A failed course gives "Fail: re-shoot", a mission fail with retry.
- It teaches reload, the beep, and the verbal-command key: Mendel has you practise the shout at an empty lane:
  "Federal agent, drop the weapon! Loud. You'll want them to hear it the first time."

**Story.**
- Mendel runs the course, gruff and funny.
- After the last string, Reyes comes over the radio. You're assigned to Senator Varga's detail as WARDEN SIX.
- Seed: "Morrow's office at ISD vetted every name on the detail. Except yours. You came straight off Gus's line. I wanted
  one person on this detail nobody else picked."
- Mendel closes: "Twenty-eight years I've taught people when to pull a trigger. The hard part's always been when not to."

**Debrief.** The assignment memo. Codex unlocks: Elena Varga, ISD, APS.

### Mission 2: Open Day (24 days before)
**Setting.** Ridgeline's veterans' open day. Varga comes to shake hands. The crowd is 7-9 civilians along a rope line in the
near bay, 5-15 m from the bench. The player stands at the rope line's end: a cover-and-observe post.

**Beats.**
1. Varga gives a short world speech of 3-4 lines from the podium. Hollis (WARDEN TWO) is on the radio, friendly.
2. Rope line: a man reaches into his jacket and pulls a PHONE. Don't shoot. A woman lifts a long-lens CAMERA. Don't shoot.
3. A man at the back has a pistol in his waistband in plain view (a suspect, "standdown" 0.9). He grabs at it, nervous,
   when he sees the player's gun. A verbal command makes him drop it and kneel. He is the WITNESS: he later says a man with
   an ISD lanyard paid him 500 marks "to make a scene, wave it around, run".
   - Shooting him while he complies is Surrendered/Premature, and the flag `m2_witness` = "dead". Otherwise it is "alive".
4. While everyone watches the suspect, the REAL attacker draws a concealed pistol from the crowd at 9-12 m, aimed at Varga,
   with a 1-2 s telegraph. Shoot. There are civilians beside him, so precision matters.
5. Hollis: "Package secure, moving to the vehicles."
   - Reyes on the radio: "Six, the guy with the waistband gun. Who sends a decoy to an assassination?"
   - If the witness is alive: "He's talking."

**Flags.** `m2_witness` = alive|dead, `m2_clean` (0 unjustified).

### Mission 3: Counterwatch (17 days before)
**Gameplay.**
- M700 .308 with a scope.
- A cold-bore first shot at 300 m.
- Then unknown-distance steel from 400 to 1000 m, called by Okafor: he spots, gives wind calls, calls the splash in mils,
  and expects the player to dial it.
- A timed "snap" string: 3 plates at 400 / 600 / 800 within 60 s.
- Scored on hits, first-round hits and time.
- It ends with a "glint" drill: find the one plate with a reflective tab among 6 plates at 500-700 m and hit it.

**Story.**
- Okafor is introduced. He was a counter-sniper before he was Reyes' friend.
- Reyes: the advance plan for next week's lakeside rally came back from Hollis with the counter-sniper post moved from the
  bench tower to the boathouse roof, "per ISD guidance". She has moved it back. "Humour me."
- Okafor, between strings: Cardinal Group just picked up the ISD perimeter contract for the rally. "Contractors with ISD
  badges at a rally for the woman who wants to audit them."

**Flags.** `m3_cold_bore` (a first-round hit), `m3_grade`.

### Mission 4: Lakeside (10 days before)
**Setting.**
- The rally is on the near shore of the lake, 110-130 m from the bench, which is the "bench tower" post.
- Crowd: 8-10 civilians, Varga at a podium, 2 friendly agents.
- Far shore: 300-420 m.
- Treeline: 380-650 m.

**Beats.**
1. Varga's speech. Her world lines are relayed so the player hears them as a 2D "PA feed", while lip sync plays on her
   body when seen through the scope.
2. Okafor calls a glint at the far shore, 2 o'clock. There are three candidates:
   - a PHOTOGRAPHER with a long lens (civilian, ~350 m);
   - a GROUNDSKEEPER with a radio (civilian, ~420 m);
   - the SHOOTER, prone in the treeline with a scoped rifle (hostile, ~540 m). He telegraphs by settling, then "aims", and
     fires at the VIP when the timer (~25-40 s, by difficulty) runs out.
   The player must identify him through the scope; Okafor helps with ranges and wind calls.
3. After the shot, a two-man team with rifles moves from the boathouse (~180-220 m) toward the stage. They are hostile, they
   telegraph by unslinging their rifles, and they target the VIP and the agents.
4. A third man by their car raises his hands when aimed at or commanded: the driver, a suspect who stands down. He is the
   second witness.
5. Evacuation. Reyes: "The rifleman had an ISD credential in his vest. Real one." Okafor: "Then this didn't come from the
   fringe." Reyes: "No. It came from inside."

**Fail.** The VIP is hit: "PACKAGE DOWN". Retry.

**Flags.** `m4_driver` = alive|dead, `m4_rifleman`; `m4_civ` when any civilian was hit.

### Mission 5: Chain of Custody (9 days before)
**Setting.**
- The rifleman's rifle and ISD credential are in the Ridgeline evidence locker, in the shed near the bench.
- Morrow's office orders the evidence transferred to ISD custody. Reyes refuses: "Chain of custody stays with APS until a
  judge says otherwise."
- At dusk (if the map's lighting allows; otherwise it stays day), a Cardinal team assaults the range to destroy the evidence.

**Beats.**
1. Hollis volunteers to "walk the perimeter". Range staff (civilians) are working the field.
2. Intercepted radio: MAGPIE: "Locker's in the shed by the bench. Our friend says one shooter on overwatch." Reyes: "Our
   friend?"
3. Wave 1: 3 hostiles cross the field at 150-250 m with rifles. Two staff members run across the line of fire (no-shoot).
4. Wave 2: 2 hostiles flank from the left treeline at 60-120 m. One carries a demolition charge, a binary-target prop.
   Hitting the charge in his hands detonates it; that is justified, because he is a presenting threat. A charge that
   reaches the shed destroys the evidence and fails the mission.
5. Okafor: "Their radios are on our encryption. Somebody gave them our key." Reyes: "Hollis has the key cards." On the
   radio, Hollis goes silent, then runs for a car at 60-90 m with his pistol.
   - Verbal command: he stops, turns and hesitates. Then he either complies (high standdown chance after a command) or draws
     if the player never commands.
   - Flag `hollis` = arrested | dead | escaped (escaped if he reaches the car).
   - Shooting him before he presents is Premature, and the flag is "dead".

**Debrief.** Arrested: Hollis names Morrow, but only as hearsay, and "QUIET BALLOT". Dead or escaped: there are fewer
answers.

### Mission 6: Article Nine (election eve)
**Cold open (news).**
- Morrow, on ANN, invokes Article 9 after "credible intelligence of an insurrectionist cell within the Protective Service".
- The election is postponed.
- Warrants are issued for Reyes, Okafor and "an unnamed agent".
- Varga is in "protective custody". In reality she is at Ridgeline with her detail.

**Setting.** Varga is recording a broadcast from the range office with the evidence (the credential, plus Hollis'
statement if he was arrested). ISD tactical teams arrive. They are a mix of:
- ISD officers who believe they are arresting traitors (suspects, "standdown" 0.7-0.9 on a command, especially after Varga's
  broadcast line goes out on their radios);
- Cardinal contractors (hostiles, who attack on their own).

**Beats.**
1. Approach: 4-6 armed figures across the field. The verbal command matters: officers stand down, and Cardinal opens fire.
   Shooting a complying officer is a Surrendered ruling. The game counts it, and so does the ending.
2. Varga's line goes out on the ISD band (a world + radio line): "Officers of the Directorate. My name is Elena Varga. You
   were told I'm a hostage. I'm not. Put your weapons down and listen." Remaining officers lower their weapons (a scripted
   surrender if they are still up).
3. Morrow arrives in person with 2 Cardinal bodyguards at the lake shed, 120-160 m. The bodyguards attack.
4. Morrow alone, pistol in hand, pointed down (LowReady). He gives a monologue of 3-4 world lines: "Do you know what this
   country looks like without someone willing to do this?" Then the script makes him surrender.
   - Shooting him during the monologue (LowReady, not a threat) is Premature, and the flag `morrow` = "killed".
   - After the surrender, it is a Surrendered ruling, and the flag `morrow` = "executed".
   - Holding fire gives the flag `morrow` = "arrested".
   - If the player never commands and keeps aiming, Morrow raises the pistol at the end of the monologue. Shooting him then
     is Justified, and the flag `morrow` = "killed_justified".
5. Varga's broadcast goes out. Reyes: "Package secure. Count's secure."

## Endings (campaign.json "endings", evaluated in order)
1. **EMERGENCY RULE** (the reckless ending): `total:civ_hits>=2 || total:unjustified>=3`.
   - Morrow's office releases helmet-cam footage of an APS agent's unjustified shots.
   - The broadcast is called "the statement of a coup plotter". Article 9 stays in force.
   - The election is "postponed until conditions allow". You are arrested at Ridgeline.
   - Mendel visits the jail: "When not to, kid. I told you."
2. **THE MANDATE** (the best ending): `flag:morrow=arrested && total:unjustified==0`.
   - Morrow is arraigned. His trial exposes QUIET BALLOT and the Cardinal contracts. Article 9 is lifted in 72 hours.
   - The election is held 11 days late, and Arland votes. The game never says who won: "Whoever won, they won it by ballots."
   - Reyes offers you a permanent place on the detail.
3. **MARTYR'S SHADOW** (the bittersweet ending, the default otherwise).
   - Morrow is dead, or the case has holes (unjustified rulings, Hollis dead).
   - The election goes ahead, but without Morrow's testimony the network survives. Cardinal is renamed and re-contracted.
   - Varga: "We got the vote back. We didn't get the truth." Okafor finds a new contract with a familiar logo.

Mission failures (the VIP hit, the player down, a failed course) are a retry, never an ending.

## Tone rules
- Grounded and procedural, in the radio language of the research report.
- No gore emphasis in the script. The game's realism shows the cost on its own.
- The villains are human: Morrow believes he is saving the country, and Hollis did it for debt.
- No real-world party, ideology or person is referenced, and no current-events parallels are written into lines.
