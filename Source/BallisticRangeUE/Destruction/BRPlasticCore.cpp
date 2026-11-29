// BRPlasticCore implementation (PLASTIC). Engine-independent: only the C++ standard library. See BRPlasticCore.h.
#include "Destruction/BRPlasticCore.h"
#include <unordered_map>
#include <algorithm>
#include <chrono>

namespace BRPlasticCore
{
	namespace
	{
		inline double NowMs()
		{
			using namespace std::chrono;
			return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
		}
		inline float Cot(const FV3& A, const FV3& B)   // cot of the angle between A and B, clamped (angles >= ~11 deg)
		{
			const float S = A.Cross(B).Len();
			return S > 1e-20f ? std::min(5.0f, std::max(-5.0f, A.Dot(B) / S)) : 0.0f;
		}
		inline FV3 TriN(const FV3& A, const FV3& B, const FV3& C) { return (C - A).Cross(B - A); }   // UE winding, |n| = 2 area
		inline uint32_t Hash32(uint32_t X)
		{
			X ^= X >> 16; X *= 0x7feb352dU; X ^= X >> 15; X *= 0x846ca68bU; X ^= X >> 16;
			return X;
		}
	}

	// ───────────────────────────── setup ─────────────────────────────

	bool FSolver::Init(const FInput& In, const FMaterial& Mat, const FConfig& Cfg)
	{
		M = Mat;
		C = Cfg;
		const int N = int(In.Pos.size());
		if (N < 3 || In.Tri.size() < 3) return false;
		X = In.Pos; X0 = In.Pos; Prev = In.Pos;
		V.assign(N, FV3());
		Mass.assign(N, 0.0f);
		InvM.assign(N, 0.0f);
		Pinned.assign(N, 0);
		NodeDead.assign(N, 0);
		Carry.assign(N, 0.0f);
		for (int I = 0; I < N; ++I)
		{
			if (I < int(In.Pinned.size())) Pinned[I] = In.Pinned[I];
			if (I < int(In.Carry.size())) Carry[I] = std::max(0.0f, In.Carry[I]);
		}
		const double Rt = M.Rho * M.T;
		std::unordered_map<uint64_t, int> EdgeMap;
		EdgeMap.reserve(In.Tri.size() * 2);
		auto Key = [](int A, int B) { const uint32_t Lo = uint32_t(std::min(A, B)), Hi = uint32_t(std::max(A, B)); return (uint64_t(Hi) << 32) | Lo; };
		ETopoA.clear(); ETopoB.clear(); ET0.clear(); ET1.clear();
		for (int Q = 0; Q < 3; ++Q) TE[Q].clear();
		TA.clear(); TB.clear(); TC.clear(); TAlive.clear(); TArea0.clear();
		for (size_t K = 0; K + 2 < In.Tri.size(); K += 3)
		{
			const int A = In.Tri[K], B = In.Tri[K + 1], Cc = In.Tri[K + 2];
			if (A < 0 || B < 0 || Cc < 0 || A >= N || B >= N || Cc >= N || A == B || B == Cc || A == Cc) continue;
			const float Area = 0.5f * TriN(X[A], X[B], X[Cc]).Len();
			if (!(Area > 1e-12f)) continue;
			const int Vv[3] = { A, B, Cc };
			bool bOk = true;
			for (int Q = 0; Q < 3 && bOk; ++Q)
			{
				auto It = EdgeMap.find(Key(Vv[Q], Vv[(Q + 1) % 3]));
				if (It != EdgeMap.end() && ET1[It->second] >= 0) bOk = false;   // would be non-manifold
			}
			if (!bOk) continue;
			const int T = int(TA.size());
			TA.push_back(A); TB.push_back(B); TC.push_back(Cc);
			TAlive.push_back(1);
			TArea0.push_back(Area);
			for (int Q = 0; Q < 3; ++Q)
			{
				const int P0 = Vv[Q], P1 = Vv[(Q + 1) % 3];
				const uint64_t Kk = Key(P0, P1);
				auto It = EdgeMap.find(Kk);
				int E;
				if (It == EdgeMap.end())
				{
					E = int(ETopoA.size());
					EdgeMap.emplace(Kk, E);
					ETopoA.push_back(P0); ETopoB.push_back(P1);
					ET0.push_back(T); ET1.push_back(-1);
				}
				else
				{
					E = It->second;
					ET1[E] = T;
				}
				TE[Q].push_back(E);
			}
			for (int Q = 0; Q < 3; ++Q) Mass[Vv[Q]] += float(Rt * Area / 3.0);
		}
		const int NT = int(TA.size()), NE = int(ETopoA.size());
		if (NT == 0) return false;
		int NPin = 0;
		for (int I = 0; I < N; ++I)
		{
			if (Mass[I] <= 0.0f) { NodeDead[I] = 1; InvM[I] = 0.0f; continue; }
			InvM[I] = Pinned[I] ? 0.0f : 1.0f / Mass[I];
			NPin += Pinned[I] ? 1 : 0;
		}
		bFree = NPin < 3;
		// edges
		Ed.resize(NE);
		ERest0.resize(NE);
		EHinge.assign(NE, -1);
		double SumL = 0;
		for (int E = 0; E < NE; ++E)
		{
			FEdge& Q = Ed[E];
			Q.A = ETopoA[E]; Q.B = ETopoB[E];
			const float L = (X[Q.A] - X[Q.B]).Len();
			Q.Rest = ERest0[E] = L;
			SumL += L;
			const double Asum = double(TArea0[ET0[E]]) + (ET1[E] >= 0 ? double(TArea0[ET1[E]]) : 0.0);
			Q.Alpha = float(1.0 / (M.E * M.T * Asum / std::max(1e-12, double(L) * L)));
			Q.Fy0 = float(2.0 / 3.0 * M.SigY * M.T * Asum / std::max(1e-9, double(L)));
			Q.Eps = 0.0f;
			Q.Carry = 0.5f * (Carry[Q.A] + Carry[Q.B]);
			Q.Lam = 0.0f;
		}
		H = SumL / std::max(1, NE);
		// hinges (quadratic bending stencil per interior edge)
		const double D = M.E * M.T * M.T * M.T / (12.0 * (1.0 - M.Nu * M.Nu));
		Hh.clear(); Hc.clear();
		Hh.reserve(NE); Hc.reserve(NE);
		for (int E = 0; E < NE; ++E)
		{
			if (ET1[E] < 0) continue;
			const int I0 = ETopoA[E], I1 = ETopoB[E];
			auto Opp = [&](int T) { const int A = TA[T], B = TB[T], Cc = TC[T]; return (A != I0 && A != I1) ? A : (B != I0 && B != I1) ? B : Cc; };
			const int I2 = Opp(ET0[E]), I3 = Opp(ET1[E]);
			const FV3 E0 = X[I1] - X[I0], E1 = X[I2] - X[I0], E2 = X[I3] - X[I0], E3 = X[I2] - X[I1], E4 = X[I3] - X[I1];
			const float A0 = Cot(E0, E1), B0 = Cot(E0, E2), A1 = Cot(-E0, E3), B1 = Cot(-E0, E4);
			FHingeHot H1;
			FHingeCold H2;
			H1.I[0] = I0; H1.I[1] = I1; H1.I[2] = I2; H1.I[3] = I3;
			H1.K[0] = A1 + B1; H1.K[1] = A0 + B0; H1.K[2] = -(A0 + A1); H1.K[3] = -(B0 + B1);
			const double Asum = double(TArea0[ET0[E]]) + double(TArea0[ET1[E]]);
			H1.Alpha = float(Asum / (3.0 * D));
			H1.My0 = float(M.SigY * M.T * M.T / 4.0);
			H1.Eps = 0.0f;
			H1.Carry = 0.25f * (Carry[I0] + Carry[I1] + Carry[I2] + Carry[I3]);
			H1.S = 0.0f;
			for (int Q = 0; Q < 4; ++Q) H1.S += InvM[H1.I[Q]] * H1.K[Q] * H1.K[Q];
			FV3 Kx;
			for (int Q = 0; Q < 4; ++Q) Kx += X[H1.I[Q]] * H1.K[Q];
			H1.BW[0] = Kx.X; H1.BW[1] = Kx.Y; H1.BW[2] = Kx.Z;
			H1.Lam[0] = H1.Lam[1] = H1.Lam[2] = 0.0f;
			H2.Len = E0.Len();
			H2.Wh = float(Asum / (3.0 * std::max(1e-9f, H2.Len)));
			for (int Q = 0; Q < 9; ++Q) H2.F[Q] = (Q % 4 == 0) ? 1.0f : 0.0f;   // identity until the first refresh
			H2.BL[0] = Kx.X; H2.BL[1] = Kx.Y; H2.BL[2] = Kx.Z;
			H2.Edge = E;
			EHinge[E] = int(Hh.size());
			Hh.push_back(H1);
			Hc.push_back(H2);
		}
		if (C.bColorOrder) ColorOrder();
		// initial corotation frames: the rest curvature vector is EXPRESSED in its hinge frame (not rotated by it)
		{
			const int NT0 = int(TA.size());
			TN.resize(NT0);
			for (int T = 0; T < NT0; ++T) TN[T] = TriN(X[TA[T]], X[TB[T]], X[TC[T]]).Norm();
			for (size_t K = 0; K < Hh.size(); ++K)
			{
				FHingeHot& A = Hh[K];
				FHingeCold& B = Hc[K];
				const FV3 Tt = (X[A.I[1]] - X[A.I[0]]).Norm();
				FV3 Nn = TN[ET0[B.Edge]] + TN[ET1[B.Edge]];
				Nn = (Nn - Tt * Nn.Dot(Tt)).Norm();
				if (Nn.Len2() < 0.5f) Nn = (std::fabs(Tt.Z) < 0.9f ? FV3(0, 0, 1) : FV3(1, 0, 0)).Cross(Tt).Norm();
				const FV3 Ss = Nn.Cross(Tt);
				B.F[0] = Tt.X; B.F[1] = Tt.Y; B.F[2] = Tt.Z;
				B.F[3] = Ss.X; B.F[4] = Ss.Y; B.F[5] = Ss.Z;
				B.F[6] = Nn.X; B.F[7] = Nn.Y; B.F[8] = Nn.Z;
				const FV3 Bw(A.BW[0], A.BW[1], A.BW[2]);
				B.BL[0] = Bw.Dot(Tt); B.BL[1] = Bw.Dot(Ss); B.BL[2] = Bw.Dot(Nn);
			}
		}
		const double Cb = std::sqrt(D / Rt);
		DtBase = std::min(C.Cfl * H * H / std::max(1e-9, Cb), 0.5 * H / std::max(1.0, C.HingeSpeedMs));
		DtBase = std::min(std::max(DtBase, C.MinDt), C.MaxDt);
		Dt = DtBase;
		Phase = 0;
		return true;
	}

