#include "Boom/BRBoomBehaviours.h"

#include "Boom/BRBoomFx.h"
#include "Boom/BRBoomSubsystem.h"
#include "Components/DynamicMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBoomB, Log, All);

using namespace BRBoomMesh;

BR_REGISTER_BEHAVIOUR("burst_fruit", UBRBurstFruitBehaviour)
BR_REGISTER_BEHAVIOUR("explosive", UBRExplosiveBehaviour)
BR_REGISTER_BEHAVIOUR("contact_shatter", UBRContactShatterBehaviour)

namespace
{
constexpr float GBoomBehSos = 343.0f;

void AutoTangents(AActor* A)
{
	if (UDynamicMeshComponent* D = A ? Cast<UDynamicMeshComponent>(A->GetRootComponent()) : nullptr)
	{
		D->SetTangentsType(EDynamicMeshComponentTangentsMode::AutoCalculated);
	}
}

float ListenerDelay(UBRBoomSubsystem* B, const FVector& P)
{
	return B && B->GetFx() ? FVector::Dist(P, B->GetFx()->Listener()) / 100.0f / GBoomBehSos : 0.0f;
}
}

// ─── burst_fruit ─────────────────────────────────────────────────────────────────────────────────────────────────────
UBRBurstFruitBehaviour::UBRBurstFruitBehaviour()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	Priority = 10;
}

UBRBoomSubsystem* UBRBurstFruitBehaviour::Boom() const
{
	return GetWorld() ? GetWorld()->GetSubsystem<UBRBoomSubsystem>() : nullptr;
}

double UBRBurstFruitBehaviour::K(const TCHAR* Key, double Def) const
{
	return UBRBoomSubsystem::Knob(P, TEXT("fruit"), Key, Def);
}

void UBRBurstFruitBehaviour::Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec)
{
	P = Params ? Params : MakeShared<FJsonObject>();
	AutoTangents(GetOwner());
	// the convex hull is enough for traces / physics; no trimesh re-cook on every bullet hole
	if (UDynamicMeshComponent* D = GetOwner() ? Cast<UDynamicMeshComponent>(GetOwner()->GetRootComponent()) : nullptr)
	{
		D->bEnableComplexCollision = false;
		D->CollisionType = ECollisionTraceFlag::CTF_UseSimpleAsComplex;   // complex (bullet) traces hit the hull
		D->UpdateCollision(false);
	}
}

bool UBRBurstFruitBehaviour::EnsureShape()
{
	if (bShape)
	{
		return true;
	}
	UDynamicMeshComponent* D = GetOwner() ? Cast<UDynamicMeshComponent>(GetOwner()->GetRootComponent()) : nullptr;
	if (!D)
	{
		return false;
	}
	// the generator's mesh: long axis X, resting point at the origin -> semi-axes and centre from the local bounds
	const UE::Geometry::FAxisAlignedBox3d B = D->GetDynamicMesh()->GetMeshRef().GetBounds();
	if (B.IsEmpty())
	{
		return false;
	}
	Shape.A = static_cast<float>(B.Width() * 0.5);
	Shape.B = static_cast<float>(B.Height() * 0.5);
	Shape.C = static_cast<float>(B.Depth() * 0.5) / 0.982f;
	Shape.Seed = static_cast<int32>(GetTypeHash(GetOwner()->GetName()) & 0xffff);
	CentreL = FVector3f(FVector(B.Center()));
	CentreL.Z = MelonCentreZ(Shape);
	bShape = true;
	return true;
}

FTransform UBRBurstFruitBehaviour::CentreXf() const
{
	const USceneComponent* R = GetOwner() ? GetOwner()->GetRootComponent() : nullptr;
	const FTransform X = R ? R->GetComponentTransform() : FTransform::Identity;
	return FTransform(FVector(CentreL)) * FTransform(X.GetRotation(), X.GetLocation());
}

