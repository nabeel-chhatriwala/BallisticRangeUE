// BRHostileItems.cpp — W13 HOSTILE: what mission people hold, and what they drop.
//  - Weapons (pistol = P17, rifle = AR-15, sniper = M700 + its scope) are assembled from the player's gun assets the same way
//    Weapon/BRViewmodelComponent.cpp builds a gun (Config/BRData/Guns/<id>.json + the gun table: mesh folder, part pivots,
//    scope mount; legacy Nanite imports when present = the third-person twins, else the hero meshes), re-rooted at the grip.
//  - Props (phone, long-lens camera, radio, wallet, tool) are procedural meshes (boxes / cylinders in cm, PBR colours).
//  - The held item is a scene root attached to hand_r in the HAND FRAME (fingers, index side, palm normal from the knuckles:
//    the frame the pose layer turns the hand with), or at the waistband / on the sling / hidden.
//  - A dropped item is the spawnable br_held_<item> (Spawnables/campaign/held.json): generator "br_held" builds ONE
//    dynamic mesh of the same parts, physics on, so the generic destruction pipeline breaks it like any spawnable
//    (UBRDestructionSubsystem adopts a generator's own dynamic mesh: recursive, standing requirement).
#include "Human/BRHostileTypes.h"

#include "Human/BRHumanTarget.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRHumanAnim.h"
#include "Human/BRBodyPhysComponent.h"
#include "Data/BRBehaviour.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Weapon/BRWeaponTypes.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Engine/Texture.h"
#include "Modules/ModuleManager.h"
#include "Misc/PackageName.h"
#include "HAL/IConsoleManager.h"
#include "StaticMeshResources.h"
#include "Destruction/BRDestructionSubsystem.h"

using UE::Geometry::FDynamicMesh3;
using UE::Geometry::FIndex3i;

namespace BRHostileItemsLocal
{
	const TCHAR* GPbr = TEXT("/Game/Range/Materials/M_BR_PBR.M_BR_PBR");

	TArray<UStaticMesh*> MeshesIn(const FString& Dir)
	{
		static TMap<FString, TArray<FAssetData>> GCache;
		TArray<UStaticMesh*> Out;
		if (Dir.IsEmpty())
		{
			return Out;
		}
		TArray<FAssetData>* Hit = GCache.Find(Dir);
		if (!Hit)
		{
			FAssetRegistryModule& Arm = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
			FARFilter Filter;
			Filter.PackagePaths.Add(FName(*Dir));
			Filter.ClassPaths.Add(UStaticMesh::StaticClass()->GetClassPathName());
			Filter.bIncludeOnlyOnDiskAssets = true;
			TArray<FAssetData> Assets;
			Arm.Get().GetAssets(Filter, Assets);
			if (Assets.Num() == 0)
			{
				Arm.Get().ScanPathsSynchronous({ Dir }, false);
				Arm.Get().GetAssets(Filter, Assets);
			}
			Hit = &GCache.Add(Dir, Assets);
		}
		for (const FAssetData& A : *Hit)
		{
			if (UStaticMesh* M = Cast<UStaticMesh>(A.GetAsset()))
			{
				Out.Add(M);
			}
		}
		return Out;
	}

	UMaterialInterface* GunMaterial(UMaterialInterface* Source)
	{
		static TMap<FString, TWeakObjectPtr<UMaterialInterface>> GCache;
		if (!Source)
		{
			return nullptr;
		}
		const FString Key = Source->GetName();
		if (const TWeakObjectPtr<UMaterialInterface>* F = GCache.Find(Key))
		{
			return F->IsValid() ? F->Get() : Source;
		}
		const FString Path = FString::Printf(TEXT("/Game/BRWeapons/Materials/MI_Gun_%s.MI_Gun_%s"), *Key, *Key);
		UMaterialInterface* Mi = FPackageName::DoesPackageExist(FString::Printf(TEXT("/Game/BRWeapons/Materials/MI_Gun_%s"), *Key)) ? LoadObject<UMaterialInterface>(nullptr, *Path) : nullptr;
		GCache.Add(Key, Mi);
		return Mi ? Mi : Source;
	}

	/** One part of an assembled gun: mesh + transform in ITEM space (origin = the grip, X = bore, Z = up). */
	struct FPart
	{
		UStaticMesh* Mesh = nullptr;
		FTransform Xf;
	};
	/** Parts of a gun re-rooted at its grip; muzzle / butt / bore height in item space. */
	bool GunParts(FName GunId, TArray<FPart>& Out, FVector& OutMuzzle, float& OutStockCm, float& OutBoreUpCm)
	{
		const FBRGunDef* Def = BRWeapon::FindGun(GunId);
		if (!Def)
		{
			return false;
		}
		const FVector Grip = BRWeapon::GunMmToRoot(Def->GripMm);
		const FTransform ItemFromRoot(-Grip);
		// the third-person twins use the legacy Nanite imports when they exist; else the hero meshes
		FString Dir = Def->MeshDir;
		TArray<UStaticMesh*> Meshes = MeshesIn(Dir);
		if (Meshes.Num() == 0)
		{
			const FString Folder = FPaths::GetCleanFilename(FPaths::GetPath(Def->MeshDir)).ToLower();
			Meshes = MeshesIn(FString::Printf(TEXT("/Game/BRWeapons/Hero/%s/StaticMeshes"), *Folder));
		}
		const FRotator PartRot(0.0, 90.0, 0.0);   // glTF node transforms baked as (x, z, y)*100: identity placement = yaw +90
		for (UStaticMesh* M : Meshes)
		{
			const FString Name = M->GetName();
			if (Def->SkipMeshes.Contains(Name))
			{
				continue;
			}
			FTransform Rel(PartRot, FVector::ZeroVector);
			for (const FBRPartGroup& G : Def->StaticPoses)
			{
				if (G.Meshes.Contains(Name))
				{
					const FVector Pv = BRWeapon::GunMmToRoot(G.PivotMm);
					Rel = FTransform(PartRot, -Pv) * FTransform(G.Rotation, Pv);
					break;
				}
			}
			Out.Add({ M, Rel * ItemFromRoot });
		}
		if (!Def->ScopeDir.IsEmpty())
		{
			const FTransform ScopeRel(BRWeapon::GunMmToRoot(Def->ScopeMountMm));
			for (UStaticMesh* M : MeshesIn(Def->ScopeDir))
			{
				if (!Def->ScopeSkip.Contains(M->GetName()))
				{
					Out.Add({ M, FTransform(PartRot) * ScopeRel * ItemFromRoot });
				}
			}
		}
		OutMuzzle = BRWeapon::GunMmToRoot(Def->MuzzleMm) - Grip;
		// butt: the rearmost point of the parts (item space); bore height = the muzzle's
		float MinX = 0.f;
		for (const FPart& P : Out)
		{
			const FBox B = P.Mesh->GetBoundingBox().TransformBy(P.Xf);
			MinX = FMath::Min(MinX, static_cast<float>(B.Min.X));
		}
		OutStockCm = -MinX;
		OutBoreUpCm = static_cast<float>(OutMuzzle.Z);
		return Out.Num() > 0;
	}