	void FSolver::ColorOrder()
	{
		// greedy colouring: consecutive constraints of one colour share no node, so the Gauss-Seidel sweep has no
		// store -> load dependency chain between neighbours (the CPU overlaps them). The palindromic sweep stays symmetric.
		const int N = int(X.size());
		const int NE = int(Ed.size());
		{
			std::vector<uint64_t> Used(N, 0);
			std::vector<int> Col(NE, 0);
			for (int E = 0; E < NE; ++E)
			{
				const uint64_t M2 = Used[Ed[E].A] | Used[Ed[E].B];
				int Cc = 0;
				while (Cc < 63 && (M2 >> Cc & 1ull)) ++Cc;
				Col[E] = Cc;
				Used[Ed[E].A] |= 1ull << Cc; Used[Ed[E].B] |= 1ull << Cc;
			}
			std::vector<int> Ord(NE);
			for (int E = 0; E < NE; ++E) Ord[E] = E;
			std::stable_sort(Ord.begin(), Ord.end(), [&](int A, int B) { return Col[A] < Col[B]; });
			std::vector<int> Inv(NE);
			for (int K = 0; K < NE; ++K) Inv[Ord[K]] = K;
			auto PermI = [&](std::vector<int>& V) { std::vector<int> O(V.size()); for (int K = 0; K < NE; ++K) O[K] = V[Ord[K]]; V.swap(O); };
			std::vector<FEdge> E2(NE); std::vector<float> R2(NE);
			for (int K = 0; K < NE; ++K) { E2[K] = Ed[Ord[K]]; R2[K] = ERest0[Ord[K]]; }
			Ed.swap(E2); ERest0.swap(R2);
			PermI(ET0); PermI(ET1); PermI(EHinge); PermI(ETopoA); PermI(ETopoB);
			for (int Q = 0; Q < 3; ++Q) for (int& E : TE[Q]) E = Inv[E];
			for (FHingeCold& Hcc : Hc) Hcc.Edge = Inv[Hcc.Edge];
		}
		{
			const int NH = int(Hh.size());
			std::vector<uint64_t> Used(N, 0);
			std::vector<int> Col(NH, 0);
			for (int K = 0; K < NH; ++K)
			{
				const FHingeHot& A = Hh[K];
				const uint64_t M2 = Used[A.I[0]] | Used[A.I[1]] | Used[A.I[2]] | Used[A.I[3]];
				int Cc = 0;
				while (Cc < 63 && (M2 >> Cc & 1ull)) ++Cc;
				Col[K] = Cc;
				for (int Q = 0; Q < 4; ++Q) Used[A.I[Q]] |= 1ull << Cc;
			}
			std::vector<int> Ord(NH);
			for (int K = 0; K < NH; ++K) Ord[K] = K;
			std::stable_sort(Ord.begin(), Ord.end(), [&](int A, int B) { return Col[A] < Col[B]; });
			std::vector<int> Inv(NH);
			for (int K = 0; K < NH; ++K) Inv[Ord[K]] = K;
			std::vector<FHingeHot> H1(NH); std::vector<FHingeCold> H2(NH);
			for (int K = 0; K < NH; ++K) { H1[K] = Hh[Ord[K]]; H2[K] = Hc[Ord[K]]; }
			Hh.swap(H1); Hc.swap(H2);
			for (int& Hi : EHinge) if (Hi >= 0) Hi = Inv[Hi];
		}
	}

