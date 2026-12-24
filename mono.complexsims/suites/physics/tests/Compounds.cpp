// A moving collider that is not convex: a bowl holds a ball, linked rings stay
// linked, and a ray goes through the hole.
//
// The split itself is `engine.collision.compoundhull`'s subject. What is tested
// here is that every way physics asks about a shape sees the hollows.

#include "../../../../mono.engine/collision/tests/fixtures/ConcaveMeshes.hpp"

#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <numbers>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.compounds")
TEST_DEPENDS("engine.collision.compoundhull")
TEST_DEPENDS("engine.scene.compoundshapes")
TEST_DEPENDS("engine.physics.bakedshapes")
TEST_DEPENDS("engine.physics.convexquery")
TEST_DEPENDS("engine.physics.solver")

using Catch::Matchers::WithinAbs;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::ContactManifold;
using engine::physics::PhysicsWorld;
using engine::physics::PreparePhysicsWorld;
using engine::physics::Raycast;
using engine::scene::Collider;
using engine::scene::CollisionShapes;
using engine::scene::Motion;
using engine::scene::RigidBody;
using engine::scene::ShapeKind;
using engine::scene::Simulated;
using engine::scene::Transform;

namespace {
	constexpr float QUARTER_TURN = std::numbers::pi_v<float> * 0.5f;
	constexpr float GRAVITY = 9.81f;

	// The ring lies about Y: centre circle of one metre, tube of a quarter.
	constexpr float RING = 1.0f;
	constexpr float TUBE = 0.25f;
	constexpr float BOWL = 1.0f;
	constexpr float WALL = 0.25f;
	// How far a split surface may sit from the mesh it came from. Both meshes
	// are within this; the split's own suite holds the bound tighter.
	constexpr float FIT = 0.09f;

	struct World {
		Store Rows{"physics.compounds"};
		engine::ecs::Scheduler Systems;

		World() {
			PreparePhysicsWorld(Rows, 4.0f);
			engine::physics::RegisterPhysicsSystems(Systems);
			CollisionShapes shapes;
			const auto add = [&shapes](std::string_view name, const concave_fixture::Mesh &mesh) {
				shapes.SetMesh(Name(name), engine::collision::BuildTriangleMesh(mesh.Vertices, mesh.Indices));
			};
			add("ring", concave_fixture::Torus(RING, TUBE));
			add("bowl", concave_fixture::Bowl(BOWL, WALL));
			Rows.SetResource(std::move(shapes));
		}

		Entity Place(const Collider &collider, const CFrame &at, bool anchored) {
			const Entity part = Rows.Create();
			Rows.Set<Transform>(part, Transform{at});
			Rows.Set<Collider>(part, collider);
			Rows.Set<RigidBody>(part, RigidBody{});
			if (!anchored) {
				Rows.Set<Simulated>(part, Simulated{});
				Rows.Set<Motion>(part, Motion{});
			}
			return part;
		}

		Entity Prop(std::string_view mesh, const CFrame &at, bool anchored = false) {
			Collider collider;
			collider.Shape = ShapeKind::Compound;
			collider.Geometry = Name(mesh);
			collider.Extent =
				mesh == "ring" ? Vector3{RING + TUBE, TUBE, RING + TUBE} : Vector3{BOWL, BOWL * 0.5f, BOWL};
			const Entity part = Place(collider, at, anchored);
			(void)engine::scene::RefreshCompoundShapes(Rows);
			return part;
		}

		Entity Ball(float radius, const Vector3 &at) {
			Collider collider;
			collider.Shape = ShapeKind::Sphere;
			collider.Extent = Vector3{radius, radius, radius};
			return Place(collider, CFrame{at}, false);
		}

		Entity Floor(float top) {
			Collider collider;
			collider.Extent = Vector3{20.0f, 1.0f, 20.0f};
			return Place(collider, CFrame{Vector3{0.0f, top - 1.0f, 0.0f}}, true);
		}