FBRHitResponse UBRBurstFruitBehaviour::OnBulletHit(const FHitResult& Hit, const FBRDestHit& B, float DistM)
{
	FBRHitResponse R;
	AActor* A = GetOwner();
	UDynamicMeshComponent* Dm = A ? Cast<UDynamicMeshComponent>(A->GetRootComponent()) : nullptr;
	UBRBoomSubsystem* Bm = Boom();
	if (bGone || !Dm || !Bm || !EnsureShape())
	{
		return R;
	}
	const double T0 = FPlatformTime::Seconds();
	R.bHandled = true;
	R.bPerforated = true;
	const FVector Dir = B.Dir.GetSafeNormal();
	R.ExitDir = Dir;
	R.ExitSpeedMs = B.SpeedMs;
	R.ExitPointCm = FVector(Hit.ImpactPoint) + Dir * 45.0f;
	const FTransform Xf = CentreXf();
	const FVector O = FVector(Hit.ImpactPoint) - Dir * 60.0f;
	const FVector3f Ol(Xf.InverseTransformPosition(O));
	const FVector3f Dl(Xf.InverseTransformVectorNoScale(Dir));
	float Ta = 0.0f, Tb = 0.0f;
	if (!RayMelon(Shape, Ol, Dl, Ta, Tb))
	{
		R.ExitPointCm = O + Dir * 120.0f;   // grazed the collision hull, missed the fruit
		return R;
	}
	const FVector3f El = Ol + Dl * Ta, Xl = Ol + Dl * Tb;
	const FVector EntryW = Xf.TransformPosition(FVector(El)), ExitW = Xf.TransformPosition(FVector(Xl));
	const float PathM = (Tb - Ta) / 100.0f;
	// terminal ballistics in a water-like fruit: drag nose-first over the neck, then yaw (and fragmentation of light fast
	// bullets above fragmentMs); energy left = exp(-2 k L), k = rho Cd A / 2m
	const float Rho = static_cast<float>(K(TEXT("densityKgM3"), 950.0));
	const float Mb = FMath::Max(B.MassKg, 0.0015f);
	const float V = FMath::Max(B.SpeedMs, 1.0f);
	const float E = B.EnergyJ > 0.0f ? B.EnergyJ : 0.5f * Mb * V * V;
	const float Dmm = B.DiameterM > 0.0f ? B.DiameterM : 0.008f;
	const float Area = PI * FMath::Square(Dmm * 0.5f);
	const float Neck = Mb > 0.02f ? static_cast<float>(K(TEXT("neckHeavyM"), 0.20)) : (V > 600.0f ? static_cast<float>(K(TEXT("neckRifleM"), 0.12)) : static_cast<float>(K(TEXT("neckPistolM"), 0.08)));
	const float Cd1 = static_cast<float>(K(TEXT("cdStable"), 0.3));
	const float Cd2 = V > 600.0f ? ((V > K(TEXT("fragmentMs"), 750.0) && Mb < 0.006f) ? static_cast<float>(K(TEXT("cdFragment"), 2.0)) : static_cast<float>(K(TEXT("cdYawRifle"), 0.9)))
	                             : static_cast<float>(K(TEXT("cdYawPistol"), 0.45));
	const float K1 = Rho * Cd1 * Area / (2.0f * Mb), K2 = Rho * Cd2 * Area / (2.0f * Mb);
	const float L1 = FMath::Min(PathM, Neck), L2 = FMath::Max(0.0f, PathM - Neck);
	const float Keep = FMath::Exp(-2.0f * K1 * L1) * FMath::Exp(-2.0f * K2 * L2);
	const float Edep = E * (1.0f - Keep);
	const float Vout = V * FMath::Sqrt(Keep);
	UPrimitiveComponent* Body = Dm;
	const float MassKg = Body->IsSimulatingPhysics() ? Body->GetMass() : static_cast<float>(MelonVolumeCm3(Shape) * 0.95 / 1000.0);
	Hits++;
	const float Es = (Edep + static_cast<float>(K(TEXT("damageCarry"), 0.6)) * DamageJ) / FMath::Max(0.5f, MassKg);   // J/kg; earlier hits weaken the rind
	DamageJ += Edep;
	int32 Tier = Es < K(TEXT("splitJkg"), 55.0) ? 0 : (Es < K(TEXT("burstJkg"), 120.0) ? 1 : (Es < K(TEXT("oblitJkg"), 350.0) ? 2 : 3));
	if (V < K(TEXT("minBurstMs"), 450.0))
	{
		Tier = FMath::Min(Tier, 1);   // handgun: no hydrostatic burst
	}
	R.ExitPointCm = ExitW + Dir * 0.5f;
	R.ExitSpeedMs = Vout;
	UE_LOG(LogBRBoomB, Display, TEXT("BRBOOM fruit hit %s %.0f m: v %.0f m/s E %.0f J m %.1f g d %.1f mm | path %.1f cm, deposited %.0f J (%.0f J/kg, total %.0f J) -> %s, exit %.0f m/s"),
	       *A->GetName(), DistM, V, E, Mb * 1000.0f, Dmm * 1000.0f, PathM * 100.0f, Edep, Es, DamageJ,
	       Tier == 0 ? TEXT("through-and-through") : (Tier == 1 ? TEXT("SPLIT") : (Tier == 2 ? TEXT("BURST") : TEXT("OBLITERATED"))), Vout);
	UBRBoomFx* Fx = Bm->GetFx();
	const float Delay = ListenerDelay(Bm, EntryW);
	if (Tier >= 1)
	{
		bGone = true;
		Bm->BurstFruit(A, Xf, Shape, Tier, Edep + 0.5f * (DamageJ - Edep), Dir, El, Xl, MassKg, Body->IsSimulatingPhysics() ? Body->GetPhysicsLinearVelocity() : FVector::ZeroVector, P);
		Fx->Play(Tier >= 2 ? TEXT("melon_burst") : TEXT("melon_hit"), EntryW, Tier >= 3 ? 2.4f : (Tier == 2 ? 1.8f : 1.4f), Tier >= 3 ? 0.85f : FMath::FRandRange(0.95f, 1.05f), Delay, true);
		return R;
	}
	// ── through-and-through: small entry, bigger exit blowout with rind flaps, cracks, juice; the fruit rocks
	const FVector3f DownL(Xf.InverseTransformVectorNoScale(FVector(0, 0, -1)));
	TArray<FDent> Dents;
	FDent In;
	In.Dir = El.GetSafeNormal();
	In.RadCm = FMath::Max(0.9f, Dmm * 100.0f * 1.1f);   // the ragged entry tear is a bit wider than the bullet; >= 1 grid cell
	In.DepthCm = static_cast<float>(K(TEXT("entryDepthCm"), 4.5));
	In.Dark = 0.9f;
	In.Wet = 0.35f;
	In.DownLocal = DownL;
	In.Seed = Hits * 31 + 1;
	FDent Out;
	Out.Dir = Xl.GetSafeNormal();
	Out.RadCm = FMath::Clamp(1.2f + static_cast<float>(K(TEXT("exitRadiusK"), 0.9)) * FMath::Sqrt(Edep / 40.0f), 1.5f, 6.0f);
	Out.DepthCm = FMath::Min(Out.RadCm * 1.05f, 6.5f);
	Out.Flap = 0.35f + 0.1f * Out.RadCm;
	Out.Dark = 0.4f;
	Out.Wet = 1.0f;
	Out.DownLocal = DownL;
	Out.Seed = Hits * 31 + 2;
	Dents.Add(In);
	Dents.Add(Out);
	// the dents are applied in the generator's local space (centre offset CentreL)
	Dm->EditMesh([&](UE::Geometry::FDynamicMesh3& M) { ApplyDents(M, CentreL, Dents); });
	const FVector OutN = (ExitW - Xf.GetLocation()).GetSafeNormal();
	if (Es > K(TEXT("crackJkg"), 18.0))
	{
		Fx->Decal(EBRBoomDecal::Crack, ExitW, OutN, Out.RadCm * FMath::FRandRange(5.0f, 7.0f), FMath::Clamp(Es / 40.0f, 0.5f, 1.0f), Dm, 5.0f);
	}
	if (Hits > 1)
	{
		Fx->Decal(EBRBoomDecal::Crack, EntryW, (EntryW - Xf.GetLocation()).GetSafeNormal(), 9.0f, 0.8f, Dm, 4.0f);
	}
	// momentum: the bullet loses Mb (V - Vout); the forward exit ejecta carries part of it away
	if (Body->IsSimulatingPhysics())
	{
		Body->AddImpulseAtLocation(Dir * Mb * (V - Vout) * static_cast<float>(K(TEXT("momentumFrac"), 0.6)) * 100.0f, EntryW);
	}
	const float Gz = Fx->GroundZ(ExitW, 400.0f);
	Bm->MelonSpray(ExitW, (Dir + OutN * 0.4f).GetSafeNormal(), FMath::Clamp(Edep / 220.0f, 0.4f, 1.6f), 0, Gz, P);
	{
		UBRBoomFx::FEmit Bs;   // back-splash at the entry
		Bs.Kind = UBRBoomFx::KChunk; Bs.Count = 10; Bs.Life = 1.2f; Bs.Spread = 0.7f; Bs.SpeedMin = 0.5f; Bs.SpeedMax = 2.5f;
		Bs.Size0 = Bs.Size1 = 0.004f; Bs.SizeRand = 0.4f; Bs.Drag = 0.5f; Bs.Grav = 9.81f; Bs.Stretch = 0.01f; Bs.GroundZ = Gz; Bs.Land = 1;
		Bs.C0 = Bs.C1 = UBRBoomSubsystem::KnobColor(P, TEXT("fruit"), TEXT("juiceColor"), FLinearColor(0.42f, 0.025f, 0.035f)); Bs.FadeIn = 0.0f; Bs.FadePow = 0.3f;
		Fx->Emit(Bs, EntryW, -Dir, FVector::ZeroVector);
	}
	for (int32 I = 0; I < 2 + static_cast<int32>(Edep / 150.0f); ++I)
	{
		const FVector Vv = (Dir + FMath::VRand() * 0.35f + FVector(0, 0, 0.15f)).GetSafeNormal() * FMath::FRandRange(250.0f, 650.0f);
		Bm->FleshChunk(ExitW + Dir * 2.0f, FMath::FRandRange(1.0f, 1.9f), Vv);
	}
	// juice runs out of the exit for a while; splat on whatever is behind / below
	LeakUntil = GetWorld()->GetTimeSeconds() + K(TEXT("leakS"), 7.0);
	LeakL = FVector(Xl);
	LeakDirL = FVector(Xl.GetSafeNormal());
	SetComponentTickEnabled(true);
	FHitResult Bh;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBoomSplat), true, A);
	if (Bm->GetDebrisHost())
	{
		Q.AddIgnoredActor(Bm->GetDebrisHost());   // the chunks just thrown out of the exit block ECC_Visibility
	}
	if (GetWorld()->LineTraceSingleByChannel(Bh, ExitW, ExitW + (Dir + FVector(0, 0, -0.6f)).GetSafeNormal() * 250.0f, ECC_Visibility, Q))
	{
		Fx->Decal(EBRBoomDecal::Juice, Bh.ImpactPoint, Bh.ImpactNormal, FMath::FRandRange(25.0f, 45.0f), 0.9f);
	}
	Fx->Play(TEXT("melon_hit"), EntryW, 1.2f, FMath::FRandRange(0.95f, 1.06f), Delay, true);
	UE_LOG(LogBRBoomB, Display, TEXT("BRBOOM fruit response %.2f ms"), (FPlatformTime::Seconds() - T0) * 1000.0);
	return R;
}

