// BRPlasticCore — engine-independent elastic-plastic thin-shell lattice (PLASTIC owns this file; used by BRPlastic.cpp).
// Plain C++ (no UE headers) so the solver can also be built and calibrated natively (see BRPlastic.cpp header comment).
//
// Model (SI units, positions in metres relative to the patch origin):
//   nodes      lumped masses rho * t * (1/3 of the incident triangle areas); pinned nodes (InvMass 0) = the undamaged
//              structure around the patch.
//   membrane   one XPBD distance constraint per lattice edge, stiffness E t (A0 + A1) / l^2 (= the triangular-lattice
//              equivalent of an isotropic membrane), FORCE-LIMITED at the membrane yield force 2/3 sigma_y t (A0+A1) / l:
//              the part of a correction the yield force cannot deliver becomes permanent rest-length change (perfect
//              plasticity + linear isotropic hardening, BeamNG "beamDeform" in continuum units).
//   bending    one corotated quadratic hinge per interior edge (Bergou et al. 2006 cotangent stencil, |K x| = |e| theta),
//              stiffness 3 D / (A0 + A1), D = E t^3 / 12 (1 - nu^2); the hinge generalised force is the bending moment
//              per unit length and is capped at the plastic moment sigma_y t^2 / 4 -> rest curvature moves (DMM-style
//              additive plastic strain, no creep parameter needed: the return mapping is exact for XPBD).
//   rate       Cowper-Symonds dynamic yield factor 1 + (eps_dot / D)^(1/q) from the current strain rate.
//   failure    damage per edge = membrane plastic strain + prior strain carried in from the mesh + w * bending surface
//              strain; above the ultimate strain the two triangles of that edge erode (crack), reported as tears.
//   loads      rigid indenter (bullet: mass / calibre / speed, energy budget from the ballistics), point impulse
//              (debris contact), blast specific impulse per node (reflection factor by incidence).
//   time       small-step XPBD (one Gauss-Seidel sweep per substep, Macklin 2019), dt from the bending wave speed and
//              the indenter speed; a dynamic phase until the kinetic energy is absorbed, then a short quasi-static
//              relaxation (plasticity off) and the lattice is settled.
#pragma once
#include <vector>
#include <cstdint>
#include <cmath>

namespace BRPlasticCore
{
	struct FV3
	{
		float X = 0, Y = 0, Z = 0;
		FV3() = default;
		FV3(float InX, float InY, float InZ) : X(InX), Y(InY), Z(InZ) {}
		FV3 operator+(const FV3& O) const { return FV3(X + O.X, Y + O.Y, Z + O.Z); }
		FV3 operator-(const FV3& O) const { return FV3(X - O.X, Y - O.Y, Z - O.Z); }
		FV3 operator*(float S) const { return FV3(X * S, Y * S, Z * S); }
		FV3 operator-() const { return FV3(-X, -Y, -Z); }
		FV3& operator+=(const FV3& O) { X += O.X; Y += O.Y; Z += O.Z; return *this; }
		FV3& operator-=(const FV3& O) { X -= O.X; Y -= O.Y; Z -= O.Z; return *this; }
		FV3& operator*=(float S) { X *= S; Y *= S; Z *= S; return *this; }
		float Dot(const FV3& O) const { return X * O.X + Y * O.Y + Z * O.Z; }
		FV3 Cross(const FV3& O) const { return FV3(Y * O.Z - Z * O.Y, Z * O.X - X * O.Z, X * O.Y - Y * O.X); }
		float Len2() const { return X * X + Y * Y + Z * Z; }
		float Len() const { return std::sqrt(Len2()); }
		FV3 Norm() const { const float L = Len(); return L > 1e-30f ? *this * (1.0f / L) : FV3(0, 0, 0); }
	};

	struct FMaterial
	{
		double E = 200e9;            // Young's modulus, Pa
		double Nu = 0.29;
		double Rho = 7850.0;         // kg/m3
		double T = 0.0012;           // gauge, m
		double SigY = 250e6;         // static yield, Pa
		double H = 600e6;            // linear hardening modulus, Pa
		double EpsFail = 0.28;       // ultimate (failure) equivalent plastic strain
		double CsD = 40.4, CsQ = 5.0, RateMax = 2.5;   // Cowper-Symonds (mild steel D = 40.4 /s, q = 5)
		double BendDamageWeight = 0.35;                // share of the bending surface strain that counts toward tearing
		double CompressionKnockdown = 1.0;             // compressive membrane yield / tensile yield (shell-buckling knockdown,
		                                               // NASA SP-8007 style: imperfection-triggered buckling below the lattice scale)
	};

