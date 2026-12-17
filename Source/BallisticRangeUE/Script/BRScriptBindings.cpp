// BRScriptBindings (ASK) — the `br` Lua API and object methods. Documented for script authors (and Claude) in
// Source/BallisticRangeUE/Ask/ASK_GUIDE.md. Units: positions cm (UE world), velocities cm/s, masses kg, time s.
//
// Error discipline: a binding validates its arguments with luaL_* BEFORE it builds C++ objects with destructors
// (luaL_error longjmps), and every binding runs inside UBRScriptSubsystem::Protected (pcall + budget).
#include "Boom/BRBoomSubsystem.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Destruction/BRDestructionFx.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"   // W12 SWEEP
#include "HAL/PlatformTime.h"
#include "Human/BRBodyPhysComponent.h"   // W12 SWEEP: a person's forward axis (facing yaw)
#include "Human/BRHumanTarget.h"   // W12 SWEEP
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/StringOutputDevice.h"
#include "Script/BRLua.h"
#include "Script/BRScriptSubsystem.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRShotSubsystem.h"

namespace
{
	UBRScriptSubsystem* Sys(lua_State* L)
	{
		return UBRScriptSubsystem::FromLua(L);
	}

	UWorld* World(lua_State* L)
	{
		UBRScriptSubsystem* S = Sys(L);
		return S ? S->GetWorld() : nullptr;
	}

	FString Str(lua_State* L, int Idx)
	{
		const char* C = lua_tostring(L, Idx);
		return C ? FString(UTF8_TO_TCHAR(C)) : FString();
	}

	void PushStr(lua_State* L, const FString& S)
	{
		lua_pushstring(L, TCHAR_TO_UTF8(*S));
	}

	bool ScriptReadVec(lua_State* L, int Idx, FVector& Out)
	{
		Idx = lua_absindex(L, Idx);
		if (lua_type(L, Idx) == LUA_TUSERDATA)
		{
			if (AActor* A = Sys(L)->ToActor(L, Idx))
			{
				Out = UBRScriptSubsystem::ObjectPos(A);
				return true;
			}
			return false;
		}
		if (lua_type(L, Idx) != LUA_TTABLE)
		{
			return false;
		}
		double C[3];
		const char* K[3] = {"x", "y", "z"};
		for (int I = 0; I < 3; ++I)
		{
			lua_getfield(L, Idx, K[I]);
			if (lua_type(L, -1) != LUA_TNUMBER)
			{
				lua_pop(L, 1);
				lua_rawgeti(L, Idx, I + 1);
			}
			if (lua_type(L, -1) != LUA_TNUMBER)
			{
				lua_pop(L, 1);
				return false;
			}
			C[I] = lua_tonumber(L, -1);
			lua_pop(L, 1);
		}
		Out = FVector(C[0], C[1], C[2]);
		return !Out.ContainsNaN();
	}

	FVector CheckVec(lua_State* L, int Idx, const char* What)
	{
		FVector V;
		if (!ScriptReadVec(L, Idx, V))
		{
			luaL_error(L, "%s: expected a vector br.vec(x, y, z) / {x=, y=, z=} in cm (or an object), got %s", What, luaL_typename(L, Idx));
		}
		return V;
	}

	bool ReadColor(lua_State* L, int Idx, FLinearColor& Out)
	{
		Idx = lua_absindex(L, Idx);
		if (lua_type(L, Idx) == LUA_TSTRING)
		{
			return BRData::ParseColor(Str(L, Idx), Out);
		}
		if (lua_type(L, Idx) == LUA_TTABLE)
		{
			double C[4] = {0, 0, 0, 1};
			const char* K[4] = {"r", "g", "b", "a"};
			for (int I = 0; I < 4; ++I)
			{
				lua_getfield(L, Idx, K[I]);
				if (lua_type(L, -1) != LUA_TNUMBER)
				{
					lua_pop(L, 1);
					lua_rawgeti(L, Idx, I + 1);
				}
				if (lua_type(L, -1) == LUA_TNUMBER)
				{
					C[I] = lua_tonumber(L, -1);
				}
				else if (I < 3)
				{
					lua_pop(L, 1);
					return false;
				}
				lua_pop(L, 1);
			}
			Out = FLinearColor(C[0], C[1], C[2], C[3]);
			return true;
		}
		return false;
	}

	AActor* CheckObj(lua_State* L, int Idx = 1)
	{
		AActor* A = Sys(L)->ToActor(L, Idx);
		if (!A)
		{
			if (luaL_testudata(L, Idx, "BRObj"))
			{
				luaL_error(L, "object no longer exists (destroyed or respawned) - check obj:valid()");
			}
			luaL_error(L, "expected an object (use obj:method(), not obj.method()), got %s", luaL_typename(L, Idx));
		}
		return A;
	}

	UPrimitiveComponent* Prim(AActor* A)
	{
		return UBRScriptSubsystem::ObjectBody(A);
	}

	FVector ObjPos(AActor* A)
	{
		return UBRScriptSubsystem::ObjectPos(A);
	}

	bool IsRootBody(AActor* A, UPrimitiveComponent* B)
	{
		return !B || B == A->GetRootComponent();
	}

	// W12 SWEEP: rollback switches of the Lua object fixes (default 1; 0 = the old behaviour)
	TAutoConsoleVariable<int32> CVarLuaDespawnRecord(TEXT("br.lua.DespawnRecord"), 1,
		TEXT("W12 SWEEP: 1 (default) = br.despawn(obj) / br.despawn({objs}) also drop the spawn record, so key H does not bring the object back; 0 = old (key H re-created it)."));
	TAutoConsoleVariable<int32> CVarLuaActorRot(TEXT("br.lua.ActorRot"), 1,
		TEXT("W12 SWEEP: 1 (default) = obj:rot() / set_rot / forward use the object's own transform (a person: its facing, the yaw br.spawn takes); 0 = old (the first visible collision component: a person read turned 180 deg)."));

	// W12 SWEEP: a person's facing = the yaw br.spawn / the layouts give (the brain turns the actor by the mesh's forward offset
	// once: UE5-mannequin meshes face +Y = actor yaw + 90). False for every other actor.
	bool LuaSweepHumanFacing(const AActor* A, double& OutYaw)
	{
		const ABRHumanTarget* H = Cast<ABRHumanTarget>(A);
		if (!H)
		{
			return false;
		}
		const UBRBodyPhysComponent* Bp = H->FindComponentByClass<UBRBodyPhysComponent>();
		FVector F = Bp ? Bp->GetForwardCS() : FVector(0.0, 1.0, 0.0);
		if (F.IsNearlyZero())
		{
			F = FVector(0.0, 1.0, 0.0);
		}
		OutYaw = FRotator::NormalizeAxis(A->GetActorRotation().Yaw + FMath::RadiansToDegrees(FMath::Atan2(F.Y, F.X)));
		return true;
	}

	UPrimitiveComponent* CheckPhysics(lua_State* L, AActor* A, const char* What)
	{
		UPrimitiveComponent* P = Prim(A);
		if (!P || !P->IsSimulatingPhysics())
		{
			luaL_error(L, "%s: the object is not simulating physics (call obj:physics(true) first)", What);
		}
		return P;
	}

	FString ScriptTagValue(const AActor* A, const TCHAR* Prefix)
	{
		for (const FName& T : A->Tags)
		{
			FString S = T.ToString();
			if (S.RemoveFromStart(Prefix))
			{
				return S;
			}
		}
		return FString();
	}

	bool SafeToken(const FString& S)
	{
		if (S.IsEmpty() || S.Len() > 64)
		{
			return false;
		}
		for (TCHAR C : S)
		{
			if (!FChar::IsAlnum(C) && C != TEXT('_') && C != TEXT('-') && C != TEXT('.'))
			{
				return false;
			}
		}
		return true;
	}