	void FSolver::RefreshFrames()
	{
		const int NT = int(TA.size());
		TN.resize(NT);
		for (int T = 0; T < NT; ++T) TN[T] = TAlive[T] ? TriN(X[TA[T]], X[TB[T]], X[TC[T]]).Norm() : FV3();
		const int NH = int(Hh.size());
		for (int K = 0; K < NH; ++K)
		{
			FHingeHot& A = Hh[K];
			if (A.I[0] < 0) continue;
			FHingeCold& B = Hc[K];
			const float L0 = A.BW[0] * B.F[0] + A.BW[1] * B.F[1] + A.BW[2] * B.F[2];
			const float L1 = A.BW[0] * B.F[3] + A.BW[1] * B.F[4] + A.BW[2] * B.F[5];
			const float L2 = A.BW[0] * B.F[6] + A.BW[1] * B.F[7] + A.BW[2] * B.F[8];
			const FV3 Tt = (X[A.I[1]] - X[A.I[0]]).Norm();
			FV3 Nn = TN[ET0[B.Edge]] + TN[ET1[B.Edge]];
			Nn = (Nn - Tt * Nn.Dot(Tt)).Norm();
			if (Nn.Len2() < 0.5f) continue;   // degenerate (folded flat): keep the old frame
			const FV3 Ss = Nn.Cross(Tt);
			B.F[0] = Tt.X; B.F[1] = Tt.Y; B.F[2] = Tt.Z;
			B.F[3] = Ss.X; B.F[4] = Ss.Y; B.F[5] = Ss.Z;
			B.F[6] = Nn.X; B.F[7] = Nn.Y; B.F[8] = Nn.Z;
			B.BL[0] = L0; B.BL[1] = L1; B.BL[2] = L2;
			const FV3 Nb = Tt * L0 + Ss * L1 + Nn * L2;
			A.BW[0] = Nb.X; A.BW[1] = Nb.Y; A.BW[2] = Nb.Z;
		}
	}

	double FSolver::KineticEnergy() const
	{
		double K = 0;
		for (size_t I = 0; I < X.size(); ++I) if (InvM[I] > 0) K += 0.5 * Mass[I] * V[I].Len2();
		return K;
	}

	void FSolver::BeginLoad()
	{
		if (Phase != 1) { PeakKE = 0; EnergyIn = 0; Snap = X; WorkMark = PlasticWork; bSafeMode = false; }
		EnergyIn = std::max(EnergyIn, 0.0);
		Phase = 1;
		LoadTime = SimTime;
	}

	// ───────────────────────────── loads ─────────────────────────────

	void FSolver::AddImpulse(const FV3& Pos, const FV3& Dir, double J, double R, double ECap)
	{
		const FV3 D = Dir.Norm();
		if (D.Len2() < 0.5f || !(J > 0)) return;
		R = std::max(R, 0.75 * H);
		std::vector<std::pair<int, float>> W;
		double Sm = 0;
		for (size_t I = 0; I < X.size(); ++I)
		{
			if (InvM[I] <= 0) continue;
			const double Dd = (X[I] - Pos).Len();
			if (Dd >= R) continue;
			const float F = float((1.0 - (Dd / R) * (Dd / R)) * (1.0 - (Dd / R) * (Dd / R)));
			W.push_back({ int(I), F });
			Sm += Mass[I] * F;
		}
		if (W.empty() || Sm <= 0) return;
		double Cc = J / Sm;
		double Ke = 0;
		for (auto& P : W) Ke += 0.5 * Mass[P.first] * (Cc * P.second) * (Cc * P.second);
		if (ECap > 0 && Ke > ECap) Cc *= std::sqrt(ECap / Ke);
		BeginLoad();
		const double K0 = KineticEnergy();
		for (auto& P : W) V[P.first] += D * float(Cc * P.second);
		EnergyIn += std::max(0.0, KineticEnergy() - K0);
	}

	double FSolver::AddProjectileField(const FV3& Pos, const FV3& Dir, double P, double W, double MinR, double MaxR, double InnerR)
	{
		const FV3 D = Dir.Norm();
		if (D.Len2() < 0.5f || !(P > 0) || !(W > 0)) return 0;
		std::vector<std::pair<int, float>> Cand;   // node, distance from the hole rim
		for (size_t I = 0; I < X.size(); ++I)
		{
			if (InvM[I] <= 0) continue;
			const float Dd = (X[I] - Pos).Len() - float(InnerR);
			if (Dd < MaxR) Cand.push_back({ int(I), std::max(0.0f, Dd) });
		}
		if (Cand.empty()) return 0;
		auto Sums = [&](double R, double& P1, double& E1)
		{
			P1 = 0; E1 = 0;
			for (auto& Cn : Cand)
			{
				const double F = std::max(0.0, 1.0 - Cn.second / R);
				P1 += Mass[Cn.first] * F;
				E1 += 0.5 * Mass[Cn.first] * F * F;
			}
		};
		// the effective mass P1^2 / 2 E1 of the unit cone grows with its radius: match P^2 / 2W
		const double Meff = P * P / (2.0 * W);
		double Lo = std::max(MinR, 1.5 * H), Hi = std::max(Lo * 1.01, MaxR);
		double P1, E1;
		Sums(Lo, P1, E1);
		double R = Lo;
		if (E1 > 0 && P1 * P1 / (2.0 * E1) < Meff)
		{
			for (int It = 0; It < 30; ++It)
			{
				const double Mid = 0.5 * (Lo + Hi);
				Sums(Mid, P1, E1);
				if (E1 > 0 && P1 * P1 / (2.0 * E1) < Meff) Lo = Mid; else Hi = Mid;
			}
			R = 0.5 * (Lo + Hi);
		}
		Sums(R, P1, E1);
		if (P1 <= 0) return 0;
		double V0 = P / P1;                                     // the momentum the bullet gave ...
		if (E1 * V0 * V0 > W) V0 = std::sqrt(W / E1);            // ... but never more energy than the dishing budget
		BeginLoad();
		const double K0 = KineticEnergy();
		for (auto& Cn : Cand)
		{
			const double F = std::max(0.0, 1.0 - Cn.second / R);
			if (F > 0) V[Cn.first] += D * float(V0 * F);
		}
		EnergyIn += std::max(0.0, KineticEnergy() - K0);
		return R;
	}

