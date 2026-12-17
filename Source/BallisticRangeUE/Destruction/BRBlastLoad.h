#pragma once

namespace BRBlast
{
	// The same incident-to-reflected pressure conversion for props and structural supports.
	inline double ReflectedKPa(double Ps)
	{
		constexpr double P0 = 101.325;
		return 2.0 * Ps * (7.0 * P0 + 4.0 * Ps) / (7.0 * P0 + Ps);
	}
}
