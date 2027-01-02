// Grown plants: the same everywhere, sound geometry, and inside their budgets
// whatever the recipe asks.

#include "../src/PlantGeometry.hpp"

#include <engine/scene/foliage/FoliageSpray.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Growth.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <random>
#include <set>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.vegetation.growth")
TEST_DEPENDS("engine.vegetation.species")

using namespace engine::vegetation;
using engine::core::Vector3;

namespace {
	// The corners of a triangle as far as it covers what lies behind it: a spray has gaps between
	// its leaves, so it counts as a smaller one round the same middle.
	std::array<Vector3, 3> CoveredCorners(const PlantMesh &mesh, size_t index) {
		std::array<Vector3, 3> corners;
		for (size_t corner = 0; corner < 3; ++corner)
			corners[corner] = mesh.Vertices[mesh.Indices[index + corner]].Position;
		const float fill = FillOf(mesh.Vertices[mesh.Indices[index]].Cut);
		if (fill >= 1.0f) return corners;
		const Vector3 middle = (corners[0] + corners[1] + corners[2]) / 3.0f;
		for (Vector3 &corner : corners)
			corner = middle + (corner - middle) * std::sqrt(fill);
		return corners;
	}

	bool Same(const Plant &a, const Plant &b) {
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			const PlantMesh &x = a.Levels[level];
			const PlantMesh &y = b.Levels[level];
			if (x.Indices != y.Indices || x.Vertices.size() != y.Vertices.size()) return false;
			for (size_t index = 0; index < x.Vertices.size(); ++index) {
				const PlantVertex &p = x.Vertices[index];
				const PlantVertex &q = y.Vertices[index];
				if (!(p.Position == q.Position) || !(p.Normal == q.Normal) || p.Colour.R != q.Colour.R ||
					p.Occlusion != q.Occlusion || p.Sway != q.Sway || p.Phase != q.Phase ||
					p.Tissue != q.Tissue || p.Cut != q.Cut)
					return false;
			}
		}
		return true;
	}

	// Half the area of every triangle that is not wood, so a leaf with both faces
	// counts once, without the gaps between the leaves of a spray.
	float LeafArea(const PlantMesh &mesh) {
		float area = 0.0f;
		for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3) {
			const PlantVertex &a = mesh.Vertices[mesh.Indices[index]];
			if (a.Tissue == PlantTissue::Wood) continue;
			const Vector3 u = mesh.Vertices[mesh.Indices[index + 1]].Position - a.Position;
			const Vector3 v = mesh.Vertices[mesh.Indices[index + 2]].Position - a.Position;
			area += u.Cross(v).Magnitude() * 0.5f * FillOf(a.Cut);
		}
		return area;
	}

	// The share of open sky the leaves of a level see, averaged over their area.
	float LeafSky(const PlantMesh &mesh) {
		float area = 0.0f, sky = 0.0f;
		for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3) {
			const PlantVertex &a = mesh.Vertices[mesh.Indices[index]];
			const PlantVertex &b = mesh.Vertices[mesh.Indices[index + 1]];
			const PlantVertex &c = mesh.Vertices[mesh.Indices[index + 2]];
			if (a.Tissue != PlantTissue::Leaf) continue;
			const float share = (b.Position - a.Position).Cross(c.Position - a.Position).Magnitude();
			area += share;
			sky += share * (a.Occlusion + b.Occlusion + c.Occlusion) / 3.0f;
		}
		return sky / area;
	}

	// How far the leaves of a level face up by their shading, averaged over their area.
	float LeafLift(const PlantMesh &mesh) {
		float area = 0.0f, lift = 0.0f;
		for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3) {
			const PlantVertex &a = mesh.Vertices[mesh.Indices[index]];
			const PlantVertex &b = mesh.Vertices[mesh.Indices[index + 1]];
			const PlantVertex &c = mesh.Vertices[mesh.Indices[index + 2]];
			if (a.Tissue != PlantTissue::Leaf) continue;
			const float share = (b.Position - a.Position).Cross(c.Position - a.Position).Magnitude();
			area += share;
			lift += share * (a.Normal.Y + b.Normal.Y + c.Normal.Y) / 3.0f;
		}
		return lift / area;
	}

	// How many pixels of a picture a level covers, seen from the side. Leaves are drawn
	// from both sides, as the engine draws them.
	//
	// @param metre How many pixels a metre is.
	float Cover(const PlantMesh &mesh, float metre) {
		// Four samples a pixel, or thin needles fall between them.
		constexpr int SIDE = 700;
		std::vector<uint8_t> hit(size_t{SIDE} * SIDE);
		const float scale = metre * 2.0f;
		for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3) {
			std::array<float, 3> x{}, y{};
			const std::array<Vector3, 3> corners = CoveredCorners(mesh, index);
			for (size_t corner = 0; corner < 3; ++corner) {
				const Vector3 &at = corners[corner];
				x[corner] = SIDE * 0.5f + at.X * scale;
				y[corner] = 20.0f + at.Y * scale;
			}
			const auto [low, high] = std::ranges::minmax(y);
			for (int row = std::max(0, int(low)); row <= std::min(SIDE - 1, int(high)); ++row) {
				// The row is covered between the two edges it crosses.
				const float middle = float(row) + 0.5f;
				float left = SIDE, right = 0.0f;
				for (size_t corner = 0; corner < 3; ++corner) {
					const size_t next = (corner + 1) % 3;
					if ((y[corner] <= middle) == (y[next] <= middle)) continue;
					const float way = (middle - y[corner]) / (y[next] - y[corner]);
					const float cross = x[corner] + (x[next] - x[corner]) * way;
					left = std::min(left, cross);
					right = std::max(right, cross);
				}
				const int first = std::max(0, int(std::ceil(left - 0.5f)));
				const int count = std::min(SIDE, int(std::ceil(right - 0.5f))) - first;
				if (count > 0) std::fill_n(hit.begin() + row * SIDE + first, count, uint8_t{1});
			}
		}
		return float(std::ranges::count(hit, uint8_t{1})) * 0.25f;
	}

	// The sun a pixel of a level sends to an eye far off at the plant's own height: from its
	// colour, how it faces and what comes through a leaf. Without the crown's own shadow, so a
	// level that hides what lies behind it shows by what is left in view.
	//
	// @param side  From the plant to the eye, level.
	// @param toSun Where the sun stands.
	float SunSeen(const PlantMesh &mesh, float size, const Vector3 &side, const Vector3 &toSun) {
		constexpr int SIDE = 200;
		const Vector3 right{side.Z, 0.0f, -side.X};
		const float scale = SIDE * 0.6f / size;
		std::vector<float> nearest(size_t{SIDE} * SIDE, -1e9f), light(nearest.size());
		for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3) {
			std::array<float, 3> x{}, y{}, z{}, shine{};
			const std::array<Vector3, 3> corners = CoveredCorners(mesh, index);
			for (size_t corner = 0; corner < 3; ++corner) {
				const PlantVertex &vertex = mesh.Vertices[mesh.Indices[index + corner]];
				x[corner] = SIDE * 0.5f + corners[corner].Dot(right) * scale;
				y[corner] = SIDE * 0.2f + corners[corner].Y * scale;
				z[corner] = corners[corner].Dot(side);
				const float faced = vertex.Normal.Dot(toSun);
				const float through = vertex.Tissue == PlantTissue::Wood ? 0.0f : 0.5f;
				const auto &colour = vertex.Colour;
				shine[corner] = (0.2126f * colour.R + 0.7152f * colour.G + 0.0722f * colour.B) *
								std::max(faced, -through * faced);
			}
			const float twice = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
			if (twice == 0.0f) continue;
			const auto [left, last] = std::ranges::minmax(x);
			const auto [low, high] = std::ranges::minmax(y);
			for (int row = std::max(0, int(low)); row <= std::min(SIDE - 1, int(high)); ++row)
				for (int column = std::max(0, int(left)); column <= std::min(SIDE - 1, int(last)); ++column) {
					const float px = float(column) + 0.5f, py = float(row) + 0.5f;
					const float b = ((px - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (py - y[0])) / twice;
					const float c = ((x[1] - x[0]) * (py - y[0]) - (px - x[0]) * (y[1] - y[0])) / twice;
					const float a = 1.0f - b - c;
					if (a < 0.0f || b < 0.0f || c < 0.0f) continue;
					const size_t pixel = size_t(row) * SIDE + size_t(column);
					const float depth = a * z[0] + b * z[1] + c * z[2];
					if (depth <= nearest[pixel]) continue;
					nearest[pixel] = depth;
					light[pixel] = a * shine[0] + b * shine[1] + c * shine[2];
				}
		}
		float sum = 0.0f, count = 0.0f;
		for (size_t pixel = 0; pixel < light.size(); ++pixel)
			if (nearest[pixel] > -1e8f) sum += light[pixel], ++count;
		return sum / std::max(count, 1.0f);
	}

	void CheckSound(const Plant &plant) {
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			const PlantMesh &mesh = plant.Levels[level];
			INFO("level " << level);
			CHECK(mesh.Triangles() <= PLANT_TRIANGLES[level]);
			CHECK(mesh.Triangles() > 0);
			CHECK(mesh.Indices.size() % 3 == 0);
			size_t bad = 0;
			for (const uint32_t index : mesh.Indices)
				bad += index >= mesh.Vertices.size() ? 1 : 0;
			for (const PlantVertex &vertex : mesh.Vertices) {
				const Vector3 &p = vertex.Position;
				const bool finite =
					std::isfinite(p.X + p.Y + p.Z) && std::isfinite(vertex.UV.X + vertex.UV.Y);
				const float length = vertex.Normal.Magnitude();
				const auto share = [](float value) { return value >= 0.0f && value <= 1.0f; };
				const bool sound = finite && std::abs(length - 1.0f) < 0.01f && share(vertex.Occlusion) &&
								   share(vertex.Sway) && share(vertex.Flutter) && share(vertex.Phase) &&
								   share(vertex.Colour.R) && share(vertex.Colour.G) && share(vertex.Colour.B);
				bad += sound ? 0 : 1;
			}
			CHECK(bad == 0);
		}
	}
}

