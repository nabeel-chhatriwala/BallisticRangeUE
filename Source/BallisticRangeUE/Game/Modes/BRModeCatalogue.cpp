// BRModeCatalogue.cpp — W6 MODES: the mode list the menu shows (names, options, briefings). Drill names come from
// Config/BRData/Modes/drills.json so new drills show up with no code.
#include "Game/Modes/BRModeRuntime.h"

#include "Dom/JsonValue.h"

using namespace BRModes;

namespace
{
FBRModeOption Opt(const TCHAR* Key, const TCHAR* Label, const TArray<FString>& Vals, const TArray<FString>& Labs, int32 Def, const TCHAR* Help)
{
	FBRModeOption O;
	O.Key = FName(Key);
	O.Label = T(Label);
	O.Values = Vals;
	for (const FString& L : Labs) O.Labels.Add(T(L));
	O.Default = Def;
	O.Help = T(Help);
	return O;
}
}

void BRBuildModeCatalogue(TArray<FBRModeInfo>& Out)
{
	Out.Reset();
	{
		FBRModeInfo M;
		M.Id = "free";
		M.Name = T(TEXT("Free Range"));
		M.Category = T(TEXT("Sandbox"));
		M.Description = T(TEXT("The whole range as it stands: every steel plate, paper target, melon, binary target and human target. No score, no rules."));
		M.Briefing = T(TEXT("Everything is live: steel and paper from 7 m to 2000 m, melons and binary targets on their stands, and six human targets.\n"
		                    "H resets the range. The panel shows the shot count, the last shot's range, impact velocity and energy, and the hit count.\n"
		                    "Use the Humans screen to change the number, distance and variants of the human targets."));
		M.SuggestedGuns = {"ar15", "m700"};
		Out.Add(M);
	}
	{
		FBRModeInfo M;
		M.Id = "drills";
		M.Name = T(TEXT("Pistol / Carbine Drills"));
		M.Category = T(TEXT("Training"));
		M.Description = T(TEXT("Timed drills on IPSC paper and steel in the near bay: Bill Drill, El Presidente, Failure to Stop, 1-5 and the Plate Rack. Hit factor, splits and personal bests."));
		M.Briefing = T(TEXT("The timer runs like a match: 'Shooter ready', 'Standby', a random 1-4 s delay, then the beep. Time starts at the beep and stops at your last shot.\n"
		                    "Scoring (USPSA / IPSC): A zone 5, C 3, D 1; each required hit you miss costs 10 points (Mike); hit factor = points / time. The Plate Rack is scored on time, +3 s per missed shot (Steel Challenge).\n"
		                    "H restarts the drill. Splits are shown for every shot; your personal best is saved per drill, distance and target."));
		TArray<FString> Ids, Names;
		if (TSharedPtr<FJsonObject> J = LoadModeJson(TEXT("drills.json")))
		{
			const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
			if (J->TryGetArrayField(TEXT("drills"), Arr))
			{
				for (const TSharedPtr<FJsonValue>& V : *Arr)
				{
					if (const TSharedPtr<FJsonObject>* D = nullptr; V->TryGetObject(D) && D)
					{
						Ids.Add((*D)->GetStringField(TEXT("id")));
						Names.Add((*D)->GetStringField(TEXT("name")));
					}
				}
			}
		}
		if (Ids.Num() == 0) { Ids = {TEXT("bill")}; Names = {TEXT("Bill Drill")}; }
		M.Options.Add(Opt(TEXT("drill"), TEXT("Drill"), Ids, Names, 0, TEXT("Which drill to run.")));
		M.Options.Add(Opt(TEXT("distance"), TEXT("Distance"), {TEXT("default"), TEXT("7"), TEXT("15"), TEXT("25")}, {TEXT("Drill default"), TEXT("7 m"), TEXT("15 m"), TEXT("25 m")}, 0, TEXT("Overrides the drill's target distance.")));
		M.Options.Add(Opt(TEXT("targets"), TEXT("Targets"), {TEXT("default"), TEXT("paper"), TEXT("steel")}, {TEXT("Drill default"), TEXT("Paper"), TEXT("Steel")}, 0, TEXT("IPSC paper or IPSC steel silhouettes.")));
		M.SuggestedGuns = {"p17", "ar15"};
		Out.Add(M);
	}
	{
		FBRModeInfo M;
		M.Id = "longrange";
		M.Name = T(TEXT("Long Range Precision"));
		M.Category = T(TEXT("Challenge"));
		M.Description = T(TEXT("Steel from 100 m to 2000 m with wind. A spotter calls every impact in mils; hits far out and on the first round score more."));
		M.Briefing = T(TEXT("Engage the steel in order, nearest first. Each target gives you the chosen number of rounds; a hit moves you on to the next plate.\n"
		                    "The spotter reports where each shot landed relative to your point of aim (mils, 1 mil = 3.44 MOA) and suggests the correction. Dial it on the turrets (arrow keys) or hold it.\n"
		                    "Points = 10 x (distance / 100 m)^0.5, times 1.5 / 1.0 / 0.6 / 0.4 / 0.3 for a hit on the 1st / 2nd / 3rd / 4th / 5th round, times a wind factor. H restarts."));
		M.Options.Add(Opt(TEXT("wind"), TEXT("Wind"), {TEXT("off"), TEXT("on"), TEXT("strong")}, {TEXT("Off"), TEXT("Light (4 m/s)"), TEXT("Strong (9 m/s)")}, 1, TEXT("Crosswind from the right.")));
		M.Options.Add(Opt(TEXT("set"), TEXT("Distances"), {TEXT("near"), TEXT("far"), TEXT("all")}, {TEXT("Near 100-500 m"), TEXT("Far 600-2000 m"), TEXT("All 100-2000 m")}, 0, TEXT("Which steel plates are in the course.")));
		M.Options.Add(Opt(TEXT("shots"), TEXT("Shots per target"), {TEXT("1"), TEXT("2"), TEXT("3"), TEXT("5")}, {TEXT("1"), TEXT("2"), TEXT("3"), TEXT("5")}, 2, TEXT("Rounds you get at each plate.")));
		M.SuggestedGuns = {"m700", "m82"};
		Out.Add(M);
	}
	{
		FBRModeInfo M;
		M.Id = "zeroing";
		M.Name = T(TEXT("Zeroing"));
		M.Category = T(TEXT("Training"));
		M.Description = T(TEXT("Shoot a group on the 25 m or 100 m paper, get its size, its centre offset in mils and MOA, and the turret correction."));
		M.Briefing = T(TEXT("Fire the shots of the group at the aim point of the paper target. After the last shot the mode reports extreme spread, mean radius, and the offset of the group centre from the target centre.\n"
		                    "Turret advice is the opposite of the offset: dial UP if the group is low, RIGHT if it is left. Elevation and windage turrets are in 0.1 mil clicks (arrow keys). H starts a new group."));
		M.Options.Add(Opt(TEXT("distance"), TEXT("Distance"), {TEXT("25"), TEXT("100")}, {TEXT("25 m"), TEXT("100 m")}, 1, TEXT("Paper target distance.")));
		M.Options.Add(Opt(TEXT("group"), TEXT("Shots per group"), {TEXT("3"), TEXT("5")}, {TEXT("3"), TEXT("5")}, 0, TEXT("Group size.")));
		M.SuggestedGuns = {"ar15", "m700"};
		Out.Add(M);
	}
	{
		FBRModeInfo M;
		M.Id = "lab";
		M.Name = T(TEXT("Ballistics Lab"));
		M.Category = T(TEXT("Lab"));
		M.Description = T(TEXT("One human target at a chosen distance and a forensic-style wound report after each hit: path through structures, bleeding, incapacitation clock, vitals."));
		M.Briefing = T(TEXT("A single generated adult figure stands at the chosen distance, facing the bench. After each hit the panel reports the cartridge, impact velocity and energy, the structures crossed with depth, whether the projectile exited, deposited energy, the vessels bleeding with their rate, and the incapacitation clock.\n"
		                    "Vitals (blood volume, mean arterial pressure, consciousness) are sampled over time. Press Enter to close the run and see the full report; H resets the target.\n"
		                    "This is a clinical, education-style readout. All figures are generated and fictional."));
		M.Options.Add(Opt(TEXT("distance"), TEXT("Distance"), {TEXT("7"), TEXT("15"), TEXT("25"), TEXT("50"), TEXT("100")}, {TEXT("7 m"), TEXT("15 m"), TEXT("25 m"), TEXT("50 m"), TEXT("100 m")}, 0, TEXT("Distance from the bench.")));
		M.Options.Add(Opt(TEXT("variant"), TEXT("Figure"), {TEXT("m01"), TEXT("m02"), TEXT("m03"), TEXT("m04"), TEXT("f01"), TEXT("f02"), TEXT("f03")}, {TEXT("Male 1"), TEXT("Male 2"), TEXT("Male 3"), TEXT("Male 4"), TEXT("Female 1"), TEXT("Female 2"), TEXT("Female 3")}, 0, TEXT("Generated fictional adult.")));
		M.Options.Add(Opt(TEXT("pose"), TEXT("Pose"), {TEXT("standing")}, {TEXT("Standing")}, 0, TEXT("The human system supports a standing target.")));
		M.Options.Add(Opt(TEXT("window"), TEXT("Vitals window"), {TEXT("30"), TEXT("60"), TEXT("120")}, {TEXT("30 s"), TEXT("60 s"), TEXT("120 s")}, 1, TEXT("How long vitals are recorded after the first hit.")));
		M.SuggestedGuns = {"p17", "ar15", "m700"};
		Out.Add(M);
	}
	{
		FBRModeInfo M;
		M.Id = "humans";
		M.Name = T(TEXT("Human Targets"));
		M.Category = T(TEXT("Training"));
		M.Description = T(TEXT("Human targets in lanes at varied distances. Per target: hits and time to incapacitation; overall accuracy."));
		M.Briefing = T(TEXT("The chosen number of generated human targets stand in lanes: you can see every one from the bench. Engage them as you like.\n"
		                    "The run records, per target, the number of hits, the time from the first hit to incapacitation and the cause, plus your overall accuracy (hits / shots). It finishes when every target is incapacitated, or press Enter. H restarts."));
		M.Options = BRModes::HumanOptionList();
		M.Options[0].Default = 4;
		M.SuggestedGuns = {"p17", "ar15"};
		Out.Add(M);
	}
	{
		FBRModeInfo M;
		M.Id = "demolition";
		M.Name = T(TEXT("Demolition"));
		M.Category = T(TEXT("Sandbox"));
		M.Description = T(TEXT("Binary targets, melons, glass, drums and blocks laid out in presets. Destroy them all: objects, explosives triggered, time."));
		M.Briefing = T(TEXT("Pick a preset layout. The score counts objects destroyed, binary targets triggered and the time from your first shot to the last object. Press Enter when you are done, or the run closes when everything is gone. H restarts the layout."));
		M.Options.Add(Opt(TEXT("preset"), TEXT("Layout"), {TEXT("pyro"), TEXT("melons"), TEXT("glass"), TEXT("yard"), TEXT("all")}, {TEXT("Binary targets"), TEXT("Melon alley"), TEXT("Glass house"), TEXT("Barrel yard"), TEXT("Everything")}, 4, TEXT("The objects to destroy.")));
		M.SuggestedGuns = {"ar15", "m700", "m82"};
		Out.Add(M);
	}
}
