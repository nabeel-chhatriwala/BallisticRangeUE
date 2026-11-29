// W4 WOUND: JSON tables -> plain structs (see BRWoundData.h).
#include "Human/BRWoundData.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRWoundData, Log, All);

namespace BRWoundDataLocal
{
	TSharedPtr<FJsonObject> HumanJson(const TCHAR* Name, FString& Errors)
	{
		FString Err;
		TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / Name, &Err);
		if (!J.IsValid())
		{
			Errors += FString::Printf(TEXT("%s: %s; "), Name, Err.IsEmpty() ? TEXT("missing") : *Err);
		}
		return J;
	}
	float F(const TSharedPtr<FJsonObject>& O, const TCHAR* Path, float Def) { return static_cast<float>(BRData::Num(O, Path, Def)); }
	FName N(const TSharedPtr<FJsonObject>& O, const TCHAR* Path, const TCHAR* Def = TEXT(""))
	{
		const FString S = BRData::Str(O, Path, Def);
		return S.IsEmpty() ? NAME_None : FName(*S);
	}
	FVector V3(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, const FVector& Def)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (!O.IsValid() || !O->TryGetArrayField(Key, A) || A->Num() < 3)
		{
			return Def;
		}
		return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
	}

	void ParseTissues(FBRWoundDataSet& D, const TSharedPtr<FJsonObject>& J)
	{
		const TSharedPtr<FJsonObject> T = BRData::Obj(J, TEXT("tissues"));
		if (T.IsValid())
		{
			for (const auto& KV : T->Values)
			{
				const TSharedPtr<FJsonObject> O = KV.Value.IsValid() ? KV.Value->AsObject() : nullptr;
				if (!O.IsValid())
				{
					continue;
				}
				FBRTissueDef Td;
				Td.Id = FName(*KV.Key);
				Td.Class = BRWoundData::ParseTissueClass(BRData::Str(O, TEXT("class"), TEXT("Muscle")));
				Td.Rho = F(O, TEXT("rho"), Td.Rho);
				Td.R = F(O, TEXT("R"), Td.R);
				Td.FailStrain = F(O, TEXT("failStrain"), Td.FailStrain);
				Td.Ec = FMath::Max(0.05f, F(O, TEXT("ec"), Td.Ec));
				Td.OozeMlMinCm2 = F(O, TEXT("oozeMlMinCm2"), 0.f);
				Td.bBone = BRData::Bool(O, TEXT("bone"), Td.Class == EBRTissue::CorticalBone || Td.Class == EBRTissue::CancellousBone);
				Td.bSoft = BRData::Bool(O, TEXT("soft"), Td.Class != EBRTissue::Clothing);
				D.Tissues.Add(Td.Id, Td);
			}
		}
		const TSharedPtr<FJsonObject> B = BRData::Obj(J, TEXT("bone"));
		FBRBoneParams& P = D.Bone;
		P.FractureMs = F(B, TEXT("fractureMs"), P.FractureMs);
		P.FractureJ = F(B, TEXT("fractureJ"), P.FractureJ);
		P.SecFragCmPerSqrtJ = F(B, TEXT("secFragCmPerSqrtJ"), P.SecFragCmPerSqrtJ);
		P.SecFragMaxCm = F(B, TEXT("secFragMaxCm"), P.SecFragMaxCm);
		P.SecFragLenCm = F(B, TEXT("secFragLenCm"), P.SecFragLenCm);
		P.DeflectDeg = F(B, TEXT("deflectDeg"), P.DeflectDeg);
		P.DeflectRefMs = F(B, TEXT("deflectRefMs"), P.DeflectRefMs);
		P.DeflectMaxDeg = F(B, TEXT("deflectMaxDeg"), P.DeflectMaxDeg);
		P.bYawOnStrike = BRData::Bool(B, TEXT("yawOnStrike"), true);
	}

	void ParseCartridges(FBRWoundDataSet& D, const TSharedPtr<FJsonObject>& J)
	{
		const TSharedPtr<FJsonObject> T = BRData::Obj(J, TEXT("cartridges"));
		if (T.IsValid())
		{
			for (const auto& KV : T->Values)
			{
				const TSharedPtr<FJsonObject> O = KV.Value.IsValid() ? KV.Value->AsObject() : nullptr;
				if (!O.IsValid())
				{
					continue;
				}
				FBRCartridgeDef C;
				C.Id = FName(*KV.Key);
				C.Caliber = N(O, TEXT("caliber"));
				C.Gun = N(O, TEXT("gun"));
				C.MassKg = F(O, TEXT("massKg"), C.MassKg);
				C.DiameterM = F(O, TEXT("diameterM"), C.DiameterM);
				C.LengthM = F(O, TEXT("lengthM"), C.LengthM);
				C.CdNose = F(O, TEXT("cdNose"), C.CdNose);
				C.CdSide = F(O, TEXT("cdSide"), C.CdSide);
				C.CdBase = F(O, TEXT("cdBase"), C.CdBase);
				C.NeckCm = F(O, TEXT("neckCm"), C.NeckCm);
				C.YawRateDegCm = F(O, TEXT("yawRateDegCm"), C.YawRateDegCm);
				C.YawMaxDeg = F(O, TEXT("yawMaxDeg"), C.YawMaxDeg);
				C.TcMaxCal = F(O, TEXT("tcMaxCal"), C.TcMaxCal);
				C.ClothNeckCm = F(O, TEXT("clothNeckCm"), C.ClothNeckCm);
				C.bHandgun = BRData::Bool(O, TEXT("handgun"), false);
				C.bTest = BRData::Bool(O, TEXT("test"), false);
				if (const TSharedPtr<FJsonObject> E = BRData::Obj(O, TEXT("expand")))
				{
					C.bExpand = true;
					C.ExpRatio = F(E, TEXT("ratio"), 1.5f);
					C.ExpLenCm = FMath::Max(0.1f, F(E, TEXT("lenCm"), 3.f));
					C.ExpCd = F(E, TEXT("cd"), 0.4f);
					C.ExpVMin = F(E, TEXT("vMin"), 200.f);
				}
				if (const TSharedPtr<FJsonObject> Fr = BRData::Obj(O, TEXT("frag")))
				{
					C.bFrag = true;
					C.FragVLo = F(Fr, TEXT("vLo"), 760.f);
					C.FragVHi = F(Fr, TEXT("vHi"), 820.f);
					C.FragYawDeg = F(Fr, TEXT("yawDeg"), 70.f);
					C.FragRetained = FMath::Clamp(F(Fr, TEXT("retained"), 0.6f), 0.05f, 1.f);
					C.FragDepthCm = FMath::Max(0.5f, F(Fr, TEXT("depthCm"), 6.f));
					C.FragZoneCm = F(Fr, TEXT("zoneCm"), 3.f);
				}
				if (const TSharedPtr<FJsonObject> A = BRData::Obj(O, TEXT("anchor")))
				{
					C.AnchorV = F(A, TEXT("v"), 0.f);
					C.AnchorPeakN = F(A, TEXT("peakN"), 0.f);
					C.AnchorE15 = F(A, TEXT("e15J"), 0.f);
					C.AnchorDepthLo = F(A, TEXT("depthCmLo"), 0.f);
					C.AnchorDepthHi = F(A, TEXT("depthCmHi"), 0.f);
					C.AnchorMaxCavLo = F(A, TEXT("maxCavityCmLo"), 0.f);
					C.AnchorMaxCavHi = F(A, TEXT("maxCavityCmHi"), 0.f);
					C.AnchorPermLoMm = F(A, TEXT("permHeightMmLo"), 0.f);
					C.AnchorPermHiMm = F(A, TEXT("permHeightMmHi"), 0.f);
				}
				D.Cartridges.Add(C.Id, C);
			}
		}
		D.MatchDiamTolM = F(J, TEXT("match.diamTolM"), D.MatchDiamTolM);
		D.MatchMassTolFrac = F(J, TEXT("match.massTolFrac"), D.MatchMassTolFrac);
	}

	EBRAnatRole ParseRole(const FString& S)
	{
		if (S == TEXT("bone")) return EBRAnatRole::Bone;
		if (S == TEXT("vessel")) return EBRAnatRole::Vessel;
		if (S == TEXT("cord")) return EBRAnatRole::Cord;
		if (S == TEXT("brain")) return EBRAnatRole::Brain;
		if (S == TEXT("region")) return EBRAnatRole::Region;
		return EBRAnatRole::Organ;
	}

	void ParseAnatomy(FBRWoundDataSet& D, const TSharedPtr<FJsonObject>& J)
	{
		FBRAnatomyDef& A = D.Anatomy;
		A.RefHeightCm = F(J, TEXT("refHeightCm"), A.RefHeightCm);
		A.RefMassKg = F(J, TEXT("refMassKg"), A.RefMassKg);
		A.SkinCm = F(J, TEXT("layers.skinCm"), A.SkinCm);
		A.FatRefBmi = F(J, TEXT("layers.fatRefBmi"), A.FatRefBmi);
		if (const TSharedPtr<FJsonObject> Fat = BRData::Obj(J, TEXT("layers.fatCm")))
		{
			for (const auto& KV : Fat->Values)
			{
				if (KV.Value.IsValid() && KV.Value->Type == EJson::Number)
				{
					A.FatCm.Add(FName(*KV.Key), static_cast<float>(KV.Value->AsNumber()));
				}
			}
		}
		if (const TSharedPtr<FJsonObject> Rb = BRData::Obj(J, TEXT("refBones")))
		{
			for (const auto& KV : Rb->Values)
			{
				const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
				if (KV.Value.IsValid() && KV.Value->TryGetArray(Arr) && Arr->Num() >= 3)
				{
					A.RefBones.Add(FName(*KV.Key), FVector((*Arr)[0]->AsNumber(), (*Arr)[1]->AsNumber(), (*Arr)[2]->AsNumber()));
				}
			}
		}
		auto NameMap = [&J](const TCHAR* Path, TMap<FName, FName>& Out)
		{
			if (const TSharedPtr<FJsonObject> M = BRData::Obj(J, Path))
			{
				for (const auto& KV : M->Values)
				{
					if (KV.Value.IsValid() && KV.Value->Type == EJson::String && !FString(*KV.Key).StartsWith(TEXT("_")))
					{
						Out.Add(FName(*KV.Key), FName(*KV.Value->AsString()));
					}
				}
			}
		};
		NameMap(TEXT("boneSegments"), A.BoneSegments);
		NameMap(TEXT("boneChildren"), A.BoneChildren);
		NameMap(TEXT("lengthScaled"), A.LengthScaled);
		NameMap(TEXT("segmentMapBone"), A.SegmentMapBone);
		A.bColumnFit = BRData::Bool(J, TEXT("columnFit.enabled"), true);
		A.ColumnDepthC = F(J, TEXT("columnFit.depthCm.C"), A.ColumnDepthC);
		A.ColumnDepthT = F(J, TEXT("columnFit.depthCm.T"), A.ColumnDepthT);
		A.ColumnDepthL = F(J, TEXT("columnFit.depthCm.L"), A.ColumnDepthL);
		A.ColumnMaxShiftCm = F(J, TEXT("columnFit.maxShiftCm"), A.ColumnMaxShiftCm);
		if (const TSharedPtr<FJsonObject> Va = BRData::Obj(J, TEXT("variantAdjust")))
		{
			for (const auto& KV : Va->Values)
			{
				const TSharedPtr<FJsonObject> O = KV.Value.IsValid() && KV.Value->Type == EJson::Object ? KV.Value->AsObject() : nullptr;
				if (O.IsValid())
				{
					FBRAnatomyDef::FVariantAdjust Ad;
					Ad.TorsoCm = V3(O, TEXT("torsoCm"), FVector::ZeroVector);
					Ad.HeadCm = V3(O, TEXT("headCm"), FVector::ZeroVector);
					Ad.HeadScale = FMath::Clamp(F(O, TEXT("headScale"), 1.f), 0.5f, 1.5f);
					A.VariantAdjust.Add(FName(*KV.Key), Ad);
				}
			}
		}
		NameMap(TEXT("segmentAreas"), A.SegmentAreas);
		if (const TSharedPtr<FJsonObject> Sp = BRData::Obj(J, TEXT("severPoints")))
		{
			for (const auto& KV : Sp->Values)
			{
				const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
				if (KV.Value.IsValid() && KV.Value->TryGetArray(Arr) && Arr->Num() >= 2)
				{
					A.SeverPoints.Add(FName(*KV.Key), TPair<FName, FName>(FName(*(*Arr)[0]->AsString()), FName(*(*Arr)[1]->AsString())));
				}
			}
		}
		if (const TSharedPtr<FJsonObject> Cl = BRData::Obj(J, TEXT("clothing")))
		{
			for (const auto& KV : Cl->Values)
			{
				const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
				if (!KV.Value.IsValid() || !KV.Value->TryGetArray(Arr))
				{
					continue;
				}
				TArray<FBRClothLayer>& L = A.Clothing.FindOrAdd(FName(*KV.Key));
				for (const TSharedPtr<FJsonValue>& E : *Arr)
				{
					const TSharedPtr<FJsonObject> O = E.IsValid() ? E->AsObject() : nullptr;
					if (O.IsValid())
					{
						FBRClothLayer C;
						C.Id = N(O, TEXT("id"), TEXT("garment"));
						C.Fabric = N(O, TEXT("fabric"), TEXT("fabric_cotton"));
						C.Cm = F(O, TEXT("cm"), 0.1f);
						L.Add(C);
					}
				}
			}
		}
		A.DefaultFill = N(J, TEXT("regions.default.fill"), TEXT("muscle"));
		const TArray<TSharedPtr<FJsonValue>>* Ss = nullptr;
		if (J.IsValid() && J->TryGetArrayField(TEXT("structures"), Ss))
		{
			A.Prims.Reserve(Ss->Num());
			for (const TSharedPtr<FJsonValue>& E : *Ss)
			{
				const TSharedPtr<FJsonObject> O = E.IsValid() ? E->AsObject() : nullptr;
				if (!O.IsValid())
				{
					continue;
				}
				FBRAnatPrim P;
				P.Id = N(O, TEXT("id"), TEXT("structure"));
				P.Bone = N(O, TEXT("bone"), TEXT("pelvis"));
				P.Segment = N(O, TEXT("segment"), TEXT("torso"));
				P.Shape = BRData::Str(O, TEXT("shape"), TEXT("ellipsoid")) == TEXT("capsule") ? EBRPrimShape::Capsule : EBRPrimShape::Ellipsoid;
				P.Role = ParseRole(BRData::Str(O, TEXT("role"), TEXT("organ")));
				P.C = V3(O, TEXT("c"), FVector::ZeroVector);
				P.Semi = V3(O, TEXT("r"), FVector(1.f));
				P.A = V3(O, TEXT("a"), FVector::ZeroVector);
				P.B = V3(O, TEXT("b"), FVector::ZeroVector);
				P.Radius = F(O, TEXT("radius"), 1.f);
				P.Tissue = N(O, TEXT("tissue"), TEXT("muscle"));
				P.WallTissue = N(O, TEXT("wallTissue"), TEXT("cortical"));
				P.HollowInner = N(O, TEXT("hollowInner"));
				P.WallCm = F(O, TEXT("wallCm"), 0.f);
				P.HollowPriority = static_cast<int32>(BRData::Num(O, TEXT("hollowPriority"), 2));
				const TArray<TSharedPtr<FJsonValue>>* ClipA = nullptr;
				if (O->TryGetArrayField(TEXT("clip"), ClipA))
				{
					// one plane [nx, ny, nz, d] or a list of planes
					auto AddPlane = [&P](const TArray<TSharedPtr<FJsonValue>>& V)
					{
						if (V.Num() >= 4)
						{
							P.Clips.Add(FVector4(V[0]->AsNumber(), V[1]->AsNumber(), V[2]->AsNumber(), V[3]->AsNumber()));
						}
					};
					if (ClipA->Num() > 0 && (*ClipA)[0]->Type == EJson::Array)
					{
						for (const TSharedPtr<FJsonValue>& Pl : *ClipA)
						{
							AddPlane(Pl->AsArray());
						}
					}
					else
					{
						AddPlane(*ClipA);
					}
				}
				P.Priority = static_cast<int32>(BRData::Num(O, TEXT("priority"), 10));
				P.Coverage = F(O, TEXT("coverage"), 1.f);
				P.CoveragePitchCm = FMath::Max(0.2f, F(O, TEXT("coveragePitchCm"), 2.8f));
				const FString Vk = BRData::Str(O, TEXT("vessel"));
				P.bArtery = Vk == TEXT("artery");
				P.FlowMlMin = F(O, TEXT("flow"), 0.f);
				P.Hemo = N(O, TEXT("hemo"), P.Role == EBRAnatRole::Vessel ? (P.bArtery ? TEXT("medium_artery") : TEXT("vein")) : TEXT("capillary"));
				P.Target = BRWoundData::ParseTarget(BRData::Str(O, TEXT("target"), TEXT("external")));
				P.bPulmonary = BRData::Str(O, TEXT("pressure")) == TEXT("pulmonary");
				P.Organ = N(O, TEXT("organ"));
				P.BoneClass = N(O, TEXT("boneClass"));
				P.CordLevel = N(O, TEXT("cordLevel"));
				P.VolumeCm3 = F(O, TEXT("volumeCm3"), 0.f);
				P.Structural = static_cast<uint8>(FMath::Clamp(static_cast<int32>(BRData::Num(O, TEXT("structural"), 0)), 0, 3));
				P.StructJ = FMath::Max(1.f, F(O, TEXT("structJ"), 1e9f));
				P.Cns = static_cast<uint8>(FMath::Clamp(static_cast<int32>(BRData::Num(O, TEXT("cns"), 0)), 0, 3));
				P.bColumn = BRData::Bool(O, TEXT("column"), false);
				P.bColumnFollow = BRData::Bool(O, TEXT("columnFollow"), false);
				P.FrontFitCm = F(O, TEXT("frontFitCm"), 0.f);
				float Vol = 0.f;
				if (P.Shape == EBRPrimShape::Ellipsoid)
				{
					Vol = 4.f / 3.f * PI * P.Semi.X * P.Semi.Y * P.Semi.Z;
				}
				else
				{
					Vol = PI * P.Radius * P.Radius * (FVector::Dist(P.A, P.B) + 4.f / 3.f * P.Radius);
				}
				float& SV = A.StructureVolume.FindOrAdd(P.Id);
				SV = P.VolumeCm3 > 0.f ? FMath::Max(SV, P.VolumeCm3) : SV + Vol;
				A.Prims.Add(P);
			}
		}
	}

	void ParsePhysio(FBRWoundDataSet& D, const TSharedPtr<FJsonObject>& J)
	{
		FBRPhysioDef& P = D.Phys;
		P.bNadler = BRData::Str(J, TEXT("baseline.bloodVolume"), TEXT("nadler")) != TEXT("perkg");
		P.MlPerKgMale = F(J, TEXT("baseline.mlPerKgMale"), P.MlPerKgMale);
		P.MlPerKgFemale = F(J, TEXT("baseline.mlPerKgFemale"), P.MlPerKgFemale);
		P.Co0Male = F(J, TEXT("baseline.co0Male"), P.Co0Male);
		P.Co0Female = F(J, TEXT("baseline.co0Female"), P.Co0Female);
		P.Map0 = F(J, TEXT("baseline.map0"), P.Map0);
		P.Hr0 = F(J, TEXT("baseline.hr0"), P.Hr0);
		P.Cvp0 = F(J, TEXT("baseline.cvp0"), P.Cvp0);
		P.UnstressedLoss = FMath::Clamp(F(J, TEXT("heart.unstressedLoss"), P.UnstressedLoss), 0.2f, 0.9f);
		P.FillExp = F(J, TEXT("heart.fillExp"), P.FillExp);
		P.PumpDestroyed = F(J, TEXT("heart.pumpDestroyed"), P.PumpDestroyed);
		P.TamponadeMmHg = F(J, TEXT("heart.tamponadeMmHg"), P.TamponadeMmHg);
		P.Nu = F(J, TEXT("baroreflex.nu"), P.Nu);
		P.Sat = F(J, TEXT("baroreflex.sat"), P.Sat);
		P.KHR = F(J, TEXT("baroreflex.kHR"), P.KHR);
		P.KSVR = F(J, TEXT("baroreflex.kSVR"), P.KSVR);
		P.HrMaxMult = F(J, TEXT("baroreflex.hrMaxMult"), P.HrMaxMult);
		P.SvrMaxMult = F(J, TEXT("baroreflex.svrMaxMult"), P.SvrMaxMult);
		P.HrMinMult = F(J, TEXT("baroreflex.hrMinMult"), P.HrMinMult);
		P.TauHrS = FMath::Max(0.1f, F(J, TEXT("baroreflex.tauHrS"), P.TauHrS));
		P.TauSvrS = FMath::Max(0.1f, F(J, TEXT("baroreflex.tauSvrS"), P.TauSvrS));
		P.LdHi = F(J, TEXT("baroreflex.ldHiMmHg"), P.LdHi);
		P.LdLo = F(J, TEXT("baroreflex.ldLoMmHg"), P.LdLo);
		P.LdHrMax = F(J, TEXT("baroreflex.ldHrMaxMult"), P.LdHrMax);
		P.LdSvrMax = F(J, TEXT("baroreflex.ldSvrMaxMult"), P.LdSvrMax);
		P.LdRampS = FMath::Max(0.1f, F(J, TEXT("baroreflex.ldRampS"), P.LdRampS));
		P.LdCollapseS = FMath::Max(0.1f, F(J, TEXT("baroreflex.ldCollapseS"), P.LdCollapseS));
		P.ResetAfterS = F(J, TEXT("baroreflex.resetAfterS"), P.ResetAfterS);
		P.ResetFrac = F(J, TEXT("baroreflex.resetFrac"), P.ResetFrac);
		P.Cd = F(J, TEXT("leaks.cd"), P.Cd);
		P.BloodRho = F(J, TEXT("leaks.rho"), P.BloodRho);
		P.PulmonaryMmHg = F(J, TEXT("leaks.pulmonaryMmHg"), P.PulmonaryMmHg);
		P.CapillaryFrac = F(J, TEXT("leaks.capillaryFrac"), P.CapillaryFrac);
		P.VeinHydroFrac = F(J, TEXT("leaks.veinHydroFrac"), P.VeinHydroFrac);
		P.bHydrostatic = BRData::Bool(J, TEXT("leaks.hydrostatic"), true);
		P.CapPartial = F(J, TEXT("leaks.capPartial"), P.CapPartial);
		P.CapTransectedExternal = F(J, TEXT("leaks.capTransectedExternal"), P.CapTransectedExternal);
		P.CapInternal = F(J, TEXT("leaks.capInternal"), P.CapInternal);
		P.TransectedBackBleed = F(J, TEXT("leaks.transectedBackBleed"), P.TransectedBackBleed);
		P.StumpVeinCapFrac = F(J, TEXT("leaks.stumpVeinCapFrac"), P.StumpVeinCapFrac);
		if (const TSharedPtr<FJsonObject> Org = BRData::Obj(J, TEXT("leaks.organs")))
		{
			for (const auto& KV : Org->Values)
			{
				const TSharedPtr<FJsonObject> O = KV.Value.IsValid() && KV.Value->Type == EJson::Object ? KV.Value->AsObject() : nullptr;
				if (!O.IsValid())
				{
					continue;
				}
				FBROrganLeak L;
				L.OrificeMm2PerCm3 = F(O, TEXT("orificeMm2PerCm3"), L.OrificeMm2PerCm3);
				L.PresFrac = F(O, TEXT("presFrac"), L.PresFrac);
				L.CapFrac = F(O, TEXT("capFrac"), L.CapFrac);
				L.bPulmonary = BRData::Bool(O, TEXT("pulmonary"), false);
				L.bWallHole = BRData::Bool(O, TEXT("wallHole"), false);
				P.Organs.Add(FName(*KV.Key), L);
			}
		}
		P.LowPressureGain = F(J, TEXT("hemostasis.lowPressureGain"), P.LowPressureGain);
		if (const TSharedPtr<FJsonObject> H = BRData::Obj(J, TEXT("hemostasis")))
		{
			for (const auto& KV : H->Values)
			{
				const TSharedPtr<FJsonObject> O = KV.Value.IsValid() && KV.Value->Type == EJson::Object ? KV.Value->AsObject() : nullptr;
				if (!O.IsValid())
				{
					continue;
				}
				FBRHemoClass C;
				C.PartialTauS = F(O, TEXT("partialTauS"), 0.f);
				C.TransectedTauS = F(O, TEXT("transectedTauS"), 0.f);
				C.CMin = FMath::Clamp(F(O, TEXT("cMin"), 0.f), 0.f, 1.f);
				P.Hemo.Add(FName(*KV.Key), C);
			}
		}
		const TPair<const TCHAR*, EBRBleedTarget> Cavs[] = {
			{TEXT("thorax"), EBRBleedTarget::Thorax}, {TEXT("abdomen"), EBRBleedTarget::Abdomen}, {TEXT("pelvis"), EBRBleedTarget::Pelvis},
			{TEXT("pericardium"), EBRBleedTarget::Pericardium}, {TEXT("cranial"), EBRBleedTarget::Cranial}, {TEXT("tissue"), EBRBleedTarget::Tissue}};
		for (const auto& Cv : Cavs)
		{
			const TSharedPtr<FJsonObject> O = BRData::Obj(J, FString(TEXT("cavities.")) + Cv.Key);
			FBRCavityDef C;
			C.CapacityMl = FMath::Max(10.f, F(O, TEXT("capacityMl"), 1000.f));
			C.MaxMmHg = F(O, TEXT("maxMmHg"), 30.f);
			C.ExternalShare = FMath::Clamp(F(O, TEXT("externalShare"), 0.f), 0.f, 1.f);
			C.BreathingDegradeMl = F(O, TEXT("breathingDegradeMl"), 0.f);
			P.Cavities.Add(static_cast<uint8>(Cv.Value), C);
		}
		P.CppHi = F(J, TEXT("brain.cppHi"), P.CppHi);
		P.CppLo = F(J, TEXT("brain.cppLo"), P.CppLo);
		P.RecoverRate = F(J, TEXT("brain.recoverRate"), P.RecoverRate);
		P.O2ReserveLoS = F(J, TEXT("brain.o2ReserveLoS"), P.O2ReserveLoS);
		P.O2ReserveHiS = F(J, TEXT("brain.o2ReserveHiS"), P.O2ReserveHiS);
		P.ImpairedMap = F(J, TEXT("brain.impairedMapMmHg"), P.ImpairedMap);
		P.WakeMap = F(J, TEXT("brain.wakeMapMmHg"), P.WakeMap);
		P.WakeAfterS = F(J, TEXT("brain.wakeAfterS"), P.WakeAfterS);
		P.BreathingRateMult = F(J, TEXT("brain.breathingRateMult"), P.BreathingRateMult);
		P.FatalVolumeFrac = F(J, TEXT("death.fatalVolumeFrac"), P.FatalVolumeFrac);
		P.ArrestMap = F(J, TEXT("death.arrestMapMmHg"), P.ArrestMap);
		P.ArrestHoldS = F(J, TEXT("death.arrestHoldS"), P.ArrestHoldS);
		P.MassiveBrainFrac = F(J, TEXT("death.massiveBrainFrac"), P.MassiveBrainFrac);
		P.PenetratingBrainMortality = F(J, TEXT("death.penetratingBrainMortality"), P.PenetratingBrainMortality);
		P.BrainDeathLoS = F(J, TEXT("death.brainDeathLoS"), P.BrainDeathLoS);
		P.BrainDeathHiS = F(J, TEXT("death.brainDeathHiS"), P.BrainDeathHiS);
		P.CnsArrestLoS = F(J, TEXT("death.cnsArrestLoS"), P.CnsArrestLoS);
		P.CnsArrestHiS = F(J, TEXT("death.cnsArrestHiS"), P.CnsArrestHiS);
		P.ConcussionWakeLoS = F(J, TEXT("death.concussionWakeLoS"), P.ConcussionWakeLoS);
		P.ConcussionWakeHiS = F(J, TEXT("death.concussionWakeHiS"), P.ConcussionWakeHiS);
		P.CerebrumPLo = F(J, TEXT("incap.cerebrumPLo"), P.CerebrumPLo);
		P.CerebrumPHi = F(J, TEXT("incap.cerebrumPHi"), P.CerebrumPHi);
		P.CerebrumFullFrac = FMath::Max(1e-3f, F(J, TEXT("incap.cerebrumFullFrac"), P.CerebrumFullFrac));
		P.ConcussionP = F(J, TEXT("incap.concussionP"), P.ConcussionP);
		P.PsychA = F(J, TEXT("incap.psychA"), P.PsychA);
		P.PsychN = F(J, TEXT("incap.psychN"), P.PsychN);
		P.PsychK = F(J, TEXT("incap.psychK"), P.PsychK);
		P.PsychDelayLoS = F(J, TEXT("incap.psychDelayLoS"), P.PsychDelayLoS);
		P.PsychDelayHiS = F(J, TEXT("incap.psychDelayHiS"), P.PsychDelayHiS);
		P.ResolveLo = F(J, TEXT("incap.resolveLo"), P.ResolveLo);
		P.ResolveHi = F(J, TEXT("incap.resolveHi"), P.ResolveHi);
		P.EvalWindowS = F(J, TEXT("incap.evalWindowS"), P.EvalWindowS);
		P.E15Cm = F(J, TEXT("incap.e15Cm"), P.E15Cm);
		P.EardrumThrKPa = F(J, TEXT("blast.eardrumThresholdKPa"), P.EardrumThrKPa);
		P.Eardrum50KPa = F(J, TEXT("blast.eardrum50KPa"), P.Eardrum50KPa);
		P.LungThrKPa = F(J, TEXT("blast.lungThresholdKPa"), P.LungThrKPa);
		P.Lung50KPa = F(J, TEXT("blast.lung50KPa"), P.Lung50KPa);
		P.Lethal50KPa = F(J, TEXT("blast.lethal50KPa"), P.Lethal50KPa);
		P.RefDurationMs = F(J, TEXT("blast.refDurationMs"), P.RefDurationMs);
		P.DurationExp = F(J, TEXT("blast.durationExp"), P.DurationExp);
		P.LungBleedAt50 = F(J, TEXT("blast.lungBleedMlMinAt50"), P.LungBleedAt50);
		P.LungBleedMax = F(J, TEXT("blast.lungBleedMlMinMax"), P.LungBleedMax);
		P.BlastPsychP = F(J, TEXT("blast.blastPsychP"), P.BlastPsychP);
		P.PresentedAreaM2 = F(J, TEXT("blast.presentedAreaM2"), P.PresentedAreaM2);
		P.FragmentsPerKg = F(J, TEXT("blast.fragmentsPerKg"), P.FragmentsPerKg);
		P.FragmentSpeedMs = F(J, TEXT("blast.fragmentSpeedMs"), P.FragmentSpeedMs);
		P.FragmentDecayM = FMath::Max(0.5f, F(J, TEXT("blast.fragmentDecayM"), P.FragmentDecayM));
		P.MaxFragmentHits = static_cast<int32>(BRData::Num(J, TEXT("blast.maxFragmentHits"), P.MaxFragmentHits));
		P.FragmentCartridge = N(J, TEXT("blast.fragmentCartridge"), TEXT("frag_jar"));
	}
}

