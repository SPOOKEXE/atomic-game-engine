// Grown plants: the same everywhere, sound geometry, and inside their budgets
// whatever the recipe asks.

#include "../src/PlantGeometry.hpp"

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
					p.Tissue != q.Tissue)
					return false;
			}
		}
		return true;
	}

	// Half the area of every triangle that is not wood, so a leaf with both faces
	// counts once.
	float LeafArea(const PlantMesh &mesh) {
		float area = 0.0f;
		for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3) {
			const PlantVertex &a = mesh.Vertices[mesh.Indices[index]];
			if (a.Tissue == PlantTissue::Wood) continue;
			const Vector3 u = mesh.Vertices[mesh.Indices[index + 1]].Position - a.Position;
			const Vector3 v = mesh.Vertices[mesh.Indices[index + 2]].Position - a.Position;
			area += u.Cross(v).Magnitude() * 0.5f;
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
			for (size_t corner = 0; corner < 3; ++corner) {
				const Vector3 &at = mesh.Vertices[mesh.Indices[index + corner]].Position;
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
TEST_CASE("a plant covers as much where its coarser level takes over", "[vegetation][growth]") {
	// The pixels a plant is high where levels two and three start: 1028 is the lens of a
	// picture 1440 lines high at 70 degrees, the rest is `WOODY_LEVELS`. Plants on the
	// ground change at a distance whatever their size, so theirs are the pixels of a metre.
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
					const float metre =
						ground ? METRE[step] : HIGH[step] / std::max({side.X, side.Y, side.Z});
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
				CHECK(share < 1.22f);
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
}

TEST_CASE("coarse crowns are lit as the finest one is", "[vegetation][growth]") {
	for (const char *name : {"Pine", "Spruce", "Beech", "Birch", "Oak", "Acacia"}) {
		const Plant plant = GrowPlant(*FindBuiltInSpecies(name), {.Seed = 3});
		for (size_t level = 1; level < PLANT_LEVELS; ++level) {
			INFO(name << " level " << level);
			CHECK(std::abs(LeafLift(plant.Levels[level]) - LeafLift(plant.Levels[0])) < 0.03f);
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
	const Trunk young = TrunkOf(oak, 0.3f, 1.0f);
	const Trunk old = TrunkOf(oak, 1.0f, 1.0f);
	CHECK(young.Radius > 0.0f);
	CHECK(old.Radius > young.Radius);
	CHECK(old.Height > young.Height);
	CHECK(old.Height < oak.Height);
	for (const SpeciesRecipe &recipe : BuiltInSpecies())
		if (recipe.Layer == Stratum::Ground) CHECK(TrunkOf(recipe, 1.0f, 1.0f).Radius == 0.0f);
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
}
