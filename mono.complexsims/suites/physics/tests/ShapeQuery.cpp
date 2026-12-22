// Overlaps, shape casts, nearest points and their batches, against the real
// collider shapes.

#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/QueryPassThrough.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.physics.shapequery")
TEST_DEPENDS("engine.physics.query")
TEST_DEPENDS("engine.physics.convexquery")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Name;
using core::Vector3;
using ecs::Entity;
using physics::ColliderHit;
using physics::PhysicsQueryParams;
using scene::ShapeKind;

namespace {
	constexpr float SKIN = 0.0006f;

	struct Random {
		uint64_t State;
		float Next(float low, float high) {
			State = State * 6364136223846793005ull + 1442695040888963407ull;
			return low + (high - low) * static_cast<float>(State >> 40) / static_cast<float>(1ull << 24);
		}
	};

	std::vector<Vector3> Corners(const Vector3 &half) {
		std::vector<Vector3> corners;
		for (int at = 0; at < 8; at++)
			corners.push_back(
				{at & 1 ? half.X : -half.X, at & 2 ? half.Y : -half.Y, at & 4 ? half.Z : -half.Z}
			);
		return corners;
	}

	// A flat sheet in the local YZ plane, cut into many small triangles.
	collision::TriangleMesh Sheet(float half, int cells) {
		std::vector<Vector3> points;
		std::vector<uint32_t> indices;
		const float step = 2.0f * half / static_cast<float>(cells);
		for (int y = 0; y <= cells; y++)
			for (int z = 0; z <= cells; z++)
				points.push_back(
					{0.0f, -half + step * static_cast<float>(y), -half + step * static_cast<float>(z)}
				);
		const auto at = [&](int y, int z) { return static_cast<uint32_t>(y * (cells + 1) + z); };
		for (int y = 0; y < cells; y++)
			for (int z = 0; z < cells; z++)
				for (const uint32_t index :
					 {at(y, z), at(y + 1, z), at(y + 1, z + 1), at(y, z), at(y + 1, z + 1), at(y, z + 1)})
					indices.push_back(index);
		return collision::BuildTriangleMesh(points, indices);
	}

	struct World {
		ecs::Store Store{"physics.shapequery"};

		World() {
			physics::PreparePhysicsWorld(Store, 4.0f);
			scene::CollisionShapes shapes;
			shapes.SetHull(Name("test.crate"), collision::BuildConvexHull(Corners({0.5f, 0.5f, 0.5f})));
			shapes.SetMesh(Name("test.sheet"), Sheet(20.0f, 80));
			Store.SetResource(std::move(shapes));
		}

		Entity Put(const scene::Collider &collider, const CFrame &frame) {
			const Entity entity = Store.Create();
			Store.Set(entity, scene::Transform{frame});
			Store.Set(entity, collider);
			return entity;
		}

		void Index() {
			physics::SyncBroadphase(Store);
			physics::BroadPhase(Store);
		}
	};

	scene::Collider Shape(ShapeKind kind, const Vector3 &extent = {0.5f, 0.5f, 0.5f}) {
		scene::Collider collider;
		collider.Shape = kind;
		collider.Extent = extent;
		if (kind == ShapeKind::Hull) collider.Geometry = Name("test.crate");
		if (kind == ShapeKind::Mesh) {
			collider.Geometry = Name("test.sheet");
			collider.Extent = {0.0f, 20.0f, 20.0f};
		}
		return collider;
	}

	constexpr ShapeKind SOLIDS[] = {
		ShapeKind::Box, ShapeKind::Sphere, ShapeKind::Cylinder, ShapeKind::Capsule, ShapeKind::Hull
	};

	bool Same(const std::optional<ColliderHit> &a, const std::optional<ColliderHit> &b) {
		if (a.has_value() != b.has_value()) return false;
		return !a || (a->Owner == b->Owner && a->Distance == b->Distance && a->Position == b->Position &&
					  a->Normal == b->Normal && a->StartsInside == b->StartsInside &&
					  a->Approximate == b->Approximate);
	}
}