	float DistFromPlayer(UWorld* W, const FVector& P)
	{
		APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
		if (!PC)
		{
			return 10.f;
		}
		FVector Eye;
		FRotator Rot;
		PC->GetPlayerViewPoint(Eye, Rot);
		return FVector::Dist(Eye, P) / 100.f;
	}

	// ─── objects ────────────────────────────────────────────────────────────────────────────────────────────────────
	int O_valid(lua_State* L)
	{
		lua_pushboolean(L, Sys(L)->ToActor(L, 1) != nullptr);
		return 1;
	}

	int O_name(lua_State* L)
	{
		AActor* A = CheckObj(L);
		PushStr(L, A->GetName());
		return 1;
	}

	int O_kind(lua_State* L)
	{
		AActor* A = CheckObj(L);
		PushStr(L, ScriptTagValue(A, TEXT("BRSpawn=")));
		return 1;
	}

	int O_material(lua_State* L)
	{
		AActor* A = CheckObj(L);
		PushStr(L, ScriptTagValue(A, TEXT("BRMat=")));
		return 1;
	}

	int O_tags(lua_State* L)
	{
		AActor* A = CheckObj(L);
		lua_createtable(L, A->Tags.Num(), 0);
		for (int32 I = 0; I < A->Tags.Num(); ++I)
		{
			PushStr(L, A->Tags[I].ToString());
			lua_rawseti(L, -2, I + 1);
		}
		return 1;
	}

	int O_has_tag(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const char* T = luaL_checkstring(L, 2);
		lua_pushboolean(L, A->ActorHasTag(FName(UTF8_TO_TCHAR(T))));
		return 1;
	}

	int O_add_tag(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const char* T = luaL_checkstring(L, 2);
		A->Tags.AddUnique(FName(UTF8_TO_TCHAR(T)));
		return 0;
	}

	int O_remove_tag(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const char* T = luaL_checkstring(L, 2);
		A->Tags.Remove(FName(UTF8_TO_TCHAR(T)));
		return 0;
	}

	int O_pos(lua_State* L)
	{
		AActor* A = CheckObj(L);
		Sys(L)->PushVec(L, ObjPos(A));
		return 1;
	}

	void SetPos(AActor* A, const FVector& V)
	{
		UPrimitiveComponent* B = Prim(A);
		if (IsRootBody(A, B))
		{
			A->SetActorLocation(V, false, nullptr, ETeleportType::TeleportPhysics);
		}
		else
		{
			B->SetWorldLocation(V, false, nullptr, ETeleportType::TeleportPhysics);
		}
	}

	int O_set_pos(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector V = CheckVec(L, 2, "obj:set_pos");
		SetPos(A, V);
		return 0;
	}

	int O_move(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector V = CheckVec(L, 2, "obj:move");
		SetPos(A, ObjPos(A) + V);
		return 0;
	}

	int O_rot(lua_State* L)
	{
		AActor* A = CheckObj(L);
		UPrimitiveComponent* B = Prim(A);
		FRotator R = IsRootBody(A, B) ? A->GetActorRotation() : B->GetComponentRotation();
		if (CVarLuaActorRot.GetValueOnGameThread() != 0)
		{
			// W12 SWEEP: the user's "revive all humans" ask re-spawned everyone with br.spawn{yaw = o:rot().yaw} and they came
			// out turned 180 deg: rot() read the first visible collision component (a person: a section mesh at actor - 90)
			// while br.spawn's yaw is the facing (actor + 90). Now: a person -> its facing; an attached (non-simulating)
			// body -> the actor's rotation; a simulating body (moves on its own) -> its own rotation, as before.
			double Face = 0.0;
			if (LuaSweepHumanFacing(A, Face))
			{
				R = FRotator(0.0, Face, 0.0);
			}
			else if (!IsRootBody(A, B) && !B->IsSimulatingPhysics())
			{
				R = A->GetActorRotation();
			}
		}
		lua_createtable(L, 0, 3);
		lua_pushnumber(L, R.Pitch);
		lua_setfield(L, -2, "pitch");
		lua_pushnumber(L, R.Yaw);
		lua_setfield(L, -2, "yaw");
		lua_pushnumber(L, R.Roll);
		lua_setfield(L, -2, "roll");
		return 1;
	}

	int O_set_rot(lua_State* L)
	{
		AActor* A = CheckObj(L);
		FRotator R = A->GetActorRotation();
		if (lua_type(L, 2) == LUA_TTABLE)
		{
			lua_getfield(L, 2, "pitch");
			R.Pitch = luaL_optnumber(L, -1, R.Pitch);
			lua_getfield(L, 2, "yaw");
			R.Yaw = luaL_optnumber(L, -1, R.Yaw);
			lua_getfield(L, 2, "roll");
			R.Roll = luaL_optnumber(L, -1, R.Roll);
		}
		else
		{
			R = FRotator(luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_optnumber(L, 4, 0.0));
		}
		UPrimitiveComponent* B = Prim(A);
		double Face = 0.0;
		if (CVarLuaActorRot.GetValueOnGameThread() != 0 && LuaSweepHumanFacing(A, Face))
		{
			// W12 SWEEP: the yaw is the facing (as rot() / br.spawn); a living person's brain keeps turning itself afterwards
			const double Off = Face - A->GetActorRotation().Yaw;
			A->SetActorRotation(FRotator(0.0, R.Yaw - Off, 0.0), ETeleportType::TeleportPhysics);
			return 0;
		}
		if (IsRootBody(A, B) || (CVarLuaActorRot.GetValueOnGameThread() != 0 && !B->IsSimulatingPhysics()))
		{
			A->SetActorRotation(R, ETeleportType::TeleportPhysics);   // W12 SWEEP: an attached body turns with its actor
		}
		else
		{
			B->SetWorldRotation(R, false, nullptr, ETeleportType::TeleportPhysics);
		}
		return 0;
	}

	int O_forward(lua_State* L)
	{
		AActor* A = CheckObj(L);
		double Face = 0.0;
		if (CVarLuaActorRot.GetValueOnGameThread() != 0 && LuaSweepHumanFacing(A, Face))
		{
			Sys(L)->PushVec(L, FRotator(0.0, Face, 0.0).Vector());   // W12 SWEEP: a person's forward = where it faces
			return 1;
		}
		Sys(L)->PushVec(L, A->GetActorForwardVector());
		return 1;
	}

	int O_scale(lua_State* L)
	{
		AActor* A = CheckObj(L);
		USceneComponent* B = Prim(A) ? static_cast<USceneComponent*>(Prim(A)) : A->GetRootComponent();
		Sys(L)->PushVec(L, B ? B->GetComponentScale() : FVector::OneVector);
		return 1;
	}

	int O_set_scale(lua_State* L)
	{
		AActor* A = CheckObj(L);
		FVector V;
		if (lua_type(L, 2) == LUA_TNUMBER)
		{
			V = FVector(lua_tonumber(L, 2));
		}
		else
		{
			V = CheckVec(L, 2, "obj:set_scale");
		}
		V = V.ComponentMax(FVector(0.001)).ComponentMin(FVector(1000.0));
		USceneComponent* R = Prim(A) ? static_cast<USceneComponent*>(Prim(A)) : A->GetRootComponent();
		if (R)
		{
			R->SetWorldScale3D(V);
		}
		return 0;
	}