	// ── procedural props: boxes / cylinders appended into one dynamic mesh (cm, item space, flat normals per face) ──
	struct FProp
	{
		FDynamicMesh3 Mesh;
		TArray<FLinearColor> Colors;      // per material id
		TArray<float> Rough, Metal;
		FVector Muzzle = FVector::ZeroVector;
		void Begin()
		{
			Mesh.Clear();
			Mesh.EnableAttributes();
			Mesh.Attributes()->EnableMaterialID();
			Mesh.Attributes()->SetNumUVLayers(1);
		}
		int32 Mat(const FLinearColor& C, float R, float M)
		{
			Colors.Add(C);
			Rough.Add(R);
			Metal.Add(M);
			return Colors.Num() - 1;
		}
		void Tri(const FVector& A, const FVector& B, const FVector& C, const FVector& N, int32 MatId)
		{
			const int32 Va = Mesh.AppendVertex(A), Vb = Mesh.AppendVertex(B), Vc = Mesh.AppendVertex(C);
			const int32 T = Mesh.AppendTriangle(FIndex3i(Va, Vb, Vc));
			if (T < 0) return;
			UE::Geometry::FDynamicMeshNormalOverlay* No = Mesh.Attributes()->PrimaryNormals();
			const FVector3f Nf(N);
			const int32 Na = No->AppendElement(Nf), Nb = No->AppendElement(Nf), Nc = No->AppendElement(Nf);
			No->SetParentVertex(Na, Va); No->SetParentVertex(Nb, Vb); No->SetParentVertex(Nc, Vc);
			No->SetTriangle(T, FIndex3i(Na, Nb, Nc));
			UE::Geometry::FDynamicMeshUVOverlay* Uv = Mesh.Attributes()->GetUVLayer(0);
			const int32 Ua = Uv->AppendElement(FVector2f(A.X * 0.05, A.Y * 0.05 + A.Z * 0.05)), Ub = Uv->AppendElement(FVector2f(B.X * 0.05, B.Y * 0.05 + B.Z * 0.05)),
			            Uc = Uv->AppendElement(FVector2f(C.X * 0.05, C.Y * 0.05 + C.Z * 0.05));
			Uv->SetParentVertex(Ua, Va); Uv->SetParentVertex(Ub, Vb); Uv->SetParentVertex(Uc, Vc);
			Uv->SetTriangle(T, FIndex3i(Ua, Ub, Uc));
			Mesh.Attributes()->GetMaterialID()->SetValue(T, MatId);
		}
		/** Box: centre, half extents along the frame axes (X, Y, Z) rotated by Q. Outward winding found by test. */
		void Box(const FVector& C, const FVector& H, const FQuat& Q, int32 MatId)
		{
			static const int32 F[6][4] = { { 0, 1, 3, 2 }, { 4, 6, 7, 5 }, { 0, 4, 5, 1 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 5, 7, 3 } };
			FVector P[8];
			for (int32 i = 0; i < 8; ++i)
			{
				const FVector L((i & 4) ? H.X : -H.X, (i & 2) ? H.Y : -H.Y, (i & 1) ? H.Z : -H.Z);
				P[i] = C + Q.RotateVector(L);
			}
			for (const auto& Fc : F)
			{
				const FVector A = P[Fc[0]], B = P[Fc[1]], Cc = P[Fc[2]], D = P[Fc[3]];
				const FVector Mid = (A + B + Cc + D) * 0.25;
				FVector N = FVector::CrossProduct(B - A, Cc - A).GetSafeNormal();
				const bool bOut = FVector::DotProduct(N, Mid - C) > 0.0;
				if (!bOut) N = -N;
				// UE renders counter-clockwise-from-outside as back faces: wind so that the cross product of the triangle
				// (in UE's left-handed convention) matches the outward normal
				if (bOut) { Tri(A, Cc, B, N, MatId); Tri(A, D, Cc, N, MatId); }
				else { Tri(A, B, Cc, N, MatId); Tri(A, Cc, D, N, MatId); }
			}
		}
		/** Cylinder along axis Ax (unit) from C - Ax*L/2 to C + Ax*L/2. */
		void Cyl(const FVector& C, const FVector& Ax, float R, float L, int32 Segs, int32 MatId, int32 CapMat = -1)
		{
			const FVector A = Ax.GetSafeNormal();
			FVector U = FVector::CrossProduct(A, FMath::Abs(A.Z) < 0.9 ? FVector::UpVector : FVector::ForwardVector).GetSafeNormal();
			const FVector V = FVector::CrossProduct(A, U).GetSafeNormal();
			const FVector P0 = C - A * (L * 0.5), P1 = C + A * (L * 0.5);
			for (int32 i = 0; i < Segs; ++i)
			{
				const float A0 = 2.f * PI * i / Segs, A1 = 2.f * PI * (i + 1) / Segs;
				const FVector D0 = U * FMath::Cos(A0) + V * FMath::Sin(A0), D1 = U * FMath::Cos(A1) + V * FMath::Sin(A1);
				const FVector Nm = (D0 + D1).GetSafeNormal();
				const FVector Q0 = P0 + D0 * R, Q1 = P0 + D1 * R, Q2 = P1 + D1 * R, Q3 = P1 + D0 * R;
				Quad(Q0, Q1, Q2, Q3, Nm, MatId);
				const int32 Cm = CapMat >= 0 ? CapMat : MatId;
				TriOut(P1, P1 + D0 * R, P1 + D1 * R, A, Cm);
				TriOut(P0, P0 + D1 * R, P0 + D0 * R, -A, Cm);
			}
		}
		void Quad(const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& N, int32 MatId)
		{
			TriOut(A, B, C, N, MatId);
			TriOut(A, C, D, N, MatId);
		}
		/** A triangle wound to face N. */
		void TriOut(const FVector& A, const FVector& B, const FVector& C, const FVector& N, int32 MatId)
		{
			const FVector Cr = FVector::CrossProduct(B - A, C - A);
			if (FVector::DotProduct(Cr, N) > 0.0) Tri(A, C, B, N, MatId);
			else Tri(A, B, C, N, MatId);
		}
	};

