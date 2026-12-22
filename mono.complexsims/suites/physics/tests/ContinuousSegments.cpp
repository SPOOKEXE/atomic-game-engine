// What a body set to `Continuous` does between two steps: it meets thin things,
// bounces off them in order and goes on, within a fixed number of impacts.

#include "fixtures/ConstraintWorld.hpp"

#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/ContactReport.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/ContactReporting.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.continuous-segments")
// The sweep it shares a step with.
TEST_DEPENDS("engine.physics.continuous")
TEST_DEPENDS("engine.physics.convexquery")
// The rest of the step it hands its bodies to.
TEST_DEPENDS("engine.physics.pipeline")
// What an impact is told as.
TEST_DEPENDS("engine.physics.contactreports")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::PhysicsWorld;
using engine::scene::BodyKind;
using engine::scene::Collider;
using engine::scene::CollisionDetection;
using engine::scene::Motion;
using engine::scene::PhysicsProperties;
using engine::scene::RigidBody;
using engine::scene::ShapeKind;
using engine::scene::Simulated;
using engine::scene::Transform;

namespace {
	constexpr float STEP = 1.0f / 60.0f;
	constexpr float DENSITY = 1000.0f;

	struct Surface {
		float Friction = 0.0f;
		float Elasticity = 0.0f;
	};

	struct World {
		Store Rows{"physics.continuous-segments"};
		engine::ecs::Scheduler Systems;
		bool Started = false;

		World() {
			engine::physics::PreparePhysicsWorld(Rows, 4.0f);
			engine::physics::RegisterPhysicsSystems(Systems);
		}

		Entity Fixed(const Collider &shape, const CFrame &at, Surface surface = {}) {
			const Entity part = Rows.Create();
			Rows.Set<Transform>(part, Transform{at});
			Rows.Set<Collider>(part, shape);
			PhysicsProperties made;
			made.Density = DENSITY;
			made.Friction = surface.Friction;
			made.Elasticity = surface.Elasticity;
			made.Custom = true;
			Rows.Set<PhysicsProperties>(part, made);
			return part;
		}

		// The first body placed builds the still index, which a world's first
		// step does not have yet.
		Entity Body(
			const Collider &shape,
			const CFrame &at,
			const Motion &motion,
			CollisionDetection mode = CollisionDetection::Continuous,
			Surface surface = {}
		) {
			if (!Started) Run(1);
			Started = true;
			const Entity part = Fixed(shape, at, surface);
			RigidBody body;
			body.Detection = mode;
			Rows.Set<RigidBody>(part, body);
			Rows.Set<Motion>(part, motion);
			Rows.Set<Simulated>(part, Simulated{});
			return part;
		}

		Entity Pusher(const Collider &shape, const CFrame &at, const Motion &motion, Surface surface = {}) {
			const Entity part = Body(shape, at, motion, CollisionDetection::Swept, surface);
			Rows.GetMutable<RigidBody>(part)->Kind = BodyKind::Kinematic;
			return part;
		}

		void Run(int steps) {
			for (int step = 0; step < steps; step++)
				Systems.Tick(Rows, STEP);
		}

		const CFrame &Frame(Entity part) const {
			return Rows.Get<Transform>(part)->Frame;
		}
		const Motion &Moving(Entity part) const {
			return *Rows.Get<Motion>(part);
		}
		const PhysicsWorld &Physics() const {
			return *Rows.Resource<PhysicsWorld>();
		}
	};

	Collider Box(const Vector3 &half) {
		Collider shape;
		shape.Extent = half;
		return shape;
	}

	Collider Ball(float radius) {
		Collider shape;
		shape.Shape = ShapeKind::Sphere;
		shape.Extent = Vector3{radius, radius, radius};
		return shape;
	}

	Collider Named(ShapeKind kind, const char *name, const Vector3 &half) {
		Collider shape;
		shape.Shape = kind;
		shape.Geometry = Name(name);
		shape.Extent = half;
		return shape;
	}

	// Turns flat ground into a wall across X.
	CFrame Upright() {
		return CFrame::Angles(0.0f, 0.0f, 0.5f * std::numbers::pi_v<float>);
	}

	engine::collision::TriangleMesh Grid(int cells, float size) {
		std::vector<Vector3> points;
		std::vector<uint32_t> indices;
		const float low = -0.5f * size * static_cast<float>(cells);
		for (int z = 0; z <= cells; z++)
			for (int x = 0; x <= cells; x++)
				points.push_back(
					{low + size * static_cast<float>(x), 0.0f, low + size * static_cast<float>(z)}
				);
		const auto at = [cells](int x, int z) { return static_cast<uint32_t>(z * (cells + 1) + x); };
		for (int z = 0; z < cells; z++)
			for (int x = 0; x < cells; x++)
				for (const uint32_t index :
					 {at(x, z), at(x, z + 1), at(x + 1, z + 1), at(x, z), at(x + 1, z + 1), at(x + 1, z)})
					indices.push_back(index);
		return engine::collision::BuildTriangleMesh(points, indices);
	}