	void FSolver::AddIndenter(const FV3& Pos, const FV3& Dir, double MassKg, double SpeedMs, double NoseR, double Roundness,
	                          double WorkCapJ, bool bPerforate, double HoleR)
	{
		FIndenter B;
		B.D = Dir.Norm();
		if (B.D.Len2() < 0.5f || !(SpeedMs > 0) || !(MassKg > 0)) return;
		B.O = Pos;
		B.S = 0;
		B.U = B.U0 = SpeedMs;
		B.Mass = MassKg;
		B.R = std::max(NoseR, 1e-4);
		B.Round = std::min(std::max(Roundness, 0.0), 1.0);
		B.WorkCap = WorkCapJ > 0 ? WorkCapJ : 0.5 * MassKg * SpeedMs * SpeedMs;
		B.Work = 0;
		B.bActive = true;
		B.bPerforate = bPerforate;
		B.HoleR = HoleR;
		const double Rc = B.R + 2.0 * H;
		for (size_t I = 0; I < X.size(); ++I)
		{
			if (NodeDead[I]) continue;
			const FV3 Rr = X[I] - B.O;
			const float Z = Rr.Dot(B.D);
			const float Lat2 = Rr.Len2() - Z * Z;
			if (Lat2 < Rc * Rc && Z > -0.05f) B.Cand.push_back(int(I));
		}
		Ind.push_back(B);
		BeginLoad();
		EnergyIn += 0.5 * MassKg * SpeedMs * SpeedMs;
	}

	void FSolver::AddBlast(const FV3& Src, double Inc, double RefDist, double Decay, double Var, uint32_t Seed)
	{
		if (!(Inc > 0)) return;
		std::vector<FV3> Nn;
		ComputeNormals(X, Nn);
		BeginLoad();
		const double K0 = KineticEnergy();
		const double Rt = M.Rho * M.T;
		for (size_t I = 0; I < X.size(); ++I)
		{
			if (InvM[I] <= 0) continue;
			const FV3 Rr = X[I] - Src;
			const double Dd = std::max(0.05f, Rr.Len());
			const FV3 U = Rr * float(1.0 / Dd);
			const float Cs = -Nn[I].Dot(U);               // > 0: outward normal faces the source
			const float Ac = std::fabs(Cs);
			const double Noise = 1.0 + Var * ((Hash32(uint32_t(I) * 2654435761U ^ Seed) & 0xffff) / 32767.5 - 1.0);
			const double Imp = Inc * std::pow(std::max(0.05, RefDist) / Dd, Decay) * (1.0 + Ac) * Noise;
			const FV3 Push = Nn[I] * (Cs > 0 ? -1.0f : 1.0f);   // away from the source, along the surface normal
			V[I] += Push * float(Imp * Ac / Rt);
		}
		EnergyIn += std::max(0.0, KineticEnergy() - K0);
	}

	// ───────────────────────────── topology changes ─────────────────────────────

	void FSolver::KillTri(int T)
	{
		if (T < 0 || T >= int(TA.size()) || !TAlive[T]) return;
		TAlive[T] = 0;
		const double Am = M.Rho * M.T * TArea0[T] / 3.0;
		const int Vv[3] = { TA[T], TB[T], TC[T] };
		for (int Q = 0; Q < 3; ++Q)
		{
			const int I = Vv[Q];
			Mass[I] = float(std::max(0.0, double(Mass[I]) - Am));
			if (Mass[I] < 1e-9f) { NodeDead[I] = 1; InvM[I] = 0.0f; V[I] = FV3(); }
			else if (!Pinned[I]) InvM[I] = 1.0f / Mass[I];
		}
		for (int Q = 0; Q < 3; ++Q)
		{
			const int E = TE[Q][T];
			const int Other = ET0[E] == T ? ET1[E] : ET0[E];
			if (Other < 0 || !TAlive[Other]) Ed[E].A = -1;
			else
			{
				const double Asum = TArea0[Other];
				const double L = ERest0[E];
				Ed[E].Alpha = float(1.0 / (M.E * M.T * Asum / std::max(1e-12, L * L)));
				Ed[E].Fy0 = float(2.0 / 3.0 * M.SigY * M.T * Asum / std::max(1e-9, L));
			}
			if (EHinge[E] >= 0) Hh[EHinge[E]].I[0] = -1;
		}
		bHingeSDirty = true;
	}

	void FSolver::RefreshHingeS()
	{
		if (!bHingeSDirty) return;
		bHingeSDirty = false;
		for (FHingeHot& A : Hh)
		{
			if (A.I[0] < 0) continue;
			A.S = 0;
			for (int Q = 0; Q < 4; ++Q) A.S += InvM[A.I[Q]] * A.K[Q] * A.K[Q];
		}
	}

	void FSolver::KillFloppy()
	{
		// triangles left with no live neighbour across any edge are floppy flaps (DMM suppresses them too)
		for (int Pass = 0; Pass < 2; ++Pass)
		{
			for (int T = 0; T < int(TA.size()); ++T)
			{
				if (!TAlive[T]) continue;
				int Live = 0;
				for (int Q = 0; Q < 3; ++Q)
				{
					const int E = TE[Q][T];
					const int O = ET0[E] == T ? ET1[E] : ET0[E];
					if (O >= 0 && TAlive[O]) ++Live;
				}
				if (Live == 0) KillTri(T);
			}
		}
	}

	void FSolver::MarkHole(const FV3& Pos, double R)
	{
		if (!(R > 0)) return;
		Holes.push_back({ Pos, float(R) });
		for (int T = 0; T < int(TA.size()); ++T)
		{
			if (!TAlive[T]) continue;
			const FV3 Ct = (X[TA[T]] + X[TB[T]] + X[TC[T]]) * (1.0f / 3.0f);
			if ((Ct - Pos).Len2() < R * R) KillTri(T);
		}
		KillFloppy();
		RefreshHingeS();
	}

	void FSolver::ErodeEdge(int E)
	{
		const int Ts[2] = { ET0[E], ET1[E] };
		for (int T : Ts)
		{
			if (T < 0 || !TAlive[T]) continue;
			KillTri(T);
			PendingEroded.push_back(T);
			++Eroded;
		}
		Ed[E].A = -1;
	}

