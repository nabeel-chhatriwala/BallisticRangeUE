// W9 MHCLOTH (2026-11-29): photoreal clothing / body-skin material overrides, data-driven by
// Config/BRData/Human/clothing.json (owner MHCLOTH):
//   { "enabled": bool, "cpdBase": 8, "variation": {...},
//     "variants": { "<variant>": { "slots": { "<material slot name>": "<MaterialInstance path>" }, "wear": f, "dirt": f, ... } },
//     "skin": { "enabled": bool, "variants": { "<variant>": { "slots": { "skin": "<MI path>" } } } } }
// ABRHumanTarget::BuildFromVariant calls ApplyToComponent on the leader and on every Leader-Pose section right after
// SetSkeletalMesh and BEFORE RegisterComponent / the area components' BeginPlay, so SLICE (ReparentMaterials) and BLOOD
// (InitSets / PrepareMids) see these instances as the slot materials and build their MIDs from them exactly as before.
// "enabled": false (or no file) = no-op = the shipped look. The cvar br.cloth.Force (-1 json, 0 off, 1 on) overrides the
// switch for A/B tests (applies to humans spawned afterwards, e.g. after key H).
// Per-human variation (no two shirts identical): Custom Primitive Data [cpdBase .. cpdBase+3] = seed, wear, dirt, lint on
// every component that received an override; the M_BRHC_* masters read them (defaults when unset).
// Console: br.cloth.Info (overrides per spawned human), br.cloth.Force <-1|0|1>.
#pragma once

#include "CoreMinimal.h"

class AActor;
class USkeletalMeshComponent;

namespace BRHumanCloth
{
	/** Overrides the slot materials of C for Variant from clothing.json (clothing + skin tables). Returns the number of slots
	 *  overridden (0 = disabled / no entry). Safe to call before RegisterComponent. */
	BALLISTICRANGEUE_API int32 ApplyToComponent(const AActor* Owner, FName Variant, USkeletalMeshComponent* C);

	/** True when the clothing table is active (json "enabled" unless br.cloth.Force says otherwise). */
	BALLISTICRANGEUE_API bool IsEnabled();
}