	void BakeShapes(Store &store) {
		std::vector<Vector3> ring;
		for (int corner = 0; corner < 6; corner++) {
			const float turn = static_cast<float>(corner) * std::numbers::pi_v<float> / 3.0f;
			ring.push_back({0.1f * std::cos(turn), -0.1f, 0.1f * std::sin(turn)});
			ring.push_back({0.1f * std::cos(turn), 0.1f, 0.1f * std::sin(turn)});
		}
		const auto cube = [](const Vector3 &half, const Vector3 &at) {
			std::vector<Vector3> corners;
			for (int corner = 0; corner < 8; corner++)
				corners.push_back(
					at + Vector3{
							 corner & 1 ? half.X : -half.X,
							 corner & 2 ? half.Y : -half.Y,
							 corner & 4 ? half.Z : -half.Z,
						 }
				);
			return engine::collision::BuildConvexHull(corners);
		};
		engine::scene::CollisionShapes shapes;
		shapes.SetHull(Name("nut"), engine::collision::BuildConvexHull(ring));
		shapes.SetCompound(
			Name("ell"),
			engine::collision::AssembleCompoundHull(
				{cube({0.2f, 0.05f, 0.05f}, {}), cube({0.05f, 0.2f, 0.05f}, {-0.15f, 0.15f, 0.0f})}
			)
		);
		shapes.SetMesh(Name("sheet"), Grid(20, 1.0f));
		store.SetResource(std::move(shapes));
	}

	class ScopedJobs {
	  public:
		explicit ScopedJobs(unsigned workers) : Previous(engine::parallel::Jobs::WorkerCount()) {
			Use(workers);
		}
		~ScopedJobs() {
			Use(Previous);
		}

	  private:
		static void Use(unsigned workers) {
			engine::parallel::Jobs::Stop();
			if (workers != 0) engine::parallel::Jobs::Start(workers);
		}
		unsigned Previous;
	};
}

TEST_CASE("two fast bodies that graze each other always meet", "[physics][ccd]") {
	// A round surface turns away as it is approached, so a sweep closes on it in
	// ever smaller steps. Wherever in the step it ends, it has to leave a
	// contact behind, and a pair that begins within a hair of touching too.
	constexpr float RADIUS = 0.25f, SPEED = 100.0f, OFFSET = 0.45f;
	const float touch = std::sqrt(4.0f * RADIUS * RADIUS - OFFSET * OFFSET);
	Collider barrel;
	barrel.Shape = ShapeKind::Cylinder;
	barrel.Extent = {RADIUS, RADIUS, RADIUS};
	const CFrame alongZ = CFrame::Angles(0.5f * std::numbers::pi_v<float>, 0.0f, 0.0f);
	const Surface lively{0.0f, 1.0f};
	for (const CollisionDetection mode : {CollisionDetection::Swept, CollisionDetection::Continuous}) {
		for (const bool round : {true, false}) {
			for (int shot = 0; shot < 48; shot++) {
				// The first eight begin up to a millimetre and a half apart.
				const float away = shot < 8
									   ? 0.0004f * static_cast<float>(shot + 1)
									   : 2.0f * SPEED * STEP * 1.9f * static_cast<float>(shot - 7) / 40.0f;
				INFO("mode " << int(mode) << (round ? " ball" : " barrel") << " from " << away);
				World world;
				CFrame at = round ? CFrame{} : alongZ;
				at.Position = {0.5f * (touch + away), 0.5f * OFFSET, 0.0f};
				const Entity first = world.Body(
					Ball(RADIUS),
					CFrame{Vector3{-0.5f * (touch + away), -0.5f * OFFSET, 0.0f}},
					Motion{{SPEED, 0.0f, 0.0f}, {}},
					mode,
					lively
				);
				const Entity second = world.Body(
					round ? Ball(RADIUS) : barrel, at, Motion{{-SPEED, 0.0f, 0.0f}, {}}, mode, lively
				);
				world.Run(4);
				CHECK(world.Moving(first).Linear.Y < -0.5f * SPEED);
				CHECK(world.Moving(second).Linear.Y > 0.5f * SPEED);
			}
		}
	}
}