	void FSolver::RemoveRigidMotion()
	{
		double Mt = 0;
		double Cx = 0, Cy = 0, Cz = 0, Px = 0, Py = 0, Pz = 0;
		for (size_t I = 0; I < X.size(); ++I)
		{
			if (InvM[I] <= 0) continue;
			const double Mi = Mass[I];
			Mt += Mi;
			Cx += Mi * X[I].X; Cy += Mi * X[I].Y; Cz += Mi * X[I].Z;
			Px += Mi * V[I].X; Py += Mi * V[I].Y; Pz += Mi * V[I].Z;
		}
		if (Mt <= 0) return;
		Cx /= Mt; Cy /= Mt; Cz /= Mt;
		const FV3 Vc(float(Px / Mt), float(Py / Mt), float(Pz / Mt));
		double L[3] = { 0, 0, 0 };
		double In[3][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };
		for (size_t I = 0; I < X.size(); ++I)
		{
			if (InvM[I] <= 0) continue;
			const double Mi = Mass[I];
			const double R[3] = { X[I].X - Cx, X[I].Y - Cy, X[I].Z - Cz };
			const double Vv[3] = { V[I].X - Vc.X, V[I].Y - Vc.Y, V[I].Z - Vc.Z };
			L[0] += Mi * (R[1] * Vv[2] - R[2] * Vv[1]);
			L[1] += Mi * (R[2] * Vv[0] - R[0] * Vv[2]);
			L[2] += Mi * (R[0] * Vv[1] - R[1] * Vv[0]);
			const double R2 = R[0] * R[0] + R[1] * R[1] + R[2] * R[2];
			for (int A = 0; A < 3; ++A) for (int B = 0; B < 3; ++B) In[A][B] += Mi * ((A == B ? R2 : 0.0) - R[A] * R[B]);
		}
		const double Det = In[0][0] * (In[1][1] * In[2][2] - In[1][2] * In[2][1]) - In[0][1] * (In[1][0] * In[2][2] - In[1][2] * In[2][0]) + In[0][2] * (In[1][0] * In[2][1] - In[1][1] * In[2][0]);
		double W[3] = { 0, 0, 0 };
		if (std::fabs(Det) > 1e-30)
		{
			double Inv[3][3];
			Inv[0][0] = (In[1][1] * In[2][2] - In[1][2] * In[2][1]) / Det;
			Inv[0][1] = (In[0][2] * In[2][1] - In[0][1] * In[2][2]) / Det;
			Inv[0][2] = (In[0][1] * In[1][2] - In[0][2] * In[1][1]) / Det;
			Inv[1][0] = (In[1][2] * In[2][0] - In[1][0] * In[2][2]) / Det;
			Inv[1][1] = (In[0][0] * In[2][2] - In[0][2] * In[2][0]) / Det;
			Inv[1][2] = (In[0][2] * In[1][0] - In[0][0] * In[1][2]) / Det;
			Inv[2][0] = (In[1][0] * In[2][1] - In[1][1] * In[2][0]) / Det;
			Inv[2][1] = (In[0][1] * In[2][0] - In[0][0] * In[2][1]) / Det;
			Inv[2][2] = (In[0][0] * In[1][1] - In[0][1] * In[1][0]) / Det;
			for (int A = 0; A < 3; ++A) W[A] = Inv[A][0] * L[0] + Inv[A][1] * L[1] + Inv[A][2] * L[2];
		}
		const float Dtf = float(Dt);
		for (size_t I = 0; I < X.size(); ++I)
		{
			if (InvM[I] <= 0) continue;
			const double R[3] = { X[I].X - Cx, X[I].Y - Cy, X[I].Z - Cz };
			const FV3 Vr = Vc + FV3(float(W[1] * R[2] - W[2] * R[1]), float(W[2] * R[0] - W[0] * R[2]), float(W[0] * R[1] - W[1] * R[0]));
			V[I] -= Vr;
			X[I] -= Vr * Dtf;
		}
	}

	// ───────────────────────────── time stepping ─────────────────────────────

	void FSolver::Relax(int Iters, double Beta, double DtScale)
	{
		const FConfig Saved = C;
		C.RelaxSubsteps = Iters; C.RelaxBeta = Beta; C.RelaxDtScale = DtScale;
		Phase = 2; RelaxLeft = Iters;
		while (Phase == 2) Substep();
		C = Saved;
	}

	void FSolver::UpdateDt()
	{
		double D = Phase == 2 ? DtBase * C.RelaxDtScale : DtBase;
		for (const FIndenter& B : Ind) if (B.bActive && B.U > 1.0) D = std::min(D, C.IndenterCfl * H / B.U);
		if (Phase == 1 && QuietSince >= 0) D *= C.SettleDtScale;   // the damped settle needs convergence, not accuracy
		if (Phase == 1 && VMaxPrev > 1e-3) D = std::min(D, (bSafeMode ? 0.25 : 1.0) * C.NodeCfl * H / VMaxPrev);
		Dt = std::min(std::max(D, C.MinDt), Phase == 2 ? C.MaxDt * C.RelaxDtScale : C.MaxDt);
	}

	void FSolver::EdgePass(bool bFwd, bool bPlastic, float InvDt2, float HardK, float RateDt2)
	{
		const int NE = C.bDebugNoEdge ? 0 : int(Ed.size());
		FEdge* const Eb = Ed.data();
		FV3* const Xp = X.data();
		const float* const Wp = InvM.data();
		const float Knock = float(std::min(1.0, std::max(0.05, M.CompressionKnockdown)));
		for (int Q = 0; Q < NE; ++Q)
		{
			const int E = bFwd ? Q : NE - 1 - Q;
			FEdge& G = Eb[E];
			if (G.A < 0) continue;
			const float Wa = Wp[G.A], Wb = Wp[G.B];
			const float Ws = Wa + Wb;
			if (Ws <= 0) continue;
			FV3& Pa = Xp[G.A];
			FV3& Pb = Xp[G.B];
			const float Dx = Pa.X - Pb.X, Dy = Pa.Y - Pb.Y, Dz = Pa.Z - Pb.Z;
			const float L2 = Dx * Dx + Dy * Dy + Dz * Dz;
			if (L2 < 1e-18f) continue;
			const float InvL = 1.0f / std::sqrt(L2);
			const float Cc = L2 * InvL - G.Rest;
			const float At = G.Alpha * InvDt2;
			const float Denom = Ws + At;
			const float Lam = G.Lam;
			float Dl = -(Cc + At * Lam) / Denom;
			if (bPlastic)
			{
				const float Lim = G.Fy0 * (1.0f + HardK * (G.Eps + G.Carry)) * RateDt2;
				const float LimC = Lim * Knock;   // lambda > 0 = compression
				const float Tot = Lam + Dl;
				if (Tot > LimC || Tot < -Lim)
				{
					const float Dlc = (Tot > 0 ? LimC : -Lim) - Lam;
					const float DRest = Cc + At * Lam + Denom * Dlc;
					G.Rest += DRest;
					const float Ad = std::fabs(DRest);
					G.Eps += Ad / ERest0[E];
					PlasticWork += double(Lim) * InvDt2 * Ad;
					Dl = Dlc;
					Yielded.push_back(E);
				}
			}
			G.Lam = Lam + Dl;
			const float Sa = Wa * Dl * InvL, Sb = Wb * Dl * InvL;
			Pa.X += Dx * Sa; Pa.Y += Dy * Sa; Pa.Z += Dz * Sa;
			Pb.X -= Dx * Sb; Pb.Y -= Dy * Sb; Pb.Z -= Dz * Sb;
		}
	}

