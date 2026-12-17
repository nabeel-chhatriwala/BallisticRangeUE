// COVERAGE: trees, game-thread side (hit policy, jobs, replacement, rigid pieces, felling hinge, reset).
#include "Destruction/BRCoverageImpl.h"
#include "Destruction/BRDestructionSubsystem.h"

#include "Async/Async.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDamageSurface.h"
#include "Destruction/BRDestructionFx.h"
#include "Dom/JsonObject.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "Water/BRWaterSubsystem.h"
#include "Perf/BRPerfGovernor.h"
#include "GameFramework/WorldSettings.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "HAL/PlatformMemory.h"
#include "Intersection/IntrRay3Triangle3.h"
#include "HAL/LowLevelMemTracker.h"
#include "Weapon/BRFxSubsystem.h"
#if WITH_EDITOR
#include "MeshDescription.h"
#include "MeshDescriptionToDynamicMesh.h"
#include "StaticMeshAttributes.h"
#include "DynamicMesh/MeshNormals.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogBRCovTree, Log, All);

using namespace UE::Geometry;

// W11 FLOAT: a tree piece frozen by the live-piece budget was never simulated again: when what it lay on went (a dug
// crater, a dusted piece, released near-tree collision) it hung in the air. Frozen pieces are re-checked every budget pass.
static TAutoConsoleVariable<int32> CVarBRCovTreeRewake(TEXT("br.cov.TreeRewake"), 1, TEXT("W11 FLOAT: 1 (default) = a budget-frozen tree piece simulates again when its support goes; 0 = old behaviour."));
using FCovTree = BRCoverage::FTree;
using FCovModel = BRCoverage::FTreeModel;
using FCovPart = BRCoverage::FPart;
using ECovPart = BRCoverage::EPart;
using FCovSection = BRCoverage::FSection;
using FCovSnap = BRCoverage::FTreeSnap;
using FCovWork = BRCoverage::FTreeWork;
using FCovJob = BRCoverage::FTreeJob;
using FCovPiece = BRCoverage::FTreePieceOut;

namespace
{
double CovTNum(const TCHAR* Key, double Def)
{
	return BRCoverage::Num(*FString::Printf(TEXT("trees.%s"), Key), Def);
}

/** Species knobs: coverage.json trees.species.<keyword> matched on the mesh name (first match), else soft / hardwood. */
struct FCovSpecies
{
	double Density = 850.0, MorMPa = 40.0, CompMPa = 20.0;
	double WmlKJm3 = 45.0;   // work to maximum load in bending, green (Wood Handbook FPL-GTR-190 table 5-3a: pines 35-55)
	double BasicSG = 0.40;   // oven-dry mass / green volume (Wood Handbook table 5-3a): green / dry mass = Density / (SG x 1000)
	double JenkinsB0 = -2.5356, JenkinsB1 = 2.4349;   // Jenkins et al. 2003 table 4: pine group
	double JenkinsMaxDbh = 180.0;                      // largest dbh of the equation's source data (table 4)
	bool bHardwood = false;
};
FCovSpecies CovSpeciesFor(const FString& MeshName)
{
	FCovSpecies S;
	const FString L = MeshName.ToLower();
	if (L.Contains(TEXT("fir")))
	{
		S.BasicSG = 0.37;
		S.JenkinsB0 = -2.5384;   // Jenkins et al. 2003: true fir / hemlock
		S.JenkinsB1 = 2.4814;
		S.JenkinsMaxDbh = 230.0;
	}
	S.bHardwood = L.Contains(TEXT("broad")) || L.Contains(TEXT("jacaranda")) || L.Contains(TEXT("oak")) || L.Contains(TEXT("searsia")) || L.Contains(TEXT("tree_small"));
	if (S.bHardwood)
	{
		S.Density = 950.0;
		S.MorMPa = 55.0;
		S.CompMPa = 25.0;
		S.WmlKJm3 = 75.0;   // oaks / hard broadleaves, green: 70-90 kJ/m3 (table 5-3a)
		S.BasicSG = 0.56;
		S.JenkinsB0 = -2.4800;   // Jenkins et al. 2003: mixed hardwood
		S.JenkinsB1 = 2.4835;
		S.JenkinsMaxDbh = 56.0;
	}
	if (const TSharedPtr<FJsonObject> Sp = BRData::Obj(BRCoverage::Cfg(), TEXT("trees.species")))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Kv : Sp->Values)
		{
			const FString Key = *Kv.Key;
			if (Key.StartsWith(TEXT("_")) || !L.Contains(Key.ToLower()))
			{
				continue;
			}
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (Kv.Value.IsValid() && Kv.Value->TryGetObject(O) && O && O->IsValid())
			{
				S.Density = BRData::Num(*O, TEXT("densityKgM3"), S.Density);
				S.MorMPa = BRData::Num(*O, TEXT("morMPa"), S.MorMPa);
				S.CompMPa = BRData::Num(*O, TEXT("compMPa"), S.CompMPa);
				S.WmlKJm3 = BRData::Num(*O, TEXT("wmlKJm3"), S.WmlKJm3);
				S.BasicSG = BRData::Num(*O, TEXT("basicSG"), S.BasicSG);
				S.JenkinsB0 = BRData::Num(*O, TEXT("jenkinsB0"), S.JenkinsB0);
				S.JenkinsB1 = BRData::Num(*O, TEXT("jenkinsB1"), S.JenkinsB1);
				S.JenkinsMaxDbh = BRData::Num(*O, TEXT("jenkinsMaxDbhCm"), S.JenkinsMaxDbh);
				S.bHardwood = BRData::Str(*O, TEXT("group"), S.bHardwood ? TEXT("hardwood") : TEXT("softwood")) == TEXT("hardwood");
			}
			break;
		}
	}
	return S;
}

/** Jenkins et al. 2003 foliage / above-ground biomass ratio. */
double CovFoliageRatio(double DbhCm, bool bHardwood)
{
	const double D = FMath::Max(2.5, DbhCm);
	const double R = bHardwood ? FMath::Exp(-4.0813 + 5.8816 / D) : FMath::Exp(-2.9584 + 4.4766 / D);
	return FMath::Clamp(R, 0.01, 0.35);
}

FVector3d CovSP(const FVector3d& P, const FVector& S)
{
	return FVector3d(P.X * S.X, P.Y * S.Y, P.Z * S.Z);
}

uint64 CovSecKey(int32 Part, int32 Station)
{
	return (static_cast<uint64>(static_cast<uint32>(Part)) << 32) | static_cast<uint32>(Station + 1000000);
}

FVector CovDeflected(const FVector& Dir, float SpeedIn, float SpeedOut, int32 Seed)
{
	const float Loss = SpeedIn > 1.f ? FMath::Clamp(1.f - SpeedOut / SpeedIn, 0.f, 1.f) : 1.f;
	const float Sigma = FMath::DegreesToRadians(0.4f + 5.f * Loss);
	const FVector Side = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal();
	const FVector Up = FVector::CrossProduct(Side, Dir).GetSafeNormal();
	const double A = (BRCoverage::Hash01(Seed, 1) - 0.5) * 2.0 * Sigma, B = (BRCoverage::Hash01(Seed, 2) - 0.5) * 2.0 * Sigma;
	return (Dir + Side * FMath::Tan(A) + Up * FMath::Tan(B)).GetSafeNormal();
}
}

// ─── model registry ────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRCoverageSubsystem::IsTreeComponent(const UPrimitiveComponent* C) const
{
	const UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(C);
	if (!I || !I->GetStaticMesh() || !BRCoverage::Bool(TEXT("trees.enabled"), true))
	{
		return false;
	}
	static TMap<FObjectKey, bool> Cache;
	static int32 CacheV = -1;
	if (CacheV != BRData::Version())
	{
		Cache.Reset();
		CacheV = BRData::Version();
	}
	if (const bool* B = Cache.Find(FObjectKey(I)))
	{
		return *B;
	}
	FString Names = I->GetStaticMesh()->GetName() + TEXT(" ") + I->GetName();
	if (const AActor* A = I->GetOwner())
	{
		Names += TEXT(" ") + A->GetName();
#if WITH_EDITOR
		Names += TEXT(" ") + A->GetActorLabel();
#endif
	}
	const FBRMaterialDef* D = UBRDestructionSubsystem::ClassifyNamesDef(FString(), Names.ToLower());
	const bool bTree = D && D->Archetype == EBRDestMat::Foliage;
	Cache.Add(FObjectKey(I), bTree);
	return bTree;
}