		void Run(int ticks, float gravity = GRAVITY) {
			for (int tick = 0; tick < ticks; tick++) {
				Rows.Each<Motion>([gravity](Entity, Motion &motion) { motion.Linear.Y -= gravity / 60.0f; });
				Systems.Tick(Rows, 1.0f / 60.0f);
			}
		}

		void Sync() {
			engine::physics::SyncBroadphase(Rows);
		}

		CFrame At(Entity part) const {
			return Rows.Get<Transform>(part)->Frame;
		}

		float Speed(Entity part) const {
			const Motion *motion = Rows.Get<Motion>(part);
			return motion == nullptr ? 0.0f : motion->Linear.Magnitude();
		}
	};

	// Whether the centre circle of ring `b` passes through the disc of ring `a`
	// an odd number of times, which is what it is for two rings to be linked.
	bool Linked(const CFrame &a, const CFrame &b) {
		constexpr int STEPS = 256;
		const auto on = [&](int step) {
			const float turn = 2.0f * std::numbers::pi_v<float> * float(step % STEPS) / float(STEPS);
			return a.PointToObjectSpace(
				b.PointToWorldSpace(Vector3{RING * std::cos(turn), 0.0f, RING * std::sin(turn)})
			);
		};
		int crossings = 0;
		for (int step = 0; step < STEPS; step++) {
			const Vector3 from = on(step);
			const Vector3 to = on(step + 1);
			if ((from.Y < 0.0f) == (to.Y < 0.0f)) continue;
			const Vector3 middle = (from + to) * 0.5f;
			if (middle.X * middle.X + middle.Z * middle.Z < RING * RING) crossings++;
		}
		return crossings % 2 == 1;
	}
}

TEST_CASE("a ball dropped in a loose bowl rests inside it", "[physics][compounds]") {
	World world;
	world.Floor(-BOWL);
	const Entity bowl = world.Prop("bowl", CFrame{});
	const Entity ball = world.Ball(0.3f, Vector3{0.25f, 0.6f, 0.1f});
	world.Run(360);

	// In the bowl's own frame the ball sits on the inner floor. One hull round
	// the bowl would hold it at the rim, 0.3 up; a soup would let it through.
	const Vector3 inside = world.At(bowl).PointToObjectSpace(world.At(ball).Position);
	CHECK_THAT(inside.Y, WithinAbs(-(BOWL - WALL - 0.3f), FIT));
	CHECK(std::hypot(inside.X, inside.Z) < 0.2f);
	CHECK(world.Speed(ball) < 0.05f);
	CHECK(world.Speed(bowl) < 0.05f);
	// And the bowl still stands on the floor rather than in it.
	CHECK_THAT(world.At(bowl).Position.Y, WithinAbs(0.0f, 0.03f));

	// A pair that touches in several places is one touch: one event a tick,
	// whatever the number of manifolds.
	const Entity low = std::min(bowl, ball, [](Entity a, Entity b) { return a.Id < b.Id; });
	const Entity high = low == bowl ? ball : bowl;
	const PhysicsWorld &physics = *world.Rows.Resource<PhysicsWorld>();
	CHECK(std::ranges::count_if(physics.Events(), [&](const auto &event) {
			  return event.A == low && event.B == high;
		  }) <= 1);
}

