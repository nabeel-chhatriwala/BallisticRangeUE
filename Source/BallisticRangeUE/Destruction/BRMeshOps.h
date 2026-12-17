// PURE geometry operations on FDynamicMesh3 (agent OPS owns BRMeshOps*.cpp). No UWorld / UObject access, so they are
// testable and may run off the game thread. All coordinates are in the mesh's LOCAL space, units = cm AFTER scale: the
// substrate bakes the component scale into the vertices (components have scale 1), so cm here are world cm.
//
// Implementation map (OPS):
//   BRMeshOpsPenetration.cpp  Penetrate(): terminal ballistics per material + published reference points
//   BRMeshOps.cpp             ApplyDamage(): per-material damage (dents, petalled holes, craters, spall, splinters,
//                             snapping members, shattering) built from the local toolkit
//   BRMeshOpsLocal.{h,cpp}    local geometry toolkit (region search, local welding, graded refinement, displacement,
//                             tunnels, attribute upkeep, noisy plane splits, Voronoi shattering, chunk generator)
//   BRMeshOpsTest.cpp         automation tests "BR.MeshOps.*"
//   (wave 3, MATS) BRMeshOpsDecimate.cpp Decimate(); BRMeshOpsPulp.cpp soft / organic "pulp" response (dmg.model "pulp");
//   BRMeshOpsSoil.cpp soil crater / dig (meshes + pure heightfield core); BRMeshOpsTestW3.cpp tests
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRDestructionTypes.h"
#include "DynamicMesh/DynamicMesh3.h"

namespace BRMeshOps
{
	struct FLocalHit
	{
		FVector3d Point, Normal, Dir;   // local space
		FBRDestHit World;               // original hit (speed / energy / calibre)
		FBRPenetration Pen;
		float ThicknessCm = 0.f;        // measured along Dir at Point (0 = open surface / unknown)
		int32 Seed = 0;
		// ─── OPS additions (defaults keep older callers valid) ───
		FVector3d UpLocal = FVector3d(0, 0, 1);  // world up expressed in mesh-local space (which half of a snapped member stays)
		// ─── MATERIALS (wave 2) additions ───
		/** Projectile nose: 0 = auto from the calibre table (mass + diameter match: 9x19 FMJ = round nose, 5.56 / .308 /
		 *  .50 = ogive), no match (fragments, debris) = blunt. 1 blunt, 2 hemispherical (round nose), 3 ogive, 4 wedge. */
		uint8 Nose = 0;
		/** PIPE sets this when PLASTIC's lattice already dented the sheet for this hit: sheet hits then only make the hole
		 *  / petals / tears (no procedural dish). */
		bool bSkipDish = false;
		/** MATS (wave 3, round 2): CORE sets this when the struck mesh is a free PIECE (a fragment): if the deposited energy
		 *  per kg of the piece reaches frag.breakJPerKg the whole piece breaks apart (brittle: granular chunks, wood: split
		 *  along the grain, plastic: shatter) instead of being chipped / holed. Small closed meshes (< 50 cm) qualify
		 *  without the flag. */
		bool bWholePiece = false;
	};

	struct FResult
	{
		bool bChanged = false;                          // Mesh was edited
		/** Pieces that separated from Mesh (same local space). The substrate turns them into physics debris. */
		TArray<UE::Geometry::FDynamicMesh3> Pieces;
		TArray<FVector> PieceVelocitiesCmS;             // local-space initial velocity per piece (same count)
		bool bDestroyed = false;                        // Mesh itself is now empty / fully replaced by Pieces
		/** MATS (wave 3): data material of each piece (same count as Pieces) or EMPTY. NAME_None = the parent's material.
		 *  Soil digs throw "soil_clump" pieces. */
		TArray<FName> PieceMaterialIds;
	};

	/** Damage Mesh for a hit on a material. InteriorMaterialID: material slot for newly exposed (cut) faces.
	 *  Material numbers come from Hit.World.MaterialId (data registry, game thread); see ResolveParams. */
	FResult ApplyDamage(UE::Geometry::FDynamicMesh3& Mesh, EBRDestMat Mat, const FLocalHit& Hit, int32 InteriorMaterialID);