const FBRHemoClass& FBRPhysioDef::HemoOf(FName Id) const
{
	static const FBRHemoClass Def{90.f, 90.f, 0.f};
	const FBRHemoClass* H = Hemo.Find(Id);
	return H ? *H : Def;
}

const FBRCavityDef& FBRPhysioDef::CavityOf(EBRBleedTarget T) const
{
	static const FBRCavityDef Def;
	const FBRCavityDef* C = Cavities.Find(static_cast<uint8>(T));
	return C ? *C : Def;
}

const FBRTissueDef& FBRWoundDataSet::Tissue(FName Id) const
{
	static const FBRTissueDef Muscle;
	if (const FBRTissueDef* T = Tissues.Find(Id))
	{
		return *T;
	}
	const FBRTissueDef* M = Tissues.Find(TEXT("muscle"));
	return M ? *M : Muscle;
}

const FBRCartridgeDef* FBRWoundDataSet::MatchCartridge(float MassKg, float DiameterM) const
{
	const FBRCartridgeDef* Best = nullptr;
	float BestErr = TNumericLimits<float>::Max();
	for (const auto& KV : Cartridges)
	{
		const FBRCartridgeDef& C = KV.Value;
		if (C.bTest || FMath::Abs(C.DiameterM - DiameterM) > MatchDiamTolM)
		{
			continue;
		}
		const float Err = FMath::Abs(C.MassKg - MassKg) / FMath::Max(1e-6f, C.MassKg);
		if (Err < BestErr && Err <= MatchMassTolFrac)
		{
			BestErr = Err;
			Best = &C;
		}
	}
	return Best;
}