TEST_CASE("no shape crosses a thin wall unless it is discrete", "[physics][ccd]") {
	struct Shot {
		const char *Name;
		Collider Shape;
		float Reach;
	};
	Collider capsule;
	capsule.Shape = ShapeKind::Capsule;
	capsule.Extent = {0.1f, 0.2f, 0.1f};
	Collider barrel;
	barrel.Shape = ShapeKind::Cylinder;
	barrel.Extent = {0.1f, 0.2f, 0.1f};
	const std::array shots{
		Shot{"sphere", Ball(0.1f), 0.1f},
		Shot{"capsule", capsule, 0.3f},
		Shot{"cylinder", barrel, 0.23f},
		Shot{"box", Box({0.1f, 0.15f, 0.2f}), 0.27f},
		Shot{"hull", Named(ShapeKind::Hull, "nut", {0.1f, 0.1f, 0.1f}), 0.15f},
		Shot{"compound", Named(ShapeKind::Compound, "ell", {0.2f, 0.35f, 0.05f}), 0.4f},
	};
	constexpr float WALL = 4.0f, HALF = 0.01f, SPEED = 300.0f;
	for (const Shot &shot : shots) {
		for (const CollisionDetection mode :
			 {CollisionDetection::Discrete, CollisionDetection::Swept, CollisionDetection::Continuous}) {
			for (const bool mesh : {false, true}) {
				INFO(shot.Name << " mode " << int(mode) << (mesh ? " against a mesh" : " against a box"));
				World world;
				BakeShapes(world.Rows);
				const Surface lively{0.0f, 1.0f};
				if (mesh)
					(void)world.Fixed(
						Named(ShapeKind::Mesh, "sheet", {10.0f, 0.01f, 10.0f}),
						CFrame{Vector3{WALL, 0.0f, 0.0f}} * Upright(),
						lively
					);
				else
					(void)world.Fixed(Box({HALF, 10.0f, 10.0f}), CFrame{Vector3{WALL, 0.0f, 0.0f}}, lively);
				Motion motion{{SPEED, 20.0f, 0.0f}, {3.0f, 2.0f, 1.0f}};
				const Entity body =
					world.Body(shot.Shape, CFrame::Angles(0.3f, 0.2f, 0.1f), motion, mode, lively);
				world.Run(1);
				const float x = world.Frame(body).Position.X;
				const uint64_t solved = world.Physics().ImpactSegments();
				if (mode == CollisionDetection::Discrete) {
					CHECK(x == Approx(SPEED * STEP).margin(0.05));
					CHECK(solved == 0);
					continue;
				}
				CHECK(x < WALL - HALF);
				if (mode == CollisionDetection::Swept) {
					CHECK(x > WALL - shot.Reach - 0.1f);
					CHECK(solved == 0);
					continue;
				}
				CHECK(solved >= 1);
				CHECK(world.Physics().ImpactClamps() == 0);
				CHECK(world.Physics().ImpactFallbacks() == 0);
				CHECK(world.Moving(body).Linear.X < 0.0f);
				const bool round = shot.Shape.Shape == ShapeKind::Sphere;
				if (round) {
					// It flew on to where the mirror of its path ends.
					const float touch = WALL - (mesh ? 0.0f : HALF) - 0.1f;
					CHECK(world.Moving(body).Linear.X == Approx(-SPEED).epsilon(1e-3));
					CHECK(world.Moving(body).Linear.Y == Approx(20.0f).epsilon(1e-3));
					CHECK(x == Approx(2.0f * touch - SPEED * STEP).margin(0.002));
					CHECK(world.Frame(body).Position.Y == Approx(20.0f * STEP).margin(0.002));
				}
				world.Run(10);
				CHECK(world.Frame(body).Position.X < WALL - HALF);
			}
		}
	}
}

TEST_CASE("a lossless ball between two walls keeps its speed and its beat", "[physics][ccd]") {
	constexpr float RADIUS = 0.1f, ROOM = 2.0f, SPEED = 200.0f;
	World world;
	const Surface lively{0.0f, 1.0f};
	for (const float side : {-1.0f, 1.0f})
		(void)world.Fixed(
			Box({0.02f, 5.0f, 5.0f}), CFrame{Vector3{side * (0.5f * ROOM + 0.02f), 0.0f, 0.0f}}, lively
		);
	const Entity ball =
		world.Body(Ball(RADIUS), CFrame{}, Motion{{SPEED, 0, 0}, {}}, CollisionDetection::Continuous, lively);
	constexpr int STEPS = 60;
	const float path = ROOM - 2.0f * RADIUS;
	float widest = 0.0f;
	for (int step = 0; step < STEPS; step++) {
		world.Run(1);
		widest = std::max(widest, std::abs(world.Frame(ball).Position.X));
	}
	CHECK(widest <= 0.5f * path + 0.001f);
	CHECK(std::abs(world.Moving(ball).Linear.X) == Approx(SPEED).epsilon(1e-3));
	const auto bounces = static_cast<uint64_t>((SPEED * STEP * STEPS + 0.5f * path) / path);
	CHECK(world.Physics().ImpactSegments() >= bounces);
	CHECK(world.Physics().ImpactSegments() <= bounces + 1);
	CHECK(world.Physics().ImpactClamps() == 0);
	// Where the reflected wave is, give or take the skin left at each bounce.
	const float along = std::fmod(SPEED * STEP * STEPS + 0.5f * path, 2.0f * path);
	const float wave = (along < path ? along : 2.0f * path - along) - 0.5f * path;
	CHECK(world.Frame(ball).Position.X == Approx(wave).margin(0.001 * static_cast<double>(bounces)));
}