	/** Terminal ballistics: depth / perforation / residual speed / damage radii for a material of ThicknessCm.
	 *  Uses Hit.MaterialId (resolved through the data registry; game thread). */
	FBRPenetration Penetrate(EBRDestMat Mat, const FBRDestHit& Hit, float ThicknessCm);

	// ─── OPS additions ───────────────────────────────────────────────────────────────────────────────────────────────

	/** Every number the models use for one material (data-driven core): the material def from Config/BRData/Materials
	 *  (base.json: density / strength / thicknessCm) + OPS knobs from penetration.json ("pen.*", "dmg.*"; a key missing
	 *  on the material falls back to the archetype's default material, then to the code default below).
	 *  Strength (resistance vs the archetype reference) scales: steel de Marre K by sqrt(S) (ballistic-limit energy x S),
	 *  Poncelet a and b by S (depth / S), concrete f'c by S. Plain values: safe to copy and use off the game thread. */
	struct FMaterialParams
	{
		FName Id;
		EBRDestMat Archetype = EBRDestMat::Soil;
		double Strength = 1.0, DensityKgM3 = 1000.0, DefaultThicknessCm = 1.0, MaxShellCm = 1e9;
		// pen: steel (de Marre, reference K before strength)
		double KLead = 0, KCore = 0, SteelCraterFrac = 0.22;
		// pen: Poncelet media (reference a [Pa], b [kg/m3], break-up c, rear break-out)
		double PA = 0, PB = 0, PC = 0, BreakoutD = 0, BreakoutCm = 0;
		// pen: concrete / stone (modified NDRC)
		double FcMPa = 30, NdrcScale = 2.0, ScabFactor = 1.5, NoseN = 1.0, ResidualFactor = 1.0;
		// pen: visible radii multipliers
		double EntryRadiusScale = 1.0, ExitRadiusScale = 1.0;
		// dmg: shells
		double DishEnergyFrac = 0.35, YieldMPa = 250, DishMaxCm = 6.0, PetalLen = 0.9, Ragged = 0.25;
		int32 Cracks = 0;
		double CrackLen = 4.0;
		// dmg: craters / spall
		double CraterIrregular = 0.32, CraterPower = 1.4, ChunksPerCm3 = 1.0 / 12.0, ChunkSpeedLo = 1.5, ChunkSpeedHi = 6.0,
			ScabChunkSpeedLo = 4.0, ScabChunkSpeedHi = 14.0;
		// dmg: brittle / shatter
		double ShatterEnergyJ = 1500, ShatterRefVolCm3 = 14000, ShatterMaxVolCm3 = 50000, ShatterAccFrac = 0.5,
			FragmentEnergyFrac = 0.10, ShardStayWeakJ = 600, PlasticShatterJ = 900, PlasticShatterSizeCm = 80;
		int32 WedgesMin = 7, WedgesMax = 11;
		// dmg: wood / members
		double SnapFraction = 0.55, ExitAniso = 2.2, SplinterLift = 0.45, BreakRough = 0.55, RemovedScale = 1.0;
		// ─── MATERIALS (wave 2) knobs (penetration.json "dmg.*"; see its _keys) ───
		// glass: radial crack count N = NRef * (v / VRef)^VExp * (HRef / h)^HExp, clamped [NMin, NMax] (Vandenberghe 2013)
		double GlassNRef = 3.0, GlassVRefMs = 15.0, GlassHRefCm = 0.1, GlassVExp = 0.5, GlassHExp = 0.5;
		int32 GlassNMin = 3, GlassNMax = 12, GlassRingMax = 4;
		double GlassSupport = -1.0;        // -1 auto (frame found or pane > GlassSupportCm), 0 loose, 1 edge-supported
		double GlassSupportCm = 40.0, GlassCoreCal = 0.8, GlassCrushCal = 2.6, GlassRing0Cal = 5.5, GlassRingGrowLo = 1.6, GlassRingGrowHi = 2.6;
		double GlassFallJ = 4000.0, GlassTiltDeg = 1.5, GlassGapCm = 0.04;
		double GlassTempered = 0.0, GlassLaminated = 0.0, GlassDiceCm = 1.0, GlassClumpCm = 14.0;
		// sheet metal: plug / petal / enlarge selector
		double PlugTD = 0.6, PlugVRatio = 1.5, PetalBendDeg = 95.0, PetalHinge = 1.0, PetalWRef = 10.0, TearWiggle = 0.25;
		int32 PetalMin = 4, PetalMax = 7;
		// wood: splinters / lengthwise splitting along the grain
		double SplinterLen = 1.2, SplitJ = 1500.0, SplitEndFactor = 0.4, ExitSplinters = 1.0;
		// concrete / stone: aggregate cells, cracks, spall slab release
		double AggregateCm = 1.6, CellAmp = 0.35, CrackJ = 2500.0, ConcreteCrackLen = 2.0, ChunkReleaseJ = 3500.0;
		// ─── MATS (wave 3) ───
		// frag.* (Materials/frag.json, CONTRACT "WAVE 3"): recursive fragmentation limits. A piece smaller than FragDustCm
		// (radius, cm) is only FX; below FragPromoteCm a hit pulverizes it (bFragPulverize, when the deposited energy per kg
		// of the piece reaches FragCrushJPerKg) or pushes / dents it (metals, rubber, ductile plastic).
		double FragDustCm = 1.0, FragPromoteCm = 2.5, FragCrushJPerKg = 1500.0;
		bool bFragPulverize = true;
		/** frag.breakJPerKg (round 2): deposited J per kg of a piece that breaks the WHOLE piece apart; 0 = never. */
		double FragBreakJPerKg = 0.0;
		/** penetration.json "dmg.model": 0 = the archetype's generator, 1 = "pulp" (organic / weak pieces: hydrodynamic
		 *  energy deposit, tiers through-wound -> split 2-3 -> burst into chunks -> pulp to particles; BRMeshOpsPulp.cpp). */
		uint8 DmgModel = 0;
		// pulp.* (penetration.json): Boom burst_fruit drag model (boom.json fruit.*) + tiers in J per kg of the PIECE
		double PulpNeckPistolCm = 8.0, PulpNeckRifleCm = 12.0, PulpNeckHeavyCm = 20.0;
		double PulpCdStable = 0.3, PulpCdYawPistol = 0.45, PulpCdYawRifle = 0.9, PulpCdFragment = 2.0, PulpFragmentMs = 750.0;
		double PulpSplitJkg = 55.0, PulpBurstJkg = 120.0, PulpOblitJkg = 350.0, PulpMinBurstMs = 450.0, PulpCarry = 0.6;
		double PulpWoundCal = 1.1, PulpExitK = 0.9, PulpRough = 0.12, PulpSplitKe = 0.07, PulpBurstKe = 0.13, PulpOblitKe = 0.2;
		int32 PulpBurstMin = 4, PulpBurstMax = 10, PulpParticles = 18;
		double PulpParticleCm = 0.6, PulpFleshLr = 0.78, PulpWet = 0.6;   // particle half-size; melon shader layer / wetness on cut faces
		// soil.* (penetration.json): crater / dig generator (BRMeshOpsSoil.cpp)
		double SoilCraterK = 1.4, SoilCraterExp = 0.25, SoilDepthRatio = 0.2, SoilReposeDeg = 34.0, SoilRimFrac = 0.6, SoilClumpFrac = 0.12;
		double SoilRimReach = 2.5, SoilClumpCm = 2.5, SoilEjectaMs = 4.0, SoilMaxAniso = 3.0, SoilKeepCm = 10.0, SoilIrregular = 0.25;
		double ThinExitBoost = 1.0;          // round 2 (wood): exit tear-out x this for thin boards (no confinement), fading to 1 at 15 cm
		double SoilChannelCm3PerJ = 0.035;   // round 2: collapse of the bullet track / temporary cavity -> surface subsidence (cm3 per deposited J)
		int32 SoilMaxClumps = 5;
	};

