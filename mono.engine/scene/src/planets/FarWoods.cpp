// See `engine/scene/planets/FarWoods.hpp`. One of the files `CMakeLists.txt` compiles without
// fusing products.

#include <engine/core/math/Noise.hpp>
#include <engine/scene/planets/FarWoods.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	namespace {
		// What `WoodNoise` is below on a tenth of all places, on two tenths and so on. Measured, and
		// the same for both of its scales.
		constexpr std::array<double, 11> TENTHS{
			0.16, 0.295, 0.3624, 0.413, 0.457, 0.5, 0.543, 0.587, 0.6376, 0.705, 0.84
		};
		// The edges at which a rim twice `RIM` wide leaves no wood, a tenth of it and so on. Measured too.
		constexpr double RIM = 0.07;
		constexpr std::array<double, 11> EDGES{
			0.1809, 0.2895, 0.3587, 0.4112, 0.457, 0.5001, 0.5431, 0.5885, 0.6403, 0.7093, 0.8193
		};
		// How far to both sides of the middle of the noise groups of trees go from none to all.
		constexpr double GROUPS = 0.14;
		// Metres that the pattern of groups is moved by, or they would follow the copses.
		constexpr double ASIDE = 4096.0;
		// The same of thickets, and how far theirs go.
		constexpr double THICKET_ASIDE = 9216.0, THICKET = 0.06;
		// The same of groves. They are the cubes of a lattice of so many metres, bent by up to `GROVE_BENDS`.
		constexpr double GROVE_ASIDE = 14'336.0, GROVE = 128.0, GROVE_BENDS = 64.0;
		constexpr double REPEAT = 65'536.0;
		// What is read this much smaller repeats as much later.
		constexpr double WIDER = 8.0;

		// `TerrainHash` and `TerrainNoise` of `terrain-weights.glsl`, in doubles.
		//@{
		uint32_t HashOf(int32_t x, int32_t y) {
			uint32_t n = uint32_t(x) * 1597334677u ^ uint32_t(y) * 3812015801u;
			n = (n ^ (n >> 15)) * 2246822519u;
			return n ^ (n >> 13);
		}
		double HashAt(int32_t x, int32_t y) {
			return double(HashOf(x, y) & 0xFFFFu) / 65535.0;
		}
		double Between(double a, double b, double part) {
			return a + (b - a) * part;
		}
		double NoiseAt(const PlanetPlace &place, double metres) {
			const int32_t mask = int32_t(REPEAT / metres) - 1;
			std::array<int32_t, 3> low;
			std::array<double, 3> part;
			for (size_t axis = 0; axis < 3; ++axis) {
				const double at = place[axis] / metres, whole = std::floor(at), rest = at - whole;
				low[axis] = int32_t(int64_t(whole) & mask);
				part[axis] = rest * rest * (3.0 - 2.0 * rest);
			}
			std::array<double, 2> levels;
			for (int32_t over = 0; over < 2; ++over) {
				const int32_t level = (low[2] + over) & mask;
				const int32_t x = level * 7919, y = level * 104729;
				const int32_t x0 = low[0] + x, x1 = ((low[0] + 1) & mask) + x;
				const int32_t y0 = low[1] + y, y1 = ((low[1] + 1) & mask) + y;
				levels[size_t(over)] = Between(
					Between(HashAt(x0, y0), HashAt(x1, y0), part[0]),
					Between(HashAt(x0, y1), HashAt(x1, y1), part[0]),
					part[1]
				);
			}
			return std::clamp(0.5 + 1.15 * (Between(levels[0], levels[1], part[2]) - 0.5), 0.0, 1.0);
		}
		//@}

		// `WoodBend` of `terrain-woods.glsl`: three noises at once, from -0.5 to 0.5.
		PlanetPlace BendAt(const PlanetPlace &place, double metres) {
			const int32_t mask = int32_t(REPEAT / metres) - 1;
			std::array<int32_t, 3> low;
			std::array<double, 3> part;
			for (size_t axis = 0; axis < 3; ++axis) {
				const double at = place[axis] / metres, whole = std::floor(at), rest = at - whole;
				low[axis] = int32_t(int64_t(whole) & mask);
				part[axis] = rest * rest * (3.0 - 2.0 * rest);
			}
			PlanetPlace bend{-0.5, -0.5, -0.5};
			for (int32_t corner = 0; corner < 8; ++corner) {
				const std::array<int32_t, 3> over{corner & 1, corner >> 1 & 1, corner >> 2};
				double weight = 1.0;
				for (size_t axis = 0; axis < 3; ++axis)
					weight *= over[axis] == 1 ? part[axis] : 1.0 - part[axis];
				const int32_t level = (low[2] + over[2]) & mask;
				const uint32_t n = HashOf(
					((low[0] + over[0]) & mask) + level * 7919, ((low[1] + over[1]) & mask) + level * 104729
				);
				for (size_t axis = 0; axis < 3; ++axis)
					bend[axis] += weight * double(n >> (10 * axis) & 1023u) / 1023.0;
			}
			return bend;
		}

		// The share of all places where the noise is lower.
		double ShareUnder(double noise) {
			for (size_t tenth = 1; tenth < TENTHS.size(); ++tenth)
				if (noise < TENTHS[tenth])
					return std::max(
						(double(tenth) - 1.0 +
						 (noise - TENTHS[tenth - 1]) / (TENTHS[tenth] - TENTHS[tenth - 1])) *
							0.1,
						0.0
					);
			return 1.0;
		}
		double Smooth(double low, double high, double at) {
			const double in = std::clamp((at - low) / (high - low), 0.0, 1.0);
			return in * in * (3.0 - 2.0 * in);
		}
		double EdgeOf(double share) {
			const double tenth = std::clamp(share, 0.0, 1.0) * 10.0;
			const size_t below = std::min(size_t(tenth), size_t(9));
			return Between(EDGES[below], EDGES[below + 1], tenth - double(below));
		}
	}

	WoodShift WoodShiftOf(uint64_t seed) {
		const uint64_t mixed = core::math::noise::Mix(seed ^ 0x434f50534553ull);
		return {int32_t(mixed & 0xFFFF), int32_t(mixed >> 16 & 0xFFFF), int32_t(mixed >> 32 & 0xFFFF)};
	}

	float WoodedAt(float part, const PlanetPlace &foot, const WoodShift &shift) {
		if (part >= 0.999f) return 1.0f;
		if (part <= 0.001f) return 0.0f;
		PlanetPlace place{}, wide{};
		for (size_t axis = 0; axis < 3; ++axis) {
			place[axis] = foot[axis] + double(shift[axis]);
			wide[axis] = place[axis] / WIDER;
		}
		const double tract =
			ShareUnder(NoiseAt(wide, 16384.0 / WIDER) * 0.65 + NoiseAt(place, 2048.0) * 0.35);
		// Where copses are few there are more here and less there. A land of forests has its open places
		// together, with a rim of copses. Either is on average what was asked for.
		const double own = double(part), open = 1.0 - own;
		const double few = own + (2.0 * tract - 1.0) * std::min(own, open);
		const double glades = std::clamp(tract / open - 0.5, 0.0, 1.0);
		const double here = Between(few, glades, std::clamp(own * 2.5 - 0.75, 0.0, 1.0));
		const double edge = EdgeOf(1.0 - here);
		const double noise = NoiseAt(place, 64.0) * 0.65 + NoiseAt(place, 32.0) * 0.35;
		return float(Smooth(edge - RIM, edge + RIM, noise));
	}

	float GroupedAt(float cover, const PlanetPlace &foot, const WoodShift &shift) {
		const double room = 1.0 - Smooth(0.35, 0.55, double(cover));
		if (room <= 0.0) return 1.0f;
		PlanetPlace place{};
		for (size_t axis = 0; axis < 3; ++axis)
			place[axis] = foot[axis] + double(shift[axis]) + ASIDE;
		const double noise = NoiseAt(place, 128.0) * 0.65 + NoiseAt(place, 64.0) * 0.35;
		const double thick = 0.1 + 1.8 * Smooth(0.5 - GROUPS, 0.5 + GROUPS, noise);
		return float(1.0 + (thick - 1.0) * room);
	}

	float ThicketAt(const PlanetPlace &foot, const WoodShift &shift) {
		PlanetPlace place{};
		for (size_t axis = 0; axis < 3; ++axis)
			place[axis] = foot[axis] + double(shift[axis]) + THICKET_ASIDE;
		const double noise = NoiseAt(place, 64.0) * 0.6 + NoiseAt(place, 16.0) * 0.4;
		return float(Smooth(0.5 - THICKET, 0.5 + THICKET, noise));
	}

	float GroveAt(const PlanetPlace &foot, const WoodShift &shift) {
		PlanetPlace place{};
		for (size_t axis = 0; axis < 3; ++axis)
			place[axis] = foot[axis] + double(shift[axis]) + GROVE_ASIDE;
		// Each has a number of its own, so that none lies as a ring round another.
		const PlanetPlace bend = BendAt(place, GROVE_BENDS);
		constexpr int32_t MASK = int32_t(REPEAT / GROVE) - 1;
		std::array<int32_t, 3> cube;
		for (size_t axis = 0; axis < 3; ++axis)
			cube[axis] =
				int32_t(int64_t(std::floor((place[axis] + 2.0 * GROVE_BENDS * bend[axis]) / GROVE)) & MASK);
		return float(HashAt(cube[0] + cube[2] * 7919, cube[1] + cube[2] * 104729));
	}

	float GroveShare(float grove, float from, float to) {
		const float low = grove - 0.5f * GROVE_WIDE, high = grove + 0.5f * GROVE_WIDE;
		const auto within = [&](float a, float b) {
			return std::max(std::min(b, high) - std::max(a, low), 0.0f);
		};
		// What reaches past an end of the row is folded back into it.
		const float share = within(from, to) + within(-to, -from) + within(2.0f - to, 2.0f - from);
		return GROVE_STRAYS * (to - from) + (1.0f - GROVE_STRAYS) / GROVE_WIDE * share;
	}
}
