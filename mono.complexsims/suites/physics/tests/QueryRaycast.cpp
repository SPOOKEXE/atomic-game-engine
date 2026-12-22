// `physics::Raycast`, `RaycastBatch` and `PhysicsQueryParams` against a brute-force
// exact test of every collider, on both dynamic index modes.
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Observation.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/testing/Suite.hpp>

// Private: the brute-force oracle runs the same exact shape test the query
// uses, against every collider, and reads which dynamic index answered.
#include "ShapeRay.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

TEST_SUITE_ID("engine.physics.query.raycast")
TEST_DEPENDS("engine.physics.query")
TEST_DEPENDS("engine.spatial.query")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::ColliderHit;
using engine::physics::PhysicsQueryParams;
using engine::physics::PreparePhysicsWorld;
using engine::physics::Raycast;
using engine::physics::RaycastBatch;
using engine::physics::RaycastRequest;
using engine::physics::ShapeInstance;
using engine::physics::SyncQueryIndex;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::ShapeKind;
using engine::scene::Transform;
using engine::spatial::LayerMask;

namespace {
	struct Random {
		uint64_t State;
		float Next(float low, float high) {
			State = State * 6364136223846793005ull + 1442695040888963407ull;
			return low + (high - low) * static_cast<float>(State >> 40) / static_cast<float>(1ull << 24);
		}
	};

	Entity Place(
		Store &store,
		const CFrame &frame,
		ShapeKind shape,
		const Vector3 &extent,
		bool moving,
		LayerMask layer = LayerMask::Only(0),
		bool trigger = false
	) {
		const Entity entity = store.Create();
		store.Set<Transform>(entity, Transform{frame});
		Collider collider;
		collider.Shape = shape;
		collider.Extent = extent;
		collider.Layer = layer;
		collider.Trigger = trigger;
		store.Set<Collider>(entity, collider);
		if (moving) store.Set<Motion>(entity, Motion{});
		return entity;
	}

	// Records the physics stages, so a case can ask which index it just read.
	void Index(Store &store) {
		store.AskHooks(engine::core::HookConsumer::Host, engine::core::HookFamily::Physics);
		engine::physics::SyncBroadphase(store);
		engine::physics::BroadPhase(store);
	}

	bool TreeActive(const Store &store) {
		return engine::physics::LastPhysicsValue(store, engine::physics::PhysicsField::TreeActive) == 1u;
	}

	// Every queryable collider tested exactly from the ray's own origin.
	struct Expected {
		std::optional<ColliderHit> Nearest;
		// The gap to the next distinct collider, so a near tie is not a failure.
		float Margin = 1e30f;
	};

	Expected BruteForce(Store &store, const Ray &ray, float maxDistance, LayerMask mask) {
		Expected expected;
		float second = 1e30f;
		store.Each<Transform, Collider>([&](Entity entity,
											const Transform &transform,
											const Collider &collider) {
			if (!collider.CanQuery || !collider.Layer.Overlaps(mask)) return;
			const engine::physics::ShapeHit hit = engine::physics::IntersectRayShape(
				ShapeInstance{transform.Frame, collider.Extent, collider.Shape}, ray, maxDistance
			);
			if (!hit.Touched) return;
			if (!expected.Nearest || hit.Distance < expected.Nearest->Distance) {
				if (expected.Nearest) second = expected.Nearest->Distance;
				expected.Nearest = ColliderHit{entity, hit.Distance, ray.PointAt(hit.Distance), hit.Normal};
			} else {
				second = std::min(second, hit.Distance);
			}
		});
		if (expected.Nearest) expected.Margin = second - expected.Nearest->Distance;
		return expected;
	}

	std::vector<Entity> RandomScene(Store &store, uint64_t seed) {
		constexpr std::array<ShapeKind, 4> SHAPES{
			ShapeKind::Box, ShapeKind::Sphere, ShapeKind::Cylinder, ShapeKind::Capsule
		};
		Random random{seed};
		std::vector<Entity> placed;
		for (int index = 0; index < 400; index++) {
			const Vector3 position{random.Next(-30, 30), random.Next(-6, 6), random.Next(-30, 30)};
			const CFrame frame =
				CFrame{position} * CFrame::Angles(random.Next(-3, 3), random.Next(-3, 3), random.Next(-3, 3));
			const ShapeKind shape = SHAPES[static_cast<size_t>(index) % SHAPES.size()];
			const Vector3 extent{random.Next(0.1f, 2.0f), random.Next(0.1f, 2.0f), random.Next(0.1f, 2.0f)};
			const LayerMask layer = LayerMask::Only(static_cast<uint32_t>(index % 3));
			placed.push_back(Place(store, frame, shape, extent, index % 2 == 0, layer));
		}
		return placed;
	}