	/** Code defaults for an archetype (no registry). */
	FMaterialParams DefaultParams(EBRDestMat Mat);
	/** Registry material (MaterialId, else the archetype default material) + penetration.json knobs. GAME THREAD
	 *  (registry), cached per BRData::Version(). A material of another archetype than Mat is ignored. */
	FMaterialParams ResolveParams(EBRDestMat Mat, FName MaterialId);
	FBRPenetration Penetrate(const FMaterialParams& Mat, const FBRDestHit& Hit, float ThicknessCm);
	FResult ApplyDamage(UE::Geometry::FDynamicMesh3& Mesh, const FMaterialParams& Mat, const FLocalHit& Hit, int32 InteriorMaterialID);

	/** Shell materials are modelled as ONE sheet: SheetMetal, Glass, Plastic, Rubber. A measured span larger than
	 *  MaxShellCm (e.g. a single-skin drum measured wall to wall) is replaced by the default gauge, so the caller may
	 *  pass whatever its ray parity gave. */
	bool IsShellMaterial(EBRDestMat Mat);
	float DefaultThicknessCm(EBRDestMat Mat);       // archetype default material's gauge (game thread)
	float MaxShellThicknessCm(EBRDestMat Mat);
	/** The thickness Penetrate / ApplyDamage actually use for (material, measured ThicknessCm). */
	float EffectiveThicknessCm(EBRDestMat Mat, float ThicknessCm);
	float EffectiveThicknessCm(const FMaterialParams& Mat, float ThicknessCm);