TEST_CASE("every species grows sound geometry inside its budgets", "[vegetation][growth]") {
	for (const SpeciesRecipe &recipe : BuiltInSpecies())
		for (const float age : {0.0f, 0.5f, 1.0f}) {
			INFO(recipe.Name << " at " << age);
			const Plant plant = GrowPlant(recipe, {.Seed = 11, .Age = age});
			CheckSound(plant);
			// It stands on the ground and is about as tall as it says.
			CHECK(plant.Minimum.Y <= 0.05f);
			CHECK(plant.Minimum.Y >= -recipe.Height * 0.3f - 0.2f);
			if (age == 1.0f) CHECK(plant.Maximum.Y <= recipe.Height * 2.0f + 0.3f);
			// Coarser levels keep the crown as full as it was.
			const float area = LeafArea(plant.Levels[0]);
			if (age == 1.0f && recipe.Layer == Stratum::Canopy && area > 1.0f) {
				CHECK(LeafArea(plant.Levels[1]) > area * 0.5f);
				CHECK(LeafArea(plant.Levels[2]) > area * 0.2f);
			}
		}
}

// A crown that suddenly covers more is seen from across a valley. A broad sheet for each
// spray of needles made a spruce cover half as much again and look like ivy, and so did a
// strip for each frond of a fern. A meadow that suddenly covers less has a ring around the
// eye where it turns bald, as when a blade of one step was as narrow as one of two.
//
// A young palm is near the lower limit from level one to two, and not for a thin level two:
// level one covers as much as the finest mesh, and level two 77 % of that.
TEST_CASE("a plant covers as much where its coarser level takes over", "[vegetation][growth]") {
	// The pixels a plant is high where levels two and three start: 1028 is the lens of a
	// picture 1440 lines high at 70 degrees, the rest is `WOODY_LEVELS`. Plants on the
	// ground change at a distance whatever their size, so theirs are the pixels of a metre.
	// Bushes and ferns change at the further of the two.
	constexpr std::array<float, 2> HIGH{1028.0f / 3.5f, 1028.0f / 9.0f};
	constexpr std::array<float, 2> METRE{1028.0f / 20.0f, 1028.0f / 38.0f};
	for (const SpeciesRecipe &recipe : BuiltInSpecies()) {
		const bool ground = recipe.Layer == Stratum::Ground;
		if (!ground && (recipe.Leaf == LeafShape::None || recipe.Form > PlantForm::Fern)) continue;
		// Each age for itself: a young plant that thins is not made good by a grown one.
		for (const float age : {0.54f, 1.0f}) {
			std::array<float, 2> fine{}, coarse{};
			for (const uint64_t seed : {11, 12, 13, 14}) {
				const Plant plant = GrowPlant(recipe, {.Seed = seed, .Age = age});
				const Vector3 side = plant.Maximum - plant.Minimum;
				for (size_t step = 0; step < HIGH.size(); ++step) {
					const float metre = std::min(
						ground ? METRE[step] : HIGH[step] / std::max({side.X, side.Y, side.Z}),
						recipe.Layer == Stratum::Canopy ? 1e9f : METRE[step]
					);
					fine[step] += Cover(plant.Levels[step + 1], metre);
					coarse[step] += Cover(plant.Levels[step + 2], metre);
				}
			}
			for (size_t step = 0; step < HIGH.size(); ++step) {
				const float share = coarse[step] / fine[step];
				INFO(
					recipe.Name << " at " << age << " from level " << step + 1 << ": " << share
								<< " of the cover"
				);
				CHECK(share > 0.78f);
				CHECK(share < 1.23f);
			}
		}
	}
}