void UBRBurstFruitBehaviour::OnBlast(const FVector& PosCm, float TntKg, float Kpa, float ImpulsePaS)
{
	AActor* A = GetOwner();
	UPrimitiveComponent* Body = A ? Cast<UPrimitiveComponent>(A->GetRootComponent()) : nullptr;
	UBRBoomSubsystem* Bm = Boom();
	if (bGone || !Body || !Bm || !EnsureShape())
	{
		return;
	}
	const FTransform Xf = CentreXf();
	const FVector Ctr = Xf.GetLocation();
	const FVector D = (Ctr - PosCm).GetSafeNormal();
	const float MassKg = Body->IsSimulatingPhysics() ? Body->GetMass() : 6.8f;
	if (Kpa > K(TEXT("blastSplitKPa"), 70.0))
	{
		// overpressure crushes the fruit from the side facing the charge
		const float Es = Kpa * static_cast<float>(K(TEXT("blastJkgPerKPa"), 1.2));
		const int32 Tier = Es > K(TEXT("oblitJkg"), 350.0) ? 3 : (Es > K(TEXT("burstJkg"), 120.0) ? 2 : 1);
		bGone = true;
		const FVector3f Dl(Xf.InverseTransformVectorNoScale(D));
		// the pieces are born in this blast: registered as fragments once its front passed (no second load by the same blast)
		Bm->BurstFruit(A, Xf, Shape, Tier, Es * MassKg, D, -Dl * Shape.B, Dl * Shape.B, MassKg, Body->IsSimulatingPhysics() ? Body->GetPhysicsLinearVelocity() : FVector::ZeroVector, P,
		               static_cast<float>(K(TEXT("blastRegisterDelayS"), 0.3)));
		Bm->GetFx()->Play(TEXT("melon_burst"), Ctr, 1.4f, 0.9f, ListenerDelay(Bm, Ctr), true);
		return;
	}
	if (Body->IsSimulatingPhysics())
	{
		const float Dv = ImpulsePaS * PI * Shape.B * Shape.A / 10000.0f / FMath::Max(0.5f, MassKg);   // m/s, side area of the fruit
		Body->AddImpulse((D + FVector(0, 0, 0.25f)).GetSafeNormal() * FMath::Min(Dv, 30.0f) * MassKg * 100.0f);
	}
	if (Kpa > K(TEXT("blastCrackKPa"), 25.0))
	{
		Bm->GetFx()->Decal(EBRBoomDecal::Crack, Ctr - D * Shape.B, -D, 14.0f, FMath::Clamp(Kpa / 60.0f, 0.4f, 1.0f), Body, 6.0f);
	}
}

