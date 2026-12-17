from pathlib import Path
import json, collections
C = collections.OrderedDict()
C["_doc"] = "LEAD wave 13: the MANDATE campaign. Schema: SCHEMA.md; story: STORY.md. CORE reads it at each mission start (hot reload)."
C["id"] = "mandate"
C["title"] = "MANDATE"
C["tagline"] = "Protect the candidate. Protect the count."
C["acts"] = {"1": "Act I — The Detail", "2": "Act II — The Rally", "3": "Act III — Mandate"}
C["chapters"] = ["m1_qualification", "m2_open_day", "m3_counterwatch", "m4_lakeside", "m5_custody", "m6_article_nine"]
C["characters"] = {
 "player": {"name": "You", "callsign": "WARDEN SIX", "color": "#E8E8E8",
   "voice": "Adult agent, late 20s to 30s, gender-neutral mid-low register, loud, firm, controlled command voice, outdoors, no panic."},
 "reyes": {"name": "Dana Reyes", "title": "Special Agent in Charge", "callsign": "WARDEN ACTUAL", "color": "#7FB8FF",
   "voice": "Woman, mid-40s, low and calm, dry humour, clipped professional radio delivery, slight rasp, never shouts unless it matters."},
 "mendel": {"name": "Gus Mendel", "title": "Range Master", "callsign": "RANGE", "color": "#E6C27A",
   "voice": "Man, early 60s, gravelly, unhurried, old-school firearms instructor, warm under the gruffness, slight smoker's rasp."},
 "varga": {"name": "Elena Varga", "title": "Senator", "callsign": "PACKAGE", "color": "#F2A65A",
   "body": "human_f02", "voiceBase": "f02",
   "voice": "Woman, mid-50s, mature, slightly husky, smoky voice with a northern English accent (the f02 human voice), an orator's cadence, confident and wry, a little hoarse from weeks of campaigning."},
 "okafor": {"name": "Teo Okafor", "title": "Counter-sniper", "callsign": "OVERWATCH", "color": "#8FD694",
   "voice": "Man, early 30s, soft-spoken, precise and calm, quiet confidence, light humour, measured pace."},
 "hollis": {"name": "Mark Hollis", "title": "Deputy detail leader", "callsign": "WARDEN TWO", "color": "#B4A7F5",
   "body": "human_m04h", "voiceBase": "m04",
   "voice": "Man, mid-30s to 40s, firm, clear, mid-low baritone with a slight Hispanic American accent (the m04 human voice); friendly, confident team-guy energy; when cornered, brittle and panicked."},
 "morrow": {"name": "Silas Morrow", "title": "Deputy Director, ISD", "callsign": "", "color": "#D9534F",
   "body": "human_m03", "voiceBase": "m03",
   "voice": "Man, late 50s to 60s, soft, slightly hoarse older voice with a light Mandarin Chinese accent in fluent, cultured English (the m03 human voice); measured, paternal, never raises his voice, quietly certain."},
 "anchor": {"name": "Priya Sandoval", "title": "ANN", "callsign": "ANN", "color": "#C9D1D9",
   "voice": "Woman, mid-30s, crisp, neutral broadcast news delivery, clear diction, studio quality."},
 "cardinal": {"name": "Magpie", "title": "Cardinal team leader", "callsign": "MAGPIE", "color": "#FF6B6B",
   "voice": "Man, 40s, flat, cold, professional military radio voice, terse."},
 "isd": {"name": "Directorate officer", "title": "ISD tactical", "callsign": "", "color": "#A0A0A0",
   "body": "human_m02", "voiceBase": "m02",
   "voice": "Man, mid-40s, deep, resonant, chesty bass-baritone, slightly raspy, warm Southern American accent (the m02 human voice); loud authoritative police-style commands, tense but disciplined."}
}
C["score"] = {
 "rulings": {"Justified": 100, "JustifiedLate": 50, "Premature": -150, "Surrendered": -300, "Excessive": -100, "Civilian": -250, "Agent": -400, "Vip": -1000},
 "courseWeight": 4.0, "objectiveBonus": 100, "playerHit": -25,
 "timeBonus": {"par": 0, "perSecond": 0},
 "civilianDeathFails": True,
 "grades": {"S": 1200, "A": 900, "B": 600, "C": 300}
}
C["prologue"] = {"text": "Thirty days before Arland's first presidential election since the late President Aldane's stroke, the front-runner promises to end the Interior Security Directorate's emergency powers. The Directorate says the threats have never been higher.\n\nYou are a newly trained agent of the Arland Protective Service. Today you qualify.",
 "lines": ["anchor_pro_01", "anchor_pro_02", "anchor_pro_03", "anchor_pro_04"]}
