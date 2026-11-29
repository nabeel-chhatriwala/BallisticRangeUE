// BRPlastic — local plastic deformation lattice for metal (WAVE 2). LEAD owns this header (PLASTIC may ADD);
// PLASTIC owns BRPlastic*.cpp. Pure C++, WORKER-THREAD SAFE per lattice. ResolveParams is game thread.
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRDestructionTypes.h"
#include "DynamicMesh/DynamicMesh3.h"

namespace BRMeshOps { struct FLocalHit; }   // PLASTIC addition (ImpulseHit)

namespace BRPlastic
{
	struct FParams
	{
		FName MaterialId;
		EBRDestMat Archetype = EBRDestMat::SheetMetal;
		double ThicknessCm = 0.12, DensityKgM3 = 7850.0;
		double YoungGPa = 200.0, YieldMPa = 250.0, UltimateStrain = 0.25;
		TMap<FName, double> Extra;        // further knobs from plastic.json
	};
	BALLISTICRANGEUE_API FParams ResolveParams(EBRDestMat Archetype, FName MaterialId);

	struct FBuildInput
	{
		const UE::Geometry::FDynamicMesh3* Mesh = nullptr;   // component-local cm
		FParams Params;
		FVector HitLocal = FVector::ZeroVector, HitNormalLocal = FVector::UpVector;
		double RadiusCm = 30.0;            // patch radius around the hit that gets a lattice
	};
	struct FLattice;   // opaque
	BALLISTICRANGEUE_API TSharedPtr<FLattice, ESPMode::ThreadSafe> Build(const FBuildInput& In);
	/** Bullet / blast / debris load on the patch (N*s over a contact radius, local space). */
	BALLISTICRANGEUE_API void Impulse(FLattice& L, const FVector& LocalPos, const FVector& LocalDir, double ImpulseNs, double ContactRadiusCm);
	/** Advances the lattice; returns true while it is still moving (call ApplyToMesh after). */
	BALLISTICRANGEUE_API bool Step(FLattice& L, double Dt);
	/** Writes the permanent + elastic displacement into the embedded vertices of Mesh; false if nothing moved. */
	BALLISTICRANGEUE_API bool ApplyToMesh(const FLattice& L, UE::Geometry::FDynamicMesh3& Mesh);
	struct FTear { FVector PosLocal = FVector::ZeroVector; FVector DirLocal = FVector::ForwardVector; double LenCm = 0.0; double Strain = 0.0; };
	/** Tears that opened since the last call (caller runs BRMeshOps::TearAt for each). */
	BALLISTICRANGEUE_API void TakeTears(FLattice& L, TArray<FTear>& Out);

	// ─── PLASTIC additions (the LEAD API above is unchanged) ─────────────────────────────────────────────────────────────
	// Semantics (see BRPlastic.cpp header): an FLattice is a per-component plastic SOLVER STATE. Loads (Impulse /
	// ImpulseHit) queue up; ApplyToMesh (worker, owns the mesh) builds a load-sized local lattice from the CURRENT mesh
	// (holes cut by ApplyDamage included), solves within a CPU budget and writes the dent; Step continues an unsettled
	// lattice. Permanent deformation lives in the mesh; accumulated plastic strain in the vertex attribute "BRPlasticEps",
	// so a lattice can be rebuilt anywhere later (dents accumulate, damaged metal tears sooner). FTear.PosLocal = start
	// of the tear (the end nearer an existing hole), DirLocal = unit direction along the crack, LenCm = length.
	/** Preferred load for bullets / blasts: LH = the FLocalHit given to ApplyDamage (local point / dir, World mass + speed,
	 *  Pen exit speed + deposited energy, ThicknessCm). ImpulseNs / ContactRadiusCm as for Impulse. bBlast: blast load
	 *  (pressure impulse over the contact radius, applied along the surface normals). */
	BALLISTICRANGEUE_API void ImpulseHit(FLattice& L, const BRMeshOps::FLocalHit& LH, double ImpulseNs, double ContactRadiusCm, bool bBlast);
	/** Blast with a known source: incident specific impulse (Pa*s, e.g. BRBlast::Peak at DistM) from LocalSource. */
	BALLISTICRANGEUE_API void BlastImpulse(FLattice& L, const FVector& LocalSource, const FVector& LocalPatchPoint, double IncidentImpulsePaS, double DistM);
	/** Runs the solver to rest now (bounded by plastic.json solver.finishBudgetMs) and writes it; false if nothing moved. */
	BALLISTICRANGEUE_API bool Finish(FLattice& L, UE::Geometry::FDynamicMesh3& Mesh);
	BALLISTICRANGEUE_API bool IsSettled(const FLattice& L);       // no queued load, no motion: collision may be refreshed
	BALLISTICRANGEUE_API FBox BoundsLocal(const FLattice& L);     // region the current / last lattice may move (local cm)
	/** Plastic.json gate: does this material / gauge get a lattice at all (SheetMetal; SteelPlate up to maxPlateCm). */
	BALLISTICRANGEUE_API bool WantsLattice(const FParams& P, float ThicknessCm);
	struct FStats
	{
		int32 Builds = 0, Nodes = 0, Loads = 0, Embedded = 0, Splits = 0, Tears = 0;
		int64 Substeps = 0;
		double BuildMs = 0, SolveMs = 0, WriteMs = 0, MaxDispCm = 0, MaxStrain = 0, PlasticWorkJ = 0, PatchRadiusCm = 0, SpacingCm = 0;
		bool bActive = false;
	};
	BALLISTICRANGEUE_API FStats GetStats(const FLattice& L);
	BALLISTICRANGEUE_API FString Describe(const FLattice& L);
}