void UBRBurstFruitBehaviour::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	UBRBoomSubsystem* Bm = Boom();
	const USceneComponent* R = GetOwner() ? GetOwner()->GetRootComponent() : nullptr;
	if (bGone || !Bm || !R || GetWorld()->GetTimeSeconds() > LeakUntil)
	{
		SetComponentTickEnabled(false);
		return;
	}
	if (FMath::FRand() > DeltaTime * 14.0f)
	{
		return;
	}
	const FTransform Xf = CentreXf();
	const FVector Pp = Xf.TransformPosition(LeakL);
	UBRBoomFx::FEmit D;
	D.Kind = UBRBoomFx::KChunk; D.Count = 1; D.Life = 1.5f; D.Spread = 0.2f; D.SpeedMin = 0.05f; D.SpeedMax = 0.4f; D.Size0 = D.Size1 = 0.004f; D.SizeRand = 0.3f;
	D.Grav = 9.81f; D.Drag = 0.2f; D.Stretch = 0.02f; D.Land = 1; D.GroundZ = Bm->GetFx()->GroundZ(Pp, 300.0f);
	D.C0 = D.C1 = UBRBoomSubsystem::KnobColor(P, TEXT("fruit"), TEXT("juiceColor"), FLinearColor(0.42f, 0.025f, 0.035f)) * 0.9f; D.FadeIn = 0.0f; D.FadePow = 0.2f;
	Bm->GetFx()->Emit(D, Pp, Xf.TransformVectorNoScale(LeakDirL), FVector::ZeroVector);
}