TEST_CASE("linked rings hold each other and do not pass through", "[physics][compounds]") {
	World world;
	// One ring is held upright with its axis along Z. The other hangs from it,
	// turned a quarter about Y.
	const Entity held = world.Prop("ring", CFrame::Angles(QUARTER_TURN, 0.0f, 0.0f), true);
	const Entity hung =
		world.Prop("ring", CFrame(Vector3{0.0f, -1.2f, 0.0f}) * CFrame::Angles(0.0f, 0.0f, QUARTER_TURN));
	REQUIRE(Linked(world.At(held), world.At(hung)));
	world.Run(300);
	CHECK(Linked(world.At(held), world.At(hung)));
	// Tube on tube: the hung centre is two inner radii below the held one.
	CHECK_THAT(world.At(hung).Position.Y, WithinAbs(-2.0f * (RING - TUBE), 2.0f * FIT));

	// Thrown down hard enough to cross the tube in a few ticks.
	const std::array<Vector3, 3> throws{
		Vector3{0.0f, -12.0f, 0.0f}, Vector3{9.0f, -6.0f, 0.0f}, Vector3{0.0f, 4.0f, 11.0f}
	};
	for (const Vector3 &velocity : throws) {
		CAPTURE(velocity.X, velocity.Y, velocity.Z);
		world.Rows.Set<Motion>(hung, Motion{velocity, Vector3{0.0f, 3.0f, 2.0f}});
		for (int tick = 0; tick < 120; tick++) {
			world.Run(1);
			REQUIRE(Linked(world.At(held), world.At(hung)));
		}
	}

	// Both loose on a floor, pulled apart: still one chain.
	World loose;
	loose.Floor(-2.0f);
	const Entity left = loose.Prop("ring", CFrame::Angles(QUARTER_TURN, 0.0f, 0.0f));
	const Entity right =
		loose.Prop("ring", CFrame(Vector3{1.0f, 0.0f, 0.0f}) * CFrame::Angles(0.0f, 0.0f, 0.0f));
	REQUIRE(Linked(loose.At(left), loose.At(right)));
	loose.Rows.Set<Motion>(left, Motion{Vector3{-6.0f, 0.0f, 0.0f}, Vector3::Zero});
	loose.Rows.Set<Motion>(right, Motion{Vector3{6.0f, 0.0f, 0.0f}, Vector3::Zero});
	for (int tick = 0; tick < 240; tick++) {
		loose.Run(1);
		REQUIRE(Linked(loose.At(left), loose.At(right)));
	}
	CHECK(loose.At(left).Position.Y > -2.0f);
	CHECK(loose.At(right).Position.Y > -2.0f);
}