	int O_grow(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const double F = FMath::Clamp(luaL_checknumber(L, 2), 0.02, 50.0);
		USceneComponent* R = Prim(A) ? static_cast<USceneComponent*>(Prim(A)) : A->GetRootComponent();
		if (!R)
		{
			return 0;
		}
		UPrimitiveComponent* P = Prim(A);
		const bool bSim = P && P->IsSimulatingPhysics();
		const float Mass = bSim ? P->GetMass() : 0.f;
		R->SetWorldScale3D(R->GetComponentScale() * F);
		if (bSim)
		{
			P->SetMassOverrideInKg(NAME_None, static_cast<float>(FMath::Max(0.01, Mass * F * F * F)), true);
		}
		return 0;
	}

	int O_bounds(lua_State* L)
	{
		AActor* A = CheckObj(L);
		FVector Origin, Extent;
		A->GetActorBounds(false, Origin, Extent);
		lua_createtable(L, 0, 4);
		Sys(L)->PushVec(L, Origin);
		lua_setfield(L, -2, "center");
		Sys(L)->PushVec(L, Extent);
		lua_setfield(L, -2, "extent");
		lua_pushnumber(L, Extent.Size());
		lua_setfield(L, -2, "radius");
		lua_pushnumber(L, Origin.Z - Extent.Z);
		lua_setfield(L, -2, "bottom");
		lua_pushnumber(L, Origin.Z + Extent.Z);
		lua_setfield(L, -2, "top");
		return 1;
	}

	int O_vel(lua_State* L)
	{
		AActor* A = CheckObj(L);
		UPrimitiveComponent* P = Prim(A);
		Sys(L)->PushVec(L, P && P->IsSimulatingPhysics() ? P->GetPhysicsLinearVelocity() : A->GetVelocity());
		return 1;
	}

	int O_set_vel(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector V = CheckVec(L, 2, "obj:set_vel");
		UPrimitiveComponent* P = CheckPhysics(L, A, "obj:set_vel");
		if (Sys(L)->InBulletHit())
		{
			Sys(L)->QueueKick(A, 2, V, FVector::ZeroVector, false);
			return 0;
		}
		P->SetPhysicsLinearVelocity(V);
		return 0;
	}

	int O_add_vel(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector V = CheckVec(L, 2, "obj:add_vel");
		UPrimitiveComponent* P = CheckPhysics(L, A, "obj:add_vel");
		if (Sys(L)->InBulletHit())
		{
			Sys(L)->QueueKick(A, 0, V, FVector::ZeroVector, false);
			return 0;
		}
		P->AddImpulse(V, NAME_None, true);
		return 0;
	}

	int O_ang_vel(lua_State* L)
	{
		AActor* A = CheckObj(L);
		UPrimitiveComponent* P = Prim(A);
		Sys(L)->PushVec(L, P && P->IsSimulatingPhysics() ? P->GetPhysicsAngularVelocityInDegrees() : FVector::ZeroVector);
		return 1;
	}

	int O_set_ang_vel(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector V = CheckVec(L, 2, "obj:set_ang_vel");
		UPrimitiveComponent* P = CheckPhysics(L, A, "obj:set_ang_vel");
		if (Sys(L)->InBulletHit())
		{
			Sys(L)->QueueKick(A, 4, V, FVector::ZeroVector, false);
			return 0;
		}
		P->SetPhysicsAngularVelocityInDegrees(V);
		return 0;
	}

	int O_impulse(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector V = CheckVec(L, 2, "obj:impulse");
		UPrimitiveComponent* P = CheckPhysics(L, A, "obj:impulse");
		FVector At = FVector::ZeroVector;
		const bool bAt = !lua_isnoneornil(L, 3) && ScriptReadVec(L, 3, At);
		if (Sys(L)->InBulletHit())
		{
			Sys(L)->QueueKick(A, 1, V, bAt ? At : FVector::ZeroVector, bAt);
			return 0;
		}
		if (bAt)
		{
			P->AddImpulseAtLocation(V, At);
		}
		else
		{
			P->AddImpulse(V);
		}
		return 0;
	}

	int O_force(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector V = CheckVec(L, 2, "obj:force");
		CheckPhysics(L, A, "obj:force")->AddForce(V);
		return 0;
	}

	int O_physics(lua_State* L)
	{
		AActor* A = CheckObj(L);
		UPrimitiveComponent* P = Prim(A);
		if (lua_isnoneornil(L, 2))
		{
			lua_pushboolean(L, P && P->IsSimulatingPhysics());
			return 1;
		}
		if (!P)
		{
			return luaL_error(L, "obj:physics: object has no physics body");
		}
		const bool bOn = lua_toboolean(L, 2) != 0;
		if (bOn && P->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
		{
			P->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		}
		P->SetSimulatePhysics(bOn);
		if (bOn)
		{
			P->WakeAllRigidBodies();
		}
		return 0;
	}

	int O_gravity(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const bool bOn = lua_toboolean(L, 2) != 0;
		if (UPrimitiveComponent* P = Prim(A))
		{
			P->SetEnableGravity(bOn);
		}
		return 0;
	}

	int O_mass(lua_State* L)
	{
		AActor* A = CheckObj(L);
		UPrimitiveComponent* P = Prim(A);
		lua_pushnumber(L, P && P->IsSimulatingPhysics() ? P->GetMass() : 0.0);
		return 1;
	}

	int O_set_mass(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const double Kg = FMath::Clamp(luaL_checknumber(L, 2), 0.001, 1.0e6);
		if (UPrimitiveComponent* P = Prim(A))
		{
			P->SetMassOverrideInKg(NAME_None, static_cast<float>(Kg), true);
		}
		return 0;
	}

	int O_damping(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const double Lin = luaL_checknumber(L, 2);
		const double Ang = luaL_optnumber(L, 3, Lin);
		if (UPrimitiveComponent* P = Prim(A))
		{
			P->SetLinearDamping(FMath::Max(0.0, Lin));
			P->SetAngularDamping(FMath::Max(0.0, Ang));
		}
		return 0;
	}

	struct FScriptLook
	{
		bool bColor = false;
		FLinearColor Color;
		bool bRough = false, bMetal = false;
		double Rough = 0.5, Metal = 0.0;
		TArray<TPair<FName, float>> Scalars;
		TArray<TPair<FName, FLinearColor>> Vectors;
		UMaterialInterface* Base = nullptr;
	};

	void ScriptApplyLook(AActor* A, const FScriptLook& K)
	{
		TArray<UMeshComponent*> Meshes;
		A->GetComponents(Meshes);
		for (UMeshComponent* M : Meshes)
		{
			for (int32 I = 0; I < M->GetNumMaterials(); ++I)
			{
				UMaterialInterface* Cur = M->GetMaterial(I);
				UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Cur);
				if (K.Base || !Mid)
				{
					UMaterialInterface* Src = K.Base ? K.Base : Cur;
					if (!Src)
					{
						continue;
					}
					Mid = UMaterialInstanceDynamic::Create(Src, A);
					M->SetMaterial(I, Mid);
				}
				if (K.bColor)
				{
					for (const TCHAR* N : {TEXT("BaseColor"), TEXT("BaseTint"), TEXT("Tint"), TEXT("Color")})
					{
						Mid->SetVectorParameterValue(N, K.Color);
					}
				}
				if (K.bRough)
				{
					Mid->SetScalarParameterValue(TEXT("Roughness"), K.Rough);
				}
				if (K.bMetal)
				{
					Mid->SetScalarParameterValue(TEXT("Metallic"), K.Metal);
				}
				for (const auto& S : K.Scalars)
				{
					Mid->SetScalarParameterValue(S.Key, S.Value);
				}
				for (const auto& V : K.Vectors)
				{
					Mid->SetVectorParameterValue(V.Key, V.Value);
				}
			}
		}
	}