// ─── explosive ───────────────────────────────────────────────────────────────────────────────────────────────────────
UBRExplosiveBehaviour::UBRExplosiveBehaviour()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	Priority = 20;
}

UBRBoomSubsystem* UBRExplosiveBehaviour::Boom() const
{
	return GetWorld() ? GetWorld()->GetSubsystem<UBRBoomSubsystem>() : nullptr;
}

double UBRExplosiveBehaviour::K(const TCHAR* Key, double Def) const
{
	return UBRBoomSubsystem::Knob(P, TEXT("charge"), Key, Def);
}

void UBRExplosiveBehaviour::Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec)
{
	P = Params ? Params : MakeShared<FJsonObject>();
	// TNT equivalent: tntKg, else lb x 0.4536 x tntFactor (binary AN / Al: ~0.9)
	const double Lb = BRData::Num(P, TEXT("lb"), 1.0);
	TntKg = static_cast<float>(BRData::Num(P, TEXT("tntKg"), Lb * 0.4536 * K(TEXT("tntFactor"), 0.9)));
	bBucket = BRData::Bool(Spec, TEXT("shape.bucket"), false);
	RadiusCm = static_cast<float>(BRData::Num(Spec, TEXT("shape.radiusCm"), bBucket ? 14.0 : 4.6));
	HeightCm = static_cast<float>(BRData::Num(Spec, TEXT("shape.heightCm"), bBucket ? 30.0 : 11.5));
	AutoTangents(GetOwner());
}