namespace BRWoundData
{
	const FBRWoundDataSet& Get()
	{
		static FBRWoundDataSet S;
		const int32 V = BRData::Version();
		if (S.Version == V && V > 0)
		{
			return S;
		}
		BRData::EnsureLoaded();
		FBRWoundDataSet N;
		N.Version = BRData::Version();
		BRWoundDataLocal::ParseTissues(N, BRWoundDataLocal::HumanJson(TEXT("tissues.json"), N.Errors));
		BRWoundDataLocal::ParseCartridges(N, BRWoundDataLocal::HumanJson(TEXT("cartridges.json"), N.Errors));
		BRWoundDataLocal::ParseAnatomy(N, BRWoundDataLocal::HumanJson(TEXT("anatomy.json"), N.Errors));
		BRWoundDataLocal::ParsePhysio(N, BRWoundDataLocal::HumanJson(TEXT("physiology.json"), N.Errors));
		UE_LOG(LogBRWoundData, Log, TEXT("BRWOUND data v%d: %d tissues, %d cartridges, %d anatomy prims, %d hemostasis classes%s%s"), N.Version,
		       N.Tissues.Num(), N.Cartridges.Num(), N.Anatomy.Prims.Num(), N.Phys.Hemo.Num(), N.Errors.IsEmpty() ? TEXT("") : TEXT(" ERRORS: "), *N.Errors);
		S = MoveTemp(N);
		return S;
	}