TEST_CASE("every solid lands on every shape where their surfaces meet", "[physics][query][shapequery]") {
	for (const ShapeKind target :
		 {ShapeKind::Box,
		  ShapeKind::Sphere,
		  ShapeKind::Cylinder,
		  ShapeKind::Capsule,
		  ShapeKind::Hull,
		  ShapeKind::Mesh}) {
		World world;
		const bool sheet = target == ShapeKind::Mesh;
		// Every solid reaches half a metre along X; the sheet has no thickness.
		const float face = sheet ? 0.0f : 0.5f;
		const Entity near = world.Put(Shape(target), CFrame{Vector3{30, 0, 0}});
		const Entity far = world.Put(Shape(target), CFrame{Vector3{3000, 0, 0}});
		world.Index();
		for (const ShapeKind moving : SOLIDS) {
			CAPTURE(static_cast<int>(target), static_cast<int>(moving));
			const auto hit = physics::ShapeCast(world.Store, Shape(moving), CFrame{}, Vector3{4000, 0, 0});
			REQUIRE(hit.has_value());
			CHECK(hit->Owner == near);
			CHECK(hit->Distance == Approx(30.0f - face - 0.5f).margin(SKIN));
			CHECK(hit->Position.X == Approx(30.0f - face).margin(SKIN));
			CHECK(hit->Normal.X == Approx(-1.0f).margin(0.01f));
			CHECK_FALSE(hit->StartsInside);

			std::array<ColliderHit, 4> all;
			const auto found =
				physics::ShapeCastAll(world.Store, Shape(moving), CFrame{}, Vector3{4000, 0, 0}, {}, all);
			REQUIRE(found.Written == 2);
			CHECK_FALSE(found.Overflowed);
			CHECK(all[0].Owner == near);
			CHECK(all[1].Owner == far);
			// Three kilometres out and still as fine as the float holding it.
			CHECK(all[1].Distance == Approx(3000.0f - face - 0.5f).margin(0.002f));

			CHECK_FALSE(physics::ShapeCast(world.Store, Shape(moving), CFrame{}, {28.4f, 0, 0}).has_value());
			const auto inside =
				physics::ShapeCast(world.Store, Shape(moving), CFrame{Vector3{29.7f, 0, 0}}, {5, 0, 0});
			REQUIRE(inside.has_value());
			CHECK(inside->StartsInside);
			CHECK(inside->Distance == 0.0f);

			std::array<Entity, 4> touched{};
			const CFrame beside{Vector3{30.0f - face - 0.4f, 0, 0}};
			CHECK(physics::OverlapShape(world.Store, Shape(moving), beside, {}, touched).Written == 1);
			const CFrame clear{Vector3{30.0f - face - 0.6f, 0, 0}};
			CHECK(physics::OverlapShape(world.Store, Shape(moving), clear, {}, touched).Written == 0);
		}
	}

	// A crate on the floor and against a wall slides without meeting either,
	// and meets both when it is pushed into them.
	{
		World room;
		const Entity floor = room.Put(Shape(ShapeKind::Box, {50, 0.5f, 50}), CFrame{Vector3{0, -0.5f, 0}});
		const Entity wall = room.Put(Shape(ShapeKind::Box, {0.5f, 5, 50}), CFrame{Vector3{1, 5, 0}});
		room.Index();
		for (const ShapeKind moving : SOLIDS) {
			CAPTURE(static_cast<int>(moving));
			const scene::Collider body =
				Shape(moving, {0.5f, moving == ShapeKind::Capsule ? 0.0f : 0.5f, 0.5f});
			const CFrame corner{Vector3{0, 0.5f, 0}};
			CHECK_FALSE(physics::ShapeCast(room.Store, body, corner, {0, 0, 20}).has_value());
			CHECK_FALSE(physics::ShapeCast(room.Store, body, corner, {-20, 5, 0}).has_value());
			CHECK_FALSE(physics::ShapeCast(room.Store, body, corner, {}).has_value());
			const auto sunk = physics::ShapeCast(room.Store, body, CFrame{Vector3{0, 0.3f, 0}}, {});
			REQUIRE(sunk.has_value());
			CHECK(sunk->Owner == floor);
			CHECK(sunk->StartsInside);
			const auto down = physics::ShapeCast(room.Store, body, corner, {0, -1, 0});
			REQUIRE(down.has_value());
			CHECK(down->Owner == floor);
			const auto side = physics::ShapeCast(room.Store, body, corner, {1, 0, 0});
			REQUIRE(side.has_value());
			CHECK(side->Owner == wall);
		}
	}

	// A slanted path crosses hundreds of the sheet's triangles' bounds.
	World world;
	(void)world.Put(Shape(ShapeKind::Mesh), CFrame{Vector3{10, 0, 0}});
	world.Index();
	const auto grazing =
		physics::ShapeCast(world.Store, Shape(ShapeKind::Sphere), CFrame{Vector3{0, -18, 0}}, {12, 36, 0});
	REQUIRE(grazing.has_value());
	CHECK(
		grazing->Distance == Approx(9.5f / 12.0f * std::sqrt(12.0f * 12.0f + 36.0f * 36.0f)).margin(0.002f)
	);

	// Neither a soup nor a broken number can be asked with.
	CHECK_FALSE(physics::ShapeCast(world.Store, Shape(ShapeKind::Mesh), CFrame{}, {20, 0, 0}).has_value());
	const float broken = std::numeric_limits<float>::quiet_NaN();
	CHECK_FALSE(physics::ShapeCast(world.Store, Shape(ShapeKind::Box), CFrame{}, {broken, 0, 0}).has_value());
	std::array<Entity, 1> found{};
	CHECK(
		physics::OverlapShape(world.Store, Shape(ShapeKind::Box, {broken, 1, 1}), CFrame{}, {}, found)
			.Written == 0
	);
}