	/** Builds a prop (item space: the hand grips the origin; see the attach frames in HandGripTransform). */
	bool BuildProp(FName Item, FProp& P)
	{
		P.Begin();
		const FQuat I = FQuat::Identity;
		if (Item == TEXT("phone"))
		{
			// held along the fingers (X), screen facing the palm side (+Z)
			const int32 Body = P.Mat(FLinearColor(0.02f, 0.02f, 0.025f), 0.35f, 0.f);
			const int32 Glass = P.Mat(FLinearColor(0.01f, 0.012f, 0.02f), 0.05f, 0.f);
			const int32 Rim = P.Mat(FLinearColor(0.25f, 0.25f, 0.27f), 0.3f, 1.f);
			P.Box(FVector(0, 0, 0), FVector(7.4, 3.6, 0.38), I, Body);
			P.Box(FVector(0, 0, 0.40), FVector(7.0, 3.3, 0.04), I, Glass);
			P.Box(FVector(0, 0, 0), FVector(7.45, 3.65, 0.2), I, Rim);
			P.Box(FVector(5.6, 1.9, -0.5), FVector(0.9, 0.9, 0.15), I, Glass);   // camera bump
		}
		else if (Item == TEXT("radio"))
		{
			const int32 Body = P.Mat(FLinearColor(0.015f, 0.015f, 0.015f), 0.6f, 0.f);
			const int32 Grey = P.Mat(FLinearColor(0.08f, 0.08f, 0.085f), 0.5f, 0.f);
			P.Box(FVector(0, 0, 0), FVector(6.2, 2.9, 1.8), I, Body);
			P.Box(FVector(1.5, 0, 1.85), FVector(2.5, 2.2, 0.1), I, Grey);            // speaker grille
			P.Cyl(FVector(6.2 + 8.0, -1.6, 0), FVector(1, 0, 0), 0.45f, 16.f, 8, Body);   // antenna
			P.Cyl(FVector(6.6, 1.5, 0), FVector(1, 0, 0), 0.7f, 1.2f, 10, Grey);       // knob
		}
		else if (Item == TEXT("wallet"))
		{
			const int32 Leather = P.Mat(FLinearColor(0.06f, 0.025f, 0.012f), 0.7f, 0.f);
			P.Box(FVector(0, 0, 0), FVector(5.5, 4.5, 0.9), I, Leather);
		}
		else if (Item == TEXT("camera_long"))
		{
			// DSLR + a long telephoto: the grip (origin) on the body's right side, lens along +X; body to the left (-Y). A big
			// light-grey lens barrel with a hood: at 350 m through a scope it reads as a short, FAT, pale tube held at the face,
			// not a rifle (no stock, no thin barrel); its front glass element glints in the sun
			const int32 Body = P.Mat(FLinearColor(0.02f, 0.02f, 0.02f), 0.45f, 0.f);
			const int32 Lens = P.Mat(FLinearColor(0.62f, 0.62f, 0.60f), 0.35f, 0.f);   // a pale telephoto barrel
			const int32 Black = P.Mat(FLinearColor(0.01f, 0.01f, 0.01f), 0.6f, 0.f);
			const int32 Glass = P.Mat(FLinearColor(0.20f, 0.25f, 0.35f), 0.02f, 1.f);   // glint: mirror-smooth coated glass
			P.Box(FVector(0, -7.0, 1.0), FVector(4.2, 7.0, 5.0), I, Body);              // camera body
			P.Box(FVector(0, 0.2, 0), FVector(3.6, 1.6, 4.6), I, Body);                  // handgrip
			P.Box(FVector(-1.0, -7.0, 6.8), FVector(2.5, 3.2, 1.6), I, Body);           // prism hump
			P.Cyl(FVector(4.2 + 3.0, -7.0, 1.0), FVector(1, 0, 0), 3.8f, 6.f, 20, Black);   // mount
			P.Cyl(FVector(4.2 + 6.0 + 14.0, -7.0, 1.0), FVector(1, 0, 0), 5.0f, 28.f, 24, Lens);   // barrel
			P.Cyl(FVector(4.2 + 34.0 + 3.5, -7.0, 1.0), FVector(1, 0, 0), 6.0f, 7.f, 24, Black);   // hood
			P.Cyl(FVector(4.2 + 34.0 + 0.4, -7.0, 1.0), FVector(1, 0, 0), 5.4f, 0.6f, 24, Glass, Glass);   // front element
			P.Box(FVector(4.2 + 14.0, -7.0, -5.6), FVector(2.0, 1.6, 1.2), I, Black);   // tripod foot
		}
		else if (Item == TEXT("tool"))
		{
			// a long-handled spade held upright: the fist round the handle (origin), the handle along +X (up), the blade at -X
			const int32 Wood = P.Mat(FLinearColor(0.35f, 0.21f, 0.09f), 0.7f, 0.f);
			const int32 Steel = P.Mat(FLinearColor(0.18f, 0.18f, 0.19f), 0.45f, 1.f);
			P.Cyl(FVector(-20.0, 0, 0), FVector(1, 0, 0), 1.7f, 110.f, 10, Wood);
			P.Box(FVector(35.0 + 3.0, 0, 0), FVector(1.5, 7.0, 1.6), I, Wood);          // D-grip bar
			P.Box(FVector(-75.0 - 14.0, 0, 0), FVector(14.0, 11.0, 0.35), I, Steel);   // blade
			P.Cyl(FVector(-75.0 + 2.0, 0, 0), FVector(1, 0, 0), 2.2f, 8.f, 10, Steel);  // socket
		}
		else
		{
			return false;
		}
		return P.Mesh.TriangleCount() > 0;
	}