	EBRTissue ParseTissueClass(const FString& S)
	{
		static const TPair<const TCHAR*, EBRTissue> Map[] = {
			{TEXT("Skin"), EBRTissue::Skin}, {TEXT("Fat"), EBRTissue::Fat}, {TEXT("Muscle"), EBRTissue::Muscle},
			{TEXT("CorticalBone"), EBRTissue::CorticalBone}, {TEXT("CancellousBone"), EBRTissue::CancellousBone}, {TEXT("Lung"), EBRTissue::Lung},
			{TEXT("Heart"), EBRTissue::Heart}, {TEXT("Liver"), EBRTissue::Liver}, {TEXT("Spleen"), EBRTissue::Spleen},
			{TEXT("Kidney"), EBRTissue::Kidney}, {TEXT("Bowel"), EBRTissue::Bowel}, {TEXT("Stomach"), EBRTissue::Stomach},
			{TEXT("Brain"), EBRTissue::Brain}, {TEXT("BrainStem"), EBRTissue::BrainStem}, {TEXT("SpinalCord"), EBRTissue::SpinalCord},
			{TEXT("Artery"), EBRTissue::Artery}, {TEXT("Vein"), EBRTissue::Vein}, {TEXT("Cartilage"), EBRTissue::Cartilage},
			{TEXT("Clothing"), EBRTissue::Clothing}, {TEXT("Other"), EBRTissue::Other}};
		for (const auto& M : Map)
		{
			if (S.Equals(M.Key, ESearchCase::IgnoreCase))
			{
				return M.Value;
			}
		}
		return EBRTissue::Other;
	}

