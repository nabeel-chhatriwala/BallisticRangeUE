// TERRAIN (wave 3): crater physics + height-grid dig operations (pure, worker-thread safe). See BRTerrainCrater.h.
//
// Sources:
//  [H] K. A. Holsapple, "The scaling of impact processes in planetary sciences", Annu. Rev. Earth Planet. Sci. 21 (1993)
//      333-373, and Holsapple's crater scaling tables (dry soil: K1 0.24, mu 0.41, Y 0.18 MPa): strength regime
//      V = K1 (m / rho) (Y / (rho U^2))^(-3 mu / 2).
//  [GW] D. E. Gault, J. E. Wedekind, "Experimental studies of oblique impact", Proc. Lunar Planet. Sci. Conf. 9 (1978)
//      3843-3875: crater volume ~ sin(angle above the surface); circular craters down to ~15 deg, elongated below.
//  [KG] G. F. Kinney, K. J. Graham, "Explosive Shocks in Air", 2nd ed., Springer 1985: surface-burst craters
//      D [m] ~ 0.8 W^(1/3) [kg TNT] (~200 accidental explosions, CoV ~30 %).
//  [ALD] D. Ambrosini, B. Luccioni, R. Danesi, "Craters produced by explosions on the soil surface", Mecanica
//      Computacional XXII (2003): D = 0.42 W^(1/3) (charge lying on the ground), D = 0.61 W^(1/3) (energy release centre
//      at ground level); tests 1 kg -> 0.58 m, 2 kg -> 0.74 m, 10 kg -> 1.56 m; depth ~ D / 4 (soil dependent).
//  [MSH] T. R. McGetchin, M. Settle, J. W. Head, "Radial thickness variation in impact crater ejecta", Earth Planet.
//      Sci. Lett. 20 (1973) 226-236: ejecta blanket thickness ~ (r / R)^-3.
//  Angle of repose of loose loam ~ 35-40 deg; bulking factor of excavated loam ~ 1.2-1.3 (earthworks tables).
#include "TerrainDig/BRTerrainCrater.h"

