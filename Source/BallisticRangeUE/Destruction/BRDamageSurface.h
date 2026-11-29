// BRDamageSurface — what a cut / impact looks like on the surface (WAVE 2). LEAD owns this header (SURFACE may ADD);
// SURFACE owns BRDamageSurface*.cpp. Game thread.
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRDestructionTypes.h"

class UWorld;
class UPrimitiveComponent;
class UMaterialInterface;
struct FBRMaterialDef;

namespace BRDamageSurface
{
	/** Impact mark (entry or exit) on Surface: material-specific crater / halo / chipped band / bare-metal ring with
	 *  depth (POM + pixel depth offset for the nearest ones), pooled. BRDestFx::Impact calls this instead of plain decals. */
	BALLISTICRANGEUE_API void AddImpactMark(UWorld* World, const FBRMaterialDef& Mat, const FBRDestHit& Hit, const FBRPenetration& Pen,
	                                        bool bExit, float DistM, UPrimitiveComponent* Surface);
	/** Material for faces a cut exposes (fresh wood fibre, concrete aggregate, bare metal, ...), triplanar so it needs no
	 *  UVs. Outer: the owning component (MIDs). Never null (falls back to a neutral material). */
	BALLISTICRANGEUE_API UMaterialInterface* InteriorMaterial(const FBRMaterialDef& Mat, UObject* Outer);
	/** A component was converted / re-meshed: let the surface system re-apply its damage halo to the new geometry. */
	BALLISTICRANGEUE_API void OnComponentReplaced(UPrimitiveComponent* OldComp, UPrimitiveComponent* NewComp);
	BALLISTICRANGEUE_API void ClearAll(UWorld* World);

	// ─── SURFACE additions (WAVE 2; data: Config/BRData/surface.json) ─────────────────────────────────────────────────
	/** True when AddImpactMark draws this material's impact marks (surface.json marks.<archetype>.enabled): BRDestFx then
	 *  skips its own crater / crack / powder / hole / stress decals for that hit (particles + sound stay with BRDestFx). */
	BALLISTICRANGEUE_API bool HandlesImpactMarks(const FBRMaterialDef& Mat);
	/** A piece came off Parent (debris / snapped part): marks + damage memory that lie on the piece move to it, marks left
	 *  floating where material vanished are dropped. Call after the piece's component is registered and placed. */
	BALLISTICRANGEUE_API void OnPieceDetached(UPrimitiveComponent* Parent, UPrimitiveComponent* Piece);
	/** A break / plane cut exposed new faces on Comp (snap, split): the exterior near the break edge gets the damaged band
	 *  (crushed / splintered / spalled), not a clean CG edge. BandCm 0 = surface.json default for the material. */
	BALLISTICRANGEUE_API void AddCutEdge(UPrimitiveComponent* Comp, const FVector& PointCm, const FVector& PlaneNormal, float BandCm = 0.f);
	/** A bullet perforated Comp but its geometry is not cut (yet / over the triangle budget / unconverted thin panel):
	 *  a masked see-through hole (lets light shafts through; Nanite-safe masked material). A later OnComponentReplaced
	 *  (the real cut arrived) drops these masks. */
	BALLISTICRANGEUE_API void AddPerforation(UPrimitiveComponent* Comp, const FVector& PointCm, const FVector& Dir, float RadiusCm);
	/** Optional, BEFORE the new component's ConfigureMaterialSet / RegisterComponent: wraps its material list in place
	 *  (per-component MIDs of the damage-band masters), so OnComponentReplaced needs no material swap (a swap rebuilds
	 *  the dynamic mesh's render proxy a second time in the conversion frame). */
	BALLISTICRANGEUE_API void PrepareMaterials(const FBRMaterialDef& Mat, TArray<UMaterialInterface*>& Mats, UPrimitiveComponent* NewComp);
	/** Live mark / halo counts for stats + the QA benchmark. */
	struct FStats { int32 Marks = 0, PomMarks = 0, Reliefs = 0, GlassQuads = 0, Surfaces = 0, WrappedSlots = 0; double LastMarkMs = 0.0, MaxMarkMs = 0.0; };
	BALLISTICRANGEUE_API FStats GetStats();
}