TEST_CASE("leaves, blades and seed heads face the sky from every side", "[vegetation][growth]") {
	const Plant plant = GrowPlant(*FindBuiltInSpecies("Feather Grass"), {.Seed = 5});
	size_t heads = 0;
	float lowest = 1.0f;
	for (const PlantVertex &vertex : plant.Levels[0].Vertices) {
		heads += vertex.Tissue == PlantTissue::Petal ? 1 : 0;
		lowest = std::min(lowest, vertex.Normal.Y);
	}
	REQUIRE(heads > 0);
	// A blade's own facing would leave half of them unlit, black against the rest.
	CHECK(lowest > 0.4f);

	// Outdoor light falls on what faces up, so a crown's underside faces up too
	// and is dark by its occlusion alone.
	for (const char *name : {"Spruce", "Oak"}) {
		INFO(name);
		const Plant tree = GrowPlant(*FindBuiltInSpecies(name), {.Seed = 5});
		size_t leaves = 0;
		size_t down = 0;
		for (const PlantVertex &vertex : tree.Levels[0].Vertices) {
			if (vertex.Tissue != PlantTissue::Leaf) continue;
			++leaves;
			down += vertex.Normal.Y < 0.0f ? 1 : 0;
		}
		REQUIRE(leaves > 1000);
		CHECK(down * 50 < leaves);
	}
}