TEST_CASE("a cast that only just meets or misses says which, and where", "[physics][query][shapequery]") {
	// Distance from a point to each solid, worked here in doubles. A ball past a
	// solid and that solid past the ball are the same path seen from either.
	const Vector3 half{0.7f, 0.9f, 0.5f};
	const auto away = [&](ShapeKind kind, double x, double y, double z) {
		const double up = std::max(std::abs(y) - double(half.Y), 0.0);
		switch (kind) {
		case ShapeKind::Sphere:
			return std::sqrt(x * x + y * y + z * z) - double(half.X);
		case ShapeKind::Capsule:
			return std::sqrt(x * x + up * up + z * z) - double(half.X);
		case ShapeKind::Cylinder: {
			const double out = std::max(std::hypot(x, z) - double(half.X), 0.0);
			return std::hypot(out, up);
		}
		default: {
			const Vector3 box = kind == ShapeKind::Hull ? Vector3{0.5f, 0.5f, 0.5f} : half;
			const double dx = std::max(std::abs(x) - double(box.X), 0.0);
			const double dy = std::max(std::abs(y) - double(box.Y), 0.0);
			const double dz = std::max(std::abs(z) - double(box.Z), 0.0);
			return std::sqrt(dx * dx + dy * dy + dz * dz);
		}
		}
	};
	Random random{71};
	size_t wrong = 0, early = 0, late = 0, hits = 0, misses = 0;
	for (const ShapeKind kind : SOLIDS) {
		for (int turn = 0; turn < 120; turn++) {
			const CFrame frame =
				CFrame{Vector3{random.Next(-20, 20), random.Next(-5, 5), random.Next(-20, 20)}} *
				CFrame::Angles(random.Next(-3, 3), random.Next(-3, 3), random.Next(-3, 3));
			const Vector3 direction =
				Vector3{random.Next(-1, 1), random.Next(-1, 1), random.Next(-1, 1)}.Unit();
			const Vector3 side =
				direction.Cross({random.Next(-1, 1), random.Next(-1, 1), random.Next(-1, 1)}).Unit();
			const Vector3 start = side * random.Next(0.2f, 1.2f) - direction * random.Next(4, 12);
			constexpr float LENGTH = 24.0f;
			const auto gap = [&](double t) {
				return away(
					kind,
					double(start.X) + double(direction.X) * t,
					double(start.Y) + double(direction.Y) * t,
					double(start.Z) + double(direction.Z) * t
				);
			};
			// How near the path comes, which is convex along it.
			double low = 0, high = LENGTH;
			for (int step = 0; step < 200; step++) {
				const double left = low + (high - low) / 3, right = high - (high - low) / 3;
				(gap(left) < gap(right) ? high : low) = gap(left) < gap(right) ? right : left;
			}
			const double nearest = gap(low);
			if (nearest < 0.05) continue;

			// The radius that misses, or meets, by this much.
			const float by = random.Next(0.0001f, 0.004f) * (turn % 2 == 0 ? 1.0f : -1.0f);
			const float radius = float(nearest) + by;
			const scene::Collider ball = Shape(ShapeKind::Sphere, {radius, radius, radius});
			for (const bool swapped : {false, true}) {
				World world;
				// The solid at rest with the ball moving, or the other way round.
				const scene::Collider solid = Shape(kind, half);
				const CFrame at{frame.PointToWorldSpace(start)};
				(void)world.Put(swapped ? ball : solid, swapped ? at : frame);
				world.Index();
				const Vector3 motion = frame.VectorToWorldSpace(direction) * LENGTH;
				const auto hit = swapped ? physics::ShapeCast(world.Store, solid, frame, motion * -1.0f)
										 : physics::ShapeCast(world.Store, ball, at, motion);
				if (hit.has_value() != (by > 0.0f)) {
					wrong++;
					continue;
				}
				(hit ? hits : misses)++;
				if (!hit) continue;
				// Where it stops the surfaces meet, and it stops the first time.
				if (gap(hit->Distance) - double(radius) > 0.0001) early++;
				if (gap(hit->Distance) - double(radius) < -0.0001) late++;
				if (double(hit->Distance) > low + 0.001) late++;
			}
		}
	}
	CHECK(wrong == 0);
	CHECK(early == 0);
	CHECK(late == 0);
	CHECK(hits > 100);
	CHECK(misses > 100);

	// Two crates a fifth of a millimetre from meeting, and the same from missing.
	for (const float apart : {0.0002f, -0.0002f}) {
		World world;
		(void)world.Put(Shape(ShapeKind::Box), CFrame{});
		world.Index();
		const auto hit = physics::ShapeCast(
			world.Store, Shape(ShapeKind::Box), CFrame{Vector3{-5, 1 + apart, 0}}, {10, 0, 0}
		);
		CHECK(hit.has_value() == (apart < 0.0f));
	}
}

