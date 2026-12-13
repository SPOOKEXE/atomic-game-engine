// Jointed bodies solved as one system: long chains, heavy ends and loops.

#include "fixtures/ConstraintWorld.hpp"
#include "fixtures/JointQuality.hpp"

#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <vector>

TEST_SUITE_ID("engine.physics.joint_clusters")

using namespace engine;

TEST_CASE("a chain holds whatever its length, its load and the physics rate", "[joints][clusters]") {
	struct Case {
		size_t Links;
		float LastMass;
		double Rate;
	};
	for (const Case &chain : {Case{64, 1.0f, 60.0}, {16, 1000.0f, 30.0}, {16, 1000.0f, 120.0}}) {
		INFO("links " << chain.Links << ", last " << chain.LastMass << " kg, " << chain.Rate << " Hz");
		physics::testing::ChainScene scene =
			physics::testing::BuildChain(chain.Links, chain.LastMass, chain.Rate);
		const physics::testing::ChainQuality quality = physics::testing::InspectChain(scene, chain.Rate, 3.0);
		REQUIRE(quality.Finite);
		CHECK(quality.WorstGap < 0.005f);
		CHECK(quality.EnergyEnd < quality.EnergyStart * 1.02);
	}
}

TEST_CASE("a chain whips, strikes a wall and is torn open without gaining energy", "[joints][clusters]") {
	enum class Trial { Whip, Wall, Torn };
	for (const char *kind : {"BallSocketConstraint", "HingeConstraint"})
		for (const double rate : {30.0, 60.0})
			for (const Trial trial : {Trial::Whip, Trial::Wall, Trial::Torn}) {
				INFO(kind << " at " << rate << " Hz, trial " << int(trial));
				physics::testing::ChainScene scene =
					physics::testing::BuildChain(24, 1.0f, rate, false, kind);
				ecs::Store &store = *scene.Store;
				// Wide enough to meet the link after next when the chain folds.
				for (const ecs::Entity link : scene.Links) {
					scene::Collider collider = *store.Get<scene::Collider>(link);
					collider.Extent = core::Vector3{0.3f, 0.25f, 0.25f};
					store.Set(link, collider);
				}
				if (trial == Trial::Wall) {
					const ecs::Entity wall = store.CreateInstance(scene::PartClass(), "Wall");
					store.SetParent(wall, store.ParentOf(scene.Links.front()));
					store.Set(wall, scene::Transform{core::CFrame(core::Vector3{-3.0f, 0.0f, 0.0f})});
					scene::Collider collider = *store.Get<scene::Collider>(wall);
					collider.Extent = core::Vector3{0.1f, 40.0f, 10.0f};
					store.Set(wall, collider);
				}
				const auto tear = [&](size_t tick) {
					if (trial != Trial::Torn || tick % 30 != 29 || tick > 150) return;
					core::CFrame &frame = store.GetMutable<scene::Transform>(scene.Links[12])->Frame;
					frame = core::CFrame(
						frame.Position + core::Vector3{0.0f, 0.2f, 0.4f},
						glm::normalize(glm::quat(0.8f, 0.2f, 0.5f, 0.1f) * frame.Rotation())
					);
				};
				const physics::testing::ChainQuality quality =
					physics::testing::InspectChain(scene, rate, 8.0, tear);
				REQUIRE(quality.Finite);
				CHECK(
					quality.WorstGap < (trial == Trial::Whip   ? 0.005f
										: trial == Trial::Wall ? 0.2f
															   : 1.2f)
				);
				CHECK(quality.LastGap < 0.005f);
				CHECK(quality.EnergyEnd < quality.EnergyStart);
			}
}

TEST_CASE("a link wedged in the post it hangs from does not tear its chain", "[joints][clusters]") {
	physics::testing::ChainScene scene = physics::testing::BuildChain(16, 1000.0f, 60.0, true);
	const physics::testing::ChainQuality quality = physics::testing::InspectChain(scene, 60.0, 5.0);
	REQUIRE(quality.Finite);
	CHECK(quality.WorstGap < 0.15f);
	CHECK(quality.MeanGap < 0.005);
	CHECK(quality.EnergyEnd < quality.EnergyStart * 1.02);
}