FVector UBRExplosiveBehaviour::Centre() const
{
	const USceneComponent* R = GetOwner() ? GetOwner()->GetRootComponent() : nullptr;
	return R ? R->GetComponentTransform().TransformPosition(FVector(0, 0, HeightCm * 0.5f)) : FVector::ZeroVector;
}

FBRHitResponse UBRExplosiveBehaviour::OnBulletHit(const FHitResult& Hit, const FBRDestHit& B, float DistM)
{
	FBRHitResponse R;
	UBRBoomSubsystem* Bm = Boom();
	AActor* A = GetOwner();
	if (!Bm || !A)
	{
		return R;
	}
	R.bHandled = true;
	const FVector Dir = B.Dir.GetSafeNormal();
	R.ExitDir = Dir;
	if (bGone)
	{
		R.bPerforated = true;
		R.ExitSpeedMs = B.SpeedMs;
		R.ExitPointCm = FVector(Hit.ImpactPoint) + Dir * 30.0f;
		return R;
	}
	// binary targets need a high-velocity rifle impact (~2000 fps); minImpactMs..sureImpactMs is the uncertain band
	const float V = B.SpeedMs;
	const bool bRifle = B.MassKg * 1000.0f >= K(TEXT("minBulletG"), 2.0);
	const float Lo = static_cast<float>(K(TEXT("minImpactMs"), 580.0)), Hi = static_cast<float>(K(TEXT("sureImpactMs"), 640.0));
	const float Pd = bRifle ? FMath::Clamp((V - Lo) / FMath::Max(1.0f, Hi - Lo), 0.0f, 1.0f) : 0.0f;
	const bool bDet = Pd >= 1.0f || (Pd > 0.0f && FMath::FRand() < Pd);
	UE_LOG(LogBRBoomB, Display, TEXT("BRBOOM charge hit %s (%.2f kg TNT) %.0f m: impact %.0f m/s (%.0f J, %.1f g) -> %s"), *A->GetName(), TntKg, DistM, V, B.EnergyJ, B.MassKg * 1000.0f,
	       bDet ? TEXT("DETONATION") : TEXT("no detonation (hole, powder spills)"));
	if (bDet)
	{
		R.bPerforated = false;
		Detonate();
		return R;
	}
	// a hole in the container, powder trickles out, the jar is knocked
	UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(A->GetRootComponent());
	UBRBoomFx* Fx = Bm->GetFx();
	const FVector In = Hit.ImpactPoint;
	const FVector Out = In + Dir * RadiusCm * 1.9f;
	const FVector Ctr = Centre();
	++Holes;
	Fx->Decal(EBRBoomDecal::Hole, In, (In - Ctr).GetSafeNormal2D(), FMath::Max(1.0f, B.DiameterM * 160.0f), 1.0f, Body, 1.5f);
	Fx->Decal(EBRBoomDecal::Hole, Out, (Out - Ctr).GetSafeNormal2D(), FMath::Max(1.4f, B.DiameterM * 260.0f), 1.0f, Body, 1.5f);
	const FVector Low = In.Z < Out.Z ? In : Out;
	LeakL = A->GetRootComponent()->GetComponentTransform().InverseTransformPosition(Low);
	LeakUntil = GetWorld()->GetTimeSeconds() + K(TEXT("leakS"), 5.0) * PowderLeft;
	PowderLeft *= 0.6f;
	SetComponentTickEnabled(true);
	const FLinearColor Pc = UBRBoomSubsystem::KnobColor(P, TEXT("charge"), TEXT("powderColor"), FLinearColor(0.78f, 0.78f, 0.76f));
	UBRBoomFx::FEmit Pd2;   // powder blown out of the exit hole
	Pd2.Kind = UBRBoomFx::KChunk; Pd2.Count = 35; Pd2.Life = 1.2f; Pd2.Spread = 0.5f; Pd2.SpeedMin = 1.0f; Pd2.SpeedMax = 6.0f; Pd2.Size0 = Pd2.Size1 = 0.003f; Pd2.SizeRand = 0.5f;
	Pd2.Drag = 2.0f; Pd2.Grav = 9.81f; Pd2.Land = 2; Pd2.GroundZ = Fx->GroundZ(Out, 300.0f); Pd2.C0 = Pd2.C1 = Pc; Pd2.FadeIn = 0.0f; Pd2.FadePow = 0.3f;
	Fx->Emit(Pd2, Out, Dir, FVector::ZeroVector);
	UBRBoomFx::FEmit Pf = Pd2;
	Pf.Kind = UBRBoomFx::KSmoke; Pf.Count = 4; Pf.Life = 1.6f; Pf.SpeedMax = 2.5f; Pf.Size0 = 0.03f; Pf.Size1 = 0.25f; Pf.Grav = 0.0f; Pf.Drag = 5.0f; Pf.Land = 0;
	Pf.Alpha = 0.35f; Pf.Wind = Fx->WindAt(Out) * 0.6f; Pf.C0 = Pf.C1 = Pc * 1.05f;
	Fx->Emit(Pf, Out, Dir, FVector::ZeroVector);
	const float Vout = V * static_cast<float>(K(TEXT("exitSpeedFrac"), 0.88));
	if (Body && Body->IsSimulatingPhysics())
	{
		Body->AddImpulseAtLocation(Dir * B.MassKg * (V - Vout) * 0.8f * 100.0f, In);
	}
	Fx->Play(TEXT("jar_hit"), In, 1.0f, FMath::FRandRange(0.95f, 1.08f), ListenerDelay(Bm, In), true);
	R.bPerforated = true;
	R.ExitPointCm = Out + Dir * 0.5f;
	R.ExitSpeedMs = Vout;
	return R;
}