	void FSolver::HingePass(bool bFwd, bool bPlastic, float InvDt2, float HardK, float RateDt2)
	{
		const int NH = C.bDebugNoHinge ? 0 : int(Hh.size());
		FHingeHot* const Hb = Hh.data();
		FV3* const Xp = X.data();
		const float* const Wp = InvM.data();
		const float Tm = float(M.T);
		for (int Q = 0; Q < NH; ++Q)
		{
			const int K = bFwd ? Q : NH - 1 - Q;
			FHingeHot& A = Hb[K];
			if (A.I[0] < 0 || A.S <= 0) continue;
			FV3& P0 = Xp[A.I[0]];
			FV3& P1 = Xp[A.I[1]];
			FV3& P2 = Xp[A.I[2]];
			FV3& P3 = Xp[A.I[3]];
			const float Cx = P0.X * A.K[0] + P1.X * A.K[1] + P2.X * A.K[2] + P3.X * A.K[3] - A.BW[0];
			const float Cy = P0.Y * A.K[0] + P1.Y * A.K[1] + P2.Y * A.K[2] + P3.Y * A.K[3] - A.BW[1];
			const float Cz = P0.Z * A.K[0] + P1.Z * A.K[1] + P2.Z * A.K[2] + P3.Z * A.K[3] - A.BW[2];
			const float At = A.Alpha * InvDt2;
			const float Denom = A.S + At;
			const float Inv = -1.0f / Denom;
			float Dx = (Cx + A.Lam[0] * At) * Inv, Dy = (Cy + A.Lam[1] * At) * Inv, Dz = (Cz + A.Lam[2] * At) * Inv;
			if (bPlastic)
			{
				const float Lim = A.My0 * (1.0f + HardK * (A.Eps + A.Carry)) * RateDt2;
				const float Tx = A.Lam[0] + Dx, Ty = A.Lam[1] + Dy, Tz = A.Lam[2] + Dz;
				const float Tn2 = Tx * Tx + Ty * Ty + Tz * Tz;
				if (Tn2 > Lim * Lim)
				{
					const float Sc = Lim / std::sqrt(Tn2);
					const float Cx2 = Tx * Sc - A.Lam[0], Cy2 = Ty * Sc - A.Lam[1], Cz2 = Tz * Sc - A.Lam[2];
					const float Bx = Cx + A.Lam[0] * At + Cx2 * Denom, By = Cy + A.Lam[1] * At + Cy2 * Denom, Bz = Cz + A.Lam[2] * At + Cz2 * Denom;
					A.BW[0] += Bx; A.BW[1] += By; A.BW[2] += Bz;
					const float Bl = std::sqrt(Bx * Bx + By * By + Bz * Bz);
					const FHingeCold& Hcc = Hc[K];
					A.Eps += Bl / std::max(1e-9f, Hcc.Len) * Tm / (2.0f * std::max(1e-9f, Hcc.Wh));
					PlasticWork += double(Lim) * InvDt2 * Bl;
					Dx = Cx2; Dy = Cy2; Dz = Cz2;
				}
			}
			A.Lam[0] += Dx; A.Lam[1] += Dy; A.Lam[2] += Dz;
			const float S0 = Wp[A.I[0]] * A.K[0], S1 = Wp[A.I[1]] * A.K[1], S2 = Wp[A.I[2]] * A.K[2], S3 = Wp[A.I[3]] * A.K[3];
			P0.X += Dx * S0; P0.Y += Dy * S0; P0.Z += Dz * S0;
			P1.X += Dx * S1; P1.Y += Dy * S1; P1.Z += Dz * S1;
			P2.X += Dx * S2; P2.Y += Dy * S2; P2.Z += Dz * S2;
			P3.X += Dx * S3; P3.Y += Dy * S3; P3.Z += Dz * S3;
		}
	}

