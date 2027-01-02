#include "FarClearings.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace engine::vegetation {
	namespace {
		using core::Vector3;

		// Metres of ground round a felled tree that it had to itself.
		constexpr float OWN_GROUND = 5.0f;
		// The widest piece of land that is looked at in one go, and the squares it is told by, in metres.
		constexpr float PIECE = 256.0f, SQUARE = 4.0f;
		constexpr int ACROSS = int((PIECE + 4.0f * CLEARED_SEEN) / SQUARE) + 1;
		// How many places one piece makes at most.
		constexpr int MOST = 16;

		void Place(const Vector3 &middle, float radius, std::vector<scene::ClearedPlace> &out) {
			if (radius >= CLEARED_SEEN)
				out.push_back({{double(middle.X), double(middle.Y), double(middle.Z)}, radius});
		}

		// The widest rounds that fit into the land which so many trees leave open.
		void
		Fit(std::span<const VegetationClearing> trees,
			const Vector3 &middle,
			const Vector3 &up,
			std::vector<scene::ClearedPlace> &out) {
			const Vector3 aside =
				std::abs(up.Y) < 0.9f ? Vector3{0.0f, 1.0f, 0.0f} : Vector3{1.0f, 0.0f, 0.0f};
			const Vector3 right = up.Cross(aside).Unit(), on = right.Cross(up);
			const auto at = [](int square) { return (float(square) - float(ACROSS / 2)) * SQUARE; };
			const auto index = [](int x, int y) { return size_t(y) * size_t(ACROSS) + size_t(x); };
			// Of each square: metres to the nearest one that is not open, and how high over `middle` it lies.
			std::vector<float> room(size_t(ACROSS) * ACROSS, 0.0f), height(room.size(), 0.0f);
			for (const VegetationClearing &tree : trees) {
				const Vector3 off = tree.Centre - middle;
				const float reach = tree.Radius + OWN_GROUND, x = off.Dot(right), y = off.Dot(on);
				const auto from = [&](float place) {
					return std::clamp(int(std::floor((place - reach) / SQUARE)) + ACROSS / 2, 1, ACROSS - 2);
				};
				const auto to = [&](float place) {
					return std::clamp(int(std::ceil((place + reach) / SQUARE)) + ACROSS / 2, 1, ACROSS - 2);
				};
				for (int row = from(y); row <= to(y); ++row)
					for (int column = from(x); column <= to(x); ++column)
						if (std::hypot(at(column) - x, at(row) - y) <= reach) {
							room[index(column, row)] = 1.0e6f;
							height[index(column, row)] = off.Dot(up);
						}
			}
			// Once down and once up again, each from the neighbours that are known by then.
			const auto near = [&](int x, int y, int step) {
				float &own = room[index(x, y)];
				if (own <= 0.0f) return;
				own = std::min(
					{own,
					 room[index(x - step, y)] + SQUARE,
					 room[index(x, y - step)] + SQUARE,
					 room[index(x - step, y - step)] + SQUARE * 1.4142f,
					 room[index(x + step, y - step)] + SQUARE * 1.4142f}
				);
			};
			for (int y = 1; y < ACROSS - 1; ++y)
				for (int x = 1; x < ACROSS - 1; ++x)
					near(x, y, 1);
			for (int y = ACROSS - 2; y > 0; --y)
				for (int x = ACROSS - 2; x > 0; --x)
					near(x, y, -1);
			for (int place = 0; place < MOST; ++place) {
				const size_t widest = size_t(std::ranges::max_element(room) - room.begin());
				// The edge lies between two squares, and past the last trees some of it is their own ground.
				const float radius = room[widest] - SQUARE;
				if (radius < CLEARED_SEEN) break;
				const int column = int(widest % size_t(ACROSS)), row = int(widest / size_t(ACROSS));
				Place(middle + right * at(column) + on * at(row) + up * height[widest], radius, out);
				// The next one starts past this one.
				for (int y = 0; y < ACROSS; ++y)
					for (int x = 0; x < ACROSS; ++x)
						if (std::hypot(at(x) - at(column), at(y) - at(row)) < radius)
							room[index(x, y)] = 0.0f;
			}
		}

		// Cuts what lies far apart into pieces.
		void Gather(
			std::span<VegetationClearing> trees,
			const std::function<Vector3(const Vector3 &)> &upAt,
			std::vector<scene::ClearedPlace> &out
		) {
			if (trees.size() < 2) return;
			Vector3 low = trees[0].Centre, high = low;
			for (const VegetationClearing &tree : trees) {
				low = {
					std::min(low.X, tree.Centre.X),
					std::min(low.Y, tree.Centre.Y),
					std::min(low.Z, tree.Centre.Z)
				};
				high = {
					std::max(high.X, tree.Centre.X),
					std::max(high.Y, tree.Centre.Y),
					std::max(high.Z, tree.Centre.Z)
				};
			}
			const Vector3 middle = (low + high) * 0.5f, wide = high - low;
			if (wide.Magnitude() <= PIECE) return Fit(trees, middle, upAt(middle), out);
			const float longest = std::max({wide.X, wide.Y, wide.Z});
			const auto along = [&](const VegetationClearing &tree) {
				return longest == wide.X ? tree.Centre.X : longest == wide.Y ? tree.Centre.Y : tree.Centre.Z;
			};
			const float half = longest == wide.X ? middle.X : longest == wide.Y ? middle.Y : middle.Z;
			const auto rest = std::ranges::partition(trees, [&](const VegetationClearing &tree) {
				return along(tree) < half;
			});
			Gather({trees.begin(), rest.begin()}, upAt, out);
			Gather({rest.begin(), trees.end()}, upAt, out);
		}
	}

	void AppendClearedPlaces(
		std::span<const VegetationClearing> clearings,
		const std::function<Vector3(const Vector3 &)> &upAt,
		std::vector<scene::ClearedPlace> &out
	) {
		std::vector<VegetationClearing> trees;
		for (const VegetationClearing &clearing : clearings)
			if (clearing.Radius >= CLEARED_SEEN)
				Place(clearing.Centre, clearing.Radius, out);
			else
				trees.push_back(clearing);
		Gather(trees, upAt, out);
	}
}