TSharedPtr<const FCovModel, ESPMode::ThreadSafe> UBRCoverageSubsystem::TreeModel(UStaticMesh* Mesh, UPrimitiveComponent* Comp, bool bStart)
{
	if (!Mesh)
	{
		return nullptr;
	}
	if (TSharedPtr<FCovModel, ESPMode::ThreadSafe>* M = Models.Find(Mesh))
	{
		return (*M)->bDone && (*M)->bOk ? *M : nullptr;
	}
	if (!bStart || !Comp)
	{
		return nullptr;
	}
	TSharedPtr<FCovModel, ESPMode::ThreadSafe> M = MakeShared<FCovModel, ESPMode::ThreadSafe>();
	M->Name = Mesh->GetName();
	M->bLocalOnly = Mesh->IsNaniteEnabled() && BRCoverage::Bool(TEXT("trees.naniteLocalOnly"), false);
	TArray<uint8> TrunkMat;
	const TArray<FName> Slots = Comp->GetMaterialSlotNames();
	for (int32 K = 0; K < FMath::Max(1, Comp->GetNumMaterials()); ++K)
	{
		UMaterialInterface* Mi = Comp->GetMaterial(K);
		M->CardMat.Add(BRCoverage::IsCardMaterial(Mi) ? 1 : 0);
		const FString N = (Mi ? Mi->GetName() : FString()) + TEXT(" ") + (Slots.IsValidIndex(K) ? Slots[K].ToString() : FString());
		TrunkMat.Add(N.ToLower().Contains(TEXT("trunk")) ? 1 : 0);
	}
	Models.Add(Mesh, M);
	const int32 MaxTris = static_cast<int32>(CovTNum(TEXT("modelMaxTris"), 150000));
	// conversion geometry (memory pass 2): read here, built on the worker after the model
	const bool bConv = BRCoverage::Bool(TEXT("trees.conversion.enabled"), true);
	const int32 ConvBark = static_cast<int32>(CovTNum(TEXT("conversion.barkTris"), 16000));
	const int32 ConvCards = static_cast<int32>(CovTNum(TEXT("conversion.cardTris"), 24000));
	const double ConvGrow = CovTNum(TEXT("conversion.maxLeafScale"), 2.0);
	const double ConvBudgetMs = CovTNum(TEXT("conversion.decimateBudgetMs"), 8000.0);
	const double ConvKeepR = CovTNum(TEXT("conversion.keepRadiusCm"), 6.0);
	auto BuildConv = [bConv, ConvBark, ConvCards, ConvGrow, ConvBudgetMs, ConvKeepR](FCovModel& Mo)
	{
		if (bConv && Mo.Parts.Num() > 0)
		{
			BRCoverage::BuildConvMesh(Mo, ConvBark, ConvCards, ConvGrow, ConvBudgetMs, ConvKeepR);
			UE_LOG(LogBRCovTree, Log, TEXT("BRCOV model %s: %d tris; %s"), *Mo.Name, Mo.Mesh.TriangleCount(), *Mo.ConvNote);
		}
	};
	UStaticMesh* Raw = Mesh;
#if WITH_EDITOR
	// Nanite: the CPU render data is a coarse fallback proxy; the full-detail source is the MeshDescription (uncooked game,
	// WITH_EDITOR). FStaticMeshSourceModel::LoadMeshDescription is thread-safe (lock + bulk payload; the editor's async
	// mesh builds call it on workers), so loading, conversion and reduction all run on ONE worker queue (a 4M-tri source
	// description is ~0.5 GB while it lives) -- nothing on the game thread but this setup.
	if (Mesh->IsNaniteEnabled() && !M->bLocalOnly && Mesh->GetNumSourceModels() > 0 && Mesh->GetSourceModel(0).IsSourceModelInitialized())
	{
		TMap<FName, int32> SlotIndex;
		for (int32 K = 0; K < Mesh->GetStaticMaterials().Num(); ++K)
		{
			SlotIndex.Add(Mesh->GetStaticMaterials()[K].ImportedMaterialSlotName, K);
		}
		const FStaticMeshSourceModel* Src = &Mesh->GetSourceModel(0);
		const bool bRecomputeN = Src->BuildSettings.bRecomputeNormals;
		const int32 BarkTarget = static_cast<int32>(CovTNum(TEXT("nanite.barkTris"), 50000));
		const int32 CardBudget = static_cast<int32>(CovTNum(TEXT("nanite.cardTris"), 120000));
		const double MaxLeafScale = CovTNum(TEXT("nanite.maxLeafScale"), 3.0);
		const int32 MaxSrc = static_cast<int32>(CovTNum(TEXT("nanite.maxSourceTris"), 6000000));
		TArray<uint8> CardMat = M->CardMat;
		Async(EAsyncExecution::ThreadPool, [M, Src, SlotIndex, CardMat, bRecomputeN, BarkTarget, CardBudget, MaxLeafScale, MaxSrc, TrunkMat, BuildConv]() mutable
		{
			static FCriticalSection GNaniteQueue;   // one source description in memory at a time
			FScopeLock Lock(&GNaniteQueue);
			// LEAD 2026-11-29: quitting while builds are queued destroyed the mesh under LoadMeshDescription (its source-model
			// lock still held -> "Destroying a lock that is still held!" at exit); Deinitialize sets bAbort and waits
			if (M->bAbort)
			{
				M->Error = TEXT("aborted (shutdown)");
				M->bDone = true;
				return;
			}
			LLM_SCOPE_BYNAME(TEXT("BR/CoverageModels"));
			const double T0 = FPlatformTime::Seconds();
			FMeshDescription Md;
			if (!Src->LoadMeshDescription(Md) || Md.Triangles().Num() == 0 || Md.Triangles().Num() > MaxSrc)
			{
				M->Error = FString::Printf(TEXT("no usable MeshDescription (%d tris)"), Md.Triangles().Num());
				M->bLocalOnly = true;
				M->bDone = true;
				return;
			}
			if (M->bAbort)
			{
				M->Error = TEXT("aborted (shutdown)");
				M->bDone = true;
				return;
			}
			const double LoadMs = (FPlatformTime::Seconds() - T0) * 1000.0;
			FStaticMeshConstAttributes Attr(Md);
			TVertexAttributesConstRef<FVector3f> Pos = Attr.GetVertexPositions();
			TVertexInstanceAttributesConstRef<FVector2f> Uvs = Attr.GetVertexInstanceUVs();
			TVertexInstanceAttributesConstRef<FVector3f> Nrm = Attr.GetVertexInstanceNormals();
			TPolygonGroupAttributesConstRef<FName> SlotNames = Attr.GetPolygonGroupMaterialSlotNames();
			TArray<int32> GroupSlot;
			GroupSlot.Init(0, Md.PolygonGroups().GetArraySize());
			for (const FPolygonGroupID G : Md.PolygonGroups().GetElementIDs())
			{
				const int32* Si = SlotIndex.Find(SlotNames[G]);
				GroupSlot[G.GetValue()] = Si ? *Si : FMath::Clamp(G.GetValue(), 0, FMath::Max(0, CardMat.Num() - 1));
			}
			// leaf elements (cards): connected through shared vertices; a deterministic share of them is kept and each kept
			// leaf grows about its centre so the canopy keeps (most of) its cover
			const int32 NV = Md.Vertices().GetArraySize();
			TArray<int32> Par;
			Par.SetNumUninitialized(NV);
			for (int32 V = 0; V < NV; ++V)
			{
				Par[V] = V;
			}
			auto Find = [&Par](int32 X)
			{
				while (Par[X] != X)
				{
					Par[X] = Par[Par[X]];
					X = Par[X];
				}
				return X;
			};
			// elements of every slot (connected through shared vertices); a slot of many tiny elements is foliage whatever
			// its material says (opaque leaves of a Nanite broadleaf): bullets pass, it is subsampled like the cards
			for (const FTriangleID T : Md.Triangles().GetElementIDs())
			{
				const TArrayView<const FVertexID> Tv = Md.GetTriangleVertices(T);
				const int32 A = Find(Tv[0].GetValue());
				Par[Find(Tv[1].GetValue())] = A;
				Par[Find(Tv[2].GetValue())] = A;
			}
			{
				// a slot is foliage when it has many triangles, all in small elements (leaves); a bark slot holds the trunk /
				// limbs (elements of thousands of triangles) even when most of its elements are small twigs
				TArray<int32> ElemTris;
				ElemTris.Init(0, NV);
				for (const FTriangleID T : Md.Triangles().GetElementIDs())
				{
					++ElemTris[Find(Md.GetTriangleVertices(T)[0].GetValue())];
				}
				TArray<int64> SlotTris, SlotElems, SlotMaxElem;
				SlotTris.Init(0, CardMat.Num());
				SlotElems.Init(0, CardMat.Num());
				SlotMaxElem.Init(0, CardMat.Num());
				TSet<int32> Seen;
				for (const FTriangleID T : Md.Triangles().GetElementIDs())
				{
					const int32 Slot = GroupSlot[Md.GetTrianglePolygonGroup(T).GetValue()];
					if (!SlotTris.IsValidIndex(Slot))
					{
						continue;
					}
					++SlotTris[Slot];
					const int32 Root = Find(Md.GetTriangleVertices(T)[0].GetValue());
					bool bNew = false;
					Seen.Add(Root, &bNew);
					SlotElems[Slot] += bNew ? 1 : 0;
					SlotMaxElem[Slot] = FMath::Max<int64>(SlotMaxElem[Slot], ElemTris[Root]);
				}
				for (int32 Sl = 0; Sl < CardMat.Num(); ++Sl)
				{
					if (!CardMat[Sl] && SlotTris[Sl] > 50000 && SlotElems[Sl] > 0 && SlotTris[Sl] / SlotElems[Sl] < 40 && SlotMaxElem[Sl] < 2000)
					{
						CardMat[Sl] = 1;
						M->CardMat[Sl] = 1;
					}
				}
			}
			int64 CardTris = 0, BarkTris = 0;
			for (const FTriangleID T : Md.Triangles().GetElementIDs())
			{
				const int32 Slot = GroupSlot[Md.GetTrianglePolygonGroup(T).GetValue()];
				(CardMat.IsValidIndex(Slot) && CardMat[Slot] != 0 ? CardTris : BarkTris) += 1;
			}
			const double Keep01 = CardTris > 0 ? FMath::Clamp(static_cast<double>(CardBudget) / CardTris, 0.0, 1.0) : 1.0;
			const double LeafScale = FMath::Min(MaxLeafScale, 1.0 / FMath::Sqrt(FMath::Max(Keep01, 1e-4)));
			TArray<FVector3f> RootSum;
			TArray<int32> RootN;
			RootSum.Init(FVector3f::ZeroVector, NV);
			RootN.Init(0, NV);
			for (const FVertexID V : Md.Vertices().GetElementIDs())
			{
				const int32 R = Find(V.GetValue());
				RootSum[R] += Pos[V];
				++RootN[R];
			}
			FDynamicMesh3& Out = M->Mesh;
			Out.Clear();
			Out.EnableAttributes();
			FDynamicMeshAttributeSet* At = Out.Attributes();
			At->SetNumUVLayers(1);
			At->EnableMaterialID();
			FDynamicMeshNormalOverlay* No = At->PrimaryNormals();
			FDynamicMeshUVOverlay* Uv = At->GetUVLayer(0);
			FDynamicMeshMaterialAttribute* Mid = At->GetMaterialID();
			TArray<int32> VMap, IMapN, IMapU;
			VMap.Init(INDEX_NONE, NV);
			IMapN.Init(INDEX_NONE, Md.VertexInstances().GetArraySize());
			IMapU.Init(INDEX_NONE, Md.VertexInstances().GetArraySize());
			int64 KeptCards = 0;
			for (const FTriangleID T : Md.Triangles().GetElementIDs())
			{
				const int32 Slot = GroupSlot[Md.GetTrianglePolygonGroup(T).GetValue()];
				const bool bCard = CardMat.IsValidIndex(Slot) && CardMat[Slot] != 0;
				const TArrayView<const FVertexInstanceID> Ti = Md.GetTriangleVertexInstances(T);
				int32 Root = INDEX_NONE;
				if (bCard)
				{
					Root = Find(Md.GetVertexInstanceVertex(Ti[0]).GetValue());
					if (BRCoverage::Hash01(static_cast<uint64>(Root), 977) >= Keep01)
					{
						continue;
					}
					++KeptCards;
				}
				FIndex3i Tv, En, Eu;
				for (int32 C = 0; C < 3; ++C)
				{
					const FVertexID V = Md.GetVertexInstanceVertex(Ti[C]);
					int32& Dv = VMap[V.GetValue()];
					if (Dv == INDEX_NONE)
					{
						FVector3f P = Pos[V];
						if (bCard && LeafScale > 1.0 && RootN[Root] > 0)
						{
							const FVector3f Cn = RootSum[Root] / static_cast<float>(RootN[Root]);
							P = Cn + (P - Cn) * static_cast<float>(LeafScale);
						}
						Dv = Out.AppendVertex(FVector3d(P));
					}
					Tv[C] = Dv;
					const int32 Ii = Ti[C].GetValue();
					if (IMapN[Ii] == INDEX_NONE)
					{
						IMapN[Ii] = No->AppendElement(Nrm[Ti[C]]);
						IMapU[Ii] = Uv->AppendElement(Uvs.Get(Ti[C], 0));
					}
					En[C] = IMapN[Ii];
					Eu[C] = IMapU[Ii];
				}
				if (Tv.A == Tv.B || Tv.B == Tv.C || Tv.A == Tv.C)
				{
					continue;
				}
				int32 Tid = Out.AppendTriangle(Tv);
				if (Tid < 0)
				{
					// non-manifold (two-sided cards, shared edges): this triangle gets its own vertices
					Tv = FIndex3i(Out.AppendVertex(Out.GetVertex(Tv.A)), Out.AppendVertex(Out.GetVertex(Tv.B)), Out.AppendVertex(Out.GetVertex(Tv.C)));
					Tid = Out.AppendTriangle(Tv);
				}
				if (Tid < 0)
				{
					continue;
				}
				No->SetTriangle(Tid, En, false);
				Uv->SetTriangle(Tid, Eu, false);
				Mid->SetValue(Tid, Slot);
			}
			if (bRecomputeN)
			{
				UE::Geometry::FMeshNormals::InitializeOverlayToPerVertexNormals(No, false);
			}
			const double ConvMs = (FPlatformTime::Seconds() - T0) * 1000.0 - LoadMs;
			const int32 Before = Out.TriangleCount();
			if (BarkTris > BarkTarget)
			{
				// bark is reduced (cards keep their open boundaries: the decimator leaves them alone); hard-edged source
				// normals would make every edge a seam the decimator may not cross: smooth vertex normals first
				UE::Geometry::FMeshNormals::InitializeOverlayToPerVertexNormals(No, false);
				BRMeshOps::FDecimateParams Dp;
				Dp.TargetTris = static_cast<int32>(BarkTarget + KeptCards);
				BRMeshOps::Decimate(Out, Dp);
			}
			const double DecMs = (FPlatformTime::Seconds() - T0) * 1000.0 - LoadMs - ConvMs;
			M->SourceNote = FString::Printf(TEXT("meshdesc %d tris (%lld bark / %lld card): load %.0f ms, convert %.0f ms (cards kept %.1f %%, leaves x%.2f), decimate %d -> %d tris %.0f ms -- all on a worker"),
			                                Md.Triangles().Num(), BarkTris, CardTris, LoadMs, ConvMs, 100.0 * Keep01, LeafScale, Before, Out.TriangleCount(), DecMs);
			Md = FMeshDescription();   // free the source description before the model build
			if (Out.TriangleCount() > 0)
			{
				BRCoverage::BuildTreeModel(*M, TrunkMat);
				BRCoverage::BuildStemTable(*M);
				BuildConv(*M);
			}
			else
			{
				M->Error = TEXT("empty conversion");
			}
			M->BuildMs = (FPlatformTime::Seconds() - T0) * 1000.0;
			M->bDone = true;
		});
		return nullptr;
	}
#endif
	Async(EAsyncExecution::ThreadPool, [M, Raw, TrunkMat, MaxTris, BuildConv]()
	{
		LLM_SCOPE_BYNAME(TEXT("BR/CoverageModels"));
		const double T0 = FPlatformTime::Seconds();
		if (M->bAbort)
		{
			M->Error = TEXT("aborted (shutdown)");
		}
		else if (BRCoverage::MeshFromStaticMesh(Raw, MaxTris, M->Mesh))
		{
			BRCoverage::BuildTreeModel(*M, TrunkMat);
			BRCoverage::BuildStemTable(*M);
			BuildConv(*M);
		}
		else
		{
			M->Error = TEXT("no CPU render data under modelMaxTris");
		}
		M->BuildMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		M->bDone = true;
	});
	return nullptr;
}

void UBRCoverageSubsystem::PrebuildTreeModels()
{
	UWorld* W = GetWorld();
	if (!W || bModelsPrebuilt)
	{
		return;
	}
	bModelsPrebuilt = true;
	int32 N = 0;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
		for (UInstancedStaticMeshComponent* I : Isms)
		{
			if (I && IsTreeBand0(I) &&
			    !Models.Contains(I->GetStaticMesh()))
			{
				TreeModel(I->GetStaticMesh(), I, true);
				++N;
			}
		}
	}
	UE_LOG(LogBRCovTree, Log, TEXT("BRCOV trees: %d tree meshes queued for model builds"), N);
}

// ─── records ───────────────────────────────────────────────────────────────────────────────────────────────────────────
FCovTree* UBRCoverageSubsystem::FindTree(const UPrimitiveComponent* C, int32 Item)
{
	if (!C)
	{
		return nullptr;
	}
	if (const int32* I = TreeCompIndex.Find(FObjectKey(C)))
	{
		return Trees.IsValidIndex(*I) && Trees[*I].IsValid() && !Trees[*I]->bDead ? Trees[*I].Get() : nullptr;
	}
	if (const int32* I = TreeIndex.Find(TPair<FObjectKey, int32>(FObjectKey(C), Item)))
	{
		return Trees.IsValidIndex(*I) && Trees[*I].IsValid() && !Trees[*I]->bDead ? Trees[*I].Get() : nullptr;
	}
	return nullptr;
}

