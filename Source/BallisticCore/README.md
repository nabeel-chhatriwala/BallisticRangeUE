# BallisticCore: engine-independent ballistics (C++17)

This is a C++17 port of the Godot solver `BallisticRange/scripts/ballistics/ballistics.gd` and its gun data
`scripts/data/guns.gd`. It has no dependencies and uses no Unreal types, so it can be dropped into a UE5 module as is.
The model, equations and references are the same as the Godot and JS versions: see `scripts/ballistics/README.md` in
the Godot project and `~/gunrange/docs/BALLISTICS.md`.

| file | contents |
|---|---|
| `Ballistics.h/.cpp` | namespace `BR`: `Vec3`, `ShotParams`, `ShotResult`, the solver |
| `GunData.h/.cpp` | `constexpr` caliber and gun tables (`kCalibers`, `kGuns`), lookups, `MakeShotParams` |
| `tests/BallisticsTest.cpp` | standalone parity and physics test, a port of `tests/ballistics_test.gd` |
| `tests/MiniJson.h` | a small strict JSON reader used by the test |
| `tests/ballistics_ref.json` | reference trajectories from the JS solver, copied from the Godot project |
| `build_test.sh` | builds the test with MSVC from WSL and runs it |

## Conventions (same as the Godot code, not Unreal's)
- **SI units**: m, s, kg, m/s, rad. Names ending in `_deg`, `_hpa`, `_moa`, `_mrad` say otherwise.
- **Axes**: right-handed. **+Y is up, downrange is −Z, +X is the shooter's right.** Range = `origin.z − z`.
- **Wind** (`wind`, `wind_at`) is the **air velocity** in world axes. Wind from the left is `wind.x > 0`. A headwind is
  `wind.z > 0`. An updraft is `wind.y > 0`.
- **`bearing_deg`** is the compass bearing of −Z (0 = N, 90 = E). It is only used for Coriolis.
- **Dope**: `drop_*` > 0 means the bullet is below the LOS (dial or hold UP). `wind_*` > 0 means it is right of the LOS
  (dial or hold LEFT). MOA is true MOA.
- The Unreal layer has to convert. UE is Z-up, left-handed (+Y right) and in cm. One mapping is
  `UE(X fwd, Y right, Z up) = 100 · (−z, x, y)`. Velocities and wind map the same way. Nothing in this module converts.

## API (`#include "Ballistics.h"`, namespace `BR`)
```cpp
ShotResult                SimulateShot(const ShotParams& p);
std::optional<RangeSample> SampleAtRange(const ShotResult& traj, double range_m);    // {t, pos, vel, speed, mach}
double                    SolveZeroAngle(const ShotParams& p, double zero_range_m, double sight_height_m); // rad
std::vector<DopeRow>      DopeTable(const ShotParams& p, double zero_range_m, double sight_height_m,
                                    const std::vector<double>& ranges);
Atmosphere ComputeAtmosphere(double temp_c = 15, double pressure_hpa = 1013.25, double humidity = 0);
double NormalGravity(double latitude_deg);
double StabilityFactor(double mass_kg, double diameter_m, double length_m, double twist_m,
                       double velocity_ms = 853.44, double temp_c = 15, double pressure_hpa = 1013.25);
double DragCd(DragModel model, double mach);
double LitzSpinDriftM(double sg, double tof_s);
double LitzJumpMoaPerMph(double sg, double length_cal);
void   WarmUp();                                   // optional: build the drag grids now rather than on first use
bool   ParseDragModel(std::string_view, DragModel&);
const char* ToString(DragModel);  const char* ToString(EndReason);   // "ground" | "max_distance" | "max_time"
// constants: EARTH_OMEGA, SG_EMPIRICAL_MAX, DEFAULT_STEP_S, SAMPLE_DT, MOA, MPH, GRAIN, INCH, LAPSE, LBIN2_TO_KGM2, kPi
```
The GDScript `simulate_shot_async` is not ported, because a thread pool belongs to the engine. `SimulateShot` is
reentrant, so the UE layer can run it with `UE::Tasks::Launch` or `AsyncTask` and marshal the result back.

