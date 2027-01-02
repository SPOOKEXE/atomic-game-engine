// Generated points: the same ones whichever box asks, whatever order the world
// was made in and wherever its origin is, evenly apart, and as many as the paint
// is strong.

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.scene.surface-mask-scatter")

using engine::core::AABB;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;
using Catch::Approx;

namespace {
	const Name GRASS("surface_mask_scatter_test.Grass");
	const Vector3 UP{0.0f, 1.0f, 0.0f};

	Entity Block(Store &store, const Vector3 &size, const CFrame &frame = {}) {
		RegisterSceneClasses();
		PartDesc desc;
		desc.Size = size;
		desc.Frame = frame;
		return MakePart(store, desc);
	}

	ScatterRequest Asking(float spacing, uint64_t seed = 1) {
		ScatterRequest request;
		request.Spacing = spacing;
		request.Seed = seed;
		return request;
	}

	std::vector<SurfacePoint> Scatter(const Store &store, const ScatterRequest &request) {
		std::vector<SurfacePoint> points;
		const size_t written = ScatterMask(store, GRASS, request, points);
		CHECK(written == points.size());
		return points;
	}

	std::vector<uint64_t> KeysOf(const std::vector<SurfacePoint> &points) {
		std::vector<uint64_t> keys;
		for (const SurfacePoint &point : points)
			keys.push_back(point.Key);
		return keys;
	}

	// The least distance between any two points that crowd each other.
	float Closest(const std::vector<SurfacePoint> &points) {
		float least = 1e9f;
		for (size_t one = 0; one < points.size(); one++)
			for (size_t other = one + 1; other < points.size(); other++)
				if (points[one].Normal.Dot(points[other].Normal) > 0.5f)
					least = std::min(least, (points[one].Position - points[other].Position).Magnitude());
		return least;
	}

	Entity Ground(Store &store) {
		RegisterSceneClasses();
		Terrain &recipe = TerrainOf(store);
		recipe.Seed = 7;
		recipe.Generator = Name("Hills");
		recipe.ChunkExtent = 64.0f;
		recipe.ChunkResolution = 16;
		recipe.VerticalExtent = 20.0f;
		recipe.ViewDistance = 60.0f;
		recipe.Enabled = true;
		const Entity eye = store.Create();
		store.Set(eye, Transform{});
		store.SetResource(ActiveCamera{eye});
		REQUIRE(StreamTerrain(store, 1000) > 0);
		const auto hit = RaycastSurface(store, {{0.1f, 200.0f, 0.1f}, -UP}, 400.0f);
		REQUIRE(hit);
		MaskBrush brush;
		brush.Mask = GRASS;
		brush.Radius = 25.0f;
		const MaskStamp stamp{hit->Position, hit->Normal};
		REQUIRE(PaintSurfaces(store, brush, {&stamp, 1}).Surfaces == 1);
		return MaskHolderOf(store, hit->Surface);
	}
}

TEST_CASE("points are apart, evenly many and the same every time", "[scene][surface-masks]") {
	Store store("surface_mask_scatter.even");
	const Entity block = Block(store, {60.0f, 2.0f, 60.0f});
	REQUIRE(FillSurface(store, block, GRASS, 1.0f, UP).Surfaces == 1);
	const auto points = Scatter(store, Asking(1.0f));
	CHECK(static_cast<double>(points.size()) / 3600.0 == Approx(0.53).margin(0.02));
	CHECK(Closest(points) >= 1.0f - 1e-4f);
	for (const SurfacePoint &point : points) {
		CHECK(point.Position.Y == Approx(1.0f));
		CHECK(point.Normal.Y == Approx(1.0f));
		CHECK(point.Weight == 1.0f);
		CHECK(point.Surface == block);
	}
	const std::vector<uint64_t> keys = KeysOf(points);
	CHECK(std::ranges::is_sorted(keys));
	CHECK(std::ranges::adjacent_find(keys) == keys.end());
	CHECK(std::ranges::equal(KeysOf(Scatter(store, Asking(1.0f))), keys));
	CHECK(KeysOf(Scatter(store, Asking(1.0f, 2))) != keys);
	// No hole a point would fit in twice over.
	for (float x = -28.0f; x <= 28.0f; x += 1.3f)
		for (float z = -28.0f; z <= 28.0f; z += 1.3f) {
			const Vector3 at{x, 1.0f, z};
			CHECK(std::ranges::any_of(points, [&](const SurfacePoint &point) {
				return (point.Position - at).Magnitude() < 2.0f;
			}));
		}

	ScatterRequest few = Asking(1.0f);
	few.MaximumPoints = 100;
	const auto capped = Scatter(store, few);
	REQUIRE(capped.size() == 100);
	CHECK(std::ranges::equal(KeysOf(capped), std::span(keys).first(100)));
}