	int O_color(lua_State* L)
	{
		AActor* A = CheckObj(L);
		FLinearColor C;
		if (!ReadColor(L, 2, C))
		{
			return luaL_error(L, "obj:color: expected a colour name ('red'), '#rrggbb' or {r, g, b} (linear 0..1)");
		}
		FScriptLook K;
		K.bColor = true;
		K.Color = C;
		ScriptApplyLook(A, K);
		return 0;
	}

	int O_look(lua_State* L)
	{
		AActor* A = CheckObj(L);
		luaL_checktype(L, 2, LUA_TTABLE);
		FScriptLook K;
		lua_getfield(L, 2, "color");
		if (!lua_isnil(L, -1))
		{
			K.bColor = ReadColor(L, -1, K.Color);
		}
		lua_getfield(L, 2, "roughness");
		if (lua_type(L, -1) == LUA_TNUMBER)
		{
			K.bRough = true;
			K.Rough = lua_tonumber(L, -1);
		}
		lua_getfield(L, 2, "metallic");
		if (lua_type(L, -1) == LUA_TNUMBER)
		{
			K.bMetal = true;
			K.Metal = lua_tonumber(L, -1);
		}
		lua_getfield(L, 2, "material");
		if (lua_type(L, -1) == LUA_TSTRING)
		{
			const FString Path = Str(L, -1);
			if (!Path.StartsWith(TEXT("/Game/")) && !Path.StartsWith(TEXT("/Engine/")))
			{
				return luaL_error(L, "obj:look: material must be an asset path under /Game/ or /Engine/");
			}
			K.Base = LoadObject<UMaterialInterface>(nullptr, *Path);
			if (!K.Base)
			{
				return luaL_error(L, "obj:look: material not found: %s", lua_tostring(L, -1));
			}
		}
		lua_getfield(L, 2, "params");
		if (lua_type(L, -1) == LUA_TTABLE)
		{
			const int P = lua_gettop(L);
			lua_pushnil(L);
			while (lua_next(L, P) != 0)
			{
				if (lua_type(L, -2) == LUA_TSTRING)
				{
					const FName N(UTF8_TO_TCHAR(lua_tostring(L, -2)));
					FLinearColor C;
					if (lua_type(L, -1) == LUA_TNUMBER)
					{
						K.Scalars.Emplace(N, static_cast<float>(lua_tonumber(L, -1)));
					}
					else if (ReadColor(L, -1, C))
					{
						K.Vectors.Emplace(N, C);
					}
				}
				lua_pop(L, 1);
			}
		}
		ScriptApplyLook(A, K);
		return 0;
	}

	int O_hide(lua_State* L)
	{
		AActor* A = CheckObj(L);
		A->SetActorHiddenInGame(lua_isnone(L, 2) || lua_toboolean(L, 2) != 0);
		return 0;
	}

	int O_collision(lua_State* L)
	{
		AActor* A = CheckObj(L);
		A->SetActorEnableCollision(lua_toboolean(L, 2) != 0);
		return 0;
	}

	int O_destroy(lua_State* L)
	{
		AActor* A = Sys(L)->ToActor(L, 1);
		APlayerController* PC = World(L) ? World(L)->GetFirstPlayerController() : nullptr;
		if (A && PC && A == PC->GetPawn())
		{
			return luaL_error(L, "obj:destroy: cannot destroy the player");
		}
		if (A)
		{
			if (UBRSpawnSubsystem* Sp = World(L) ? World(L)->GetSubsystem<UBRSpawnSubsystem>() : nullptr)
			{
				Sp->DespawnActor(A, false);   // LEAD: forget its spawn record so key H does not resurrect it
			}
			Sys(L)->DestroyLater(A);
		}
		return 0;
	}

	int O_explode(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const double Kg = FMath::Clamp(luaL_optnumber(L, 2, 0.5), 0.001, 25.0);
		const bool bKeep = lua_toboolean(L, 3) != 0;
		UBRBoomSubsystem* B = World(L) ? World(L)->GetSubsystem<UBRBoomSubsystem>() : nullptr;
		if (!B)
		{
			return luaL_error(L, "obj:explode: explosions are not available");
		}
		const FVector P = ObjPos(A);
		if (!bKeep)
		{
			Sys(L)->DestroyLater(A);
		}
		B->Explode(P, static_cast<float>(Kg));
		return 0;
	}

	int O_add_script(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const char* File = luaL_checkstring(L, 2);
		TSharedPtr<FJsonObject> Params;
		if (lua_type(L, 3) == LUA_TTABLE)
		{
			const TSharedPtr<FJsonValue> J = Sys(L)->ToJson(L, 3);
			Params = J.IsValid() && J->Type == EJson::Object ? J->AsObject() : nullptr;
		}
		FString Err;
		const int32 Id = Sys(L)->AddScriptTo(A, UTF8_TO_TCHAR(File), Params, Err);
		if (Id == 0)
		{
			lua_pushnil(L);
			PushStr(L, Err);
			return 2;
		}
		lua_pushinteger(L, Id);
		return 1;
	}

	int O_remove_script(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FString File = lua_isnoneornil(L, 2) ? FString() : FString(UTF8_TO_TCHAR(luaL_checkstring(L, 2)));
		lua_pushinteger(L, Sys(L)->RemoveScriptsFrom(A, File));
		return 1;
	}

	int O_scripts(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const TArray<FString> Files = Sys(L)->ScriptsOn(A);
		lua_createtable(L, Files.Num(), 0);
		for (int32 I = 0; I < Files.Num(); ++I)
		{
			PushStr(L, Files[I]);
			lua_rawseti(L, -2, I + 1);
		}
		return 1;
	}

	int O_dist(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector P = CheckVec(L, 2, "obj:dist");
		lua_pushnumber(L, FVector::Dist(ObjPos(A), P));
		return 1;
	}

	int O_dir_to(lua_State* L)
	{
		AActor* A = CheckObj(L);
		const FVector P = CheckVec(L, 2, "obj:dir_to");
		Sys(L)->PushVec(L, (P - ObjPos(A)).GetSafeNormal());
		return 1;
	}

	int O_index(lua_State* L)
	{
		if (lua_type(L, 2) == LUA_TSTRING)
		{
			const char* K = lua_tostring(L, 2);
			if (FCStringAnsi::Strcmp(K, "data") == 0 || FCStringAnsi::Strcmp(K, "id") == 0)
			{
				const int32* U = static_cast<const int32*>(luaL_testudata(L, 1, "BRObj"));
				if (!U)
				{
					return 0;
				}
				if (K[0] == 'i')
				{
					lua_pushinteger(L, *U);
					return 1;
				}
				UBRScriptSubsystem* S = Sys(L);
				lua_rawgeti(L, LUA_REGISTRYINDEX, S->ObjDataRef);
				if (lua_rawgeti(L, -1, *U) != LUA_TTABLE)
				{
					lua_pop(L, 1);
					lua_newtable(L);
					lua_pushvalue(L, -1);
					lua_rawseti(L, -3, *U);
				}
				return 1;
			}
		}
		lua_pushvalue(L, 2);
		lua_rawget(L, lua_upvalueindex(1));
		return 1;
	}

	int O_newindex(lua_State* L)
	{
		return luaL_error(L, "objects are read-only (keep your own values in obj.data.<name>)");
	}

	int O_tostring(lua_State* L)
	{
		AActor* A = Sys(L)->ToActor(L, 1);
		if (!A)
		{
			lua_pushliteral(L, "obj(destroyed)");
			return 1;
		}
		const FString Kind = ScriptTagValue(A, TEXT("BRSpawn="));
		PushStr(L, FString::Printf(TEXT("obj(%s%s%s)"), *A->GetName(), Kind.IsEmpty() ? TEXT("") : TEXT(" "), *Kind));
		return 1;
	}

