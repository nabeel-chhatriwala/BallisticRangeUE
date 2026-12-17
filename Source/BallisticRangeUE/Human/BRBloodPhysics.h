// W4 BLOOD: pure, worker-thread-safe blood physics (no UObject, no registry, no logging). Owned by BLOOD.
//
// Everything here follows /home/confido_employee/reports/Realistic gunshot wound simulation.md ("Blood leaves as two
// clouds at 24 and 47 m/s ...", "Pools spread for 15-30 minutes ...") and the research notes blood_spatter_physics.md.
// Units are SI inside (m, s, kg, Pa); callers convert cm <-> m at the boundary. Every number comes from
// Config/BRData/Human/blood.json (FBRBloodConfig, parsed on the game thread by the blood subsystem); the defaults
// below are the same published values so a missing key still gives a sane model.
#pragma once
#include "CoreMinimal.h"
#include "Math/RandomStream.h"

class FJsonObject;

namespace BRBlood
{
/** Blood + air properties (Wesolowski & Mlynarczak 2019 preprint: 1063.6 kg/m3, 3.35 mPa s, 52.4 mN/m at 37 C). */
struct FFluid
{
	float RhoBlood = 1060.f;      // kg/m3
	float MuBlood = 3.35e-3f;     // Pa s
	float Sigma = 0.052f;         // N/m
	float RhoAir = 1.2f;          // kg/m3
	float MuAir = 1.81e-5f;       // Pa s
	float Gravity = 9.81f;        // m/s2
	// large drops flatten / oscillate: the rigid-sphere drag over-predicts terminal speed above ~2 mm; scale drag so a
	// 4.6 mm passive drop falls at the measured 7.6 m/s (MacDonnell, via the Matanuska Q&A)
	float LargeD0 = 2.0e-3f, LargeDRef = 4.6e-3f, LargeVtRef = 7.6f;
	float BreakupWeAir = 12.f;    // aerodynamic Weber number of bag breakup (general atomisation literature, not blood)
	// derived (Finalize)
	float LargeKRef = 2.2f;
	void Finalize();
};

/** Collective cloud effect (Comiskey 2016): drops of one burst entrain air -> less drag while the cloud is dense. */
struct FCloud
{
	float DragK = 0.5f;           // drag multiplier (report: 0.3-0.6, inference)
	float TimeS = 0.2f;           // for the first 0.1-0.3 s ...
	float RadiusM = 0.3f;         // ... and while the drop is still inside the dense cloud near the source
};

/** One spatter population (report table "Emitter | Trigger | Drop size | Launch speed | Direction"). */
struct FPopulation
{
	FName Name;
	int32 Count = 300;            // visual drops per reference hit
	int32 StainDrops = 24;        // CPU-collided drops (real traces -> decals) per reference hit
	float DMedMm = 0.3f, DSigma = 0.55f, DMinMm = 0.1f, DMaxMm = 1.5f;   // log-normal by count, clamped
	float VPeak = 24.f, VPeakSd = 8.f;                                   // m/s (PIV peak, Comiskey 2017)
	float VPeakMaxK = 1.33f;      // per-drop peak drawn from N(VPeak, VPeakSd) within [0.5, VPeakMaxK] x VPeak
	float VPow = 8.f;             // per-drop speed = peak x U^VPow (most drops far slower than the peak)
	float VRefDMm = 0.15f, VSizeExp = 2.0f;   // speed cap peak x (dRef/d)^exp: big drops slow (calibrated, design)
	float VMin = 0.5f;
	float ConeMinDeg = 30.f, ConeMaxDeg = 50.f;   // hollow cone about the axis (Comiskey 2016: 9 deg + 40 deg deviation)
	float DelayMinS = 0.f, DelayMaxS = 0.f;       // tail splash: 0.7-4 ms after impact (Schyma 2020)
	bool bMist = false;           // < ~50 um: follows the air, rendered as haze, deposits micro dots only
};

/** Surface response of a stain (BPA: Weber-gated spines / satellites, absorbent = soft wicking blobs). */
struct FSurface
{
	FName Name;
	bool bAbsorbent = false;      // fabric, soil, grass, paper
	float ContactAngleDeg = 50.f; // wettability (Laan 2016: 30-65 deg on linoleum)
	float SplashWe = 300.f;       // impact Weber number above which spines / satellites appear (glass 120-860, arXiv 2201.06673)
	float Roughness = 0.3f;       // 0 smooth .. 1 rough: scalloped edges, lower splash threshold
	float WickGain = 0.f;         // absorbent: final / impact stain area at 100 % wicking (humidity-gated)
	float WickTauS = 30.f;        // wicking time constant
	float AbsorbMlPerM2S = 0.f;   // pool infiltration (soil; design: no published rate)
	float PoolHeightK = 1.f;      // x the capillary puddle height (rough surfaces pin the contact line)
};

/** Stain geometry for a drop hitting a surface. */
struct FStain
{
	float ImpactAngleDeg = 90.f;  // angle between the velocity and the surface plane
	float WidthM = 0.f, LengthM = 0.f;   // ellipse (width / length = sin(angle), BPA)
	float We = 0.f, Re = 0.f, Chi = 1.f;
	int32 Spines = 0;             // 0 = clean edge
	int32 Satellites = 0;
	bool bTail = false;           // exclamation-mark tail downrange (grazing impacts)
	bool bSoft = false;           // absorbent: soft-edged wicking blob
	float FinalScale = 1.f;       // absorbent: linear growth factor after wicking
	FVector3f LongAxis = FVector3f(1, 0, 0);   // along the tangential velocity (tail end = +LongAxis)
	float VolumeMl = 0.f;
	float ThicknessM = 0.f;
};

/** Pool spreading + drying (Laan et al. 2016) and HbO2 colour ageing (Bremmer et al. 2011). */
struct FPoolModel
{
	float SpreadTauS = 540.f;     // area approaches V / h_eq with this time constant -> 90 % at ~17 min, 97 % at 30 min
	float MaxThicknessK = 3.f;    // a fresh pool is never thicker than K x h_eq (fast impact spreading)
	float EvapMmPerH = 0.17f;     // Laan: 403 mg/h from a 4.4 g, ~23 cm2 pool at 22 C / 32 % RH -> 0.17 mm/h
	float SolidsFraction = 0.21f; // Laan: 21 % of the mass remains as solids
	float ClotOnsetS = 600.f;     // gelation / serum: 5-15 min (design, no ex-vivo clotting time sourced)
	float SerumMinMl = 10.f;      // serum separation only for pools > 7-10 mL (Laan; Ramsthaler)
};

struct FAgeing
{
	float TempC = 22.f;
	// Bremmer 2011: HbO2 = P e^-kf t + (1-P) e^-ks t ; kf 37.5 / 6.3 1/d, ks 0.36 / 0.02 1/d, P 0.39 / 0.22 at 37 / -20 C
	float Kf37 = 37.5f, KfM20 = 6.3f, Ks37 = 0.36f, KsM20 = 0.02f, P37 = 0.39f, PM20 = 0.22f;
	float Humidity = 0.5f;        // 0..1 relative humidity (fabric wicking: none at 30 %, strong at 70 %)
};

/** Arterial pulsatility: pressure waveform at HR around MAP. */
struct FArterial
{
	float PulsePressure0 = 40.f;  // mmHg at normal MAP (120/80); narrows in shock (ATLS class II+)
	float MAP0 = 93.f;
	float SystoleFrac = 0.33f;    // fraction of the beat in systole
	float VelocityCoeff = 0.5f;   // jet speed = Cv sqrt(2P/rho): tract / clothing losses bring 5.5 m/s to 0.3-1.5 m reach (design)
	float JetDropK = 1.89f;       // Rayleigh-Plateau: a jet breaks into drops ~1.89 x its diameter
	float DropMinMm = 0.8f, DropMaxMm = 4.0f;
};

/** Everything the blood systems read from blood.json (parsed on the game thread; plain data afterwards). */
struct BALLISTICRANGEUE_API FConfig
{
	FFluid Fluid;
	FCloud Cloud;
	FPopulation Back, Mist, Tail, Forward, Muzzle;
	FPoolModel Pool;
	FAgeing Ageing;
	FArterial Arterial;
	TArray<FSurface> Surfaces;    // by name (concrete, wood, metal, soil, grass, gravel, fabric, paper, skin)
	float SpineK = 1.f;           // x the finger estimate sqrt(We) / (4 sqrt 3) (Mehdizadeh et al. 2004)
	float SpineMin = 4.f, SpineMax = 24.f;
	float TailBelowDeg = 30.f;    // impacts flatter than this get the exclamation-mark tail
	int32 Version = 0;

