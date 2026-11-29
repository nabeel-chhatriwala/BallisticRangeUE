// BRPlastic — local plastic deformation for metal (WAVE 2, agent PLASTIC). See BRPlastic.h for the API contract.
//
// Pipeline per load (all on the caller's worker, one thread per lattice at a time):
//   Impulse / ImpulseHit          queue the load (local cm); nothing touches the mesh.
//   ApplyToMesh(L, Mesh)          if loads are queued: finish + write a still-moving lattice that cannot take them,
//                                 BUILD a load-sized lattice from the CURRENT mesh, apply the loads, solve within
//                                 solver.applyBudgetMs, then WRITE (embed / refine / displace / normals / strain).
//   Step(L, Dt)                   continue an unsettled lattice within solver.stepBudgetMs (true while moving / queued).
//   TakeTears                     cracks that opened (BRMeshOps::TearAt by the caller).
// Build: candidate triangles near the load -> position weld -> flood of the struck SKIN (normal continuity, the back
//   skin of a thin box / the inside of a drum is excluded) -> private copy refined to <= 2 h -> discrete exponential map
//   (geodesic polar coordinates, UE TMeshLocalParam) -> regular triangular lattice of spacing h in that map, mapped onto
//   the surface (follows drums, corrugation, folds, holes) -> nodes near the patch rim / a rejected-skin boundary are
//   pinned (the undamaged structure), nodes on open edges / hole rims are free -> BRPlasticCore solver (see its header
//   for the mechanics: XPBD membrane + bending with yield / hardening / rate / failure).
// Embedding (DMM-style, barycentric + offset frame): every render vertex near the lattice gets (lattice triangle,
//   barycentric coordinates, offset in the corotated triangle frame), so the back skin / thickness follows the normal and
//   hole rims / petals follow rigidly; vertices beyond a pinned rim fade out over 1.5 h. Vertices created by others
//   (ApplyDamage / TearAt) are embedded against the last written state the first time they are seen. The render mesh is
//   refined where the displacement is not linear over an edge (coarse signs / drum sides get the dent too).
// Persistent state: geometry (the dent) + "BRPlasticEps" per vertex (equivalent plastic strain: hardening + damage).
#include "Destruction/BRPlastic.h"
#include "Destruction/BRPlasticCore.h"
#include "Destruction/BRMeshOps.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/DynamicVertexAttribute.h"
#include "Parameterization/MeshLocalParam.h"
#include "FrameTypes.h"
#include <memory>
#include <unordered_map>

DEFINE_LOG_CATEGORY_STATIC(LogBRPlastic, Log, All);

namespace BRPlastic
{
	using namespace UE::Geometry;
	using BRPlasticCore::FV3;

	namespace
	{
		const FName GEpsAttr(TEXT("BRPlasticEps"));
		using FEpsAttr = TDynamicMeshVertexAttribute<float, 1>;

		inline double NowMs() { return FPlatformTime::Seconds() * 1000.0; }
		inline FVector3d UeNormal(const FVector3d& A, const FVector3d& B, const FVector3d& C) { return (C - A).Cross(B - A); }   // outward, |n| = 2 area
		inline FV3 ToV3(const FVector3d& V) { return FV3(float(V.X), float(V.Y), float(V.Z)); }
		inline FVector3d ToV3d(const FV3& V) { return FVector3d(V.X, V.Y, V.Z); }

		/** Closest point on triangle (Ericson). Returns barycentric (u,v,w) of the closest point. */
		FVector3d ClosestBary(const FVector3d& P, const FVector3d& A, const FVector3d& B, const FVector3d& C)
		{
			const FVector3d Ab = B - A, Ac = C - A, Ap = P - A;
			const double D1 = Ab.Dot(Ap), D2 = Ac.Dot(Ap);
			if (D1 <= 0 && D2 <= 0) return FVector3d(1, 0, 0);
			const FVector3d Bp = P - B;
			const double D3 = Ab.Dot(Bp), D4 = Ac.Dot(Bp);
			if (D3 >= 0 && D4 <= D3) return FVector3d(0, 1, 0);
			const double Vc = D1 * D4 - D3 * D2;
			if (Vc <= 0 && D1 >= 0 && D3 <= 0) { const double V = D1 / (D1 - D3); return FVector3d(1 - V, V, 0); }
			const FVector3d Cp = P - C;
			const double D5 = Ab.Dot(Cp), D6 = Ac.Dot(Cp);
			if (D6 >= 0 && D5 <= D6) return FVector3d(0, 0, 1);
			const double Vb = D5 * D2 - D1 * D6;
			if (Vb <= 0 && D2 >= 0 && D6 <= 0) { const double W = D2 / (D2 - D6); return FVector3d(1 - W, 0, W); }
			const double Va = D3 * D6 - D5 * D4;
			if (Va <= 0 && (D4 - D3) >= 0 && (D5 - D6) >= 0) { const double W = (D4 - D3) / ((D4 - D3) + (D5 - D6)); return FVector3d(0, 1 - W, W); }
			const double Den = 1.0 / (Va + Vb + Vc);
			const double V = Vb * Den, W = Vc * Den;
			return FVector3d(1 - V - W, V, W);
		}

		/** Barycentric of a 2D point (u,v,w) for triangle (A,B,C). */
		inline bool Bary2(const FVector2d& P, const FVector2d& A, const FVector2d& B, const FVector2d& C, FVector3d& Out)
		{
			const FVector2d V0 = B - A, V1 = C - A, V2 = P - A;
			const double Den = V0.X * V1.Y - V1.X * V0.Y;
			if (FMath::Abs(Den) < 1e-14) return false;
			const double V = (V2.X * V1.Y - V1.X * V2.Y) / Den;
			const double W = (V0.X * V2.Y - V2.X * V0.Y) / Den;
			Out = FVector3d(1 - V - W, V, W);
			return true;
		}

		inline uint64 CellKey(int32 X, int32 Y, int32 Z) { return (uint64(uint32(X + 1048576)) << 42) ^ (uint64(uint32(Y + 1048576)) << 21) ^ uint64(uint32(Z + 1048576)); }

		// ── plastic.json ──
		struct FCfgCache
		{
			FCriticalSection Lock;
			TSharedPtr<FJsonObject> Root;
			FDateTime Stamp;
			double CheckedAt = -1e9;
			int32 DataVersion = -1;
			int32 Version = 0;
			TMap<TPair<FName, uint8>, FParams> Params;
		};
		FCfgCache& Cfg() { static FCfgCache C; return C; }

		void Flatten(const TSharedPtr<FJsonObject>& O, const FString& Prefix, TMap<FName, double>& Out)
		{
			if (!O.IsValid()) return;
			for (const auto& KV : O->Values)
			{
				const FString Name(*KV.Key);   // FString or UE::TSharedString depending on the engine version
				if (Name.StartsWith(TEXT("_"))) continue;
				const FString Key = Prefix.IsEmpty() ? Name : Prefix + TEXT(".") + Name;
				if (KV.Value->Type == EJson::Number) Out.Add(FName(*Key), KV.Value->AsNumber());
				else if (KV.Value->Type == EJson::Boolean) Out.Add(FName(*Key), KV.Value->AsBool() ? 1.0 : 0.0);
				else if (KV.Value->Type == EJson::Object) Flatten(KV.Value->AsObject(), Key, Out);
			}
		}
	}

	// ─────────────────────────────────────────── params ───────────────────────────────────────────

	static double Knob(const FParams& P, const TCHAR* Name, double Def)
	{
		const double* V = P.Extra.Find(FName(Name));
		return V ? *V : Def;
	}

	FParams ResolveParams(EBRDestMat Archetype, FName MaterialId)
	{
		FCfgCache& C = Cfg();
		FScopeLock L(&C.Lock);
		const double Now = FPlatformTime::Seconds();
		if (Now - C.CheckedAt > 1.0 || !C.Root.IsValid() || C.DataVersion != BRData::Version())
		{
			C.CheckedAt = Now;
			const FString Path = BRData::Root() / TEXT("plastic.json");
			const FDateTime St = IFileManager::Get().GetTimeStamp(*Path);
			if (!C.Root.IsValid() || St != C.Stamp || C.DataVersion != BRData::Version())
			{
				C.Root = BRData::LoadJsonFile(Path);
				if (!C.Root.IsValid()) C.Root = MakeShared<FJsonObject>();
				C.Stamp = St;
				C.DataVersion = BRData::Version();
				C.Params.Reset();
				++C.Version;
			}
		}
		const TPair<FName, uint8> Key(MaterialId, uint8(Archetype));
		if (const FParams* Found = C.Params.Find(Key)) return *Found;

		FParams P;
		P.Archetype = Archetype;
		const FBRMaterialDef& Arch = BRData::DefaultFor(Archetype);
		const FBRMaterialDef* Def = MaterialId.IsNone() ? nullptr : BRData::FindMaterial(MaterialId);
		if (!Def || Def->Archetype != Archetype) Def = &Arch;
		P.MaterialId = Def->Id;
		P.DensityKgM3 = Def->DensityKgM3 > 0 ? Def->DensityKgM3 : 7850.0;
		P.ThicknessCm = Def->ThicknessCm > 0 ? Def->ThicknessCm : (Archetype == EBRDestMat::SteelPlate ? 0.95 : 0.12);
		if (Archetype == EBRDestMat::SteelPlate) { P.YieldMPa = 1250; P.UltimateStrain = 0.08; }
		Flatten(BRData::Obj(C.Root, TEXT("defaults")), FString(), P.Extra);
		const TSharedPtr<FJsonObject> Mats = BRData::Obj(C.Root, TEXT("materials"));
		TSharedPtr<FJsonObject> M = Mats.IsValid() ? BRData::Obj(Mats, Def->Id.ToString()) : nullptr;
		double StrengthScale = 1.0;
		if (!M.IsValid() && Mats.IsValid())
		{
			// a material plastic.json does not list: its archetype's default entry, yield scaled by base.json strength
			M = BRData::Obj(Mats, Arch.Id.ToString());
			StrengthScale = FMath::Max(0.05, double(Def->Strength) / FMath::Max(0.05, double(Arch.Strength)));
		}
		if (M.IsValid())
		{
			Flatten(M, FString(), P.Extra);
			P.YoungGPa = BRData::Num(M, TEXT("youngGPa"), P.YoungGPa);
			P.YieldMPa = BRData::Num(M, TEXT("yieldMPa"), P.YieldMPa);
			P.UltimateStrain = BRData::Num(M, TEXT("ultimateStrain"), P.UltimateStrain);
		}
		P.YieldMPa *= StrengthScale;
		C.Params.Add(Key, P);
		return P;
	}