namespace BRTerrainCrater
{
namespace
{
	FVector2d HorizontalAxis(const FVector& Dir)
	{
		FVector2d A(Dir.X, Dir.Y);
		const double L = A.Size();
		return L > 1e-3 ? A / L : FVector2d(1, 0);
	}
	/** Rim thickness at the crater edge so that the blanket (r/R)^-3 from R to k R holds VolumeCm3 (ellipse area x Elong). */
	double RimT0(double VolumeCm3, double R, double Elong, double K)
	{
		const double Den = 2.0 * UE_DOUBLE_PI * R * R * Elong * (1.0 - 1.0 / FMath::Max(1.01, K));
		return Den > 1e-6 ? VolumeCm3 / Den : 0.0;
	}
}

FCrater ForBullet(const FSoil& S, const FVector& PointCm, const FVector& Dir, const FVector& Normal, double MassKg, double SpeedMs, double DiameterM)
{
	FCrater C;
	C.Center = FVector2d(PointCm.X, PointCm.Y);
	C.Axis = HorizontalAxis(Dir);
	if (MassKg <= 0.0 || SpeedMs < 20.0)
	{
		return C;
	}
	const double SinTh = FMath::Clamp(-FVector::DotProduct(Dir.GetSafeNormal(), Normal.GetSafeNormal()), 0.0, 1.0);
	const double ThDeg = FMath::RadiansToDegrees(FMath::Asin(SinTh));
	const double Rho = FMath::Max(500.0, S.DensityKgM3);
	const double Pi3 = FMath::Max(1e-9, S.StrengthPa / (Rho * SpeedMs * SpeedMs));
	// [H] strength regime, x penetrator efficiency, x sin(angle) [GW]
	const double Vm3 = S.K1 * (MassKg / Rho) * FMath::Pow(Pi3, -1.5 * S.Mu) * S.BulletEff * FMath::Max(0.03, SinTh);
	C.VolumeCm3 = Vm3 * 1.0e6;
	if (C.VolumeCm3 < S.MinVolumeCm3)
	{
		C.VolumeCm3 = 0.0;
		return C;
	}
	C.Elong = ThDeg >= S.ObliqueCircularDeg ? 1.0 : FMath::Clamp(1.0 + (S.ObliqueCircularDeg - ThDeg) / 6.0, 1.0, S.MaxElong);
	const double A = FMath::Clamp(S.DepthToRadius, 0.1, 1.5);
	// paraboloid bowl: V = (pi / 2) R^2 d0 Elong, d0 = A R
	C.RadiusCm = FMath::Pow(2.0 * C.VolumeCm3 / (UE_DOUBLE_PI * A * C.Elong), 1.0 / 3.0);
	C.RadiusCm = FMath::Max(C.RadiusCm, DiameterM * 100.0 * 0.75);
	C.DepthCm = 2.0 * C.VolumeCm3 / (UE_DOUBLE_PI * C.RadiusCm * C.RadiusCm * C.Elong);
	// a grazing round ploughs a furrow that starts at the entry point
	C.Center += C.Axis * C.RadiusCm * (C.Elong - 1.0) * 0.5;
	C.RimOuter = S.RimOuter;
	C.RimCm = RimT0(S.RimFrac * C.VolumeCm3 * S.Bulking, C.RadiusCm, C.Elong, C.RimOuter);
	C.RimAsym = 0.6 * (1.0 - SinTh);
	C.ThrownCm3 = (1.0 - S.RimFrac) * C.VolumeCm3 * S.Bulking;
	return C;
}

FCrater ForBlast(const FSoil& S, const FVector& PosCm, double TntKg, double HobCm)
{
	FCrater C;
	C.Center = FVector2d(PosCm.X, PosCm.Y);
	C.bBlast = true;
	if (TntKg <= 0.0)
	{
		return C;
	}
	const double W3 = FMath::Pow(TntKg, 1.0 / 3.0);
	const double Lambda = FMath::Max(0.0, HobCm) / 100.0 / W3;   // scaled height of burst, m / kg^(1/3)
	if (Lambda >= S.BlastHobMaxScaled)
	{
		return C;
	}
	const double F = 1.0 - Lambda / FMath::Max(0.05, S.BlastHobMaxScaled);
	const double Dm = S.BlastDiamK * W3 * FMath::Sqrt(F);          // [ALD] / [KG]
	C.RadiusCm = Dm * 50.0;
	C.DepthCm = S.BlastDepthToDiam * Dm * 100.0 * F;
	C.Elong = 1.0;
	C.VolumeCm3 = 0.5 * UE_DOUBLE_PI * C.RadiusCm * C.RadiusCm * C.DepthCm;
	if (C.VolumeCm3 < S.MinVolumeCm3)
	{
		C.RadiusCm = 0.0;
		C.VolumeCm3 = 0.0;
		return C;
	}
	C.RimOuter = S.RimOuter;
	C.RimCm = RimT0(S.BlastRimFrac * C.VolumeCm3 * S.Bulking, C.RadiusCm, 1.0, C.RimOuter);
	C.ThrownCm3 = (1.0 - S.BlastRimFrac) * C.VolumeCm3 * S.Bulking;
	return C;
}

void Dig(FGrid& G, const FCrater& C, const FSoil& S, FDigStats& Out)
{
	if (C.RadiusCm <= 0.0 || G.Nx < 2 || G.Ny < 2)
	{
		return;
	}
	const double R = C.RadiusCm;
	const double Foot = C.FootprintCm();
	const int32 X0 = FMath::Clamp(FMath::FloorToInt((C.Center.X - Foot - G.Origin.X) / G.Step), 0, G.Nx - 1);
	const int32 X1 = FMath::Clamp(FMath::CeilToInt((C.Center.X + Foot - G.Origin.X) / G.Step), 0, G.Nx - 1);
	const int32 Y0 = FMath::Clamp(FMath::FloorToInt((C.Center.Y - Foot - G.Origin.Y) / G.Step), 0, G.Ny - 1);
	const int32 Y1 = FMath::Clamp(FMath::CeilToInt((C.Center.Y + Foot - G.Origin.Y) / G.Step), 0, G.Ny - 1);
	const FVector2d Perp(-C.Axis.Y, C.Axis.X);
	const double Cell = G.Step * G.Step;
	const double Bed = S.BedrockCm;
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const int32 I = G.Idx(X, Y);
			if (!G.Free[I])
			{
				continue;
			}
			const FVector2d D = G.Pos(X, Y) - C.Center;
			const double Al = FVector2d::DotProduct(D, C.Axis) / FMath::Max(1.0, C.Elong);
			const double Ac = FVector2d::DotProduct(D, Perp);
			const double Rn = FMath::Sqrt(Al * Al + Ac * Ac) / R;
			double Dz = 0.0;
			float Fr = 0.f;
			if (Rn < 1.0)
			{
				Dz = -C.DepthCm * (1.0 - Rn * Rn);
				Fr = 1.f;
			}
			else if (Rn <= C.RimOuter)
			{
				const double CosPhi = Rn > 1e-6 ? Al / (Rn * R) : 0.0;
				Dz = C.RimCm * FMath::Pow(Rn, -3.0) * (1.0 + C.RimAsym * CosPhi);
				// taper the blanket's outer edge to zero (no step at RimOuter)
				Dz *= FMath::Clamp((C.RimOuter - Rn) / FMath::Max(0.25, 0.3 * C.RimOuter), 0.0, 1.0);
				Fr = static_cast<float>(FMath::Clamp(Dz / 1.5, 0.0, 1.0));
			}
			else
			{
				continue;
			}
			const float Old = G.H[I];
			const float New = FMath::Max(static_cast<float>(Old + Dz), G.Base[I] - static_cast<float>(Bed));
			G.H[I] = New;
			G.Fresh[I] = FMath::Max(G.Fresh[I], Fr);
			const double Ch = static_cast<double>(New) - Old;
			if (Ch < 0.0)
			{
				Out.RemovedCm3 += -Ch * Cell;
			}
			else
			{
				Out.DepositedCm3 += Ch * Cell;
			}
			Out.MaxDepthCm = FMath::Max(Out.MaxDepthCm, static_cast<double>(G.Base[I] - New));
			if (FMath::Abs(Ch) > 1e-4)
			{
				Out.Changed.Min.X = FMath::Min(Out.Changed.Min.X, X);
				Out.Changed.Min.Y = FMath::Min(Out.Changed.Min.Y, Y);
				Out.Changed.Max.X = FMath::Max(Out.Changed.Max.X, X + 1);
				Out.Changed.Max.Y = FMath::Max(Out.Changed.Max.Y, Y + 1);
			}
		}
	}
}