TEST_CASE("boxes side by side give what one around them gives", "[scene][surface-masks]") {
	Store store("surface_mask_scatter.boxes");
	(void)Ground(store);
	(void)FillSurface(
		store,
		Block(
			store, {15.0f, 9.0f, 15.0f}, CFrame(Vector3{8.0f, 14.0f, 3.0f}) * CFrame::Angles(0.5f, 0.3f, 0.2f)
		),
		GRASS
	);
	const float side = 32.0f;
	ScatterRequest whole = Asking(0.8f);
	whole.Bounds = {Vector3{-64.0f, -100.0f, -64.0f}, Vector3{64.0f, 100.0f, 64.0f}};
	const auto all = Scatter(store, whole);
	REQUIRE(all.size() > 800);
	std::map<uint64_t, Vector3> gathered;
	size_t met = 0;
	for (float x = -64.0f; x < 64.0f; x += side)
		for (float y = -100.0f; y < 100.0f; y += 50.0f)
			for (float z = -64.0f; z < 64.0f; z += side) {
				ScatterRequest part = whole;
				part.Bounds = {Vector3{x, y, z}, Vector3{x + side, y + 50.0f, z + side}};
				for (const SurfacePoint &point : Scatter(store, part)) {
					gathered.emplace(point.Key, point.Position);
					met++;
				}
			}
	CHECK(met == all.size());
	REQUIRE(gathered.size() == all.size());
	for (const SurfacePoint &point : all) {
		const auto found = gathered.find(point.Key);
		REQUIRE(found != gathered.end());
		CHECK(found->second == point.Position);
	}
}

TEST_CASE("ground held for a worker gives what the world gave then", "[scene][surface-masks]") {
	Store store("surface_mask_scatter.held");
	const Entity terrain = Ground(store);
	const Entity block = Block(
		store, {15.0f, 9.0f, 15.0f}, CFrame(Vector3{8.0f, 14.0f, 3.0f}) * CFrame::Angles(0.5f, 0.3f, 0.2f)
	);
	(void)FillSurface(store, block, GRASS);
	const Entity bare = Block(store, {4.0f, 1.0f, 4.0f}, CFrame(Vector3{0.0f, 40.0f, 0.0f}));
	for (const Entity part : {block, bare})
		store.SetParent(part, WorkspaceOf(store));
	const auto same = [](const std::vector<SurfacePoint> &one, const std::vector<SurfacePoint> &other) {
		return std::ranges::equal(one, other, [](const SurfacePoint &a, const SurfacePoint &b) {
			return a.Key == b.Key && a.Position == b.Position && a.Normal == b.Normal &&
				   a.Weight == b.Weight && a.Surface == b.Surface;
		});
	};
	std::vector<ScatterRequest> requests(4, Asking(0.8f));
	requests[1].Bounds = {Vector3{-3.0f, -100.0f, -9.0f}, Vector3{20.0f, 100.0f, 11.0f}};
	requests[2].Surface = block;
	requests[3].Surface = terrain;
	const auto held = HoldScatterGround(store, GRASS);
	std::vector<std::vector<SurfacePoint>> before;
	for (const ScatterRequest &request : requests) {
		std::vector<SurfacePoint> points;
		ScatterMask(*held, request, points);
		before.push_back(Scatter(store, request));
		REQUIRE(before.back().size() > 50);
		CHECK(same(points, before.back()));
	}
	// Nothing painted changed, so nothing is copied.
	CHECK(HoldScatterGround(store, GRASS, held) == held);
	Transform away = *store.Get<Transform>(bare);
	away.Frame.Position.X += 1.0f;
	store.Set(bare, away);
	CHECK(HoldScatterGround(store, GRASS, held) == held);

	// A worker reads the ground it was given, whatever happens to the world since.
	Transform moved = *store.Get<Transform>(block);
	moved.Frame.Position.X += 3.0f;
	store.Set(block, moved);
	const auto after = HoldScatterGround(store, GRASS, held);
	CHECK(after != held);
	std::vector<SurfacePoint> then, now;
	std::thread([&] {
		ScatterMask(*held, requests[0], then);
		ScatterMask(*after, requests[0], now);
	}).join();
	CHECK(same(then, before[0]));
	CHECK(same(now, Scatter(store, requests[0])));
	CHECK_FALSE(same(now, then));

	(void)FillSurface(store, bare, GRASS);
	const auto more = HoldScatterGround(store, GRASS, after);
	store.DestroyInstance(block);
	const auto fewer = HoldScatterGround(store, GRASS, more);
	store.DestroyInstance(terrain);
	std::vector<SurfacePoint> points;
	ScatterMask(*more, requests[2], points);
	CHECK(points.size() > 50);
	ScatterMask(*fewer, requests[2], points);
	CHECK(points.empty());
	ScatterMask(*HoldScatterGround(store, GRASS, fewer), requests[0], points);
	CHECK(same(points, Scatter(store, requests[0])));
	CHECK_FALSE(points.empty());
}