FCovTree* UBRCoverageSubsystem::TreeFor(UPrimitiveComponent* C, int32 Item, bool bCreate)
{
	if (FCovTree* T = FindTree(C, Item))
	{
		return T;
	}
	UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(C);
	if (!bCreate || !I || !I->IsValidInstance(Item) || !IsTreeComponent(I))
	{
		return nullptr;
	}
	TSharedPtr<const FCovModel, ESPMode::ThreadSafe> M = TreeModel(I->GetStaticMesh(), I, true);
	if (!M.IsValid())
	{
		return nullptr;
	}
	TSharedPtr<FCovTree> T = MakeShared<FCovTree>();
	T->Ism = I;
	T->Instance = Item;
	I->GetInstanceTransform(Item, T->InstanceWorld, true);
	T->Scale = T->InstanceWorld.GetScale3D().GetAbs();
	T->Model = M;
	T->MatId = FName(*BRCoverage::Str(TEXT("trees.material"), TEXT("tree_wood")));
	T->Born = Now;
	T->Alive.Init(1, M->Parts.Num());
	T->Name = FString::Printf(TEXT("%s#%d"), *I->GetStaticMesh()->GetName(), Item);
	{
		// allometric sanity check: the model's above-ground wood (trunk profile + branch parts, green) against the published
		// biomass of a tree of its DBH -- Jenkins et al. 2003 (Forest Science 49(1):12-35, table 4) bm = exp(b0 + b1 ln dbh),
		// dry kg, dbh cm, x the green / dry ratio (green density / basic SG). Open / merged bark surfaces over-report the
		// wood volume of big crowns (a Nanite broadleaf by 2-5 x): all wood masses of this tree are scaled to the equation.
		const FCovSpecies Sp = CovSpeciesFor(M->Name);
		const double SAvg = 0.5 * (T->Scale.X + T->Scale.Y);
		const double Vs = FMath::Abs(T->Scale.X * T->Scale.Y * T->Scale.Z);
		const double Dbh = 2.0 * M->TrunkRadiusAt(137.0 / FMath::Max(0.1, T->Scale.Z)) * SAvg;
		double WoodCm3 = 0.0;
		for (int32 B = 0; B < M->BinRadius.Num(); ++B)
		{
			WoodCm3 += PI * M->BinRadius[B] * M->BinRadius[B] * M->BinCm * Vs;
		}
		for (int32 P = 1; P < M->Parts.Num(); ++P)
		{
			WoodCm3 += M->Parts[P].Kind == ECovPart::Branch ? M->Parts[P].WoodCm3 * Vs : 0.0;
		}
		const double ModelKg = WoodCm3 * 1e-6 * Sp.Density;
		// stems at breast height (1.37 m): the bark loops of the model cut there; a multi-stemmed tree is the sum of its stems
		// (Chojnacky et al. 2014: apply the equation per stem)
		TArray<double> Stems;
		const int32 Hi = M->StemD.Num() > 0 ? FMath::Clamp(FMath::RoundToInt32(137.0 / FMath::Max(0.1, T->Scale.Z) / M->StemStepCm), 1, M->StemD.Num() - 1) : INDEX_NONE;
		if (Hi != INDEX_NONE)
		{
			for (const double D : M->StemD[Hi])
			{
				Stems.Add(D * SAvg);
			}
		}
		if (Stems.Num() == 0)
		{
			Stems.Add(Dbh);
		}
		double DryKg = 0.0, Qmd = 0.0;
		bool bBeyond = false;
		FString StemList;
		for (const double D : Stems)
		{
			if (D >= 2.5)
			{
				bBeyond |= D > Sp.JenkinsMaxDbh;
				DryKg += FMath::Exp(Sp.JenkinsB0 + Sp.JenkinsB1 * FMath::Loge(D));
				Qmd += D * D;
				StemList += FString::Printf(TEXT("%s%.0f"), StemList.IsEmpty() ? TEXT("") : TEXT(" + "), D);
			}
		}
		if (FMath::Sqrt(Qmd) >= CovTNum(TEXT("allometry.minDbhCm"), 10.0) && ModelKg > 0.0 && DryKg > 0.0 && BRCoverage::Bool(TEXT("trees.allometry.enabled"), true))
		{
			const double GreenKg = DryKg * Sp.Density / FMath::Max(100.0, Sp.BasicSG * 1000.0);
			// beyond the equation's data (a stem thicker than its largest sampled tree) it is an extrapolation: it may only
			// cap the model, never inflate it
			T->WoodScale = bBeyond ? FMath::Clamp(GreenKg / ModelKg, 0.05, 1.0) : FMath::Clamp(GreenKg / ModelKg, 0.05, 3.0);
			UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree %s (scale %.2f): stems at 1.37 m %s cm, model wood %.0f kg green vs Jenkins et al. 2003 %.0f kg dry / %.0f kg green%s -> wood masses x%.2f (%.0f kg)"),
			       *T->Name, SAvg, *StemList, ModelKg, DryKg, GreenKg, bBeyond ? TEXT(" (extrapolated beyond its data: caps only)") : TEXT(""), T->WoodScale,
			       ModelKg * T->WoodScale);
		}
	}
	for (int32 K = 0; K < FMath::Max(1, I->GetNumMaterials()); ++K)
	{
		T->Materials.Add(I->GetMaterial(K));
	}
	T->InteriorId = T->Materials.Num();
	T->Materials.Add(nullptr);   // interior made with the replacement (SURFACE: per component)
	// the same tree in the other LOD-band HISMs of this actor (same instance transform)
	FTransform Rel;
	I->GetInstanceTransform(Item, Rel, false);
	if (AActor* A = I->GetOwner())
	{
		TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(A);
		for (UInstancedStaticMeshComponent* S : Isms)
		{
			if (!S || IsTreeProxy(S) || !S->IsValidInstance(Item))
			{
				continue;
			}
			FTransform R2;
			S->GetInstanceTransform(Item, R2, false);
			if (S == I || R2.GetLocation().Equals(Rel.GetLocation(), 1.0))
			{
				T->Siblings.Add(TPair<TWeakObjectPtr<UInstancedStaticMeshComponent>, int32>(S, Item));
				T->SiblingRel.Add(R2);
			}
		}
	}
	const int32 Idx = Trees.Add(T);
	TreeIndex.Add(TPair<FObjectKey, int32>(FObjectKey(I), Item), Idx);
	return T.Get();
}