	TArray<UMaterialInterface*> PropMaterials(const FProp& P, UObject* Outer)
	{
		TArray<UMaterialInterface*> Out;
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, GPbr);
		for (int32 i = 0; i < P.Colors.Num(); ++i)
		{
			if (!Base)
			{
				Out.Add(nullptr);
				continue;
			}
			UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, Outer);
			// M_BR_PBR = BaseColorTex x BaseTint (the default texture is the shed posts' albedo): a white texture + the tint
			static TWeakObjectPtr<UTexture> GWhite;
			if (!GWhite.IsValid()) GWhite = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
			if (GWhite.IsValid()) Mid->SetTextureParameterValue(TEXT("BaseColorTex"), GWhite.Get());
			Mid->SetVectorParameterValue(TEXT("BaseTint"), P.Colors[i]);
			Mid->SetVectorParameterValue(TEXT("BaseColor"), P.Colors[i]);
			Mid->SetScalarParameterValue(TEXT("Roughness"), P.Rough[i]);
			Mid->SetScalarParameterValue(TEXT("Metallic"), P.Metal[i]);
			Out.Add(Mid);
		}
		return Out;
	}

	/** Render data of a static mesh appended into Out (Xf applied), material ids offset by MatBase. */
	int32 AppendStaticMesh(UStaticMesh* Mesh, const FTransform& Xf, int32 MatBase, int32 MaxTris, FDynamicMesh3& Out)
	{
		const FStaticMeshRenderData* RD = Mesh ? Mesh->GetRenderData() : nullptr;
		if (!RD || RD->LODResources.Num() == 0)
		{
			return 0;
		}
		int32 Lod = 0;
		while (Lod + 1 < RD->LODResources.Num() && RD->LODResources[Lod].GetNumTriangles() > MaxTris)
		{
			++Lod;
		}
		const FStaticMeshLODResources& L = RD->LODResources[Lod];
		const FPositionVertexBuffer& Pos = L.VertexBuffers.PositionVertexBuffer;
		const FStaticMeshVertexBuffer& Vb = L.VertexBuffers.StaticMeshVertexBuffer;
		if (!Pos.GetVertexData() || Pos.GetNumVertices() == 0 || L.IndexBuffer.GetIndexDataSize() == 0 || !Vb.GetTangentData())
		{
			return 0;   // CPU copies discarded (cooked)
		}
		const FIndexArrayView Idx = L.IndexBuffer.GetArrayView();
		UE::Geometry::FDynamicMeshNormalOverlay* No = Out.Attributes()->PrimaryNormals();
		UE::Geometry::FDynamicMeshUVOverlay* Uv = Out.Attributes()->GetUVLayer(0);
		UE::Geometry::FDynamicMeshMaterialAttribute* MatId = Out.Attributes()->GetMaterialID();
		const int32 NV = Pos.GetNumVertices();
		TArray<int32> Vid, Nid, Uid;
		Vid.SetNumUninitialized(NV);
		Nid.SetNumUninitialized(NV);
		Uid.SetNumUninitialized(NV);
		TMap<FVector3f, int32> Weld;
		for (int32 i = 0; i < NV; ++i)
		{
			const FVector3f P = Pos.VertexPosition(i);
			if (const int32* F = Weld.Find(P))
			{
				Vid[i] = *F;
			}
			else
			{
				Vid[i] = Out.AppendVertex(Xf.TransformPosition(FVector(P)));
				Weld.Add(P, Vid[i]);
			}
			const FVector4f Tz = Vb.VertexTangentZ(i);
			Nid[i] = No->AppendElement(FVector3f(Xf.TransformVectorNoScale(FVector(Tz.X, Tz.Y, Tz.Z)).GetSafeNormal()));
			No->SetParentVertex(Nid[i], Vid[i]);
			Uid[i] = Uv->AppendElement(Vb.GetVertexUV(i, 0));
			Uv->SetParentVertex(Uid[i], Vid[i]);
		}
		int32 N = 0;
		for (const FStaticMeshSection& S : L.Sections)
		{
			for (uint32 t = 0; t < S.NumTriangles; ++t)
			{
				const int32 R0 = Idx[S.FirstIndex + t * 3], R1 = Idx[S.FirstIndex + t * 3 + 1], R2 = Idx[S.FirstIndex + t * 3 + 2];
				FIndex3i Tv(Vid[R0], Vid[R1], Vid[R2]);
				if (Tv.A == Tv.B || Tv.B == Tv.C || Tv.A == Tv.C) continue;
				int32 Tid = Out.AppendTriangle(Tv);
				if (Tid < 0)
				{
					// non-manifold / duplicate: own vertices (the overlays keep their elements' parents: give new ones too)
					Tv = FIndex3i(Out.AppendVertex(Out.GetVertex(Tv.A)), Out.AppendVertex(Out.GetVertex(Tv.B)), Out.AppendVertex(Out.GetVertex(Tv.C)));
					Tid = Out.AppendTriangle(Tv);
					if (Tid < 0) continue;
					FIndex3i Ne(No->AppendElement(No->GetElement(Nid[R0])), No->AppendElement(No->GetElement(Nid[R1])), No->AppendElement(No->GetElement(Nid[R2])));
					FIndex3i Ue(Uv->AppendElement(Uv->GetElement(Uid[R0])), Uv->AppendElement(Uv->GetElement(Uid[R1])), Uv->AppendElement(Uv->GetElement(Uid[R2])));
					No->SetParentVertex(Ne.A, Tv.A); No->SetParentVertex(Ne.B, Tv.B); No->SetParentVertex(Ne.C, Tv.C);
					Uv->SetParentVertex(Ue.A, Tv.A); Uv->SetParentVertex(Ue.B, Tv.B); Uv->SetParentVertex(Ue.C, Tv.C);
					No->SetTriangle(Tid, Ne);
					Uv->SetTriangle(Tid, Ue);
				}
				else
				{
					No->SetTriangle(Tid, FIndex3i(Nid[R0], Nid[R1], Nid[R2]));
					Uv->SetTriangle(Tid, FIndex3i(Uid[R0], Uid[R1], Uid[R2]));
				}
				MatId->SetValue(Tid, MatBase + S.MaterialIndex);
				++N;
			}
		}
		return N;
	}

	/** Cached dropped-item mesh (item space) + its materials. */
	struct FDropMesh
	{
		FDynamicMesh3 Mesh;
		TArray<TWeakObjectPtr<UMaterialInterface>> Mats;   // gun materials (assets)
		bool bProp = false;
		FProp Prop;
	};
	TMap<FName, TSharedPtr<FDropMesh>> GDrop;

	TSharedPtr<FDropMesh> DropMesh(FName Item)
	{
		if (const TSharedPtr<FDropMesh>* F = GDrop.Find(Item))
		{
			return *F;
		}
		TSharedPtr<FDropMesh> D = MakeShared<FDropMesh>();
		const FBRHostileCfg::FItem* It = BRHostileCfg().Item(Item);
		if (It && It->Kind == TEXT("weapon"))
		{
			TArray<FPart> Parts;
			FVector Mz;
			float Stock = 0.f, Bore = 0.f;
			if (!GunParts(It->Gun, Parts, Mz, Stock, Bore))
			{
				return nullptr;
			}
			D->Mesh.EnableAttributes();
			D->Mesh.Attributes()->EnableMaterialID();
			D->Mesh.Attributes()->SetNumUVLayers(1);
			int32 Tris = 0;
			for (const FPart& P : Parts)
			{
				const int32 Base = D->Mats.Num();
				for (int32 m = 0; m < P.Mesh->GetStaticMaterials().Num(); ++m)
				{
					D->Mats.Add(GunMaterial(P.Mesh->GetMaterial(m)));
				}
				Tris += AppendStaticMesh(P.Mesh, P.Xf, Base, 2500, D->Mesh);
			}
			UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE drop mesh %s: %d parts, %d tris, %d materials"), *Item.ToString(), Parts.Num(), Tris, D->Mats.Num());
			if (Tris == 0)
			{
				return nullptr;
			}
		}
		else
		{
			D->bProp = true;
			if (!BuildProp(Item, D->Prop))
			{
				return nullptr;
			}
			D->Mesh = D->Prop.Mesh;
		}
		GDrop.Add(Item, D);
		return D;
	}

	// the dropped-item generator (Spawnables/campaign/held.json: "shape": {"type": "generator", "name": "br_held", "item": "pistol"})
	bool GenHeld(UWorld* World, const TSharedPtr<FJsonObject>& Shape, int32 /*Seed*/, FBRGenerated& Out)
	{
		const FName Item(*BRData::Str(Shape, TEXT("item"), TEXT("pistol")));
		const TSharedPtr<FDropMesh> D = DropMesh(Item);
		if (!D.IsValid())
		{
			return false;
		}
		Out.Mesh = D->Mesh;
		if (D->bProp)
		{
			for (UMaterialInterface* M : PropMaterials(D->Prop, World))
			{
				Out.Materials.Add(M);
			}
		}
		else
		{
			for (const TWeakObjectPtr<UMaterialInterface>& M : D->Mats)
			{
				Out.Materials.Add(M.Get());
			}
		}
		const UE::Geometry::FAxisAlignedBox3d B = Out.Mesh.GetBounds();
		Out.VolumeCm3 = static_cast<float>(B.Volume() * 0.35);
		return true;
	}
	BR_REGISTER_GENERATOR("br_held", GenHeld);
}