	const luaL_Reg GObjMethods[] = {
		{"valid", O_valid}, {"name", O_name}, {"kind", O_kind}, {"material", O_material}, {"tags", O_tags},
		{"has_tag", O_has_tag}, {"add_tag", O_add_tag}, {"remove_tag", O_remove_tag},
		{"pos", O_pos}, {"set_pos", O_set_pos}, {"move", O_move}, {"rot", O_rot}, {"set_rot", O_set_rot}, {"forward", O_forward},
		{"scale", O_scale}, {"set_scale", O_set_scale}, {"grow", O_grow}, {"bounds", O_bounds},
		{"vel", O_vel}, {"set_vel", O_set_vel}, {"add_vel", O_add_vel}, {"ang_vel", O_ang_vel}, {"set_ang_vel", O_set_ang_vel},
		{"impulse", O_impulse}, {"force", O_force}, {"physics", O_physics}, {"gravity", O_gravity},
		{"mass", O_mass}, {"set_mass", O_set_mass}, {"damping", O_damping},
		{"color", O_color}, {"look", O_look}, {"hide", O_hide}, {"collision", O_collision},
		{"destroy", O_destroy}, {"explode", O_explode}, {"add_script", O_add_script}, {"remove_script", O_remove_script}, {"scripts", O_scripts}, {"dist", O_dist}, {"dir_to", O_dir_to},
		{nullptr, nullptr}};

	// ─── br.* ───────────────────────────────────────────────────────────────────────────────────────────────────────
	FString JoinArgs(lua_State* L)
	{
		FString Out;
		const int N = lua_gettop(L);
		for (int I = 1; I <= N; ++I)
		{
			const char* S = luaL_tolstring(L, I, nullptr);
			if (I > 1)
			{
				Out += TEXT(" ");
			}
			Out += UTF8_TO_TCHAR(S);
			lua_pop(L, 1);
		}
		return Out;
	}

	int B_log(lua_State* L)
	{
		const FString Text = JoinArgs(L);
		UBRScriptSubsystem* S = Sys(L);
		UE_LOG(LogBRScript, Display, TEXT("[lua] %s"), *Text);
		S->TakeOutput(Text);
		S->QueueOutbox(FString::Printf(TEXT("[lua] %s"), *Text));
		return 0;
	}

	int B_say(lua_State* L)
	{
		const FString Text = JoinArgs(L);
		UBRScriptSubsystem* S = Sys(L);
		S->Report(3, Text.Left(400));
		S->TakeOutput(Text);
		return 0;
	}

	int B_time(lua_State* L)
	{
		lua_pushnumber(L, Sys(L)->GameTime());
		return 1;
	}

	int B_clock(lua_State* L)
	{
		lua_pushnumber(L, FPlatformTime::Seconds());
		return 1;
	}

	int B_dt(lua_State* L)
	{
		lua_pushnumber(L, Sys(L)->LastDt());
		return 1;
	}

	int B_player(lua_State* L)
	{
		UWorld* W = World(L);
		APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
		if (!PC)
		{
			return 0;
		}
		FVector Eye;
		FRotator Rot;
		PC->GetPlayerViewPoint(Eye, Rot);
		APawn* P = PC->GetPawn();
		UBRScriptSubsystem* S = Sys(L);
		lua_createtable(L, 0, 8);
		S->PushVec(L, Eye);
		lua_setfield(L, -2, "eye");
		S->PushVec(L, Rot.Vector());
		lua_setfield(L, -2, "dir");
		lua_pushnumber(L, Rot.Yaw);
		lua_setfield(L, -2, "yaw");
		lua_pushnumber(L, Rot.Pitch);
		lua_setfield(L, -2, "pitch");
		const FVector Feet = P ? P->GetActorLocation() - FVector(0, 0, P->GetSimpleCollisionHalfHeight()) : Eye - FVector(0, 0, 165);
		S->PushVec(L, Feet);
		lua_setfield(L, -2, "pos");
		S->PushVec(L, P ? P->GetVelocity() : FVector::ZeroVector);
		lua_setfield(L, -2, "vel");
		S->PushObject(L, P);
		lua_setfield(L, -2, "pawn");
		return 1;
	}

	TSharedPtr<FJsonObject> SpawnOverrides(lua_State* L, int Opt, FName Id, FVector& OutPos, bool& bPos, double& Dist, double& Side, double& Yaw, bool& bYaw, bool& bSnap)
	{
		static const TMap<FString, FString> Alias = {
			{TEXT("radius"), TEXT("shape.radiusCm")}, {TEXT("height"), TEXT("shape.heightCm")}, {TEXT("size"), TEXT("shape.sizeCm")},
			{TEXT("scale"), TEXT("shape.scale")}, {TEXT("color"), TEXT("look.color")}, {TEXT("colour"), TEXT("look.color")},
			{TEXT("rough"), TEXT("look.roughness")}, {TEXT("roughness"), TEXT("look.roughness")}, {TEXT("metal"), TEXT("look.metallic")},
			{TEXT("metallic"), TEXT("look.metallic")}, {TEXT("mass"), TEXT("physics.massKg")}, {TEXT("physics"), TEXT("physics.mode")},
			{TEXT("wall"), TEXT("hollow.wallCm")},
		};
		UBRScriptSubsystem* S = Sys(L);
		TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> ExtraBehaviours;
		if (lua_type(L, Opt) != LUA_TTABLE)
		{
			return O;
		}
		lua_pushnil(L);
		while (lua_next(L, Opt) != 0)
		{
			if (lua_type(L, -2) != LUA_TSTRING)
			{
				lua_pop(L, 1);
				continue;
			}
			const FString K = UTF8_TO_TCHAR(lua_tostring(L, -2));
			if (K == TEXT("pos") || K == TEXT("at"))
			{
				bPos = ScriptReadVec(L, -1, OutPos);
			}
			else if (K == TEXT("dist"))
			{
				Dist = lua_tonumber(L, -1);
			}
			else if (K == TEXT("side"))
			{
				Side = lua_tonumber(L, -1);
			}
			else if (K == TEXT("yaw"))
			{
				Yaw = lua_tonumber(L, -1);
				bYaw = true;
			}
			else if (K == TEXT("snap"))
			{
				bSnap = lua_toboolean(L, -1) != 0;
			}
			else if (K == TEXT("script"))
			{
				TSharedPtr<FJsonObject> B = MakeShared<FJsonObject>();
				B->SetStringField(TEXT("type"), TEXT("script"));
				B->SetStringField(TEXT("file"), Str(L, -1));
				ExtraBehaviours.Add(MakeShared<FJsonValueObject>(B));
			}
			else if (K == TEXT("behaviour") || K == TEXT("behavior"))
			{
				ExtraBehaviours.Add(S->ToJson(L, -1));
			}
			else if (const FString* Path = Alias.Find(K.ToLower()))
			{
				BRData::Set(O, *Path, S->ToJson(L, -1));
			}
			else
			{
				BRData::Set(O, K, S->ToJson(L, -1));
			}
			lua_pop(L, 1);
		}
		if (ExtraBehaviours.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> All;
			const TArray<TSharedPtr<FJsonValue>>* Own = nullptr;
			if (O->TryGetArrayField(TEXT("behaviours"), Own))
			{
				All = *Own;
			}
			else if (const FBRSpawnDef* D = BRData::FindSpawnable(Id))
			{
				if (D->Json && D->Json->TryGetArrayField(TEXT("behaviours"), Own))
				{
					All = *Own;
				}
			}
			All.Append(ExtraBehaviours);
			O->SetArrayField(TEXT("behaviours"), All);
		}
		return O;
	}

