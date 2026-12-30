#pragma once

// The ground of a body that was never washed or blown over: craters of every size, old ones worn
// and broken by young ones, plains where lava filled the lowest land, and rays of bright dust.
//
// A size of crater is a lattice of cells in space, twice as fine for each next one. A cell holds a
// place or none, and a crater lies where that is near the ground. One reaches half a cell at the
// most, so eight cells are asked for each size and the ground has no faces and no poles.
//
// Only for files that `CMakeLists.txt` compiles without fusing products: see `PlanetNoise.hpp`.
//
// @tier L7 · shared

#include "PlanetNoise.hpp"

#include <engine/scene/planets/Planets.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace engine::scene::detail {
	namespace {
		// What the craters of a body are made from.
		struct CraterNumbers {
			uint64_t Seed = 0;
			// Metres.
			double Radius = 0.0, Relief = 0.0;
			// How much of it there is, 0 to 1.
			double Much = 0.0;

			// 0 for a rock whose own pull shapes nothing, 1 for a moon.
			double Heavy() const {
				return Step(double(PLANET_HEAVY), 90'000.0, Radius);
			}
		};
		struct CrateredGround {
			// Metres over the zero height.
			double Height = 0.0;
			// How much of it is dark lava and how much bright dust, 0 to 1 each.
			double Dark = 0.0, Bright = 0.0;
		};

		// The widest cells, as a share of the radius, and the finest ones in metres.
		constexpr double CRATER_WIDEST = 1.0, CRATER_FINEST = 10.0, CRATER_FINER = 0.5;
		// Craters with rays are few and lie in lattices of their own, for dust flies ten times as far
		// as a rim reaches: how many of those there are, and before which size each is dug.
		constexpr int RAYED = 3;
		constexpr std::array<int, RAYED> RAYED_BEFORE{3, 4, 5};

		struct Crater {
			// Metres.
			double Radius = 0.0;
			// The place from its middle along the ground, in `Radius`, before its rim is bent.
			double Away = 0.0;
			// 0 was dug today, 1 is as old as the body.
			double Age = 0.0;
			// How far the dust flies, in `Radius`.
			double Reach = 0.0;
			// The way from its middle to the place, of length one, and a number of its own.
			std::array<double, 3> Way{};
			uint64_t Own = 0;
		};

		// What of the craters of one lattice reaches a place, the oldest first.
		struct CratersHere {
			std::array<Crater, 8> Found{};
			size_t Count = 0;

			void Add(const Crater &crater) {
				size_t at = Count++;
				for (; at > 0 && Found[at - 1].Age < crater.Age; --at)
					Found[at] = Found[at - 1];
				Found[at] = crater;
			}
		};

		// @param at    Metres from the middle, on the zero height.
		// @param wide  Metres of a cell.
		// @param share Of the cells, how many hold a crater.
		// @param small How large a crater is for how far it reaches, and the oldest there is.
		[[maybe_unused]] CratersHere CratersOf(
			const CraterNumbers &body,
			uint64_t seed,
			const std::array<double, 3> &at,
			double wide,
			double share,
			double small,
			double oldest
		) {
			CratersHere here;
			const double by = 1.0 / wide, half = 0.5 * wide;
			std::array<int64_t, 3> low;
			for (size_t axis = 0; axis < 3; ++axis)
				low[axis] = int64_t(Floor(at[axis] * by - 0.5));
			for (int corner = 0; corner < 8; ++corner) {
				const std::array<int64_t, 3> cell{
					low[0] + (corner & 1), low[1] + (corner >> 1 & 1), low[2] + (corner >> 2)
				};
				const uint64_t hash = Hash(seed, cell[0], cell[1], cell[2]);
				std::array<double, 3> middle{}, from{};
				double square = 0.0, away = 0.0;
				for (size_t axis = 0; axis < 3; ++axis) {
					middle[axis] = (double(cell[axis]) + 0.5 + 0.5 * Part(hash, int(axis) * 21)) * wide;
					from[axis] = at[axis] - middle[axis];
					square += middle[axis] * middle[axis];
					away += from[axis] * from[axis];
				}
				if (away >= half * half) continue;
				// Its middle is lifted or sunk to the ground, and reaches less far for it.
				const double off = std::sqrt(square) - body.Radius;
				const double reach = half * half - off * off, along = std::max(away - off * off, 0.0);
				if (reach < 0.02 * wide * wide || along >= reach) continue;
				const uint64_t own = Mix(hash);
				if (0.5 + 0.5 * Part(own, 0) >= share) continue;
				const double far = std::sqrt(reach), radius = far * small * (0.8 + 0.2 * Part(own, 20));
				const double metres = std::sqrt(along), one = 1.0 / std::max(std::sqrt(away), 1.0e-6);
				// Most are old.
				const double age = std::sqrt(0.5 + 0.5 * Part(own, 40)) * oldest;
				here.Add(
					{radius,
					 metres / radius,
					 age,
					 far / radius,
					 {from[0] * one, from[1] * one, from[2] * one},
					 Mix(own + 1)}
				);
			}
			return here;
		}

		// How a crater changes the ground at a place.
		struct CraterMark {
			// Metres it adds, and how much of older ground it takes away or buries, 0 to 1.
			double Height = 0.0, Clears = 0.0;
		};
		[[maybe_unused]] CraterMark MarkOf(const CraterNumbers &body, const Crater &crater) {
			// No crater reaches less far than 1.66 of its radii, and past that nobody asks for it.
			if (crater.Away >= 1.65) return {};
			// No rim is a circle: two and three bulges, by the way from the middle.
			const auto lean = [&](int from) {
				return crater.Way[0] * Part(crater.Own, from) + crater.Way[1] * Part(crater.Own, from + 7) +
					   crater.Way[2] * Part(crater.Own, from + 14);
			};
			const double one = lean(0), two = lean(11), three = lean(22), four = lean(29);
			const double x = crater.Away * (1.0 + 0.16 * one * two + 0.2 * two * three * four);

			// A small one is a bowl a fifth as deep as it is wide. A large one is shallower for its size:
			// its floor is flat, its wall has slid and its middle has sprung back.
			const double bowl = 0.38 * crater.Radius,
						 much = bowl / std::max(0.55 * body.Relief, 1.0) * body.Heavy();
			const double flat = Step(0.3, 1.5, much);
			const double depth = bowl / (1.0 + much) * (1.0 - 0.62 * crater.Age);
			const double rim = depth * (0.24 - 0.12 * crater.Age);
			const double wall = std::max(x - 0.55, 0.0) / 0.45;
			const double slid = wall + 0.022 * Round(2.0 * wall + 0.5 * one) * (1.0 - Step(0.85, 1.0, wall));
			const double inside = -depth + (depth + rim) * Mix(x * x, slid * slid, flat);
			const double near = std::max(x, 0.4);
			const double outside = rim / (near * near * near);
			// The crest is sharp on a young one and round on an old one.
			const double round = depth * (0.05 + 0.4 * crater.Age), between = inside - outside;
			double height = 0.5 * (inside + outside - std::sqrt(between * between + round * round));
			const double hill = std::max(1.0 - x * x / 0.05, 0.0);
			height += flat * depth * 0.38 * hill * hill * (1.0 - 0.6 * crater.Age);
			return {height * (1.0 - Step(1.15, 1.65, crater.Away)), 1.0 - Step(0.85, 1.5, crater.Away)};
		}

		// The dust round a young crater: a bright apron, and streaks that run straight out of it.
		[[maybe_unused]] double DustOf(const Crater &crater) {
			const double apron = 1.0 - Step(0.9, 2.8, crater.Away);
			const double far = std::min(crater.Away / crater.Reach, 1.0);
			const auto streaks = [&](uint64_t own, double many) {
				return Noise(own, crater.Way[0] * many, crater.Way[1] * many, crater.Way[2] * many);
			};
			const double wide = Step(0.05, 0.45, streaks(crater.Own, 4.5));
			const double thin = Step(0.05, 0.4, streaks(crater.Own + 1, 13.0));
			// They break up into patches as they go.
			const double fades = (1.0 - far) * (1.0 - far);
			return std::max(apron, fades * (0.85 * wide + 0.5 * thin * (0.4 + 0.6 * wide)));
		}

		// The ground of a cratered body.
		//
		// @param way   Of length one.
		// @param cell  Metres: what is much finer is left out.
		// @param looks Whether to find its colours, which cost as much again.
		[[maybe_unused]] CrateredGround
		CrateredAt(const CraterNumbers &body, const std::array<double, 3> &way, double cell, bool looks) {
			const std::array<double, 3> at{way[0] * body.Radius, way[1] * body.Radius, way[2] * body.Radius};
			CrateredGround ground;
			const double relief = body.Relief;

			// The body itself, a lump if it is small. Dust has smoothed what is finer.
			{
				constexpr double WAVES = 1.35, FINER = 2.6;
				const double heavy = body.Heavy();
				std::array<double, 3> place{way[0] * WAVES, way[1] * WAVES, way[2] * WAVES};
				double height = Mix(1.35, 0.72, heavy) * relief, wave = body.Radius / WAVES;
				for (uint64_t octave = 0; octave < 20 && wave > 4.0 && height > 0.03 * cell; ++octave) {
					ground.Height +=
						height *
						Noise(body.Seed + 1 + octave * 0xe7037ed1a0b428dbull, place[0], place[1], place[2]);
					height *= octave == 0 ? Mix(0.2, 0.36, heavy) : Mix(0.3, 0.37, heavy), wave /= FINER;
					place = {
						(place[1] * 0.8 + place[2] * 0.6) * -FINER,
						(place[0] * 0.8 + place[1] * 0.36 - place[2] * 0.48) * FINER,
						(place[0] * 0.6 - place[1] * 0.48 + place[2] * 0.64) * FINER,
					};
				}
			}

			// How old the ground is that lies open at the place: only what is younger still shows on it.
			double open = 1.2;
			const auto dig = [&](const CratersHere &here) {
				double height = 0.0, since = open;
				for (size_t index = 0; index < here.Count; ++index) {
					const Crater &crater = here.Found[index];
					const double shows = Step(-0.1, 0.1, since - crater.Age);
					if (shows <= 0.0) continue;
					const CraterMark mark = MarkOf(body, crater);
					height = height * (1.0 - 0.85 * mark.Clears * shows) + mark.Height * shows;
					open = Mix(open, std::min(open, crater.Age + 0.12), mark.Clears * shows);
				}
				ground.Height += height;
			};

			double wide = CRATER_WIDEST * body.Radius;
			for (int size = 0; wide > CRATER_FINEST && (looks ? size < 7 : wide > 0.5 * cell);
				 ++size, wide *= CRATER_FINER) {
				if (size == 2) {
					// Lava came up where the land was lowest, in some parts of a large body. Young ground is
					// all it left there, and the rims that stood over it.
					const double large = body.Heavy();
					if (large > 0.0) {
						const double part = Step(
							0.0, 0.3, Noise(body.Seed + 7, way[0] * 1.1 + 5.0, way[1] * 1.1, way[2] * 1.1)
						);
						const double level = Mix(-1.2, 0.1, part) * relief, over = ground.Height - level;
						const double round = 0.05 * relief;
						const double lava = (1.0 - Step(-round, round, over)) * large;
						ground.Height += 0.5 * (std::sqrt(over * over + round * round) - over) * large;
						ground.Dark = lava;
						// It buried what lay just over it too: old craters that ended at its shore would end
						// in cliffs.
						open = Mix(open, 0.5, (1.0 - Step(0.0, 0.35 * relief, over)) * large);
					}
				}
				for (int rayed = 0; rayed < RAYED; ++rayed) {
					if (RAYED_BEFORE[size_t(rayed)] != size) continue;
					const std::array<double, RAYED> wides{1.1, 0.62, 0.35};
					const CratersHere here = CratersOf(
						body,
						body.Seed + 101 + uint64_t(rayed),
						at,
						wides[size_t(rayed)] * body.Radius,
						0.3 * body.Much,
						0.085,
						0.06
					);
					dig(here);
					if (!looks || body.Heavy() <= 0.0) continue;
					for (size_t index = 0; index < here.Count; ++index)
						ground.Bright = std::max(ground.Bright, DustOf(here.Found[index]));
				}
				const CratersHere here = CratersOf(
					body,
					body.Seed + 201 + uint64_t(size) * 0x8ebc6af09c88c6e3ull,
					at,
					wide,
					0.95 * body.Much,
					0.6,
					1.0
				);
				dig(here);
				if (!looks || size < 2) continue;
				// Those of the last age are still pale round the rim.
				for (size_t index = 0; index < here.Count; ++index)
					if (const Crater &crater = here.Found[index]; crater.Age < 0.16)
						ground.Bright = std::max(
							ground.Bright,
							(1.0 - Step(0.05, 0.16, crater.Age)) * (1.0 - Step(0.7, 1.6, crater.Away)) * 0.6
						);
			}
			return ground;
		}
	}
}