	void FSolver::Substep()
	{
		if (Phase == 1 && SimTime == LoadTime && !bSafeMode) VLoad = V;   // load velocities (safe-mode retry)
		UpdateDt();
		const float Dtf = float(Dt);
		const float InvDt2 = float(1.0 / (Dt * Dt));
		const bool bRelax = Phase == 2;
		const bool bPlastic = !bRelax && !C.bDebugNoPlastic;
		const int N = int(X.size());
		// predict
		// plastic phase over: it yielded since the load and has been quiet for PlasticQuietS, or it never yielded for
		// ElasticQuietS (a blast needs travel before the rim yields; an elastic ring-out is not worth simulating)
		const bool bYieldedSinceLoad = LastYieldTime > LoadTime;
		// ... and only once most of the input is no longer motion (a blast-loaded wall still travelling is not done)
		const bool bQuiet = Phase == 1 && LastKe < C.QuietKeFrac * EnergyIn &&
		                    (bYieldedSinceLoad ? SimTime - LastYieldTime > C.PlasticQuietS : SimTime - LoadTime > C.ElasticQuietS);
		if (!bQuiet) QuietSince = -1.0; else if (QuietSince < 0) QuietSince = SimTime;
		const float Damp = bRelax ? float(C.RelaxBeta) : float(std::exp(-(bQuiet ? C.SettleDampingPerS : (bSafeMode ? 1000.0 : C.DampingPerS)) * Dt));
		float VMax2 = 0;
		for (int I = 0; I < N; ++I)
		{
			Prev[I] = X[I];
			if (InvM[I] <= 0) continue;
			V[I] *= Damp;
			VMax2 = std::max(VMax2, V[I].Len2());
			X[I] += V[I] * Dtf;
		}
		VMaxPrev = std::sqrt(double(VMax2));
		// Cowper-Symonds dynamic yield factor from the current strain rate
		double Rate = 1.0;
		if (bPlastic)
		{
			const double EpsDot = VMaxPrev / (C.RateLengthH * H);
			if (EpsDot > 1e-6 && M.CsD > 0 && M.CsQ > 0) Rate = std::min(M.RateMax, 1.0 + std::pow(EpsDot / M.CsD, 1.0 / M.CsQ));
		}
		CurRate = Rate;
		const float HardK = float(M.H / std::max(1.0, M.SigY));
		const float RateDt2 = float(Rate * Dt * Dt);
		// indenters: predict
		SPrev.resize(Ind.size());
		for (size_t K = 0; K < Ind.size(); ++K)
		{
			SPrev[K] = Ind[K].S;
			if (Ind[K].bActive) Ind[K].S += Ind[K].U * Dt;
		}
		auto ContactPass = [&]()
		{
			for (FIndenter& B : Ind)
			{
				if (!B.bActive) continue;
				const double Wb = 1.0 / B.Mass;
				for (int I : B.Cand)
				{
					if (NodeDead[I]) continue;
					const FV3 Rr = X[I] - B.O;
					const float Z = Rr.Dot(B.D);
					const float Lat2 = std::max(0.0f, Rr.Len2() - Z * Z);
					if (Lat2 >= B.R * B.R) continue;
					const double Zn = B.S - B.Round * (B.R - std::sqrt(B.R * B.R - Lat2));
					const double Cc = Z - Zn;
					if (Cc >= 0) continue;
					const double Dl = -Cc / (InvM[I] + Wb);
					X[I] += B.D * float(InvM[I] * Dl);
					B.S -= Wb * Dl;
				}
			}
		};
		// XPBD multipliers accumulate over the sweeps of this substep (the force limits apply to the total)
		Yielded.clear();
		for (FEdge& G : Ed) G.Lam = 0.0f;
		for (FHingeHot& A : Hh) { A.Lam[0] = A.Lam[1] = A.Lam[2] = 0.0f; }
		// symmetric (palindromic) Gauss-Seidel: a one-directional sweep has a non-symmetric iteration matrix whose complex
		// eigenvalues near 1 pump energy through the position-based velocity update on large stiff lattices
		ContactPass();
		EdgePass(true, bPlastic, InvDt2, HardK, RateDt2);
		HingePass(true, bPlastic, InvDt2, HardK, RateDt2);
		HingePass(false, bPlastic, InvDt2, HardK, RateDt2);
		EdgePass(false, bPlastic, InvDt2, HardK, RateDt2);
		ContactPass();
		// velocities, indenter speeds / work / release
		double Ke = 0;
		const float InvDt = float(1.0 / Dt);
		for (int I = 0; I < N; ++I)
		{
			if (InvM[I] <= 0) { V[I] = FV3(); continue; }
			V[I] = (X[I] - Prev[I]) * InvDt;
			Ke += 0.5 * Mass[I] * V[I].Len2();
		}
		LastKe = Ke;
		if (bFree && !bRelax) RemoveRigidMotion();
		for (size_t K = 0; K < Ind.size(); ++K)
		{
			FIndenter& B = Ind[K];
			if (!B.bActive) continue;
			const double Un = (B.S - SPrev[K]) / Dt;
			B.Work += 0.5 * B.Mass * (B.U * B.U - Un * Un);
			B.U = Un;
			IndWork = std::max(IndWork, B.Work);
			if (B.Work >= B.WorkCap || B.U < 1.0 || SimTime - LoadTime > C.MaxSimS)
			{
				B.bActive = false;
				if (B.bPerforate && B.HoleR > 0)
				{
					const FV3 Tip = B.O + B.D * float(B.S);
					Holes.push_back({ Tip, float(B.HoleR) });
					for (int T = 0; T < int(TA.size()); ++T)
					{
						if (!TAlive[T]) continue;
						const FV3 Ct = (X[TA[T]] + X[TB[T]] + X[TC[T]]) * (1.0f / 3.0f);
						const FV3 Rr = Ct - B.O;
						const float Z = Rr.Dot(B.D);
						const float Lat2 = Rr.Len2() - Z * Z;
						if (Lat2 < B.HoleR * B.HoleR && Z > B.S - 4.0 * H - B.R) KillTri(T);
					}
					KillFloppy();
				}
			}
		}
		// significant plastic flow (not single-edge flicker) keeps the plastic phase alive
		if (!Yielded.empty() && PlasticWork - WorkMark > C.QuietWorkFrac * std::max(EnergyIn, 1e-3)) { LastYieldTime = SimTime + Dt; WorkMark = PlasticWork; }
		// erosion (tearing)
		for (int E : Yielded)
		{
			if (Ed[E].A < 0) continue;
			float Dm = Ed[E].Eps + Ed[E].Carry;
			if (EHinge[E] >= 0) Dm += float(M.BendDamageWeight) * Hh[EHinge[E]].Eps;
			if (Dm > M.EpsFail) ErodeEdge(E);
		}
		if (Eroded != LastErodedCheck) { KillFloppy(); LastErodedCheck = Eroded; }
		RefreshHingeS();
		SimTime += Dt;
		++NSub;
		if (!C.bDebugNoCorot && (NSub % std::max(1, C.FrameEvery)) == 0) RefreshFrames();
		// phases
		if (Phase == 1 && (!(Ke == Ke) || Ke > 2.0 * EnergyIn + 0.05))
		{
			// numerical blow-up (more kinetic energy than the loads put in) or NaN: back to the pre-load state; retry the
			// load once in a safe mode (finer steps, more damping), else settle without it
			++BlowUps;
			if (Snap.size() == X.size()) X = Snap;
			Prev = X;
			Ind.clear();
			if (!bSafeMode && VLoad.size() == V.size())
			{
				bSafeMode = true;
				V = VLoad;
				for (FV3& Vv : V) Vv *= 0.8f;
				LoadTime = SimTime;
				PeakKE = 0;
				QuietSince = -1.0;
			}
			else
			{
				for (FV3& Vv : V) Vv = FV3();
				Phase = 2;
				RelaxLeft = 1;
			}
		}
		if (Phase == 1)
		{
			PeakKE = std::max(PeakKE, Ke);
			bool bInd = false;
			for (const FIndenter& B : Ind) bInd |= B.bActive;
			const double Since = SimTime - LoadTime;
			// at rest = the damped settle has run long enough to remove the elastic rebound, and the sheet is slow
			const bool bSettled = QuietSince >= 0 && SimTime - QuietSince > C.SettleHoldS && (Ke < C.SettleKeFrac * PeakKE || Ke < C.SettleKeAbsJ);
			if (!bInd && Since > C.SettleMinS && (bSettled || Since > C.MaxSimS))
			{
				Phase = 2;
				RelaxLeft = C.RelaxSubsteps;
			}
		}
		else if (Phase == 2)
		{
			if (--RelaxLeft <= 0)
			{
				Phase = 0;
				for (FV3& Vv : V) Vv = FV3();
				Ind.clear();
			}
		}
	}

	bool FSolver::Step(double BudgetMs, int MaxSubsteps)
	{
		if (Phase == 0) return false;
		const double T0 = NowMs();
		int K = 0;
		while (Phase != 0 && K < MaxSubsteps)
		{
			Substep();
			++K;
			if ((K & 7) == 0 && NowMs() - T0 > BudgetMs) break;
		}
		CpuMs += NowMs() - T0;
		MaxDispCache = 0;
		for (size_t I = 0; I < X.size(); ++I) MaxDispCache = std::max(MaxDispCache, double((X[I] - X0[I]).Len()));
		return Phase != 0;
	}

	void FSolver::Finish(double BudgetMs)
	{
		const double T0 = NowMs();
		while (Phase != 0)
		{
			Step(BudgetMs, 1 << 20);
			if (NowMs() - T0 > BudgetMs) { Phase = 0; for (FV3& Vv : V) Vv = FV3(); Ind.clear(); break; }
		}
	}

	// ───────────────────────────── queries ─────────────────────────────

	void FSolver::ComputeNormals(const std::vector<FV3>& P, std::vector<FV3>& Out) const
	{
		const size_t N = P.size();
		Out.assign(N, FV3());
		for (size_t T = 0; T < TA.size(); ++T)
		{
			const FV3 Nn = TriN(P[TA[T]], P[TB[T]], P[TC[T]]);
			const float Wt = TAlive[T] ? 1.0f : 0.05f;   // eroded triangles still orient their (frozen) nodes
			Out[TA[T]] += Nn * Wt; Out[TB[T]] += Nn * Wt; Out[TC[T]] += Nn * Wt;
		}
		for (size_t I = 0; I < N; ++I) Out[I] = Out[I].Norm();
	}