// ─── item kinds ─────────────────────────────────────────────────────────────────────────────────────────────────────
uint8 BRHeld::KindOf(FName Item)
{
	if (Item == TEXT("pistol")) return Pistol;
	if (Item == TEXT("rifle")) return Rifle;
	if (Item == TEXT("sniper")) return Sniper;
	if (Item == TEXT("phone")) return Phone;
	if (Item == TEXT("camera_long")) return Camera;
	if (Item == TEXT("radio")) return Radio;
	if (Item == TEXT("wallet")) return Wallet;
	if (Item == TEXT("tool")) return Tool;
	if (Item == TEXT("charge")) return Charge;
	return None;
}

bool BRHeld::IsWeapon(FName Item)
{
	const uint8 K = KindOf(Item);
	return K == Pistol || K == Rifle || K == Sniper || K == Charge;
}

// ─── the held item ──────────────────────────────────────────────────────────────────────────────────────────────────
USceneComponent* BRHostileItems::BuildHeld(ABRHumanTarget* Human, FName Item, FVector& OutMuzzleLocal, float& OutStockCm, float& OutBoreUpCm)
{
	using namespace BRHostileItemsLocal;
	if (!Human || Item.IsNone())
	{
		return nullptr;
	}
	const FBRHostileCfg::FItem* It = BRHostileCfg().Item(Item);
	USceneComponent* Root = NewObject<USceneComponent>(Human, MakeUniqueObjectName(Human, USceneComponent::StaticClass(), FName(*FString::Printf(TEXT("BRHeld_%s"), *Item.ToString()))));
	Root->SetMobility(EComponentMobility::Movable);
	Root->SetupAttachment(Human->GetBody() ? static_cast<USceneComponent*>(Human->GetBody()) : Human->GetRootComponent());
	Root->RegisterComponent();
	OutMuzzleLocal = FVector(20, 0, 3);
	OutStockCm = 0.f;
	OutBoreUpCm = 3.f;
	int32 N = 0;
	if (It && It->Kind == TEXT("weapon"))
	{
		TArray<FPart> Parts;
		if (GunParts(It->Gun, Parts, OutMuzzleLocal, OutStockCm, OutBoreUpCm))
		{
			for (const FPart& P : Parts)
			{
				UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Human, MakeUniqueObjectName(Human, UStaticMeshComponent::StaticClass(), FName(*FString::Printf(TEXT("BRHeldPart_%s"), *P.Mesh->GetName()))));
				C->SetupAttachment(Root);
				C->SetRelativeTransform(P.Xf);
				C->SetStaticMesh(P.Mesh);
				C->SetMobility(EComponentMobility::Movable);
				C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				C->SetGenerateOverlapEvents(false);
				C->SetCastShadow(true);
				C->bCastDynamicShadow = true;
				C->bReceivesDecals = false;
				C->bAffectDistanceFieldLighting = false;
				for (int32 m = 0; m < P.Mesh->GetStaticMaterials().Num(); ++m)
				{
					if (UMaterialInterface* M = GunMaterial(P.Mesh->GetMaterial(m)))
					{
						C->SetMaterial(m, M);
					}
				}
				C->RegisterComponent();
				++N;
			}
		}
	}
	else
	{
		const TSharedPtr<FDropMesh> D = DropMesh(Item);
		if (D.IsValid() && D->bProp)
		{
			UDynamicMeshComponent* C = NewObject<UDynamicMeshComponent>(Human, MakeUniqueObjectName(Human, UDynamicMeshComponent::StaticClass(), FName(*FString::Printf(TEXT("BRHeldProp_%s"), *Item.ToString()))));
			C->SetupAttachment(Root);
			FDynamicMesh3 M = D->Mesh;
			C->SetMesh(MoveTemp(M));
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetGenerateOverlapEvents(false);
			C->SetCastShadow(true);
			UBRDestructionSubsystem::SetupDrawPath(C, false);
			const TArray<UMaterialInterface*> Mats = PropMaterials(D->Prop, Human);
			for (int32 i = 0; i < Mats.Num(); ++i)
			{
				C->SetMaterial(i, Mats[i]);
			}
			C->RegisterComponent();
			++N;
		}
	}
	if (N == 0)
	{
		UE_LOG(LogBRHostile, Warning, TEXT("BRHOSTILE %s: no meshes for held item '%s'"), *Human->GetName(), *Item.ToString());
		Root->DestroyComponent();
		return nullptr;
	}
	return Root;
}