TEST_CASE("a net, whose joints close loops, carries a load without stretching", "[joints][clusters]") {
	constexpr size_t SIDE = 4;
	physics::testing::ConstraintWorld world(60.0f);
	std::vector<ecs::Entity> knots;
	for (size_t z = 0; z < SIDE; z++)
		for (size_t x = 0; x < SIDE; x++) {
			// Hung from two corners, with the load in the middle.
			const bool held = z == 0 && (x == 0 || x == SIDE - 1);
			const float mass = held ? 0.0f : (x == 2 && z == 2 ? 50.0f : 1.0f);
			knots.push_back(world.Box({float(x), 0.0f, float(z)}, {0.2f, 0.2f, 0.2f}, mass));
		}
	std::vector<ecs::Entity> joints;
	const auto tie = [&](ecs::Entity from, ecs::Entity to, const core::Vector3 &along) {
		joints.push_back(world.Join(
			"BallSocketConstraint",
			world.Attach(from, core::CFrame(along * 0.5f)),
			world.Attach(to, core::CFrame(along * -0.5f)),
			[](scene::Constraint &) {}
		));
	};
	for (size_t z = 0; z < SIDE; z++)
		for (size_t x = 0; x < SIDE; x++) {
			const ecs::Entity knot = knots[z * SIDE + x];
			if (x + 1 < SIDE) tie(knot, knots[z * SIDE + x + 1], core::Vector3::XAxis);
			if (z + 1 < SIDE) tie(knot, knots[(z + 1) * SIDE + x], core::Vector3::ZAxis);
		}
	float worst = 0.0f;
	for (int step = 0; step < 240; step++) {
		world.Step(9.81f);
		for (const ecs::Entity joint : joints) {
			const scene::Constraint &row = *world.Store.Get<scene::Constraint>(joint);
			worst = std::max(
				worst,
				(physics::testing::ChainEnd(world.Store, row.Attachment0) -
				 physics::testing::ChainEnd(world.Store, row.Attachment1))
					.Magnitude()
			);
		}
	}
	CHECK(worst < 0.002f);
}