// ─── bullet hit ────────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRCoverageSubsystem::HandleTreeHit(const FHitResult& Hit, const FBRDestHit& BIn, float DistM, bool bReplay, FBRHitResponse& Out)
{
	UPrimitiveComponent* C = Hit.GetComponent();
	FCovTree* T = TreeFor(C, Hit.Item, true);
	if (!T || !T->Model.IsValid())
	{
		return false;   // model still building: CORE's local tree FX for this hit
	}
	NoteTreeImpact(FVector(Hit.ImpactPoint));   // near-tree collision proxies around fresh hits (falling pieces)
	const double H0 = FPlatformTime::Seconds();
	UWorld* World = GetWorld();
	const FCovModel& M = *T->Model;
	const FVector Dir = BIn.Dir.GetSafeNormal();
	const FVector P = FVector(Hit.ImpactPoint);
	const FTransform Xf = T->Frame();
	const double Back = 30.0;
	const FVector3d Ol = FVector3d(Xf.InverseTransformPosition(P - Dir * Back));
	const FVector3d Dl = FVector3d(Xf.InverseTransformVectorNoScale(Dir)).GetSafeNormal();
	const double MaxD = Back + (T->Snap.IsValid() ? 6.0 : CovTNum(TEXT("hullSearchCm"), 120.0)) + FMath::Max(50.0, 2.5 * T->Model->Parts[0].RadiusBase * T->Scale.GetMax() + 60.0);
	// bark hits along the ray (cards never stop a bullet)
	struct FRh
	{
		double D;
		int32 Part;
		FVector3d N;
	};
	TArray<FRh> Rh;
	{
		TArray<MeshIntersection::FHitIntersectionResult> Hs;
		if (T->Snap.IsValid())
		{
			const FCovSnap& S = *T->Snap;
			IMeshSpatial::FQueryOptions Q(MaxD, [&S, &M](int Tid) { const int32 Pp = S.PartOfTri.IsValidIndex(Tid) ? S.PartOfTri[Tid] : 0; return !M.Parts.IsValidIndex(Pp) || M.Parts[Pp].Kind != ECovPart::Cards; });
			S.Tree->FindAllHitTriangles(FRay3d(Ol, Dl), Hs, Q);
			for (const MeshIntersection::FHitIntersectionResult& H : Hs)
			{
				Rh.Add({H.Distance, S.PartOfTri.IsValidIndex(H.TriangleId) ? S.PartOfTri[H.TriangleId] : 0, BRCoverage::TriNormalOut(S.Mesh, H.TriangleId)});
			}
		}
		else
		{
			// unconverted instance: the model (unscaled) with the ray scaled into it
			const FVector Sc = T->Scale;
			const FVector3d Om(Ol.X / Sc.X, Ol.Y / Sc.Y, Ol.Z / Sc.Z);
			const FVector3d Dm0(Dl.X / Sc.X, Dl.Y / Sc.Y, Dl.Z / Sc.Z);
			const double K = Dm0.Length();
			IMeshSpatial::FQueryOptions Q(MaxD * K, [&M](int Tid) { return !M.IsCardTri(Tid); });
			M.Tree->FindAllHitTriangles(FRay3d(Om, Dm0 / K), Hs, Q);
			for (const MeshIntersection::FHitIntersectionResult& H : Hs)
			{
				FVector3d N = BRCoverage::TriNormalOut(M.Mesh, H.TriangleId);
				N = FVector3d(N.X / Sc.X, N.Y / Sc.Y, N.Z / Sc.Z).GetSafeNormal();
				Rh.Add({H.Distance / K, M.PartOfTri.IsValidIndex(H.TriangleId) ? M.PartOfTri[H.TriangleId] : 0, N});
			}
		}
	}
	Rh.Sort([](const FRh& A, const FRh& B) { return A.D < B.D; });
	int32 Ei = INDEX_NONE;
	// the bark entry behind this physics hit: at it (per-triangle collision / our own trace) or further on when the
	// tree collides through simplified hulls (then the bark inside the hull is what the bullet meets)
	const double Ahead = T->Snap.IsValid() ? 6.0 : CovTNum(TEXT("hullSearchCm"), 120.0);
	for (int32 K = 0; K < Rh.Num(); ++K)
	{
		if (Rh[K].D > Back + Ahead)
		{
			break;
		}
		if (Rh[K].D >= Back - 8.0 && Rh[K].N.Dot(Dl) < 0.0)
		{
			Ei = K;
			break;
		}
	}
	if (Ei == INDEX_NONE)
	{
		// no entry-facing bark in the window (a mesh wound inside-out, a crater's rim): the first bark there is the entry
		for (int32 K = 0; K < Rh.Num() && Rh[K].D <= Back + Ahead; ++K)
		{
			if (Rh[K].D >= Back - 8.0)
			{
				Ei = K;
				break;
			}
		}
	}
	if (Ei == INDEX_NONE)
	{
		UE_LOG(LogBRCovTree, Verbose, TEXT("BRCOV tree %s: no bark at the hit (%d bark crossings on the ray, first at %.1f cm of %.0f): flies on"), *T->Name, Rh.Num(),
		       Rh.Num() > 0 ? Rh[0].D - Back : -1.0, Back);
		// the physics shape here is not bark (card / simplified collision): the bullet flies on untouched
		Out.bHandled = true;
		Out.bPerforated = true;
		Out.ExitPointCm = P + Dir * 1.0;
		Out.ExitDir = Dir;
		Out.ExitSpeedMs = BIn.SpeedMs;
		return true;
	}
	const int32 Part = Rh[Ei].Part;
	const FCovPart& Pt = M.Parts[Part];
	double ExitD = -1.0;
	FVector3d ExitN = Dl;
	for (int32 K = Ei + 1; K < Rh.Num(); ++K)
	{
		if (Rh[K].N.Dot(Dl) > 0.0 || Rh[Ei].N.Dot(Dl) >= 0.0)
		{
			ExitD = Rh[K].D;
			ExitN = Rh[K].N;
			break;
		}
	}
	const double SAvg = 0.5 * (T->Scale.X + T->Scale.Y);
	const FVector3d EntryL = Ol + Dl * Rh[Ei].D;
	// the member around the hit (branches: principal axis / centre / radius of the part's vertices nearby; a branch
	// component also carries its side shoots, so its overall PCA says nothing about the section here)
	FVector3d LocC = FVector3d::Zero(), LocAx = FVector3d::UnitZ(), CenBeyond = FVector3d::Zero();
	double LocR = 0.0, FracBeyond = 0.0;
	bool bLoc = false;
	if (Part != 0)
	{
		const FVector Sc = T->Scale;
		const FVector3d Pm(EntryL.X / Sc.X, EntryL.Y / Sc.Y, EntryL.Z / Sc.Z);
		const double Chord = ExitD > 0 ? (ExitD - Rh[Ei].D) / FMath::Max(0.1, SAvg) : 10.0;
		bLoc = BRCoverage::LocalMemberAt(M, Part, Pm, FMath::Clamp(1.5 * Chord, 6.0, 40.0), LocC, LocAx, LocR, &FracBeyond, &CenBeyond);
		if (!bLoc)
		{
			// too few part vertices nearby for a local frame: the member's stations run along its base -> tip direction
			// THROUGH the wood the bullet crossed (the chord's middle), never along a line through the air
			const FVector3d MidL = ExitD > 0 ? Ol + Dl * (0.5 * (Rh[Ei].D + ExitD)) : EntryL + Dl;
			LocC = FVector3d(MidL.X / Sc.X, MidL.Y / Sc.Y, MidL.Z / Sc.Z);
			LocAx = (Pt.Tip - Pt.Base).GetSafeNormal();
		}
	}
	// (a branch is never thicker than the trunk it grows from)
	const double RLocal = Part == 0 ? M.TrunkRadiusAt(EntryL.Z / T->Scale.Z) * SAvg
	                                : FMath::Min(bLoc ? LocR * SAvg : FMath::Max(1.0, 0.5 * (ExitD > 0 ? ExitD - Rh[Ei].D : 2.0)),
	                                             FMath::Max(1.0, M.Parts[0].RadiusBase * SAvg));
	// wood actually crossed within the member's chord (parity over every bark crossing: an earlier bullet's tunnel or a
	// crater on the path is air), and the last exit: the bullet leaves the member there, never inside its own tunnel
	double Thick = ExitD > 0 ? FMath::Max(0.5, ExitD - Rh[Ei].D) : 2.0 * RLocal;
	double SpanL = Thick;
	if (ExitD > 0)
	{
		const double Win = Rh[Ei].D + 2.3 * RLocal + 3.0;
		double Wood = 0.0, In0 = Rh[Ei].D, LastExit = -1.0;
		bool bIn = true;
		for (int32 K = Ei + 1; K < Rh.Num() && Rh[K].D <= Win; ++K)
		{
			const bool bExitFace = Rh[K].N.Dot(Dl) > 0.0;
			if (bIn && bExitFace)
			{
				Wood += Rh[K].D - In0;
				LastExit = Rh[K].D;
				ExitN = Rh[K].N;
				bIn = false;
			}
			else if (!bIn && !bExitFace)
			{
				In0 = Rh[K].D;
				bIn = true;
			}
		}
		if (LastExit > 0.0)
		{
			Thick = FMath::Max(0.5, Wood);
			SpanL = LastExit - Rh[Ei].D;
		}
	}
	const FVector EntryW = Xf.TransformPosition(FVector(EntryL));
	const FVector EntryNW = Xf.TransformVectorNoScale(FVector(Rh[Ei].N));
	// terminal ballistics on green wood
	const FBRMaterialDef& Def = BRData::ResolveMaterial(T->MatId, EBRDestMat::Foliage);
	FBRDestHit B = BIn;
	B.MaterialId = Def.Id;
	B.PointCm = EntryW;
	B.Normal = EntryNW;
	const FBRPenetration Pen = BRMeshOps::Penetrate(Def.Archetype, B, static_cast<float>(Thick));
	Out.bHandled = true;
	Out.bPerforated = Pen.bPerforates && Pen.ExitSpeedMs > 25.f;
	if (Out.bPerforated)
	{
		Out.ExitPointCm = EntryW + Dir * (SpanL + 0.2);
		Out.ExitDir = CovDeflected(Dir, B.SpeedMs, Pen.ExitSpeedMs, ++HitCount);
		Out.ExitSpeedMs = Pen.ExitSpeedMs;
	}
	if (!bReplay)
	{
		BRDestFx::Impact(World, Def.Archetype, B, Pen, false, DistM);
		if (Out.bPerforated)
		{
			FBRDestHit Bx = B;
			Bx.PointCm = EntryW + Dir * SpanL;
			Bx.Normal = Xf.TransformVectorNoScale(FVector(ExitN));
			Bx.Dir = Out.ExitDir;
			Bx.SpeedMs = Out.ExitSpeedMs;
			Bx.EnergyJ = 0.5f * B.MassKg * Bx.SpeedMs * Bx.SpeedMs;
			BRDestFx::Impact(World, Def.Archetype, Bx, Pen, true, DistM);
		}
	}
	++TreeHits;
	++T->Hits;
	const double DepositedJ = Pen.DepositedJ;
	// wood removed from the member's cross-sections along the path (cone: entry radius -> exit radius)
	const double HoleK = CovTNum(TEXT("holeScale"), 0.9);
	const double Ra = HoleK * FMath::Max(0.3f, Pen.EntryRadiusCm), Rb = HoleK * FMath::Max(Pen.EntryRadiusCm, Out.bPerforated ? Pen.ExitRadiusCm : Pen.EntryRadiusCm);
	const double PathL = Out.bPerforated ? SpanL : FMath::Min(SpanL, static_cast<double>(FMath::Max(0.3f, Pen.DepthCm)));
	const FVector3d A = EntryL, Bp = EntryL + Dl * PathL;
	const double StationCm = FMath::Max(1.0, CovTNum(TEXT("stationCm"), 5.0));
	FVector3d MAx, MBase;
	if (Part == 0)
	{
		MAx = CovSP(M.Parts[0].Axis, T->Scale).GetSafeNormal();
		MBase = CovSP(M.Parts[0].Base, T->Scale);
	}
	else
	{
		MBase = CovSP(Pt.Base, T->Scale);
		MAx = bLoc ? CovSP(LocAx, T->Scale).GetSafeNormal() : (CovSP(Pt.Tip, T->Scale) - MBase).GetSafeNormal();
	}
	const FVector3d LocCs = CovSP(LocC, T->Scale);
	const double S0 = FMath::Min((A - MBase).Dot(MAx), (Bp - MBase).Dot(MAx)) - Rb, S1 = FMath::Max((A - MBase).Dot(MAx), (Bp - MBase).Dot(MAx)) + Rb;
	const int32 K0 = FMath::FloorToInt32(S0 / StationCm), K1 = FMath::CeilToInt32(S1 / StationCm);
	const bool bMember = Pt.Kind == ECovPart::Trunk || Pt.Kind == ECovPart::Branch;
	// demand: what the member carries beyond the station (standing tree: gravity), for the worst station
	const double Sev = CovTNum(TEXT("severFrac"), 0.12);
	FCovSpecies Sp = CovSpeciesFor(M.Name);
	Sp.Density *= T->WoodScale;   // allometric calibration (mass only; strengths stay)
	const FVector3d GDir = FVector3d(Xf.InverseTransformVectorNoScale(-FVector::UpVector)).GetSafeNormal();
	const double Vs = FMath::Abs(T->Scale.X * T->Scale.Y * T->Scale.Z);
	const double Dbh = 2.0 * M.TrunkRadiusAt(137.0 / FMath::Max(0.1, T->Scale.Z)) * SAvg;
	const double FolPerWood = CovFoliageRatio(Dbh, Sp.bHardwood);
	double WorstU = 0.0, MinAfHit = 1.0;
	int32 WorstK = INDEX_NONE;
	FVector3d WorstEdge = FVector3d::Zero(), WorstMAxis = FVector3d::UnitY(), WorstCenter = FVector3d::Zero();
	for (int32 K = K0; K <= K1 && bMember; ++K)
	{
		const double Sk = (K + 0.5) * StationCm;
		if (Sk < 0.0 && Part == 0)
		{
			continue;
		}
		FVector3d Ctr;
		double R;
		if (Part == 0)
		{
			const double Zm = Sk / FMath::Max(0.1, T->Scale.Z);
			if (Zm > M.TopZ)
			{
				continue;
			}
			const FVector2d C2 = M.TrunkCenterAt(Zm);
			Ctr = FVector3d(C2.X * T->Scale.X, C2.Y * T->Scale.Y, Sk);
			R = M.TrunkRadiusAt(Zm) * SAvg;
		}
		else
		{
			Ctr = LocCs + MAx * (Sk - (LocCs - MBase).Dot(MAx));
			R = RLocal;
		}
		FCovSection& Sec = T->Sections.FindOrAdd(CovSecKey(Part, K));
		if (Sec.Cells0 == 0)
		{
			Sec.Init(Part, K, Ctr, MAx, R);
		}
		if (Sec.Carve(A, Bp, Ra, Rb, 0.5 * StationCm) == 0)
		{
			continue;
		}
		const double Af = Sec.AreaFrac();
		MinAfHit = FMath::Min(MinAfHit, Af);
		double U = Af < Sev ? 2.0 : 0.0;
		FVector3d Edge = Sec.Centroid(), MAxis = FVector3d::UnitY();
		if (U < 1.0 && !T->bFree)
		{
			// mass + moment of what the station carries: parts attached beyond it + the member beyond it
			double Mass = 0;
			FVector3d Mom = FVector3d::Zero();
			auto AddMass = [&](double Kg, const FVector3d& Ct) { Mass += Kg; Mom += Ct * Kg; };
			if (Part == 0)
			{
				for (int32 B2 = FMath::Max(0, FMath::FloorToInt32(Sk / FMath::Max(0.1, T->Scale.Z) / M.BinCm)); B2 < M.BinRadius.Num(); ++B2)
				{
					const double Rr = M.BinRadius[B2] * SAvg;
					AddMass(PI * Rr * Rr * M.BinCm * T->Scale.Z * 1e-6 * Sp.Density,
					        FVector3d(M.BinCenter[B2].X * T->Scale.X, M.BinCenter[B2].Y * T->Scale.Y, (B2 + 0.5) * M.BinCm * T->Scale.Z));
				}
				for (int32 Q = 1; Q < M.Parts.Num(); ++Q)
				{
					const FCovPart& Pq = M.Parts[Q];
					if (!T->Alive[Q] || Pq.Kind == ECovPart::Root || Pq.Kind == ECovPart::Cards || Pq.AttachZ * T->Scale.Z <= Sk)
					{
						continue;
					}
					AddMass(Pq.WoodCm3 * Vs * 1e-6 * Sp.Density * (1.0 + FolPerWood), CovSP(Pq.Centroid, T->Scale));
				}
			}
			else
			{
				AddMass(Pt.WoodCm3 * Vs * 1e-6 * Sp.Density * (bLoc ? FracBeyond : 0.5) * (1.0 + FolPerWood), bLoc ? CovSP(CenBeyond, T->Scale) : CovSP(Pt.Centroid, T->Scale));
				TArray<int32> Sub;
				for (const int32 Ch : Pt.Children)
				{
					if (T->Alive[Ch] && M.Parts[Ch].Kind == ECovPart::Branch && (CovSP(M.Parts[Ch].Base, T->Scale) - MBase).Dot(MAx) > Sk)
					{
						Sub.Add(Ch);
					}
				}
				for (int32 Q = 0; Q < Sub.Num(); ++Q)
				{
					for (const int32 Ch : M.Parts[Sub[Q]].Children)
					{
						if (T->Alive[Ch] && M.Parts[Ch].Kind == ECovPart::Branch)
						{
							Sub.AddUnique(Ch);
						}
					}
				}
				for (const int32 Q : Sub)
				{
					AddMass(M.Parts[Q].WoodCm3 * Vs * 1e-6 * Sp.Density * (1.0 + FolPerWood), CovSP(M.Parts[Q].Centroid, T->Scale));
				}
			}
			if (Mass > 0.0)
			{
				const FVector3d CoM = Mom / Mass;
				const FVector3d Fg = GDir * (Mass * 9.81);   // N
				FVector3d Mv = (CoM - Sec.Centroid()).Cross(Fg) * 0.01;   // N m about the remaining wood's centroid
				Mv -= MAx * Mv.Dot(MAx);
				double Mb = Mv.Length();
				if (Part == 0)
				{
					Mb += Mass * 9.81 * CovTNum(TEXT("leanCm"), 15.0) * 0.01;   // natural lean (a tree is never perfectly plumb)
					// sway: crown drag in a light breeze, 0.5 rho v^2 Cd A ~ a few % of the crown's weight at its centre of mass
					// (mechanistic wind-firmness models: Peltola et al. 1999 HWIND, Gardiner et al. 2000 GALES; trees.swayG)
					Mb += Mass * 9.81 * CovTNum(TEXT("swayG"), 0.06) * FMath::Max(0.0, (CoM - Ctr).Dot(MAx)) * 0.01;
				}
				MAxis = Mb > 1e-6 && Mv.Length() > 1e-9 ? Mv.GetSafeNormal() : (Sec.Centroid() - Ctr).Cross(MAx).GetSafeNormal();
				if (MAxis.IsNearlyZero())
				{
					MAxis = (Part == 0 ? FVector3d(Dl.X, Dl.Y, 0).GetSafeNormal() : FVector3d::UnitZ()).Cross(MAx).GetSafeNormal();
				}
				const FVector3d Tension = MAx.Cross(MAxis).GetSafeNormal();
				const double Smod = Sec.Modulus(Tension) * 1e-6;   // m3
				Sec.Modulus(-Tension, &Edge);                     // compression edge = the hinge
				const double SigB = Smod > 1e-12 ? Mb / Smod / 1e6 : 1e9;   // MPa
				const double Axial = FMath::Max(0.0, Fg.Dot(-MAx));        // compression along the member (N)
				const double SigA = Axial / FMath::Max(1e-6, Sec.AreaCm2() * 1e-4) / 1e6;
				U = SigB / FMath::Max(1.0, Sp.MorMPa) + SigA / FMath::Max(1.0, Sp.CompMPa);
			}
		}
		if (U > WorstU)
		{
			WorstU = U;
			WorstK = K;
			WorstEdge = Edge;
			WorstMAxis = MAxis;
			WorstCenter = Ctr;
		}
	}
	// geometry: craters on members thick enough to show them (converted trees always, else from geometryMinJ)
	// Nanite trees: their CPU fallback is a coarse proxy of millions of triangles -> no replacement geometry (FX, marks and
	// the section bookkeeping only); classic-mesh trees break for real
	// impact fracture: the bullet's radial stress wave splits green wood along the grain (tension perpendicular to the grain
	// ~2 MPa green, ~1/20 of its MOR: Wood Handbook FPL-GTR-190 table 5-3a) and the momentum it leaves whips the member
	// beyond; a member whose bending work to failure (work to maximum load, green: pines 35-55 kJ/m3, oaks 70-90 kJ/m3,
	// table 5-3a) over a fracture volume of its section x one diameter is small next to the energy the bullet deposits
	// breaks at the hit. trees.impactCoupling = the share of the deposited energy that loads the section (the rest crushes
	// the channel, heats the wood, throws the splinters). 5.56 / .308 snap 3-6 cm branches; a 17 cm trunk takes several .50.
	FString ImpNote;
	if (bMember && !T->bFree && DepositedJ > 0.0 && RLocal > 0.0)
	{
		const FVector3d MidS = (A + Bp) * 0.5;
		const int32 Kh = FMath::FloorToInt32((MidS - MBase).Dot(MAx) / StationCm);
		const FCovSection* Sh = T->Sections.Find(CovSecKey(Part, Kh));
		const double Left = Sh && Sh->Cells0 > 0 ? Sh->AreaFrac() : 1.0;
		const double Wf = Sp.WmlKJm3 * 1e3 * PI * RLocal * RLocal * (2.0 * RLocal) * 1e-6 * FMath::Max(0.05, Left);   // J
		const double Uimp = CovTNum(TEXT("impactCoupling"), 0.012) * DepositedJ / FMath::Max(1e-3, Wf);
		ImpNote = FString::Printf(TEXT("impact %.2f "), Uimp);
		if (Uimp >= 1.0 && 1.0 + Uimp > WorstU)
		{
			WorstU = 1.0 + Uimp;
			WorstK = Kh;
			const double Sk = (Kh + 0.5) * StationCm;
			if (Part == 0)
			{
				const double Zm = Sk / FMath::Max(0.1, T->Scale.Z);
				const FVector2d C2 = M.TrunkCenterAt(Zm);
				WorstCenter = FVector3d(C2.X * T->Scale.X, C2.Y * T->Scale.Y, Sk);
			}
			else
			{
				WorstCenter = LocCs + MAx * (Sk - (LocCs - MBase).Dot(MAx));
			}
			// it breaks away from the shooter: the hinge (compression edge) is the far side of the section
			FVector3d Away = Dl - MAx * Dl.Dot(MAx);
			Away = Away.IsNearlyZero() ? FVector3d::UnitX() : Away.GetSafeNormal();
			WorstEdge = WorstCenter + Away * RLocal;
			WorstMAxis = MAx.Cross(Away).GetSafeNormal();
		}
	}
	const bool bFail = WorstU > 1.0 && WorstK != INDEX_NONE && !M.bLocalOnly;
	const bool bGeom = Pt.Kind != ECovPart::Cards && !M.bLocalOnly && (bFail || T->bConverted || T->bFree || DepositedJ >= CovTNum(TEXT("geometryMinJ"), 900.0)) &&
	                   RLocal >= CovTNum(TEXT("craterMinRadiusCm"), 2.5);
	// lazy conversion (memory pass 2): a tree still on its instance converts only when the damage needs geometry -- a member
	// snaps / the trunk is severed, or a section has lost enough wood to show (trees.lazy.*). Pocks and chips stay on the
	// instance (bark-model section bookkeeping above + the impact marks / FX); their craters are kept (Deferred) and cut
	// into the geometry if the tree converts later.
	const bool bUnconv = !T->bConverted && !T->bFree;
	bool bNeedGeom = true;
	if (bUnconv && !bFail && BRCoverage::Bool(TEXT("trees.lazy.enabled"), true))
	{
		const double Thr = Part == 0 ? CovTNum(TEXT("lazy.trunkAreaFrac"), 0.75) : CovTNum(TEXT("lazy.branchAreaFrac"), 0.5);
		bNeedGeom = bMember && MinAfHit < Thr;
	}
	T->LastTouch = Now;
	if (bGeom && !bReplay)
	{
		FCovWork W;
		W.Kind = FCovWork::Damage;
		W.Part = Part;
		W.LH.Point = EntryL;
		W.LH.Normal = Rh[Ei].N;
		W.LH.Dir = Dl;
		W.LH.World = B;
		W.LH.Pen = Pen;
		W.LH.ThicknessCm = static_cast<float>(Thick);
		W.LH.Seed = HitCount * 7 + 3;
		W.LH.UpLocal = FVector3d(Xf.InverseTransformVectorNoScale(FVector::UpVector));
		if (bNeedGeom)
		{
			T->Queue.Add(W);
		}
		else
		{
			T->Deferred.Add(W);
			++DeferredHits;
			if (T->Deferred.Num() > static_cast<int32>(CovTNum(TEXT("lazy.maxDeferred"), 48)))
			{
				T->Deferred.RemoveAt(0);
			}
		}
	}
	if (bFail && !bReplay)
	{
		FCovWork W;
		W.Kind = FCovWork::Split;
		W.Part = Part;
		W.PlanePoint = WorstCenter;
		W.PlaneNormal = MAx;
		W.bFell = Part == 0 && !T->bFree;
		W.HingePoint = Xf.TransformPosition(FVector(WorstEdge));
		W.HingeAxis = Xf.TransformVectorNoScale(FVector(WorstMAxis)).GetSafeNormal();
		W.Seed = HitCount * 13 + 5;
		// a snapped branch leaves with part of the bullet's momentum
		const float Dv = Pt.Kind == ECovPart::Branch ? FMath::Min(4.f, B.MassKg * FMath::Max(0.f, B.SpeedMs - Out.ExitSpeedMs) /
		                                                               FMath::Max(0.05f, static_cast<float>(Pt.WoodCm3 * Vs * 1e-6 * Sp.Density))) : 0.f;
		W.KickCmS = FVector(Dl) * Dv * 100.f;
		T->Queue.Add(W);
		(Part == 0 ? TreeFells : TreeSnaps) += 1;
		UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree %s: %s at station %d (%.0f cm) fails, utilisation %.2f, section left %.0f %% -> %s"), *T->Name,
		       Part == 0 ? TEXT("trunk") : TEXT("branch"), WorstK, (WorstK + 0.5) * StationCm, WorstU,
		       100.0 * T->Sections.FindRef(CovSecKey(Part, WorstK)).AreaFrac(), W.bFell ? TEXT("FELLED (hinge)") : TEXT("snaps"));
	}
	if (T->Queue.Num() > 0 && T->Deferred.Num() > 0 && !bReplay)
	{
		// converting now: the earlier pocks go into the geometry first
		T->Queue.Insert(T->Deferred, 0);
		T->Deferred.Reset();
	}
	if (T->Queue.Num() > 0 && !T->Job.IsValid())
	{
		const int32* Ti = T->Comp.IsValid() ? TreeCompIndex.Find(FObjectKey(T->Comp.Get())) : TreeIndex.Find(TPair<FObjectKey, int32>(FObjectKey(T->Ism.Get()), T->Instance));
		if (Ti)
		{
			LaunchTreeJob(*Ti);
		}
	}
	const double Ms = (FPlatformTime::Seconds() - H0) * 1000.0;
	HitMs.Add(static_cast<float>(Ms));
	UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree hit %s part %d (%s r %.1f cm) [%s] %.0f m/s %.0f J | thick %.1f cm -> %s exit %.0f m/s dep %.0f J | worst station %d util %.2f %s| %s%s| %.2f ms"),
	       *T->Name, Part, Pt.Kind == ECovPart::Trunk ? TEXT("trunk") : (Pt.Kind == ECovPart::Root ? TEXT("root") : TEXT("branch")), RLocal, *Def.Id.ToString(), B.SpeedMs,
	       B.EnergyJ, Thick, Out.bPerforated ? TEXT("PERFORATED") : TEXT("stopped"), Out.ExitSpeedMs, DepositedJ, WorstK, WorstU, *ImpNote,
	       bGeom ? (bNeedGeom ? TEXT("crater ") : TEXT("crater (deferred: tree stays on its instance) ")) : TEXT(""),
	       bFail ? TEXT("BREAK ") : TEXT(""), Ms);
	return true;
}

