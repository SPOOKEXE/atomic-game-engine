// The smooth ground as rays meet it: whole at every moment, inside its budget, and
// close enough to the drawn one that neither shades the other wrongly.

#include "raytrace/RayGround.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <random>
#include <thread>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.rayground");
TEST_DEPENDS("engine.render.terrainchunks");

namespace {
	// Hills some two hundred metres apart on land that rises and falls over kilometres.
	float Hills(uint64_t, double x, double z) {
		return float(
			0.35 * std::sin(x * 0.03) * std::cos(z * 0.024) +
			0.45 * std::sin(x * 0.0011) * std::cos(z * 0.0013)
		);
	}
	constexpr float HILLS = 60.0f;

	struct Workers {
		Workers() {
			parallel::Jobs::Start(4);
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	};

	struct HillWorld {
		Workers Threads;
		ecs::Store Store{"ray-ground"};
		std::optional<TerrainView> View;

		HillWorld() {
			scene::RegisterSceneClasses();
			scene::RegisterTerrainGenerator(core::Name("ray_ground.Hills"), Hills);
			scene::InstallServices(Store);
			auto &recipe = *Store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(Store));
			recipe.Generator = core::Name("ray_ground.Hills");
			recipe.VerticalExtent = HILLS;
			recipe.Enabled = true;
			auto &smooth = *Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(Store));
			smooth.Smooth = true;
			smooth.Horizon = 3000.0f;
			Follow();
		}
		void Follow() {
			CollectTerrain(Store, View);
			REQUIRE(View);
		}
		double HeightAt(double x, double z) const {
			scene::TerrainFooting footing;
			REQUIRE(scene::TerrainFootingAt(View->Ground, x, z, footing));
			return footing.Height;
		}
		void Edit(
			scene::TerrainEditKind kind,
			scene::TerrainBrushShape shape,
			std::array<double, 3> at,
			core::Vector3 extent
		) {
			REQUIRE(
				scene::EditTerrain(Store, {.Kind = kind, .Shape = shape, .Centre = at, .Extent = extent})
			);
		}
	};

	constexpr GeometryBudget NO_LIMIT{
		std::numeric_limits<uint64_t>::max(),
		std::numeric_limits<uint64_t>::max(),
		std::numeric_limits<uint32_t>::max(),
		std::numeric_limits<uint64_t>::max(),
	};

	struct Rays {
		GeometryScene Scene;
		RayGround Ground;
		RayGroundRules Rules;

		GeometryUpdate Sync(const HillWorld &world, glm::vec3 eye, const GeometryBudget &budget = {}) {
			Ground.Sync(Scene, &*world.View, eye, Rules, 5, false);
			return Scene.Update(budget);
		}
		void Settle(const HillWorld &world, glm::vec3 eye) {
			// It gets finer a while after it has arrived, if there is room.
			for (int syncs = 0, still = 0; still < 80; ++syncs) {
				Sync(world, eye, NO_LIMIT);
				std::this_thread::sleep_for(std::chrono::microseconds(200));
				REQUIRE(syncs < 60'000);
				still = Ground.Working() ? 0 : still + 1;
			}
		}
		// As `path-common.glsl` has it.
		glm::vec3 OutOfGround(glm::vec3 position, glm::vec3 normal, float away) const {
			if (away <= Ground.Exact()) return position;
			const glm::vec3 direction =
				normal.y < -0.1f ? normal : glm::normalize(normal + glm::vec3(0, 1, 0));
			const GeometryHit hit =
				Scene.Closest({position, direction, 0.0f, away * Ground.Slip()}, ray_mask::GROUND);
			if (!hit.Found) return position;
			const TracedTriangle &triangle = Scene.Triangles()[hit.Row];
			const glm::vec3 outward = glm::cross(triangle.B - triangle.A, triangle.C - triangle.A);
			return glm::dot(outward, direction) > 0.0f ? position + direction * hit.Distance : position;
		}
		// How high the ground is under a place, or nothing for a hole in it.
		std::optional<float> Below(float x, float z) const {
			const GeometryHit hit = Scene.Closest({{x, 500.0f, z}, {0, -1, 0}}, ray_mask::GROUND);
			return hit.Found ? std::optional(500.0f - hit.Distance) : std::nullopt;
		}
	};
}