TEST_CASE("a body spends at most its segments and is held where they end", "[physics][ccd]") {
	constexpr float RADIUS = 0.1f, ROOM = 0.5f, SPEED = 300.0f;
	World world;
	const Surface lively{0.0f, 1.0f};
	for (const float side : {-1.0f, 1.0f})
		(void)world.Fixed(
			Box({0.02f, 5.0f, 5.0f}), CFrame{Vector3{side * (0.5f * ROOM + 0.02f), 0.0f, 0.0f}}, lively
		);
	const Entity ball =
		world.Body(Ball(RADIUS), CFrame{}, Motion{{SPEED, 0, 0}, {}}, CollisionDetection::Continuous, lively);
	constexpr uint64_t STEPS = 30;
	for (uint64_t step = 1; step <= STEPS; step++) {
		world.Run(1);
		CHECK(std::abs(world.Frame(ball).Position.X) <= 0.5f * ROOM - RADIUS + 0.001f);
		CHECK(world.Physics().ImpactSegments() == step * engine::physics::CONTINUOUS_SEGMENTS);
		CHECK(world.Physics().ImpactClamps() == step);
	}
	CHECK(std::abs(world.Moving(ball).Linear.X) == Approx(SPEED).epsilon(1e-3));
}

TEST_CASE("a spinning blade is stopped by the thin post its tip sweeps over", "[physics][ccd]") {
	for (const CollisionDetection mode : {CollisionDetection::Discrete, CollisionDetection::Continuous}) {
		World world;
		(void)world.Fixed(Box({0.01f, 0.01f, 1.0f}), CFrame{Vector3{0.6f, 0.6f, 0.0f}});
		const Entity blade =
			world.Body(Box({1.0f, 0.01f, 0.1f}), CFrame{}, Motion{{}, {0.0f, 0.0f, 150.0f}}, mode);
		bool crossed = false;
		for (int step = 0; step < 4; step++) {
			world.Run(1);
			// The post starts above the blade in its own axes.
			const Vector3 post = world.Frame(blade).PointToObjectSpace({0.6f, 0.6f, 0.0f});
			crossed = crossed || (post.Y < 0.0f && std::abs(post.X) < 1.0f);
		}
		CHECK(crossed == (mode == CollisionDetection::Discrete));
		if (mode == CollisionDetection::Continuous) {
			CHECK(world.Physics().ImpactSegments() >= 1);
			CHECK(world.Physics().ImpactFallbacks() == 0);
			CHECK(world.Moving(blade).Angular.Z < 150.0f);
		}
	}
}

TEST_CASE("a blow passes down a row of balls within one step", "[physics][ccd]") {
	for (const CollisionDetection partner : {CollisionDetection::Continuous, CollisionDetection::Discrete}) {
		World world;
		const Surface lively{0.0f, 1.0f};
		constexpr float SPEED = 240.0f;
		const Entity first = world.Body(
			Ball(0.1f), CFrame{}, Motion{{SPEED, 0, 0}, {}}, CollisionDetection::Continuous, lively
		);
		std::array<Entity, 3> row;
		for (size_t at = 0; at < row.size(); at++)
			row[at] = world.Body(
				Ball(0.1f),
				CFrame{Vector3{1.0f + 0.5f * static_cast<float>(at), 0.0f, 0.0f}},
				Motion{},
				at == 0 ? partner : CollisionDetection::Continuous,
				lively
			);
		world.Run(1);
		INFO("partner " << int(partner));
		CHECK(world.Physics().ImpactSegments() == 3);
		CHECK(world.Moving(first).Linear.X == Approx(0.0f).margin(0.5));
		CHECK(world.Moving(row[0]).Linear.X == Approx(0.0f).margin(0.5));
		CHECK(world.Moving(row[1]).Linear.X == Approx(0.0f).margin(0.5));
		CHECK(world.Moving(row[2]).Linear.X == Approx(SPEED).epsilon(2e-3));
		// 4 m less the three gaps of 0.2 the balls fill.
		CHECK(world.Frame(row[2]).Position.X == Approx(SPEED * STEP + 0.6f).margin(0.002));

		// The pairs it solved, in order of the pair.
		const auto solved = world.Physics().SweptContacts();
		REQUIRE(solved.size() == 3);
		CHECK(solved[0].A == first);
		CHECK(solved[0].B == row[0]);
		CHECK(solved[0].Normal.X == Approx(1.0f).margin(1e-3));
		const float mass = DENSITY * 4.0f / 3.0f * std::numbers::pi_v<float> * 0.001f;
		CHECK(solved[0].NormalImpulse == Approx(mass * SPEED).epsilon(2e-3));
		CHECK(solved[2].A == row[1]);
		CHECK(solved[2].B == row[2]);
	}
}