// ─── jobs ──────────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCoverageSubsystem::LaunchTreeJob(int32 TreeIdx)
{
	if (!Trees.IsValidIndex(TreeIdx) || !Trees[TreeIdx].IsValid())
	{
		return;
	}
	FCovTree& T = *Trees[TreeIdx];
	if (T.Job.IsValid() || (T.Queue.Num() == 0 && !T.bForceConvert) || T.bDead || !T.Model.IsValid())
	{
		return;
	}
	T.bForceConvert = false;
	TSharedPtr<FCovJob, ESPMode::ThreadSafe> J = MakeShared<FCovJob, ESPMode::ThreadSafe>();
	J->Gen = Gen;
	J->InVersion = T.Version;
	J->Model = T.Model;
	J->Scale = T.Scale;
	J->bBuildBase = !T.Base.IsValid();
	J->Base = MoveTemp(T.Base);
	J->BasePart = MoveTemp(T.BasePart);
	J->Alive = T.Alive;
	J->Edited = MoveTemp(T.Edited);
	J->Items = MoveTemp(T.Queue);
	T.Queue.Reset();
	J->Params = BRMeshOps::ResolveParams(EBRDestMat::Foliage, T.MatId);
	J->InteriorId = T.InteriorId;
	const FCovSpecies Sp = CovSpeciesFor(T.Model->Name);
	J->DensityKgM3 = Sp.Density * T.WoodScale;
	const double SAvg = 0.5 * (T.Scale.X + T.Scale.Y);
	J->FoliageRatio = CovFoliageRatio(2.0 * T.Model->TrunkRadiusAt(137.0 / FMath::Max(0.1, T.Scale.Z)) * SAvg, Sp.bHardwood);
	J->SmallPieceCm = CovTNum(TEXT("smallPieceCm"), 35.0);
	J->HullMaxPts = static_cast<int32>(CovTNum(TEXT("hullMaxPoints"), 20));
	J->MaxHulls = static_cast<int32>(CovTNum(TEXT("maxHulls"), 16));
	J->RefineEdgeCm = CovTNum(TEXT("conversion.refineEdgeCm"), 3.0);
	J->RefineRadiusCm = CovTNum(TEXT("conversion.refineRadiusCm"), 12.0);
	T.Job = J;
	TreeJobOrder.AddUnique(TreeIdx);
	Async(EAsyncExecution::ThreadPool, [J]()
	{
		BRCoverage::RunTreeJob(*J);
		J->bDone = true;
	});
}

AActor* UBRCoverageSubsystem::GetHost()
{
	if (Host && IsValid(Host))
	{
		return Host;
	}
	UWorld* W = GetWorld();
	if (!W)
	{
		return nullptr;
	}
	FActorSpawnParameters P;
	P.ObjectFlags |= RF_Transient;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Host = W->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
	if (Host)
	{
		USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("Root"));
		Root->SetMobility(EComponentMobility::Movable);
		Host->SetRootComponent(Root);
		Root->RegisterComponent();
		Host->Tags.Add(TEXT("BRCoverageHost"));
	}
	return Host;
}

void UBRCoverageSubsystem::ConvertTree(FCovTree& T, FCovJob& J)
{
	LLM_SCOPE_BYNAME(TEXT("BR/CoverageTrees"));
	const double G0 = FPlatformTime::Seconds();
	UInstancedStaticMeshComponent* I = T.Ism.Get();
	AActor* Owner = I ? I->GetOwner() : nullptr;
	const FString CName = FString::Printf(TEXT("%s_cov%d"), T.Model.IsValid() ? *T.Model->Name : TEXT("tree"), T.Instance);
	UObject* Outer = Owner ? static_cast<UObject*>(Owner) : static_cast<UObject*>(GetHost());
	UDynamicMeshComponent* C = NewObject<UDynamicMeshComponent>(Outer, MakeUniqueObjectName(Outer, UDynamicMeshComponent::StaticClass(), FName(*CName)), RF_Transient);
	C->SetMobility(EComponentMobility::Movable);
	TArray<UMaterialInterface*> Mats;
	for (const TWeakObjectPtr<UMaterialInterface>& Mi : T.Materials)
	{
		Mats.Add(Mi.Get());
	}
	const FBRMaterialDef& Def = BRData::ResolveMaterial(T.MatId, EBRDestMat::Foliage);
	if (Mats.IsValidIndex(T.InteriorId))
	{
		Mats[T.InteriorId] = BRDamageSurface::InteriorMaterial(Def, C);
		T.Materials[T.InteriorId] = Mats[T.InteriorId];
	}
	const bool bTan = J.Render.HasAttributes() && J.Render.Attributes()->HasTangentSpace();
	C->bDeferCollisionUpdates = true;
	C->bEnableComplexCollision = false;
	C->CollisionType = CTF_UseSimpleAsComplex;
	C->SetMesh(MoveTemp(J.Render));
	C->SetTangentsType(bTan ? EDynamicMeshComponentTangentsMode::ExternallyProvided : EDynamicMeshComponentTangentsMode::AutoCalculated);
	C->ConfigureMaterialSet(Mats);
	// trunk hulls: the pawn / falling pieces / FX probes meet the trunk; bullets are resolved on the bark (TraceSegment)
	C->SetSimpleCollisionShapes(J.Agg, false);
	C->SetCollisionProfileName(TEXT("BlockAll"));
	C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	C->SetCollisionEnabled(J.Agg.ConvexElems.Num() > 0 ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
	C->SetCastShadow(I ? I->CastShadow : true);
	C->SetWorldTransform(T.Frame());
	C->bDeferCollisionUpdates = false;
	C->UpdateCollision(false);
	UBRDestructionSubsystem::SetupDrawPath(C, false);
	C->RegisterComponent();
	if (Owner)
	{
		Owner->AddInstanceComponent(C);
	}
	Owned.Add(C);
	T.Comp = C;
	T.bConverted = true;
	++TreeConversions;
	DropNearBody(T.Ism.Get(), T.Instance);   // its near body goes now: the replacement carries the collision
	// hide this tree in every LOD band
	for (int32 K = 0; K < T.Siblings.Num(); ++K)
	{
		if (UInstancedStaticMeshComponent* S = T.Siblings[K].Key.Get())
		{
			FTransform Hidden = T.SiblingRel[K];
			Hidden.SetScale3D(Hidden.GetScale3D() * 1e-3);
			S->UpdateInstanceTransform(T.Siblings[K].Value, Hidden, false, UBRDestructionSubsystem::IsmFullRebuild(), true);
		}
	}
	const int32* Idx = TreeIndex.Find(TPair<FObjectKey, int32>(FObjectKey(I), T.Instance));
	if (Idx)
	{
		TreeCompIndex.Add(FObjectKey(C), *Idx);
	}
	UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree conversion (one-time per tree, not a per-hit cost) %s converted: %d tris, %d trunk hulls, %.0f kg, game thread %.1f ms, worker %.1f ms"), *T.Name, C->GetMesh()->TriangleCount(),
	       J.Agg.ConvexElems.Num(), J.MassKg, (FPlatformTime::Seconds() - G0) * 1000.0, J.WorkerMs);
}

void UBRCoverageSubsystem::SpawnTreePiece(FCovTree& Parent, FCovJob& J, int32 PieceIdx)
{
	TSharedPtr<FCovPiece, ESPMode::ThreadSafe> P = J.Pieces[PieceIdx];
	UWorld* World = GetWorld();
	if (!P.IsValid() || !World || P->Render.TriangleCount() == 0)
	{
		return;
	}
	const FTransform Xf = Parent.Frame();
	const FBRMaterialDef& Def = BRData::ResolveMaterial(Parent.MatId, EBRDestMat::Foliage);
	TArray<UMaterialInterface*> Mats;
	for (const TWeakObjectPtr<UMaterialInterface>& Mi : Parent.Materials)
	{
		Mats.Add(Mi.Get());
	}
	const FVector Kick = Xf.TransformVectorNoScale(P->KickCmS);
	const FVector Ctr = Xf.TransformPosition(FVector(P->CoM));
	BRDestFx::Break(World, Def.Archetype, Ctr, static_cast<float>(FMath::Min(P->Radius, 200.0)), Def.Id);
	if (P->bSmall || P->Agg.ConvexElems.Num() == 0 || P->Render.TriangleCount() < static_cast<int32>(CovTNum(TEXT("pieceMinTris"), 40)))
	{
		// small wood: a generic fragment (CORE breaks it further, budgets it, turns it to dust)
		UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree piece %s (small limb -> fragment): %.1f kg (foliage incl.), r %.0f cm, %d tris"), *Parent.Name, P->MassKg, P->Radius,
		       P->Render.TriangleCount());
		if (UBRDestructionSubsystem* D = World->GetSubsystem<UBRDestructionSubsystem>())
		{
			FBRFragmentDesc Fd;
			Fd.MatId = Def.Id;
			Fd.Arch = Def.Archetype;
			Fd.Materials = Mats;
			Fd.InteriorSlot = Parent.InteriorId;
			Fd.MassKg = static_cast<float>(P->MassKg);
			Fd.Depth = 1;
			Fd.bFx = false;
			D->SpawnFragment(MoveTemp(P->Render), FTransform(Xf.GetRotation(), Xf.GetLocation()), Kick, FVector::ZeroVector, Fd, false);
		}
		return;
	}
	TSharedPtr<FCovTree> T = MakeShared<FCovTree>();
	T->bFree = true;
	T->bConverted = true;
	T->Model = Parent.Model;
	T->Scale = Parent.Scale;
	T->WoodScale = Parent.WoodScale;
	T->Materials = Parent.Materials;
	T->InteriorId = Parent.InteriorId;
	T->MatId = Parent.MatId;
	T->Born = Now;
	T->LastTouch = Now;
	T->ParentIdx = ApplyingTreeIdx;
	if (BRCoverage::Bool(TEXT("trees.conversion.keepBase"), false))
	{
		T->Base = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>(MoveTemp(P->Base));
		T->BasePart = MoveTemp(P->BasePart);
	}
	T->Alive = P->Alive;
	T->Edited = P->Edited;
	T->Snap = P->Snap;
	T->MassKg = P->MassKg;
	T->RootPart = P->RootPart;
	T->Name = FString::Printf(TEXT("%s/piece%d"), *Parent.Name, Trees.Num());
	const FName PName(*FString::Printf(TEXT("%s_covpiece"), Parent.Model.IsValid() ? *Parent.Model->Name : TEXT("tree")));
	UDynamicMeshComponent* C = NewObject<UDynamicMeshComponent>(GetHost(), MakeUniqueObjectName(GetHost(), UDynamicMeshComponent::StaticClass(), PName), RF_Transient);
	C->SetMobility(EComponentMobility::Movable);
	const bool bTan = P->Render.HasAttributes() && P->Render.Attributes()->HasTangentSpace();
	C->bDeferCollisionUpdates = true;
	C->bEnableComplexCollision = false;
	C->bUseAsyncCooking = false;
	C->CollisionType = CTF_UseSimpleAsComplex;
	C->SetMesh(MoveTemp(P->Render));
	C->SetTangentsType(bTan ? EDynamicMeshComponentTangentsMode::ExternallyProvided : EDynamicMeshComponentTangentsMode::AutoCalculated);
	C->ConfigureMaterialSet(Mats);
	C->SetSimpleCollisionShapes(P->Agg, false);
	C->SetCollisionProfileName(TEXT("PhysicsActor"));
	C->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	C->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	C->SetWorldTransform(FTransform(Xf.GetRotation(), Xf.GetLocation()));
	C->bDeferCollisionUpdates = false;
	C->UpdateCollision(false);
	C->BodyInstance.SetMaxDepenetrationVelocity(50.f);
	UBRDestructionSubsystem::SetupDrawPath(C, false);
	C->RegisterComponent();
	if (AActor* H = GetHost())
	{
		H->AddInstanceComponent(C);
	}
	C->SetSimulatePhysics(true);
	if (P->MassKg < CovTNum(TEXT("ccdBelowKg"), 25.0))
	{
		C->SetUseCCD(true);   // a light twig kicked by a bullet would tunnel through the heightfield (fell through the world)
	}
	C->SetMassOverrideInKg(NAME_None, static_cast<float>(P->MassKg), true);
	C->SetLinearDamping(static_cast<float>(CovTNum(TEXT("linearDamping"), 0.1)));
	C->SetAngularDamping(static_cast<float>(CovTNum(TEXT("angularDamping"), 0.6)));
	C->SetPhysicsLinearVelocity(Kick);
	Owned.Add(C);
	T->Comp = C;
	T->Bytes = EstimateTreeBytes(*T);
	const int32 Idx = Trees.Add(T);
	TreeCompIndex.Add(FObjectKey(C), Idx);
	if (UBRWaterSubsystem* Wa = World->GetSubsystem<UBRWaterSubsystem>())
	{
		Wa->RegisterFloater(C, static_cast<float>(CovSpeciesFor(Parent.Model->Name).Density / 1000.0));
	}
	if (P->bFell && Parent.Comp.IsValid())
	{
		// the remaining wood hinges the top over the notch (directional felling) until its fibres tear (hingeBreakDeg)
		UPhysicsConstraintComponent* Hc = NewObject<UPhysicsConstraintComponent>(GetHost(), NAME_None, RF_Transient);
		const FVector Ax = P->HingeAxis.IsNearlyZero() ? FVector::RightVector : P->HingeAxis;
		Hc->SetWorldLocationAndRotation(P->HingePoint, FRotationMatrix::MakeFromX(Ax).Rotator());
		Hc->SetLinearXLimit(LCM_Locked, 0.f);
		Hc->SetLinearYLimit(LCM_Locked, 0.f);
		Hc->SetLinearZLimit(LCM_Locked, 0.f);
		Hc->SetAngularTwistLimit(ACM_Free, 0.f);
		Hc->SetAngularSwing1Limit(ACM_Locked, 0.f);
		Hc->SetAngularSwing2Limit(ACM_Locked, 0.f);
		Hc->RegisterComponent();
		Hc->SetConstrainedComponents(C, NAME_None, Parent.Comp.Get(), NAME_None);
		Hinges.Add(Hc);
		T->Hinge = Hc;
		T->HingeStartRot = C->GetComponentQuat();
		T->HingeT = Now;
		// it starts to lean over the hinge (the crown's weight does the rest)
		C->SetPhysicsAngularVelocityInRadians(Ax * static_cast<float>(CovTNum(TEXT("fellStartRadS"), 0.08)));
	}
	UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree piece %s: %.0f kg (foliage incl.), %d hulls, r %.0f cm%s"), *T->Name, P->MassKg, P->Agg.ConvexElems.Num(), P->Radius,
	       P->bFell ? TEXT(", falls over its hinge") : TEXT(""));
}