TEST_CASE("the leaves of every level lie as deep in the plant's shade", "[vegetation][growth]") {
	for (const char *name :
		 {"Pine", "Spruce", "Beech", "Birch", "Oak", "Acacia", "Willow", "Hazel", "Gorse", "Fern", "Palm"}) {
		const Plant plant = GrowPlant(*FindBuiltInSpecies(name), {.Seed = 3});
		for (size_t level = 1; level < PLANT_LEVELS; ++level) {
			const float sky = LeafSky(plant.Levels[level]), finest = LeafSky(plant.Levels[0]);
			INFO(name << " level " << level << ": open sky " << sky << ", at the finest level " << finest);
			CHECK(std::abs(sky - finest) < 0.04f);
		}
	}

	// A crown is dark and cool within and light at its rim, and its clumps differ at one depth.
	for (const char *name : {"Beech", "Oak", "Birch"}) {
		const Plant plant = GrowPlant(*FindBuiltInSpecies(name), {.Seed = 3});
		Vector3 low{1e9f, 1e9f, 1e9f}, high = low * -1.0f;
		for (const PlantVertex &vertex : plant.Levels[0].Vertices)
			if (vertex.Tissue == PlantTissue::Leaf)
				low = low.Min(vertex.Position), high = high.Max(vertex.Position);
		// Sums of the leaves within and at the rim: how many, their sky, its square, red and blue.
		std::array<std::array<float, 5>, 2> sums{};
		for (const PlantVertex &vertex : plant.Levels[0].Vertices) {
			if (vertex.Tissue != PlantTissue::Leaf) continue;
			const float out = ((vertex.Position - (low + high) * 0.5f) / ((high - low) * 0.5f)).Magnitude();
			if (out > 0.45f && out < 0.8f) continue;
			const float sky = vertex.Occlusion;
			const std::array<float, 5> own{1.0f, sky, sky * sky, vertex.Colour.R, vertex.Colour.B};
			for (size_t at = 0; at < own.size(); ++at)
				sums[out > 0.6f][at] += own[at];
		}
		const auto &[within, rim] = sums;
		const float dark = within[1] / within[0], light = rim[1] / rim[0];
		const float uneven = std::sqrt(rim[2] / rim[0] - light * light);
		INFO(name << ": open sky within " << dark << ", at the rim " << light << " give or take " << uneven);
		CHECK(dark < light * 0.75f);
		CHECK(uneven > 0.1f);
		CHECK(within[4] / within[3] > 1.1f * rim[4] / rim[3]);
	}
}

TEST_CASE("coarse crowns are lit as the finest one is", "[vegetation][growth]") {
	for (const char *name : {"Pine", "Spruce", "Beech", "Birch", "Oak", "Acacia"}) {
		const Plant plant = GrowPlant(*FindBuiltInSpecies(name), {.Seed = 3});
		for (size_t level = 1; level < PLANT_LEVELS; ++level) {
			INFO(name << " level " << level);
			// The last level has about 160 leaves, and a mean of so few is 0.03 off by chance.
			CHECK(std::abs(LeafLift(plant.Levels[level]) - LeafLift(plant.Levels[0])) < 0.045f);
		}
	}
	// Where a coarse crown shows less wood than the finest, it stays darker.
	const auto dimmed = [](const SpeciesRecipe &recipe) {
		const Plant plant = GrowPlant(recipe, {.Seed = 3});
		return LeafLift(plant.Levels[3]) < LeafLift(plant.Levels[0]) - 0.1f;
	};
	SpeciesRecipe pine = *FindBuiltInSpecies("Pine");
	CHECK_FALSE(dimmed(pine));
	pine.LeafWidth = 0.3f;
	CHECK(dimmed(pine));
	pine = *FindBuiltInSpecies("Pine");
	pine.Stems = 4.0f;
	CHECK(dimmed(pine));
}