TEST_CASE("a bounce inside one step is reported like any other touch", "[physics][ccd]") {
	using engine::physics::ContactPhase;
	using engine::physics::ContactReport;
	using engine::physics::ContactReportKind;
	struct Shot {
		CollisionDetection Mode;
		float Speed;
	};
	// Slow enough for the sweep to leave it to the solver, and far too fast.
	for (const Shot shot :
		 {Shot{CollisionDetection::Swept, 5.0f},
		  Shot{CollisionDetection::Continuous, 5.0f},
		  Shot{CollisionDetection::Continuous, 300.0f}}) {
		INFO("mode " << int(shot.Mode) << " at " << shot.Speed);
		World world;
		const Surface lively{0.0f, 1.0f};
		const Entity wall = world.Fixed(Box({0.02f, 5.0f, 5.0f}), CFrame{Vector3{1.0f, 0.0f, 0.0f}}, lively);
		world.Rows.Set(wall, engine::scene::Surface{Name("test.stone")});
		const Entity ball =
			world.Body(Ball(0.1f), CFrame{}, Motion{{shot.Speed, 0, 0}, {}}, shot.Mode, lively);
		world.Rows.Set(ball, engine::scene::Surface{Name("test.rubber")});
		engine::scene::ContactReporting asks;
		asks.ImpulseThreshold = 1.0f;
		world.Rows.Set(ball, asks);

		std::vector<ContactReport> reports;
		std::vector<ContactPhase> phases;
		for (int step = 0; step < 20; step++) {
			world.Run(1);
			const auto told = world.Physics().Reports();
			reports.insert(reports.end(), told.begin(), told.end());
			for (const auto &event : world.Physics().Events())
				phases.push_back(event.Phase);
		}
		CHECK(world.Moving(ball).Linear.X == Approx(-shot.Speed).epsilon(0.01));
		REQUIRE(phases.size() >= 2);
		CHECK(phases.front() == ContactPhase::Began);
		CHECK(phases.back() == ContactPhase::Ended);
		REQUIRE(reports.size() == 3);
		CHECK(reports[0].Kind == ContactReportKind::Began);
		CHECK(reports[1].Kind == ContactReportKind::Impact);
		CHECK(reports[2].Kind == ContactReportKind::Ended);
		CHECK(reports[0].A == wall);
		CHECK(reports[0].B == ball);
		CHECK(reports[0].MaterialA == Name("test.stone"));
		CHECK(reports[0].MaterialB == Name("test.rubber"));
		CHECK(reports[0].Normal.X == Approx(-1.0f).margin(1e-3));
		CHECK(reports[0].Point.X == Approx(0.98f).margin(0.05));
		CHECK(reports[0].RelativeVelocity.X == Approx(shot.Speed).epsilon(0.01));
		const float mass = DENSITY * 4.0f / 3.0f * std::numbers::pi_v<float> * 0.001f;
		CHECK(reports[0].NormalImpulse == Approx(2.0f * mass * shot.Speed).epsilon(0.02));
		CHECK(world.Physics().ImpactSegments() == (shot.Mode == CollisionDetection::Continuous ? 1 : 0));
	}
}

TEST_CASE("a moving plate strikes a body on its way", "[physics][ccd]") {
	for (const bool mesh : {false, true}) {
		INFO((mesh ? "mesh" : "box"));
		World world;
		BakeShapes(world.Rows);
		const Surface lively{0.0f, 1.0f};
		constexpr float SPEED = 120.0f;
		const Entity plate = world.Pusher(
			mesh ? Named(ShapeKind::Mesh, "sheet", {10.0f, 0.01f, 10.0f}) : Box({0.01f, 10.0f, 10.0f}),
			CFrame{Vector3{-1.0f, 0.0f, 0.0f}} * (mesh ? Upright() : CFrame{}),
			Motion{{SPEED, 0, 0}, {}},
			lively
		);
		const Entity ball =
			world.Body(Ball(0.1f), CFrame{}, Motion{}, CollisionDetection::Continuous, lively);
		world.Run(1);
		CHECK(world.Physics().ImpactSegments() == 1);
		CHECK(world.Frame(plate).Position.X == Approx(-1.0f + SPEED * STEP).margin(1e-3));
		CHECK(world.Moving(ball).Linear.X == Approx(2.0f * SPEED).epsilon(1e-3));
		CHECK(world.Frame(ball).Position.X > world.Frame(plate).Position.X);
	}
}