TEST_CASE("one filter means the same to every query", "[physics][query][shapequery]") {
	World world;
	REQUIRE(scene::RegisterCollisionGroup(world.Store, "Ghost") == scene::CollisionGroupStatus::Ok);
	REQUIRE(
		scene::SetCollisionGroupsCollidable(world.Store, "Ghost", "Default", false) ==
		scene::CollisionGroupStatus::Ok
	);
	const auto put = [&](float x) { return world.Put(Shape(ShapeKind::Box), CFrame{Vector3{x, 0, 0}}); };
	const Entity zone = put(2);
	const Entity glass = put(4);
	const Entity leaf = put(6);
	const Entity ghost = put(8);
	const Entity wall = put(10);
	scene::Collider sensed = Shape(ShapeKind::Box);
	sensed.Trigger = true;
	world.Store.Set(zone, sensed);
	world.Store.Set(glass, scene::QueryPassThrough{.Camera = true});
	world.Store.Set(leaf, scene::QueryPassThrough{.Aim = true});
	const spatial::CollisionGroups &groups = scene::CollisionGroupsOf(world.Store);
	scene::Collider haunted = Shape(ShapeKind::Box);
	haunted.Layer = spatial::LayerMask::Only(groups.IndexOf(Name("Ghost")));
	haunted.Mask = groups.MaskFor(groups.IndexOf(Name("Ghost")));
	world.Store.Set(ghost, haunted);
	world.Index();

	const auto expect = [&](PhysicsQueryParams params, std::vector<Entity> wanted) {
		REQUIRE(physics::ResolveQueryParams(world.Store, params) == physics::QueryParamsStatus::Ok);
		const core::Ray ray{Vector3{}, Vector3::XAxis};
		std::array<ColliderHit, 8> hits;
		std::array<Entity, 8> found{};
		const auto owners = [&](size_t count) {
			std::vector<Entity> list;
			for (size_t at = 0; at < count; at++)
				list.push_back(hits[at].Owner);
			return list;
		};
		CHECK(owners(physics::RaycastAll(world.Store, ray, 20, params, hits).Written) == wanted);
		CHECK(
			owners(
				physics::ShapeCastAll(world.Store, Shape(ShapeKind::Sphere), {}, {20, 0, 0}, params, hits)
					.Written
			) == wanted
		);
		const size_t count =
			physics::OverlapBox(world.Store, {{0, -1, -1}, {20, 1, 1}}, params, found).Written;
		CHECK(std::vector<Entity>(found.begin(), found.begin() + static_cast<long>(count)) == wanted);
		const auto first = physics::Raycast(world.Store, ray, 20, params);
		const auto closest = physics::ClosestSurface(world.Store, {}, 20, params);
		REQUIRE(first.has_value() == !wanted.empty());
		REQUIRE(closest.has_value() == !wanted.empty());
		if (first) CHECK(first->Owner == wanted.front());
		if (closest) CHECK(closest->Owner == wanted.front());
	};
	using physics::QueryPurpose;
	using physics::QueryTriggers;
	expect({}, {zone, glass, leaf, ghost, wall});
	expect({.Triggers = QueryTriggers::Exclude}, {glass, leaf, ghost, wall});
	expect({.Triggers = QueryTriggers::Only}, {zone});
	expect({.Purpose = QueryPurpose::Movement}, {glass, leaf, ghost, wall});
	expect({.Purpose = QueryPurpose::Camera}, {leaf, ghost, wall});
	expect({.Purpose = QueryPurpose::Aim}, {glass, ghost, wall});
	expect({.Group = Name("Default")}, {zone, glass, leaf, wall});
	expect({.Group = Name("Ghost")}, {ghost});
	const std::array<Entity, 2> listed{glass, wall};
	expect({.Ignore = listed}, {zone, leaf, ghost});
	expect({.Only = listed}, {glass, wall});
	expect({.Only = std::span<const Entity>{}}, {});

	PhysicsQueryParams bad{.Group = Name("Nobody")};
	CHECK(physics::ResolveQueryParams(world.Store, bad) == physics::QueryParamsStatus::UnknownGroup);
	bad = {.MaximumResults = 0};
	CHECK(physics::ResolveQueryParams(world.Store, bad) == physics::QueryParamsStatus::BadMaximum);
	const std::array<Entity, 2> backwards{wall, glass};
	bad = {.Ignore = backwards};
	CHECK(physics::ResolveQueryParams(world.Store, bad) == physics::QueryParamsStatus::Unsorted);
}

