// GunData.cpp — see GunData.h.

#include "GunData.h"

namespace BR
{

const Gun* FindGun(std::string_view id)
{
	for (const Gun& g : kGuns)
		if (id == g.id)
			return &g;
	return nullptr;
}

const Caliber* FindCaliber(std::string_view id)
{
	for (const Caliber& c : kCalibers)
		if (id == c.id)
			return &c;
	return nullptr;
}

const Caliber& CaliberOf(const Gun& gun)
{
	const Caliber* c = FindCaliber(gun.caliber);
	return c ? *c : kCalibers[0];
}

ShotParams MakeShotParams(const Gun& gun, double mv_temp_offset_c)
{
	const Caliber& c = CaliberOf(gun);
	ShotParams p;
	p.muzzle_velocity_ms = gun.muzzle_velocity_ms + gun.mv_temp_sens_ms_per_c * mv_temp_offset_c;
	p.bc = c.bc;
	p.drag_model = c.drag_model;
	p.mass_kg = c.mass_kg;
	p.diameter_m = c.diameter_m;
	p.length_m = c.length_m;
	p.twist_m = gun.twist_m;
	p.twist_dir = gun.twist_dir;
	return p;
}

} // namespace BR
