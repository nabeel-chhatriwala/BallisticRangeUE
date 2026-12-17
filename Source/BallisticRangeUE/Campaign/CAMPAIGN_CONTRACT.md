# WAVE 13 (2026-12-05): CAMPAIGN "MANDATE"

The user asked: "Research and build a political based campaign mode for my gun range game, then implement the story in the
engine", and: "spin up subagents".

- Research: `~/reports/campaign_research/{narrative,training}.md`.
- Story: `Config/BRData/Campaign/STORY.md`.
- Data language: `Config/BRData/Campaign/SCHEMA.md`.
- Brief: `~/.cache/ue_destruction/wave13/BRIEF_COMMON.md`.
- Status: `~/.cache/ue_destruction/wave13/<area>/STATUS.md`. Board prefix: "W13 <AREA>".

## Headers (LEAD, ADD-only; the LEAD stubs compile and each owner replaces its stub .cpp)
| header | owner of the .cpp | what |
|---|---|---|
| `Campaign/BRCampaignTypes.h` | (types only) | roles, difficulty, rulings, objectives, judgment events, codex, chapter / briefing / debrief / ending / subtitle data, hostile shot / player hit; delegates |
| `Campaign/BRCampaignSubsystem.h` | CORE | screens API (chapters, briefing, codex, prologue, ending, difficulty, new / continue), mission control (Start / Retry / Abort), HUD polling (objectives, timer, title, clock), events (OnMissionStarted / Ended, OnJudgment, OnObjectivesChanged, OnHostileShot, OnPlayerHit), flags, actor lookup; `BRMakeCampaignMode` |
| `Campaign/BRCampaignDialogue.h` | VOICE | queue / play / skip / stop lines; channels radio / world / news / briefing / player; speaker binding (world lines, lip sync); subtitles; OnLineStarted / Finished |
| `Human/BRHostileComponent.h` | HOSTILE | the role component on every mission person: held weapon / prop, threat state machine + timeline (judgment), scripted control (StartThreat, Surrender, Hold, MoveTo, SetTarget, SetHeld), verbal commands, firing at targets |
| `Campaign/BRPlayerAgentComponent.h` | HOSTILE | the player's health / vest / hits / suppression, verbal command key (Middle mouse, Y), "agent down" |
| `UI/BRGameFlowSubsystem.h` EBRScreen | UI | + Campaign, Briefing, Debrief, MissionFailed, Codex, Ending |

LEAD edits that are already in place:
- `Game/BRModeSubsystem.cpp`: StartMode accepts "campaign" without listing it in the Modes screen, and calls
  `BRMakeCampaignMode`.
- `Config/BRData/body.json` "extensions" + "BRPlayerAgentComponent".

## Ownership
See the BRIEF_COMMON.md table.

## Binding rules
- The campaign is a range mode ("campaign"). It ends the previous mode, resets the range and owns the layout (off by
  default; a mission may set `env.layout`).
- Automation flags still skip the menu. Tests start missions with `br.campaign.Start <id> [diff=0|1|2]`.
- Judgment uses the hostile state AT THE TRIGGER PULL (`FBRShotOutcome::FireWorldTimeS`) and covers over-penetration
  (`Through`).
- Damage to the player happens only while `UBRPlayerAgentComponent::SetCombatEnabled(true)`. CORE sets it from the mission's
  `"combat"` and clears it at mission end. Free Range and the other modes are never affected.
- Any human hit by a hostile other than the player (the VIP, agents) collapses WITHOUT a wound.
- Key H does nothing in a campaign mission (CORE's runtime consumes it). The pause menu holds Restart / Abort.
- Middle mouse and Y are the verbal command (UBRPlayerAgentComponent). Every other key keeps its meaning.
