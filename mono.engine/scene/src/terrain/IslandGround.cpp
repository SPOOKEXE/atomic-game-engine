// Every machine must come to the same bits, or a stream would run elsewhere on the
// server than on a client. So this file uses `+ - * /`, `floor` and the square root
// alone, and `CMakeLists.txt` keeps the compiler from fusing its products.

#include "IslandGround.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::scene::detail {
	namespace {
		// Metres from the middle to the shore, before bays and capes.
		constexpr double RADIUS = 62'000.0;
		// Metres the generator is made for; see `IslandHeight`.
		constexpr double TOP = 2'400.0;

		uint64_t Mix(uint64_t value) {
			value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
			value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
			return value ^ (value >> 31);
		}
		uint64_t Hash(uint64_t seed, int64_t x, int64_t z) {
			return Mix(seed + uint64_t(x) * 0x9e3779b97f4a7c15ull + uint64_t(z) * 0xc2b2ae3d27d4eb4full);
		}
		// -1 to 1 from some of a hash's bits.
		double Part(uint64_t hash, int from) {
			return double((hash >> from) & 0xfffff) * (2.0 / 1048576.0) - 1.0;
		}

		double Length(double x, double z) {
			return std::sqrt(x * x + z * z);
		}
		double Mix(double from, double to, double share) {
			return from + (to - from) * share;
		}
		// The sine and the cosine of some whole turns, to about a millionth.
		struct Wave {
			double Sine, Cosine;
		};
		Wave WaveOf(double turns) {
			// Within an eighth of a turn of a quarter, where a short series is enough.
			const double quarter = std::floor(turns * 4.0 + 0.5);
			const double angle = (turns - quarter * 0.25) * (2.0 * std::numbers::pi), square = angle * angle;
			const double sine = angle * (1.0 - square / 6.0 * (1.0 - square / 20.0 * (1.0 - square / 42.0)));
			const double cosine =
				1.0 - square / 2.0 * (1.0 - square / 12.0 * (1.0 - square / 30.0 * (1.0 - square / 56.0)));
			switch (int64_t(quarter) & 3) {
			case 0:
				return {sine, cosine};
			case 1:
				return {cosine, -sine};
			case 2:
				return {-sine, -cosine};
			default:
				return {-cosine, sine};
			}
		}

		double Smooth(double t) {
			return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
		}
		double Step(double from, double to, double at) {
			const double t = std::clamp((at - from) / (to - from), 0.0, 1.0);
			return t * t * (3.0 - 2.0 * t);
		}

		// Gradient noise, about -1 to 1, a hill or a hollow to a unit.
		double Noise(uint64_t seed, double x, double z) {
			const double lowX = std::floor(x), lowZ = std::floor(z);
			const auto cellX = int64_t(lowX), cellZ = int64_t(lowZ);
			const double u = x - lowX, v = z - lowZ;
			const auto corner = [&](int right, int up) {
				const uint64_t hash = Hash(seed, cellX + right, cellZ + up);
				return Part(hash, 0) * (u - right) + Part(hash, 24) * (v - up);
			};
			const double across = Smooth(u);
			return Mix(Mix(corner(0, 0), corner(1, 0), across),
					   Mix(corner(0, 1), corner(1, 1), across),
					   Smooth(v)) *
				   1.6;
		}

		// Octaves of it, each turned, so the lattice does not show.
		//
		// @param wave Metres of the widest one.
		double Rolling(uint64_t seed, double x, double z, double wave, int octaves) {
			double sum = 0.0, total = 0.0, height = 1.0, atX = x / wave, atZ = z / wave;
			for (int octave = 0; octave < octaves; ++octave) {
				sum += height * Noise(seed + uint64_t(octave) * 0xa0761d6478bd642full, atX, atZ);
				total += height;
				height *= 0.5;
				const double turned = (atX * 0.8 - atZ * 0.6) * 2.03;
				atZ = (atX * 0.6 + atZ * 0.8) * 2.03;
				atX = turned;
			}
			return sum / total;
		}

		// The big shape of the land round one place, with no valleys cut in it yet.
		// What changes over many kilometres is worked out once, for the place itself.
		struct Massif {
			uint64_t Seed;
			double Plain, Range;

			Massif(uint64_t seed, double x, double z, double inland) : Seed(seed) {
				const double lowland = 0.5 + 0.5 * Rolling(seed + 3, x, z, 6'000.0, 3);
				Plain = (6.0 + 170.0 * lowland * lowland) * Step(0.0, 0.12, inland);
				Range = 1'650.0 *
						Step(-0.35, 0.35, Rolling(seed + 4, x, z, 30'000.0, 2) + (inland - 0.3) * 1.1) *
						Step(0.02, 0.3, inland);
			}

			// What the ranges are folded from: a crest runs where it is 0.
			double Bend(double x, double z) const {
				return Range > 0.0 ? Rolling(Seed + 5, x, z, 13'000.0, 4) : 0.0;
			}
			// 1 on a crest and 0 at its foot. The root keeps the crest round: a sharp fold
			// would end in a knife's edge.
			static double Crest(double bend) {
				return std::max(1.0 - std::sqrt(bend * bend + 0.0016) * 1.9, 0.0);
			}
			// How its square changes with a bend above 0, as if the crest were not round.
			static double Fall(double bend) {
				return -3.8 * Crest(bend);
			}
			// Metres.
			double At(double bend) const {
				const double crest = Crest(bend);
				return Plain + Range * crest * crest;
			}
		};

		// Furrows that run along `along`: waves across it, one patch of them round each
		// lattice point, joined by how near each is.
		struct Furrow {
			double Height, X, Z;
		};
		Furrow Furrows(uint64_t seed, double x, double z, double alongX, double alongZ) {
			constexpr double TURN = 2.0 * std::numbers::pi;
			// How far a patch is off the middle of its cell, and the square of how far
			// it reaches. A patch two cells away is never in reach, or it would come
			// in with a step, and one is always near enough.
			constexpr double JITTER = 0.25, REACH = (1.5 - JITTER) * (1.5 - JITTER);
			const double acrossX = -alongZ, acrossZ = alongX;
			const double lowX = std::floor(x), lowZ = std::floor(z);
			Furrow sum{};
			double total = 0.0;
			for (int up = -1; up <= 1; ++up)
				for (int right = -1; right <= 1; ++right) {
					const uint64_t hash = Hash(seed, int64_t(lowX) + right, int64_t(lowZ) + up);
					const double fromX = x - lowX - right - 0.5 - Part(hash, 0) * JITTER;
					const double fromZ = z - lowZ - up - 0.5 - Part(hash, 24) * JITTER;
					const double left = std::max(1.0 - (fromX * fromX + fromZ * fromZ) / REACH, 0.0);
					if (left <= 0.0) continue;
					const double weight = left * left * left;
					const Wave wave = WaveOf(fromX * acrossX + fromZ * acrossZ);
					const double slope = -wave.Sine * TURN * weight;
					sum.Height += wave.Cosine * weight;
					sum.X += slope * acrossX;
					sum.Z += slope * acrossZ;
					total += weight;
				}
			return {sum.Height / total, sum.X / total, sum.Z / total};
		}
	}

	float IslandHeight(uint64_t seed, double x, double z) {
		if (!std::isfinite(x) || !std::isfinite(z)) return -1.0f;
		seed = Mix(seed + 0x1d8e4e27c47d124full);
		// Bays and capes: the distance to the middle, pushed about.
		// 1 in the middle, 0 at the shore and below it in the sea.
		const double inland =
			1.0 - Length(x * 0.92, z * 1.08) / RADIUS - Rolling(seed + 1, x, z, 40'000.0, 9) * 0.55;
		if (inland < -0.35) return -0.25f;
		if (inland < 0.0) {
			const double shelf = -0.02 * Step(0.0, 0.03, -inland) - 0.23 * Step(0.02, 0.35, -inland);
			const double bed = 0.01 * Rolling(seed + 2, x, z, 2'400.0, 4) * Step(0.0, 0.05, -inland);
			return float(std::min(shelf + bed, 0.0));
		}

		// Water runs down the big shape's slope, and each smaller set of furrows down
		// the slope with the larger ones in it, so gullies join into valleys.
		constexpr double REACH = 90.0;
		const Massif massif(seed, x, z, inland);
		const double bend = massif.Bend(x, z);
		const double bendX = massif.Bend(x + REACH, z), bendZ = massif.Bend(x, z + REACH);
		double height = massif.At(bend);
		double downX = (massif.At(bendX) - height) / REACH;
		double downZ = (massif.At(bendZ) - height) / REACH;
		// The way down turns round at a crest. Were all furrows to end there, the crest
		// would stay up between its two sides as a wall, thinner than the mesh of far
		// ground can show. A furrow is as deep for a way as for its opposite, so close to
		// a crest the largest set takes the way down of one side for both: it runs over
		// the crest and cuts passes in it.
		const double fall = Massif::Fall(bend) * massif.Range / REACH;
		const double overX = (bendX - bend) * fall, overZ = (bendZ - bend) * fall;
		const double turning = Length(bendX - bend, bendZ - bend) / REACH;
		// Metres to the crest.
		const double away = turning > 0.0 ? std::abs(bend) / turning : 1.0e9;
		const double close = 1.0 - Step(500.0, 1'400.0, away), side = bend < 0.0 ? -1.0 : 1.0;
		double wave = 2'100.0;
		// Each set has a lattice of its own, turned and moved from the last. Lattices
		// that lie on each other show as straight lines across the land.
		double turnX = 0.921, turnZ = 0.3895760259565;
		for (int octave = 0; octave < 6; ++octave, wave *= 0.5) {
			const double wayX = octave > 0 ? downX : Mix(downX * side, overX, close);
			const double wayZ = octave > 0 ? downZ : Mix(downZ * side, overZ, close);
			const double steep = Length(wayX, wayZ);
			if (steep < 1.0e-6) break;
			const Furrow cut = Furrows(
				seed + 7 + uint64_t(octave) * 0xe7037ed1a0b428dbull,
				(x * turnX - z * turnZ) / wave + 0.37 * octave,
				(x * turnZ + z * turnX) / wave + 0.71 * octave,
				(wayX * turnX - wayZ * turnZ) / steep,
				(wayX * turnZ + wayZ * turnX) / steep
			);
			// A wall is cut no deeper than a slope, and nearly level ground hardly at
			// all: which way is down turns quickly there, and furrows that turn with
			// it would stand up as needles. So do the smaller sets close to a crest,
			// for the large one's own slope lies athwart it.
			double deep = wave * 0.105 * steep * steep / (0.12 + steep * steep);
			if (octave > 0) deep *= Step(0.0, 0.3, away / wave);
			height += cut.Height * deep;
			downX += (cut.X * turnX + cut.Z * turnZ) * deep / wave;
			downZ += (cut.Z * turnX - cut.X * turnZ) * deep / wave;
			// By about 37 degrees, which brings no two of them near each other.
			const double turned = turnX * 0.8 - turnZ * 0.6;
			turnZ = turnX * 0.6 + turnZ * 0.8;
			turnX = turned;
		}
		const double steep = Length(downX, downZ);
		height += Rolling(seed + 9, x, z, 170.0, 6) * (1.5 + 16.0 * std::min(steep, 1.0));
		// Down to the water over a beach.
		const double shore = Step(0.0, 0.02, inland);
		height = height * shore + 3.0 * Step(0.0, 0.002, inland) * (1.0 - shore);
		return float(std::clamp(std::max(height, 0.4 * Step(0.0, 0.001, inland)) / TOP, 0.0, 1.0));
	}
}