// Large leaves that all look out of a crown hide its far side: it is too bright with the sun
// behind the eye and too dark against it. Leaves in the place of dropped twigs are brighter
// than bark. A wood seen near to far showed both, as rings where a coarser level begins.
TEST_CASE("a crown is as bright at every level, wherever the sun stands", "[vegetation][growth]") {
	for (const char *name : {"Spruce", "Birch", "Oak", "Acacia", "Willow", "Gorse", "Palm"}) {
		const Plant plant = GrowPlant(*FindBuiltInSpecies(name), {.Seed = 3});
		const Vector3 box = plant.Maximum - plant.Minimum;
		const float size = std::max({box.X, box.Y, box.Z});
		// The sun behind the eye, beside it and before it.
		std::array<std::array<float, 3>, PLANT_LEVELS> seen{};
		for (size_t level = 0; level < PLANT_LEVELS; ++level)
			for (const Vector3 &side :
				 {Vector3{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}}) {
				const Vector3 right{side.Z, 0.0f, -side.X}, up{0.0f, 0.55f, 0.0f};
				const std::array suns{side * 0.8f + right * 0.2f, right * 0.8f, side * -0.8f + right * 0.2f};
				for (size_t sun = 0; sun < suns.size(); ++sun)
					seen[level][sun] += SunSeen(plant.Levels[level], size, side, (suns[sun] + up).Unit());
			}
		for (size_t level = 1; level < PLANT_LEVELS; ++level) {
			std::array<float, 3> over{};
			for (size_t sun = 0; sun < over.size(); ++sun)
				over[sun] = seen[level][sun] / seen[0][sun] - 1.0f;
			INFO(
				name << " level " << level << " over the finest: sun behind the eye " << over[0]
					 << ", beside " << over[1] << ", before " << over[2]
			);
			for (const float each : over)
				CHECK(std::abs(each) < 0.14f);
			CHECK(std::abs(over[0] + over[1] + over[2]) / 3.0f < 0.08f);
		}
	}
}

// A coarser frond has fewer leaflets, and each has to stand in for those that are gone.
TEST_CASE("palms and ferns cover as much with fewer leaflets", "[vegetation][growth]") {
	for (const char *name : {"Palm", "Fern"}) {
		const Plant plant = GrowPlant(*FindBuiltInSpecies(name), {.Seed = 3});
		const float metre = 250.0f / (plant.Maximum.Y - plant.Minimum.Y);
		const float finest = Cover(plant.Levels[0], metre);
		for (size_t level = 1; level < PLANT_LEVELS; ++level) {
			const float share = Cover(plant.Levels[level], metre) / finest;
			INFO(name << " level " << level << ": " << share << " of the finest level's cover");
			CHECK(share > 0.83f);
			CHECK(share < 1.17f);
		}
	}
}

TEST_CASE("a mushroom keeps its stem at every level", "[vegetation][growth]") {
	const Plant plant = GrowPlant(*FindBuiltInSpecies("Fly Agaric"), {.Seed = 3});
	for (size_t level = 0; level < PLANT_LEVELS; ++level) {
		INFO("level " << level);
		CHECK(std::ranges::any_of(plant.Levels[level].Vertices, [](const PlantVertex &vertex) {
			return vertex.Tissue == PlantTissue::Wood;
		}));
	}
}

TEST_CASE("one request grows the same plant on every thread", "[vegetation][growth]") {
	const SpeciesRecipe &oak = *FindBuiltInSpecies("Oak");
	const GrowthRequest request{.Seed = 42, .Age = 0.8f, .Leaves = 0.7f, .Wind = {0.3f, 0.1f}};
	const Plant here = GrowPlant(oak, request);
	std::array<Plant, 4> there;
	{
		std::vector<std::thread> threads;
		for (Plant &plant : there)
			threads.emplace_back([&] { plant = GrowPlant(oak, request); });
		for (std::thread &thread : threads)
			thread.join();
	}
	for (const Plant &plant : there)
		CHECK(Same(here, plant));
	CHECK_FALSE(Same(here, GrowPlant(oak, {.Seed = 43, .Age = 0.8f, .Leaves = 0.7f, .Wind = {0.3f, 0.1f}})));

	// Bare in winter: the wood stays and the leaves go.
	const Plant bare = GrowPlant(oak, {.Seed = 42, .Leaves = 0.0f});
	CHECK(LeafArea(bare.Levels[0]) < LeafArea(GrowPlant(oak, {.Seed = 42}).Levels[0]) * 0.02f);
}