TEST_CASE("queries see the hole in a ring", "[physics][compounds]") {
	World world;
	// Away from the origin and turned, so a frame left out anywhere shows.
	const CFrame frame = CFrame(Vector3{3.0f, 2.0f, -1.0f}) * CFrame::Angles(0.4f, 0.9f, -0.3f);
	const Entity ring = world.Prop("ring", frame, true);
	world.Sync();
	const Store &store = world.Rows;
	const auto at = [&frame](float x, float y, float z) { return frame.PointToWorldSpace({x, y, z}); };
	const Vector3 down = frame.VectorToWorldSpace(Vector3{0.0f, -1.0f, 0.0f});

	SECTION("rays") {
		// Through the hole, at the middle and near its edge.
		for (const float out : {0.0f, 0.3f, RING - TUBE - FIT}) {
			CAPTURE(out);
			CHECK_FALSE(Raycast(store, Ray{at(out, 5.0f, 0.0f), down}, 10.0f).has_value());
		}
		// On the tube: the top of it, facing back along the ray.
		for (int step = 0; step < 16; step++) {
			CAPTURE(step);
			const float turn = 2.0f * std::numbers::pi_v<float> * float(step) / 16.0f;
			const auto hit = Raycast(store, Ray{at(std::cos(turn), 5.0f, std::sin(turn)), down}, 10.0f);
			REQUIRE(hit.has_value());
			CHECK(hit->Owner == ring);
			CHECK_THAT(hit->Distance, WithinAbs(5.0f - TUBE, FIT));
			CHECK(hit->Normal.Dot(down) < -0.7f);
		}
		// From inside the hole outward: the inner wall, not zero.
		const auto inner =
			Raycast(store, Ray{at(0.0f, 0.0f, 0.0f), frame.VectorToWorldSpace(Vector3::XAxis)}, 10.0f);
		REQUIRE(inner.has_value());
		CHECK_THAT(inner->Distance, WithinAbs(RING - TUBE, FIT));
		// Past the ring, and stopped short of it.
		CHECK_FALSE(Raycast(store, Ray{at(2.0f, 5.0f, 0.0f), down}, 10.0f).has_value());
		CHECK_FALSE(Raycast(store, Ray{at(RING, 5.0f, 0.0f), down}, 4.0f).has_value());
	}

	SECTION("overlaps and casts") {
		std::array<Entity, 4> found{};
		CHECK(engine::physics::OverlapSphere(store, at(0, 0, 0), 0.6f, {}, found).Written == 0);
		CHECK(engine::physics::OverlapSphere(store, at(0, 0, 0), 0.8f, {}, found).Written == 1);
		CHECK(found[0] == ring);
		CHECK(engine::physics::OverlapSphere(store, at(RING, 0, 0), 0.05f, {}, found).Written == 1);

		// A box through the hole, then the same box wide enough to catch it.
		const CFrame rotation = frame.RotationOnly();
		const CFrame above = CFrame(at(0.0f, 3.0f, 0.0f)) * rotation;
		Collider moving;
		moving.Extent = Vector3{0.3f, 0.3f, 0.3f};
		CHECK(engine::physics::OverlapOrientedBox(store, frame, moving.Extent, {}, found).Written == 0);
		auto sweep = engine::physics::SweepPlacement(store, moving, {}, above, down * 6.0f, {});
		CHECK(sweep.Complete);
		CHECK_FALSE(sweep.Hit);
		moving.Extent = Vector3{0.9f, 0.1f, 0.9f};
		sweep = engine::physics::SweepPlacement(store, moving, {}, above, down * 6.0f, {});
		REQUIRE(sweep.Hit);
		CHECK(sweep.Owner == ring);
		CHECK_THAT(sweep.Fraction * 6.0f, WithinAbs(3.0f - 0.1f - TUBE, 2.0f * FIT));
		CHECK(sweep.Normal.Dot(down) < -0.7f);

		// The ring itself is what moves: onto a post that fits its hole, and
		// onto one that does not.
		World posts;
		Collider post;
		post.Extent = Vector3{0.3f, 2.0f, 0.3f};
		(void)posts.Place(post, CFrame{}, true);
		const Entity template_ = posts.Prop("ring", CFrame{Vector3{50.0f, 0.0f, 0.0f}}, true);
		const Collider hoop = *posts.Rows.Get<Collider>(template_);
		posts.Sync();
		const engine::scene::ColliderGeometry baked =
			engine::scene::ColliderShapes(posts.Rows).Of(template_, hoop);
		const CFrame start{Vector3{0.0f, 4.0f, 0.0f}};
		const Vector3 drop{0.0f, -4.0f, 0.0f};
		CHECK_FALSE(engine::physics::SweepPlacement(posts.Rows, hoop, baked, start, drop, {}).Hit);
		const auto off = engine::physics::SweepPlacement(
			posts.Rows, hoop, baked, CFrame{Vector3{0.8f, 4.0f, 0.0f}}, drop, {}
		);
		REQUIRE(off.Hit);
		CHECK_THAT(off.Fraction * 4.0f, WithinAbs(2.0f - TUBE, FIT));
	}

	SECTION("first hits, nearest points and batches") {
		// Balls dropped in a row across the ring: the ones over the tube stop on
		// it, the ones over the hole and past the rim fall through.
		constexpr float BALL = 0.2f;
		std::vector<engine::physics::ShapeCastRequest> casts;
		std::vector<engine::physics::RaycastRequest> rays;
		std::vector<engine::physics::OverlapRequest> volumes;
		Collider ball;
		ball.Shape = ShapeKind::Sphere;
		ball.Extent = Vector3{BALL, BALL, BALL};
		for (int step = -20; step <= 20; step++) {
			const float out = float(step) * 0.1f;
			casts.push_back({ball, CFrame{at(out, 3.0f, 0.0f)}, down * 6.0f});
			rays.push_back({Ray{at(out, 3.0f, 0.0f), down}, 6.0f});
			volumes.push_back({ball, CFrame{at(out, 0.0f, 0.0f)}});
		}
		std::vector<std::optional<engine::physics::ColliderHit>> dropped(casts.size()), traced(rays.size());
		std::vector<Entity> inside(volumes.size() * 2);
		std::vector<engine::physics::QueryRange> ranges(volumes.size());
		engine::physics::ShapeCastBatch(store, casts, {}, dropped);
		engine::physics::RaycastBatch(store, rays, {}, traced);
		engine::physics::OverlapBatch(store, volumes, {}, inside, ranges);
		for (size_t index = 0; index < casts.size(); index++) {
			const float out = std::abs(float(int(index) - 20) * 0.1f);
			CAPTURE(out);
			const float gap = std::abs(out - RING);
			const auto one = engine::physics::ShapeCast(store, ball, casts[index].From, casts[index].Motion);
			REQUIRE(one.has_value() == dropped[index].has_value());
			CHECK(Raycast(store, rays[index].Ray, 6.0f).has_value() == traced[index].has_value());
			CHECK(ranges[index].Count == size_t(ranges[index].Count != 0));
			if (gap < TUBE + BALL - 0.15f) {
				REQUIRE(one.has_value());
				CHECK(one->Owner == ring);
				CHECK(one->Distance == dropped[index]->Distance);
				CHECK(one->Position == dropped[index]->Position);
				const float rest = std::sqrt((TUBE + BALL) * (TUBE + BALL) - gap * gap);
				CHECK_THAT(one->Distance, WithinAbs(3.0f - rest, 2.0f * FIT));
				CHECK(one->Normal.Dot(down) < -0.4f);
				CHECK(ranges[index].Count == 1);
				CHECK(inside[ranges[index].Begin] == ring);
			} else if (gap > TUBE + BALL + FIT) {
				CHECK_FALSE(one.has_value());
				CHECK(ranges[index].Count == 0);
			}
		}

		// The nearest surface from the middle of the hole is the inner wall, and
		// a point in the tube is inside.
		const auto middle = engine::physics::ClosestSurface(store, at(0.1f, 0.0f, 0.0f), 3.0f);
		REQUIRE(middle.has_value());
		CHECK(middle->Owner == ring);
		CHECK_THAT(middle->SignedDistance, WithinAbs(RING - TUBE - 0.1f, FIT));
		const auto within = engine::physics::ClosestSurface(store, at(RING, 0.0f, 0.0f), 3.0f);
		REQUIRE(within.has_value());
		// The depth there is the least it can be, since the surface found may be a
		// seam between two hulls.
		CHECK(within->SignedDistance < 0.0f);
		CHECK(within->SignedDistance > -TUBE - FIT);
		CHECK_FALSE(within->Exact);

		// A ring cast as the moving shape, over a ball that fits its hole and one
		// that stands under its tube.
		const Collider hoop = *store.Get<Collider>(ring);
		World balls;
		(void)balls.Prop("ring", CFrame{Vector3{50.0f, 0.0f, 0.0f}}, true);
		const Entity middleBall = balls.Ball(0.3f, Vector3{0.0f, 0.0f, 0.0f});
		const Entity rimBall = balls.Ball(0.3f, Vector3{RING, -2.0f, 0.0f});
		balls.Sync();
		const CFrame start{Vector3{0.0f, 3.0f, 0.0f}};
		const auto landed = engine::physics::ShapeCast(balls.Rows, hoop, start, Vector3{0.0f, -6.0f, 0.0f});
		REQUIRE(landed.has_value());
		CHECK(landed->Owner == rimBall);
		CHECK_THAT(landed->Distance, WithinAbs(5.0f - TUBE - 0.3f, FIT));
		std::array<Entity, 4> found{};
		CHECK(engine::physics::OverlapShape(balls.Rows, hoop, CFrame{}, {}, found).Written == 0);
		const CFrame aside{Vector3{RING, 0.0f, 0.0f}};
		REQUIRE(engine::physics::OverlapShape(balls.Rows, hoop, aside, {}, found).Written == 1);
		CHECK(found[0] == middleBall);
	}
}