### `ShotParams`: one field per GDScript Dictionary key, with the same defaults
| field | default | notes |
|---|---|---|
| `origin`, `direction` | `(0,0,0)`, `(0,0,−1)` | `direction` does not need to be normalised |
| `muzzle_velocity_ms`, `bc`, `drag_model` | 800, 0.5, `G1` | `bc` ≤ 0 → 0.5. Apply MV temperature sensitivity yourself (or use `MakeShotParams(gun, Δ°C)`) |
| `mass_kg`, `diameter_m`, `length_m`, `twist_m`, `twist_dir` | 0, 0, 0, 0, 1 | `twist_dir == −1` → LH twist; any other value → RH |
| `temp_c`, `pressure_hpa`, `humidity` | 15, 1013.25, 0 | station pressure; RH in % |
| `wind` | 0 | air velocity |
| `wind_at` | empty | `std::function<Vec3(const Vec3& pos, double t)>`. Replaces `wind`. Called 4× per RK4 step plus once at the muzzle, on the calling thread |
| `latitude_deg` (`std::optional`), `bearing_deg` | unset, 0 | unset (or non-finite) → no Coriolis and g = 9.80665 |
| `enable` | all true | `EffectFlags{drag, wind, coriolis, spin_drift, aero_jump}` |
| `max_time`, `max_distance`, `ground_y` | 8, 2600, 0 | `ground_y = -INFINITY` (or −1e9) means no ground |
| `gravity` (`std::optional`) | unset | overrides g |
| `diagnostics` | true | false skips the Coriolis diagnostic (`components.coriolis_m` = 0) |
| `step_s` | 0.02 | RK4 step, rounded to whole ms and clamped to 1–50 ms |

### `ShotResult`: a struct of arrays
`t`, `pos`, `vel`, `mach` and `energy` (all `std::vector`, length `size()`), plus `sg`, `stable`, `end_reason`, `tof_s`,
`components {spin_drift_m, coriolis_m, aero_jump_rad {horizontal, vertical}}`, `origin`, `gravity` and `air`.
- Samples are spaced exactly 1 ms apart, starting at the muzzle at t = 0. The last sample lies exactly on the
  termination (ground plane, `max_distance` or `max_time`).
- `pos` and `vel` include Litz spin drift, as in GDScript and JS.
- Differences from Godot: `pos`, `vel` and `mach` are **double**, where Godot uses float32 `PackedVector3Array` and
  `PackedFloat32Array`. `energy` (J, ½·m·|v|²) is an extra array.

### Gun data (`#include "GunData.h"`)
`kCalibers[]` ("9x19", "556", "308", "50bmg") and `kGuns[]` ("p17", "ar15", "m700", "m82") have every field from
`guns.gd`, with the same ids and values. `short` is renamed `short_name`, the optic is a nullable `const Optic*`, and a
caliber with no shoulder has `shoulder_dia_m` = 0. The lookups are `FindGun(id)`, `FindCaliber(id)` and
`CaliberOf(gun)`. `MakeShotParams(gun, mv_temp_offset_c = 0)` fills the ballistic fields of a `ShotParams`.

## Threading and performance
- There are no mutable statics. The G1 and G7 grids (5002 doubles each) and the standard-air density are built in
  function-local statics. C++11 makes that initialisation thread-safe, and after it they are read-only.
- The integration loop does not allocate. The only allocations are the result arrays, which are reserved once.
- MSVC `/O2` on an i9-14900HX: a 2000 m .308 shot with every effect takes **0.16 ms** (5921 samples). Godot takes
  2.3 ms and JS 5.9 ms. `SolveZeroAngle` at 100 m takes 3 µs and `DopeTable` (6 ranges) takes 40 µs.

## Test
```bash
./build_test.sh            # build with MSVC from WSL, then run every check; exit code 0 = pass
./build_test.sh quick=1    # skip the timings
./build_test.sh reps=1000  # more timing repetitions
BR_REF_JSON=/mnt/c/Users/confido_employee/BallisticRange/tests/ballistics_ref.json ./build_test.sh   # use the live reference
```
The script writes `tests/build/build.bat` (`vcvars64.bat`, then `cl /std:c++17 /O2 /EHsc /W4 /WX /permissive- /utf-8`)
and runs it with `cmd.exe /c` from `tests/build`. It then runs `tests/build/BallisticsTest.exe`. The script must live
on a Windows drive (`/mnt/c/...`).