TEST_CASE("litter lies on the ground and covers as much at every level", "[vegetation][growth]") {
	SpeciesRecipe recipe;
	recipe.Form = PlantForm::Litter;
	recipe.Height = 0.05f;
	recipe.Spread = 0.8f;
	recipe.BladeCount = 40.0f;
	recipe.BladeWidth = 0.1f;
	const Plant plant = GrowPlant(recipe, {.Seed = 9});
	CHECK(plant.Minimum.Y > -0.05f);
	CHECK(plant.Maximum.Y < 0.13f);
	CHECK(plant.Maximum.X < 0.47f);
	for (size_t level = 0; level < PLANT_LEVELS; ++level) {
		INFO("level " << level);
		CHECK(LeafArea(plant.Levels[level]) / LeafArea(plant.Levels[0]) > 0.7f);
		CHECK(LeafArea(plant.Levels[level]) / LeafArea(plant.Levels[0]) < 1.3f);
		CHECK(LeafLift(plant.Levels[level]) > 0.7f);
	}
}

TEST_CASE("a recipe at any corner of its ranges stays inside its budgets", "[vegetation][growth]") {
	std::mt19937 random(5);
	for (int round = 0; round < 60; ++round) {
		SpeciesRecipe recipe;
		recipe.Form = static_cast<PlantForm>(round % static_cast<int>(PLANT_FORM_COUNT));
		recipe.Leaf = static_cast<LeafShape>(random() % LEAF_SHAPE_COUNT);
		recipe.Crown = static_cast<CrownShape>(random() % CROWN_SHAPE_COUNT);
		for (const SpeciesField &field : SpeciesFields())
			for (size_t index = 0; index < field.Width(); ++index) {
				const uint32_t pick = random() % 4;
				const float t = pick == 0	? 0.0f
								: pick == 1 ? 1.0f
											: static_cast<float>(random() % 1000) / 999.0f;
				field.Slot(recipe)[index] = field.Minimum + (field.Maximum - field.Minimum) * t;
			}
		ClampSpecies(recipe);
		INFO("round " << round << "\n" << WriteSpecies(recipe));
		const Plant plant = GrowPlant(recipe, {.Seed = random(), .Age = 1.0f});
		for (size_t level = 0; level < PLANT_LEVELS; ++level)
			REQUIRE(plant.Levels[level].Triangles() <= PLANT_TRIANGLES[level]);
		size_t bad = 0;
		for (const PlantMesh &mesh : plant.Levels)
			for (const PlantVertex &vertex : mesh.Vertices)
				bad += std::isfinite(
						   vertex.Position.X + vertex.Position.Y + vertex.Position.Z + vertex.Normal.X +
						   vertex.Normal.Y + vertex.Normal.Z
					   )
						   ? 0
						   : 1;
		REQUIRE(bad == 0);
	}
}

TEST_CASE("only woody plants have a trunk, and it grows with them", "[vegetation][growth]") {
	const SpeciesRecipe &oak = *FindBuiltInSpecies("Oak");
	const Trunk young = TrunksOf(oak, {.Seed = 3, .Age = 0.3f}, 1.0f).front();
	const Trunk old = TrunksOf(oak, {.Seed = 3}, 1.0f).front();
	CHECK(young.Radius > 0.0f);
	CHECK(old.Radius > young.Radius);
	CHECK(old.Height > young.Height);
	CHECK(old.Height < oak.Height);
	for (const SpeciesRecipe &recipe : BuiltInSpecies())
		if (recipe.Layer == Stratum::Ground) CHECK(TrunksOf(recipe, {.Seed = 3}, 1.0f).empty());
}