TEST_CASE("a fast body does not pass through a thin wall of hulls", "[physics][compounds]") {
	World world;
	const Entity bowl = world.Prop("bowl", CFrame{}, true);
	const Entity ball = world.Ball(0.05f, Vector3{0.0f, 1.0f, 0.0f});
	// Ten metres a tick: the wall is a fortieth of that.
	world.Sync();
	world.Rows.Set<Motion>(ball, Motion{Vector3{0.0f, -600.0f, 0.0f}, Vector3::Zero});
	world.Run(30);
	const Vector3 inside = world.At(bowl).PointToObjectSpace(world.At(ball).Position);
	CHECK(inside.Y > -BOWL);

	// And a thrown bowl stops at a wall no thicker than its own.
	World thrown;
	Collider wall;
	wall.Extent = Vector3{0.02f, 5.0f, 5.0f};
	(void)thrown.Place(wall, CFrame{Vector3{5.0f, 0.0f, 0.0f}}, true);
	const Entity mover = thrown.Prop("bowl", CFrame{});
	thrown.Sync();
	thrown.Rows.Set<Motion>(mover, Motion{Vector3{300.0f, 0.0f, 0.0f}, Vector3::Zero});
	thrown.Run(10);
	CHECK(thrown.At(mover).Position.X < 5.0f);
}