TEST_CASE("parts that touch share one grid and any order makes the same", "[scene][surface-masks]") {
	Store whole("surface_mask_scatter.whole");
	(void)FillSurface(whole, Block(whole, {32.0f, 2.0f, 16.0f}), GRASS, 1.0f, UP);
	Store halves("surface_mask_scatter.halves");
	(void)FillSurface(
		halves, Block(halves, {16.0f, 2.0f, 16.0f}, CFrame(Vector3{8.0f, 0.0f, 0.0f})), GRASS, 1.0f, UP
	);
	(void)FillSurface(
		halves, Block(halves, {16.0f, 2.0f, 16.0f}, CFrame(Vector3{-8.0f, 0.0f, 0.0f})), GRASS, 1.0f, UP
	);
	const auto one = Scatter(whole, Asking(0.7f)), two = Scatter(halves, Asking(0.7f));
	REQUIRE(one.size() > 200);
	CHECK(std::ranges::equal(KeysOf(one), KeysOf(two)));
	CHECK(Closest(two) >= 0.7f - 1e-4f);
}

TEST_CASE("painting more adds points and moves none", "[scene][surface-masks]") {
	Store store("surface_mask_scatter.more");
	const Entity block = Block(store, {60.0f, 2.0f, 30.0f});
	MaskBrush brush;
	brush.Mask = GRASS;
	brush.Radius = 8.0f;
	brush.Strength = 0.5f;
	const auto press = [&](float x) {
		const MaskStamp stamp{{x, 1.0f, 0.0f}, UP};
		return PaintSurfaces(store, brush, {&stamp, 1}, {&block, 1});
	};
	(void)press(-10.0f);
	const std::vector<uint64_t> before = KeysOf(Scatter(store, Asking(0.6f)));
	(void)press(3.0f);
	const std::vector<uint64_t> after = KeysOf(Scatter(store, Asking(0.6f)));
	REQUIRE(before.size() > 50);
	CHECK(after.size() > before.size());
	CHECK(std::ranges::includes(after, before));
}

TEST_CASE("weight, slope and side choose among the points", "[scene][surface-masks]") {
	Store store("surface_mask_scatter.choose");
	const Entity block = Block(store, {50.0f, 50.0f, 50.0f});
	(void)FillSurface(store, block, GRASS, 0.25f);
	const auto every = Scatter(store, Asking(1.0f));
	CHECK(static_cast<double>(every.size()) / 15000.0 == Approx(0.53 * 0.25).margin(0.015));
	ScatterRequest request = Asking(1.0f);
	request.MaximumSlopeDegrees = 30.0f;
	const auto floor = Scatter(store, request);
	request.MinimumSlopeDegrees = 60.0f;
	request.MaximumSlopeDegrees = 120.0f;
	const auto walls = Scatter(store, request);
	request.MinimumSlopeDegrees = 150.0f;
	request.MaximumSlopeDegrees = 180.0f;
	const auto ceiling = Scatter(store, request);
	CHECK(std::ranges::all_of(floor, [](const SurfacePoint &point) { return point.Normal.Y > 0.99f; }));
	CHECK(std::ranges::all_of(ceiling, [](const SurfacePoint &point) { return point.Normal.Y < -0.99f; }));
	CHECK(floor.size() + walls.size() + ceiling.size() == every.size());
	CHECK(walls.size() > 3 * floor.size());
}

TEST_CASE("the origin of the world and a frame of one's own move no point", "[scene][surface-masks]") {
	Store store("surface_mask_scatter.origin");
	const Entity block = Block(store, {40.0f, 2.0f, 40.0f});
	(void)FillSurface(store, block, GRASS, 1.0f, UP);
	const auto here = Scatter(store, Asking(1.0f));
	REQUIRE(engine::world::ShiftWorldOrigin(store, {1, 0, -2}));
	const auto shifted = Scatter(store, Asking(1.0f));
	CHECK(std::ranges::equal(KeysOf(here), KeysOf(shifted)));

	ScatterRequest deck = Asking(1.0f);
	deck.Frame = store.Get<Transform>(block)->Frame;
	const auto still = Scatter(store, deck);
	const CFrame away = CFrame(Vector3{300.0f, 20.0f, 9.0f}) * CFrame::Angles(0.2f, 0.9f, 0.0f);
	store.Set(block, Transform{away});
	deck.Frame = away;
	const auto sailed = Scatter(store, deck);
	// A turned deck rounds a place on the very edge the other way now and then.
	std::vector<uint64_t> shared;
	const auto one = KeysOf(still), two = KeysOf(sailed);
	std::ranges::set_intersection(one, two, std::back_inserter(shared));
	CHECK(shared.size() + 3 >= std::max(one.size(), two.size()));
}