TEST_CASE(
	"the ground of rays is whole while the eye walks and somebody digs", "[render][raytrace][terrain]"
) {
	HillWorld world;
	Rays rays;
	const glm::vec3 start(40.0f, float(world.HeightAt(40.0, -20.0)) + 1.8f, -20.0f);
	rays.Settle(world, start);
	CHECK(rays.Ground.ShownTriangles() > 5'000);
	CHECK(rays.Ground.ShownTriangles() <= rays.Rules.MostTriangles);
	CHECK(rays.Ground.HeldTriangles() == rays.Ground.ShownTriangles());
	CHECK(rays.Scene.TriangleCount() == rays.Ground.HeldTriangles());
	CHECK(rays.Ground.Reach() == 3000.0);
	// Rays that pick and measure keep to the drawn ground.
	CHECK_FALSE(rays.Scene.Any({{40, 500, -20}, {0, -1, 0}}));

	std::mt19937 random(7);
	const auto spread = [&](float reach) { return (float(random() % 20001) / 10000.0f - 1.0f) * reach; };
	// Every seam between levels lies somewhere under these.
	size_t holes = 0;
	double nearOff = 0.0, farOff = 0.0;
	for (int ray = 0; ray < 6000; ++ray) {
		const float reach = ray % 3 == 0 ? 30.0f : ray % 3 == 1 ? 300.0f : 2000.0f;
		const float x = start.x + spread(reach), z = start.z + spread(reach);
		const std::optional<float> height = rays.Below(x, z);
		holes += !height;
		if (!height) continue;
		const double off = std::abs(double(*height) - world.HeightAt(x, z));
		double &worst = std::max(std::abs(x - start.x), std::abs(z - start.z)) < 24.0f ? nearOff : farOff;
		worst = std::max(worst, off);
	}
	CHECK(holes == 0);
	CHECK(nearOff < 0.35);
	CHECK(farOff < 60.0);

	// A walk of 60 metres with the budget of a frame, and a hole in the ground halfway.
	glm::vec3 eye = start;
	const uint64_t before = rays.Scene.AskedMoves();
	int dugAt = -1, sawAt = -1;
	uint32_t built = 0, most = 0;
	const double grass = world.HeightAt(66.0, -20.0);
	for (int frame = 0; frame < 600; ++frame) {
		if (frame < 300) eye.x += 0.2f;
		if (frame == 100) {
			world.Edit(
				scene::TerrainEditKind::Subtract,
				scene::TerrainBrushShape::Ball,
				{66.0, grass, -20.0},
				{6, 0, 0}
			);
			world.Follow();
			dugAt = frame;
		}
		built += rays.Sync(world, eye).MeshesBuilt;
		most = std::max(most, rays.Ground.HeldTriangles());
		for (int ray = 0; ray < 20; ++ray)
			holes += !rays.Below(eye.x + spread(200.0f), eye.z + spread(200.0f));
		if (dugAt >= 0 && sawAt < 0 && *rays.Below(66.0f, -20.0f) < float(grass) - 4.0f) sawAt = frame;
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	CHECK(holes == 0);
	REQUIRE(sawAt >= 0);
	INFO("seen after " << sawAt - dugAt << " frames, " << built << " meshes built");
	CHECK(most <= rays.Rules.MostTriangles * 2);
	CHECK(rays.Scene.AskedMoves() > before);
	rays.Settle(world, eye);
	const size_t chunks = rays.Ground.ChunkCount();

	// A spade more. Only the chunks it touched are made again.
	uint32_t remade = 0;
	int frames = 0;
	world.Edit(
		scene::TerrainEditKind::Subtract,
		scene::TerrainBrushShape::Ball,
		{66.0, grass - 5.0, -20.0},
		{5, 0, 0}
	);
	world.Follow();
	while (*rays.Below(66.0f, -20.0f) > float(grass) - 8.0f) {
		remade += rays.Sync(world, eye).MeshesBuilt;
		std::this_thread::sleep_for(std::chrono::milliseconds(4));
		REQUIRE(++frames < 2000);
	}
	std::printf(
		"dug ground seen by rays after %d syncs of 4 ms, %u of %zu chunks remade\n", frames, remade, chunks
	);
	CHECK(remade * 4 < chunks);

	// The world's zero moves, and the ground stays where it was in the world.
	const float hole = *rays.Below(66.0f, -20.0f);
	world.View->Origin.Step = 64.0f;
	world.View->Origin.Steps = {1, 0, -1};
	rays.Sync(world, eye - glm::vec3(64, 0, -64), NO_LIMIT);
	REQUIRE(rays.Below(2.0f, 44.0f));
	CHECK(std::abs(*rays.Below(2.0f, 44.0f) - hole) < 1e-3f);

	rays.Ground.Sync(rays.Scene, nullptr, {}, rays.Rules, 5, false);
	rays.Scene.Update(NO_LIMIT);
	CHECK_FALSE(rays.Ground.Working());
	CHECK(rays.Scene.TriangleCount() == 0);
	CHECK_FALSE(rays.Below(2.0f, 44.0f));
}

TEST_CASE("the ground of rays ends nearer rather than go over its budget", "[render][raytrace][terrain]") {
	HillWorld world;
	Rays rays;
	rays.Rules.MostTriangles = 120'000;
	const glm::vec3 eye(0.0f, float(world.HeightAt(0.0, 0.0)) + 1.8f, 0.0f);
	uint32_t most = 0, seen = 0;
	bool shown = false;
	int syncs = 0;
	do {
		rays.Sync(world, eye);
		most = std::max(most, rays.Ground.HeldTriangles());
		seen = std::max(seen, rays.Ground.ShownTriangles());
		// Once there is ground there always is.
		if (shown) REQUIRE(rays.Below(1.0f, 1.0f));
		shown = shown || rays.Below(1.0f, 1.0f).has_value();
		std::this_thread::sleep_for(std::chrono::microseconds(500));
		REQUIRE(++syncs < 20'000);
	} while (!shown || rays.Ground.Working() || syncs < 1500);
	CHECK(rays.Ground.Reach() < 3000.0);
	CHECK(rays.Ground.Reach() >= 375.0);
	CHECK(most <= rays.Rules.MostTriangles * 2);
	CHECK(seen <= rays.Rules.MostTriangles);
	// With more to spend it goes back out.
	rays.Rules.MostTriangles = 1u << 19;
	rays.Settle(world, eye);
	CHECK(rays.Ground.Reach() == 3000.0);
	CHECK(rays.Below(1500.0f, 1500.0f));
}

// Rays start on the ground as it is drawn and meet the coarser one of this file. What
// that gets wrong is counted against the drawn ground's own shadows.
TEST_CASE("the drawn ground and the rays' agree on what the sun reaches", "[render][raytrace][terrain]") {
	HillWorld world;
	// A tunnel through a hill 90 m off, a ridge a metre and a half thick, and a pit.
	const double top = world.HeightAt(52.0, -130.0);
	for (int step = 0; step < 14; ++step)
		world.Edit(
			scene::TerrainEditKind::Subtract,
			scene::TerrainBrushShape::Ball,
			{52.0 + (step - 7) * 5.0, top - 11.0, -130.0},
			{5, 0, 0}
		);
	const double plain = world.HeightAt(-60.0, 120.0);
	world.Edit(
		scene::TerrainEditKind::Add,
		scene::TerrainBrushShape::Box,
		{-60.0, plain + 6.0, 120.0},
		{0.75f, 12.0f, 40.0f}
	);
	world.Follow();

	const glm::vec3 eye(0.0f, float(world.HeightAt(0.0, 0.0)) + 1.8f, 0.0f);
	Rays drawn, rays;
	drawn.Rules = {3.0f, 255, 1u << 22};
	drawn.Settle(world, eye);
	rays.Settle(world, eye);

	struct Count {
		const char *Name;
		size_t Lit = 0, Dark = 0, Shaded = 0, Leaks = 0;
	};
	size_t leaf = 0;
	std::array<Count, 4> bands{{{"to 60 m"}, {"to 250 m"}, {"beyond"}, {"tunnel"}}};
	for (const glm::vec3 &sun :
		 {glm::normalize(glm::vec3(0.5f, 0.7f, 0.3f)), glm::normalize(glm::vec3(-0.6f, 0.25f, 0.5f))}) {
		for (const TracedInstance &placed : drawn.Scene.Instances()) {
			if (placed.Mask == 0) continue;
			std::vector<uint32_t> nodes{0};
			while (!nodes.empty()) {
				const BvhNode node = drawn.Scene.MeshNodes()[placed.FirstNode + nodes.back()];
				nodes.pop_back();
				if (node.Count == 0) {
					nodes.push_back(node.First);
					nodes.push_back(node.First + 1);
					continue;
				}
				if (++leaf % 5 != 0) continue;
				const TracedTriangle &triangle = drawn.Scene.Triangles()[placed.FirstTriangle + node.First];
				const glm::vec3 across = glm::cross(triangle.B - triangle.A, triangle.C - triangle.A);
				if (glm::length(across) < 1e-6f) continue;
				const glm::vec3 normal = glm::normalize(across);
				const glm::vec3 at = placed.Position + (triangle.A + triangle.B + triangle.C) / 3.0f;
				const float away = glm::distance(at, eye);
				if (away > 1500.0f || glm::dot(normal, sun) < 0.05f) continue;
				// As `ray-lighting.comp` lifts it: by a pixel.
				const glm::vec3 pixel = normal * (0.001f * away + 1e-3f);
				const bool truly = drawn.Scene.Any({at + pixel, sun, 0.0f, 1e6f}, ray_mask::GROUND);
				const bool found = rays.Scene.Any(
					{rays.OutOfGround(at, normal, away) + pixel, sun, 0.0f, 1e6f}, ray_mask::GROUND
				);
				const bool under = std::abs(at.z + 130.0f) < 6.0f && std::abs(at.x - 52.0f) < 14.0f &&
								   at.y < float(top) - 5.0f && at.y > float(top) - 17.0f;
				Count &count = bands[under ? 3 : away < 60.0f ? 0 : away < 250.0f ? 1 : 2];
				++(truly ? count.Dark : count.Lit);
				count.Shaded += !truly && found;
				count.Leaks += truly && !found;
			}
		}
	}
	for (const Count &count : bands) {
		std::printf(
			"%-9s %6zu lit, %.2f %% of them shaded by rays; %6zu dark, %.2f %% of them lit by rays\n",
			count.Name,
			count.Lit,
			100.0 * double(count.Shaded) / double(std::max<size_t>(count.Lit, 1)),
			count.Dark,
			100.0 * double(count.Leaks) / double(std::max<size_t>(count.Dark, 1))
		);
	}
	const auto share = [](size_t part, size_t of) { return double(part) / double(std::max<size_t>(of, 1)); };
	CHECK(share(bands[0].Shaded, bands[0].Lit) < 0.001);
	CHECK(share(bands[1].Shaded, bands[1].Lit) < 0.002);
	CHECK(share(bands[2].Shaded, bands[2].Lit) < 0.01);
	CHECK(bands[1].Dark > 1'000);
	CHECK(share(bands[0].Leaks, bands[0].Dark) < 0.1);
	CHECK(share(bands[1].Leaks, bands[1].Dark) < 0.1);
	// No sun comes in through the rock.
	CHECK(bands[3].Dark > 100);
	CHECK(bands[3].Leaks == 0);
}