TEST_CASE("a heap of concave props fits inside one tick's work", "[physics][compounds]") {
	World world;
	constexpr int SIDE = 6;
	const auto *budget = world.Rows.Resource<engine::physics::PhysicsWorkBudget>();
	for (int index = 0; index < SIDE * SIDE * 7; index++) {
		const Vector3 cell{float(index % SIDE), float(index / (SIDE * SIDE)), float(index / SIDE % SIDE)};
		const Entity prop = world.Prop(
			index % 2 == 0 ? "ring" : "bowl",
			CFrame{Vector3{cell.X * 1.8f, cell.Y * 2.0f, cell.Z * 1.8f}} *
				CFrame::Angles(0.31f * float(index), 0.7f * float(index), 0.0f)
		);
		// Fast enough that the sweep looks at every pair as well.
		world.Rows.Set<Motion>(prop, Motion{Vector3{0.0f, -8.0f, 0.0f}, Vector3{5.0f, 0.0f, 0.0f}});
	}
	world.Run(1);
	CHECK(world.Rows.Resource<PhysicsWorld>()->Pairs().size() > 800);
	CHECK_FALSE(budget->Blocked);
	// Past three quarters the world would start to park bodies.
	CHECK(budget->Used < budget->Limits.WorkPerTick / 4 * 3);
}