	int B_spawn(lua_State* L)
	{
		const char* IdC = luaL_checkstring(L, 1);
		UBRScriptSubsystem* S = Sys(L);
		UWorld* W = World(L);
		UBRSpawnSubsystem* Sp = W ? W->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
		if (!Sp)
		{
			return luaL_error(L, "br.spawn: no game world");
		}
		if (S->NoteSpawn() > S->GetMaxSpawnsPerCall())
		{
			return luaL_error(L, "br.spawn: too many spawns in one call (Config/BRData/ask.json lua.maxSpawnsPerCall)");
		}
		const FName Id(UTF8_TO_TCHAR(IdC));
		if (!BRData::FindSpawnable(Id))
		{
			lua_pushnil(L);
			PushStr(L, FString::Printf(TEXT("unknown spawnable '%s' (br.spawnables() lists them)"), *Id.ToString()));
			return 2;
		}
		FVector Pos = FVector::ZeroVector;
		bool bPos = false, bYaw = false, bSnap = true;
		double Dist = 8.0, Side = 0.0, Yaw = 0.0;
		const TSharedPtr<FJsonObject> Ov = SpawnOverrides(L, 2, Id, Pos, bPos, Dist, Side, Yaw, bYaw, bSnap);
		FString Info;
		AActor* A = nullptr;
		if (bPos)
		{
			A = Sp->Spawn(Id, FTransform(FRotator(0.0, Yaw, 0.0), Pos), Ov, bSnap, false, &Info);
		}
		else
		{
			A = Sp->SpawnInView(Id, static_cast<float>(Dist), Ov, static_cast<float>(Side), &Info);
			if (A && bYaw)
			{
				A->SetActorRotation(FRotator(0.0, Yaw, 0.0), ETeleportType::TeleportPhysics);
			}
		}
		if (!A)
		{
			lua_pushnil(L);
			PushStr(L, Info.IsEmpty() ? FString(TEXT("spawn failed")) : Info);
			return 2;
		}
		S->PushObject(L, A);
		return 1;
	}

	int B_despawn(lua_State* L)
	{
		UBRScriptSubsystem* S = Sys(L);
		// W12 SWEEP: despawning an object also drops its spawn record (like br.despawn('<id>')): before, key H re-created every
		// object a script had despawned (the user's revive script + H = 12 humans, 6 of them twice in one spot)
		UBRSpawnSubsystem* SpRec = CVarLuaDespawnRecord.GetValueOnGameThread() != 0 && World(L) ? World(L)->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
		if (lua_type(L, 1) == LUA_TUSERDATA)
		{
			if (AActor* A = S->ToActor(L, 1))
			{
				if (SpRec) { SpRec->DespawnActor(A, false); }
				S->DestroyLater(A);
				lua_pushinteger(L, 1);
				return 1;
			}
			lua_pushinteger(L, 0);
			return 1;
		}
		if (lua_type(L, 1) == LUA_TTABLE)
		{
			int N = 0;
			const lua_Unsigned Len = lua_rawlen(L, 1);
			for (lua_Unsigned I = 1; I <= Len; ++I)
			{
				lua_rawgeti(L, 1, static_cast<lua_Integer>(I));
				if (AActor* A = S->ToActor(L, -1))
				{
					if (SpRec) { SpRec->DespawnActor(A, false); }
					S->DestroyLater(A);
					++N;
				}
				lua_pop(L, 1);
			}
			lua_pushinteger(L, N);
			return 1;
		}
		const char* What = luaL_checkstring(L, 1);
		UBRSpawnSubsystem* Sp = World(L) ? World(L)->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
		lua_pushinteger(L, Sp ? Sp->Despawn(UTF8_TO_TCHAR(What)) : 0);
		return 1;
	}

	struct FFilter
	{
		FString Kind, Tag, Material, Name;
		bool bNear = false;
		FVector Near = FVector::ZeroVector;
		double Radius = 1e12;
		int32 Limit = 100000;
		bool bLevel = false;
	};

	void ReadFilter(lua_State* L, int Idx, FFilter& F)
	{
		if (lua_type(L, Idx) == LUA_TSTRING)
		{
			F.Kind = Str(L, Idx);   // spawnable id, or a tag when no spawnable has that id
			return;
		}
		if (lua_type(L, Idx) != LUA_TTABLE)
		{
			return;
		}
		lua_getfield(L, Idx, "kind");
		if (lua_isnil(L, -1))
		{
			lua_pop(L, 1);
			lua_getfield(L, Idx, "id");
		}
		F.Kind = Str(L, -1);
		lua_getfield(L, Idx, "tag");
		F.Tag = Str(L, -1);
		lua_getfield(L, Idx, "material");
		F.Material = Str(L, -1);
		lua_getfield(L, Idx, "name");
		F.Name = Str(L, -1);
		lua_getfield(L, Idx, "near");
		F.bNear = !lua_isnil(L, -1) && ScriptReadVec(L, -1, F.Near);
		lua_getfield(L, Idx, "radius");
		F.Radius = luaL_optnumber(L, -1, 1e12);
		lua_getfield(L, Idx, "limit");
		F.Limit = static_cast<int32>(luaL_optinteger(L, -1, 100000));
		lua_getfield(L, Idx, "level");
		F.bLevel = lua_toboolean(L, -1) != 0;
		lua_pop(L, 8);
	}

	bool Matches(const AActor* A, const FFilter& F, bool bKindIsTag)
	{
		if (!F.Kind.IsEmpty())
		{
			if (bKindIsTag ? !A->ActorHasTag(FName(*F.Kind)) : ScriptTagValue(A, TEXT("BRSpawn=")) != F.Kind)
			{
				return false;
			}
		}
		if (!F.Tag.IsEmpty() && !A->ActorHasTag(FName(*F.Tag)))
		{
			return false;
		}
		if (!F.Material.IsEmpty() && ScriptTagValue(A, TEXT("BRMat=")) != F.Material)
		{
			return false;
		}
		if (!F.Name.IsEmpty() && !A->GetName().Contains(F.Name))
		{
			return false;
		}
		if (F.bNear && FVector::DistSquared(UBRScriptSubsystem::ObjectPos(const_cast<AActor*>(A)), F.Near) > F.Radius * F.Radius)
		{
			return false;
		}
		return true;
	}

	void CollectObjects(lua_State* L, int Idx, TArray<AActor*>& Out)
	{
		FFilter F;
		ReadFilter(L, Idx, F);
		const bool bKindIsTag = !F.Kind.IsEmpty() && !BRData::FindSpawnable(FName(*F.Kind));
		UBRScriptSubsystem* S = Sys(L);
		if (F.bLevel || (bKindIsTag && !F.Kind.StartsWith(TEXT("BRSpawn"))))
		{
			for (TActorIterator<AActor> It(World(L)); It; ++It)
			{
				if (IsValid(*It) && !S->IsPendingDestroy(*It) && Matches(*It, F, bKindIsTag))
				{
					Out.Add(*It);
				}
			}
		}
		else
		{
			for (const TWeakObjectPtr<AActor>& W : S->SpawnedActors())
			{
				if (AActor* A = W.Get())
				{
					if (Matches(A, F, bKindIsTag))
					{
						Out.Add(A);
					}
				}
			}
		}
		if (F.bNear)
		{
			const FVector C = F.Near;
			Out.Sort([C](AActor& A, AActor& B) { return FVector::DistSquared(UBRScriptSubsystem::ObjectPos(&A), C) < FVector::DistSquared(UBRScriptSubsystem::ObjectPos(&B), C); });
		}
		if (Out.Num() > F.Limit)
		{
			Out.SetNum(FMath::Max(0, F.Limit));
		}
	}