TEST_CASE("a shot does not pass a thin character", "[physics][ccd]") {
	Collider capsule;
	capsule.Shape = ShapeKind::Capsule;
	capsule.Extent = {0.1f, 0.8f, 0.1f};
	World world;
	const Surface lively{0.0f, 1.0f};
	const Entity walker =
		world.Pusher(capsule, CFrame{Vector3{2.0f, 0.0f, 0.0f}}, {{5.0f, 0.0f, 0.0f}, {}}, lively);
	world.Rows.Set<engine::scene::CharacterRoot>(walker, {});
	const Entity shot = world.Body(
		Ball(0.05f), CFrame{}, Motion{{300.0f, 0.0f, 0.0f}, {}}, CollisionDetection::Continuous, lively
	);
	world.Run(1);
	CHECK(world.Physics().ImpactSegments() == 1);
	CHECK(world.Moving(shot).Linear.X < -250.0f);
	// Nobody but its own step moves the character.
	CHECK(world.Frame(walker).Position.X == 2.0f);
	CHECK(world.Moving(walker).Linear.X == 5.0f);
	CHECK(world.Physics().ImpactFallbacks() == 0);
}

TEST_CASE("sliding over seams makes no impacts", "[physics][ccd]") {
	// Flat ground of triangles, and flat ground of tiles.
	for (const bool mesh : {true, false}) {
		for (const bool sphere : {true, false}) {
			INFO((mesh ? "triangles" : "tiles") << (sphere ? " sphere" : " box"));
			World world;
			BakeShapes(world.Rows);
			engine::scene::PrepareGravity(world.Rows);
			engine::scene::RegisterGravitySystem(world.Systems);
			if (mesh) {
				(void)world.Fixed(Named(ShapeKind::Mesh, "sheet", {10.0f, 0.01f, 10.0f}), CFrame{});
			} else {
				for (int tile = -10; tile < 10; tile++)
					(void)world.Fixed(
						Box({0.5f, 0.5f, 5.0f}), CFrame{Vector3{static_cast<float>(tile) + 0.5f, -0.5f, 0.0f}}
					);
			}
			constexpr float SPEED = 30.0f;
			const Entity body = world.Body(
				sphere ? Ball(0.2f) : Box({0.2f, 0.2f, 0.2f}),
				CFrame{Vector3{-8.0f, 0.2f, 0.05f}},
				Motion{{SPEED, 0, 0}, {}}
			);
			world.Run(30);
			CHECK(world.Moving(body).Linear.X == Approx(SPEED).epsilon(0.005));
			CHECK(world.Frame(body).Position.X == Approx(-8.0f + SPEED * 0.5f).margin(0.05));
			CHECK(world.Frame(body).Position.Y == Approx(0.2f).margin(0.012));
			CHECK(std::abs(world.Frame(body).Position.Z - 0.05f) < 0.01f);
		}
	}
}