TEST_CASE("nearest points sit on the surface and carry the right sign", "[physics][query][shapequery]") {
	World world;
	const CFrame turned = CFrame{Vector3{3, 1, -2}} * CFrame::Angles(0.4f, -1.1f, 0.7f);
	for (const ShapeKind kind : SOLIDS) {
		const Vector3 extent{0.5f, kind == ShapeKind::Hull ? 0.5f : 0.9f, 0.5f};
		const Entity part = world.Put(Shape(kind, extent), turned);
		const auto ask = [&](const Vector3 &local) {
			const auto found = physics::ClosestPointOn(world.Store, part, turned.PointToWorldSpace(local));
			REQUIRE(found.has_value());
			return *found;
		};
		CAPTURE(static_cast<int>(kind));
		CHECK(ask({2, 0, 0}).SignedDistance == Approx(1.5f));
		CHECK(ask({0.3f, 0, 0}).SignedDistance == Approx(-0.2f));
		Random random{static_cast<uint64_t>(kind) + 5};
		for (int at = 0; at < 200; at++) {
			const Vector3 local{random.Next(-1.5f, 1.5f), random.Next(-2, 2), random.Next(-1.5f, 1.5f)};
			const Vector3 point = turned.PointToWorldSpace(local);
			const auto found = ask(local);
			CHECK(found.Exact);
			CHECK(
				(point - found.Position).Magnitude() == Approx(std::abs(found.SignedDistance)).margin(1e-4f)
			);
			CHECK((found.Position + found.Normal * found.SignedDistance - point).Magnitude() < 1e-3f);
			// The point found is itself on the surface.
			const auto there = physics::ClosestPointOn(world.Store, part, found.Position);
			CHECK(there->SignedDistance == Approx(0.0f).margin(1e-4f));
		}
	}

	// A hull shaped like a crate and a crate agree everywhere.
	const Entity crate = world.Put(Shape(ShapeKind::Box), CFrame{});
	const Entity hull = world.Put(Shape(ShapeKind::Hull), CFrame{});
	Random random{77};
	for (int at = 0; at < 200; at++) {
		const Vector3 point{random.Next(-1, 1), random.Next(-1, 1), random.Next(-1, 1)};
		CHECK(
			physics::ClosestPointOn(world.Store, crate, point)->SignedDistance ==
			Approx(physics::ClosestPointOn(world.Store, hull, point)->SignedDistance).margin(1e-4f)
		);
	}
	// A soup answers from either side and is never negative.
	const Entity sheet = world.Put(Shape(ShapeKind::Mesh), CFrame{Vector3{40, 0, 0}});
	for (const float side : {-3.0f, 3.0f}) {
		const auto found = physics::ClosestPointOn(world.Store, sheet, {40 + side, 2.2f, 1.1f});
		REQUIRE(found.has_value());
		CHECK(found->SignedDistance == Approx(3.0f));
		CHECK(found->Normal.X == Approx(side / 3.0f));
	}

	// What something is made of, asked by where it is.
	world.Store.Set(sheet, scene::Surface{Name("test.ice")});
	world.Index();
	const auto surface = physics::SurfaceAt(world.Store, {40.001f, 5, 5});
	REQUIRE(surface.has_value());
	CHECK(surface->Owner == sheet);
	CHECK(surface->Surface.Material == Name("test.ice"));
	CHECK_FALSE(physics::SurfaceAt(world.Store, {41, 5, 5}).has_value());
}