TEST_CASE("a request that makes no sense or asks for too much gives nothing", "[scene][surface-masks]") {
	Store store("surface_mask_scatter.refused");
	const Entity block = Block(store, {900.0f, 2.0f, 900.0f});
	(void)FillSurface(store, block, GRASS, 1.0f, UP);
	CHECK(Scatter(store, Asking(0.0f)).empty());
	CHECK(Scatter(store, Asking(NAN)).empty());
	CHECK(Scatter(store, Asking(0.05f)).empty());
	CHECK(ScatterTooLarge(store, GRASS, Asking(0.05f)));
	ScatterRequest small = Asking(0.05f);
	small.Bounds = {Vector3{0.0f, 0.0f, 0.0f}, Vector3{2.0f, 2.0f, 2.0f}};
	CHECK_FALSE(ScatterTooLarge(store, GRASS, small));
	CHECK(Scatter(store, small).size() > 500);
	small.Bounds.Maximum.X = NAN;
	CHECK(Scatter(store, small).empty());
	std::vector<SurfacePoint> points(3);
	CHECK(ScatterMask(store, Name("surface_mask_scatter_test.Never"), Asking(1.0f), points) == 0);
	CHECK(points.empty());
}

TEST_CASE("a slope of any lean takes as many points as level ground", "[scene][surface-masks]") {
	const auto on = [](float lean, float turn) {
		Store store("surface_mask_scatter.slope");
		const Entity block = Block(
			store, {40.0f, 2.0f, 40.0f}, CFrame::Angles(0.0f, turn, 0.0f) * CFrame::Angles(0.0f, 0.0f, lean)
		);
		REQUIRE(FillSurface(store, block, GRASS, 1.0f).Surfaces == 1);
		return static_cast<double>(Scatter(store, Asking(0.2f)).size());
	};
	const double level = on(0.0f, 0.0f);
	REQUIRE(level > 30000.0);
	// Along these, sums and differences of whole cells stay the same.
	constexpr float EIGHTH = std::numbers::pi_v<float> / 4.0f;
	for (const float lean : {-EIGHTH, EIGHTH})
		for (const float turn : {0.0f, EIGHTH, 2.0f * EIGHTH})
			CHECK(on(lean, turn) == Approx(level).epsilon(0.25));
}

TEST_CASE("parts lying on each other scatter as one and cost as many", "[scene][surface-masks]") {
	Store single("surface_mask_scatter.single"), stacked("surface_mask_scatter.stacked");
	const auto add = [](Store &store, const CFrame &frame) {
		const Entity block = Block(store, {16.0f, 1.0f, 16.0f}, frame);
		REQUIRE(FillSurface(store, block, GRASS, 1.0f, UP).Surfaces == 1);
	};
	add(single, {});
	for (int height = 0; height < 60; height++)
		add(stacked, {});
	const auto began = std::chrono::steady_clock::now();
	const std::vector<SurfacePoint> one = Scatter(single, Asking(0.5f)), all = Scatter(stacked, Asking(0.5f));
	CHECK(one.size() > 400);
	CHECK(KeysOf(all) == KeysOf(one));
	for (size_t index = 0; index < std::min(one.size(), all.size()); index++)
		CHECK(one[index].Position == all[index].Position);

	// A floor laid again a millimetre off is thinned like one, and many of them are
	// refused before they are compared.
	const auto floors = [&](int count) {
		Store store("surface_mask_scatter.floors");
		for (int floor = 0; floor < count; floor++) {
			const float by = static_cast<float>(floor) * 1e-3f;
			add(store, CFrame(Vector3{by, by, by}));
		}
		return Scatter(store, Asking(0.5f)).size();
	};
	CHECK(floors(2) > one.size() * 9 / 10);
	CHECK(floors(5) > one.size() * 9 / 10);
	CHECK(floors(25) == 0);

	// Almost on each other, no two places are the same, and what would be more
	// pairs than a call looks at gives nothing instead.
	Store near("surface_mask_scatter.near");
	for (int height = 0; height < 200; height++)
		add(near, CFrame(Vector3{0.0f, static_cast<float>(height) * 1e-3f, 0.0f}));
	CHECK(Scatter(near, Asking(0.2f)).empty());
	CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(30));
}
