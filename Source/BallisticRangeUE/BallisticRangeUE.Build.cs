// Copyright Epic Games, Inc. All Rights Reserved.

using System.IO;
using UnrealBuildTool;

public class BallisticRangeUE : ModuleRules
{
	public BallisticRangeUE(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"AIModule",
			"StateTreeModule",
			"GameplayStateTreeModule",
			"UMG",
			"Slate"
		});

		PrivateDependencyModuleNames.AddRange(new string[] { "Json" }); // Json: ballistics parity automation test
		PrivateDependencyModuleNames.AddRange(new string[] { "Landscape", "AssetRegistry", "RenderCore", "RHI" }); // terrain agent: Terrain/RangeTerrainEditorLibrary (editor-only code under WITH_EDITOR)
		PrivateDependencyModuleNames.Add("Foliage"); // ENV2 agent: Terrain/RangeEnv2Library (LandscapeEdit.h includes InstancedFoliageActor.h)

		PublicDependencyModuleNames.AddRange(new string[] { "GeometryCore", "GeometryFramework", "DynamicMesh", "MeshConversion", "MeshDescription", "StaticMeshDescription", "GeometryAlgorithms", "PhysicsCore" }); // Destruction/
		PrivateDependencyModuleNames.Add("Chaos"); // LEAD wave 3: TERRAIN (TerrainDig/: landscape collision heightfield swap)
		PrivateDependencyModuleNames.Add("PhysicsControl"); // LEAD wave 4: BODYPHYS (Human/: powered ragdoll, Physics Control component)
		PrivateDependencyModuleNames.AddRange(new string[] { "SlateCore", "ApplicationCore" }); // ASK: in-game chat (Ask/SBRAskChat, input preprocessor); Lua is compiled by Script/BRLuaCore.c
		PrivateDependencyModuleNames.Add("MoviePlayer"); // LEAD wave 14: CORE campaign travel loading screen (GetMoviePlayer()->SetupLoadingScreen)

		PublicIncludePaths.AddRange(new string[] {
			"BallisticRangeUE",
			"BallisticRangeUE/Variant_Horror",
			"BallisticRangeUE/Variant_Horror/UI",
			"BallisticRangeUE/Variant_Shooter",
			"BallisticRangeUE/Variant_Shooter/AI",
			"BallisticRangeUE/Variant_Shooter/UI",
			"BallisticRangeUE/Variant_Shooter/Weapons",
			"BallisticRangeUE/Ballistics"
		});

		// Engine-independent C++17 ballistics solver (Source/BallisticCore). Its .cpp files are compiled by
		// Ballistics/BallisticCoreCompile.cpp; only this module's private code includes its headers.
		PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "..", "BallisticCore"));

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });

		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
