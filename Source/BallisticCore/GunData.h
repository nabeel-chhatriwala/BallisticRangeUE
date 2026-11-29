// GunData.h — gun and ammunition data, ported from the Godot project's scripts/data/guns.gd (itself a port of the
// browser version's guns.js). Same ids and values. SI units unless the field name says otherwise.
// The tables are constexpr, so they can be used at compile time and need no initialisation.

#pragma once

#include "Ballistics.h"

#include <cstddef>
#include <string_view>

namespace BR
{

struct Caliber
{
	const char* id;           // key in guns.gd CALIBERS: "9x19" | "556" | "308" | "50bmg"
	const char* name;
	const char* bullet_name;
	double mass_kg;
	double diameter_m;
	double length_m;
	double bc;                // lb/in², against drag_model
	DragModel drag_model;
	double case_length_m;
	double oal_m;
	double rim_dia_m;
	double base_dia_m;
	double neck_dia_m;
	double shoulder_dia_m;    // 0 = no shoulder (straight-walled case; guns.gd has no key for 9x19)
	const char* bullet_style; // "fmj" | "greentip" | "hpbt" | "polytip"
	double powder_kg;
};

struct Optic
{
	const char* name;
	double min_mag;
	double max_mag;
	double click_mrad;
	const char* reticle;      // "mrad"
	bool ffp;                 // first focal plane
	double true_fov_deg_at_min;
};

struct Gun
{
	const char* id;           // "p17" | "ar15" | "m700" | "m82"
	const char* name;
	const char* short_name;   // guns.gd key "short"
	const char* caliber;      // Caliber::id
	const char* mechanism;    // "pistol" | "ar" | "bolt" | "heavy"
	double barrel_length_m;
	double twist_m;
	int twist_dir;            // 1 = right-hand, −1 = left-hand
	int mag_capacity;
	double mass_kg;
	double sight_height_m;
	double zero_range_m;
	const Optic* optic;       // nullptr = iron sights (guns.gd `null`)
	double muzzle_velocity_ms;
	double mv_temp_sens_ms_per_c;
	double rate_limit_s;
	const char* description;
};

inline constexpr Optic kOpticLpvo1x8{"1-8×24 LPVO", 1.0, 8.0, 0.1, "mrad", true, 34.0};
inline constexpr Optic kOptic5x25{"5-25×56 FFP", 5.0, 25.0, 0.1, "mrad", true, 4.4};

inline constexpr Caliber kCalibers[] = {
	{"9x19", "9×19mm Parabellum", "124 gr FMJ",
	 124 * GRAIN, 0.00902, 0.0155, 0.150, DragModel::G1,
	 0.01915, 0.02969, 0.00996, 0.00993, 0.00965, 0.0, "fmj", 0.00039},
	{"556", "5.56×45mm NATO", "M855 62 gr FMJ-BT (green tip)",
	 62 * GRAIN, 0.00570, 0.0230, 0.151, DragModel::G7,
	 0.04470, 0.05740, 0.00960, 0.00960, 0.00643, 0.00900, "greentip", 0.00170},
	{"308", ".308 Winchester", "175 gr Sierra MatchKing HPBT",
	 175 * GRAIN, 0.00782, 0.0315, 0.243, DragModel::G7,
	 0.05118, 0.07112, 0.01201, 0.01196, 0.00872, 0.01153, "hpbt", 0.00298},
	{"50bmg", ".50 BMG (12.7×99mm)", "750 gr Hornady A-MAX",
	 750 * GRAIN, 0.01295, 0.0617, 1.050, DragModel::G1,
	 0.0993, 0.1380, 0.0204, 0.0204, 0.0142, 0.0185, "polytip", 0.0155},
};

inline constexpr Gun kGuns[] = {
	{"p17", "Striker Pistol 9mm", "PISTOL 9mm", "9x19", "pistol",
	 0.114, 0.250, 1, 17, 0.905, 0.019, 25, nullptr, 360.0, 0.10, 0.12,
	 "Polymer-frame striker-fired service pistol. 4.5\" barrel, 1:9.84\" RH twist, 17+1."},
	{"ar15", "AR-15 Carbine 5.56", "AR-15 5.56", "556", "ar",
	 0.406, 0.1778, 1, 30, 3.4, 0.066, 100, &kOpticLpvo1x8, 905.0, 0.25, 0.09,
	 "16\" 1:7 RH twist direct-impingement carbine with LPVO. 30-round magazine."},
	{"m700", "Bolt-Action Precision .308", "BOLT .308", "308", "bolt",
	 0.610, 0.254, 1, 5, 6.8, 0.0445, 100, &kOptic5x25, 792.0, 0.20, 0.3,
	 "24\" 1:10 RH twist heavy-barrel turn-bolt rifle in a chassis. 5-round detachable box."},
	{"m82", "Anti-Materiel Rifle .50 BMG", ".50 BMG", "50bmg", "heavy",
	 0.737, 0.381, 1, 10, 14.0, 0.068, 100, &kOptic5x25, 860.0, 0.25, 0.35,
	 "29\" 1:15 RH twist recoil-operated semi-auto with muzzle brake. 10-round box."},
};

inline constexpr std::size_t kNumCalibers = sizeof(kCalibers) / sizeof(kCalibers[0]);
inline constexpr std::size_t kNumGuns = sizeof(kGuns) / sizeof(kGuns[0]);

// Lookups by id; nullptr if unknown (GD: GunData.gun_by_id returns {}).
const Gun* FindGun(std::string_view id);
const Caliber* FindCaliber(std::string_view id);
// The caliber a gun fires. Every gun in kGuns references a valid caliber (checked by the test).
const Caliber& CaliberOf(const Gun& gun);

// Ballistics parameters for a gun with its standard load: muzzle velocity, bc, drag model, mass, diameter, length,
// twist and twist direction. Everything else (atmosphere, wind, origin, direction, …) keeps the ShotParams defaults.
// mv_temp_offset_c (°C relative to the MV reference temperature) applies mv_temp_sens_ms_per_c; 0 = nominal MV.
ShotParams MakeShotParams(const Gun& gun, double mv_temp_offset_c = 0.0);

} // namespace BR