void UBRExplosiveBehaviour::Detonate()
{
	UBRBoomSubsystem* Bm = Boom();
	AActor* A = GetOwner();
	if (bGone || !Bm || !A)
	{
		return;
	}
	bGone = true;
	const FVector Pos = Centre();
	UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(A->GetRootComponent());
	const FVector Vel = Body && Body->IsSimulatingPhysics() ? Body->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	A->SetActorHiddenInGame(true);
	if (Body) Body->SetSimulatePhysics(false);   // W11 FLOAT: physics off before collision off ("Invalid Simulate Options")
	A->SetActorEnableCollision(false);
	Bm->ChargeFragments(Pos, TntKg, RadiusCm, bBucket, Vel, P);
	Bm->Explode(Pos, TntKg);
	A->Destroy();
}

void UBRExplosiveBehaviour::OnBlast(const FVector& PosCm, float DonorKg, float Kpa, float ImpulsePaS)
{
	UBRBoomSubsystem* Bm = Boom();
	if (bGone || bPending || !Bm)
	{
		return;
	}
	const FVector C = Centre();
	const float R = FVector::Dist(C, PosCm) / 100.0f;
	if (R < 0.02f)
	{
		return;   // its own blast
	}
	const float Z = R / FMath::Pow(FMath::Max(DonorKg, 1e-3f), 1.0f / 3.0f);
	if (Z < K(TEXT("sympatheticZ"), 0.9))
	{
		// sympathetic detonation: initiated by the donor's shock (fractions of a ms later)
		bPending = true;
		TWeakObjectPtr<UBRExplosiveBehaviour> Self(this);
		Bm->Schedule(UBRBoomSubsystem::ArrivalS(R, DonorKg) + 0.001f, [Self]() { if (Self.IsValid()) Self->Detonate(); });
		UE_LOG(LogBRBoomB, Display, TEXT("BRBOOM sympathetic detonation of %s (%.2f m, Z %.2f)"), *GetOwner()->GetName(), R, Z);
		return;
	}
	UPrimitiveComponent* Body = GetOwner() ? Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent()) : nullptr;
	if (Body && Body->IsSimulatingPhysics() && Kpa > K(TEXT("knockKPa"), 8.0))
	{
		const float Area = 2.0f * RadiusCm * HeightCm / 10000.0f;
		const float Dv = FMath::Min(ImpulsePaS * Area / FMath::Max(0.05f, Body->GetMass()), 40.0f);
		Body->AddImpulse(((C - PosCm).GetSafeNormal() + FVector(0, 0, 0.3f)).GetSafeNormal() * Dv * Body->GetMass() * 100.0f);
	}
}