void UBRCoverageSubsystem::ApplyTreeJob(int32 TreeIdx, FCovJob& J)
{
	LLM_SCOPE_BYNAME(TEXT("BR/CoverageTrees"));
	FCovTree& T = *Trees[TreeIdx];
	if (J.Gen != Gen || J.InVersion != T.Version || T.bDead)
	{
		return;
	}
	UWorld* World = GetWorld();
	// memory pass 2: no full Base copy is kept between jobs (the next job rebuilds it from the model + Alive + Edited)
	if (BRCoverage::Bool(TEXT("trees.conversion.keepBase"), false))
	{
		T.Base = J.Base;
		T.BasePart = MoveTemp(J.BasePart);
	}
	else
	{
		T.Base.Reset();
		T.BasePart.Reset();
	}
	T.Alive = J.Alive;
	T.Edited = J.Edited;
	T.Snap = J.Snap;
	T.MassKg = J.MassKg;
	T.LastTouch = Now;
	++T.Version;
	for (const TSharedPtr<FCovPiece, ESPMode::ThreadSafe>& P : J.Pieces)
	{
		T.bTrunkCut |= P.IsValid() && P->bFell && !T.bFree;
	}
	if (!T.bConverted && !T.bFree)
	{
		ConvertTree(T, J);
	}
	else if (UDynamicMeshComponent* C = T.Comp.Get())
	{
		FDynamicMesh3* Cm = C->GetMesh();
		*Cm = MoveTemp(J.Render);
		C->NotifyMeshUpdated();
		if (J.Pieces.Num() > 0)
		{
			C->SetSimpleCollisionShapes(J.Agg, true);
			if (T.bFree && C->IsSimulatingPhysics())
			{
				C->SetMassOverrideInKg(NAME_None, static_cast<float>(FMath::Max(0.1, J.MassKg)), true);
			}
		}
	}
	const FTransform Xf = T.Frame();
	const FBRMaterialDef& Def = BRData::ResolveMaterial(T.MatId, EBRDestMat::Foliage);
	if (UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr)
	{
		for (const FVector& Cp : J.ChipsLocal)
		{
			Fx->SpawnDebrisParticles(Def.Id, static_cast<uint8>(Def.Archetype), Xf.TransformPosition(Cp), FVector(0, 0, 150), 2.5f, 2);
		}
	}
	for (const FVector& Bp : J.BreakPointsLocal)
	{
		if (UPrimitiveComponent* C = T.Comp.Get())
		{
			BRDamageSurface::AddCutEdge(C, Xf.TransformPosition(Bp), Xf.TransformVectorNoScale(FVector::UpVector), 0.f);
		}
	}
	ApplyingTreeIdx = TreeIdx;
	for (int32 K = 0; K < J.Pieces.Num(); ++K)
	{
		SpawnTreePiece(T, J, K);
	}
	ApplyingTreeIdx = INDEX_NONE;
	if (Trees.IsValidIndex(TreeIdx) && Trees[TreeIdx].IsValid())
	{
		FCovTree& Tt = *Trees[TreeIdx];
		Tt.Bytes = EstimateTreeBytes(Tt);
		int32 SnapTrunk = 0;
		if (Tt.Snap.IsValid())
		{
			for (const int32 X : Tt.Snap->Mesh.TriangleIndicesItr())
			{
				SnapTrunk += Tt.Snap->PartOfTri.IsValidIndex(X) && Tt.Snap->PartOfTri[X] == 0 ? 1 : 0;
			}
		}
		UE_LOG(LogBRCovTree, Verbose, TEXT("BRCOV tree %s v%d applied: render %d tris, snapshot %d tris (trunk %d), %d edited parts, snapshot bounds %s, frame %s"), *Tt.Name, Tt.Version,
		       Tt.Comp.IsValid() && Tt.Comp->GetMesh() ? Tt.Comp->GetMesh()->TriangleCount() : -1, Tt.Snap.IsValid() ? Tt.Snap->Mesh.TriangleCount() : -1, SnapTrunk, Tt.Edited.Num(),
		       Tt.Snap.IsValid() ? *Tt.Snap->Bounds.ToString() : TEXT("-"), *Tt.Frame().GetLocation().ToString());
	}
}

void UBRCoverageSubsystem::TickTrees(float Dt)
{
	for (int32 K = 0; K < TreeJobOrder.Num();)
	{
		const int32 Ti = TreeJobOrder[K];
		if (!Trees.IsValidIndex(Ti) || !Trees[Ti].IsValid() || !Trees[Ti]->Job.IsValid())
		{
			TreeJobOrder.RemoveAt(K);
			continue;
		}
		if (!Trees[Ti]->Job->bDone)
		{
			++K;
			continue;
		}
		TreeJobOrder.RemoveAt(K);
		TSharedPtr<FCovJob, ESPMode::ThreadSafe> J = MoveTemp(Trees[Ti]->Job);
		ApplyTreeJob(Ti, *J);
		if (Trees[Ti]->Queue.Num() > 0)
		{
			LaunchTreeJob(Ti);
		}
	}
	// felling hinges let go once the top has rotated past the fibres' limit (or after hingeMaxS)
	const double BreakDeg = CovTNum(TEXT("hingeBreakDeg"), 18.0), MaxS = CovTNum(TEXT("hingeMaxS"), 8.0);
	for (const TSharedPtr<FCovTree>& T : Trees)
	{
		if (!T.IsValid() || !T->Hinge.IsValid())
		{
			continue;
		}
		UDynamicMeshComponent* C = T->Comp.Get();
		const double Ang = C ? FMath::RadiansToDegrees(C->GetComponentQuat().AngularDistance(T->HingeStartRot)) : 999.0;
		if (Ang > BreakDeg || Now - T->HingeT > MaxS)
		{
			T->Hinge->BreakConstraint();
			T->Hinge->DestroyComponent();
			T->Hinge.Reset();
			UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree %s: hinge fibres tear at %.0f deg"), *T->Name, Ang);
		}
	}
	BudgetTreePieces();
	BudgetConvertedTrees();
}

void UBRCoverageSubsystem::BudgetTreePieces()
{
	const int32 MaxLive = static_cast<int32>(CovTNum(TEXT("maxPieces"), 24));
	TArray<FCovTree*> Live;
	UBRDestructionSubsystem* Dsf = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	int32 Rechecks = 4;   // W11 FLOAT: support re-checks of frozen pieces per pass (shape sweeps)
	for (const TSharedPtr<FCovTree>& T : Trees)
	{
		if (T.IsValid() && T->bFree && !T->bDead && T->Comp.IsValid() && T->Comp->IsSimulatingPhysics())
		{
			Live.Add(T.Get());
		}
		else if (T.IsValid() && T->bFree && !T->bDead && T->Comp.IsValid() && Dsf && Rechecks > 0 && CVarBRCovTreeRewake.GetValueOnGameThread() != 0 &&
		         UBRDestructionSubsystem::FloatFixOn() && T->Comp->GetCollisionEnabled() != ECollisionEnabled::NoCollision && FMath::RandRange(0, 3) == 0)
		{
			// W11 FLOAT: frozen earlier by this budget: falls again once nothing holds it (random quarter per pass: spread)
			--Rechecks;
			if (!Dsf->PieceSupported(T->Comp.Get()))
			{
				T->Comp->SetSimulatePhysics(true);
				T->Comp->WakeAllRigidBodies();
				UE_LOG(LogTemp, Log, TEXT("BRCOV tree piece %s: support gone, simulating again (W11 FLOAT)"), *T->Comp->GetName());
			}
		}
	}
	if (Live.Num() <= MaxLive)
	{
		return;
	}
	// freeze the oldest (they stay where they lie: pieces never vanish)
	Live.Sort([](const FCovTree& A, const FCovTree& B) { return A.Born < B.Born; });
	for (int32 K = 0; K < Live.Num() - MaxLive; ++K)
	{
		if (UDynamicMeshComponent* C = Live[K]->Comp.Get())
		{
			if (C->GetPhysicsLinearVelocity().Size() < 20.0)
			{
				// FLOAT (wave 5): only a piece that rests on something stays where it is (a slow piece in flight / at its apex
				// would hang in the air)
				UBRDestructionSubsystem* Ds = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
				if (Ds && UBRDestructionSubsystem::FloatFixOn() && !Ds->PieceSupported(C))
				{
					continue;
				}
				C->SetSimulatePhysics(false);
			}
		}
	}
}

void UBRCoverageSubsystem::RestoreTree(FCovTree& T)
{
	bNearDirty = true;
	if (UPhysicsConstraintComponent* H = T.Hinge.Get())
	{
		H->BreakConstraint();
		H->DestroyComponent();
	}
	if (UDynamicMeshComponent* C = T.Comp.Get())
	{
		if (UBRDestructionSubsystem* Ds = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			Ds->QueueWake(C->Bounds.GetBox(), 8.f);   // FLOAT: the converted tree goes back to its instance (a new shape): what lay on it re-settles
		}
		C->DestroyComponent();
	}
	if (!T.bFree)
	{
		for (int32 K = 0; K < T.Siblings.Num(); ++K)
		{
			if (UInstancedStaticMeshComponent* S = T.Siblings[K].Key.Get())
			{
				if (T.bConverted && S->IsValidInstance(T.Siblings[K].Value))
				{
					S->UpdateInstanceTransform(T.Siblings[K].Value, T.SiblingRel[K], false, UBRDestructionSubsystem::IsmFullRebuild(), true);
				}
			}
		}
	}
	T.bDead = true;
}

bool UBRCoverageSubsystem::TraceTrees(const FVector& From, const FVector& To, FHitResult& Out) const
{
	bool bAny = false;
	double Best = TNumericLimits<double>::Max();
	const FVector Seg = To - From;
	const double Len = Seg.Size();
	if (Len < 1e-3)
	{
		return false;
	}
	const FVector Dir = Seg / Len;
	for (const TSharedPtr<FCovTree>& Tp : Trees)
	{
		const FCovTree* T = Tp.Get();
		if (!T || T->bDead || !T->Snap.IsValid() || !T->Comp.IsValid() || !T->Model.IsValid())
		{
			continue;
		}
		const FTransform Xf = T->Comp->GetComponentTransform();
		const FBox Wb = T->Snap->Bounds.TransformBy(Xf).ExpandBy(5.0);
		FVector Hp, Hn;
		float Ht;
		if (!Wb.IsInsideOrOn(From) && !FMath::LineExtentBoxIntersection(Wb, From, To, FVector::ZeroVector, Hp, Hn, Ht))
		{
			continue;
		}
		const FVector3d Ol(Xf.InverseTransformPosition(From));
		const FVector3d Dl = FVector3d(Xf.InverseTransformVectorNoScale(Dir)).GetSafeNormal();
		const FCovSnap& S = *T->Snap;
		const FCovModel& M = *T->Model;
		double Tm = 0;
		int32 Tid = INDEX_NONE;
		IMeshSpatial::FQueryOptions Q(Len, [&S, &M](int Tr) { const int32 Pp = S.PartOfTri.IsValidIndex(Tr) ? S.PartOfTri[Tr] : 0; return !M.Parts.IsValidIndex(Pp) || M.Parts[Pp].Kind != ECovPart::Cards; });
		if (!S.Tree->FindNearestHitTriangle(FRay3d(Ol, Dl), Tm, Tid, Q) || Tid < 0 || Tm > Len || Tm >= Best)
		{
			continue;
		}
		Best = Tm;
		FVector N = Xf.TransformVectorNoScale(FVector(BRCoverage::TriNormalOut(S.Mesh, Tid)));
		if (FVector::DotProduct(N, Dir) > 0.0)
		{
			N = -N;
		}
		const FVector Pw = From + Dir * Tm;
		Out = FHitResult();
		Out.bBlockingHit = true;
		Out.Component = T->Comp.Get();
		Out.HitObjectHandle = FActorInstanceHandle(T->Comp->GetOwner());
		Out.Item = INDEX_NONE;
		Out.FaceIndex = INDEX_NONE;
		Out.ImpactPoint = Pw;
		Out.Location = Pw;
		Out.ImpactNormal = N;
		Out.Normal = N;
		Out.Distance = static_cast<float>(Tm);
		Out.Time = static_cast<float>(Tm / Len);
		Out.TraceStart = From;
		Out.TraceEnd = To;
		bAny = true;
	}
	return bAny;
}