	void CheckAgainstBruteForce(Store &store, uint64_t seed) {
		Random random{seed * 977};
		size_t hits = 0;
		for (int cast = 0; cast < 300; cast++) {
			const Vector3 origin{random.Next(-45, 45), random.Next(-10, 10), random.Next(-45, 45)};
			const Vector3 toward{random.Next(-1, 1), random.Next(-1, 1), random.Next(-1, 1)};
			if (toward.MagnitudeSquared() < 1e-3f) continue;
			const Ray ray{origin, toward.Unit()};
			const float reach = cast % 4 == 0 ? 500.0f : random.Next(0.5f, 60.0f);
			const LayerMask mask = cast % 5 == 0 ? LayerMask::Only(1) : LayerMask::All();

			const Expected expected = BruteForce(store, ray, reach, mask);
			const std::optional<ColliderHit> actual = Raycast(store, ray, reach, {.Mask = mask});
			REQUIRE(actual.has_value() == expected.Nearest.has_value());
			if (!actual) continue;
			hits++;
			CHECK(actual->Distance == Approx(expected.Nearest->Distance).margin(1e-3f));
			if (expected.Margin > 1e-2f) {
				CHECK(actual->Owner == expected.Nearest->Owner);
				CHECK((actual->Normal - expected.Nearest->Normal).Magnitude() < 1e-2f);
			}
			CHECK((actual->Position - ray.PointAt(actual->Distance)).Magnitude() < 1e-3f);
		}
		CHECK(hits > 30);
	}
}

TEST_CASE("raycasts match a brute-force exact scan through both dynamic indexes", "[physics][query]") {
	for (uint64_t seed : {3ull, 11ull}) {
		Store store("query.raycast.random");
		PreparePhysicsWorld(store, 4.0f);
		const std::vector<Entity> placed = RandomScene(store, seed);
		Index(store);
		REQUIRE(TreeActive(store));
		CheckAgainstBruteForce(store, seed);

		// Every mover escapes its fat bound at once, which drops the tree for
		// the rebuilt grid on the next synchronisation.
		for (const Entity entity : placed) {
			if (!store.Has<Motion>(entity)) continue;
			Transform moved = *store.Get<Transform>(entity);
			moved.Frame = CFrame{Vector3{3.0f, 0.0f, 0.0f}} * moved.Frame;
			store.Set<Transform>(entity, moved);
		}
		Index(store);
		REQUIRE_FALSE(TreeActive(store));
		CheckAgainstBruteForce(store, seed);

		// Indexed for queries alone a world leaves its tree and makes no other,
		// though nothing moves, and a step may follow.
		Store replica("query.raycast.replica");
		PreparePhysicsWorld(replica, 4.0f);
		RandomScene(replica, seed);
		Index(replica);
		REQUIRE(TreeActive(replica));
		for (int tick = 0; tick < 3; tick++) {
			SyncQueryIndex(replica);
			REQUIRE_FALSE(TreeActive(replica));
		}
		CheckAgainstBruteForce(replica, seed);
		Index(replica);
		CheckAgainstBruteForce(replica, seed);
	}
}

TEST_CASE("a filter passes the ray through ignored, rejected and trigger colliders", "[physics][query]") {
	Store store("query.raycast.filter");
	PreparePhysicsWorld(store, 4.0f);
	const Vector3 half{0.5f, 0.5f, 0.5f};
	const Entity first = Place(store, CFrame{Vector3{2, 0, 0}}, ShapeKind::Box, half, true);
	const Entity second = Place(store, CFrame{Vector3{4, 0, 0}}, ShapeKind::Box, half, false);
	const Entity water =
		Place(store, CFrame{Vector3{6, 0, 0}}, ShapeKind::Box, half, false, LayerMask::Only(0), true);
	const Entity tagged = Place(store, CFrame{Vector3{8, 0, 0}}, ShapeKind::Sphere, half, true);
	const Entity wall = Place(store, CFrame{Vector3{10, 0, 0}}, ShapeKind::Box, half, false);
	store.Set<Motion>(tagged, Motion{Vector3{0, 1, 0}, Vector3{}});
	Index(store);

	const Ray ray{Vector3::Zero, Vector3::XAxis};
	CHECK(Raycast(store, ray, 20.0f)->Owner == first);

	const std::array<Entity, 2> ignore{second, first};
	PhysicsQueryParams filter{.Ignore = ignore};
	CHECK(Raycast(store, ray, 20.0f, filter)->Owner == water);

	filter.Triggers = engine::physics::QueryTriggers::Exclude;
	CHECK(Raycast(store, ray, 20.0f, filter)->Owner == tagged);

	// The predicate sees each candidate, so one cast walks past every rejected
	// collider and still finds the wall behind them.
	filter.Accept = [](const Store &reader, Entity collider) {
		return reader.Get<Motion>(collider) == nullptr || reader.Get<Motion>(collider)->Linear.Y == 0.0f;
	};
	const std::optional<ColliderHit> hit = Raycast(store, ray, 20.0f, filter);
	REQUIRE(hit.has_value());
	CHECK(hit->Owner == wall);
	CHECK(hit->Distance == Approx(9.5f));
	CHECK(hit->Normal.X == Approx(-1.0f));
}