/** Hand frame of hand_r in its own bone space (fingers, index side, palm normal), as the pose layer derives it. */
static bool BRHostileHandFrame(const USkeletalMeshComponent* B, FVector& OutFl, FVector& OutAc, FVector& OutN)
{
	if (!B || B->GetBoneIndex(TEXT("hand_r")) == INDEX_NONE || B->GetBoneIndex(TEXT("middle_01_r")) == INDEX_NONE || B->GetBoneIndex(TEXT("index_01_r")) == INDEX_NONE ||
	    B->GetBoneIndex(TEXT("pinky_01_r")) == INDEX_NONE)
	{
		return false;
	}
	const FTransform H = B->GetBoneTransform(B->GetBoneIndex(TEXT("hand_r")));
	const FVector Fl = H.InverseTransformVectorNoScale(B->GetBoneLocation(TEXT("middle_01_r")) - H.GetLocation()).GetSafeNormal();
	FVector Ac = H.InverseTransformVectorNoScale(B->GetBoneLocation(TEXT("index_01_r")) - B->GetBoneLocation(TEXT("pinky_01_r")));
	Ac = (Ac - Fl * FVector::DotProduct(Ac, Fl)).GetSafeNormal();
	FVector N = FVector::CrossProduct(Fl, Ac).GetSafeNormal();
	if (B->GetBoneIndex(TEXT("thumb_01_r")) != INDEX_NONE)
	{
		const FVector Th = H.InverseTransformVectorNoScale(B->GetBoneLocation(TEXT("thumb_01_r")) - H.GetLocation());
		if (FVector::DotProduct(Th, N) < 0.0) N = -N;
	}
	static IConsoleVariable* PalmSign = IConsoleManager::Get().FindConsoleVariable(TEXT("br.human.PalmSign"));
	if (PalmSign && PalmSign->GetFloat() < 0.f) N = -N;
	OutFl = Fl;
	OutAc = Ac;
	OutN = N;
	return !Fl.IsNearlyZero() && !Ac.IsNearlyZero();
}

bool BRHostileItems::HandGripTransform(ABRHumanTarget* Human, FName Item, FTransform& OutRel)
{
	const USkeletalMeshComponent* B = Human ? Human->GetBody() : nullptr;
	FVector Fl, Ac, N;
	if (!BRHostileHandFrame(B, Fl, Ac, N))
	{
		return false;
	}
	// the pose layer turns the hand so that Fl = the item's finger direction and N = its palm direction; the index side then
	// follows from the hand's chirality: Ac = s * (N x Fl) with s fixed per mesh (logged; s must be +1 for a right hand)
	const FBRHostileCfg::FItem* It = BRHostileCfg().Item(Item);
	const FVector G = It ? It->GripCm : FVector(8.5, 1.0, 2.6);
	const float Tilt = FMath::DegreesToRadians(It ? It->TiltDeg : 0.f);
	FVector X, Z, Off;
	const uint8 K = BRHeld::KindOf(Item);
	switch (K)
	{
	case BRHeld::Pistol:
	case BRHeld::Rifle:
	case BRHeld::Sniper:
	case BRHeld::Camera:
		// bore / lens along the fingers raised by the grip angle, top toward the index side; the item's left side in the palm
		X = Fl * FMath::Cos(Tilt) + Ac * FMath::Sin(Tilt);
		Z = -Fl * FMath::Sin(Tilt) + Ac * FMath::Cos(Tilt);
		Off = Fl * G.X + Ac * G.Y + N * G.Z;
		break;
	case BRHeld::Tool:
		// the handle through the fist (index -> pinky line), the blade below the little finger
		X = Ac;
		Z = Fl;
		Off = Fl * G.X + N * G.Z;
		break;
	default:
		// flat items along the fingers, face toward the palm side (phone screen to the face when held up)
		X = Fl;
		Z = N;
		Off = Fl * G.X + N * G.Z;
		break;
	}
	const FVector Y = FVector::CrossProduct(Z, X).GetSafeNormal();   // UE: Y = Z x X
	const FMatrix M(X.GetSafeNormal(), Y, Z.GetSafeNormal(), FVector::ZeroVector);
	OutRel = FTransform(FQuat(M).GetNormalized(), Off);
	static TSet<const void*> GLogged;
	if (!GLogged.Contains(B->GetSkeletalMeshAsset()))
	{
		GLogged.Add(B->GetSkeletalMeshAsset());
		const float Chir = static_cast<float>(FVector::DotProduct(FVector::CrossProduct(N, Fl), Ac));
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE hand frame %s: fingers %s index %s palm %s chirality %+.2f (expected +1 for hand_r)"), *GetNameSafe(B->GetSkeletalMeshAsset()),
		       *Fl.ToCompactString(), *Ac.ToCompactString(), *N.ToCompactString(), Chir);
	}
	return true;
}