	const FSurface& FindSurface(FName Name) const;
	void Load(const TSharedPtr<FJsonObject>& Root);   // game thread
};

// ─── drops ──────────────────────────────────────────────────────────────────────────────────────────────────────────
/** Drag coefficient of a sphere: Cd = 0.28 + 6/sqrt(Re) + 21/Re (0.1 <= Re <= 4000; BPA standard, Comiskey 2016),
 *  Stokes 24/Re below Re 0.1, held at Re 4000 above. */
BALLISTICRANGEUE_API float DragCd(float Re);
/** Drag multiplier for flattened large drops (1 below LargeD0, -> LargeKRef at LargeDRef). */
BALLISTICRANGEUE_API float LargeDropFactor(const FFluid& F, float DiamM);
/** k in a = g - k |v_rel| v_rel (1/m): 3 rho_air Cd / (4 rho_blood d) x large-drop factor. */
BALLISTICRANGEUE_API float DragK(const FFluid& F, float DiamM, float SpeedMs);
BALLISTICRANGEUE_API float TerminalVelocity(const FFluid& F, float DiamM);
BALLISTICRANGEUE_API float DropVolumeMl(float DiamM);   // pi d^3 / 6, in mL
BALLISTICRANGEUE_API float DropDiamForVolume(float Ml);

/** One drop in flight (SI, world frame with +Z up). */
struct FDrop
{
	FVector3f P = FVector3f::ZeroVector;   // m
	FVector3f V = FVector3f::ZeroVector;   // m/s
	FVector3f Origin = FVector3f::ZeroVector;
	float D = 1e-3f;              // diameter m
	float Age = 0.f;
	float Delay = 0.f;            // s before it starts (tail splash)
	float CloudK = 1.f;           // drag multiplier while in the source cloud (1 = none)
	float CloudT = 0.f, CloudR = 0.f;
	float VolumeMl = 0.f;         // what this drop carries (stain / pool volume; can represent a parcel of drops)
	uint8 Pop = 0;
	uint8 Flags = 0;
	int32 Owner = -1;             // emitter / target index (stain attribution)
};

/** Advances one drop by Dt with adaptive semi-implicit substeps (stable for 10 um mist and 4 mm drops alike);
 *  aerodynamic breakup above BreakupWeAir halves the drop volume into OutSplit (if non-null). Returns substeps used. */
BALLISTICRANGEUE_API int32 StepDrop(const FFluid& F, FDrop& D, float Dt, const FVector3f& WindMs, FDrop* OutSplit = nullptr, bool* bOutSplit = nullptr, int32 MaxSteps = 48);

/** Samples Count drops of a population into Out (P / V / D / Delay / cloud set; Origin = Origin). Axis: unit direction
 *  of the cone (reversed shot axis for back-spatter, shot axis for forward). SpeedScale scales the peak speed. */
BALLISTICRANGEUE_API void SamplePopulation(const FPopulation& Pop, const FCloud& Cloud, FRandomStream& Rng, int32 Count, const FVector3f& OriginM,
                                            const FVector3f& Axis, float SpeedScale, TArray<FDrop>& Out, uint8 PopIndex);
BALLISTICRANGEUE_API FVector3f ConeDir(const FVector3f& Axis, float MinDeg, float MaxDeg, FRandomStream& Rng);

// ─── stains ─────────────────────────────────────────────────────────────────────────────────────────────────────────
/** Angle between the velocity and the surface plane, degrees (90 = perpendicular). */
BALLISTICRANGEUE_API float ImpactAngleDeg(const FVector3f& V, const FVector3f& N);
/** Stain of a drop (diameter D, velocity V) on a surface with normal N. Spread factor: Pasandideh-Fard et al. 1996
 *  chi = sqrt((We + 12) / (3 (1 - cos theta) + 4 We / sqrt(Re))); ellipse width / length = sin(angle) (BPA); spines
 *  above the surface's splash Weber number (count from the finger estimate), tail below TailBelowDeg; absorbent
 *  surfaces: soft blob, size independent of speed, wicking growth gated by humidity (FSI 2023 jeans: none at 30 % RH). */
BALLISTICRANGEUE_API FStain StainShape(const FConfig& C, const FSurface& S, float DiamM, const FVector3f& V, const FVector3f& N);

// ─── pools / drying / colour ────────────────────────────────────────────────────────────────────────────────────────
/** Equilibrium puddle height h = 2 l_c sin(theta / 2), l_c = sqrt(sigma / (rho g)) (de Gennes et al. 2004). */
BALLISTICRANGEUE_API float PuddleHeightM(const FFluid& F, float ContactAngleDeg);
struct FPoolState
{
	double VolumeMl = 0.0;        // liquid on the surface
	double AbsorbedMl = 0.0;      // soaked into the ground (soil)
	double EvaporatedMl = 0.0;
	double AreaM2 = 0.0;
	double AgeS = 0.0;
	double AddedMl = 0.0;         // everything that ever arrived
};
/** A thin wet fringe spreads out from fresh landings. This does not change liquid volume or evaporation. */
BALLISTICRANGEUE_API float WetRadiusCm(const FPoolState& P, float FilmMm, float MaxFringeCm);
/** Volume arrives (AddMl), the pool spreads toward V / h_eq (Laan: 15-30 min), soil absorbs, water evaporates. */
BALLISTICRANGEUE_API void StepPool(const FConfig& C, const FSurface& S, FPoolState& P, double AddMl, double Dt);
/** Laan stage of a pool / stain of thickness h at age t: 0 wet .. 1 dry (time to dry scales with thickness). */
BALLISTICRANGEUE_API float DryFraction(const FPoolModel& M, float ThicknessM, float AgeS);
/** Bremmer biphasic HbO2 fraction (1 fresh .. 0 fully oxidised), rates interpolated log-linearly in temperature. */
BALLISTICRANGEUE_API float HbO2Fraction(const FAgeing& A, float AgeS);

// ─── arterial ───────────────────────────────────────────────────────────────────────────────────────────────────────
/** Instantaneous arterial pressure (mmHg) at beat phase [0,1): systolic upstroke then diastolic decay, mean = MAP,
 *  pulse pressure narrowing with MAP (shock). */
BALLISTICRANGEUE_API float ArterialPressure(const FArterial& A, float MAPmmHg, float Phase);
/** Exit speed of a jet at pressure P (mmHg): Cv sqrt(2 P / rho). */
BALLISTICRANGEUE_API float JetSpeed(const FArterial& A, const FFluid& F, float PmmHg);
}