	bool WantsLattice(const FParams& P, float ThicknessCm)
	{
		if (Knob(P, TEXT("enabled"), 1.0) < 0.5) return false;
		if (P.Archetype == EBRDestMat::SheetMetal) return true;
		if (P.Archetype == EBRDestMat::SteelPlate) return (ThicknessCm > 0 ? ThicknessCm : P.ThicknessCm) <= Knob(P, TEXT("maxPlateCm"), 1.3);
		return false;
	}

	// ─────────────────────────────────────────── lattice state ───────────────────────────────────────────

	struct FLoad
	{
		enum EKind : uint8 { Bullet, Pressure, Blast, Point } Kind = Point;
		FVector3d P = FVector3d::Zero(), D = FVector3d::UnitX(), N = FVector3d::Zero(), Src = FVector3d::Zero();
		double J = 0, W = 0, HoleR = 0, ContactR = 0, Inc = 0, DistM = 1;
	};

	struct FEmbed
	{
		int32 Tri = -1;
		float B0 = 0, B1 = 0;
		FVector3f Off = FVector3f::ZeroVector;
		float W = 1;
		FVector3d P0 = FVector3d::Zero();     // vertex position when embedded (cm)
		FVector3d Pe0 = FVector3d::Zero();    // embedding's own position at that state (cm)
		FVector3d Last = FVector3d::Zero();   // position last written
		int32 Vid = -1;
	};

	struct FLattice
	{
		FParams Params;
		BRPlasticCore::FMaterial Mat;
		BRPlasticCore::FConfig Cfg;
		FVector3d HintP = FVector3d::Zero(), HintN = FVector3d::UnitZ();
		double HintR = 30;
		double GaugeCm = 0.12;
		TArray<FLoad> Pending;
		std::unique_ptr<BRPlasticCore::FSolver> S;
		FVector3d Origin = FVector3d::Zero();   // lattice origin (local cm)
		double RadiusCm = 0, HCm = 0;
		std::vector<std::vector<int>> NodeTris;
		std::vector<FV3> Xw;                    // node positions (m) the mesh currently shows
		std::vector<FV3> Nw;                    // node normals at Xw
		TMap<int32, int32> Slot;                // vid -> Emb index
		TArray<FEmbed> Emb;
		TArray<FTear> Tears;
		bool bDirty = false;                    // solver moved since the last write
		FStats St;
		int32 Seed = 1;
		FBox Bounds = FBox(ForceInit);
		FString LastBuild;                      // diagnostics of the last build (why it failed / what it found)
		int32 LatticeSplits = 0;                // render-mesh splits made for the current lattice
		int32 BlowUps = 0;                      // solver blow-up guard trips of the current lattice
		bool bLoggedSettle = false;
	};

	TSharedPtr<FLattice, ESPMode::ThreadSafe> Build(const FBuildInput& In)
	{
		TSharedPtr<FLattice, ESPMode::ThreadSafe> L = MakeShared<FLattice, ESPMode::ThreadSafe>();
		L->Params = In.Params;
		L->HintP = FVector3d(In.HitLocal);
		L->HintN = FVector3d(In.HitNormalLocal).GetSafeNormal();
		L->HintR = In.RadiusCm;
		const FParams& P = In.Params;
		L->GaugeCm = P.ThicknessCm > 0 ? P.ThicknessCm : 0.12;
		BRPlasticCore::FMaterial& M = L->Mat;
		M.E = P.YoungGPa * 1e9;
		M.Nu = Knob(P, TEXT("poisson"), 0.29);
		M.Rho = P.DensityKgM3;
		M.T = L->GaugeCm * 0.01;
		M.SigY = P.YieldMPa * 1e6;
		M.H = Knob(P, TEXT("hardeningMPa"), 600) * 1e6;
		M.EpsFail = P.UltimateStrain;
		M.CsD = Knob(P, TEXT("csD"), 40.4);
		M.CsQ = Knob(P, TEXT("csQ"), 5.0);
		M.RateMax = Knob(P, TEXT("rateMax"), 2.5);
		M.BendDamageWeight = Knob(P, TEXT("bendDamageWeight"), 0.35);
		M.CompressionKnockdown = Knob(P, TEXT("compressionKnockdown"), 1.0);
		BRPlasticCore::FConfig& C = L->Cfg;
		C.Cfl = Knob(P, TEXT("solver.cfl"), C.Cfl);
		C.HingeSpeedMs = Knob(P, TEXT("solver.hingeSpeedMs"), C.HingeSpeedMs);
		C.NodeCfl = Knob(P, TEXT("solver.nodeCfl"), C.NodeCfl);
		C.DampingPerS = Knob(P, TEXT("solver.dampingPerS"), C.DampingPerS);
		C.SettleDampingPerS = Knob(P, TEXT("solver.settleDampingPerS"), C.SettleDampingPerS);
		C.PlasticQuietS = Knob(P, TEXT("solver.plasticQuietMs"), C.PlasticQuietS * 1000.0) * 0.001;
		C.ElasticQuietS = Knob(P, TEXT("solver.elasticQuietMs"), C.ElasticQuietS * 1000.0) * 0.001;
		C.SettleHoldS = Knob(P, TEXT("solver.settleHoldMs"), C.SettleHoldS * 1000.0) * 0.001;
		C.QuietKeFrac = Knob(P, TEXT("solver.quietKeFrac"), C.QuietKeFrac);
		C.QuietWorkFrac = Knob(P, TEXT("solver.quietWorkFrac"), C.QuietWorkFrac);
		C.MaxSimS = Knob(P, TEXT("solver.maxSimMs"), C.MaxSimS * 1000.0) * 0.001;
		C.SettleKeFrac = Knob(P, TEXT("solver.settleKeFrac"), C.SettleKeFrac);
		C.SettleKeAbsJ = Knob(P, TEXT("solver.settleKeJ"), C.SettleKeAbsJ);
		C.RelaxSubsteps = int32(Knob(P, TEXT("solver.relaxIterations"), C.RelaxSubsteps));
		C.FrameEvery = int32(Knob(P, TEXT("solver.frameEvery"), C.FrameEvery));
		C.TearMinLenH = Knob(P, TEXT("tear.minLenH"), C.TearMinLenH);
		C.HoleTearMarginH = Knob(P, TEXT("tear.holeMarginH"), C.HoleTearMarginH);
		return L;
	}

	// ─────────────────────────────────────────── loads ───────────────────────────────────────────

	static void Queue(FLattice& L, const FLoad& Ld)
	{
		if (!WantsLattice(L.Params, float(L.GaugeCm))) return;   // e.g. a thick target plate: craters / rings only
		if (L.Pending.Num() >= 64) L.Pending.RemoveAt(0);
		L.Pending.Add(Ld);
		++L.St.Loads;
	}

	void Impulse(FLattice& L, const FVector& LocalPos, const FVector& LocalDir, double ImpulseNs, double ContactRadiusCm)
	{
		if (!(ImpulseNs > 0)) return;
		FLoad Ld;
		Ld.P = FVector3d(LocalPos);
		Ld.D = FVector3d(LocalDir).GetSafeNormal();
		if (Ld.D.SquaredLength() < 0.5) Ld.D = -L.HintN;
		Ld.N = -Ld.D;
		Ld.J = ImpulseNs;
		Ld.ContactR = ContactRadiusCm;
		const double BulletR = Knob(L.Params, TEXT("bullet.maxContactCm"), 3.0);
		if (ContactRadiusCm <= BulletR)
		{
			// no ballistics given: a fast projectile of this momentum; dishing energy limited by impulse.maxBulletJ
			Ld.Kind = FLoad::Bullet;
			Ld.W = Knob(L.Params, TEXT("impulse.maxBulletJ"), 80.0);
			Ld.HoleR = ContactRadiusCm;   // the cone starts at the contact rim (as ImpulseHit's hole radius)
			Ld.ContactR = ContactRadiusCm;
		}
		else
		{
			Ld.Kind = FLoad::Pressure;   // debris contact / blast: impulse spread over the contact disc, along the normals
		}
		Queue(L, Ld);
	}