TEST_CASE("raycast edge cases answer the documented conventions", "[physics][query]") {
	Store store("query.raycast.edges");
	PreparePhysicsWorld(store, 4.0f);
	const Entity box = Place(store, CFrame{}, ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}, false);
	Index(store);

	SECTION("a ray starting inside reports zero") {
		const std::optional<ColliderHit> inside =
			Raycast(store, Ray{Vector3{0.1f, 0, 0}, Vector3::XAxis}, 5.0f);
		REQUIRE(inside.has_value());
		CHECK(inside->Owner == box);
		CHECK(inside->Distance == 0.0f);
	}
	SECTION("a zero reach or a zero direction finds nothing") {
		CHECK_FALSE(Raycast(store, Ray{Vector3{-2, 0, 0}, Vector3::XAxis}, 0.0f).has_value());
		CHECK_FALSE(Raycast(store, Ray{Vector3{-2, 0, 0}, Vector3{}}, 5.0f).has_value());
	}
	SECTION("a reach ending short of the surface finds nothing, one past it finds the face") {
		CHECK_FALSE(Raycast(store, Ray{Vector3{-2, 0, 0}, Vector3::XAxis}, 1.49f).has_value());
		CHECK(Raycast(store, Ray{Vector3{-2, 0, 0}, Vector3::XAxis}, 1.51f)->Distance == Approx(1.5f));
	}
	SECTION("a ray grazing along a face plane agrees with the exact test") {
		const Ray grazing{Vector3{-2, 0.5f, 0}, Vector3::XAxis};
		const std::optional<ColliderHit> hit = Raycast(store, grazing, 5.0f);
		const engine::physics::ShapeHit exact = engine::physics::IntersectRayShape(
			ShapeInstance{CFrame{}, Vector3{0.5f, 0.5f, 0.5f}, ShapeKind::Box}, grazing, 5.0f
		);
		REQUIRE(hit.has_value() == exact.Touched);
		if (hit) CHECK(hit->Distance == Approx(exact.Distance));
	}
	SECTION("a ray a thousand kilometres long keeps centimetre precision at the surface") {
		// 0.513 is not a float multiple of the 0.0625 spacing at a million
		// metres, so an exact test run from the far origin lands on the
		// nearest representable distance and misses the top by about 13 mm.
		Store tall("query.raycast.far");
		PreparePhysicsWorld(tall, 4.0f);
		Place(tall, CFrame{Vector3{0, 0.013f, 0}}, ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}, false);
		Index(tall);
		const std::optional<ColliderHit> hit =
			Raycast(tall, Ray{Vector3{0, 1.0e6f, 0}, Vector3{0, -1, 0}}, 2.0e6f);
		REQUIRE(hit.has_value());
		CHECK(hit->Position.Y == Approx(0.513f).margin(1e-4f));
		CHECK(hit->Normal.Y == Approx(1.0f));
		CHECK(hit->Distance == Approx(1.0e6f - 0.513f).margin(0.07f));
	}
}

TEST_CASE("a batch answers each ray exactly as a single cast does", "[physics][query]") {
	Store store("query.raycast.batch");
	PreparePhysicsWorld(store, 4.0f);
	RandomScene(store, 5);
	Index(store);

	// Past the dispatch floor, so the pool splits the batch when it has workers.
	Random random{19};
	std::vector<RaycastRequest> rays(1000);
	for (RaycastRequest &request : rays) {
		const Vector3 toward{random.Next(-1, 1), random.Next(-0.5f, 0.5f), random.Next(-1, 1)};
		request.Ray = Ray{Vector3{random.Next(-40, 40), 0, random.Next(-40, 40)}, toward.Unit()};
		request.MaxDistance = random.Next(1, 80);
	}
	std::vector<std::optional<ColliderHit>> hits(rays.size());
	RaycastBatch(store, rays, {}, hits);

	size_t found = 0;
	for (size_t at = 0; at < rays.size(); at++) {
		const std::optional<ColliderHit> single = Raycast(store, rays[at].Ray, rays[at].MaxDistance);
		REQUIRE(hits[at].has_value() == single.has_value());
		if (!single) continue;
		found++;
		CHECK(hits[at]->Owner == single->Owner);
		CHECK(hits[at]->Distance == single->Distance);
	}
	CHECK(found > 100);

	// A short output span casts only the rays it has room for.
	std::array<std::optional<ColliderHit>, 2> few{};
	RaycastBatch(store, rays, {}, few);
	CHECK(few[0].has_value() == hits[0].has_value());
}