TEST_CASE("a foliage field draws a leaf once, and a sward is dark at its foot", "[vegetation][growth]") {
	for (const char *name : {"Meadow Grass", "Daisy", "Fern", "Oak", "Spruce"}) {
		INFO(name);
		const SpeciesRecipe &recipe = *FindBuiltInSpecies(name);
		const Plant plant = GrowPlant(recipe, {.Seed = 3});
		const FoliageMeshes drawn = FoliageMeshesOf(recipe, plant);
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			// Three corners in any turn are one triangle: the pass draws both its faces.
			const auto apart = [](const std::vector<uint32_t> &indices) {
				std::set<std::array<uint32_t, 3>> out;
				for (size_t at = 0; at + 2 < indices.size(); at += 3) {
					std::array<uint32_t, 3> corners{indices[at], indices[at + 1], indices[at + 2]};
					std::ranges::sort(corners);
					out.insert(corners);
				}
				return out.size();
			};
			CHECK(drawn.Triangles[level] == apart(plant.Levels[level].Indices));
		}
		// A plant placed as a part is drawn by a pass that culls, and keeps both.
		CHECK(plant.Levels[0].Triangles() > drawn.Triangles[0]);
	}

	// Open sky by height over the root, foot and top of the clump.
	const SpeciesRecipe &grass = *FindBuiltInSpecies("Meadow Grass");
	const Plant tuft = GrowPlant(grass, {.Seed = 3});
	float foot = 0.0f, top = 1.0f;
	float shortest = grass.Height;
	for (const PlantVertex &vertex : tuft.Levels[0].Vertices) {
		if (vertex.Tissue != PlantTissue::Leaf) continue;
		if (vertex.Position.Y < grass.Height * 0.05f) foot = std::max(foot, vertex.Occlusion);
		if (vertex.Position.Y > grass.Height * 0.85f) top = std::min(top, vertex.Occlusion);
		if (vertex.UV.Y == 1.0f) shortest = std::min(shortest, vertex.Position.Y);
	}
	CHECK(foot < 0.2f);
	CHECK(top > 0.95f);
	// Blades of every length close the gaps the long ones leave.
	CHECK(shortest < grass.Height * 0.4f);

	// Round leaves close to the ground take its light, or those turned from a low sun are black.
	const Plant round = GrowPlant(*FindBuiltInSpecies("Coltsfoot"), {.Seed = 3});
	const Plant moss = GrowPlant(*FindBuiltInSpecies("Moss"), {.Seed = 3});
	const Vector3 low = Vector3{0.8f, 0.6f, 0.0f};
	for (size_t level = 0; level < PLANT_LEVELS; ++level) {
		size_t leaves = 0, dark = 0;
		for (const PlantVertex &vertex : round.Levels[level].Vertices) {
			if (vertex.Occlusion < 0.4f) continue;
			++leaves;
			dark += vertex.Normal.Dot(low) < 0.15f;
		}
		INFO("level " << level << " has " << dark << " of " << leaves << " corners turned from the sun");
		REQUIRE(leaves > 0);
		CHECK(dark * 20 < leaves);
		// A cushion ends in the light of what it lies on, and has no veins across it.
		const PlantMesh &cushion = moss.Levels[level];
		CHECK(std::ranges::all_of(cushion.Vertices, [&](const PlantVertex &vertex) {
			return vertex.Occlusion == 1.0f && vertex.UV.X == cushion.Vertices[0].UV.X &&
				   vertex.UV.Y == cushion.Vertices[0].UV.Y;
		}));
	}
}