void Slump(FGrid& G, const FIntRect& RectIn, double ReposeDeg, int32 Iter)
{
	const FIntRect Rect(FMath::Max(0, RectIn.Min.X), FMath::Max(0, RectIn.Min.Y), FMath::Min(G.Nx, RectIn.Max.X), FMath::Min(G.Ny, RectIn.Max.Y));
	if (Rect.Width() < 2 || Rect.Height() < 2)
	{
		return;
	}
	const double TanR = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(ReposeDeg, 10.0, 80.0)));
	const float Lim1 = static_cast<float>(TanR * G.Step);
	const float Lim2 = static_cast<float>(TanR * G.Step * UE_DOUBLE_SQRT_2);
	auto Pair = [&G](int32 A, int32 B, float Lim) -> bool
	{
		if (!G.Free[A] || !G.Free[B])
		{
			return false;
		}
		const float Dh = G.H[A] - G.H[B];
		const float Ex = FMath::Abs(Dh) - Lim;
		if (Ex <= 0.01f)
		{
			return false;
		}
		const float Mv = Ex * 0.25f;   // under-relaxed (8 neighbours share the excess)
		if (Dh > 0.f)
		{
			G.H[A] -= Mv;
			G.H[B] += Mv;
		}
		else
		{
			G.H[A] += Mv;
			G.H[B] -= Mv;
		}
		if (Mv > 0.3f)
		{
			G.Fresh[A] = 1.f;
			G.Fresh[B] = 1.f;
		}
		return true;
	};
	for (int32 It = 0; It < Iter; ++It)
	{
		bool bAny = false;
		const bool bRev = (It & 1) != 0;   // alternate the sweep direction (less directional bias)
		for (int32 Yk = Rect.Min.Y; Yk < Rect.Max.Y - 1; ++Yk)
		{
			const int32 Y = bRev ? (Rect.Max.Y - 2 - (Yk - Rect.Min.Y)) : Yk;
			for (int32 Xk = Rect.Min.X; Xk < Rect.Max.X - 1; ++Xk)
			{
				const int32 X = bRev ? (Rect.Max.X - 2 - (Xk - Rect.Min.X)) : Xk;
				const int32 I = G.Idx(X, Y);
				bAny |= Pair(I, I + 1, Lim1);
				bAny |= Pair(I, I + G.Nx, Lim1);
				bAny |= Pair(I, I + G.Nx + 1, Lim2);
				bAny |= Pair(I + 1, I + G.Nx, Lim2);
			}
		}
		if (!bAny)
		{
			break;
		}
	}
}

bool Sample(const FGrid& G, const FVector2d& P, double& OutZ)
{
	const double Fx = (P.X - G.Origin.X) / G.Step, Fy = (P.Y - G.Origin.Y) / G.Step;
	if (Fx < 0.0 || Fy < 0.0 || Fx > G.Nx - 1 || Fy > G.Ny - 1)
	{
		return false;
	}
	const int32 X = FMath::Min(FMath::FloorToInt(Fx), G.Nx - 2), Y = FMath::Min(FMath::FloorToInt(Fy), G.Ny - 2);
	const double Tx = Fx - X, Ty = Fy - Y;
	const double A = G.H[G.Idx(X, Y)], B = G.H[G.Idx(X + 1, Y)], Cc = G.H[G.Idx(X, Y + 1)], D = G.H[G.Idx(X + 1, Y + 1)];
	OutZ = FMath::Lerp(FMath::Lerp(A, B, Tx), FMath::Lerp(Cc, D, Tx), Ty);
	return true;
}
}
