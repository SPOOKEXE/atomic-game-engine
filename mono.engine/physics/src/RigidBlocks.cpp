#include "RigidBlocks.hpp"

#include "ClusterFactor.hpp"
#include "JointClusters.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/core/math/Four.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Solver.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <span>
#include <thread>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace engine::physics {

	namespace blocks {
		using core::Four;
		using core::Vector3;

		constexpr size_t LANES = ContactBlock::LANES;
		static_assert(JointBlock::LANES == LANES);

		// Keeps a square root away from zero without moving a real length.
		constexpr float TINY_SQUARED = 1e-20f;

		// A slide at least this fast when the step began is one friction may not
		// hold, metres per second. Slower ones, a pile settling, are held as
		// firmly as they press.
		constexpr float FAST_SLIDE = 1.0f;

		// Below this sine two directions are one line.
		constexpr float PARALLEL = 1e-3f;

		// Below this sine a lever lies along its touch's normal.
		constexpr float ROUND = 0.1f;

		// The normal equations of one body.
		struct System {
			// Linear block: xx, yy, zz, xy, xz, yz.
			float Ll[6];
			// Angular rows by linear columns, row major.
			float Al[9];
			// Angular block, in the linear block's order.
			float Aa[6];
			float Linear[3];
			float Angular[3];
		};

		// The small functions of the sweeps are `static`: code for a shared library
		// is not worked into its callers otherwise.
		static float Sum(const float (&v)[LANES]) {
			return (v[0] + v[1]) + (v[2] + v[3]);
		}

		static float Sum4(Four v) {
			float lanes[LANES];
			v.Store(lanes);
			return Sum(lanes);
		}

		// Each lane's impulse at the present velocities, and how stiff it is
		// across the surface.
		struct Response {
			Four Normal;
			Four First;
			Four Second;
			Four Across;
		};

		static Response Respond(const ContactBlock &c, const BlockVelocity &a, const BlockVelocity &b) {
			const auto all = [](float v) { return Four::Of(v); };
			const auto row = [](const float (&v)[LANES]) { return Four::Load(v); };
			const Vector3 apart = b.Linear - a.Linear;
			const Four ax = all(a.Angular.X), ay = all(a.Angular.Y), az = all(a.Angular.Z);
			const Four bx = all(b.Angular.X), by = all(b.Angular.Y), bz = all(b.Angular.Z);
			const Four lx = row(c.LeverA[0]), ly = row(c.LeverA[1]), lz = row(c.LeverA[2]);
			const Four mx = row(c.LeverB[0]), my = row(c.LeverB[1]), mz = row(c.LeverB[2]);
			const Four vx = all(apart.X) + (by * mz - bz * my) - (ay * lz - az * ly);
			const Four vy = all(apart.Y) + (bz * mx - bx * mz) - (az * lx - ax * lz);
			const Four vz = all(apart.Z) + (bx * my - by * mx) - (ax * ly - ay * lx);
			const auto along = [&](const Vector3 &to) {
				return all(to.X) * vx + all(to.Y) * vy + all(to.Z) * vz;
			};
			const Four zero = all(0.0f), k = row(c.Penalty);
			const Four wanted = row(c.NormalImpulse) - k * (along(c.Normal) + row(c.NormalBias));
			const Four normal = Four::WhereOver(wanted, zero, wanted, zero);
			const Four slipS = along(c.Tangent[0]) + all(c.TangentBias[0]);
			const Four slipT = along(c.Tangent[1]) + all(c.TangentBias[1]);
			const Four heldS = row(c.TangentImpulse[0]), heldT = row(c.TangentImpulse[1]);
			// Whether static friction could stop the slide is asked of the mass
			// here. Asked of the penalty, which is stiffer, a pair that began to
			// slip would never be held again.
			const Four share = all(c.Mass / static_cast<float>(std::max(c.Points, 1u)));
			const Four stopS = heldS - share * slipS, stopT = heldT - share * slipT;
			const Four hold = all(c.StaticFriction) * normal;
			const Four most = Four::WhereOver(
				stopS * stopS + stopT * stopT, hold * hold, all(c.DynamicFriction) * normal, hold
			);
			const Four first = heldS - k * slipS, second = heldT - k * slipT;
			const Four squared = first * first + second * second;
			const Four length = Four::Sqrt(squared + all(TINY_SQUARED));
			const Four scale = Four::WhereOver(squared, most * most, most / length, all(1.0f));
			// How stiff a lane is across. One that presses holds nothing across
			// when it has no friction. One whose friction could not stop the
			// fast slide it began the step with is as stiff as stops that slide
			// with what friction has: asked of the slide the sweeps pass through,
			// a ball a wall turns back would look held at the turn, and grip the
			// floor under it. An open lane stays as stiff as along the normal: it
			// may close within the sweep, and a body let move freely across then
			// would already be sliding when it did.
			const Four slid = row(c.Slid);
			const Four slips =
				Four::WhereOver(share * slid, most, most / Four::Max(slid, all(TINY_SQUARED)), k);
			const bool slick = c.StaticFriction == 0.0f && c.DynamicFriction == 0.0f;
			const Four held = slick ? zero : Four::WhereOver(slid, all(FAST_SLIDE), slips, k);
			const Four across = Four::WhereOver(normal, zero, held, k);
			return {normal, first * scale, second * scale, across};
		}

		// The angular impulse on B that resists the pair rolling or spinning,
		// given the total normal impulse.
		static Vector3
		Roll(const ContactBlock &c, const BlockVelocity &a, const BlockVelocity &b, float pressed) {
			const Vector3 wanted = c.RollingImpulse - (b.Angular - a.Angular) * c.RollingPenalty;
			const float most = c.Rolling * pressed;
			const float length = std::sqrt(wanted.MagnitudeSquared() + TINY_SQUARED);
			return length > most ? wanted * (most / length) : wanted;
		}

		// Adds a stiffness `weight` along `n` on each lane, to the body's motion,
		// and through each lever cross n, `cx` `cy` `cz`, to its turning.
		static void AddAlong(Four weight, const Vector3 &n, Four cx, Four cy, Four cz, System &s) {
			const Four vx = weight * cx, vy = weight * cy, vz = weight * cz;
			float arm[LANES], turn[LANES], rest[LANES];
			Four::Sums(vx, vy, vz, vx * cx).Store(arm);
			Four::Sums(vy * cy, vz * cz, vx * cy, vx * cz).Store(turn);
			Four::Sums(vy * cz, Four::Of(0.0f), Four::Of(0.0f), Four::Of(0.0f)).Store(rest);
			const float way[3] = {n.X, n.Y, n.Z};
			const float along = Sum4(weight);
			s.Ll[0] += along * n.X * n.X;
			s.Ll[1] += along * n.Y * n.Y;
			s.Ll[2] += along * n.Z * n.Z;
			s.Ll[3] += along * n.X * n.Y;
			s.Ll[4] += along * n.X * n.Z;
			s.Ll[5] += along * n.Y * n.Z;
			// Angular rows by linear columns: lever cross n, times n.
			for (size_t row = 0; row < 3; row++)
				for (size_t column = 0; column < 3; column++)
					s.Al[row * 3 + column] += arm[row] * way[column];
			s.Aa[0] += arm[3];
			s.Aa[1] += turn[0];
			s.Aa[2] += turn[1];
			s.Aa[3] += turn[2];
			s.Aa[4] += turn[3];
			s.Aa[5] += rest[0];
		}

		// Adds one contact's pull on a body, and its stiffness. The stiffness is
		// the same in all three directions and stays when a point is open or
		// sliding: leaving it out lets a light body dive through a point that
		// closes again within the same iteration. With `exact`, a made round
		// touch, one whose lever lies along its normal, is that stiff along the
		// normal and only `Response::Across` across it: at full stiffness, a
		// ball on a floor it slides over would turn a wall's push into spin,
		// the spin into a dive, and the floor's answer to the dive into
		// friction that grips. A flat touch's other points hold it from
		// tipping. Returns whether the stiffness stayed the same every way.
		static bool Accumulate(const ContactBlock &c, bool second, const Response &r, System &s, bool exact) {
			const float (&lever)[3][LANES] = second ? c.LeverB : c.LeverA;
			const Four rx = Four::Load(lever[0]), ry = Four::Load(lever[1]), rz = Four::Load(lever[2]);
			const auto push = [&](float normal, float first, float other) {
				return Four::Of(normal) * r.Normal + Four::Of(first) * r.First + Four::Of(other) * r.Second;
			};
			const Four fx = push(c.Normal.X, c.Tangent[0].X, c.Tangent[1].X);
			const Four fy = push(c.Normal.Y, c.Tangent[0].Y, c.Tangent[1].Y);
			const Four fz = push(c.Normal.Z, c.Tangent[0].Z, c.Tangent[1].Z);
			const bool follows = exact && !c.Predicted;
			const Four penalty = Four::Load(c.Penalty);
			const Four ux = Four::Of(c.Normal.X), uy = Four::Of(c.Normal.Y), uz = Four::Of(c.Normal.Z);
			const Four cx = ry * uz - rz * uy, cy = rz * ux - rx * uz, cz = rx * uy - ry * ux;
			const Four off = cx * cx + cy * cy + cz * cz;
			const Four reach = Four::Of(ROUND * ROUND) * (rx * rx + ry * ry + rz * rz);
			const Four k = follows ? Four::WhereOver(off, reach, penalty, r.Across) : penalty;
			const Four kx = k * rx, ky = k * ry, kz = k * rz;
			const Four xx = kx * rx, yy = ky * ry, zz = kz * rz;
			// Four sums at a time: the pushes, the stiffness with its arms, and the
			// angular block.
			float forces[LANES], arms[LANES], turns[LANES], rest[LANES];
			Four::Sums(fx, fy, fz, ry * fz - rz * fy).Store(forces);
			Four::Sums(k, kx, ky, kz).Store(arms);
			Four::Sums(yy + zz, xx + zz, xx + yy, kx * ry).Store(turns);
			Four::Sums(rz * fx - rx * fz, rx * fy - ry * fx, kx * rz, ky * rz).Store(rest);
			const float sign = second ? 1.0f : -1.0f;
			s.Linear[0] += sign * forces[0];
			s.Linear[1] += sign * forces[1];
			s.Linear[2] += sign * forces[2];
			s.Angular[0] += sign * forces[3];
			s.Angular[1] += sign * rest[0];
			s.Angular[2] += sign * rest[1];
			s.Ll[0] += arms[0];
			s.Ll[1] += arms[0];
			s.Ll[2] += arms[0];
			s.Al[1] -= arms[3];
			s.Al[2] += arms[2];
			s.Al[3] += arms[3];
			s.Al[5] -= arms[1];
			s.Al[6] -= arms[2];
			s.Al[7] += arms[1];
			s.Aa[0] += turns[0];
			s.Aa[1] += turns[1];
			s.Aa[2] += turns[2];
			s.Aa[3] -= turns[3];
			s.Aa[4] -= rest[2];
			s.Aa[5] -= rest[3];
			// Along the normal it is at full stiffness.
			if (!follows) return true;
			float more[LANES];
			(penalty - k).Store(more);
			// Every lane of a flat touch is at full stiffness already.
			if (more[0] == 0.0f && more[1] == 0.0f && more[2] == 0.0f && more[3] == 0.0f) return true;
			AddAlong(penalty - k, c.Normal, cx, cy, cz, s);
			return Sum(more) == 0.0f;
		}

		static void AccumulateRoll(
			const ContactBlock &c,
			bool second,
			const Response &r,
			const BlockVelocity &a,
			const BlockVelocity &b,
			System &s
		) {
			float normal[LANES];
			r.Normal.Store(normal);
			const Vector3 turn = Roll(c, a, b, Sum(normal)) * (second ? 1.0f : -1.0f);
			s.Angular[0] += turn.X;
			s.Angular[1] += turn.Y;
			s.Angular[2] += turn.Z;
			s.Aa[0] += c.RollingPenalty;
			s.Aa[1] += c.RollingPenalty;
			s.Aa[2] += c.RollingPenalty;
		}

		// How far each lane is from its target at the given velocities.
		static void
		Measure(const JointBlock &j, const BlockVelocity &a, const BlockVelocity &b, float (&out)[LANES]) {
			const float dx = b.Linear.X - a.Linear.X;
			const float dy = b.Linear.Y - a.Linear.Y;
			const float dz = b.Linear.Z - a.Linear.Z;
			for (size_t i = 0; i < LANES; i++)
				out[i] = j.Linear[0][i] * dx + j.Linear[1][i] * dy + j.Linear[2][i] * dz +
						 j.AngularB[0][i] * b.Angular.X + j.AngularB[1][i] * b.Angular.Y +
						 j.AngularB[2][i] * b.Angular.Z - j.AngularA[0][i] * a.Angular.X -
						 j.AngularA[1][i] * a.Angular.Y - j.AngularA[2][i] * a.Angular.Z + j.Bias[i];
		}

		// Each lane's impulse and how stiff it is at the present velocities. A
		// row held at a two sided cap gives the stiffness that would put it
		// there, so a motor at its limit does not hold its body still.
		static void Respond(
			const JointBlock &j,
			const BlockVelocity &a,
			const BlockVelocity &b,
			float (&impulse)[LANES],
			float (&stiffness)[LANES]
		) {
			float speed[LANES];
			Measure(j, a, b, speed);
			for (size_t i = 0; i < LANES; i++) {
				const float wanted = j.Impulse[i] - j.Penalty[i] * speed[i];
				const float low = j.Lower[i], high = j.Upper[i];
				const float held = wanted < low ? low : (wanted > high ? high : wanted);
				impulse[i] = held;
				const bool capped = low < 0.0f && high > 0.0f && held != wanted;
				stiffness[i] = capped ? j.Penalty[i] * (held / wanted) : j.Penalty[i];
			}
		}

		static void Accumulate(
			const JointBlock &j,
			bool second,
			const float (&impulse)[LANES],
			const float (&stiffness)[LANES],
			System &s
		) {
			const float (&w)[3][LANES] = second ? j.AngularB : j.AngularA;
			const float sign = second ? 1.0f : -1.0f;
			float push[6][LANES];
			float ll[6][LANES];
			float al[9][LANES];
			float aa[6][LANES];
			for (size_t i = 0; i < LANES; i++) {
				const float x = j.Linear[0][i], y = j.Linear[1][i], z = j.Linear[2][i];
				const float u = w[0][i], v = w[1][i], t = w[2][i];
				const float p = impulse[i], k = stiffness[i];
				push[0][i] = p * x;
				push[1][i] = p * y;
				push[2][i] = p * z;
				push[3][i] = p * u;
				push[4][i] = p * v;
				push[5][i] = p * t;
				const float kx = k * x, ky = k * y, kz = k * z;
				ll[0][i] = kx * x;
				ll[1][i] = ky * y;
				ll[2][i] = kz * z;
				ll[3][i] = kx * y;
				ll[4][i] = kx * z;
				ll[5][i] = ky * z;
				al[0][i] = u * kx;
				al[1][i] = u * ky;
				al[2][i] = u * kz;
				al[3][i] = v * kx;
				al[4][i] = v * ky;
				al[5][i] = v * kz;
				al[6][i] = t * kx;
				al[7][i] = t * ky;
				al[8][i] = t * kz;
				const float ku = k * u, kv = k * v, kt = k * t;
				aa[0][i] = ku * u;
				aa[1][i] = kv * v;
				aa[2][i] = kt * t;
				aa[3][i] = ku * v;
				aa[4][i] = ku * t;
				aa[5][i] = kv * t;
			}
			for (size_t axis = 0; axis < 3; axis++) {
				s.Linear[axis] += sign * Sum(push[axis]);
				s.Angular[axis] += sign * Sum(push[3 + axis]);
			}
			for (size_t at = 0; at < 6; at++) {
				s.Ll[at] += Sum(ll[at]);
				s.Aa[at] += Sum(aa[at]);
			}
			for (size_t at = 0; at < 6; at++)
				s.Aa[at] += j.Swing[second ? 1 : 0][at];
			for (size_t at = 0; at < 9; at++)
				s.Al[at] += Sum(al[at]);
		}

		// `InvertSymmetric` of a block as stiff every way, to the same bit. Contacts
		// make no other kind.
		static void InvertEven(float stiffness, float (&out)[6]) {
			const float scale = stiffness > 0.0f ? 1.0f / stiffness : 0.0f;
			const float one = stiffness * scale, squared = one * one;
			const float cubed = one * squared;
			out[0] = out[1] = out[2] = squared * (cubed > 0.0f ? scale / cubed : 0.0f);
			out[3] = out[4] = out[5] = 0.0f;
		}

		void SolveBody(RigidBlocks &p, uint32_t body) {
			if (p.Clustered[body].Cluster != 0) return;
			const BlockInertia &own = p.Inertias[body];
			BlockVelocity &v = p.Velocities[body];
			const Vector3 lag = own.TargetLinear - v.Linear;
			const Vector3 spin = own.TargetAngular - v.Angular;
			const float (&in)[6] = own.Inertia;
			System s{
				{own.Mass, own.Mass, own.Mass, 0.0f, 0.0f, 0.0f},
				{},
				{in[0], in[1], in[2], in[3], in[4], in[5]},
				{own.Mass * lag.X, own.Mass * lag.Y, own.Mass * lag.Z},
				{in[0] * spin.X + in[3] * spin.Y + in[4] * spin.Z,
				 in[3] * spin.X + in[1] * spin.Y + in[5] * spin.Z,
				 in[4] * spin.X + in[5] * spin.Y + in[2] * spin.Z},
			};
			bool even = true;
			for (uint32_t at = p.TouchStart[body]; at < p.TouchStart[body + 1]; at++) {
				const BlockTouch touch = p.Touching[at];
				const bool second = (touch.Code & BlockTouch::SECOND) != 0;
				if ((touch.Code & BlockTouch::JOINT) != 0) {
					even = false;
					const JointBlock &joint = p.Joints[touch.Index()];
					float impulse[LANES], stiffness[LANES];
					Respond(joint, p.Velocities[joint.A], p.Velocities[joint.B], impulse, stiffness);
					Accumulate(joint, second, impulse, stiffness, s);
					continue;
				}
				const ContactBlock &contact = p.Contacts[touch.Index()];
				const BlockVelocity &a = p.Velocities[contact.A], &b = p.Velocities[contact.B];
				const Response response = Respond(contact, a, b);
				even = Accumulate(contact, second, response, s, true) && even;
				if (contact.Rolling > 0.0f) AccumulateRoll(contact, second, response, a, b, s);
			}

			// Eliminate the linear half, then solve the angular complement.
			float li[6];
			if (even)
				InvertEven(s.Ll[0], li);
			else
				InvertSymmetric(s.Ll, li);
			const float (&f)[3] = s.Linear;
			const float ix = li[0] * f[0] + li[3] * f[1] + li[4] * f[2];
			const float iy = li[3] * f[0] + li[1] * f[1] + li[5] * f[2];
			const float iz = li[4] * f[0] + li[5] * f[1] + li[2] * f[2];
			if (!own.Turns) {
				v.Linear = v.Linear + Vector3{ix, iy, iz};
				return;
			}
			float w[9];
			for (size_t row = 0; row < 3; row++) {
				const float x = s.Al[row * 3], y = s.Al[row * 3 + 1], z = s.Al[row * 3 + 2];
				w[row * 3] = x * li[0] + y * li[3] + z * li[4];
				w[row * 3 + 1] = x * li[3] + y * li[1] + z * li[5];
				w[row * 3 + 2] = x * li[4] + y * li[5] + z * li[2];
			}
			const auto dot = [&](size_t row, size_t column) {
				return w[row * 3] * s.Al[column * 3] + w[row * 3 + 1] * s.Al[column * 3 + 1] +
					   w[row * 3 + 2] * s.Al[column * 3 + 2];
			};
			const float complement[6] = {
				s.Aa[0] - dot(0, 0),
				s.Aa[1] - dot(1, 1),
				s.Aa[2] - dot(2, 2),
				s.Aa[3] - dot(0, 1),
				s.Aa[4] - dot(0, 2),
				s.Aa[5] - dot(1, 2),
			};
			float ci[6];
			InvertSymmetric(complement, ci);
			const float gx = s.Angular[0] - (s.Al[0] * ix + s.Al[1] * iy + s.Al[2] * iz);
			const float gy = s.Angular[1] - (s.Al[3] * ix + s.Al[4] * iy + s.Al[5] * iz);
			const float gz = s.Angular[2] - (s.Al[6] * ix + s.Al[7] * iy + s.Al[8] * iz);
			const float ox = ci[0] * gx + ci[3] * gy + ci[4] * gz;
			const float oy = ci[3] * gx + ci[1] * gy + ci[5] * gz;
			const float oz = ci[4] * gx + ci[5] * gy + ci[2] * gz;
			v.Angular = v.Angular + Vector3{ox, oy, oz};
			v.Linear = v.Linear + Vector3{
									  ix - (w[0] * ox + w[3] * oy + w[6] * oz),
									  iy - (w[1] * ox + w[4] * oy + w[7] * oz),
									  iz - (w[2] * ox + w[5] * oy + w[8] * oz),
								  };
		}

		// What a contact adds between the two bodies it is on.
		void Couple(const ContactBlock &c, bool second, ClusterMatrix &out) {
			const float (&mine)[3][LANES] = second ? c.LeverB : c.LeverA;
			const float (&theirs)[3][LANES] = second ? c.LeverA : c.LeverB;
			for (size_t lane = 0; lane < LANES; lane++) {
				const double k = c.Penalty[lane];
				const double ax = mine[0][lane], ay = mine[1][lane], az = mine[2][lane];
				const double bx = theirs[0][lane], by = theirs[1][lane], bz = theirs[2][lane];
				// The three world axes, and each lever's cross product with them.
				const double a[6][3] = {
					{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, -az, ay}, {az, 0, -ax}, {-ay, ax, 0}
				};
				const double b[6][3] = {
					{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, -bz, by}, {bz, 0, -bx}, {-by, bx, 0}
				};
				for (size_t row = 0; row < 6; row++)
					for (size_t column = 0; column < 6; column++)
						out.At[row][column] -= k * (a[row][0] * b[column][0] + a[row][1] * b[column][1] +
													a[row][2] * b[column][2]);
			}
			for (size_t axis = 3; axis < 6; axis++)
				out.At[axis][axis] -= c.Rolling > 0.0f ? c.RollingPenalty : 0.0f;
		}

		const ClusterLink *LinkTo(const RigidBlocks &p, const ClusterBody &from, uint32_t place) {
			for (uint32_t at = from.FirstLink; at < from.FirstLink + from.LinkCount; at++)
				if (p.ClusterLinks[at].Place == place) return &p.ClusterLinks[at];
			return nullptr;
		}

		// What may stiffen of a body's equations from one sweep to the next: its
		// contacts, the rows that can let go, and the pushes that turn with it. The
		// rows that always hold are as stiff throughout.
		ClusterHold HoldOf(const RigidBlocks &p, uint32_t body) {
			const BlockInertia &own = p.Inertias[body];
			ClusterHold hold{own.Mass, own.Inertia[0] + own.Inertia[1] + own.Inertia[2]};
			for (uint32_t at = p.TouchStart[body]; at < p.TouchStart[body + 1]; at++) {
				const BlockTouch touch = p.Touching[at];
				const bool second = (touch.Code & BlockTouch::SECOND) != 0;
				if ((touch.Code & BlockTouch::JOINT) == 0) {
					hold.Linear += Sum(p.Contacts[touch.Index()].Penalty);
					continue;
				}
				const JointBlock &j = p.Joints[touch.Index()];
				const float (&swing)[6] = j.Swing[second ? 1 : 0];
				hold.Angular += swing[0] + swing[1] + swing[2];
				bool firm = true;
				for (size_t lane = 0; lane < j.Rows; lane++)
					firm = firm && FirmRow(j, lane);
				if (firm) continue;
				float impulse[LANES], stiffness[LANES];
				Respond(j, p.Velocities[j.A], p.Velocities[j.B], impulse, stiffness);
				const float (&arm)[3][LANES] = second ? j.AngularB : j.AngularA;
				for (size_t lane = 0; lane < j.Rows; lane++) {
					if (FirmRow(j, lane)) continue;
					const Vector3 along{j.Linear[0][lane], j.Linear[1][lane], j.Linear[2][lane]};
					const Vector3 turn{arm[0][lane], arm[1][lane], arm[2][lane]};
					hold.Linear += stiffness[lane] * along.MagnitudeSquared();
					hold.Angular += stiffness[lane] * turn.MagnitudeSquared();
				}
			}
			return hold;
		}

		// Whether directions moved by no more than a share of their own size.
		bool Steady(const float (&now)[3][LANES], const float (&then)[3][LANES]) {
			float moved = 0.0f, size = 0.0f;
			for (size_t axis = 0; axis < 3; axis++)
				for (size_t lane = 0; lane < LANES; lane++) {
					const float change = now[axis][lane] - then[axis][lane];
					moved += change * change;
					size += then[axis][lane] * then[axis][lane];
				}
			return moved <= SOLVER_FACTOR_TURN * SOLVER_FACTOR_TURN * size;
		}

		// Whether a cluster's factor still stands for its bodies' equations. One a
		// little out of date only answers a little wrong, and the next sweep starts
		// from what is left.
		bool Stands(const RigidBlocks &p, const JointCluster &cluster) {
			for (uint32_t place = cluster.First; place < cluster.First + cluster.Count; place++) {
				const uint32_t body = p.ClusterBodies[place].Body;
				const ClusterHold then = p.Holds[place], now = HoldOf(p, body);
				if (!(std::abs(now.Linear - then.Linear) <= SOLVER_FACTOR_HOLD * then.Linear)) return false;
				if (!(std::abs(now.Angular - then.Angular) <= SOLVER_FACTOR_HOLD * then.Angular))
					return false;
				for (uint32_t at = p.TouchStart[body]; at < p.TouchStart[body + 1]; at++) {
					const BlockTouch touch = p.Touching[at];
					if ((touch.Code & BlockTouch::JOINT) == 0) continue;
					const JointBlock &j = p.Joints[touch.Index()];
					const ClusterRows &rows = p.Rows[touch.Index()];
					const bool second = (touch.Code & BlockTouch::SECOND) != 0;
					if (second ? !Steady(j.AngularB, rows.AngularB)
							   : !Steady(j.AngularA, rows.AngularA) || !Steady(j.Linear, rows.Linear))
						return false;
				}
			}
			return true;
		}

		// Adds up everything pushing on one body of a cluster. With `Matrix`, its
		// own equations and its couplings with the bodies after it as well.
		template <bool Matrix>
		void Gather(
			RigidBlocks &p,
			const JointCluster &cluster,
			const ClusterBody &member,
			double (&out)[CLUSTER_UNKNOWNS],
			ClusterMatrix &matrix,
			ClusterMatrix *couplings
		) {
			const uint32_t body = member.Body;
			const BlockInertia &own = p.Inertias[body];
			const BlockVelocity &v = p.Velocities[body];
			for (double &push : out)
				push = 0.0;
			if constexpr (Matrix) matrix = ClusterMatrix{};
			double (&to)[CLUSTER_UNKNOWNS][CLUSTER_UNKNOWNS] = matrix.At;
			System s{};
			// A contact between two bodies of the cluster no joint couples: both
			// answer it in full at once. Twice as stiff, neither goes further than
			// its share.
			System within{};
			const ClusterPlace here = p.Clustered[body];
			const uint32_t movable = static_cast<uint32_t>(p.Clustered.size());
			for (uint32_t at = p.TouchStart[body]; at < p.TouchStart[body + 1]; at++) {
				const BlockTouch touch = p.Touching[at];
				const bool second = (touch.Code & BlockTouch::SECOND) != 0;
				if ((touch.Code & BlockTouch::JOINT) == 0) {
					const ContactBlock &contact = p.Contacts[touch.Index()];
					const BlockVelocity &a = p.Velocities[contact.A], &b = p.Velocities[contact.B];
					const Response response = Respond(contact, a, b);
					const uint32_t other = second ? contact.A : contact.B;
					const ClusterLink *mine = nullptr, *theirs = nullptr;
					bool inside = false;
					if constexpr (Matrix) {
						inside = other < movable && p.Clustered[other].Cluster == here.Cluster;
						if (inside) {
							const uint32_t place = p.Clustered[other].Place;
							mine = LinkTo(p, member, place);
							theirs = LinkTo(p, p.ClusterBodies[cluster.First + place], here.Place);
						}
					}
					System &sum = inside && mine == nullptr && theirs == nullptr ? within : s;
					// A cluster keeps its factor while its stiffness holds, and
					// `Couple` is as stiff every way.
					Accumulate(contact, second, response, sum, false);
					if (contact.Rolling > 0.0f) AccumulateRoll(contact, second, response, a, b, sum);
					if (mine != nullptr) Couple(contact, second, couplings[mine->Block]);
					continue;
				}
				const JointBlock &j = p.Joints[touch.Index()];
				const uint32_t other = second ? j.A : j.B;
				// No velocity moves until all of the cluster is gathered, and its bodies are
				// gathered in the order of their places.
				ClusterAnswer &answer = p.Answers[touch.Index()];
				if (other >= movable || p.Clustered[other].Place > here.Place)
					Respond(j, p.Velocities[j.A], p.Velocities[j.B], answer.Impulse, answer.Stiffness);
				const float (&impulse)[LANES] = answer.Impulse;
				const float (&stiffness)[LANES] = answer.Stiffness;
				const float (&mine)[3][LANES] = second ? j.AngularB : j.AngularA;
				const double sign = second ? 1.0 : -1.0;
				const ClusterLink *link = nullptr;
				if constexpr (Matrix) {
					link = other < movable ? LinkTo(p, member, p.Clustered[other].Place) : nullptr;
					ClusterRows &rows = p.Rows[touch.Index()];
					std::copy_n(&mine[0][0], 3 * LANES, second ? &rows.AngularB[0][0] : &rows.AngularA[0][0]);
					if (!second) std::copy_n(&j.Linear[0][0], 3 * LANES, &rows.Linear[0][0]);
					for (size_t axis = 0; axis < 6; axis++)
						s.Aa[axis] += j.Swing[second ? 1 : 0][axis];
				}
				const float (&theirs)[3][LANES] = second ? j.AngularA : j.AngularB;
				for (size_t lane = 0; lane < j.Rows; lane++) {
					const double row[6] = {
						j.Linear[0][lane],
						j.Linear[1][lane],
						j.Linear[2][lane],
						mine[0][lane],
						mine[1][lane],
						mine[2][lane],
					};
					const double push = sign * double(impulse[lane]);
					for (size_t a = 0; a < 6; a++)
						out[a] += push * row[a];
					if constexpr (!Matrix) continue;
					const double k = stiffness[lane];
					for (size_t a = 0; a < 6; a++) {
						const double scaled = k * row[a];
						for (size_t b = 0; b <= a; b++)
							to[a][b] += scaled * row[b];
					}
					if (link == nullptr) continue;
					double (&shared)[CLUSTER_UNKNOWNS][CLUSTER_UNKNOWNS] = couplings[link->Block].At;
					const double across[6] = {
						row[0], row[1], row[2], theirs[0][lane], theirs[1][lane], theirs[2][lane]
					};
					for (size_t a = 0; a < 6; a++)
						for (size_t b = 0; b < 6; b++)
							shared[a][b] -= k * row[a] * across[b];
				}
			}
			const Vector3 lag = own.TargetLinear - v.Linear, spin = own.TargetAngular - v.Angular;
			const float (&in)[6] = own.Inertia;
			const double turn[3][3] = {{in[0], in[3], in[4]}, {in[3], in[1], in[5]}, {in[4], in[5], in[2]}};
			const double wanted[3] = {spin.X, spin.Y, spin.Z};
			const double moving[3] = {lag.X, lag.Y, lag.Z};
			for (size_t a = 0; a < 3; a++) {
				out[a] += own.Mass * moving[a] + (s.Linear[a] + within.Linear[a]);
				out[3 + a] += s.Angular[a] + within.Angular[a];
				for (size_t b = 0; b < 3; b++)
					out[3 + a] += turn[a][b] * wanted[b];
				if (!own.Turns) out[3 + a] = 0.0;
			}
			if constexpr (!Matrix) return;
			for (size_t at = 0; at < 6; at++) {
				s.Ll[at] += 2.0f * within.Ll[at];
				s.Aa[at] += 2.0f * within.Aa[at];
			}
			for (size_t at = 0; at < 9; at++)
				s.Al[at] += 2.0f * within.Al[at];
			const float (&ll)[6] = s.Ll;
			const float (&aa)[6] = s.Aa;
			const double linear[3][3] = {{ll[0], ll[3], ll[4]}, {ll[3], ll[1], ll[5]}, {ll[4], ll[5], ll[2]}};
			const double angular[3][3] = {
				{aa[0], aa[3], aa[4]}, {aa[3], aa[1], aa[5]}, {aa[4], aa[5], aa[2]}
			};
			for (size_t a = 0; a < 3; a++) {
				to[a][a] += own.Mass;
				for (size_t b = 0; b < 3; b++) {
					if (b <= a) {
						to[a][b] += linear[a][b];
						to[3 + a][3 + b] += turn[a][b] + angular[a][b];
					}
					to[3 + a][b] += s.Al[a * 3 + b];
				}
			}
			if (own.Turns) return;
			for (size_t a = 3; a < 6; a++) {
				for (size_t b = 0; b <= a; b++)
					to[a][b] = a == b ? 1.0 : 0.0;
				for (uint32_t at = member.FirstLink; at < member.FirstLink + member.LinkCount; at++)
					for (double &shared : couplings[p.ClusterLinks[at].Block].At[a])
						shared = 0.0;
			}
		}

		// Solves one cluster exactly for the stiffnesses its factor stands for.
		void SolveCluster(RigidBlocks &p, uint32_t index) {
			static thread_local std::vector<double> owned;
			const JointCluster &cluster = p.Clusters[index];
			const uint32_t count = cluster.Count;
			if (owned.size() < count * CLUSTER_UNKNOWNS) owned.resize(count * CLUSTER_UNKNOWNS);
			double (*push)[CLUSTER_UNKNOWNS] = reinterpret_cast<double (*)[CLUSTER_UNKNOWNS]>(owned.data());
			ClusterMatrix *own = p.Owns.data() + cluster.First;
			ClusterMatrix *couplings = p.Couplings.data() + cluster.FirstBlock;
			const ClusterShape shape{
				p.ClusterBodies.data() + cluster.First, p.ClusterLinks.data(), p.ClusterFills.data(), count
			};
			if (p.Factored[index] != 0 && Stands(p, cluster)) {
				for (uint32_t at = 0; at < count; at++)
					Gather<false>(p, cluster, shape.Bodies[at], push[at], own[at], couplings);
			} else {
				std::fill_n(couplings, cluster.Blocks, ClusterMatrix{});
				for (uint32_t at = 0; at < count; at++) {
					p.Holds[cluster.First + at] = HoldOf(p, shape.Bodies[at].Body);
					Gather<true>(p, cluster, shape.Bodies[at], push[at], own[at], couplings);
				}
				FactorCluster(shape, own, couplings);
				p.Factored[index] = 1;
			}
			SolveFactored(shape, own, couplings, push);
			for (uint32_t at = 0; at < count; at++) {
				const double (&x)[CLUSTER_UNKNOWNS] = push[at];
				BlockVelocity &v = p.Velocities[shape.Bodies[at].Body];
				v.Linear = v.Linear + Vector3{float(x[0]), float(x[1]), float(x[2])};
				v.Angular = v.Angular + Vector3{float(x[3]), float(x[4]), float(x[5])};
			}
		}

		// A row as stiff as the mass it moves, and stiffer the more it carries:
		// a light box under a heavy one needs the heavy one's stiffness, and a
		// row that carries nothing should not pay for it.
		float PenaltyFor(float mass, float impulse, float speed) {
			return mass + std::abs(impulse) / speed;
		}

		// The impulse a row may carry into the next iteration and the next step.
		float Bounded(float impulse, float mass, float speed) {
			const float most = mass * speed * SOLVER_LOAD_LIMIT;
			return std::clamp(impulse, -most, most);
		}

		void PrepareContact(ContactBlock &c) {
			c.LoadSpeed = SOLVER_LOAD_SPEED;
			for (size_t i = 0; i < c.Points; i++)
				c.LoadSpeed = std::max(c.LoadSpeed, -c.Lead[i] * SOLVER_BLOW_SHARE);
		}

		void Aim(const RigidBlocks &p, JointBlock &j) {
			AimJoint(p.Shapes[j.Shape], p.Velocities[j.A], p.Velocities[j.B], j);
		}

		void PrepareJoint(RigidBlocks &p, uint32_t index) {
			JointBlock &j = p.Joints[index];
			j.LoadSpeed = SOLVER_LOAD_SPEED;
			Aim(p, j);
			float speed[LANES];
			Measure(j, p.Velocities[j.A], p.Velocities[j.B], speed);
			for (size_t i = 0; i < j.Rows; i++)
				if (j.Hard[i] != 0.0f)
					j.LoadSpeed = std::max(j.LoadSpeed, std::abs(speed[i]) * SOLVER_BLOW_SHARE);
		}

		void Strike(RigidBlocks &p, uint32_t body) {
			float struck = SOLVER_LOAD_SPEED;
			for (uint32_t at = p.TouchStart[body]; at < p.TouchStart[body + 1]; at++) {
				const BlockTouch touch = p.Touching[at];
				const bool joint = (touch.Code & BlockTouch::JOINT) != 0;
				struck = std::max(
					struck, joint ? p.Joints[touch.Index()].LoadSpeed : p.Contacts[touch.Index()].LoadSpeed
				);
			}
			p.Struck[body] = struck;
		}

		// Half of a blow reaches the next constraint along.
		template <class Block> void Spread(const RigidBlocks &p, Block &block) {
			const uint32_t movable = static_cast<uint32_t>(p.Struck.size());
			const float a = block.A < movable ? p.Struck[block.A] : 0.0f;
			const float b = block.B < movable ? p.Struck[block.B] : 0.0f;
			block.LoadSpeed = std::max(block.LoadSpeed, 0.5f * std::max(a, b));
		}

		void StiffenContact(ContactBlock &c) {
			for (size_t i = 0; i < c.Points; i++)
				c.Penalty[i] = PenaltyFor(c.Mass, c.NormalImpulse[i], c.LoadSpeed);
			c.RollingPenalty = Sum(c.Penalty) * c.RollingArm;
		}

		// The stiffness a push adds by turning with the body it acts on: the part
		// of the exact term that resists, so every body's system stays solvable.
		void Swing(const JointShape &shape, JointBlock &j) {
			Vector3 push;
			float turn = 0.0f;
			for (size_t i = 0; i < j.Rows; i++) {
				const Vector3 along{j.Linear[0][i], j.Linear[1][i], j.Linear[2][i]};
				push = push + along * j.Impulse[i];
				if (along.MagnitudeSquared() == 0.0f) turn += std::abs(j.Impulse[i]);
			}
			const float share = JOINT_AIM * shape.Delta;
			for (size_t end = 0; end < 2; end++) {
				const Vector3 arm = end == 0 ? shape.Apart + shape.LeverB - shape.Gap : shape.LeverB;
				const Vector3 force = end == 0 ? push * -1.0f : push;
				float (&out)[6] = j.Swing[end];
				for (float &value : out)
					value = 0.0f;
				out[0] = out[1] = out[2] = 0.5f * share * turn;
				const float lengths = std::sqrt(arm.MagnitudeSquared() * force.MagnitudeSquared());
				if (!(lengths > 0.0f)) continue;
				// Its three directions are the bisectors of the arm and the push,
				// and the normal of the two. One bisector never resists.
				const Vector3 to = arm / arm.Magnitude(), pull = force / force.Magnitude();
				const float together = to.Dot(pull);
				Vector3 across = to - pull;
				Vector3 normal = to.Cross(pull);
				const float width = across.Magnitude(), height = normal.Magnitude();
				const auto add = [&out](const Vector3 &d, float k) {
					out[0] += k * d.X * d.X;
					out[1] += k * d.Y * d.Y;
					out[2] += k * d.Z * d.Z;
					out[3] += k * d.X * d.Y;
					out[4] += k * d.X * d.Z;
					out[5] += k * d.Y * d.Z;
				};
				const float pulled = share * lengths;
				if (height < PARALLEL) {
					if (together <= 0.0f) continue;
					out[0] += pulled;
					out[1] += pulled;
					out[2] += pulled;
					add(to, -pulled);
					continue;
				}
				add(across / width, 0.5f * pulled * (together + 1.0f));
				add(normal / height, pulled * std::max(together, 0.0f));
			}
		}

		// How stiff a hard row is. One that always pulls both ways between two
		// bodies solved together is as stiff as the arithmetic allows.
		float StiffnessOf(const JointBlock &j, size_t lane) {
			if (j.Direct && FirmRow(j, lane)) return j.Mass[lane] * SOLVER_CLUSTER_STIFFNESS;
			return PenaltyFor(j.Mass[lane], j.Impulse[lane], j.LoadSpeed);
		}

		void StiffenJoint(const RigidBlocks &p, JointBlock &j) {
			for (size_t i = 0; i < j.Rows; i++)
				if (j.Hard[i] != 0.0f) j.Penalty[i] = StiffnessOf(j, i);
			Swing(p.Shapes[j.Shape], j);
		}

		void UpdateContact(RigidBlocks &p, uint32_t index) {
			ContactBlock &c = p.Contacts[index];
			const Response r = Respond(c, p.Velocities[c.A], p.Velocities[c.B]);
			float normal[LANES], first[LANES], second[LANES];
			r.Normal.Store(normal);
			r.First.Store(first);
			r.Second.Store(second);
			for (size_t i = 0; i < c.Points; i++) {
				c.NormalImpulse[i] = Bounded(normal[i], c.Mass, c.LoadSpeed);
				c.TangentImpulse[0][i] = first[i];
				c.TangentImpulse[1][i] = second[i];
				c.Penalty[i] = std::max(c.Penalty[i], PenaltyFor(c.Mass, c.NormalImpulse[i], c.LoadSpeed));
			}
			if (c.Rolling > 0.0f) {
				c.RollingImpulse = Roll(c, p.Velocities[c.A], p.Velocities[c.B], Sum(normal));
				c.RollingPenalty = Sum(c.Penalty) * c.RollingArm;
			}
		}

		// A contact eases a jointed body out no harder than its own mass asks. Held
		// as firmly as its load, a wedged link would be levered out against the
		// whole pull of its chain, and that work comes back as speed.
		void RecoverContact(const RigidBlocks &p, ContactBlock &c) {
			const uint32_t movable = static_cast<uint32_t>(p.Clustered.size());
			if ((c.A < movable && p.Clustered[c.A].Cluster != 0) ||
				(c.B < movable && p.Clustered[c.B].Cluster != 0))
				for (float &penalty : c.Penalty)
					penalty = std::min(penalty, c.Mass);
			for (size_t i = 0; i < LANES; i++)
				c.NormalBias[i] -= c.Recover[i];
		}

		void UpdateJoint(RigidBlocks &p, uint32_t index) {
			JointBlock &j = p.Joints[index];
			float impulse[LANES], stiffness[LANES];
			// The impulse is the one this sweep solved with; the rows follow the
			// bodies for the next.
			if (!j.Direct) Aim(p, j);
			Respond(j, p.Velocities[j.A], p.Velocities[j.B], impulse, stiffness);
			for (size_t i = 0; i < j.Rows; i++) {
				if (j.Hard[i] == 0.0f) continue;
				j.Impulse[i] = Bounded(impulse[i], j.Mass[i], j.LoadSpeed);
				j.Penalty[i] = std::max(j.Penalty[i], StiffnessOf(j, i));
			}
			if (j.Direct) Aim(p, j);
			Swing(p.Shapes[j.Shape], j);
		}

		void RecoverJoint(JointBlock &j) {
			for (size_t i = 0; i < LANES; i++)
				j.Bias[i] += j.Recover[i];
		}

		// Points a joint solved with its cluster where the last settling sweep left its
		// bodies, so the next takes up what their turning did to it.
		void Follow(const RigidBlocks &p, JointBlock &j) {
			if (!j.Direct) return;
			Aim(p, j);
			RecoverJoint(j);
		}

		// What one step of the descent does to one range.
		enum class Work : uint8_t {
			Prepare,
			PrepareJoints,
			Strike,
			Spread,
			SpreadJoints,
			Stiffen,
			StiffenJoints,
			Clusters,
			Bodies,
			Update,
			UpdateJoints,
			Keep,
			Recover,
			RecoverJoints,
			Follow,
		};

		void Run(RigidBlocks &p, Work kind, uint32_t begin, uint32_t end) {
			switch (kind) {
			case Work::Prepare:
				for (uint32_t at = begin; at < end; at++)
					PrepareContact(p.Contacts[at]);
				break;
			case Work::PrepareJoints:
				for (uint32_t at = begin; at < end; at++)
					PrepareJoint(p, at);
				break;
			case Work::Strike:
				for (uint32_t at = begin; at < end; at++)
					Strike(p, at);
				break;
			case Work::Spread:
				for (uint32_t at = begin; at < end; at++)
					Spread(p, p.Contacts[at]);
				break;
			case Work::SpreadJoints:
				for (uint32_t at = begin; at < end; at++)
					Spread(p, p.Joints[at]);
				break;
			case Work::Stiffen:
				for (uint32_t at = begin; at < end; at++)
					StiffenContact(p.Contacts[at]);
				break;
			case Work::StiffenJoints:
				for (uint32_t at = begin; at < end; at++)
					StiffenJoint(p, p.Joints[at]);
				break;
			case Work::Clusters:
				for (uint32_t at = begin; at < end; at++)
					SolveCluster(p, at);
				break;
			case Work::Bodies:
				for (uint32_t at = begin; at < end; at++)
					SolveBody(p, at);
				break;
			case Work::Update:
				for (uint32_t at = begin; at < end; at++)
					UpdateContact(p, at);
				break;
			case Work::UpdateJoints:
				for (uint32_t at = begin; at < end; at++)
					UpdateJoint(p, at);
				break;
			case Work::Keep:
				for (uint32_t at = begin; at < end; at++)
					p.Kept[at] = p.Velocities[at];
				break;
			case Work::Recover:
				for (uint32_t at = begin; at < end; at++)
					RecoverContact(p, p.Contacts[at]);
				break;
			case Work::Follow:
				for (uint32_t at = begin; at < end; at++)
					Follow(p, p.Joints[at]);
				break;
			case Work::RecoverJoints:
				for (uint32_t at = begin; at < end; at++)
					RecoverJoint(p.Joints[at]);
				break;
			}
		}

		struct Step {
			Work Kind;
			uint32_t First;
			uint32_t Count;
		};

		// The whole solve of one island as an ordered list of ranges. No range
		// reads what it writes through another of its own entries, so the parts
		// of one may run in any order.
		void Plan(const RigidBlocks &p, const BlockIsland &island, std::vector<Step> &plan) {
			plan.clear();
			const auto add = [&](Work kind, uint32_t first, uint32_t count) {
				if (count != 0) plan.push_back({kind, first, count});
			};
			const auto sweep = [&] {
				for (uint32_t wave = 0; wave < island.ClusterWaveCount; wave++) {
					const BlockWave &w = p.ClusterWaves[island.FirstClusterWave + wave];
					add(Work::Clusters, w.First, w.Count);
				}
				for (uint32_t wave = 0; wave < island.WaveCount; wave++) {
					const BlockWave &w = p.Waves[island.FirstWave + wave];
					add(Work::Bodies, w.First, w.Count);
				}
			};
			add(Work::Prepare, island.FirstContact, island.ContactCount);
			add(Work::PrepareJoints, island.FirstJoint, island.JointCount);
			for (size_t pass = 0; pass < SOLVER_BLOW_REACH; pass++) {
				add(Work::Strike, island.FirstBody, island.BodyCount);
				add(Work::Spread, island.FirstContact, island.ContactCount);
				add(Work::SpreadJoints, island.FirstJoint, island.JointCount);
			}
			add(Work::Stiffen, island.FirstContact, island.ContactCount);
			add(Work::StiffenJoints, island.FirstJoint, island.JointCount);
			const size_t iterations = island.Direct ? SOLVER_CLUSTER_ITERATIONS : SOLVER_ITERATIONS;
			for (size_t iteration = 0; iteration < iterations; iteration++) {
				sweep();
				add(Work::Update, island.FirstContact, island.ContactCount);
				add(Work::UpdateJoints, island.FirstJoint, island.JointCount);
			}
			add(Work::Keep, island.FirstBody, island.BodyCount);
			add(Work::Recover, island.FirstContact, island.ContactCount);
			add(Work::RecoverJoints, island.FirstJoint, island.JointCount);
			for (size_t at = 0; at < SOLVER_SETTLING_SWEEPS; at++) {
				if (at != 0) add(Work::Follow, island.FirstJoint, island.JointCount);
				sweep();
			}
		}

		using Clock = std::chrono::steady_clock;

		uint64_t Since(Clock::time_point start) {
			return static_cast<uint64_t>(
				std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count()
			);
		}

		// Claims of one step finished, alone on its cache line.
		struct alignas(64) Cursor {
			std::atomic<uint32_t> Done{0};
		};

		// The next claim of one participant's share of a step.
		struct alignas(64) Home {
			std::atomic<uint32_t> Next{0};
		};

		void SolveIsland(RigidBlocks &p, const BlockIsland &island) {
			static thread_local std::vector<Step> plan;
			Plan(p, island, plan);
			for (const Step &step : plan)
				Run(p, step.Kind, step.First, step.First + step.Count);
		}

		// Small islands one worker solves whole, `Last` excluded.
		struct Task {
			uint32_t First;
			uint32_t Last;
			uint32_t Constraints;
		};

		// One range of a shared step, and the first claim of the step it takes.
		struct Part {
			Work Kind;
			uint32_t First;
			uint32_t Count;
			uint32_t Claim;
			uint32_t ClaimSize;
		};

		// Every wide island's plan laid side by side: step `n` of the shared plan
		// holds step `n` of each island that has one. Islands share no body, so
		// each keeps its own order and nothing else is ordered.
		struct SharedPlan {
			std::vector<Part> Parts;
			// Each step's first part, then one past the last step's parts.
			std::vector<uint32_t> Starts;
			std::vector<uint32_t> Claims;
		};

		void Share(const RigidBlocks &p, std::span<const uint32_t> wide, SharedPlan &shared) {
			static thread_local std::vector<std::vector<Step>> plans;
			if (plans.size() < wide.size()) plans.resize(wide.size());
			size_t longest = 0;
			for (size_t at = 0; at < wide.size(); at++) {
				Plan(p, p.Islands[wide[at]], plans[at]);
				longest = std::max(longest, plans[at].size());
			}
			shared.Parts.clear();
			shared.Starts.clear();
			shared.Claims.clear();
			for (size_t step = 0; step < longest; step++) {
				shared.Starts.push_back(static_cast<uint32_t>(shared.Parts.size()));
				uint32_t claims = 0;
				for (size_t at = 0; at < wide.size(); at++) {
					if (step >= plans[at].size()) continue;
					const auto [kind, first, count] = plans[at][step];
					const uint32_t size = static_cast<uint32_t>(
						kind == Work::Bodies || kind == Work::Strike ? SOLVER_BODY_CLAIM
																	 : SOLVER_CONSTRAINT_CLAIM
					);
					shared.Parts.push_back({kind, first, count, claims, size});
					claims += (count + size - 1) / size;
				}
				shared.Claims.push_back(claims);
			}
			shared.Starts.push_back(static_cast<uint32_t>(shared.Parts.size()));
		}

		// The wide islands across every worker, and the small ones in the gaps.
		// Each participant walks the shared plan, claims blocks of the current
		// step and moves on when every claimed block of it is finished. A wave
		// never holds two bodies sharing a constraint, so claim order changes no
		// result. While it waits for others to finish a step, a participant
		// solves a whole small island instead of spinning; with none left it
		// spins. Small islands share nothing with the wide ones, so when one is
		// solved changes no result either.
		void SolveShared(
			RigidBlocks &p,
			const SharedPlan &shared,
			std::span<const Task> tasks,
			std::atomic<uint64_t> &worked
		) {
			const size_t steps = shared.Claims.size();
			const size_t participants = static_cast<size_t>(parallel::Jobs::WorkerCount()) + 1;
			static thread_local std::vector<Cursor> owned;
			static thread_local std::vector<Home> homes;
			if (owned.size() < steps) owned = std::vector<Cursor>(steps);
			if (homes.size() < steps * participants) homes = std::vector<Home>(steps * participants);
			for (size_t step = 0; step < steps; step++) {
				owned[step].Done.store(0, std::memory_order_relaxed);
				const uint32_t claims = shared.Claims[step];
				for (size_t home = 0; home < participants; home++)
					homes[step * participants + home].Next.store(
						static_cast<uint32_t>(claims * home / participants), std::memory_order_relaxed
					);
			}
			Cursor *cursors = owned.data();
			Home *starts = homes.data();
			std::atomic<uint32_t> nextTask{0};
			const uint32_t taskCount = static_cast<uint32_t>(tasks.size());
			// Solves one small task if any is left.
			const auto side = [&p, tasks, taskCount, &nextTask] {
				if (nextTask.load(std::memory_order_relaxed) >= taskCount) return false;
				const uint32_t task = nextTask.fetch_add(1, std::memory_order_relaxed);
				if (task >= taskCount) return false;
				for (uint32_t at = tasks[task].First; at < tasks[task].Last; at++)
					SolveIsland(p, p.Islands[at]);
				return true;
			};
			const auto participate = [&, cursors, starts](size_t index, size_t) {
				const Clock::time_point start = Clock::now();
				uint64_t waited = 0;
				for (size_t step = 0; step < steps; step++) {
					const Part *parts = shared.Parts.data() + shared.Starts[step];
					const Part *partsEnd = shared.Parts.data() + shared.Starts[step + 1];
					const uint32_t claims = shared.Claims[step];
					Cursor &cursor = cursors[step];
					// Its own share first, then what others have not reached. The
					// same share of every step goes to the same participant, so a
					// body's contacts and neighbours tend to stay in one core's
					// cache from one sweep to the next: on the Cube heap this took
					// a sixth of the cache misses and a twentieth of the cycles
					// from claiming every block from one counter.
					for (size_t turn = 0; turn < participants; turn++) {
						const size_t home = (index + turn) % participants;
						const uint32_t last = static_cast<uint32_t>(claims * (home + 1) / participants);
						std::atomic<uint32_t> &next = starts[step * participants + home].Next;
						const Part *part = parts;
						while (next.load(std::memory_order_relaxed) < last) {
							const uint32_t claimed = next.fetch_add(1, std::memory_order_relaxed);
							if (claimed >= last) break;
							while (part + 1 != partsEnd && part[1].Claim <= claimed)
								part++;
							const uint32_t begin = part->First + (claimed - part->Claim) * part->ClaimSize;
							Run(p,
								part->Kind,
								begin,
								std::min(begin + part->ClaimSize, part->First + part->Count));
							cursor.Done.fetch_add(1, std::memory_order_release);
						}
					}
					if (cursor.Done.load(std::memory_order_acquire) >= claims) continue;
					uint32_t spin = 0;
					Clock::time_point idle = Clock::now();
					while (cursor.Done.load(std::memory_order_acquire) < claims) {
						if (side()) {
							waited += Since(idle);
							idle = Clock::now();
							spin = 0;
							continue;
						}
						if (spin++ < 256) {
#if defined(__x86_64__) || defined(_M_X64)
							_mm_pause();
#endif
						} else {
							std::this_thread::yield();
						}
					}
					waited += Since(idle);
				}
				while (side()) {}
				worked.fetch_add(Since(start) - waited, std::memory_order_relaxed);
			};
			parallel::Jobs::For(static_cast<size_t>(parallel::Jobs::WorkerCount()) + 1, 1, participate, 2);
		}
	}

	// Worked on the matrix over its largest diagonal entry: the determinant
	// is a cube, which a heavy load would take past what a float can hold.
	void InvertSymmetric(const float (&given)[6], float (&out)[6]) {
		const float largest = std::max(given[0], std::max(given[1], given[2]));
		const float scale = largest > 0.0f ? 1.0f / largest : 0.0f;
		float m[6];
		for (size_t at = 0; at < 6; at++)
			m[at] = given[at] * scale;
		const float a = m[1] * m[2] - m[5] * m[5];
		const float b = m[4] * m[5] - m[3] * m[2];
		const float c = m[3] * m[5] - m[4] * m[1];
		const float determinant = m[0] * a + m[3] * b + m[4] * c;
		const float inverse = determinant > 0.0f ? scale / determinant : 0.0f;
		out[0] = a * inverse;
		out[1] = (m[0] * m[2] - m[4] * m[4]) * inverse;
		out[2] = (m[0] * m[1] - m[3] * m[3]) * inverse;
		out[3] = b * inverse;
		out[4] = c * inverse;
		out[5] = (m[3] * m[4] - m[0] * m[5]) * inverse;
	}

	void JointImpulses(
		const JointBlock &joint,
		const BlockVelocity &a,
		const BlockVelocity &b,
		float (&out)[JointBlock::LANES]
	) {
		float stiffness[JointBlock::LANES];
		blocks::Respond(joint, a, b, out, stiffness);
	}

	void SolveBlocks(RigidBlocks &p) {
		const blocks::Clock::time_point start = blocks::Clock::now();
		std::atomic<uint64_t> worked{0};
		p.Times = {};
		p.Struck.resize(p.Inertias.size());
		ClusterJoints(p);
		// Wide islands share one plan; the small ones are whole tasks.
		static thread_local std::vector<blocks::Task> ownerTasks;
		static thread_local std::vector<uint32_t> ownerWide;
		static thread_local blocks::SharedPlan ownerShared;
		std::vector<blocks::Task> &tasks = ownerTasks;
		std::vector<uint32_t> &wide = ownerWide;
		tasks.clear();
		wide.clear();
		blocks::Task open{0, 0, 0};
		const auto close = [&](uint32_t last) {
			open.Last = last;
			if (open.First < open.Last) tasks.push_back(open);
			open = {last, last, 0};
		};
		for (uint32_t at = 0; at < p.Islands.size(); at++) {
			const BlockIsland &island = p.Islands[at];
			if (island.Constraints() >= SOLVER_WIDE_ISLAND) {
				close(at);
				open.First = at + 1;
				wide.push_back(at);
				continue;
			}
			open.Constraints += island.Constraints();
			if (open.Constraints >= SOLVER_ISLAND_TASK) close(at + 1);
		}
		close(static_cast<uint32_t>(p.Islands.size()));
		if (tasks.size() == 1 && wide.empty()) p.Times.SerialConstraints = tasks.front().Constraints;
		if (!wide.empty()) {
			// The longest small tasks first, so none of them is left to run alone
			// at the end.
			std::sort(tasks.begin(), tasks.end(), [](const blocks::Task &a, const blocks::Task &b) {
				return a.Constraints != b.Constraints ? a.Constraints > b.Constraints : a.First < b.First;
			});
			blocks::Share(p, wide, ownerShared);
			blocks::SolveShared(p, ownerShared, tasks, worked);
		} else
			parallel::Jobs::For(
				tasks.size(),
				1,
				[&](size_t begin, size_t end) {
					const blocks::Clock::time_point began = blocks::Clock::now();
					for (size_t task = begin; task < end; task++) {
						for (uint32_t at = tasks[task].First; at < tasks[task].Last; at++)
							blocks::SolveIsland(p, p.Islands[at]);
					}
					worked.fetch_add(blocks::Since(began), std::memory_order_relaxed);
				},
				2
			);
		p.Times.Work = static_cast<double>(worked.load(std::memory_order_relaxed)) * 1e-9;
		p.Times.Span = static_cast<double>(blocks::Since(start)) * 1e-9;
	}
}