	/** Wall thickness along Dir from Point (cm): distance to the first exit-facing surface along the ray (linear scan,
	 *  no acceleration structure needed). 0 if no exit surface within MaxCm (open surface). */
	float MeasureThicknessCm(const UE::Geometry::FDynamicMesh3& Mesh, const FVector3d& Point, const FVector3d& Dir, float MaxCm = 500.f);

	/** Velocity (m/s) at which the bullet just perforates ThicknessCm of Mat (ballistic limit). */
	float BallisticLimitMs(EBRDestMat Mat, const FBRDestHit& Hit, float ThicknessCm);

	/** Checks Penetrate() against the published reference points listed in BRMeshOpsPenetration.cpp.
	 *  Appends one line per check ("PASS"/"FAIL ...") and returns true if all pass. */
	bool RunPenetrationReferenceChecks(TArray<FString>& OutLines);

	/** Hits recorded on this mesh by ApplyDamage (damage accumulates through a "BRHitLog" attribute attached to the
	 *  mesh; restoring / rebuilding the mesh clears it). */
	int32 GetRecordedHitCount(const UE::Geometry::FDynamicMesh3& Mesh);

	// ─── MATERIALS (wave 2) diagnostics: the physics choices the generators make (tests, QA, logs; worker safe) ───
	/** Glass: radial crack count (before the +-1 jitter) for an impact speed on a pane of ThicknessCm
	 *  (Vandenberghe et al. 2013: N ~ sqrt(v), fewer for thicker plates; clamped to dmg.glassNMin..NMax). */
	double GlassRadialCrackCount(const FMaterialParams& Mat, double SpeedMs, double ThicknessCm);
	/** Sheet metal: failure mode for a hit. Mode 0 dent (not perforated), 1 plug, 2 petals, 3 hole enlargement.
	 *  Nose as FLocalHit::Nose (resolved). Petals = count before the +-1 jitter. VRatio = v / V_bl. */
	struct FSheetMode { uint8 Mode = 0; uint8 Nose = 0; int32 Petals = 0; double HingeCm = 0, CoreCm = 0, BendDeg = 0, VRatio = 0; };
	FSheetMode ClassifySheetHit(const FMaterialParams& Mat, const FLocalHit& Hit);

	/** Debug / tests: write Mesh as Wavefront OBJ (group + usemtl per material ID, normals from the overlay). */
	bool WriteObj(const UE::Geometry::FDynamicMesh3& Mesh, const FString& Path);