TEST_CASE("a concave prop weighs and turns as its hulls do", "[physics][compounds]") {
	World world;
	const Entity bowl = world.Prop("bowl", CFrame{Vector3{0.0f, 0.0f, 0.0f}});
	const Entity ring = world.Prop("ring", CFrame{Vector3{10.0f, 0.0f, 0.0f}});
	const auto *shapes = world.Rows.Resource<CollisionShapes>();
	const Vector3 centre = shapes->FindCompound(Name("bowl"))->Mass.Centre;
	// Half a shell between two radii; its weight is well below its rim.
	const float outer = BOWL, inner = BOWL - WALL;
	const float volume =
		2.0f / 3.0f * std::numbers::pi_v<float> * (outer * outer * outer - inner * inner * inner);
	const float depth = 3.0f / 8.0f * (std::pow(outer, 4.0f) - std::pow(inner, 4.0f)) /
						(outer * outer * outer - inner * inner * inner);
	CHECK_THAT(centre.Y, WithinAbs(-depth, 0.05f));

	// A density weighs the hulls and not the box around them.
	engine::scene::PhysicsProperties dense;
	dense.Custom = true;
	dense.Density = 100.0f;
	const float mass = engine::scene::MassOf(
		*world.Rows.Get<Collider>(bowl),
		*world.Rows.Get<RigidBody>(bowl),
		&dense,
		engine::scene::ColliderShapes(world.Rows),
		bowl
	);
	CHECK_THAT(mass, Catch::Matchers::WithinRel(100.0f * volume, 0.15f));

	// Spun so that its centre of mass stands still, it stands still.
	const Vector3 spin{4.0f, 0.0f, 1.0f};
	world.Rows.Set<Motion>(bowl, Motion{spin.Cross(centre) * -1.0f, spin});
	// A steady torque about the ring's axis speeds it up by its own moment.
	RigidBody turned = *world.Rows.Get<RigidBody>(ring);
	turned.Mass = 3.0f;
	turned.AppliedTorque = Vector3{0.0f, 6.0f, 0.0f};
	world.Rows.Set<RigidBody>(ring, turned);
	world.Run(60, 0.0f);
	CHECK((world.At(bowl).PointToWorldSpace(centre) - centre).Magnitude() < 0.01f);
	CHECK(world.At(bowl).Position.Magnitude() > 0.1f);
	const float moment = 3.0f * (RING * RING + 0.75f * TUBE * TUBE);
	CHECK_THAT(world.Rows.Get<Motion>(ring)->Angular.Y, Catch::Matchers::WithinRel(6.0f / moment, 0.05f));

	// Set down on its side, a bowl rolls back onto its base.
	World floor;
	floor.Floor(-BOWL);
	const Entity tipped = floor.Prop("bowl", CFrame::Angles(0.0f, 0.0f, 0.7f));
	float upright = 0.0f;
	for (int tick = 0; tick < 180; tick++) {
		floor.Run(1);
		upright = std::max(upright, floor.At(tipped).UpVector().Y);
	}
	CHECK(upright > 0.99f);
}

TEST_CASE("a pile of concave props is the same bytes on any worker count", "[physics][compounds]") {
	const auto pile = [](unsigned workers) {
		const unsigned before = engine::parallel::Jobs::WorkerCount();
		engine::parallel::Jobs::Stop();
		if (workers != 0) engine::parallel::Jobs::Start(workers);
		std::vector<CFrame> frames;
		{
			World world;
			world.Floor(0.0f);
			std::vector<Entity> props;
			for (int index = 0; index < 12; index++) {
				const CFrame turn = CFrame::Angles(0.3f * float(index), 0.7f * float(index), 0.0f);
				const Vector3 at{float(index % 3) * 1.6f, 2.0f + float(index / 3) * 1.4f, float(index % 2)};
				props.push_back(world.Prop(index % 2 == 0 ? "ring" : "bowl", CFrame(at) * turn));
			}
			world.Run(45);
			for (const Entity prop : props)
				frames.push_back(world.At(prop));
		}
		engine::parallel::Jobs::Stop();
		if (before != 0) engine::parallel::Jobs::Start(before);
		return frames;
	};
	const std::vector<CFrame> alone = pile(0);
	const std::vector<CFrame> shared = pile(4);
	REQUIRE(alone.size() == shared.size());
	for (size_t index = 0; index < alone.size(); index++) {
		CAPTURE(index);
		CHECK(std::memcmp(&alone[index], &shared[index], sizeof(CFrame)) == 0);
		// Nothing fell through the floor or was thrown out of the pile.
		CHECK(alone[index].Position.Y > 0.0f);
		CHECK(alone[index].Position.Magnitude() < 40.0f);
	}
}