The test reproduces every check in `ballistics_test.gd` with the same or tighter tolerances:
- **Scalar parity** for atmosphere, gravity, drag grids and Sg.
- **Trajectory parity** for 107 shots, sampled every 100 m out to 2000 m. Each shot also checks its end point, end
  reason, point count, Coriolis, spin drift and jump.
- **Zero angles**: 88 cases.
- **Dope tables**: 20.
- **Physics checks**: the published and py-ballisticcalc tables, CIPM, Somigliana, PCHIP, Miller, the vacuum
  parabola, the Coriolis and Eötvös signs and magnitudes, spin drift, jump, zero solves and monotonic dope.
- **Timing**: a 2000 m .308 shot must take < 1 ms. The GDScript limit is 8 ms.

Two kinds of check are new or different:
- **Thread safety** replaces the async check: 8 threads × 40 shots must match the single-threaded results bit for bit.
- **GunData** is checked against the gun parameters stored in the reference.

These tolerances are tighter than the GDScript ones, because the output here is double:
| check | GDScript | here |
|---|---|---|
| aero jump | 1e-6 relative | 1e-12 relative |
| `max_distance` landing | 1.5e-4 m | 1e-9 m |

## Unreal integration (BallisticRangeUE)
This directory is compiled into the `BallisticRangeUE` module in place, without copies:
`Source/BallisticRangeUE/Ballistics/BallisticCoreCompile.cpp` `#include`s `Ballistics.cpp` and `GunData.cpp`, and
`BallisticRangeUE.Build.cs` puts this directory on the module's private include path. `tests/` is not compiled by UBT.
- `Ballistics/BallisticsCoordinates.h` is the only Unreal ↔ solver conversion (the mapping above, cm ↔ m).
- `Ballistics/BallisticsSubsystem.h` (`UBallisticsSubsystem`, a game-instance subsystem) exposes shots, range samples,
  zero angles, dope tables and the gun/caliber tables to Blueprints, in Unreal units and axes (`BallisticsTypes.h`).
- Automation tests `BallisticRange.Ballistics.Coordinates` and `BallisticRange.Ballistics.Parity` (the latter re-runs
  `tests/ballistics_ref.json` through the subsystem):
  `UnrealEditor-Cmd.exe <uproject> -ExecCmds="Automation RunTests BallisticRange.Ballistics; Quit" -unattended -nullrhi -stdout`

## Dropping into another Unreal module
Copy `Ballistics.*` and `GunData.*` into a module's `Private`/`Public` folders. UBT compiles every `.cpp` under a
module, so **do not copy `tests/`**. (`BallisticsTest.cpp` is also wrapped in `#if !defined(WITH_ENGINE)` as a safety
net.) The code compiles warning-free at `/W4 /WX`. It uses only `<cmath>`, `<vector>`, `<functional>`, `<optional>`,
`<array>` and `<algorithm>`.

## Interpretations of the GDScript
- **Dictionary to struct**: `_num()` falls back to the default for non-numeric values. Typed fields make that
  impossible, so it is dropped. `latitude_deg` and `gravity` are `std::optional` because "key absent" matters for
  them. The nested `atmosphere: {…}` form is not ported, so set `temp_c`, `pressure_hpa` and `humidity` directly.
- **Unknown drag model** (GD: `push_error`, falls back to G1): `DragModel` is an enum, and `ParseDragModel` returns
  false for unknown names.
- **NaN safety**: the GDScript would hang on a NaN or infinite `max_time` and has undefined behaviour for `int(NaN)`
  Mach. Here, `max_time` NaN → 0 and `max_time` is capped at 3600 s. A non-positive or NaN Mach uses `grid[0]`, as
  `drag_cd()` already does. Finite inputs give the same results as before.
- **Float32**: Godot rounds `wind`, `origin` and the output samples to float32. This port keeps double everywhere,
  which is closer to the JS reference. For example, the jump angle matches to 3e-16 relative, where Godot gets 1e-7.
- **`DopeTable` with duplicate ranges**: a stable sort is used. GDScript's `sort_custom` is unstable, but either order
  gives identical rows.