C["evidence"] = [
 {"id": "ev_witness", "label": "The open-day decoy's statement", "from": "m2_open_day", "lost": "The decoy was shot. He never talked."},
 {"id": "ev_credential", "label": "The lakeside rifleman's ISD credential", "from": "m4_lakeside", "lost": ""},
 {"id": "ev_driver", "label": "The getaway driver's testimony", "from": "m4_lakeside", "lost": "The driver did not survive."},
 {"id": "ev_locker", "label": "The rifle and the chain of custody", "from": "m5_custody", "lost": "The locker was destroyed."},
 {"id": "ev_hollis", "label": "Mark Hollis' confession", "from": "m5_custody", "lost": "Hollis is dead or gone."},
 {"id": "ev_morrow", "label": "Silas Morrow, alive and in custody", "from": "m6_article_nine", "lost": "Morrow will never testify."}
]
C["endings"] = [
 {"id": "emergency", "title": "EMERGENCY RULE",
  "when": "total:civ_hits>=2 || total:unjustified>=3 || flag:morrow=executed",
  "text": "Forty-eight hours after the broadcast, the Directorate released helmet-camera footage from Ridgeline: a Protective Service agent firing on people who were not a threat.\n\nIt was all anyone talked about. The Senator's broadcast became \"the statement of a coup plotter\". Article Nine stayed in force. The election was postponed \"until conditions allow\".\n\nThey arrested you at the range, in front of the plate rack where your name was on the wall.",
  "lines": ["anchor_end_emergency_01", "anchor_end_emergency_02", "mendel_end_emergency"],
  "fates": [
   {"name": "Dana Reyes", "text": "Suspended, then charged with conspiracy. Awaiting a trial date that keeps moving."},
   {"name": "Teo Okafor", "text": "Left the country before the warrants were served. Sends a postcard every year, unsigned."},
   {"name": "Gus Mendel", "text": "Took your name off the wall himself. Still visits on Sundays."},
   {"name": "Elena Varga", "text": "Under house arrest \"for her protection\". Her movement fractured within a month."},
   {"name": "Silas Morrow", "text": "Promoted to Director under the emergency. He gave the eulogy for the Protective Service."}]},
 {"id": "mandate", "title": "THE MANDATE",
  "when": "flag:morrow=arrested && flags:ev_>=4 && total:unjustified<=1",
  "text": "Silas Morrow was arraigned on a grey Monday. His trial ran for nine weeks, and it opened every door he had kept shut: Quiet Ballot, the Cardinal contracts, the names.\n\nArticle Nine was lifted at midnight. Eleven days late, Arland voted, more of it than ever had before.\n\nWhoever won, they won it by ballots.",
  "lines": ["anchor_end_mandate_01", "anchor_end_mandate_02", "reyes_end_mandate"],
  "fates": [
   {"name": "Dana Reyes", "text": "Cleared and promoted to lead the Candidate Protection Division. Kept the Warden callsigns."},
   {"name": "Teo Okafor", "text": "Testified for two days about a boathouse roof and the afternoon sun. The jury understood."},
   {"name": "Gus Mendel", "text": "Your name is on the wall. He added a second line under it: \"knew when not to\"."},
   {"name": "Elena Varga", "text": "Spent election night counting with the volunteers. Her first act was to sign the audit."},
   {"name": "Silas Morrow", "text": "Convicted. He asked to read the verdict himself. He did not raise his voice."}]},
 {"id": "closed", "title": "CLOSED DOORS",
  "when": "true",
  "text": "The election went ahead a week late, and the vote was counted. But without a living witness at the top, the case collapsed into \"a rogue faction, now dismantled\".\n\nCardinal Group changed its name and its board, and kept its contracts. Quiet Ballot became a rumour, then a joke, then nothing.\n\nThe country got its vote back. It did not get the truth.",
  "lines": ["anchor_end_closed_01", "anchor_end_closed_02", "varga_end_closed"],
  "fates": [
   {"name": "Dana Reyes", "text": "Quietly reassigned to a regional office. Keeps a box of files under her desk."},
   {"name": "Teo Okafor", "text": "Took a private contract a year later. The logo on the badge looked familiar."},
   {"name": "Gus Mendel", "text": "Retired. Left the plate rack to the range, and a note for you."},
   {"name": "Elena Varga", "text": "Won the argument and lost the investigation. Still asks, in every speech, who sent them."},
   {"name": "Silas Morrow", "text": "Buried with honours the Directorate insisted on. The files went with him."}]}
]
C["codex"] = [
 {"id": "arland", "title": "The Commonwealth of Arland", "category": "World", "unlock": "start",
  "body": "A mid-sized parliamentary republic. Capital: Halden. Presidential elections every six years.\n\nPresident Aldane's stroke eight months ago left Acting President Conrad Hale as caretaker. Hale is not standing for election."},
 {"id": "varga", "title": "Senator Elena Varga", "category": "People", "unlock": "m1_qualification",
  "body": "Senator for the Halden Valley, former chief prosecutor, leader of the cross-party Civic Renewal movement.\n\nPlatform: let the Interior Security Directorate's \"temporary\" emergency powers expire as the law requires, and audit the Directorate's private security contracts.\n\nThreat assessment: elevated. Detail size: 12."},
 {"id": "isd", "title": "Interior Security Directorate", "category": "Organisations", "unlock": "m1_qualification",
  "body": "Arland's internal security ministry. Its emergency powers were granted \"temporarily\" eleven years ago and renewed by administrative order every year since.\n\nThe Protective Service is funded through the Directorate's budget, and its details are vetted by the Directorate's operations office."},
 {"id": "aps", "title": "Arland Protective Service", "category": "Organisations", "unlock": "m1_qualification",
  "body": "Protects officials and candidates. Motto: \"Stand between.\"\n\nThe Candidate Protection Division assigns each presidential candidate a detail under a Special Agent in Charge. Callsign families are chosen by the detail leader. SAC Reyes' details use WARDEN."},
 {"id": "morrow", "title": "Deputy Director Silas Morrow", "category": "People", "unlock": "m2_open_day",
  "body": "Thirty-one years in the Directorate. Head of operations since the emergency began. Widowed, no children, an amateur cellist.\n\nPublic position: the emergency powers have prevented \"at least nineteen attacks\". None of the nineteen has ever been made public."},
 {"id": "cardinal", "title": "Cardinal Group", "category": "Organisations", "unlock": "m3_counterwatch",
  "body": "A private security contractor founded by former Directorate officers. Its contracts are classified under the emergency powers.\n\nRecent award: perimeter security for public campaign events, as a Directorate subcontract."},
 {"id": "ev_witness", "title": "Statement: the open-day decoy", "category": "Evidence", "unlock": "flag:m2_witness=alive",
  "body": "\"A man paid me five hundred marks. Said wave it around, look scary, run when they shout. He had a lanyard, the green and grey one. Directorate. I thought it was a prank show. I swear I thought it was a prank show.\""},
 {"id": "ev_credential", "title": "Exhibit: ISD credential", "category": "Evidence", "unlock": "m4_lakeside",
  "body": "Recovered from the vest of the lakeside rifleman. Interior Security Directorate field credential, magnetic strip intact, issued fourteen months ago. Issuing office: Operations."},
 {"id": "ev_driver", "title": "Statement: the driver", "category": "Evidence", "unlock": "flag:m4_driver=alive",
  "body": "\"I drive. That's all. Cardinal pays me to drive. The team leader is Magpie. Magpie takes orders from a man he calls the Gardener. Everybody knows who the Gardener is. Nobody says it.\""},
 {"id": "quiet_ballot", "title": "QUIET BALLOT", "category": "Transcripts", "unlock": "flag:hollis=arrested",
  "body": "From the interview of Agent Mark Hollis:\n\n\"It was never about killing her. Not necessarily. It was about the attempt. A real attempt, on camera, blamed on the fringe. That's all Article Nine needs. If she lives, she's the reason for the emergency. If she dies... it's simpler. Morrow said either way the vote doesn't happen. I owed money. They said nobody would get hurt.\""},
 {"id": "article9", "title": "Article Nine", "category": "World", "unlock": "m5_custody",
  "body": "Constitution of the Commonwealth, Article 9(2): \"In a state of grave and imminent danger to the Commonwealth, the officer charged with internal security may, with the countersignature of the President, suspend the holding of elections until order is restored.\"\n\nThe Acting President's countersignature has never been made public."}
]
p = Path(__file__).with_name("campaign.json")
json.dump(C, open(p, "w"), indent=1, ensure_ascii=False)
print("ok", len(C["codex"]), "codex")