TEST_CASE("a crowded query drops nothing and a capped one says so", "[physics][query][shapequery]") {
	World world;
	std::vector<Entity> crowd;
	for (int at = 0; at < 1000; at++)
		crowd.push_back(world.Put(Shape(ShapeKind::Sphere), CFrame{Vector3{5, 0, 0}}));
	world.Index();

	std::vector<Entity> found(2000);
	const auto all = physics::OverlapSphere(world.Store, {5, 0, 0}, 1, {}, found);
	CHECK(all.Written == crowd.size());
	CHECK_FALSE(all.Overflowed);
	CHECK(std::equal(crowd.begin(), crowd.end(), found.begin()));

	// Equal distances resolve to the first made, whichever way it is asked.
	const PhysicsQueryParams three{.MaximumResults = 3};
	std::array<ColliderHit, 8> hits;
	for (const auto &result :
		 {physics::RaycastAll(world.Store, {Vector3{}, Vector3::XAxis}, 20, three, hits),
		  physics::ShapeCastAll(world.Store, Shape(ShapeKind::Box), {}, {20, 0, 0}, three, hits)}) {
		CHECK(result.Written == 3);
		CHECK(result.Overflowed);
		CHECK(hits[0].Owner == crowd[0]);
		CHECK(hits[2].Owner == crowd[2]);
	}
	CHECK(physics::ShapeCast(world.Store, Shape(ShapeKind::Box), {}, {20, 0, 0})->Owner == crowd[0]);
}