	void FSolver::NodeStrain(std::vector<float>& Out) const
	{
		Out.assign(X.size(), 0.0f);
		for (size_t E = 0; E < Ed.size(); ++E)
		{
			float Dm = Ed[E].Eps;
			if (EHinge[E] >= 0) Dm += float(M.BendDamageWeight) * Hh[EHinge[E]].Eps;
			const int A = ETopoA[E], B = ETopoB[E];
			Out[A] = std::max(Out[A], Dm);
			Out[B] = std::max(Out[B], Dm);
		}
		for (size_t I = 0; I < X.size(); ++I) Out[I] += Carry[I];
	}

	void FSolver::TakeTears(std::vector<FTearOut>& Out)
	{
		if (PendingEroded.empty()) return;
		const int NP = int(PendingEroded.size());
		std::vector<int> Par(NP);
		for (int I = 0; I < NP; ++I) Par[I] = I;
		auto Find = [&](int I) { while (Par[I] != I) { Par[I] = Par[Par[I]]; I = Par[I]; } return I; };
		std::unordered_map<int, int> NodeOwner;
		for (int I = 0; I < NP; ++I)
		{
			const int T = PendingEroded[I];
			const int Vv[3] = { TA[T], TB[T], TC[T] };
			for (int Q = 0; Q < 3; ++Q)
			{
				auto It = NodeOwner.find(Vv[Q]);
				if (It == NodeOwner.end()) NodeOwner.emplace(Vv[Q], I);
				else { const int A = Find(I), B = Find(It->second); if (A != B) Par[A] = B; }
			}
		}
		std::unordered_map<int, std::vector<int>> Groups;
		for (int I = 0; I < NP; ++I) Groups[Find(I)].push_back(PendingEroded[I]);
		for (auto& G : Groups)
		{
			const std::vector<int>& Ts = G.second;
			FV3 Mean;
			std::vector<FV3> Ct;
			for (int T : Ts) { const FV3 P = (X[TA[T]] + X[TB[T]] + X[TC[T]]) * (1.0f / 3.0f); Ct.push_back(P); Mean += P; }
			Mean *= 1.0f / float(Ct.size());
			double Cv[3][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };
			for (const FV3& P : Ct)
			{
				const double R[3] = { P.X - Mean.X, P.Y - Mean.Y, P.Z - Mean.Z };
				for (int A = 0; A < 3; ++A) for (int B = 0; B < 3; ++B) Cv[A][B] += R[A] * R[B];
			}
			double Ax[3] = { 1, 0.3, 0.1 };
			for (int It = 0; It < 24; ++It)
			{
				double Nx[3];
				for (int A = 0; A < 3; ++A) Nx[A] = Cv[A][0] * Ax[0] + Cv[A][1] * Ax[1] + Cv[A][2] * Ax[2];
				const double L = std::sqrt(Nx[0] * Nx[0] + Nx[1] * Nx[1] + Nx[2] * Nx[2]);
				if (L < 1e-20) break;
				for (int A = 0; A < 3; ++A) Ax[A] = Nx[A] / L;
			}
			FV3 Dir = FV3(static_cast<float>(Ax[0]), static_cast<float>(Ax[1]), static_cast<float>(Ax[2]));
			if (Ct.size() == 1)
			{
				// single element: the crack runs across its most strained edge
				const int T = Ts[0];
				int Best = TE[0][T]; float Bs = -1;
				for (int Q = 0; Q < 3; ++Q) { const int E = TE[Q][T]; if (Ed[E].Eps > Bs) { Bs = Ed[E].Eps; Best = E; } }
				const FV3 Edir = (X[ETopoB[Best]] - X[ETopoA[Best]]).Norm();
				const FV3 Nn = TriN(X[TA[T]], X[TB[T]], X[TC[T]]).Norm();
				Dir = Nn.Cross(Edir).Norm();
			}
			float Lo = 1e30f, Hi = -1e30f;
			for (const FV3& P : Ct) { const float S = (P - Mean).Dot(Dir); Lo = std::min(Lo, S); Hi = std::max(Hi, S); }
			FV3 A = Mean + Dir * Lo, B = Mean + Dir * Hi;
			const float Len = (Hi - Lo) + float(H);
			// relation to marked holes: start at the end nearer a hole; drop short tears that are only the hole rim
			float BestD = 1e30f; int BestH = -1;
			for (int Hk = 0; Hk < int(Holes.size()); ++Hk)
			{
				const float Da = (A - Holes[Hk].P).Len() - Holes[Hk].R, Dbb = (B - Holes[Hk].P).Len() - Holes[Hk].R;
				const float Dd = std::min(Da, Dbb);
				if (Dd < BestD) { BestD = Dd; BestH = Hk; }
			}
			if (BestH >= 0 && BestD < float(C.HoleTearMarginH * H))
			{
				const FV3 Hcn = Holes[BestH].P;
				if ((B - Hcn).Len2() < (A - Hcn).Len2()) { std::swap(A, B); Dir = -Dir; }
				const float Beyond = (B - Hcn).Len() - Holes[BestH].R - float(C.HoleTearMarginH * H);
				if (Beyond < float(0.5 * H)) continue;   // only the rim of the hole tore: that is the hole itself
			}
			else if (Len < float(C.TearMinLenH * H) && Ts.size() < 2) continue;
			float Smax = 0;
			for (int T : Ts) for (int Q = 0; Q < 3; ++Q) Smax = std::max(Smax, Ed[TE[Q][T]].Eps);
			FTearOut Tr;
			Tr.Pos = A - Dir * float(0.5 * H);
			Tr.Dir = Dir;
			Tr.Len = Len;
			Tr.Strain = Smax;
			Out.push_back(Tr);
		}
		PendingEroded.clear();
	}

	FStats FSolver::Stats() const
	{
		FStats S;
		S.Nodes = int(X.size());
		for (size_t I = 0; I < X.size(); ++I) S.Pinned += Pinned[I] ? 1 : 0;
		for (const FEdge& G : Ed) S.Edges += G.A >= 0 ? 1 : 0;
		for (const FHingeHot& A : Hh) S.Hinges += A.I[0] >= 0 ? 1 : 0;
		for (size_t T = 0; T < TA.size(); ++T) S.Tris += TAlive[T] ? 1 : 0;
		S.Substeps = NSub;
		S.SimTimeS = SimTime;
		S.CpuMs = CpuMs;
		S.Dt = DtBase;
		S.H = H;
		S.MaxDisp = MaxDispCache;
		double Mp = 0;
		for (const FEdge& G : Ed) Mp = std::max(Mp, double(G.Eps));
		for (const FHingeHot& A : Hh) Mp = std::max(Mp, double(A.Eps));
		S.MaxPlastic = Mp;
		S.PeakKE = PeakKE;
		S.PlasticWorkJ = PlasticWork;
		S.ErodedTris = Eroded;
		S.BlowUps = BlowUps;
		S.IndenterWorkJ = IndWork;
		return S;
	}
}