TEST_CASE("a jointed body is swept and counted, a welded one is solved whole", "[physics][ccd]") {
	engine::physics::testing::ConstraintWorld world{60.0f};
	auto &rows = world.Store;
	const auto shoot = [&](Entity part) {
		rows.GetMutable<RigidBody>(part)->Detection = CollisionDetection::Continuous;
		rows.GetMutable<Motion>(part)->Linear = {300.0f, 0.0f, 0.0f};
	};
	(void)world.Box({4.0f, 0.0f, 0.0f}, {0.02f, 20.0f, 20.0f}, 0.0f);

	const Entity tied = world.Box({0.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 1.0f);
	const Entity trailer = world.Box({-1.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 1.0f);
	(void)world.Join(
		"RopeConstraint", world.Attach(tied), world.Attach(trailer), [](engine::scene::Constraint &joint) {
			joint.LinearUpper[0] = 3.0f;
		}
	);
	const Entity front = world.Box({0.0f, 10.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 1.0f);
	const Entity back = world.Box({-1.0f, 10.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 1.0f);
	const Entity weld = rows.CreateInstance(engine::ecs::Classes::Find(Name("WeldConstraint")), "Weld");
	rows.SetParent(weld, world.Workspace);
	rows.Set(weld, engine::scene::WeldConstraint{front, back});
	// One still step builds the joint and the assembly.
	world.Step(0.0f);
	for (const Entity part : {tied, trailer, front, back})
		shoot(part);
	world.Step(0.0f);

	CHECK(world.Physics().ImpactFallbacks() >= 1);
	CHECK(world.Physics().ImpactSegments() >= 1);
	CHECK(world.Frame(tied).Position.X == Approx(3.88f).margin(0.01));
	CHECK(world.Frame(front).Position.X == Approx(3.88f).margin(0.05));
	for (int step = 0; step < 30; step++)
		world.Step(0.0f);
	for (const Entity part : {tied, trailer, front, back})
		CHECK(world.Frame(part).Position.X < 3.98f);
	// The weld still holds the two a metre apart, along the line they had.
	CHECK(world.Frame(front).ToObjectSpace(world.Frame(back)).FuzzyEq(CFrame{Vector3{-1, 0, 0}}, 1e-3f));
}

TEST_CASE("a busy continuous step is the same on any number of workers", "[physics][ccd]") {
	const auto run = [](unsigned workers) {
		ScopedJobs jobs{workers};
		World world;
		BakeShapes(world.Rows);
		engine::scene::PrepareGravity(world.Rows);
		engine::scene::RegisterGravitySystem(world.Systems);
		const Surface lively{0.2f, 0.9f};
		constexpr float ROOM = 4.0f;
		for (const float side : {-1.0f, 1.0f}) {
			const float at = side * (ROOM + 0.02f);
			(void)world.Fixed(Box({0.02f, ROOM, ROOM}), CFrame{Vector3{at, 0, 0}}, lively);
			(void)world.Fixed(Box({ROOM, 0.02f, ROOM}), CFrame{Vector3{0, at, 0}}, lively);
			(void)world.Fixed(Box({ROOM, ROOM, 0.02f}), CFrame{Vector3{0, 0, at}}, lively);
		}
		std::vector<Entity> bodies;
		for (int at = 0; at < 64; at++) {
			const Vector3 cell{
				static_cast<float>(at % 4), static_cast<float>(at / 4 % 4), static_cast<float>(at / 16)
			};
			const auto angle = static_cast<float>(at) * 2.4f;
			const std::array shapes{
				Ball(0.2f),
				Box({0.1f, 0.2f, 0.3f}),
				Named(ShapeKind::Hull, "nut", {0.1f, 0.1f, 0.1f}),
				Named(ShapeKind::Compound, "ell", {0.2f, 0.35f, 0.05f}),
			};
			bodies.push_back(world.Body(
				shapes[static_cast<size_t>(at) % shapes.size()],
				CFrame{(cell - Vector3{1.5f, 1.5f, 1.5f}) * 1.5f} * CFrame::Angles(angle, 0.5f * angle, 0.0f),
				Motion{
					Vector3{std::cos(angle), std::sin(angle), std::cos(3.0f * angle)} * 150.0f,
					Vector3{std::sin(angle), 1.0f, 0.0f} * 20.0f,
				},
				at % 5 == 0	  ? CollisionDetection::Swept
				: at % 7 == 0 ? CollisionDetection::Discrete
							  : CollisionDetection::Continuous,
				lively
			));
		}
		world.Run(24);
		std::vector<float> state;
		for (size_t at = 0; at < bodies.size(); at++) {
			const CFrame &frame = world.Frame(bodies[at]);
			const Motion &motion = world.Moving(bodies[at]);
			const glm::quat turn = frame.Rotation();
			state.insert(
				state.end(),
				{frame.Position.X,
				 frame.Position.Y,
				 frame.Position.Z,
				 turn.x,
				 turn.y,
				 turn.z,
				 turn.w,
				 motion.Linear.X,
				 motion.Linear.Y,
				 motion.Linear.Z,
				 motion.Angular.X,
				 motion.Angular.Y,
				 motion.Angular.Z}
			);
			if (at % 5 != 0 && at % 7 != 0) {
				INFO("body " << at << " workers " << workers);
				CHECK(std::abs(frame.Position.X) < ROOM + 0.05f);
				CHECK(std::abs(frame.Position.Y) < ROOM + 0.05f);
				CHECK(std::abs(frame.Position.Z) < ROOM + 0.05f);
			}
		}
		CHECK(world.Physics().ImpactSegments() > 100);
		return state;
	};
	const std::vector<float> alone = run(0);
	for (const unsigned workers : {1u, 7u}) {
		const std::vector<float> again = run(workers);
		REQUIRE(again.size() == alone.size());
		CHECK(std::memcmp(again.data(), alone.data(), alone.size() * sizeof(float)) == 0);
	}
}

TEST_CASE("a rally along the floor keeps its speed and its height", "[physics][ccd]") {
	World world;
	const Surface lively{0.0f, 1.0f};
	(void)world.Fixed(Box({30.0f, 1.0f, 40.0f}), CFrame{Vector3{0.0f, -1.0f, 0.0f}}, lively);
	for (const float side : {-1.0f, 1.0f})
		(void)world.Fixed(
			Box({0.05f, 0.5f, 1.0f}), CFrame{Vector3{16.0f + side * 1.25f, 0.5f, 2.0f}}, lively
		);
	const Entity ball = world.Body(
		Ball(0.2f),
		CFrame{Vector3{16.0f, 0.1995f, 2.0f}},
		Motion{{240.0f, 0.0f, 0.0f}, {}},
		CollisionDetection::Continuous,
		lively
	);
	constexpr int STEPS = 120;
	float fastest = 0.0f, slowest = 1000.0f, furthest = 0.0f, highest = 0.0f, lowest = 1.0f;
	for (int step = 0; step < STEPS; step++) {
		world.Rows.GetMutable<Motion>(ball)->Linear.Y -= 9.81f / 60.0f;
		world.Run(1);
		const Vector3 at = world.Frame(ball).Position, speed = world.Moving(ball).Linear;
		fastest = std::max(fastest, speed.Magnitude());
		slowest = std::min(slowest, std::abs(speed.X));
		furthest = std::max(furthest, std::abs(at.X - 16.0f));
		highest = std::max(highest, at.Y);
		lowest = std::min(lowest, at.Y);
	}
	CHECK(fastest == Approx(240.0f).epsilon(0.0001));
	CHECK(slowest == Approx(240.0f).epsilon(0.0001));
	CHECK(furthest < 1.001f);
	// The floor holds it through every turn, and never counts as hit.
	CHECK(lowest > 0.199f);
	CHECK(highest < 0.2005f);
	CHECK(world.Physics().ImpactSegments() >= 2 * STEPS - 2);
	CHECK(world.Physics().ImpactSegments() <= 2 * STEPS + 2);
	CHECK(world.Physics().ImpactClamps() == 0);
}

// Each step the sweep stops the ball at a wall it then bounces off, with the
// floor under it sliding by at 240 m/s. However much friction there is, the
// wall's push neither lifts the ball nor gives it energy, and what the ball
// sank into the floor on its way to the wall is given back.
TEST_CASE("a swept ball on a floor bounces off walls without lift or gain", "[physics][ccd]") {
	for (const float friction : {0.0f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f}) {
		INFO("friction " << friction);
		World world;
		const Surface lively{friction, 1.0f};
		(void)world.Fixed(Box({30.0f, 1.0f, 40.0f}), CFrame{Vector3{0.0f, -1.0f, 0.0f}}, lively);
		for (const float side : {-1.0f, 1.0f})
			(void)world.Fixed(
				Box({0.05f, 0.5f, 1.0f}), CFrame{Vector3{16.0f + side * 1.25f, 0.5f, 2.0f}}, lively
			);
		const Entity ball = world.Body(
			Ball(0.2f),
			CFrame{Vector3{16.0f, 0.1995f, 2.0f}},
			Motion{{240.0f, 0.0f, 0.0f}, {}},
			CollisionDetection::Swept,
			lively
		);
		// Energy per kilogram. A solid ball turns with 0.4 r squared per kilogram.
		const auto energy = [&] {
			const Motion moving = world.Moving(ball);
			return 0.5f * moving.Linear.MagnitudeSquared() +
				   0.5f * 0.016f * moving.Angular.MagnitudeSquared() + 9.81f * world.Frame(ball).Position.Y;
		};
		const float start = energy();
		float most = 0.0f, slowest = 1000.0f, lifted = 0.0f, spun = 0.0f, furthest = 0.0f, highest = 0.0f;
		float lowest = 1.0f;
		for (int step = 0; step < 60; step++) {
			world.Rows.GetMutable<Motion>(ball)->Linear.Y -= 9.81f / 60.0f;
			world.Run(1);
			const Vector3 at = world.Frame(ball).Position;
			const Motion moving = world.Moving(ball);
			most = std::max(most, energy());
			slowest = std::min(slowest, std::abs(moving.Linear.X));
			lifted = std::max(lifted, moving.Linear.Y);
			spun = std::max(spun, moving.Angular.Magnitude());
			furthest = std::max(furthest, std::abs(at.X - 16.0f));
			highest = std::max(highest, at.Y);
			lowest = std::min(lowest, at.Y);
		}
		CHECK(most < start * 1.0001f);
		CHECK(slowest > 235.0f);
		CHECK(lifted < 0.01f);
		// With no friction nothing turns it.
		if (friction == 0.0f) CHECK(spun < 0.01f);
		// The sweep stops it within a millimetre or two of each wall.
		CHECK(furthest < 1.002f);
		CHECK(highest < 0.2005f);
		// Above a half, the wall's grip on the ball and the floor's on its
		// slide wedge it down faster than the solve can hold it up.
		if (friction <= 0.5f) CHECK(lowest > 0.199f);
	}
}