	struct FConfig
	{
		double Cfl = 1.5;            // dt = Cfl * h^2 / sqrt(D / rho t)
		double HingeSpeedMs = 250;   // dt <= 0.5 h / HingeSpeed (plastic-hinge front resolved)
		double IndenterCfl = 0.35;   // dt <= IndenterCfl * h / bullet speed
		double NodeCfl = 0.1;        // dt <= NodeCfl * h / max node speed (fast transients resolved, slow tail cheap)
		double MinDt = 2e-7, MaxDt = 2e-4;
		double DampingPerS = 30;     // mass-proportional damping in the dynamic phase (plasticity is the real dissipation)
		double SettleDampingPerS = 6000;  // once plastic flow has stopped: dynamic relaxation of the elastic rebound
		double PlasticQuietS = 0.0003;    // no yielding for this long (after it yielded) -> plastic phase over
		double ElasticQuietS = 0.0006;    // ... or never yielded (significantly) for this long
		double QuietWorkFrac = 0.002;     // plastic work below this share of the input energy is "no yielding"
		double QuietKeFrac = 0.35;        // ... and the kinetic energy must have fallen below this share of the input
		double SettleHoldS = 0.0006;      // the damped settle runs at least this long (~3.6 time constants at 6000/s)
		double SettleDtScale = 1.0;       // time step multiplier during the damped settle
		double MaxSimS = 0.012;      // dynamic phase cap (simulated seconds)
		double SettleKeFrac = 0.002; // dynamic phase ends when KE < this x peak KE (and no indenter)
		double SettleKeAbsJ = 0.001; // ... or below this absolute kinetic energy
		double SettleMinS = 0.0004;  // ... but not before this much simulated time after the last load
		int RelaxSubsteps = 10;      // quasi-static relaxation iterations after the dynamic phase
		double RelaxBeta = 0.0;      // momentum of the final relaxation iterations
		double RelaxDtScale = 1.0;   // relaxation pseudo time step = this x the dynamic dt
		int FrameEvery = 4;          // hinge corotation frames refreshed every N substeps
		double RateLengthH = 6.0;    // strain rate = max node speed / (RateLengthH * h)
		double TearMinLenH = 1.5;    // tears shorter than this (in h) are not reported
		double HoleTearMarginH = 1.2;// erosion within hole radius + margin of a marked hole is part of that hole
		bool bDebugNoPlastic = false, bDebugNoCorot = false, bDebugNoHinge = false, bDebugNoEdge = false;
		bool bAlternateSweep = false;
		bool bColorOrder = true;     // graph-coloured constraint order (independent neighbours in the sweep)
	};

	struct FInput
	{
		std::vector<FV3> Pos;         // rest positions (m, patch-relative)
		std::vector<int> Tri;         // 3 per triangle; winding: normal = (c - a) x (b - a) points outward (UE convention)
		std::vector<uint8_t> Pinned;  // per node
		std::vector<float> Carry;     // per node prior plastic strain (may be empty)
	};

	struct FTearOut { FV3 Pos; FV3 Dir; float Len = 0; float Strain = 0; };

	struct FStats
	{
		int Nodes = 0, Edges = 0, Hinges = 0, Tris = 0, Pinned = 0;
		long long Substeps = 0;
		double SimTimeS = 0, CpuMs = 0, Dt = 0, H = 0;
		double MaxDisp = 0, MaxPlastic = 0, PeakKE = 0, PlasticWorkJ = 0;
		int ErodedTris = 0, BlowUps = 0;
		double IndenterWorkJ = 0;
	};

	class FSolver
	{
	public:
		bool Init(const FInput& In, const FMaterial& Mat, const FConfig& Cfg);

		/** Pure momentum transfer (N*s) along Dir to the nodes within Radius of Pos (uniform velocity change); optional
		 *  energy cap (J, <= 0 = none). */
		void AddImpulse(const FV3& Pos, const FV3& Dir, double ImpulseNs, double RadiusM, double EnergyCapJ);
		/** Rigid projectile: mass, speed along Dir, nose radius, nose roundness (0 flat .. 1 hemispherical). It pushes the
		 *  sheet until it has done WorkCapJ of work (then it has broken through: bPerforate opens a hole of HoleR) or until
		 *  it stops / rebounds. */
		void AddIndenter(const FV3& Pos, const FV3& Dir, double MassKg, double SpeedMs, double NoseR, double Roundness,
		                 double WorkCapJ, bool bPerforate, double HoleR);
		/** Bullet (or any fast projectile) load by the rigid-plastic mode approximation (Martin & Symonds 1966): the
		 *  momentum P (N*s) and the dishing energy W (J) actually transferred to the sheet set a cone velocity field
		 *  v(r) = v0 (1 - r / Rd) along Dir around Pos whose radius follows from both (P^2 / 2W = effective mass);
		 *  Rd is kept >= MinRadius (finer motion is the sub-grid plug / petals: the energy is reduced, P kept).
		 *  Returns the radius used (m). */
		double AddProjectileField(const FV3& Pos, const FV3& Dir, double MomentumNs, double EnergyJ, double MinRadiusM, double MaxRadiusM, double InnerRadiusM = 0);
		/** Blast: incident specific impulse (Pa*s) at distance RefDistM from Src; per node scaled (RefDist / d)^Decay and
		 *  by the reflection factor (1 + cos incidence); faces turned away get nothing. Seeded +-Variation noise. */
		void AddBlast(const FV3& Src, double IncImpulsePaS, double RefDistM, double Decay, double Variation, uint32_t Seed);
		/** Removes the lattice material within R of Pos (a hole cut in the render mesh). */
		void MarkHole(const FV3& Pos, double R);