	EBRBleedTarget ParseTarget(const FString& S)
	{
		if (S == TEXT("thorax")) return EBRBleedTarget::Thorax;
		if (S == TEXT("abdomen")) return EBRBleedTarget::Abdomen;
		if (S == TEXT("pelvis")) return EBRBleedTarget::Pelvis;
		if (S == TEXT("cranial")) return EBRBleedTarget::Cranial;
		if (S == TEXT("pericardium")) return EBRBleedTarget::Pericardium;
		if (S == TEXT("tissue")) return EBRBleedTarget::Tissue;
		return EBRBleedTarget::External;
	}

	const TCHAR* TargetName(EBRBleedTarget T)
	{
		switch (T)
		{
		case EBRBleedTarget::External: return TEXT("external");
		case EBRBleedTarget::Thorax: return TEXT("thorax");
		case EBRBleedTarget::Abdomen: return TEXT("abdomen");
		case EBRBleedTarget::Pelvis: return TEXT("pelvis");
		case EBRBleedTarget::Cranial: return TEXT("cranial");
		case EBRBleedTarget::Pericardium: return TEXT("pericardium");
		case EBRBleedTarget::Tissue: return TEXT("tissue");
		}
		return TEXT("?");
	}

	const TCHAR* KindName(EBRBleedKind K)
	{
		switch (K)
		{
		case EBRBleedKind::Capillary: return TEXT("capillary");
		case EBRBleedKind::Venous: return TEXT("venous");
		case EBRBleedKind::Arterial: return TEXT("arterial");
		case EBRBleedKind::Organ: return TEXT("organ");
		}
		return TEXT("?");
	}
}