	// ─── MATS (wave 3): soil dig. Soil MESHES (berms) dig through ApplyDamage(Soil) (rasterise -> DigHeightfield -> displace);
	// TERRAIN's heightfield patches can call the same pure core. Worker safe. ───
	/** One crater in cohesionless soil (dry sand / loam) sized from the bullet's deposited energy. Grid frame: +Z up
	 *  (gravity), XY = ground plane, cm. Diameter ~ E^(1/4) (Uehara et al. 2003 PRL 90:194301; Walsh et al. 2003 PRL 91:104301). */
	struct FSoilCraterPlan
	{
		double RadiusCm = 4.0;                  // minor-axis radius of the bowl
		double DepthCm = 1.0;                   // bowl depth below the current surface at its centre
		double Aniso = 1.0;                     // major / minor (oblique shots stretch the crater along the shot)
		FVector2d MajorDir = FVector2d(1, 0);   // unit, grid XY (horizontal direction of the shot)
		double ForwardCm = 0.0;                 // bowl centre offset along MajorDir from the impact (oblique shots dig downrange)
		double VolumeCm3 = 0.0;                 // nominal excavated volume
		double RimFrac = 0.6, ClumpFrac = 0.12; // share of the excavated volume left on the rim / thrown as clumps (rest = dust FX)
		double RimReach = 2.5;                  // ejecta blanket out to RimReach x radius, thickness ~ (r/R)^-3 (McGetchin et al. 1973)
		double ReposeTan = 0.67;                // tan(angle of repose): newly cut walls steeper than this slump
		double ClumpCm = 2.5, EjectaMs = 4.0;   // typical clump size / speed
		double Power = 2.0, Irregular = 0.25;   // bowl profile exponent, outline noise
		int32 Seed = 0;
		/** Radius of the cells a dig touches (crater + ejecta + slumping margin). */
		double InfluenceCm() const { return RadiusCm * FMath::Max(1.0, Aniso) * (RimReach + 0.4) + FMath::Abs(ForwardCm); }
	};
	/** Round 2: the "cmu_block" generator's geometry (BRMeshOpsCmu.cpp; hollow concrete masonry unit, two cores) for tests.
	 *  Returns the solid volume (cm3). */
	double BuildCmuMeshForTest(UE::Geometry::FDynamicMesh3& Out, double L, double W, double H, double Shell, double Web, int32 Cores);
	/** MATS round 2 (offered to BOOM for the melon split tier): tears a closed soft mesh (melon, fruit, flesh chunk) into
	 *  Parts irregular pieces the way the pulp split does - jagged (height-field) crack lines, ragged torn faces capped with
	 *  InteriorMat (UV2 flesh layer painted as for pulp hits), unequal sizes (each crack goes through a random point of a
	 *  volume-weighted part, no common axis: never a fan of wedges) - plus Crumbs small flesh crumbs (all faces InteriorMat,
	 *  half-size ~1.5 x frag.dustCm) at the crack origins. StartPoint (optional) = where the first crack starts (the wound).
	 *  Out: the parts (Out[0] = the part that kept the most), then the crumbs. Pure geometry, worker-thread safe, ~2-8 ms
	 *  for a 2-5k triangle melon. False (Out empty) when no cut succeeded. */
	bool TearApart(const UE::Geometry::FDynamicMesh3& Mesh, const FMaterialParams& Prm, int32 Parts, int32 InteriorMat, int32 Seed,
		TArray<UE::Geometry::FDynamicMesh3>& Out, int32 Crumbs = 0, const FVector3d* StartPoint = nullptr);

	/** DirZUp: bullet direction in the grid frame (+Z up). Pen: Penetrate() result for the soil (DepositedJ).
	 *  SurfaceNZUp: surface normal at the impact in the same frame (oblique incidence stretches the crater). */
	FSoilCraterPlan PlanSoilCrater(const FMaterialParams& Soil, const FBRDestHit& Hit, const FBRPenetration& Pen, const FVector3d& DirZUp, int32 Seed = 0,
	                               const FVector3d& SurfaceNZUp = FVector3d(0, 0, 1));
	struct FSoilDigResult
	{
		double RemovedCm3 = 0, RimCm3 = 0, EjectedCm3 = 0, SlumpedCm3 = 0, MaxDepthCm = 0;
		int32 CellsChanged = 0;
		FIntRect Touched = FIntRect(0, 0, 0, 0);   // cell rect [Min, Max) that may have changed
	};
	/** Digs one crater into a heightfield: Heights[Y * Nx + X] = surface height (cm, +Z up) of cell (X, Y) whose centre is
	 *  at grid XY (X * CellCm, Y * CellCm); NaN = no surface (ignored). ImpactCm: impact point in grid XY. Carves the bowl
	 *  (relative to the CURRENT surface, so repeated hits deepen it), deposits the ejecta rim, then slumps every slope the
	 *  dig made steeper than the angle of repose (steeper pre-existing slopes - cohesive berm faces - are kept). MinHeights
	 *  (optional, same layout): bedrock / patch floor, never dug below. Volume conserving except the ejected share.
	 *  Cost ~ (InfluenceCm / CellCm)^2 x ~30 relaxation sweeps. */
	FSoilDigResult DigHeightfield(TArrayView<float> Heights, int32 Nx, int32 Ny, double CellCm, const FVector2d& ImpactCm,
	                              const FSoilCraterPlan& Plan, TArrayView<const float> MinHeights = TArrayView<const float>());