		/** Runs substeps until settled or the CPU budget / substep cap is used. Returns true while still active. */
		bool Step(double BudgetMs, int MaxSubsteps);
		bool IsActive() const { return Phase != 0; }
		/** Test hook: N quasi-static iterations (plasticity off) with momentum Beta at DtScale x dt. */
		void Relax(int Iters, double Beta, double DtScale);
		/** Instantly finish (settle) - used before discarding a lattice. */
		void Finish(double BudgetMs);

		void TakeTears(std::vector<FTearOut>& Out);
		FStats Stats() const;

		// node normals of the current state (area weighted, outward)
		void ComputeNormals(const std::vector<FV3>& P, std::vector<FV3>& OutN) const;
		/** Equivalent plastic strain (damage measure) per node, max over incident live edges. */
		void NodeStrain(std::vector<float>& Out) const;

		// ── state (read by the glue) ──
		std::vector<FV3> X, X0, V, Prev;
		std::vector<float> InvM, Mass, Carry;
		std::vector<uint8_t> Pinned, NodeDead;
		std::vector<int> TA, TB, TC;               // triangles
		std::vector<int> TE[3];                    // triangle edges
		std::vector<uint8_t> TAlive;
		std::vector<float> TArea0;
		double H = 0.01;                           // mean rest edge length (m)
		FMaterial M;
		FConfig C;

	private:
		// edges: hot data packed (A < 0 = dead), topology separate
		struct FEdge { int A, B; float Rest, Alpha, Fy0, Eps, Carry, Lam; };
		std::vector<FEdge> Ed;
		std::vector<int> ETopoA, ETopoB;            // edge endpoints (kept when the edge dies)
		std::vector<float> ERest0;
		std::vector<int> ET0, ET1, EHinge;          // adjacent triangles, hinge index or -1
		// hinges: hot (I[0] < 0 = dead) + cold
		struct FHingeHot { int I[4]; float K[4]; float S, Alpha, My0, Eps, Carry; float BW[3]; float Lam[3]; };
		struct FHingeCold { float Len, Wh; float BL[3]; float F[9]; int Edge; };
		std::vector<FHingeHot> Hh;
		std::vector<FHingeCold> Hc;
		std::vector<FV3> TN;                         // triangle normals scratch
		std::vector<int> Yielded;                    // edges that yielded this substep
		std::vector<double> SPrev;                   // indenter positions at the start of the substep
		bool bHingeSDirty = false;
		void EdgePass(bool bFwd, bool bPlastic, float InvDt2, float HardK, float RateDt2);
		void HingePass(bool bFwd, bool bPlastic, float InvDt2, float HardK, float RateDt2);
		void RefreshHingeS();
		void ColorOrder();

		struct FIndenter
		{
			FV3 O, D;
			double S = 0, U = 0, U0 = 0, Mass = 0.008, R = 0.0045, Round = 1.0, WorkCap = 0, Work = 0, HoleR = 0;
			bool bActive = false, bPerforate = false;
			std::vector<int> Cand;
		};
		std::vector<FIndenter> Ind;
		struct FHole { FV3 P; float R; };
		std::vector<FHole> Holes;
		std::vector<int> PendingEroded;

		int Phase = 0;               // 0 settled, 1 dynamic, 2 relax
		void KillFloppy();
		int RelaxLeft = 0;
		double Dt = 1e-5, DtBase = 1e-5;
		double SimTime = 0, LoadTime = 0, PeakKE = 0, PlasticWork = 0, IndWork = 0, CpuMs = 0;
		long long NSub = 0;
		int Eroded = 0, LastErodedCheck = 0;
		bool bFree = false;
		bool bForward = true;
		double MaxDispCache = 0;
		double CurRate = 1.0;
		double LastYieldTime = 0;
		double EnergyIn = 0;          // kinetic energy put in by the loads since the last settle (blow-up guard)
		std::vector<FV3> Snap;        // positions at the first load since the last settle
		int BlowUps = 0;
		bool bSafeMode = false;
		std::vector<FV3> VLoad;       // velocities right after the load (safe-mode retry)
		double VMaxPrev = 0;
		double QuietSince = -1.0;
		double WorkMark = 0;
		double LastKe = 0;

		void Substep();
		void RefreshFrames();
		void ErodeEdge(int E);
		void KillTri(int T);
		void RemoveRigidMotion();
		void BeginLoad();
		void UpdateDt();
		double KineticEnergy() const;
	};
}