FString UBRCoverageSubsystem::DescribeTreeNear(const FVector& PosCm) const
{
	const FCovTree* Best = nullptr;
	double BestD = TNumericLimits<double>::Max();
	for (const TSharedPtr<FCovTree>& T : Trees)
	{
		if (T.IsValid() && !T->bDead)
		{
			const double D = FVector::Dist(T->Frame().GetLocation(), PosCm);
			if (D < BestD)
			{
				BestD = D;
				Best = T.Get();
			}
		}
	}
	FString S;
	for (const TPair<TObjectKey<UStaticMesh>, TSharedPtr<FCovModel, ESPMode::ThreadSafe>>& M : Models)
	{
		const FCovModel& Mm = *M.Value;
		int32 NB = 0, NC = 0, NR = 0;
		for (const FCovPart& P : Mm.Parts)
		{
			NB += P.Kind == ECovPart::Branch ? 1 : 0;
			NC += P.Kind == ECovPart::Cards ? 1 : 0;
			NR += P.Kind == ECovPart::Root ? 1 : 0;
		}
		S += FString::Printf(TEXT("model %s%s: %s%s, %d tris (%d bark / %d card), parts: trunk (top %.0f cm, r %.1f..%.1f cm) + %d branches + %d roots + %d card groups, wood %.3f m3 (unscaled), cards %.1f m2, build %.0f ms%s\n"),
		                     *Mm.Name, Mm.bLocalOnly ? TEXT(" (nanite: local only)") : TEXT(""), Mm.bDone ? (Mm.bOk ? TEXT("ok") : TEXT("FAILED ")) : TEXT("building"), *Mm.Error, Mm.Mesh.TriangleCount(), Mm.NumBark, Mm.NumCardTris,
		                     Mm.TopZ, Mm.BinRadius.Num() ? Mm.BinRadius[0] : 0.0, Mm.BinRadius.Num() ? Mm.BinRadius.Last() : 0.0, NB, NR, NC, Mm.WoodCm3 * 1e-6,
		                     Mm.CardAreaCm2 * 1e-4, Mm.BuildMs, Mm.SourceNote.IsEmpty() ? TEXT("") : *(TEXT(" | ") + Mm.SourceNote + TEXT(" | ") + Mm.ConvNote));
	}
	if (Best)
	{
		S += FString::Printf(TEXT("tree %s at %.0f cm: %s%s, hits %d, mass %.0f kg, sections %d, version %d\n"), *Best->Name, BestD, Best->bFree ? TEXT("free piece") : TEXT("standing"),
		                     Best->bConverted ? TEXT(" (converted)") : TEXT(""), Best->Hits, Best->MassKg, Best->Sections.Num(), Best->Version);
		for (const TPair<uint64, FCovSection>& Sec : Best->Sections)
		{
			S += FString::Printf(TEXT("  part %d station %d: r %.1f cm, %.0f %% left\n"), Sec.Value.Part, Sec.Value.Station, Sec.Value.Radius, 100.0 * Sec.Value.AreaFrac());
		}
	}
	return S;
}

FString UBRCoverageSubsystem::DescribeTreePieces(FVector* OutHeaviest) const
{
	FString S;
	double Best = -1.0;
	for (const TSharedPtr<FCovTree>& T : Trees)
	{
		const UDynamicMeshComponent* C = T.IsValid() && T->bFree ? T->Comp.Get() : nullptr;
		if (!C || T->bDead)
		{
			continue;
		}
		const FBox B = C->Bounds.GetBox();
		const double Tilt = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(C->GetComponentQuat().GetUpVector(), FVector::UpVector), -1.0, 1.0)));
		const double V = C->IsSimulatingPhysics() ? C->GetPhysicsLinearVelocity().Size() * 0.01 : 0.0;
		S += FString::Printf(TEXT("piece %s: %.0f kg, tilted %.0f deg from vertical, bounds z %.0f..%.0f cm, %.1f m long, %.2f m/s%s\n"), *T->Name, T->MassKg, Tilt, B.Min.Z, B.Max.Z,
		                     B.GetSize().Size() * 0.01, V, T->Hinge.IsValid() ? TEXT(", on its hinge") : TEXT(""));
		if (OutHeaviest && T->MassKg > Best)
		{
			Best = T->MassKg;
			*OutHeaviest = B.GetCenter();
		}
	}
	return S.IsEmpty() ? FString(TEXT("no free tree pieces\n")) : S;
}

// br.cov.Pieces [look distM]: logs the free tree pieces; with look, the camera looks at the heaviest from distM
static FAutoConsoleCommandWithWorldAndArgs GBrCovPieces(TEXT("br.cov.Pieces"), TEXT("br.cov.Pieces [look distM]: free tree pieces (mass, tilt, bounds)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W))
		{
			FVector C = FVector::ZeroVector;
			TArray<FString> Lines;
			S->DescribeTreePieces(&C).ParseIntoArrayLines(Lines);
			for (const FString& L : Lines)
			{
				UE_LOG(LogBRCovTree, Display, TEXT("BRCOV %s"), *L);
			}
			if (A.Num() > 1 && A[0] == TEXT("look") && !C.IsZero() && GEngine)
			{
				const double D = FCString::Atod(*A[1]) * 100.0;
				const FVector Eye = C + FVector(-0.55, -0.7, 0.45).GetSafeNormal() * D;
				GEngine->Exec(W, *FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, C.X, C.Y, C.Z));
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrCovTree(TEXT("br.cov.Tree"), TEXT("br.cov.Tree [x y z]: tree models + the tree record nearest to the point (log)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W))
		{
			const FVector P = A.Num() >= 3 ? FVector(FCString::Atod(*A[0]), FCString::Atod(*A[1]), FCString::Atod(*A[2])) : FVector::ZeroVector;
			TArray<FString> Lines;
			S->DescribeTreeNear(P).ParseIntoArrayLines(Lines);
			for (const FString& L : Lines)
			{
				UE_LOG(LogBRCovTree, Display, TEXT("BRCOV %s"), *L);
			}
		}
	}));

bool UBRCoverageSubsystem::TreeNear(const FVector2D& XY, FTransform& OutWorldScaled, TSharedPtr<const BRCoverage::FTreeModel, ESPMode::ThreadSafe>& OutModel) const
{
	double Best = 150.0;
	bool bAny = false;
	for (const TSharedPtr<FCovTree>& T : Trees)
	{
		if (!T.IsValid() || T->bDead || T->bFree || !T->Model.IsValid())
		{
			continue;
		}
		const double D = FVector2D::Distance(FVector2D(T->InstanceWorld.GetLocation()), XY);
		if (D < Best)
		{
			Best = D;
			OutWorldScaled = T->InstanceWorld;
			OutModel = T->Model;
			bAny = true;
		}
	}
	return bAny;
}

// ─── memory pass 2: converted-tree budget ──────────────────────────────────────────────────────────────────────────────
int64 UBRCoverageSubsystem::EstimateTreeBytes(const FCovTree& T) const
{
	// calibrated per triangle (trees.budget.bytesPer*): render mesh = the component's FDynamicMesh3 with its overlays and
	// tangents + its GPU vertex / index buffers; snapshot = bark positions + triangles + AABB tree; edited parts / a kept
	// base = attributed meshes
	if (T.bDead || (!T.bConverted && !T.bFree))
	{
		return 0;
	}
	int64 B = static_cast<int64>(CovTNum(TEXT("budget.bytesPerRecord"), 65536.0));
	if (const UDynamicMeshComponent* C = T.Comp.Get())
	{
		if (const FDynamicMesh3* M = const_cast<UDynamicMeshComponent*>(C)->GetMesh())
		{
			B += static_cast<int64>(M->TriangleCount() * CovTNum(TEXT("budget.bytesPerRenderTri"), 420.0));
		}
	}
	if (T.Snap.IsValid())
	{
		B += static_cast<int64>(T.Snap->Mesh.TriangleCount() * CovTNum(TEXT("budget.bytesPerSnapTri"), 130.0));
	}
	for (const TPair<int32, TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>>& E : T.Edited)
	{
		B += E.Value.IsValid() ? static_cast<int64>(E.Value->TriangleCount() * CovTNum(TEXT("budget.bytesPerEditedTri"), 250.0)) : 0;
	}
	if (T.Base.IsValid())
	{
		B += static_cast<int64>(T.Base->TriangleCount() * CovTNum(TEXT("budget.bytesPerEditedTri"), 250.0));
	}
	B += T.Sections.Num() * static_cast<int64>(sizeof(FCovSection) + 32);
	return B;
}

void UBRCoverageSubsystem::DustTreePiece(int32 TreeIdx)
{
	if (!Trees.IsValidIndex(TreeIdx) || !Trees[TreeIdx].IsValid())
	{
		return;
	}
	FCovTree& T = *Trees[TreeIdx];
	if (UPhysicsConstraintComponent* H = T.Hinge.Get())
	{
		H->BreakConstraint();
		H->DestroyComponent();
	}
	if (UDynamicMeshComponent* C = T.Comp.Get())
	{
		if (UBRDestructionSubsystem* Ds = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			Ds->QueueWake(C->Bounds.GetBox(), 6.f);   // FLOAT: pieces lying on this piece
		}
		const FBRMaterialDef& Def = BRData::ResolveMaterial(T.MatId, EBRDestMat::Foliage);
		if (UWorld* W = GetWorld())
		{
			BRDestFx::Break(W, Def.Archetype, C->Bounds.Origin, static_cast<float>(FMath::Min(200.0, C->Bounds.SphereRadius)), Def.Id);
		}
		TreeCompIndex.Remove(FObjectKey(C));
		Owned.Remove(C);
		C->DestroyComponent();
	}
	T.Comp.Reset();
	T.bDead = true;
	T.Base.Reset();
	T.BasePart.Reset();
	T.Edited.Reset();
	T.Snap.Reset();
	T.Sections.Reset();
	T.Deferred.Reset();
	T.Bytes = 0;
	++TreeDusts;
}

void UBRCoverageSubsystem::RevertTree(int32 TreeIdx)
{
	if (!Trees.IsValidIndex(TreeIdx) || !Trees[TreeIdx].IsValid())
	{
		return;
	}
	// its pieces go with it (a reverted tree standing whole next to its own snapped branch would be wrong)
	for (int32 K = 0; K < Trees.Num(); ++K)
	{
		if (Trees[K].IsValid() && !Trees[K]->bDead && Trees[K]->bFree && Trees[K]->ParentIdx == TreeIdx)
		{
			DustTreePiece(K);
		}
	}
	FCovTree& T = *Trees[TreeIdx];
	if (UDynamicMeshComponent* C = T.Comp.Get())
	{
		TreeCompIndex.Remove(FObjectKey(C));
		Owned.Remove(C);
	}
	RestoreTree(T);   // the instance back in every LOD band, the component destroyed
	TreeIndex.Remove(TPair<FObjectKey, int32>(FObjectKey(T.Ism.Get()), T.Instance));   // a new hit starts a fresh record
	T.Comp.Reset();
	T.Base.Reset();
	T.BasePart.Reset();
	T.Edited.Reset();
	T.Snap.Reset();
	T.Sections.Reset();
	T.Deferred.Reset();
	T.Bytes = 0;
	++TreeReverts;
}

void UBRCoverageSubsystem::BudgetConvertedTrees()
{
	LLM_SCOPE_BYNAME(TEXT("BR/CoverageTrees"));
	if (Now - BudgetT < CovTNum(TEXT("budget.updateS"), 0.5))
	{
		return;
	}
	BudgetT = Now;
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	// the budget follows the governor's destruction budget scale, never below budget.minScale of it
	double Gs = 1.0;
	if (const UBRPerfGovernor* G = UBRPerfGovernor::Get(W))
	{
		Gs = G->GetBudgetScale();
	}
	ConvBudgetScale = FMath::Clamp(Gs, CovTNum(TEXT("budget.minScale"), 0.5), 1.0);
	ConvBudgetBytes = static_cast<int64>(CovTNum(TEXT("budget.convertedMB"), 1500.0) * ConvBudgetScale * 1048576.0);
	// a piece that still got through the ground (below the world's KillZ) is gone: no FX, it is out of sight
	const double KillZ = W->GetWorldSettings() ? W->GetWorldSettings()->KillZ : -1e6;
	for (int32 I = 0; I < Trees.Num(); ++I)
	{
		const FCovTree* T = Trees[I].Get();
		const UDynamicMeshComponent* C = T && T->bFree && !T->bDead ? T->Comp.Get() : nullptr;
		if (C && C->Bounds.Origin.Z + C->Bounds.SphereRadius < FMath::Max(KillZ, CovTNum(TEXT("budget.lostBelowZCm"), -100000.0)))
		{
			UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree piece %s fell out of the world (z %.0f m): removed"), *T->Name, C->Bounds.Origin.Z * 0.01);
			if (UDynamicMeshComponent* Cm = Trees[I]->Comp.Get())
			{
				TreeCompIndex.Remove(FObjectKey(Cm));
				Owned.Remove(Cm);
				Cm->DestroyComponent();
			}
			Trees[I]->Comp.Reset();
			Trees[I]->bDead = true;
			Trees[I]->Snap.Reset();
			Trees[I]->Edited.Reset();
			Trees[I]->Bytes = 0;
		}
	}
	int64 Total = 0;
	for (const TSharedPtr<FCovTree>& T : Trees)
	{
		if (T.IsValid() && !T->bDead && (T->bConverted || T->bFree))
		{
			Total += T->Bytes;
		}
	}
	ConvBytesLive = Total;
	ConvBytesPeak = FMath::Max(ConvBytesPeak, Total);
	if (Total <= ConvBudgetBytes)
	{
		return;
	}
	FVector Pc = FVector::ZeroVector;
	if (APawn* P = UGameplayStatics::GetPlayerPawn(W, 0))
	{
		Pc = P->GetActorLocation();
	}
	const double MinIdle = CovTNum(TEXT("budget.minIdleS"), 5.0), RevIdle = CovTNum(TEXT("budget.revertIdleS"), 120.0);
	struct FCand
	{
		int32 Idx;
		bool bSeen;
		int32 Class;   // 0 resting piece, 1 standing tree idle >= revertIdleS, 2 standing tree idle >= minIdleS
		double Dist, Idle;
		int64 Bytes;
	};
	TArray<FCand> Cand;
	for (int32 I = 0; I < Trees.Num(); ++I)
	{
		const FCovTree* T = Trees[I].Get();
		if (!T || T->bDead || (!T->bConverted && !T->bFree) || T->Job.IsValid() || T->Queue.Num() > 0 || T->Hinge.IsValid())
		{
			continue;
		}
		const double Idle = Now - T->LastTouch;
		const UDynamicMeshComponent* C = T->Comp.Get();
		if (!C || Idle < MinIdle)
		{
			continue;
		}
		int32 Cls;
		if (T->bFree)
		{
			if (C->IsSimulatingPhysics() && C->GetPhysicsLinearVelocity().SizeSquared() > 100.0)
			{
				continue;   // still moving
			}
			Cls = 0;
		}
		else
		{
			if (T->bTrunkCut)
			{
				continue;   // a stump stays (its top lies as a piece; reverting would stand the whole tree up again)
			}
			Cls = Idle >= RevIdle ? 1 : 2;
		}
		Cand.Add({I, C->WasRecentlyRendered(1.0f), Cls, FVector::Dist(C->Bounds.Origin, Pc), Idle, T->Bytes});
	}
	// out of view first, then pieces at rest, idle standing trees, the rest; farthest, oldest, smallest first
	Cand.Sort([](const FCand& A, const FCand& B)
	{
		if (A.bSeen != B.bSeen)
		{
			return !A.bSeen;
		}
		if (A.Class != B.Class)
		{
			return A.Class < B.Class;
		}
		if (FMath::Abs(A.Dist - B.Dist) > 500.0)
		{
			return A.Dist > B.Dist;
		}
		if (FMath::Abs(A.Idle - B.Idle) > 1.0)
		{
			return A.Idle > B.Idle;
		}
		return A.Bytes < B.Bytes;
	});
	int32 NRev = 0, NDust = 0;
	const int64 Total0 = Total;
	for (const FCand& Cd : Cand)
	{
		if (Total <= ConvBudgetBytes)
		{
			break;
		}
		if (!Trees.IsValidIndex(Cd.Idx) || !Trees[Cd.Idx].IsValid() || Trees[Cd.Idx]->bDead)
		{
			continue;   // dusted with its parent already
		}
		const int64 Before = ConvBytesOf(Cd.Idx);
		if (Cd.Class == 0)
		{
			DustTreePiece(Cd.Idx);
			++NDust;
		}
		else
		{
			RevertTree(Cd.Idx);
			++NRev;
		}
		Total -= Before;
	}
	ConvBytesLive = Total;
	UE_LOG(LogBRCovTree, Log, TEXT("BRCOV tree budget: %.0f MB of converted trees > %.0f MB (governor x%.2f) -> %d reverted to their instance, %d pieces to dust -> %.0f MB"),
	       Total0 / 1048576.0, ConvBudgetBytes / 1048576.0, ConvBudgetScale, NRev, NDust, Total / 1048576.0);
}

int64 UBRCoverageSubsystem::ConvBytesOf(int32 TreeIdx) const
{
	// a tree and its live pieces (RevertTree dusts them too)
	int64 B = 0;
	for (int32 K = 0; K < Trees.Num(); ++K)
	{
		const FCovTree* T = Trees[K].Get();
		if (T && !T->bDead && (K == TreeIdx || (T->bFree && T->ParentIdx == TreeIdx && Trees.IsValidIndex(TreeIdx) && Trees[TreeIdx].IsValid() && !Trees[TreeIdx]->bFree)))
		{
			B += T->Bytes;
		}
	}
	return B;
}

int32 UBRCoverageSubsystem::ForceConvertNear(int32 N, const FString& Filter, const FVector2D& Near)
{
	TArray<TPair<double, int32>> Order;
	for (int32 Id = 0; Id < TreeInst.Num(); ++Id)
	{
		const UInstancedStaticMeshComponent* I = TreeInstComps.IsValidIndex(TreeInst[Id].Comp) ? TreeInstComps[TreeInst[Id].Comp].Get() : nullptr;
		if (I && I->GetStaticMesh() && I->GetStaticMesh()->GetName().Contains(Filter) && TreeInstStanding(Id))
		{
			Order.Add(TPair<double, int32>(FVector2D::DistSquared(FVector2D(TreeInst[Id].Center.X, TreeInst[Id].Center.Y), Near), Id));
		}
	}
	Order.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	int32 Launched = 0;
	for (const TPair<double, int32>& O : Order)
	{
		if (Launched >= N)
		{
			break;
		}
		UInstancedStaticMeshComponent* I = TreeInstComps[TreeInst[O.Value].Comp].Get();
		FCovTree* T = TreeFor(I, TreeInst[O.Value].Instance, true);
		if (!T || T->bConverted || T->Job.IsValid())
		{
			continue;
		}
		const int32* Idx = TreeIndex.Find(TPair<FObjectKey, int32>(FObjectKey(I), TreeInst[O.Value].Instance));
		if (!Idx)
		{
			continue;
		}
		T->bForceConvert = true;
		T->LastTouch = Now;
		LaunchTreeJob(*Idx);
		++Launched;
	}
	return Launched;
}

FString UBRCoverageSubsystem::DescribeTreeMem() const
{
	const FPlatformMemoryStats St = FPlatformMemory::GetStats();
	int32 NStand = 0, NCut = 0, NPieces = 0, NDeferT = 0, NDefer = 0;
	int64 RTris = 0, STris = 0, ETris = 0;
	for (const TSharedPtr<FCovTree>& T : Trees)
	{
		if (!T.IsValid() || T->bDead)
		{
			continue;
		}
		NDeferT += T->Deferred.Num() > 0 ? 1 : 0;
		NDefer += T->Deferred.Num();
		if (!T->bConverted && !T->bFree)
		{
			continue;
		}
		(T->bFree ? NPieces : NStand) += 1;
		NCut += T->bTrunkCut ? 1 : 0;
		if (UDynamicMeshComponent* C = T->Comp.Get())
		{
			RTris += C->GetMesh() ? C->GetMesh()->TriangleCount() : 0;
		}
		STris += T->Snap.IsValid() ? T->Snap->Mesh.TriangleCount() : 0;
		for (const TPair<int32, TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>>& E : T->Edited)
		{
			ETris += E.Value.IsValid() ? E.Value->TriangleCount() : 0;
		}
	}
	return FString::Printf(TEXT("BRCOV treemem: commit %.3f GB (peak %.3f), physical %.3f GB | converted: %d standing (%d trunk-cut) + %d pieces, est %.1f MB (peak %.1f) of budget %.0f MB (governor x%.2f) | "
	                            "render %lld tris, snapshots %lld, edited %lld | conversions %d, deferred pock hits %d (%d now on %d trees), reverts %d, dusts %d"),
	                       St.UsedVirtual / 1073741824.0, St.PeakUsedVirtual / 1073741824.0, St.UsedPhysical / 1073741824.0, NStand, NCut, NPieces, ConvBytesLive / 1048576.0,
	                       ConvBytesPeak / 1048576.0, ConvBudgetBytes / 1048576.0, ConvBudgetScale, RTris, STris, ETris, TreeConversions, DeferredHits, NDefer, NDeferT, TreeReverts,
	                       TreeDusts);
}

// br.cov.Mem [trim]: process commit + converted-tree memory (memory pass 2). trim (tests): the allocator gives its free
// pages back first (FMemory::Trim -> mi_collect), so commit ~ memory in use and per-tree deltas are not hidden in the
// allocator's retained pool; with -LLM also FMalloc / FMallocUnused.
static FAutoConsoleCommandWithWorldAndArgs GBrCovMem(TEXT("br.cov.Mem"), TEXT("br.cov.Mem [trim]: process commit + converted-tree memory / budget (log)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S)
		{
			return;
		}
		double TrimMs = -1.0;
		if (A.Num() > 0 && A[0] == TEXT("trim"))
		{
			const double T0 = FPlatformTime::Seconds();
			FMemory::Trim(true);
			TrimMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		}
		FString Llm;
#if ENABLE_LOW_LEVEL_MEM_TRACKER
		if (FLowLevelMemTracker::IsEnabled())
		{
			FLowLevelMemTracker& Lt = FLowLevelMemTracker::Get();
			const int64 F = Lt.GetTagAmountForTracker(ELLMTracker::Platform, ELLMTag::FMalloc);
			const int64 U = Lt.GetTagAmountForTracker(ELLMTracker::Default, ELLMTag::FMallocUnused);
			const int64 Tr = Lt.GetTagAmountForTracker(ELLMTracker::Default, FName(TEXT("BR/CoverageTrees")), ELLMTagSet::None);
			const int64 Mo = Lt.GetTagAmountForTracker(ELLMTracker::Default, FName(TEXT("BR/CoverageModels")), ELLMTagSet::None);
			const int64 Sr = Lt.GetTagAmountForTracker(ELLMTracker::Default, ELLMTag::SceneRender);
			const int64 Hi = Lt.GetTagAmountForTracker(ELLMTracker::Default, FName(TEXT("BR/CoverageHits")), ELLMTagSet::None);
			const int64 Nb = Lt.GetTagAmountForTracker(ELLMTracker::Default, FName(TEXT("BR/CoverageNear")), ELLMTagSet::None);
			const int64 Em = Lt.GetTagAmountForTracker(ELLMTracker::Default, ELLMTag::EngineMisc);
			Llm = FString::Printf(TEXT(" | LLM FMalloc %.3f GB, unused %.3f GB -> in use %.3f GB; BR/CoverageTrees %.1f MB, BR/CoverageModels %.1f MB, BR/CoverageHits %.1f MB, BR/CoverageNear %.1f MB, SceneRender %.1f MB, EngineMisc %.1f MB"),
			                      F / 1073741824.0, U / 1073741824.0, (F - U) / 1073741824.0, Tr / 1048576.0, Mo / 1048576.0, Hi / 1048576.0, Nb / 1048576.0, Sr / 1048576.0, Em / 1048576.0);
		}
#endif
		UE_LOG(LogBRCovTree, Display, TEXT("%s%s%s"), *S->DescribeTreeMem(), TrimMs >= 0.0 ? *FString::Printf(TEXT(" | trimmed (%.0f ms)"), TrimMs) : TEXT(""), *Llm);
	}));

// br.cov.ForceConvert <n> <meshFilter> [nearX nearY]: converts the n standing trees nearest (default the range origin), no damage
static FAutoConsoleCommandWithWorldAndArgs GBrCovForceConvert(TEXT("br.cov.ForceConvert"), TEXT("br.cov.ForceConvert <n> <meshFilter> [nearX nearY]: convert n trees (memory tests)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || A.Num() < 2)
		{
			return;
		}
		const FVector2D Near = A.Num() >= 4 ? FVector2D(FCString::Atod(*A[2]), FCString::Atod(*A[3])) : FVector2D::ZeroVector;
		const int32 N = S->ForceConvertNear(FCString::Atoi(*A[0]), A[1], Near);
		UE_LOG(LogBRCovTree, Display, TEXT("BRCOV force convert: %d %s trees launched"), N, *A[1]);
	}));

