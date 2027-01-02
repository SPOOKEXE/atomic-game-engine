// Every machine must come to the same bits, or a stream would run elsewhere on the
// server than on a client. So this file uses `+ - * /`, `floor` and the square root
// alone, and `CMakeLists.txt` keeps the compiler from fusing its products.

#include "IslandGround.hpp"

#include "GroundNoise.hpp"

#include <algorithm>
#include <cmath>

namespace engine::scene::detail {
	namespace {
		// Metres from the middle to the shore, before bays and capes.
		constexpr double RADIUS = 62'000.0;
		// Metres the generator is made for; see `IslandHeight`.
		constexpr double TOP = 2'400.0;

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