	// ─── WAVE 2 (declared by LEAD, implemented by MATERIALS in BRMeshOpsBreak.cpp) ─────────────────────────────────
	// Everything taking FMaterialParams must be WORKER-THREAD SAFE (no UObject / registry / log-spam access).
	/** Material-aware break of Mesh along a plane (stress failure, snapped member, blast split): wood = grain-following
	 *  stepped surface with splinters, concrete / stone = aggregate-cell fracture surface, metal = ductile tear line,
	 *  others = rough plane. Mesh keeps the -N side; the +N side comes back in Pieces. */
	FResult SplitAtPlane(UE::Geometry::FDynamicMesh3& Mesh, const FMaterialParams& Mat, const FVector3d& PlanePoint,
	                     const FVector3d& PlaneNormal, int32 InteriorMaterialID, int32 Seed);
	/** Ductile tear of a thin sheet at Pos (local) along Dir over LenCm (plastic-lattice tear / petal growth). */
	FResult TearAt(UE::Geometry::FDynamicMesh3& Mesh, const FMaterialParams& Mat, const FVector3d& Pos, const FVector3d& Dir,
	               double LenCm, int32 InteriorMaterialID, int32 Seed);

	// ─── WAVE 3 (declared by LEAD, implemented by MATS in BRMeshOpsDecimate.cpp; see CONTRACT.md "WAVE 3") ──────────
	// Infinite destruction: no object may stop changing because it reached a triangle cap. Worker-thread safe.
	struct FDecimateParams
	{
		int32 TargetTris = 0;                 // reduce toward this count
		int32 MaxTris = 0;                    // hard ceiling of the result (0 = none)
		TArray<FVector3d> LockPoints;         // local space: fresh hits whose detail must survive
		double LockRadiusCm = 0.0;            // vertices within this distance of a LockPoint are never collapsed
		// W12 DEST (ADD): with DecimateWith flag 256, a collapse below MaxTris must keep the new vertex, every new edge midpoint
		// and every changed triangle centre within MaxErrorCm of the ORIGINAL surface (UE simplifier geometric-error check
		// against a projection target = a copy of the input). Above MaxTris the cap still wins. 0 = no check.
		double MaxErrorCm = 0.0;
	};
	/** Simplify Mesh in place keeping material IDs, UV / normal seams and open boundaries (holes stay holes). Returns true
	 *  if the mesh changed. Pure geometry: no UObject, no registry, no logging. */
	bool Decimate(UE::Geometry::FDynamicMesh3& Mesh, const FDecimateParams& P);

	// ─── MATS (wave 3) addition to the block above ───
	/** Decimate with explicit simplifier flags (tests / tuning). Flags: 1 plain QEM (else attribute (normal) quadrics),
	 *  2 retained quadric memory, (Flags >> 2) & 3: regulariser 0 none / 1 position 0.01 / 2 position 0.1 / 3 normal-line 0.1,
	 *  16 prevent tiny triangles, 32 collapse to an existing vertex, 64 shape-preserving planar pre-pass (0.5 deg; +128: 2 deg),
	 *  256 (W12 DEST) geometric-error envelope P.MaxErrorCm around the input surface for the quadric pass below P.MaxTris.
	 *  BudgetMs: the passes stop after this long (the mesh stays valid, the next call continues); < 0 = the default
	 *  budget, 0 = unbounded. */
	bool DecimateWith(UE::Geometry::FDynamicMesh3& Mesh, const FDecimateParams& P, int32 Flags, double BudgetMs);
	constexpr int32 DecimateDefaultFlags = 4 | 2;         // attribute quadrics, retained memory, regulariser 0.01: fastest in BR.MeshOps.DecimateMatrix
	constexpr double DecimateDefaultBudgetMs = 250.0;     // worker time cap of one Decimate call
	struct FDecimateStats { double SetupMs = 0, PlanarMs = 0, SimplifyMs = 0, FixMs = 0; int32 TrisBefore = 0, TrisAfterPlanar = 0, TrisAfter = 0, KeptVerts = 0; bool bBudgetHit = false; };
	/** Timings of the last Decimate / DecimateWith on this thread (logging, tests). */
	FDecimateStats LastDecimateStats();
}