TEST_CASE("a leaf close by is rounder than four corners, and wood tells its bark", "[vegetation][growth]") {
	// The least and the most a leaf fills of the box round it, on its own plane.
	const auto filled = [](const PlantMesh &mesh) {
		std::array<float, 2> out{1.0f, 0.0f};
		for (size_t at = 0; at + 2 < mesh.Indices.size();) {
			// Its triangles follow each other and share its first corner, the root.
			const uint32_t root = mesh.Indices[at];
			float area = 0.0f, low = 0.0f, high = 0.0f;
			for (; at + 2 < mesh.Indices.size() && mesh.Indices[at] == root; at += 3) {
				const auto &a = mesh.Vertices[root].UV;
				const auto &b = mesh.Vertices[mesh.Indices[at + 1]].UV;
				const auto &c = mesh.Vertices[mesh.Indices[at + 2]].UV;
				// Half, for each has a front and a back.
				area += std::abs((b.X - a.X) * (c.Y - a.Y) - (c.X - a.X) * (b.Y - a.Y)) * 0.25f;
				low = std::min({low, b.X - a.X, c.X - a.X});
				high = std::max({high, b.X - a.X, c.X - a.X});
			}
			if (mesh.Vertices[root].Tissue != PlantTissue::Leaf || mesh.Vertices[root].UV.Y != 0.0f) continue;
			out = {std::min(out[0], area / (high - low)), std::max(out[1], area / (high - low))};
		}
		return out;
	};
	const auto barkOf = [](const char *name) {
		const SpeciesRecipe &recipe = *FindBuiltInSpecies(name);
		const Plant plant = GrowPlant(recipe, {.Seed = 3});
		const auto drawn = FoliageMeshesOf(recipe, plant);
		const PlantMesh &mesh = plant.Levels[0];
		for (size_t index = 0; index < mesh.Vertices.size(); ++index)
			if (mesh.Vertices[index].Tissue == PlantTissue::Wood)
				return drawn.Levels[0].Geometry.Attributes[1][index][3];
		return 9.0f;
	};

	// Four corners fill half of theirs. A narrow leaf has six, a broad one is cut from its four.
	const Plant willow = GrowPlant(*FindBuiltInSpecies("Willow"), {.Seed = 3});
	const Plant hazel = GrowPlant(*FindBuiltInSpecies("Hazel"), {.Seed = 3});
	const Plant beech = GrowPlant(*FindBuiltInSpecies("Beech"), {.Seed = 3});
	const auto [least, most] = filled(willow.Levels[0]);
	INFO("a leaf fills " << least << " to " << most << " of its box");
	CHECK(least > 0.58f);
	CHECK(most < 0.7f);
	// It covers as much as the plainer one that takes over, and so do the leaves of a bush where
	// they become sprays, of which only one face is drawn.
	INFO(
		"a hazel's leaves cover " << LeafArea(hazel.Levels[0]) << ", " << LeafArea(hazel.Levels[1]) << ", "
								  << 2.0f * LeafArea(hazel.Levels[2])
	);
	CHECK(std::abs(LeafArea(hazel.Levels[0]) / LeafArea(hazel.Levels[2]) * 0.5f - 1.0f) < 0.12f);
	CHECK(std::abs(LeafArea(beech.Levels[0]) / LeafArea(beech.Levels[1]) - 1.0f) < 0.12f);

	// The leaves of a tree are sprays of small ones, and boughs of them further off, which the shaders cut
	// out by what a vertex says of its tissue. A bush has whole leaves where one walks past it, and needles
	// are none.
	const auto spraysOf = [](const char *name, const Plant &plant) {
		const auto drawn = FoliageMeshesOf(*FindBuiltInSpecies(name), plant);
		std::array<float, PLANT_LEVELS> out{};
		for (size_t level = 0; level < PLANT_LEVELS; ++level)
			for (size_t index = 0; index < plant.Levels[level].Vertices.size(); ++index)
				if (plant.Levels[level].Vertices[index].Tissue == PlantTissue::Leaf)
					out[level] = drawn.Levels[level].Geometry.Attributes[1][index][3];
		return out;
	};
	constexpr float LEAF = 1.0f, BROAD = engine::scene::FOLIAGE_BROAD_LEAF,
					SPRAY = engine::scene::FOLIAGE_SPRAY, LOBED = engine::scene::FOLIAGE_LOBED_SPRAY,
					BOUGH = engine::scene::FOLIAGE_BOUGH, NEEDLES = engine::scene::FOLIAGE_NEEDLES;
	const auto grown = [](const char *name) { return GrowPlant(*FindBuiltInSpecies(name), {.Seed = 3}); };
	CHECK(spraysOf("Beech", beech) == std::array{SPRAY, BOUGH, BOUGH, BOUGH});
	CHECK(spraysOf("Oak", grown("Oak")) == std::array{LOBED, BOUGH, BOUGH, BOUGH});
	// Sprays as long as an arm have small sprays for leaves.
	SpeciesRecipe wide = *FindBuiltInSpecies("Oak");
	wide.LeafLength = 0.6f;
	const auto drawn = FoliageMeshesOf(wide, GrowPlant(wide, {.Seed = 3}));
	float tissue = 0.0f;
	for (const auto &skin : drawn.Levels[0].Geometry.Attributes[1])
		tissue = std::max(tissue, skin[3]);
	CHECK(tissue == engine::scene::FOLIAGE_FINE_SPRAY);
	CHECK(spraysOf("Hazel", hazel) == std::array{BROAD, BROAD, SPRAY, SPRAY});
	CHECK(spraysOf("Spruce", grown("Spruce")) == std::array{NEEDLES, NEEDLES, LEAF, LEAF});

	CHECK(barkOf("Oak") == 0.0f);
	CHECK(barkOf("Birch") > 0.7f);
	CHECK(barkOf("Birch") <= 0.9f);
	CHECK(barkOf("Palm") == -0.5f);
	CHECK(barkOf("Saguaro") == -1.0f);
	CHECK(barkOf("Fly Agaric") == -1.0f);
}

TEST_CASE("a bulrush carries round clubs and a meadow grass thin heads", "[vegetation][growth]") {
	const auto round = [](const char *name, size_t level) {
		const SpeciesRecipe *recipe = FindBuiltInSpecies(name);
		REQUIRE(recipe != nullptr);
		size_t corners = 0;
		for (uint64_t seed = 1; seed < 9; ++seed)
			for (const PlantVertex &vertex : GrowPlant(*recipe, {.Seed = seed}).Levels[level].Vertices)
				corners += vertex.Tissue == PlantTissue::Wood ? 1 : 0;
		return corners;
	};
	CHECK(round("Bulrush", 0) > round("Bulrush", 1));
	CHECK(round("Bulrush", 1) > 0);
	// Far off two crossed faces will do.
	CHECK(round("Bulrush", 2) == 0);
	CHECK(round("Feather Grass", 0) == 0);
}