AActor* BRHostileItems::SpawnDropped(UWorld* W, FName Item, const FTransform& World, const FVector& Vel)
{
	UBRSpawnSubsystem* S = W ? W->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
	if (!S || Item.IsNone())
	{
		return nullptr;
	}
	FString Info;
	AActor* A = S->Spawn(FName(*FString::Printf(TEXT("br_held_%s"), *Item.ToString())), World, nullptr, false, false, &Info);
	if (!A)
	{
		UE_LOG(LogBRHostile, Warning, TEXT("BRHOSTILE drop %s failed: %s"), *Item.ToString(), *Info);
		return nullptr;
	}
	S->DespawnActor(A, false);   // not a key-H respawn record: it belongs to its person
	if (UPrimitiveComponent* P = Cast<UPrimitiveComponent>(A->GetRootComponent()))
	{
		if (P->IsSimulatingPhysics())
		{
			P->SetPhysicsLinearVelocity(Vel);
			P->SetPhysicsAngularVelocityInDegrees(FVector(FMath::FRandRange(-120.f, 120.f), FMath::FRandRange(-120.f, 120.f), FMath::FRandRange(-60.f, 60.f)));
		}
	}
	return A;
}

// ─── FBRHostileImpl: item lifecycle ─────────────────────────────────────────────────────────────────────────────────
void FBRHostileImpl::EnsureItem()
{
	ABRHumanTarget* H = Human.Get();
	if (!H || !Owner)
	{
		return;
	}
	const FName Item = Owner->GetHeld();
	if (Item.IsNone() || Mount == BRHeld::EMount::Hidden)
	{
		if (ItemRoot.IsValid())
		{
			DestroyItem();
		}
		return;
	}
	if (ItemRoot.IsValid() && ItemBuilt == Item)
	{
		return;
	}
	USkeletalMeshComponent* B = H->GetBody();
	if (Item == TEXT("charge"))
	{
		// a LIVE explosive (BOOM's bet_10lb_pail: a rifle-velocity hit sets it off) carried against the chest: attached,
		// no physics, query-only collision so bullets reach it (DispatchBulletHit -> the explosive behaviour)
		if (!bChargeSpawned && B && B->GetBoneIndex(TEXT("spine_03")) != INDEX_NONE)
		{
			bChargeSpawned = true;
			const FBRHostileCfg::FItem* It = BRHostileCfg().Item(Item);
			const FString SpawnId = It && It->Json.IsValid() ? BRData::Str(It->Json, TEXT("spawn"), TEXT("bet_10lb_pail")) : FString(TEXT("bet_10lb_pail"));
			const FVector Fw = FacingDir();
			const FVector Base = B->GetBoneLocation(TEXT("spine_03")) + Fw * 26.0 - FVector(0, 0, 40.0);
			UBRSpawnSubsystem* S = H->GetWorld() ? H->GetWorld()->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
			FString Info;
			AActor* A = S ? S->Spawn(FName(*SpawnId), FTransform(Fw.Rotation(), Base), nullptr, false, false, &Info) : nullptr;
			if (A)
			{
				S->DespawnActor(A, false);
				if (UPrimitiveComponent* P = Cast<UPrimitiveComponent>(A->GetRootComponent()))
				{
					P->SetSimulatePhysics(false);
					P->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
				}
				A->AttachToComponent(B, FAttachmentTransformRules::KeepWorldTransform, TEXT("spine_03"));
				ChargeActor = A;
				UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s carries a live charge %s (%s)"), *H->GetName(), *A->GetName(), *SpawnId);
			}
			else
			{
				UE_LOG(LogBRHostile, Warning, TEXT("BRHOSTILE %s: charge spawn '%s' failed: %s"), *H->GetName(), *SpawnId, *Info);
			}
		}
		return;
	}
	if (!B || B->GetBoneIndex(TEXT("hand_r")) == INDEX_NONE)
	{
		return;   // the body is not built yet: next tick
	}
	DestroyItem();
	USceneComponent* Root = BRHostileItems::BuildHeld(H, Item, MuzzleLocal, ItemStockCm, ItemBoreUpCm);
	if (!Root)
	{
		Owner->Held = NAME_None;
		return;
	}
	ItemRoot = Root;
	ItemBuilt = Item;
	// where it rides
	const FVector Fw = FacingDir();
	const FVector Up(0, 0, 1);
	const FVector Rt = FVector::CrossProduct(Up, Fw).GetSafeNormal();
	if (Mount == BRHeld::EMount::Hand)
	{
		FTransform Rel;
		if (BRHostileItems::HandGripTransform(H, Item, Rel))
		{
			Root->AttachToComponent(B, FAttachmentTransformRules::KeepRelativeTransform, TEXT("hand_r"));
			Root->SetRelativeTransform(Rel);
		}
	}
	else if (Mount == BRHeld::EMount::Waist)
	{
		// in the waistband at the front of the strong hip: barrel down inside, the grip standing out (training.md 6.4: printing)
		const FVector Hip = B->GetBoneLocation(TEXT("thigh_r"));
		const FVector P = Hip + Up * 13.0 + Fw * 12.0 + Rt * 2.0;
		const FVector X = -Up;
		const FVector Z = -Fw;
		const FVector Y = FVector::CrossProduct(Z, X);
		const FTransform W(FQuat(FMatrix(X, Y, Z, FVector::ZeroVector)), P);
		Root->AttachToComponent(B, FAttachmentTransformRules::KeepRelativeTransform, TEXT("pelvis"));
		Root->SetRelativeTransform(W.GetRelativeTransform(B->GetSocketTransform(TEXT("pelvis"))));
	}
	else if (Mount == BRHeld::EMount::Sling)
	{
		// on a two-point sling across the chest: muzzle down to the left, the grip at the right of the belly
		const FName Sp = B->GetBoneIndex(TEXT("spine_03")) != INDEX_NONE ? FName(TEXT("spine_03")) : FName(TEXT("pelvis"));
		const FVector C = B->GetBoneLocation(Sp);
		const FVector P = C + Fw * 17.0 + Rt * 10.0 - Up * 16.0;
		const FVector X = (-Up * 0.6 - Rt * 0.75 + Fw * 0.05).GetSafeNormal();
		FVector Z = (Fw - X * FVector::DotProduct(Fw, X)).GetSafeNormal();
		const FVector Y = FVector::CrossProduct(Z, X);
		const FTransform W(FQuat(FMatrix(X, Y, Z, FVector::ZeroVector)), P);
		Root->AttachToComponent(B, FAttachmentTransformRules::KeepRelativeTransform, Sp);
		Root->SetRelativeTransform(W.GetRelativeTransform(B->GetSocketTransform(Sp)));
	}
	// the pose layer's grip geometry for this item
	if (UBRHumanAnimInstance* A = Cast<UBRHumanAnimInstance>(B->GetAnimInstance()))
	{
		const FBRHostileCfg& Cf = BRHostileCfg();
		FBRHeldPoseTuning T = Cf.Pose;
		if (const FBRHostileCfg::FItem* It = Cf.Item(Item))
		{
			T.GripCm = It->GripCm;
			T.TiltDeg = It->TiltDeg;
			T.SupportFwdCm = It->SupportFwdCm;
		}
		T.StockCm = ItemStockCm;
		T.BoreUpCm = ItemBoreUpCm;
		A->SetHeldTuning(T);
	}
}