// br.cov.TraceTest x0 y0 z0 x1 y1 z1: TraceSegment / TraceTrees / TraceTreeInstances along a segment (log)
static FAutoConsoleCommandWithWorldAndArgs GBrCovTraceTest(TEXT("br.cov.TraceTest"), TEXT("br.cov.TraceTest x0 y0 z0 x1 y1 z1: coverage traces along a segment (log)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || A.Num() < 6)
		{
			return;
		}
		const FVector P0(FCString::Atod(*A[0]), FCString::Atod(*A[1]), FCString::Atod(*A[2])), P1(FCString::Atod(*A[3]), FCString::Atod(*A[4]), FCString::Atod(*A[5]));
		FHitResult H;
		const bool bSeg = S->TraceSegment(P0, P1, H);
		UE_LOG(LogBRCovTree, Display, TEXT("BRCOV trace test: segment %s -> comp %s item %d at %s (%.1f cm) | %s"), bSeg ? TEXT("HIT") : TEXT("miss"),
		       bSeg ? *GetNameSafe(H.GetComponent()) : TEXT("-"), H.Item, *FVector(H.ImpactPoint).ToString(), H.Distance, *S->DebugTraceTrees(P0, P1));
	}));

FString UBRCoverageSubsystem::DebugTraceTrees(const FVector& From, const FVector& To) const
{
	FString R;
	const FVector Dir = (To - From).GetSafeNormal();
	const double Len = (To - From).Size();
	for (const TSharedPtr<FCovTree>& Tp : Trees)
	{
		const FCovTree* T = Tp.Get();
		if (!T || T->bDead || !T->bConverted)
		{
			continue;
		}
		const FTransform Xf = T->Comp.IsValid() ? T->Comp->GetComponentTransform() : FTransform::Identity;
		const bool bBox = T->Snap.IsValid() && (T->Snap->Bounds.TransformBy(Xf).ExpandBy(5.0).IsInsideOrOn(From) ||
		                                       [&]() { FVector Hp, Hn; float Ht; return FMath::LineExtentBoxIntersection(T->Snap->Bounds.TransformBy(Xf).ExpandBy(5.0), From, To, FVector::ZeroVector, Hp, Hn, Ht); }());
		double Tm = -1.0;
		int32 Tid = INDEX_NONE, Pp = INDEX_NONE;
		if (T->Snap.IsValid() && T->Snap->Tree.IsValid())
		{
			const FVector3d Ol(Xf.InverseTransformPosition(From));
			const FVector3d Dl = FVector3d(Xf.InverseTransformVectorNoScale(Dir)).GetSafeNormal();
			UE::Geometry::IMeshSpatial::FQueryOptions Q(Len);
			double Tq = 0;
			if (T->Snap->Tree->FindNearestHitTriangle(FRay3d(Ol, Dl), Tq, Tid, Q))
			{
				Tm = Tq;
				Pp = T->Snap->PartOfTri.IsValidIndex(Tid) ? T->Snap->PartOfTri[Tid] : -2;
			}
		}
		FBox Tb(ForceInit);
		int32 Nt = 0;
		bool bStampOk = false;
		if (T->Snap.IsValid())
		{
			for (const int32 X : T->Snap->Mesh.TriangleIndicesItr())
			{
				if (T->Snap->PartOfTri.IsValidIndex(X) && T->Snap->PartOfTri[X] == 0)
				{
					FVector3d A, B, C;
					T->Snap->Mesh.GetTriVertices(X, A, B, C);
					Tb += FVector(A);
					++Nt;
				}
			}
			bStampOk = T->Snap->Tree.IsValid() && T->Snap->Tree->IsValid(false);
			// brute force over the trunk triangles (the AABB tree bypassed)
			const FVector3d Ol(Xf.InverseTransformPosition(From));
			const FVector3d Dl = FVector3d(Xf.InverseTransformVectorNoScale(Dir)).GetSafeNormal();
			double Bf = -1.0;
			for (const int32 X : T->Snap->Mesh.TriangleIndicesItr())
			{
				FVector3d A, B, C;
				T->Snap->Mesh.GetTriVertices(X, A, B, C);
				UE::Geometry::FIntrRay3Triangle3d Ir(FRay3d(Ol, Dl), UE::Geometry::FTriangle3d(A, B, C));
				if (Ir.Find() && Ir.RayParameter <= Len && (Bf < 0 || Ir.RayParameter < Bf))
				{
					Bf = Ir.RayParameter;
				}
			}
			R += FString::Printf(TEXT("brute %.1f cm, "), Bf);
		}
		R += FString::Printf(TEXT("[%s free %d comp %d snap %d box %d hit %.1f cm tri %d part %d | stamp ok %d | trunk %d tris %s | ray local %s dir %s] "), *T->Name, T->bFree ? 1 : 0,
		                     T->Comp.IsValid() ? 1 : 0, T->Snap.IsValid() ? 1 : 0, bBox ? 1 : 0, Tm, Tid, Pp, bStampOk ? 1 : 0, Nt, *Tb.ToString(),
		                     *Xf.InverseTransformPosition(From).ToString(), *Xf.InverseTransformVectorNoScale(Dir).ToString());
	}
	return R;
}
