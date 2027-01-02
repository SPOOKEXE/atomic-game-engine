#include "raytrace/RayHaze.hpp"

#include <engine/scene/foliage/FoliageField.hpp>

#include <glm/common.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace engine::render {
	namespace {
		// The part of a shared box's ground that each of its boxes covers. Less would thin
		// the plants of one side out over the other.
		constexpr float SAME_GROUND = 0.5f;
		// Set in the last word of a shared box's key, which counts batches otherwise.
		constexpr uint64_t SHARED = uint64_t(1) << 63;

		float GroundOf(const glm::vec3 &low, const glm::vec3 &high) {
			return std::max(high.x - low.x, 0.01f) * std::max(high.z - low.z, 0.01f);
		}

		// Sums of a shared box, each weighed by leaf.
		struct SharedHaze {
			PlantHaze Box;
			float Middle = 0.0f, Passes = 0.0f, Hides = 0.0f;
			glm::vec3 Colour{0.0f};

			void Take(const PlantHaze &plants) {
				const float shade = plants.Shade;
				Box.Low = glm::min(Box.Low, plants.Low);
				Box.High = glm::max(Box.High, plants.High);
				Box.Shade += shade;
				Middle += shade * 0.5f * (plants.Bottom + plants.Top);
				Passes += shade * plants.Passes;
				Hides += shade * plants.Hides;
				// A leaf sends its colour out of both sides.
				Colour += plants.Colour * (shade * (1.0f + plants.Passes));
			}
			PlantHaze Done() const {
				PlantHaze box = Box;
				const float over = 1.0f / box.Shade;
				// An even box from the ground whose middle is that of all the leaf.
				box.Bottom = 0.0f;
				box.Top = std::max(2.0f * Middle * over, 0.01f);
				box.Passes = Passes * over;
				box.Hides = Hides * over;
				box.Colour = Colour * (over / (1.0f + box.Passes));
				return box;
			}
		};
	}

	float PlantHaze::Density() const {
		const float high = std::max(High.y + Top - Low.y - Bottom, 0.01f);
		return Shade / (GroundOf(Low, High) * high);
	}

	std::vector<PlantHaze> MergeLowPlants(const std::vector<PlantHaze> &plants) {
		// By field, square and whether it casts. A batch as wide as several squares has them
		// for its square.
		using Square = std::tuple<uint64_t, int32_t, int64_t, int64_t, bool>;
		std::map<Square, std::vector<const PlantHaze *>> squares;
		std::vector<PlantHaze> made;
		for (const PlantHaze &one : plants) {
			if (!one.Short) {
				made.push_back(one);
				continue;
			}
			const float wide = std::max({one.High.x - one.Low.x, one.High.z - one.Low.z, 0.01f});
			// The leaves of a full tile reach a little past it.
			const int32_t size =
				std::max(int32_t(std::ceil(std::log2(wide / (scene::FOLIAGE_TILE_METRES * 1.25f)))), 0);
			const float side = std::ldexp(scene::FOLIAGE_TILE_METRES, size);
			squares[{one.Key[0],
					 size,
					 int64_t(std::floor((one.Low.x + one.High.x) * 0.5f / side)),
					 int64_t(std::floor((one.Low.z + one.High.z) * 0.5f / side)),
					 one.Casts}]
				.push_back(&one);
		}
		for (auto &[square, members] : squares) {
			// The widest first, so that a box hardly grows by what joins it.
			std::ranges::stable_sort(members, [](const PlantHaze *a, const PlantHaze *b) {
				return GroundOf(a->Low, a->High) > GroundOf(b->Low, b->High);
			});
			std::vector<SharedHaze> boxes;
			for (const PlantHaze *one : members) {
				const float ground = GroundOf(one->Low, one->High);
				const auto fits = std::ranges::find_if(boxes, [&](const SharedHaze &box) {
					return ground >=
						   SAME_GROUND *
							   GroundOf(glm::min(box.Box.Low, one->Low), glm::max(box.Box.High, one->High));
				});
				const bool opens = fits == boxes.end();
				SharedHaze &box = opens ? boxes.emplace_back() : *fits;
				if (opens) {
					box.Box.Low = one->Low;
					box.Box.High = one->High;
					box.Box.Casts = one->Casts;
					box.Box.Short = true;
				}
				box.Take(*one);
			}
			const auto &[field, size, x, z, casts] = square;
			for (size_t index = 0; index < boxes.size(); ++index) {
				made.push_back(boxes[index].Done());
				made.back().Key = {
					field,
					uint64_t(x),
					uint64_t(z),
					SHARED | uint64_t(casts) << 62 | uint64_t(uint32_t(size) & 63u) << 32 | index
				};
			}
		}
		return made;
	}
}