TEST_CASE(
	"batches answer what single queries do, bit for bit, on any workers", "[physics][query][shapequery]"
) {
	World world;
	Random random{41};
	const auto place = [&](float reach) {
		return CFrame{Vector3{random.Next(-reach, reach), random.Next(-4, 4), random.Next(-reach, reach)}} *
			   CFrame::Angles(random.Next(-3, 3), random.Next(-3, 3), random.Next(-3, 3));
	};
	for (int at = 0; at < 600; at++) {
		const Entity part = world.Put(
			Shape(
				SOLIDS[at % 5], {random.Next(0.2f, 1.5f), random.Next(0.2f, 1.5f), random.Next(0.2f, 1.5f)}
			),
			place(40)
		);
		if (at % 2 == 0) world.Store.Set(part, scene::Motion{});
	}
	(void)world.Put(Shape(ShapeKind::Mesh), CFrame{Vector3{3, 0, 0}});
	world.Index();

	constexpr size_t COUNT = 600;
	std::vector<physics::RaycastRequest> rays;
	std::vector<physics::ShapeCastRequest> casts;
	std::vector<physics::OverlapRequest> volumes;
	for (size_t at = 0; at < COUNT; at++) {
		const CFrame from = place(45);
		rays.push_back({core::Ray{from.Position, from.LookVector()}, 60});
		casts.push_back({Shape(SOLIDS[at % 5]), from, from.LookVector() * 40.0f});
		volumes.push_back({Shape(SOLIDS[at % 5], {4, 4, 4}), from});
	}
	const PhysicsQueryParams params{.MaximumResults = 6};

	const auto check = [&] {
		std::vector<std::optional<ColliderHit>> first(COUNT), swept(COUNT);
		std::vector<ColliderHit> hits(COUNT * 8);
		std::vector<Entity> found(COUNT * 8);
		std::vector<physics::QueryRange> hitRanges(COUNT), foundRanges(COUNT);
		physics::RaycastBatch(world.Store, rays, params, first);
		physics::ShapeCastBatch(world.Store, casts, params, swept);
		physics::RaycastAllBatch(world.Store, rays, params, hits, hitRanges);
		physics::OverlapBatch(world.Store, volumes, params, found, foundRanges);
		size_t landed = 0, capped = 0;
		for (size_t at = 0; at < COUNT; at++) {
			const auto ray = physics::Raycast(world.Store, rays[at].Ray, 60, params);
			const auto cast =
				physics::ShapeCast(world.Store, casts[at].Shape, casts[at].From, casts[at].Motion, params);
			std::array<ColliderHit, 8> oneHits;
			std::array<Entity, 8> oneFound{};
			const auto all = physics::RaycastAll(world.Store, rays[at].Ray, 60, params, oneHits);
			const auto over =
				physics::OverlapShape(world.Store, volumes[at].Shape, volumes[at].Frame, params, oneFound);
			bool same = Same(first[at], ray) && Same(swept[at], cast) && hitRanges[at].Count == all.Written &&
						hitRanges[at].Overflowed == all.Overflowed && foundRanges[at].Count == over.Written &&
						foundRanges[at].Overflowed == over.Overflowed && hitRanges[at].Begin == at * 8;
			for (size_t hit = 0; same && hit < all.Written; hit++)
				same = Same(hits[at * 8 + hit], oneHits[hit]);
			for (size_t each = 0; same && each < over.Written; each++)
				same = found[at * 8 + each] == oneFound[each];
			// The nearest of everything on the path, however little of it was walked.
			const auto passed = physics::ShapeCastAll(
				world.Store, casts[at].Shape, casts[at].From, casts[at].Motion, params, oneHits
			);
			same = same && Same(cast, passed.Written > 0 ? std::optional(oneHits[0]) : std::nullopt);
			if (!same) FAIL_CHECK("request " << at);
			landed += cast.has_value();
			capped += over.Overflowed;
		}
		CHECK(landed > COUNT / 4);
		CHECK(capped > 0);
	};
	check();
	if (parallel::Jobs::WorkerCount() == 0) {
		parallel::Jobs::Start(3);
		check();
		parallel::Jobs::Stop();
	}
}