	int B_objects(lua_State* L)
	{
		TArray<AActor*> Found;
		CollectObjects(L, 1, Found);
		UBRScriptSubsystem* S = Sys(L);
		lua_createtable(L, Found.Num(), 0);
		for (int32 I = 0; I < Found.Num(); ++I)
		{
			S->PushObject(L, Found[I]);
			lua_rawseti(L, -2, I + 1);
		}
		return 1;
	}

	int B_find(lua_State* L)
	{
		TArray<AActor*> Found;
		CollectObjects(L, 1, Found);
		Sys(L)->PushObject(L, Found.Num() > 0 ? Found[0] : nullptr);
		return 1;
	}

	int B_get(lua_State* L)
	{
		const FString Name = UTF8_TO_TCHAR(luaL_checkstring(L, 1));
		for (TActorIterator<AActor> It(World(L)); It; ++It)
		{
			if (It->GetName() == Name)
			{
				Sys(L)->PushObject(L, *It);
				return 1;
			}
		}
		return 0;
	}

	int B_raycast(lua_State* L)
	{
		const FVector From = CheckVec(L, 1, "br.raycast(from)");
		const FVector To = CheckVec(L, 2, "br.raycast(to)");
		UWorld* W = World(L);
		UBRScriptSubsystem* S = Sys(L);
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRLuaRay), true);
		if (APlayerController* PC = W->GetFirstPlayerController())
		{
			Q.AddIgnoredActor(PC->GetPawn());
		}
		if (lua_type(L, 3) == LUA_TUSERDATA)
		{
			Q.AddIgnoredActor(S->ToActor(L, 3));
		}
		else if (lua_type(L, 3) == LUA_TTABLE)
		{
			const lua_Unsigned N = lua_rawlen(L, 3);
			for (lua_Unsigned I = 1; I <= N; ++I)
			{
				lua_rawgeti(L, 3, static_cast<lua_Integer>(I));
				Q.AddIgnoredActor(S->ToActor(L, -1));
				lua_pop(L, 1);
			}
		}
		FHitResult Hit;
		if (!W->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Q))
		{
			return 0;
		}
		lua_createtable(L, 0, 6);
		S->PushVec(L, Hit.ImpactPoint);
		lua_setfield(L, -2, "pos");
		S->PushVec(L, Hit.ImpactNormal);
		lua_setfield(L, -2, "normal");
		lua_pushnumber(L, Hit.Distance);
		lua_setfield(L, -2, "dist");
		AActor* A = Hit.GetActor();
		S->PushObject(L, A);
		lua_setfield(L, -2, "obj");
		PushStr(L, A ? A->GetName() : FString());
		lua_setfield(L, -2, "name");
		PushStr(L, A ? ScriptTagValue(A, TEXT("BRMat=")) : FString());
		lua_setfield(L, -2, "material");
		return 1;
	}

	int B_explode(lua_State* L)
	{
		const FVector P = CheckVec(L, 1, "br.explode");
		const double Kg = FMath::Clamp(luaL_optnumber(L, 2, 0.5), 0.001, 25.0);
		UBRBoomSubsystem* B = World(L)->GetSubsystem<UBRBoomSubsystem>();
		if (!B)
		{
			return luaL_error(L, "br.explode: explosions are not available");
		}
		B->Explode(P, static_cast<float>(Kg));
		return 0;
	}

	int B_fire(lua_State* L)
	{
		const char* GunC = luaL_checkstring(L, 1);
		const FVector From = CheckVec(L, 2, "br.fire(from)");
		const FVector To = CheckVec(L, 3, "br.fire(to)");
		const FString Gun = UTF8_TO_TCHAR(GunC);
		if (!SafeToken(Gun))
		{
			return luaL_error(L, "br.fire: bad gun id (p17, ar15, m700, m82)");
		}
		UWorld* W = World(L);
		UBRShotSubsystem* Sh = W->GetSubsystem<UBRShotSubsystem>();
		if (!Sh || !GEngine)
		{
			return luaL_error(L, "br.fire: shooting is not available");
		}
		const int32 Before = Sh->GetShotCount();
		GEngine->Exec(W, *FString::Printf(TEXT("br.Fire %s %.2f %.2f %.2f %.2f %.2f %.2f"), *Gun, From.X, From.Y, From.Z, To.X, To.Y, To.Z));
		const int32 After = Sh->GetShotCount();
		if (After == Before)
		{
			lua_pushnil(L);
			lua_pushliteral(L, "shot not fired (unknown gun? p17 ar15 m700 m82)");
			return 2;
		}
		lua_pushinteger(L, After);
		return 1;
	}

	int B_fx(lua_State* L)
	{
		const char* Kind = luaL_checkstring(L, 1);
		const FVector P = CheckVec(L, 2, "br.fx");
		UWorld* W = World(L);
		FVector N = FVector::UpVector;
		double Energy = 1500.0, Size = 30.0;
		FString Surface = TEXT("dirt"), Mat = TEXT("concrete");
		if (lua_type(L, 3) == LUA_TTABLE)
		{
			lua_getfield(L, 3, "normal");
			if (!lua_isnil(L, -1))
			{
				ScriptReadVec(L, -1, N);
			}
			lua_getfield(L, 3, "energy");
			Energy = luaL_optnumber(L, -1, Energy);
			lua_getfield(L, 3, "size");
			Size = luaL_optnumber(L, -1, Size);
			lua_getfield(L, 3, "surface");
			if (lua_type(L, -1) == LUA_TSTRING) Surface = Str(L, -1).ToLower();
			lua_getfield(L, 3, "material");
			if (lua_type(L, -1) == LUA_TSTRING) Mat = Str(L, -1);
			lua_pop(L, 5);
		}
		N = N.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
		if (FCStringAnsi::Stricmp(Kind, "impact") == 0)
		{
			UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>();
			if (Fx)
			{
				static const TMap<FString, EBRSurface> Surfaces = {
					{TEXT("dirt"), EBRSurface::Dirt}, {TEXT("grass"), EBRSurface::Grass}, {TEXT("gravel"), EBRSurface::Gravel},
					{TEXT("wood"), EBRSurface::Wood}, {TEXT("concrete"), EBRSurface::Concrete}, {TEXT("steel"), EBRSurface::Steel},
					{TEXT("paper"), EBRSurface::Paper}};
				const EBRSurface* Sf = Surfaces.Find(Surface);
				Fx->Impact(Sf ? *Sf : EBRSurface::Dirt, P, N, -N, DistFromPlayer(W, P), static_cast<float>(FMath::Clamp(Energy, 1.0, 50000.0)));
			}
			return 0;
		}
		if (FCStringAnsi::Stricmp(Kind, "break") == 0)
		{
			const FBRMaterialDef& D = BRData::ResolveMaterial(FName(*Mat), EBRDestMat::Concrete);
			BRDestFx::Break(W, D.Archetype, P, static_cast<float>(FMath::Clamp(Size, 1.0, 500.0)));
			return 0;
		}
		return luaL_error(L, "br.fx: kind must be 'impact' (opts.surface = dirt|grass|gravel|wood|concrete|steel|paper) or 'break' (opts.material)");
	}

	int B_sound(lua_State* L)
	{
		const char* NameC = luaL_checkstring(L, 1);
		const FVector P = CheckVec(L, 2, "br.sound");
		const double Vol = FMath::Clamp(luaL_optnumber(L, 3, 1.0), 0.0, 4.0);
		const double Pitch = FMath::Clamp(luaL_optnumber(L, 4, 1.0), 0.2, 4.0);
		const FString Name = UTF8_TO_TCHAR(NameC);
		if (!SafeToken(Name))
		{
			return luaL_error(L, "br.sound: bad sound name");
		}
		if (UBRFxSubsystem* Fx = World(L)->GetSubsystem<UBRFxSubsystem>())
		{
			Fx->Play3D(Name, P, static_cast<float>(Vol), static_cast<float>(Pitch));
		}
		return 0;
	}

	int B_after(lua_State* L)
	{
		const double Delay = luaL_checknumber(L, 1);
		luaL_checktype(L, 2, LUA_TFUNCTION);
		const int32 Id = Sys(L)->AddTimer(Delay, 0.0, 2);
		if (Id == 0)
		{
			return luaL_error(L, "br.after: too many timers");
		}
		lua_pushinteger(L, Id);
		return 1;
	}

	int B_every(lua_State* L)
	{
		const double Interval = luaL_checknumber(L, 1);
		luaL_checktype(L, 2, LUA_TFUNCTION);
		const double First = luaL_optnumber(L, 3, Interval);
		const int32 Id = Sys(L)->AddTimer(First, FMath::Max(0.02, Interval), 2);
		if (Id == 0)
		{
			return luaL_error(L, "br.every: too many timers");
		}
		lua_pushinteger(L, Id);
		return 1;
	}

	int B_cancel(lua_State* L)
	{
		lua_pushboolean(L, Sys(L)->RemoveListener(static_cast<int32>(luaL_checkinteger(L, 1))));
		return 1;
	}

	int B_on(lua_State* L)
	{
		const char* Ev = luaL_checkstring(L, 1);
		luaL_checktype(L, 2, LUA_TFUNCTION);
		if (FCStringAnsi::Strcmp(Ev, "tick") != 0 && FCStringAnsi::Strcmp(Ev, "shot") != 0)
		{
			return luaL_error(L, "br.on: event must be 'tick' (dt) or 'shot' (shot card)");
		}
		lua_pushinteger(L, Sys(L)->AddListener(FName(UTF8_TO_TCHAR(Ev)), 2));
		return 1;
	}

	int B_material(lua_State* L)
	{
		const FBRMaterialDef* D = BRData::FindMaterial(FName(UTF8_TO_TCHAR(luaL_checkstring(L, 1))));
		if (!D)
		{
			return 0;
		}
		Sys(L)->PushJsonObject(L, D->Json);
		PushStr(L, BRData::ArchetypeName(D->Archetype));
		lua_setfield(L, -2, "archetype");
		lua_pushnumber(L, D->Strength);
		lua_setfield(L, -2, "strength");
		lua_pushnumber(L, D->DensityKgM3);
		lua_setfield(L, -2, "density");
		return 1;
	}

	int B_spec(lua_State* L)
	{
		const FBRSpawnDef* D = BRData::FindSpawnable(FName(UTF8_TO_TCHAR(luaL_checkstring(L, 1))));
		if (!D)
		{
			return 0;
		}
		Sys(L)->PushJsonObject(L, D->Json);
		return 1;
	}

	int B_materials(lua_State* L)
	{
		TArray<FName> Ids = BRData::MaterialIds();
		Ids.Sort(FNameLexicalLess());
		lua_createtable(L, Ids.Num(), 0);
		for (int32 I = 0; I < Ids.Num(); ++I)
		{
			PushStr(L, Ids[I].ToString());
			lua_rawseti(L, -2, I + 1);
		}
		return 1;
	}

	int B_spawnables(lua_State* L)
	{
		const TArray<FName> Ids = BRData::SpawnableIds();
		lua_createtable(L, Ids.Num(), 0);
		for (int32 I = 0; I < Ids.Num(); ++I)
		{
			PushStr(L, Ids[I].ToString());
			lua_rawseti(L, -2, I + 1);
		}
		return 1;
	}

	int B_cmd(lua_State* L)
	{
		const FString Cmd = FString(UTF8_TO_TCHAR(luaL_checkstring(L, 1))).TrimStartAndEnd();
		// A script must not queue a second console command or give the screenshot writer a path.
		int32 End = 0;
		while (End < Cmd.Len() && !FChar::IsWhitespace(Cmd[End])) ++End;
		const FString Verb = Cmd.Left(End).ToLower();
		if (!Verb.StartsWith(TEXT("br.")) || Verb == TEXT("br.at") || Verb == TEXT("br.lua.reset") ||
		    Verb == TEXT("br.shot") || Verb == TEXT("br.perf.shot") ||
		    Cmd.Contains(TEXT("|")) || Cmd.Contains(TEXT("\n")) || Cmd.Contains(TEXT("\r")))
		{
			return luaL_error(L, "br.cmd: expected a single game command without scheduling, screenshots or Lua reset");
		}
		FStringOutputDevice Out;
		const bool bOk = GEngine && GEngine->Exec(World(L), *Cmd, Out);
		PushStr(L, Out);
		lua_pushboolean(L, bOk);
		return 2;
	}

	int B_shots(lua_State* L)
	{
		const TArray<FBRShotCard>& Shots = Sys(L)->RecentShots();
		UBRScriptSubsystem* S = Sys(L);
		lua_createtable(L, Shots.Num(), 0);
		for (int32 I = 0; I < Shots.Num(); ++I)
		{
			const FBRShotCard& C = Shots[Shots.Num() - 1 - I];
			lua_createtable(L, 0, 6);
			lua_pushinteger(L, C.N);
			lua_setfield(L, -2, "n");
			PushStr(L, C.Gun);
			lua_setfield(L, -2, "gun");
			PushStr(L, C.Result);
			lua_setfield(L, -2, "result");
			S->PushVec(L, C.ImpactCm);
			lua_setfield(L, -2, "impact");
			lua_pushnumber(L, C.RangeM);
			lua_setfield(L, -2, "range");
			lua_pushnumber(L, C.ImpactVelMs);
			lua_setfield(L, -2, "speed");
			lua_rawseti(L, -2, I + 1);
		}
		return 1;
	}

	int B_status(lua_State* L)
	{
		PushStr(L, Sys(L)->Status());
		return 1;
	}

	const luaL_Reg GBrFuncs[] = {
		{"log", B_log}, {"say", B_say}, {"time", B_time}, {"clock", B_clock}, {"dt", B_dt}, {"player", B_player},
		{"spawn", B_spawn}, {"despawn", B_despawn}, {"objects", B_objects}, {"find", B_find}, {"get", B_get},
		{"raycast", B_raycast}, {"explode", B_explode}, {"fire", B_fire}, {"fx", B_fx}, {"sound", B_sound},
		{"after", B_after}, {"every", B_every}, {"cancel", B_cancel}, {"on", B_on}, {"off", B_cancel},
		{"material", B_material}, {"materials", B_materials}, {"spec", B_spec}, {"spawnables", B_spawnables},
		{"cmd", B_cmd}, {"shots", B_shots}, {"status", B_status},
		{nullptr, nullptr}};
}

namespace BRScriptApi
{
void Open(lua_State* L)
{
	luaL_newmetatable(L, "BRObj");
	lua_newtable(L);
	luaL_setfuncs(L, GObjMethods, 0);
	lua_pushcclosure(L, &O_index, 1);
	lua_setfield(L, -2, "__index");
	lua_pushcfunction(L, &O_newindex);
	lua_setfield(L, -2, "__newindex");
	lua_pushcfunction(L, &O_tostring);
	lua_setfield(L, -2, "__tostring");
	lua_pushboolean(L, 0);
	lua_setfield(L, -2, "__metatable");
	lua_pop(L, 1);

	lua_newtable(L);
	luaL_setfuncs(L, GBrFuncs, 0);
	lua_setglobal(L, "br");
}
}