void UBRExplosiveBehaviour::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	UBRBoomSubsystem* Bm = Boom();
	const USceneComponent* R = GetOwner() ? GetOwner()->GetRootComponent() : nullptr;
	if (bGone || !Bm || !R || GetWorld()->GetTimeSeconds() > LeakUntil)
	{
		SetComponentTickEnabled(false);
		return;
	}
	if (FMath::FRand() > DeltaTime * 30.0f)
	{
		return;
	}
	UBRBoomFx* Fx = Bm->GetFx();
	const FVector Pp = R->GetComponentTransform().TransformPosition(LeakL);
	UBRBoomFx::FEmit D;
	D.Kind = UBRBoomFx::KChunk; D.Count = 3; D.Life = 1.2f; D.Spread = 0.4f; D.SpeedMin = 0.05f; D.SpeedMax = 0.3f; D.Size0 = D.Size1 = 0.0025f; D.SizeRand = 0.4f;
	D.Grav = 9.81f; D.Drag = 0.5f; D.Land = 2; D.GroundZ = Fx->GroundZ(Pp, 300.0f);
	D.C0 = D.C1 = UBRBoomSubsystem::KnobColor(P, TEXT("charge"), TEXT("powderColor"), FLinearColor(0.78f, 0.78f, 0.76f)); D.FadeIn = 0.0f; D.FadePow = 0.2f;
	Fx->Emit(D, Pp, FVector(0, 0, -1), FVector::ZeroVector);
	if (FMath::FRand() < DeltaTime * 0.6f)
	{
		Fx->Decal(EBRBoomDecal::Powder, FVector(Pp.X, Pp.Y, D.GroundZ), FVector::UpVector, FMath::FRandRange(10.0f, 18.0f), 0.8f);
	}
}

// ─── contact_shatter ─────────────────────────────────────────────────────────────────────────────────────────────────
void UBRContactShatterBehaviour::Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec)
{
	P = Params ? Params : MakeShared<FJsonObject>();
	AutoTangents(GetOwner());
}

void UBRContactShatterBehaviour::OnBlast(const FVector& PosCm, float TntKg, float Kpa, float ImpulsePaS)
{
	AActor* A = GetOwner();
	UBRBoomSubsystem* Bm = GetWorld() ? GetWorld()->GetSubsystem<UBRBoomSubsystem>() : nullptr;
	if (bDone || !A || !Bm)
	{
		return;
	}
	// distance from the charge to the closest point of the stand (not its pivot on the ground)
	FVector O, E;
	A->GetActorBounds(true, O, E);
	const FBox Bx(O - E, O + E);
	const float D = FMath::Sqrt(Bx.ComputeSquaredDistanceToPoint(PosCm));
	const float W13 = FMath::Pow(FMath::Max(TntKg, 1e-3f), 1.0f / 3.0f);
	if (D < UBRBoomSubsystem::Knob(P, TEXT("stand"), TEXT("contactCm"), 35.0) * W13)
	{
		bDone = true;
		Bm->ShatterStand(A, PosCm, TntKg, P);
	}
}