void FBRHostileImpl::DestroyItem()
{
	if (USceneComponent* R = ItemRoot.Get())
	{
		TArray<USceneComponent*> Kids;
		R->GetChildrenComponents(true, Kids);
		for (USceneComponent* K : Kids)
		{
			if (K) K->DestroyComponent();
		}
		R->DestroyComponent();
	}
	ItemRoot = nullptr;
	ItemBuilt = NAME_None;
}

FTransform FBRHostileImpl::MuzzleWorld() const
{
	if (const USceneComponent* R = ItemRoot.Get())
	{
		const FTransform W = R->GetComponentTransform();
		return FTransform(W.GetRotation(), W.TransformPosition(MuzzleLocal));
	}
	const FVector E = EyePos();
	return FTransform(FQuat::Identity, E);
}

void FBRHostileImpl::DropItem(const TCHAR* Why)
{
	ABRHumanTarget* H = Human.Get();
	const FName Item = Owner ? Owner->GetHeld() : NAME_None;
	if (!H || Item.IsNone())
	{
		return;
	}
	if (Item == TEXT("charge"))
	{
		// the carrier lets go: the charge falls, still live
		if (AActor* A = ChargeActor.Get())
		{
			A->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
			if (UPrimitiveComponent* P = Cast<UPrimitiveComponent>(A->GetRootComponent()))
			{
				P->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
				P->SetSimulatePhysics(true);
			}
			Dropped.Add(A);
		}
		ChargeActor = nullptr;
		Mount = BRHeld::EMount::Hidden;
		Owner->Held = NAME_None;
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s drops the charge (%s)"), *H->GetName(), Why);
		return;
	}
	FTransform At;
	FVector Vel = FVector::ZeroVector;
	if (USceneComponent* R = ItemRoot.Get())
	{
		At = R->GetComponentTransform();
		At.SetScale3D(FVector::OneVector);
		// a stand-down: the weapon is lowered and let go a little forward / to the side; a collapse: it falls with the hand
		const FVector Fw = FacingDir();
		Vel = Fw * 60.0 + FVector(0, 0, 40.0);
	}
	else
	{
		// it was hidden / in the waistband: it comes out and falls in front of the feet
		const FVector Fw = FacingDir();
		At = FTransform(FRotator(0.0, H->GetActorRotation().Yaw, 80.0), H->GetActorLocation() + Fw * 35.0 + FVector(0, 0, 90.0));
		Vel = Fw * 50.0;
	}
	DestroyItem();
	Mount = BRHeld::EMount::Hidden;
	AActor* D = BRHostileItems::SpawnDropped(H->GetWorld(), Item, At, Vel);
	if (D)
	{
		Dropped.Add(D);
	}
	Owner->Held = NAME_None;   // (Weapon / Prop keep what the person carried: an armed role stays an armed role)
	UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s drops %s (%s) -> %s at %s"), *H->GetName(), *Item.ToString(), Why, D ? *D->GetName() : TEXT("NOTHING"), *At.GetLocation().ToCompactString());
}

FVector FBRHostileImpl::FacingDir() const
{
	// the body's anatomical forward (BODYPHYS's frame check; the UE5-mannequin meshes face +Y in component space): the brain's
	// facing yaw is 0 until its setup ran, which turned waistband / sling mounts made in the first ticks backwards
	const ABRHumanTarget* H = Human.Get();
	const USkeletalMeshComponent* B = H ? H->GetBody() : nullptr;
	if (!B)
	{
		return FVector::ForwardVector;
	}
	FVector Fcs(0.0, 1.0, 0.0);
	if (const UBRBodyPhysComponent* Bp = H->FindComponentByClass<UBRBodyPhysComponent>())
	{
		if (Bp->IsReady()) Fcs = Bp->GetForwardCS();
	}
	const FVector F = B->GetComponentTransform().TransformVectorNoScale(Fcs).GetSafeNormal2D();
	return F.IsNearlyZero() ? FVector::ForwardVector : F;
}
