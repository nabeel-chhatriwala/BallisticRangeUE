// BRBlast (BOOM owns this file). Blast from a TNT-equivalent surface burst, scaled distance Z = R / W^(1/3) [m/kg^(1/3)].
//  * Peak incident overpressure: Kingery-Bulmash hemispherical surface burst (UN SaferGuard polynomial fit, valid for
//    Z 0.0674..40); below that range the near-field Kinney-Graham curve (1.8 W, ground reflection) takes over, beyond it
//    the pressure decays like an acoustic wave (~1/R with a little absorption).
//  * Positive-phase impulse: Kinney & Graham (1985) with the 1.8 W surface-burst equivalence.
// Sanity (1 kg TNT on the ground): 5 m -> ~43 kPa, 10 m -> ~15 kPa, 30 m -> ~3.4 kPa.
#include "Data/BRBehaviour.h"

namespace
{
double KinneyGrahamKPa(double Z)
{
	return 808.0 * (1.0 + FMath::Square(Z / 4.5)) / FMath::Sqrt(1.0 + FMath::Square(Z / 0.048)) / FMath::Sqrt(1.0 + FMath::Square(Z / 0.32)) /
	       FMath::Sqrt(1.0 + FMath::Square(Z / 1.35)) * 101.325;
}

double KingeryBulmashKPa(double Z)
{
	static const double Cf[] = {2.78076916577, -1.6958988741, -0.154159376846, 0.514060730593, 0.0988534365274, -0.293912623038, -0.0268112345019,
	                            0.109097496421, 0.00162846756311, -0.0214631030242, 0.0001456723382, 0.00167847752266};
	const double U = -0.214362789151 + 1.35034249993 * FMath::LogX(10.0, Z);
	double S = 0.0, Up = 1.0;
	for (double C : Cf)
	{
		S += C * Up;
		Up *= U;
	}
	return FMath::Pow(10.0, S);
}
}

namespace BRBlast
{
void Peak(float TntKg, float DistM, float& OutOverpressureKPa, float& OutImpulsePaS)
{
	const double W = FMath::Max(1e-4, static_cast<double>(TntKg));
	const double R = FMath::Max(0.03, static_cast<double>(DistM));
	const double Z = R / FMath::Pow(W, 1.0 / 3.0);
	double Ps;
	if (Z < 0.0674)
	{
		Ps = KinneyGrahamKPa(R / FMath::Pow(1.8 * W, 1.0 / 3.0)) * KingeryBulmashKPa(0.0674) / KinneyGrahamKPa(0.0674 / FMath::Pow(1.8, 1.0 / 3.0));
	}
	else if (Z <= 40.0)
	{
		Ps = KingeryBulmashKPa(Z);
	}
	else
	{
		Ps = KingeryBulmashKPa(40.0) * (40.0 / Z) * FMath::Exp(-(Z - 40.0) * 0.002);
	}
	OutOverpressureKPa = static_cast<float>(Ps);
	// impulse: I / W^(1/3) = 0.067 sqrt(1 + (Z/0.23)^4) / (Z^2 cbrt(1 + (Z/1.55)^3))  [bar*ms / kg^(1/3)]; 1 bar*ms = 100 Pa*s
	const double W2 = 1.8 * W;
	const double Cw = FMath::Pow(W2, 1.0 / 3.0);
	const double Z2 = FMath::Max(R / Cw, 0.05);
	const double Is = 0.067 * FMath::Sqrt(1.0 + FMath::Pow(Z2 / 0.23, 4.0)) / (Z2 * Z2 * FMath::Pow(1.0 + FMath::Pow(Z2 / 1.55, 3.0), 1.0 / 3.0));
	OutImpulsePaS = static_cast<float>(Is * Cw * 100.0);
}

float RadiusForOverpressure(float TntKg, float KPa)
{
	float Lo = 0.03f, Hi = 5000.f;
	for (int32 I = 0; I < 50; ++I)
	{
		const float Mid = 0.5f * (Lo + Hi);
		float P, Imp;
		Peak(TntKg, Mid, P, Imp);
		(P > KPa ? Lo : Hi) = Mid;
	}
	return 0.5f * (Lo + Hi);
}
} // namespace BRBlast