TEST_CASE("warm starts carry over a change of physics rate", "[joints][clusters]") {
	physics::testing::ConstraintWorld world(60.0f);
	const ecs::Entity post = world.Box({0.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 0.0f);
	const ecs::Entity load = world.Box({0.0f, -1.0f, 0.0f}, {0.2f, 0.2f, 0.2f}, 200.0f);
	const ecs::Entity rod = world.Join(
		"BallSocketConstraint",
		world.Attach(post),
		world.Attach(load, core::CFrame(core::Vector3{0.0f, 1.0f, 0.0f})),
		[](scene::Constraint &) {}
	);
	for (const float rate : {60.0f, 240.0f, 30.0f, 120.0f}) {
		INFO(rate << " Hz");
		world.Delta = 1.0f / rate;
		physics::SetPhysicsTickRate(world.Store, rate);
		// The first step at the new rate already carries the weight, and no more.
		for (int step = 0; step < 10; step++) {
			world.Step(10.0f);
			CHECK((world.Frame(load).Position - core::Vector3{0.0f, -1.0f, 0.0f}).Magnitude() < 1e-3f);
			if (rate != 60.0f || step > 2)
				CHECK(std::abs(physics::JointLoadOf(world.Store, rod).Force - 2000.0f) < 40.0f);
		}
	}
}

TEST_CASE("joints move and break alike for any worker count", "[joints][clusters]") {
	struct Outcome {
		std::vector<core::CFrame> Frames;
		std::vector<uint64_t> Broken;

		bool operator==(const Outcome &other) const {
			if (Broken != other.Broken || Frames.size() != other.Frames.size()) return false;
			for (size_t at = 0; at < Frames.size(); at++)
				if (Frames[at].Position != other.Frames[at].Position ||
					Frames[at].Rotation() != other.Frames[at].Rotation())
					return false;
			return true;
		}
	};
	std::vector<Outcome> outcomes;
	for (const uint32_t workers : {0u, 1u, 5u}) {
		if (workers != 0) parallel::Jobs::Start(workers);
		// Chains with a heavy end fall into one another, and some give way.
		physics::testing::ConstraintWorld world(60.0f);
		std::vector<ecs::Entity> links;
		for (size_t chain = 0; chain < 24; chain++) {
			const float z = float(chain) * 0.35f;
			ecs::Entity last = world.Box({0.0f, 10.0f, z}, {0.05f, 0.05f, 0.05f}, 0.0f);
			for (size_t link = 0; link < 6; link++) {
				const float mass = link == 5 ? 10.0f + float(chain) * 5.0f : 1.0f;
				const ecs::Entity next =
					world.Box({float(link) * 0.6f + 0.6f, 10.0f, z}, {0.15f, 0.15f, 0.15f}, mass);
				const float half = link == 0 ? 0.0f : 0.3f;
				world.Join(
					"BallSocketConstraint",
					world.Attach(last, core::CFrame(core::Vector3{half, 0.0f, 0.0f})),
					world.Attach(next, core::CFrame(core::Vector3{half - 0.6f, 0.0f, 0.0f})),
					[](scene::Constraint &joint) { joint.BreakForce = 2000.0f; }
				);
				links.push_back(next);
				last = next;
			}
		}
		Outcome outcome;
		for (uint64_t step = 0; step < 90; step++) {
			world.Step(9.81f);
			for (const physics::JointBreak &broken : physics::JointBreaks(world.Store)) {
				outcome.Broken.push_back(step);
				outcome.Broken.push_back(broken.Constraint.Id);
			}
		}
		for (const ecs::Entity link : links)
			outcome.Frames.push_back(world.Frame(link));
		outcomes.push_back(std::move(outcome));
		if (workers != 0) parallel::Jobs::Stop();
	}
	CHECK_FALSE(outcomes[0].Broken.empty());
	CHECK(outcomes[0].Broken.size() < 24 * 6 * 2);
	CHECK(outcomes[1] == outcomes[0]);
	CHECK(outcomes[2] == outcomes[0]);
}

TEST_CASE("a joint whose end is gone holds nothing and leaves no row", "[joints][clusters]") {
	for (int loss = 0; loss < 4; loss++) {
		INFO("loss " << loss);
		physics::testing::ConstraintWorld world(60.0f);
		const ecs::Entity post = world.Box({0.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 0.0f);
		const ecs::Entity load = world.Box({0.0f, -1.0f, 0.0f}, {0.2f, 0.2f, 0.2f}, 1.0f);
		const ecs::Entity high = world.Attach(post);
		const ecs::Entity low = world.Attach(load, core::CFrame(core::Vector3{0.0f, 1.0f, 0.0f}));
		const ecs::Entity rod = world.Join("BallSocketConstraint", high, low, [](scene::Constraint &) {});
		world.Run(0.25f, 9.81f);
		REQUIRE(physics::JointLoadOf(world.Store, rod).Active);
		switch (loss) {
		case 0:
			world.Store.Destroy(low);
			break;
		case 1:
			world.Store.Destroy(post);
			break;
		case 2:
			world.Store.Destroy(rod);
			break;
		default:
			// Out of the world, as an instance in storage is.
			world.Store.SetParent(post, ecs::NULL_ENTITY);
			break;
		}
		world.Run(0.5f, 9.81f);
		CHECK_FALSE(physics::JointLoadOf(world.Store, rod).Active);
		CHECK(world.Frame(load).Position.Y < -1.9f);
	}
}

TEST_CASE("a held body that is turned kinematic and back keeps its joints", "[joints][clusters]") {
	physics::testing::ConstraintWorld world(60.0f);
	const ecs::Entity post = world.Box({0.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 0.0f);
	const ecs::Entity middle = world.Box({0.0f, -1.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 1.0f);
	const ecs::Entity load = world.Box({0.0f, -2.0f, 0.0f}, {0.1f, 0.1f, 0.1f}, 5.0f);
	const core::CFrame above(core::Vector3{0.0f, 1.0f, 0.0f});
	world.Join(
		"BallSocketConstraint", world.Attach(post), world.Attach(middle, above), [](scene::Constraint &) {}
	);
	const ecs::Entity lower = world.Join(
		"BallSocketConstraint", world.Attach(middle), world.Attach(load, above), [](scene::Constraint &) {}
	);
	world.Run(1.0f, 9.81f);
	for (const scene::BodyKind kind :
		 {scene::BodyKind::Kinematic, scene::BodyKind::Static, scene::BodyKind::Dynamic}) {
		scene::RigidBody body = *world.Store.Get<scene::RigidBody>(middle);
		body.Kind = kind;
		world.Store.Set(middle, body);
		for (int step = 0; step < 30; step++) {
			world.Step(9.81f);
			CHECK((world.Frame(load).Position - core::Vector3{0.0f, -2.0f, 0.0f}).Magnitude() < 2e-3f);
		}
		CHECK(std::abs(physics::JointLoadOf(world.Store, lower).Force - 49.05f) < 2.0f);
	}
}