	void ImpulseHit(FLattice& L, const BRMeshOps::FLocalHit& LH, double ImpulseNs, double ContactRadiusCm, bool bBlast)
	{
		const FParams& P = L.Params;
		if (bBlast || (LH.World.MassKg <= 0.f && LH.World.DiameterM <= 0.f))
		{
			Impulse(L, FVector(LH.Point), FVector(LH.Dir), ImpulseNs, FMath::Max(ContactRadiusCm, Knob(P, TEXT("bullet.maxContactCm"), 3.0) + 0.1));
			return;
		}
		FLoad Ld;
		Ld.Kind = FLoad::Bullet;
		Ld.P = LH.Point;
		Ld.D = LH.Dir.GetSafeNormal();
		if (Ld.D.SquaredLength() < 0.5) Ld.D = -LH.Normal.GetSafeNormal();
		Ld.N = LH.Normal.GetSafeNormal().SquaredLength() > 0.5 ? LH.Normal.GetSafeNormal() : -Ld.D;
		const double M = LH.World.MassKg, V = LH.World.SpeedMs;
		const bool bPerf = LH.Pen.bPerforates;
		Ld.J = ImpulseNs > 0 ? ImpulseNs : M * FMath::Max(0.0, V - (bPerf ? double(LH.Pen.ExitSpeedMs) : 0.0));
		const double Dep = FMath::Max(0.0, double(LH.Pen.DepositedJ));
		Ld.W = Dep * (bPerf ? Knob(P, TEXT("bullet.dishEnergyFrac"), 0.35) : Knob(P, TEXT("bullet.stopDishEnergyFrac"), 0.15));
		Ld.HoleR = bPerf ? FMath::Max(double(LH.Pen.EntryRadiusCm), LH.World.DiameterM * 50.0) : 0.0;
		Ld.ContactR = FMath::Max(ContactRadiusCm, LH.World.DiameterM * 50.0);
		if (Ld.J > 0 && Ld.W > 0) Queue(L, Ld);
	}

	void BlastImpulse(FLattice& L, const FVector& LocalSource, const FVector& LocalPatchPoint, double Inc, double DistM)
	{
		if (!(Inc > 0)) return;
		FLoad Ld;
		Ld.Kind = FLoad::Blast;
		Ld.P = FVector3d(LocalPatchPoint);
		Ld.Src = FVector3d(LocalSource);
		Ld.D = (Ld.P - Ld.Src).GetSafeNormal();
		Ld.N = -Ld.D;
		Ld.Inc = Inc;
		Ld.DistM = FMath::Max(0.05, DistM);
		Ld.ContactR = Knob(L.Params, TEXT("blast.patchCm"), 45.0);
		Queue(L, Ld);
	}

	/** Patch radius / spacing for a load (cm). */
	static void SizeFor(const FLattice& L, const FLoad& Ld, double& OutR, double& OutH)
	{
		const FParams& P = L.Params;
		const double T = L.GaugeCm;
		if (Ld.Kind == FLoad::Bullet)
		{
			OutR = FMath::Max(Knob(P, TEXT("bullet.patchMinCm"), 5.0), Knob(P, TEXT("bullet.patchPerGaugeCm"), 6.0) * T + 4.0) + Ld.HoleR;
			OutR = FMath::Min(OutR, Knob(P, TEXT("bullet.patchMaxCm"), 14.0));
			OutH = OutR / Knob(P, TEXT("bullet.nodesAcross"), 10.0);
		}
		else
		{
			OutR = FMath::Clamp(Ld.Kind == FLoad::Blast ? Ld.ContactR : 1.15 * Ld.ContactR + 4.0, Knob(P, TEXT("pressure.patchMinCm"), 10.0), Knob(P, TEXT("pressure.patchMaxCm"), 60.0));
			OutH = OutR / Knob(P, TEXT("pressure.nodesAcross"), 14.0);
		}
		OutH = FMath::Max(OutH, Knob(P, TEXT("minSpacingCm"), 0.3));
	}

	// ─────────────────────────────────────────── build ───────────────────────────────────────────

	enum class EEdgeKind : uint8 { Inner, Open, Rejected };

	/** Builds the lattice around Center (local cm). Returns false if no usable surface was found. */
	static bool BuildAt(FLattice& L, const FDynamicMesh3& Mesh, const FVector3d& Center, const FVector3d& NormalHint, double R, double H)
	{
		const double T0 = NowMs();
		L.S.reset();
		L.Slot.Reset();
		L.Emb.Reset();
		L.LatticeSplits = 0;
		L.bLoggedSettle = false;
		L.NodeTris.clear();
		const double Rc = R + 2.0 * H;
		// 1. candidate triangles (bounding box within Rc)
		TArray<int32> Cand;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			FVector3d A, B, C;
			Mesh.GetTriVertices(Tid, A, B, C);
			const FVector3d Mn = A.ComponentMin(B).ComponentMin(C), Mx = A.ComponentMax(B).ComponentMax(C);
			const FVector3d Q = Center.ComponentMax(Mn).ComponentMin(Mx);
			if ((Q - Center).SquaredLength() < Rc * Rc) Cand.Add(Tid);
		}
		auto Fail = [&](const TCHAR* Why) { L.LastBuild = FString::Printf(TEXT("fail(%s) cand %d"), Why, Cand.Num()); return false; };
		if (Cand.Num() == 0) return Fail(TEXT("no triangles"));
		// 2. weld by position (render seams)
		TMap<FIntVector, int32> WeldMap;
		TArray<FVector3d> WPos;
		TArray<TArray<int32, TInlineAllocator<2>>> WOrig;
		TMap<int32, int32> OrigToW;
		auto WeldOf = [&](int32 Vid) -> int32
		{
			if (const int32* F = OrigToW.Find(Vid)) return *F;
			const FVector3d P = Mesh.GetVertex(Vid);
			const FIntVector Q(FMath::RoundToInt(P.X * 500.0), FMath::RoundToInt(P.Y * 500.0), FMath::RoundToInt(P.Z * 500.0));
			int32 W;
			if (const int32* F = WeldMap.Find(Q)) W = *F;
			else { W = WPos.Num(); WPos.Add(P); WOrig.AddDefaulted(); WeldMap.Add(Q, W); }
			WOrig[W].Add(Vid);
			OrigToW.Add(Vid, W);
			return W;
		};
		const int32 NC = Cand.Num();
		TArray<FIndex3i> CT;
		TArray<FVector3d> CN;
		CT.SetNum(NC); CN.SetNum(NC);
		TMap<uint64, TArray<int32, TInlineAllocator<2>>> EdgeTris;
		auto EKey = [](int32 A, int32 B) { return (uint64(uint32(FMath::Min(A, B))) << 32) | uint64(uint32(FMath::Max(A, B))); };
		int32 Seed = -1, SeedFlat = -1;
		double SeedD = 1e30, SeedFlatD = 1e30;
		for (int32 K = 0; K < NC; ++K)
		{
			const FIndex3i Tv = Mesh.GetTriangle(Cand[K]);
			CT[K] = FIndex3i(WeldOf(Tv.A), WeldOf(Tv.B), WeldOf(Tv.C));
			const FVector3d A = WPos[CT[K].A], B = WPos[CT[K].B], C = WPos[CT[K].C];
			CN[K] = UeNormal(A, B, C).GetSafeNormal();
			if (CT[K].A == CT[K].B || CT[K].B == CT[K].C || CT[K].A == CT[K].C || CN[K].SquaredLength() < 0.5) continue;
			for (int32 Q = 0; Q < 3; ++Q) EdgeTris.FindOrAdd(EKey(CT[K][Q], CT[K][(Q + 1) % 3])).Add(K);
			const FVector3d Bc = ClosestBary(Center, A, B, C);
			const double Dd = (A * Bc.X + B * Bc.Y + C * Bc.Z - Center).SquaredLength();
			// prefer sheet faces over petals / hole walls (normal far from the sheet normal), and the struck side of a
			// thin double-skinned sheet (facing the hint) over its back skin
			double Score = Dd;
			if (NormalHint.SquaredLength() > 0.5)
			{
				const double Dn = CN[K].Dot(NormalHint);
				Score += FMath::Max(0.0, 0.7 - FMath::Abs(Dn)) * FMath::Square(2.0 * H);
				if (Dn < 0) Score += 1e-4 + 0.01 * L.GaugeCm * L.GaugeCm;
			}
			if (Score < SeedD) { SeedD = Score; Seed = K; }
			if (NormalHint.SquaredLength() > 0.5 && FMath::Abs(CN[K].Dot(NormalHint)) > 0.75 && Score < SeedFlatD) { SeedFlatD = Score; SeedFlat = K; }
		}
		if (SeedFlat >= 0 && SeedFlatD < FMath::Square(FMath::Max(3.0 * H, 2.0))) { Seed = SeedFlat; SeedD = SeedFlatD; }
		if (Seed < 0 || SeedD > FMath::Square(FMath::Max(3.0 * H, 2.0))) return Fail(*FString::Printf(TEXT("seed %d d %.2f"), Seed, FMath::Sqrt(FMath::Max(0.0, SeedD))));
		const FVector3d NSeed = CN[Seed];
		// 3. flood the struck skin
		const double SkinCos = Knob(L.Params, TEXT("build.skinMinCos"), -0.2);
		const double FoldCos = Knob(L.Params, TEXT("build.foldMinCos"), -0.5);
		TArray<uint8> In; In.Init(0, NC);
		TArray<int32> Stack, Skin;
		Stack.Add(Seed); In[Seed] = 1;
		struct FBSeg { FVector3d A, B; EEdgeKind K; };
		TArray<FBSeg> BSegs;
		while (Stack.Num())
		{
			const int32 K = Stack.Pop(EAllowShrinking::No);
			Skin.Add(K);
			for (int32 Q = 0; Q < 3; ++Q)
			{
				const int32 Va = CT[K][Q], Vb = CT[K][(Q + 1) % 3];
				const TArray<int32, TInlineAllocator<2>>* Nb = EdgeTris.Find(EKey(Va, Vb));
				bool bAny = false, bTook = false;
				if (Nb) for (int32 O : *Nb)
				{
					if (O == K) continue;
					bAny = true;
					if (In[O] == 1) { bTook = true; continue; }
					if (In[O] == 2) continue;
					FVector3d A = WPos[CT[O].A], B = WPos[CT[O].B], C = WPos[CT[O].C];
					const FVector3d Bc = ClosestBary(Center, A, B, C);
					const double Dd = (A * Bc.X + B * Bc.Y + C * Bc.Z - Center).Size();
					if (CN[O].Dot(NSeed) > SkinCos && CN[O].Dot(CN[K]) > FoldCos && Dd < Rc) { In[O] = 1; Stack.Add(O); bTook = true; }
				}
				if (!bTook) BSegs.Add({ WPos[Va], WPos[Vb], bAny ? EEdgeKind::Rejected : EEdgeKind::Open });
			}
		}
		// 4. private skin copy, refined to <= 2 h inside the patch
		FDynamicMesh3 Sk;
		TMap<int32, int32> WToS;
		TArray<int32> SOrigW;   // skin vertex -> weld id (-1 for refinement vertices)
		auto SV = [&](int32 W) { if (const int32* F = WToS.Find(W)) return *F; const int32 S = Sk.AppendVertex(WPos[W]); WToS.Add(W, S); SOrigW.SetNum(FMath::Max(SOrigW.Num(), S + 1)); SOrigW[S] = W; return S; };
		int32 SeedS = -1;
		for (int32 K : Skin)
		{
			const int32 T = Sk.AppendTriangle(SV(CT[K].A), SV(CT[K].B), SV(CT[K].C));
			if (K == Seed) SeedS = T;
		}
		if (SeedS < 0 || Sk.TriangleCount() == 0) return Fail(*FString::Printf(TEXT("skin %d seedS %d flood %d"), Sk.TriangleCount(), SeedS, Skin.Num()));
		// carry (prior plastic strain) per skin vertex, max over the welded originals
		const FEpsAttr* EpsA = Mesh.HasAttributes() && Mesh.Attributes()->HasAttachedAttribute(GEpsAttr)
			? static_cast<const FEpsAttr*>(Mesh.Attributes()->GetAttachedAttribute(GEpsAttr)) : nullptr;
		TArray<float> SCarry;
		SCarry.SetNumZeroed(Sk.MaxVertexID());
		if (EpsA)
		{
			for (int32 S = 0; S < SOrigW.Num(); ++S)
			{
				float Mx = 0;
				for (int32 Vid : WOrig[SOrigW[S]]) { float E = 0; EpsA->GetValue(Vid, &E); Mx = FMath::Max(Mx, E); }
				SCarry[S] = Mx;
			}
		}
		{
			const double MaxE2 = FMath::Square(2.0 * H);
			TArray<int32> Work;
			for (int32 T : Sk.TriangleIndicesItr()) Work.Add(T);
			for (int32 Pass = 0; Pass < 40 && Work.Num(); ++Pass)
			{
				TSet<int32> Long;
				for (int32 T : Work)
				{
					if (!Sk.IsTriangle(T)) continue;
					FVector3d A, B, C;
					Sk.GetTriVertices(T, A, B, C);
					const FVector3d Mn = A.ComponentMin(B).ComponentMin(C), Mx = A.ComponentMax(B).ComponentMax(C);
					const FVector3d Q = Center.ComponentMax(Mn).ComponentMin(Mx);
					if ((Q - Center).SquaredLength() > Rc * Rc) continue;
					const FIndex3i Te = Sk.GetTriEdges(T);
					int32 Best = -1; double BestL = MaxE2;
					for (int32 Q2 = 0; Q2 < 3; ++Q2)
					{
						const FIndex2i Ev = Sk.GetEdgeV(Te[Q2]);
						const double L2 = (Sk.GetVertex(Ev.A) - Sk.GetVertex(Ev.B)).SquaredLength();
						if (L2 > BestL) { BestL = L2; Best = Te[Q2]; }
					}
					if (Best >= 0) Long.Add(Best);
				}
				Work.Reset();
				if (Long.Num() == 0 || Sk.TriangleCount() > 30000) break;
				for (int32 E : Long)
				{
					if (!Sk.IsEdge(E)) continue;
					FDynamicMesh3::FEdgeSplitInfo Si;
					if (Sk.SplitEdge(E, Si) == EMeshResult::Ok)
					{
						SCarry.SetNum(FMath::Max(SCarry.Num(), Si.NewVertex + 1));
						SCarry[Si.NewVertex] = 0.5f * (SCarry[Si.OriginalVertices.A] + SCarry[Si.OriginalVertices.B]);
						Work.Add(Si.OriginalTriangles.A); Work.Add(Si.NewTriangles.A);
						if (Si.NewTriangles.B >= 0) { Work.Add(Si.OriginalTriangles.B); Work.Add(Si.NewTriangles.B); }
					}
				}
			}
		}
		// outward skin vertex normals for the exponential map
		TArray<FVector3d> SN;
		SN.Init(FVector3d::Zero(), Sk.MaxVertexID());
		for (int32 T : Sk.TriangleIndicesItr())
		{
			const FIndex3i Tv = Sk.GetTriangle(T);
			const FVector3d Nn = UeNormal(Sk.GetVertex(Tv.A), Sk.GetVertex(Tv.B), Sk.GetVertex(Tv.C));
			SN[Tv.A] += Nn; SN[Tv.B] += Nn; SN[Tv.C] += Nn;
		}
		for (FVector3d& Nn : SN) Nn = Nn.GetSafeNormal();
		// 5. discrete exponential map from the load point
		TMeshLocalParam<FDynamicMesh3> Param(&Sk);
		Param.bEnableExternalNormals = true;
		Param.ExternalNormalFunc = [&SN](int32 V) { return SN.IsValidIndex(V) && SN[V].SquaredLength() > 0.5 ? SN[V] : FVector3d::UnitZ(); };
		int32 SeedT = SeedS;
		if (!Sk.IsTriangle(SeedT))
		{
			double Best = 1e30;
			for (int32 T : Sk.TriangleIndicesItr()) { const double Dd = (Sk.GetTriCentroid(T) - Center).SquaredLength(); if (Dd < Best) { Best = Dd; SeedT = T; } }
		}
		{
			const FIndex3i Tv = Sk.GetTriangle(SeedT);
			FVector3d A = Sk.GetVertex(Tv.A), B = Sk.GetVertex(Tv.B), C = Sk.GetVertex(Tv.C);
			const FVector3d Bc = ClosestBary(Center, A, B, C);
			const FVector3d O = A * Bc.X + B * Bc.Y + C * Bc.Z;
			FFrame3d Fr(O, NSeed);
			Param.ComputeToMaxDistance(Fr, Tv, R * 2.5 + 4.0 * H);
		}
		// 6. UV bins of the skin triangles
		const double Cell = 2.0 * H;
		TMap<FIntPoint, TArray<int32>> Bins;
		TArray<FIndex3i> STri;
		for (int32 T : Sk.TriangleIndicesItr())
		{
			const FIndex3i Tv = Sk.GetTriangle(T);
			if (!Param.HasUV(Tv.A) || !Param.HasUV(Tv.B) || !Param.HasUV(Tv.C)) continue;
			const FVector2d A = Param.GetUV(Tv.A), B = Param.GetUV(Tv.B), C = Param.GetUV(Tv.C);
			const FVector2d Mn(FMath::Min3(A.X, B.X, C.X), FMath::Min3(A.Y, B.Y, C.Y)), Mx(FMath::Max3(A.X, B.X, C.X), FMath::Max3(A.Y, B.Y, C.Y));
			if (Mx.X < -R - Cell || Mn.X > R + Cell || Mx.Y < -R - Cell || Mn.Y > R + Cell) continue;
			const double Lim = R + Cell;
			for (int32 Y = FMath::FloorToInt(FMath::Max(Mn.Y, -Lim) / Cell); Y <= FMath::FloorToInt(FMath::Min(Mx.Y, Lim) / Cell); ++Y)
				for (int32 X = FMath::FloorToInt(FMath::Max(Mn.X, -Lim) / Cell); X <= FMath::FloorToInt(FMath::Min(Mx.X, Lim) / Cell); ++X)
					Bins.FindOrAdd(FIntPoint(X, Y)).Add(T);
		}
		auto Locate = [&](const FVector2d& Uv, int32& OutT, FVector3d& OutB) -> bool
		{
			const TArray<int32>* Bn = Bins.Find(FIntPoint(FMath::FloorToInt(Uv.X / Cell), FMath::FloorToInt(Uv.Y / Cell)));
			if (!Bn) return false;
			for (int32 T : *Bn)
			{
				const FIndex3i Tv = Sk.GetTriangle(T);
				FVector3d Bc;
				if (!Bary2(Uv, Param.GetUV(Tv.A), Param.GetUV(Tv.B), Param.GetUV(Tv.C), Bc)) continue;
				if (Bc.X >= -1e-4 && Bc.Y >= -1e-4 && Bc.Z >= -1e-4) { OutT = T; OutB = Bc; return true; }
			}
			return false;
		};
		// 7. triangular lattice in the map
		const int32 Nr = FMath::CeilToInt(R / H) + 1;
		const double Rh = H * 0.8660254;
		const int32 Wd = 2 * Nr + 1;
		TArray<int32> Grid; Grid.Init(-1, Wd * Wd);
		auto G = [&](int32 I, int32 J) -> int32& { return Grid[(J + Nr) * Wd + (I + Nr)]; };
		BRPlasticCore::FInput CIn;
		TArray<double> NodeUvR;
		for (int32 J = -Nr; J <= Nr; ++J)
		{
			for (int32 I = -Nr; I <= Nr; ++I)
			{
				const FVector2d Uv((I + 0.5 * (J & 1)) * H, J * Rh);
				if (Uv.SquaredLength() > R * R) continue;
				int32 T; FVector3d Bc;
				if (!Locate(Uv, T, Bc)) continue;
				const FIndex3i Tv = Sk.GetTriangle(T);
				const FVector3d P = Sk.GetVertex(Tv.A) * Bc.X + Sk.GetVertex(Tv.B) * Bc.Y + Sk.GetVertex(Tv.C) * Bc.Z;
				G(I, J) = int32(CIn.Pos.size());
				CIn.Pos.push_back(ToV3((P - Center) * 0.01));
				CIn.Carry.push_back(float(SCarry[Tv.A] * Bc.X + SCarry[Tv.B] * Bc.Y + SCarry[Tv.C] * Bc.Z));
				CIn.Pinned.push_back(Uv.Size() > R - 1.01 * H ? 1 : 0);
				NodeUvR.Add(Uv.Size());
			}
		}
		const int32 NN = int32(CIn.Pos.size());
		int32 NumUv = 0;
		for (int32 V : Sk.VertexIndicesItr()) NumUv += Param.HasUV(V) ? 1 : 0;
		const FString Diag = FString::Printf(TEXT("cand %d skin %d (flood %d) uv %d/%d bins %d nodes %d"), Cand.Num(), Sk.TriangleCount(), Skin.Num(), NumUv, Sk.VertexCount(), Bins.Num(), NN);
		if (NN < 6) return Fail(*Diag);
		std::vector<int> Inc(NN, 0);
		auto TryTri = [&](int32 A, int32 B, int32 C, const FVector2d& Cu)
		{
			if (A < 0 || B < 0 || C < 0) return;
			int32 T; FVector3d Bc;
			if (!Locate(Cu, T, Bc)) return;   // centroid over a hole / slit
			const FVector3d Pa = ToV3d(CIn.Pos[A]) * 100.0, Pb = ToV3d(CIn.Pos[B]) * 100.0, Pc = ToV3d(CIn.Pos[C]) * 100.0;   // cm
			const double Lm = FMath::Max3((Pa - Pb).Size(), (Pb - Pc).Size(), (Pc - Pa).Size());
			const double Ln = FMath::Min3((Pa - Pb).Size(), (Pb - Pc).Size(), (Pc - Pa).Size());
			if (Lm > 1.6 * H) return;          // bridges a gap
			if (Ln < 0.35 * H || 0.5 * UeNormal(Pa, Pb, Pc).Size() < 0.2 * 0.433 * H * H) return;   // collapsed onto a fold / petal
			const FIndex3i Tv = Sk.GetTriangle(T);
			const FVector3d Ns = UeNormal(Sk.GetVertex(Tv.A), Sk.GetVertex(Tv.B), Sk.GetVertex(Tv.C)).GetSafeNormal();
			const FVector3d Nl = UeNormal(Pa, Pb, Pc).GetSafeNormal();
			const double Dt = Nl.Dot(Ns);
			if (FMath::Abs(Dt) < 0.2) return;   // folded mapping
			if (Dt < 0) { CIn.Tri.push_back(A); CIn.Tri.push_back(C); CIn.Tri.push_back(B); }
			else { CIn.Tri.push_back(A); CIn.Tri.push_back(B); CIn.Tri.push_back(C); }
			++Inc[A]; ++Inc[B]; ++Inc[C];
		};
		for (int32 J = -Nr; J < Nr; ++J)
		{
			for (int32 I = -Nr; I < Nr; ++I)
			{
				const double X0 = (I + 0.5 * (J & 1)) * H, Y0 = J * Rh;
				if ((J & 1) == 0)
				{
					TryTri(G(I, J), G(I + 1, J), G(I, J + 1), FVector2d(X0 + 0.5 * H, Y0 + Rh / 3.0));
					TryTri(G(I + 1, J), G(I + 1, J + 1), G(I, J + 1), FVector2d(X0 + H, Y0 + 2.0 * Rh / 3.0));
				}
				else
				{
					TryTri(G(I, J), G(I + 1, J), G(I + 1, J + 1), FVector2d(X0 + 0.5 * H, Y0 + Rh / 3.0));
					TryTri(G(I, J), G(I + 1, J + 1), G(I, J + 1), FVector2d(X0, Y0 + 2.0 * Rh / 3.0));
				}
			}
		}
		if (CIn.Tri.size() < 9) return Fail(*(Diag + FString::Printf(TEXT(" tris %d"), int32(CIn.Tri.size() / 3))));
		// 8. supports: lattice-boundary nodes inside the disc are free on open edges / hole rims, pinned where the skin
		//    continues into structure that was not taken (rejected faces)
		for (int32 I = 0; I < NN; ++I)
		{
			if (CIn.Pinned[I] || Inc[I] >= 6 || Inc[I] == 0) continue;
			const FVector3d P = Center + ToV3d(CIn.Pos[I]) * 100.0;
			double Best = 1e30; EEdgeKind Kd = EEdgeKind::Rejected;
			for (const FBSeg& S : BSegs)
			{
				const FVector3d Ab = S.B - S.A;
				const double Tt = FMath::Clamp((P - S.A).Dot(Ab) / FMath::Max(1e-12, Ab.SquaredLength()), 0.0, 1.0);
				const double Dd = (S.A + Ab * Tt - P).SquaredLength();
				if (Dd < Best) { Best = Dd; Kd = S.K; }
			}
			CIn.Pinned[I] = (Best < FMath::Square(1.5 * H) && Kd == EEdgeKind::Open) ? 0 : 1;
		}
		std::unique_ptr<BRPlasticCore::FSolver> S(new BRPlasticCore::FSolver());
		if (!S->Init(CIn, L.Mat, L.Cfg)) return Fail(*(Diag + TEXT(" solver init")));
		L.LastBuild = Diag + FString::Printf(TEXT(" tris %d"), int32(CIn.Tri.size() / 3));
		L.S = std::move(S);
		L.Origin = Center;
		L.RadiusCm = R;
		L.HCm = H;
		L.NodeTris.assign(NN, {});
		for (size_t T = 0; T < L.S->TA.size(); ++T)
		{
			L.NodeTris[L.S->TA[T]].push_back(int(T));
			L.NodeTris[L.S->TB[T]].push_back(int(T));
			L.NodeTris[L.S->TC[T]].push_back(int(T));
		}
		L.Xw = L.S->X0;
		L.S->ComputeNormals(L.Xw, L.Nw);
		L.Bounds = FBox(ForceInit);
		for (const FV3& P : L.Xw) L.Bounds += FVector(Center + ToV3d(P) * 100.0);
		L.Bounds = L.Bounds.ExpandBy(2.0 * L.GaugeCm + 1.5 * H + 0.5);
		++L.St.Builds;
		L.St.Nodes = NN;
		L.St.PatchRadiusCm = R;
		L.St.SpacingCm = H;
		L.St.BuildMs += NowMs() - T0;
		return true;
	}

	// ─────────────────────────────────────────── loads -> solver ───────────────────────────────────────────

	static void ApplyLoad(FLattice& L, const FLoad& Ld)
	{
		BRPlasticCore::FSolver& S = *L.S;
		const FV3 P = ToV3((Ld.P - L.Origin) * 0.01);
		const FV3 D = ToV3(Ld.D);
		const double H = L.HCm * 0.01;
		switch (Ld.Kind)
		{
		case FLoad::Bullet:
			if (Ld.HoleR > 0) S.MarkHole(P, Ld.HoleR * 0.01);   // no-op for a lattice built after ApplyDamage cut it
			S.AddProjectileField(P, D, Ld.J, Ld.W, 1.5 * H, 0.8 * L.RadiusCm * 0.01, FMath::Max(Ld.HoleR, 0.0) * 0.01);
			break;
		case FLoad::Blast:
			S.AddBlast(ToV3((Ld.Src - L.Origin) * 0.01), Ld.Inc, Ld.DistM, Knob(L.Params, TEXT("blast.decay"), 1.3), Knob(L.Params, TEXT("blast.variation"), 0.12), uint32(L.Seed++ * 2654435761u));
			break;
		case FLoad::Pressure:
		{
			// impulse spread over the contact disc as a pressure impulse along the surface normal (debris / blast)
			const double Rm = FMath::Max(Ld.ContactR * 0.01, 1.5 * H);
			const double Ipa = Ld.J / (UE_DOUBLE_PI * Rm * Rm);   // Pa*s
			const FV3 Src = P - D * float(Rm * 2.0);
			S.AddBlast(Src, 0.5 * Ipa, Rm * 2.0, 0.0, Knob(L.Params, TEXT("blast.variation"), 0.12), uint32(L.Seed++ * 2654435761u));
			break;
		}
		default:
			S.AddImpulse(P, D, Ld.J, FMath::Max(Ld.ContactR * 0.01, H), 0);
			break;
		}
	}

	// ─────────────────────────────────────────── write ───────────────────────────────────────────

	struct FWriteCtx
	{
		FLattice& L;
		FDynamicMesh3& Mesh;
		std::unordered_map<uint64, std::vector<int>> Hash;   // nodes at Xw
		double Hm = 0.01;
		FWriteCtx(FLattice& InL, FDynamicMesh3& InM) : L(InL), Mesh(InM) {}

		void BuildHash()
		{
			Hash.clear();
			Hm = L.HCm * 0.01;
			for (size_t I = 0; I < L.Xw.size(); ++I)
			{
				const FV3& P = L.Xw[I];
				Hash[CellKey(FMath::FloorToInt(P.X / Hm), FMath::FloorToInt(P.Y / Hm), FMath::FloorToInt(P.Z / Hm))].push_back(int(I));
			}
		}
		/** Embeds point Pcm (cm, as the mesh currently shows it) against the written state. */
		bool Embed(const FVector3d& Pcm, FEmbed& Out, double& OutLateralCm, bool& bOutPinnedSide) const
		{
			const FVector3d Pm = (Pcm - L.Origin) * 0.01;
			const int32 Cx = FMath::FloorToInt(Pm.X / Hm), Cy = FMath::FloorToInt(Pm.Y / Hm), Cz = FMath::FloorToInt(Pm.Z / Hm);
			const BRPlasticCore::FSolver& S = *L.S;
			double Best = 1e30; int32 BestT = -1; FVector3d BestB = FVector3d(1, 0, 0);
			// the 4 nearest nodes (rings of cells until found), then their incident triangles
			int32 Near[4] = { -1, -1, -1, -1 };
			float NearD[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
			const FV3 Pf = ToV3(Pm);
			for (int32 Rg = 1; Rg <= 3 && Near[0] < 0; ++Rg)
			{
				for (int32 Z = -Rg; Z <= Rg; ++Z) for (int32 Y = -Rg; Y <= Rg; ++Y) for (int32 X = -Rg; X <= Rg; ++X)
				{
					if (Rg > 1 && FMath::Max3(FMath::Abs(X), FMath::Abs(Y), FMath::Abs(Z)) < Rg) continue;   // inner cells done
					auto It = Hash.find(CellKey(Cx + X, Cy + Y, Cz + Z));
					if (It == Hash.end()) continue;
					for (int N : It->second)
					{
						const float Dd = (L.Xw[N] - Pf).Len2();
						for (int32 Q = 0; Q < 4; ++Q)
						{
							if (Dd < NearD[Q])
							{
								for (int32 K = 3; K > Q; --K) { NearD[K] = NearD[K - 1]; Near[K] = Near[K - 1]; }
								NearD[Q] = Dd; Near[Q] = N;
								break;
							}
						}
					}
				}
			}
			for (int32 Q = 0; Q < 4; ++Q)
			{
				if (Near[Q] < 0) continue;
				for (int T : L.NodeTris[Near[Q]])
				{
					const FVector3d A = ToV3d(L.Xw[S.TA[T]]), B = ToV3d(L.Xw[S.TB[T]]), C = ToV3d(L.Xw[S.TC[T]]);
					const FVector3d Bc = ClosestBary(Pm, A, B, C);
					const double Dd = (A * Bc.X + B * Bc.Y + C * Bc.Z - Pm).SquaredLength();
					if (Dd < Best - 1e-14) { Best = Dd; BestT = T; BestB = Bc; }
				}
			}
			if (BestT < 0) return false;
			Out.Tri = BestT;
			Out.B0 = float(BestB.X);
			Out.B1 = float(BestB.Y);
			// frame at the embedded point (written state)
			FVector3d O, Tt, Ss, Nn;
			Frame(L.Xw, L.Nw, BestT, BestB, O, Tt, Ss, Nn);
			const FVector3d Dv = Pm - O;
			Out.Off = FVector3f(float(Dv.Dot(Tt)), float(Dv.Dot(Ss)), float(Dv.Dot(Nn)));
			OutLateralCm = FMath::Sqrt(double(Out.Off.X) * Out.Off.X + double(Out.Off.Y) * Out.Off.Y) * 100.0;
			bOutPinnedSide = S.Pinned[S.TA[BestT]] || S.Pinned[S.TB[BestT]] || S.Pinned[S.TC[BestT]];
			return true;
		}
		void Frame(const std::vector<FV3>& X, const std::vector<FV3>& Nrm, int32 T, const FVector3d& Bc, FVector3d& O, FVector3d& Tt, FVector3d& Ss, FVector3d& Nn) const
		{
			const BRPlasticCore::FSolver& S = *L.S;
			const FVector3d A = ToV3d(X[S.TA[T]]), B = ToV3d(X[S.TB[T]]), C = ToV3d(X[S.TC[T]]);
			O = A * Bc.X + B * Bc.Y + C * Bc.Z;
			Nn = (ToV3d(Nrm[S.TA[T]]) * Bc.X + ToV3d(Nrm[S.TB[T]]) * Bc.Y + ToV3d(Nrm[S.TC[T]]) * Bc.Z).GetSafeNormal();
			if (Nn.SquaredLength() < 0.5) Nn = UeNormal(A * 100.0, B * 100.0, C * 100.0).GetSafeNormal();
			Tt = (B - A) - Nn * (B - A).Dot(Nn);
			Tt = Tt.GetSafeNormal();
			if (Tt.SquaredLength() < 0.5) Tt = FVector3d::UnitX();
			Ss = Nn.Cross(Tt);
		}
		/** Position (cm) of an embedding in node state X / normals N. */
		FVector3d Eval(const FEmbed& E, const std::vector<FV3>& X, const std::vector<FV3>& Nrm) const
		{
			FVector3d O, Tt, Ss, Nn;
			Frame(X, Nrm, E.Tri, FVector3d(E.B0, E.B1, 1.0 - E.B0 - E.B1), O, Tt, Ss, Nn);
			return L.Origin + (O + Tt * E.Off.X + Ss * E.Off.Y + Nn * E.Off.Z) * 100.0;
		}
	};

	static bool TryEmbedVertex(FWriteCtx& Cx, int32 Vid, bool bAllowLateral)
	{
		FLattice& L = Cx.L;
		const FVector3d P = Cx.Mesh.GetVertex(Vid);
		FEmbed E;
		double Lat; bool bPinSide;
		if (!Cx.Embed(P, E, Lat, bPinSide)) return false;
		const double Band = Knob(L.Params, TEXT("embed.bandGauges"), 2.5) * L.GaugeCm + Knob(L.Params, TEXT("embed.bandCm"), 0.35);
		if (FMath::Abs(E.Off.Z) * 100.0 > Band) return false;
		E.W = 1.0f;
		if (Lat > 1e-3)
		{
			if (!bAllowLateral || Lat > 1.5 * L.HCm) return false;
			bool bNb = false;
			Cx.Mesh.EnumerateVertexVertices(Vid, [&](int32 O) { if (L.Slot.Contains(O)) bNb = true; });
			if (!bNb) return false;          // not part of the struck sheet (a separate lid, a post behind)
			if (bPinSide) E.W = float(FMath::Max(0.0, 1.0 - Lat / (1.5 * L.HCm)));
		}
		E.P0 = P;
		E.Pe0 = Cx.Eval(E, L.Xw, L.Nw);
		E.Last = P;
		E.Vid = Vid;
		int32* S = L.Slot.Find(Vid);
		if (S) L.Emb[*S] = E;
		else L.Slot.Add(Vid, L.Emb.Add(E));
		return true;
	}

	/** Recomputes the overlay normals / tangents of the elements of Tris whose vertex lies in Region (the far ends of
	 *  long faces keep their authored normals: no shading streaks along drum sides). */
	static void RecomputeLocalNormals(FDynamicMesh3& Mesh, const TSet<int32>& Tris, const FBox& Region)
	{
		FDynamicMeshAttributeSet* A = Mesh.Attributes();
		if (!A || A->NumNormalLayers() == 0) return;
		const FDynamicMeshUVOverlay* UV = A->NumUVLayers() > 0 ? A->GetUVLayer(0) : nullptr;
		struct FTT { FVector3d N, T, B; double Area; };
		TMap<int32, FTT> Cache;
		auto Get = [&](int32 T) -> const FTT&
		{
			if (const FTT* F = Cache.Find(T)) return *F;
			FTT R;
			FVector3d P0, P1, P2;
			Mesh.GetTriVertices(T, P0, P1, P2);
			const FVector3d X = UeNormal(P0, P1, P2);
			R.Area = 0.5 * X.Length();
			R.N = X.GetSafeNormal();
			R.T = FVector3d::Zero(); R.B = FVector3d::Zero();
			if (UV && UV->IsSetTriangle(T))
			{
				const FIndex3i E = UV->GetTriangle(T);
				const FVector2f U0 = UV->GetElement(E.A), U1 = UV->GetElement(E.B), U2 = UV->GetElement(E.C);
				const FVector3d E1 = P1 - P0, E2 = P2 - P0;
				const double Du1 = U1.X - U0.X, Dv1 = U1.Y - U0.Y, Du2 = U2.X - U0.X, Dv2 = U2.Y - U0.Y;
				const double Rr = Du1 * Dv2 - Du2 * Dv1;
				if (FMath::Abs(Rr) > 1e-14) { R.T = (E1 * Dv2 - E2 * Dv1) / Rr; R.B = (E2 * Du1 - E1 * Du2) / Rr; }
			}
			return Cache.Add(T, R);
		};
		for (int32 Layer = 0; Layer < FMath::Min(3, A->NumNormalLayers()); ++Layer)
		{
			FDynamicMeshNormalOverlay* O = A->GetNormalLayer(Layer);
			TSet<int32> Elems;
			for (int32 T : Tris) if (Mesh.IsTriangle(T) && O->IsSetTriangle(T)) { const FIndex3i E = O->GetTriangle(T); Elems.Add(E.A); Elems.Add(E.B); Elems.Add(E.C); }
			for (int32 E : Elems)
			{
				const int32 V = O->GetParentVertex(E);
				if (!Mesh.IsVertex(V) || !Region.IsInside(FVector(Mesh.GetVertex(V)))) continue;
				FVector3d N = FVector3d::Zero(), Tg = FVector3d::Zero(), Bt = FVector3d::Zero();
				Mesh.EnumerateVertexTriangles(V, [&](int32 T)
				{
					if (!O->IsSetTriangle(T)) return;
					const FIndex3i Te = O->GetTriangle(T);
					if (Te.A != E && Te.B != E && Te.C != E) return;
					const FTT& F = Get(T);
					N += F.N * F.Area; Tg += F.T * F.Area; Bt += F.B * F.Area;
				});
				N = N.GetSafeNormal();
				if (N.SquaredLength() < 0.5) continue;
				FVector3d Out = N;
				if (Layer >= 1)
				{
					FVector3d T1 = (Tg - N * Tg.Dot(N)).GetSafeNormal();
					if (T1.SquaredLength() < 0.5) { FVector3d Ax = FMath::Abs(N.X) < 0.9 ? FVector3d::UnitX() : FVector3d::UnitY(); T1 = (Ax - N * Ax.Dot(N)).GetSafeNormal(); }
					Out = T1;
					if (Layer == 2)
					{
						FVector3d B1 = (Bt - N * Bt.Dot(N) - T1 * Bt.Dot(T1)).GetSafeNormal();
						if (B1.SquaredLength() < 0.5) B1 = N.Cross(T1);
						Out = B1;
					}
				}
				O->SetElement(E, FVector3f(Out));
			}
		}
	}

	/** Writes the solver state into the mesh. */
	static bool WriteMesh(FLattice& L, FDynamicMesh3& Mesh)
	{
		if (!L.S) return false;
		const double T0 = NowMs();
		BRPlasticCore::FSolver& S = *L.S;
		FWriteCtx Cx(L, Mesh);
		Cx.BuildHash();
		std::vector<FV3> Nx;
		S.ComputeNormals(S.X, Nx);
		// region: written + current lattice, expanded by the embedding band
		FBox Bx(ForceInit);
		for (size_t I = 0; I < S.X.size(); ++I) { Bx += FVector(L.Origin + ToV3d(S.X[I]) * 100.0); Bx += FVector(L.Origin + ToV3d(L.Xw[I]) * 100.0); }
		Bx = Bx.ExpandBy(2.5 * L.GaugeCm + 1.5 * L.HCm + 0.5);
		L.Bounds = Bx;
		// per-node displacement increment of this write (cm): only where nodes move is there anything to embed / refine
		const int32 NN = int32(S.X.size());
		std::vector<FVector3d> Inc(NN);
		double MaxInc = 0;
		for (int32 I = 0; I < NN; ++I) { Inc[I] = ToV3d(S.X[I] - L.Xw[I]) * 100.0; MaxInc = FMath::Max(MaxInc, Inc[I].Size()); }
		const double Hm = L.HCm * 0.01;
		auto NearestNode = [&](const FVector3d& Pcm, double& OutDcm) -> int32
		{
			const FVector3d Pm = (Pcm - L.Origin) * 0.01;
			const FV3 Pf = ToV3(Pm);
			const int32 Cx0 = FMath::FloorToInt(Pm.X / Hm), Cy0 = FMath::FloorToInt(Pm.Y / Hm), Cz0 = FMath::FloorToInt(Pm.Z / Hm);
			int32 Best = -1; float Bd = 1e30f;
			for (int32 Z = -1; Z <= 1; ++Z) for (int32 Y = -1; Y <= 1; ++Y) for (int32 X = -1; X <= 1; ++X)
			{
				auto It = Cx.Hash.find(CellKey(Cx0 + X, Cy0 + Y, Cz0 + Z));
				if (It == Cx.Hash.end()) continue;
				for (int N : It->second) { const float D2 = (L.Xw[N] - Pf).Len2(); if (D2 < Bd) { Bd = D2; Best = N; } }
			}
			OutDcm = Best >= 0 ? FMath::Sqrt(double(Bd)) * 100.0 : 1e30;
			return Best;
		};
		// increment at a point of the written surface: barycentric over the nearest node's triangles
		auto IncAt = [&](const FVector3d& Pcm) -> FVector3d
		{
			double Dn;
			const int32 N = NearestNode(Pcm, Dn);
			if (N < 0 || Dn > 1.5 * L.HCm) return FVector3d::Zero();
			const FVector3d Pm = (Pcm - L.Origin) * 0.01;
			double Best = 1e30; FVector3d Out = Inc[N];
			for (int T : L.NodeTris[N])
			{
				const FVector3d A = ToV3d(L.Xw[S.TA[T]]), B = ToV3d(L.Xw[S.TB[T]]), C = ToV3d(L.Xw[S.TC[T]]);
				const FVector3d Bc = ClosestBary(Pm, A, B, C);
				const double Dd = (A * Bc.X + B * Bc.Y + C * Bc.Z - Pm).SquaredLength();
				if (Dd < Best) { Best = Dd; Out = Inc[S.TA[T]] * Bc.X + Inc[S.TB[T]] * Bc.Y + Inc[S.TC[T]] * Bc.Z; }
			}
			return Out;
		};
		const double MoveEps = Knob(L.Params, TEXT("embed.minMoveCm"), 1e-4);
		// 1. embed vertices that are new / moved by someone else, lazily: only near nodes that move in this write
		TArray<int32> Lateral;
		if (MaxInc > MoveEps)
		{
			for (int32 Vid : Mesh.VertexIndicesItr())
			{
				const FVector3d P = Mesh.GetVertex(Vid);
				if (!Bx.IsInside(FVector(P))) continue;
				if (const int32* Sl = L.Slot.Find(Vid))
				{
					if ((L.Emb[*Sl].Last - P).SquaredLength() < 1e-8) continue;
				}
				double Dn;
				const int32 N = NearestNode(P, Dn);
				if (N < 0 || Inc[N].Size() < MoveEps) continue;
				if (!TryEmbedVertex(Cx, Vid, false)) Lateral.Add(Vid);
			}
			for (int32 Pass = 0; Pass < 3 && Lateral.Num(); ++Pass)
			{
				TArray<int32> Next;
				for (int32 Vid : Lateral) if (!TryEmbedVertex(Cx, Vid, true)) Next.Add(Vid);
				if (Next.Num() == Lateral.Num()) break;
				Lateral = MoveTemp(Next);
			}
			for (int32 Vid : Lateral)
			{
				if (const int32* Sl = L.Slot.Find(Vid)) { L.Emb[*Sl].Vid = -1; L.Slot.Remove(Vid); }
			}
		}
		auto Disp = [&](const FEmbed& E) { return (Cx.Eval(E, S.X, Nx) - E.Pe0) * double(E.W); };
		// 2. refine the render mesh where this write's displacement is not linear over an edge (coarse faces over a dent
		//    included). Caps: per write, per lattice, per mesh.
		const int32 MaxSplits = FMath::Min(int32(Knob(L.Params, TEXT("refine.maxSplitsPerWrite"), 1200)),
			FMath::Max(0, int32(Knob(L.Params, TEXT("refine.maxSplitsPerLattice"), 2500)) - L.LatticeSplits));
		const double Tol = Knob(L.Params, TEXT("refine.tolCm"), 0.05);
		const double MinEdge = FMath::Max(Knob(L.Params, TEXT("refine.minEdgeCm"), 0.4), Knob(L.Params, TEXT("refine.minEdgeH"), 0.8) * L.HCm);
		const double CoarseEdge = Knob(L.Params, TEXT("refine.coarseEdgeH"), 3.0) * L.HCm;
		const double GradeEdge = Knob(L.Params, TEXT("refine.gradeEdgeH"), 6.0) * L.HCm;   // long faces next to moved vertices
		const bool bRefine = MaxInc > Tol && MaxSplits > 0 && Mesh.TriangleCount() < int32(Knob(L.Params, TEXT("refine.maxMeshTris"), 80000));
		int32 Splits = 0;
		TArray<int32> Region;   // triangles of the region, gathered once; splits append theirs
		if (bRefine)
		{
			for (int32 Tid : Mesh.TriangleIndicesItr())
			{
				FVector3d A, B, C;
				Mesh.GetTriVertices(Tid, A, B, C);
				const FVector3d Mn = A.ComponentMin(B).ComponentMin(C), Mx = A.ComponentMax(B).ComponentMax(C);
				if (Bx.Intersect(FBox(FVector(Mn), FVector(Mx)))) Region.Add(Tid);
			}
		}
		TArray<int32> Work = Region;
		for (int32 Pass = 0; bRefine && Pass < 6 && Splits < MaxSplits && Work.Num(); ++Pass)
		{
			TArray<int32> ToSplit;
			TSet<int32> Seen;
			TArray<int32> Next;
			for (int32 Tid : Work)
			{
				if (!Mesh.IsTriangle(Tid)) continue;
				const FIndex3i Te = Mesh.GetTriEdges(Tid);
				for (int32 Q = 0; Q < 3; ++Q)
				{
					const int32 E = Te[Q];
					if (Seen.Contains(E)) continue;
					Seen.Add(E);
					const FIndex2i Ev = Mesh.GetEdgeV(E);
					const FVector3d Pa = Mesh.GetVertex(Ev.A), Pb = Mesh.GetVertex(Ev.B);
					const double Len = (Pa - Pb).Size();
					if (Len < MinEdge) continue;
					const FVector3d Dm = IncAt(0.5 * (Pa + Pb));
					const int32* Sa = L.Slot.Find(Ev.A);
					const int32* Sb = L.Slot.Find(Ev.B);
					const FVector3d Da = Sa ? FVector3d(L.Emb[*Sa].P0 + Disp(L.Emb[*Sa]) - L.Emb[*Sa].Last) : IncAt(Pa);
					const FVector3d Db = Sb ? FVector3d(L.Emb[*Sb].P0 + Disp(L.Emb[*Sb]) - L.Emb[*Sb].Last) : IncAt(Pb);
					const double Half2 = Tol * Tol * 0.25;
					// a long edge touching the moving region (either end or its middle) is graded down to CoarseEdge, so
					// one moved vertex never shades a whole long face (drum sides, coarse signs)
					if (Len > CoarseEdge && Dm.SquaredLength() > Half2) { ToSplit.Add(E); continue; }
					if (Len > GradeEdge && (Da.SquaredLength() > 16.0 * Half2 || Db.SquaredLength() > 16.0 * Half2)) { ToSplit.Add(E); continue; }
					if (Dm.SquaredLength() < Half2) continue;
					if ((Dm - 0.5 * (Da + Db)).Size() > Tol) ToSplit.Add(E);
				}
			}
			if (ToSplit.Num() == 0) break;
			for (int32 E : ToSplit)
			{
				if (Splits >= MaxSplits) break;
				if (!Mesh.IsEdge(E)) continue;
				FDynamicMesh3::FEdgeSplitInfo Si;
				if (Mesh.SplitEdge(E, Si) == EMeshResult::Ok)
				{
					++Splits;
					Next.Add(Si.OriginalTriangles.A); Next.Add(Si.NewTriangles.A);
					if (Si.NewTriangles.B >= 0) { Next.Add(Si.OriginalTriangles.B); Next.Add(Si.NewTriangles.B); }
					if (!TryEmbedVertex(Cx, Si.NewVertex, false)) TryEmbedVertex(Cx, Si.NewVertex, true);
				}
			}
			Work = MoveTemp(Next);
		}
		L.LatticeSplits += Splits;
		L.St.Splits += Splits;
		// 3. displace
		std::vector<float> NStrain;
		S.NodeStrain(NStrain);
		FEpsAttr* EpsA = nullptr;
		if (Mesh.HasAttributes())
		{
			FDynamicMeshAttributeSet* At = Mesh.Attributes();
			if (!At->HasAttachedAttribute(GEpsAttr)) At->AttachAttribute(GEpsAttr, new FEpsAttr(&Mesh));
			EpsA = static_cast<FEpsAttr*>(At->GetAttachedAttribute(GEpsAttr));
		}
		TSet<int32> Touched;
		FBox MovedBox(ForceInit);
		bool bMoved = false;
		double MaxD = 0;
		for (FEmbed& E : L.Emb)
		{
			if (E.Vid < 0 || !Mesh.IsVertex(E.Vid)) continue;
			const FVector3d Np = E.P0 + Disp(E);
			if (Np.ContainsNaN()) continue;
			MaxD = FMath::Max(MaxD, (Np - E.P0).Size());
			if ((Np - E.Last).SquaredLength() > 1e-8)
			{
				Mesh.SetVertex(E.Vid, Np);
				E.Last = Np;
				bMoved = true;
				MovedBox += FVector(Np);
				Mesh.EnumerateVertexTriangles(E.Vid, [&](int32 T) { Touched.Add(T); });
			}
			if (EpsA)
			{
				const BRPlasticCore::FSolver& Sv = S;
				const float B2 = 1.0f - E.B0 - E.B1;
				const float Ev = NStrain[Sv.TA[E.Tri]] * E.B0 + NStrain[Sv.TB[E.Tri]] * E.B1 + NStrain[Sv.TC[E.Tri]] * B2;
				float Old = 0;
				EpsA->GetValue(E.Vid, &Old);
				if (Ev > Old) EpsA->SetValue(E.Vid, &Ev);
			}
		}
		if (Touched.Num()) RecomputeLocalNormals(Mesh, Touched, MovedBox.ExpandBy(0.25 * L.HCm));
		L.Xw = S.X;
		L.Nw = Nx;
		L.bDirty = false;
		L.St.Embedded = L.Slot.Num();
		L.St.MaxDispCm = FMath::Max(L.St.MaxDispCm, MaxD);
		L.St.WriteMs += NowMs() - T0;
		return bMoved || Splits > 0;
	}

	static void CollectTears(FLattice& L)
	{
		if (!L.S) return;
		std::vector<BRPlasticCore::FTearOut> Tr;
		L.S->TakeTears(Tr);
		std::sort(Tr.begin(), Tr.end(), [](const BRPlasticCore::FTearOut& A, const BRPlasticCore::FTearOut& B) { return A.Len > B.Len; });
		const double MinLenCm = Knob(L.Params, TEXT("tear.minLenCm"), 1.0);
		const int32 MaxN = int32(Knob(L.Params, TEXT("tear.maxPerSolve"), 4));
		int32 Kept = 0;
		for (const BRPlasticCore::FTearOut& T : Tr)
		{
			if (T.Len * 100.0 < MinLenCm || Kept >= MaxN) continue;
			++Kept;
			FTear O;
			O.PosLocal = FVector(L.Origin + ToV3d(T.Pos) * 100.0);
			O.DirLocal = FVector(ToV3d(T.Dir).GetSafeNormal());
			O.LenCm = T.Len * 100.0;
			O.Strain = T.Strain;
			L.Tears.Add(O);
			++L.St.Tears;
		}
	}

	static void SolveFor(FLattice& L, double BudgetMs)
	{
		if (!L.S || !L.S->IsActive()) return;
		const double T0 = NowMs();
		L.S->Step(BudgetMs, 1 << 20);
		L.bDirty = true;
		L.St.SolveMs += NowMs() - T0;
		const BRPlasticCore::FStats Cs = L.S->Stats();
		L.St.Substeps = Cs.Substeps;
		L.St.MaxStrain = FMath::Max(L.St.MaxStrain, Cs.MaxPlastic);
		L.St.PlasticWorkJ = Cs.PlasticWorkJ;
		L.BlowUps = Cs.BlowUps;
		CollectTears(L);
	}

	static void LogSettled(FLattice& L)
	{
		if (L.bLoggedSettle || !L.S || L.S->IsActive() || Knob(L.Params, TEXT("log"), 1.0) < 0.5) return;
		L.bLoggedSettle = true;
		UE_LOG(LogBRPlastic, Log, TEXT("BRPLASTIC settled at (%.0f %.0f %.0f) %s"), L.Origin.X, L.Origin.Y, L.Origin.Z, *Describe(L));
	}

	/** Does the active lattice cover this load at a usable resolution? */
	static bool Takes(const FLattice& L, const FLoad& Ld)
	{
		if (!L.S || !L.S->IsActive()) return false;
		double R, H;
		SizeFor(L, Ld, R, H);
		if (H < 0.6 * L.HCm) return false;
		const double Dd = (Ld.P - L.Origin).Size();
		return Dd + 0.5 * R < L.RadiusCm;
	}

	bool ApplyToMesh(const FLattice& Lc, FDynamicMesh3& Mesh)
	{
		FLattice& L = const_cast<FLattice&>(Lc);   // the lattice is the caller's per-component solver state (one thread)
		bool bChanged = false;
		const double ApplyBudget = Knob(L.Params, TEXT("solver.applyBudgetMs"), 3.0);
		while (L.Pending.Num() > 0)
		{
			const FLoad First = L.Pending[0];
			if (Takes(L, First))
			{
				ApplyLoad(L, First);
				L.Pending.RemoveAt(0);
				continue;
			}
			// the current lattice cannot take it: bring it to rest and write it, then build one around this load
			if (L.S && L.S->IsActive())
			{
				L.S->Finish(Knob(L.Params, TEXT("solver.finishBudgetMs"), 12.0));
				CollectTears(L);
				L.bDirty = true;
			}
			if (L.S && L.bDirty) bChanged |= WriteMesh(L, Mesh);
			double R, H;
			SizeFor(L, First, R, H);
			// fold the other queued loads that fit into the same patch
			if (!BuildAt(L, Mesh, First.P, First.N, R, H))
			{
				L.Pending.RemoveAt(0);   // no metal surface here (the hole took it all, or a miss)
				continue;
			}
			ApplyLoad(L, First);
			L.Pending.RemoveAt(0);
			for (int32 K = 0; K < L.Pending.Num();)
			{
				if ((L.Pending[K].P - L.Origin).Size() < 0.6 * R && L.Pending[K].Kind == First.Kind) { ApplyLoad(L, L.Pending[K]); L.Pending.RemoveAt(K); }
				else ++K;
			}
			SolveFor(L, ApplyBudget);
			bChanged |= WriteMesh(L, Mesh);
		}
		if (L.S && L.bDirty) bChanged |= WriteMesh(L, Mesh);
		LogSettled(L);
		return bChanged;
	}

	bool Step(FLattice& L, double Dt)
	{
		(void)Dt;   // the impact transient is far shorter than a frame: the solver runs on its own clock within a CPU budget
		if (L.S && L.S->IsActive()) SolveFor(L, Knob(L.Params, TEXT("solver.stepBudgetMs"), 2.0));
		return L.Pending.Num() > 0 || (L.S && L.S->IsActive()) || L.bDirty;
	}

	bool Finish(FLattice& L, FDynamicMesh3& Mesh)
	{
		bool bCh = ApplyToMesh(L, Mesh);
		if (L.S && L.S->IsActive())
		{
			L.S->Finish(Knob(L.Params, TEXT("solver.finishBudgetMs"), 12.0));
			CollectTears(L);
			L.bDirty = true;
		}
		if (L.bDirty) bCh |= WriteMesh(L, Mesh);
		return bCh;
	}

	void TakeTears(FLattice& L, TArray<FTear>& Out)
	{
		Out.Append(L.Tears);
		L.Tears.Reset();
	}

	bool IsSettled(const FLattice& L) { return L.Pending.Num() == 0 && !(L.S && L.S->IsActive()) && !L.bDirty; }
	FBox BoundsLocal(const FLattice& L) { return L.Bounds; }
	FStats GetStats(const FLattice& L) { FStats S = L.St; S.bActive = !IsSettled(L); return S; }

	FString Describe(const FLattice& L)
	{
		const FStats& S = L.St;
		return FString::Printf(TEXT("plastic [%s t=%.2fcm] builds %d nodes %d (R %.1f h %.2f cm) loads %d substeps %lld | build %.2f solve %.2f write %.2f ms | maxDisp %.2f cm eps %.3f Wpl %.1f J | embedded %d splits %d tears %d%s"),
			*L.Params.MaterialId.ToString(), L.GaugeCm, S.Builds, S.Nodes, S.PatchRadiusCm, S.SpacingCm, S.Loads, (long long)S.Substeps, S.BuildMs, S.SolveMs, S.WriteMs,
			S.MaxDispCm, S.MaxStrain, S.PlasticWorkJ, S.Embedded, S.Splits, S.Tears, IsSettled(L) ? TEXT("") : TEXT(" (active)")) + FString::Printf(TEXT(" blowups %d"), L.BlowUps) + TEXT(" | build: ") + L.LastBuild;
	}
}
