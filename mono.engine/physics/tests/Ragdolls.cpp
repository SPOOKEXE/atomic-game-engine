// Going limp and getting up: the pose and the motion are kept, the limbs hang
// together, and nobody stands up into a ceiling.

#include "fixtures/VehicleWorld.hpp"

#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/PairFilter.hpp>
#include <engine/physics/Ragdolls.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.ragdolls")
TEST_DEPENDS("engine.physics.held-characters")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Vector3;
using ecs::Entity;
using physics::testing::VehicleWorld;

namespace {
	struct Fall : VehicleWorld {
		Entity Model;
		Entity Humanoid;
		Entity Root;
		Entity Controller;

		explicit Fall(const Vector3 &at = {0, 2.5f, 0}) : VehicleWorld(60.0f) {
			scene::CharacterDesc person;
			person.Frame = CFrame(at - Vector3{0, 2.5f, 0});
			Model = scene::MakeCharacter(Store, person);
			Humanoid = Store.Get<scene::Character>(Model)->Humanoid;
			Root = scene::RootOfHumanoid(Store, Humanoid);
			Controller = Store.CreateInstance(ecs::Classes::Find(core::Name("RagdollController")), "Ragdoll");
			Store.SetParent(Controller, Model);
			physics::RegisterCharacterSystems(Systems);
		}

		const scene::RagdollController &Row() const {
			return *Store.Get<scene::RagdollController>(Controller);
		}

		void Ask(bool active) {
			REQUIRE(Store.SetProperty(Controller, core::Name("Active"), &active, sizeof(active)));
		}

		std::vector<Entity> Bodies() const {
			return scene::RagdollBodies(Store, Controller);
		}

		Entity BoneNamed(std::string_view name) {
			Entity found;
			Store.EachDescendant(Root, [&](Entity entity) {
				if (Store.Has<scene::Bone>(entity) && Store.InstanceNameOf(entity).Text() == name)
					found = entity;
			});
			return found;
		}

		void Ticks(int count) {
			for (int tick = 0; tick < count; tick++)
				Step(GRAVITY);
		}

		// How far the worst joint has come apart, in metres.
		float Apart() {
			float worst = 0.0f;
			const auto limbs = scene::RagdollLimbs(Store, Controller);
			const std::vector<Entity> bodies = Bodies();
			for (size_t at = 1; at < bodies.size(); at++) {
				const size_t hung = limbs[at].Parent;
				const CFrame rest = scene::RestInRig(Store, limbs[hung].Bone).Inverse() *
									scene::RestInRig(Store, limbs[at].Bone);
				const Vector3 socket = (scene::RagdollBoneFrame(Store, bodies[hung]) * rest).Position;
				worst = std::max(
					worst, (socket - scene::RagdollBoneFrame(Store, bodies[at]).Position).Magnitude()
				);
			}
			return worst;
		}
	};
}

TEST_CASE("a character goes limp as it stood and as it moved, and gets up once", "[physics][ragdoll]") {
	Fall fall;
	const Entity arm = fall.BoneNamed("RightShoulder");
	fall.Store.GetMutable<scene::Bone>(arm)->Transform = CFrame::FromAxisAngle({1, 0, 0}, 1.2f);
	const Vector3 velocity{4, 1, -3}, spin{0, 1.5f, 0};
	fall.Store.Set(fall.Root, scene::Motion{velocity, spin});
	const scene::Collider capsule = *fall.Store.Get<scene::Collider>(fall.Root);
	const auto limbs = scene::RagdollLimbs(fall.Store, fall.Controller);

	fall.Ask(true);
	REQUIRE(physics::StepRagdolls(fall.Store) == 1);
	const std::vector<Entity> bodies = fall.Bodies();
	REQUIRE(bodies.size() == limbs.size());
	Vector3 momentum;
	float mass = 0.0f;
	for (size_t at = 0; at < bodies.size(); at++) {
		const CFrame wanted = scene::ResolveBone(fall.Store, limbs[at].Bone) * limbs[at].Limb.Offset;
		CHECK((fall.Frame(bodies[at]).Position - wanted.Position).Magnitude() < 1e-4f);
		CHECK((fall.Frame(bodies[at]).UpVector() - wanted.UpVector()).Magnitude() < 1e-4f);
		const float weight = fall.Store.Get<scene::RigidBody>(bodies[at])->Mass;
		mass += weight;
		momentum = momentum + physics::LinearVelocity(fall.Store, bodies[at]) * weight;
		CHECK(physics::AngularVelocity(fall.Store, bodies[at]) == spin);
	}
	CHECK(mass == Approx(80.0f));
	// The limbs' middle is not the capsule's, so the spin adds a little.
	CHECK((momentum * (1.0f / mass) - velocity).Magnitude() < 0.2f);
	CHECK(fall.Store.Get<scene::Collider>(fall.Root)->Layer == spatial::LayerMask::None());

	int still = 0;
	for (int tick = 0; tick < 600 && fall.Row().Limp; tick++) {
		fall.Step(VehicleWorld::GRAVITY);
		if (!fall.Row().Limp) break;
		CHECK(fall.Apart() < 0.08f);
		CHECK((fall.Frame(fall.Root).Position - fall.Frame(bodies[0]).Position).Magnitude() < 0.6f);
		CHECK(scene::CharacterStateOf(fall.Store, fall.Humanoid) == core::Name(scene::RAGDOLL_STATE));
		still++;
	}
	// Down for at least as long as it says, and not for ever.
	REQUIRE_FALSE(fall.Row().Limp);
	CHECK(still >= 90);
	CHECK_FALSE(fall.Row().Active);
	CHECK(fall.Row().Revision == 2);
	CHECK(fall.Bodies().empty());
	for (const Entity body : bodies)
		CHECK_FALSE(fall.Store.Alive(body));
	CHECK(scene::HoldOf(fall.Store, fall.Humanoid) == nullptr);
	const scene::Collider &after = *fall.Store.Get<scene::Collider>(fall.Root);
	CHECK(after.Layer == capsule.Layer);
	CHECK(after.Mask == capsule.Mask);
	CHECK(fall.Frame(fall.Root).UpVector().Y == Approx(1.0f));
	CHECK(fall.Frame(fall.Root).Position.Y == Approx(2.5f).margin(0.1));
	// It slid the way it was going.
	CHECK(fall.Frame(fall.Root).Position.X > 0.5f);
	CHECK(fall.Frame(fall.Root).Position.Z < -0.3f);
}

// An angle read about one axis changes as the limb bends about another, so a
// stop that pushes about the plain axis does work, enough to throw the limbs.
TEST_CASE("a limb bent up to its stops or past them falls like any other", "[physics][ragdoll]") {
	struct Bend {
		Vector3 Axis;
		float Angle;
	};
	for (const Bend &bend :
		 {Bend{{1, 0, 0}, 2.95f},
		  Bend{{1, 0, 0}, 3.1f},
		  Bend{{1, 0, 0}, -1.5f},
		  Bend{{1, 0, 0}, -3.0f},
		  Bend{{0, 1, 0}, -1.5f},
		  Bend{{0, 0, 1}, 2.8f}}) {
		Fall fall;
		const Entity arm = fall.BoneNamed("RightShoulder");
		fall.Store.GetMutable<scene::Bone>(arm)->Transform = CFrame::FromAxisAngle(bend.Axis, bend.Angle);
		fall.Ask(true);
		REQUIRE(physics::StepRagdolls(fall.Store) == 1);
		float fastest = 0.0f, apart = 0.0f;
		for (int tick = 0; tick < 600 && fall.Row().Limp; tick++) {
			fall.Step(VehicleWorld::GRAVITY);
			if (fall.Row().Limp) apart = std::max(apart, fall.Apart());
			for (const Entity body : fall.Bodies())
				fastest = std::max(fastest, physics::LinearVelocity(fall.Store, body).Magnitude());
		}
		INFO("turned " << bend.Angle << " about " << bend.Axis.X << ' ' << bend.Axis.Y << ' ' << bend.Axis.Z);
		CHECK_FALSE(fall.Row().Limp);
		CHECK(fastest < 12.0f);
		CHECK(apart < 0.02f);
	}
}

TEST_CASE("a character falls from the pose its player reported, while that is fresh", "[physics][ragdoll]") {
	const auto reported = [](Fall &fall, Entity &arm) {
		std::vector<physics::LimbPose> pose;
		for (const scene::RagdollLimbUse &limb : scene::RagdollLimbs(fall.Store, fall.Controller))
			pose.push_back({limb.Bone, scene::RestInRig(fall.Store, limb.Bone)});
		arm = fall.BoneNamed("RightShoulder");
		for (physics::LimbPose &one : pose)
			if (one.Bone == arm) one.InRig = one.InRig * CFrame::FromAxisAngle({1, 0, 0}, 3.0f);
		return pose;
	};
	const auto limbAt = [](Fall &fall, Entity bone) {
		for (const scene::RagdollLimbUse &limb : scene::RagdollLimbs(fall.Store, fall.Controller))
			if (limb.Bone == bone) return limb;
		return scene::RagdollLimbUse{};
	};
	const auto bodyOf = [](Fall &fall, Entity bone) {
		for (const Entity body : fall.Bodies())
			if (fall.Store.Get<scene::RagdollBody>(body)->Bone == bone)
				return fall.Store.Get<scene::Transform>(body)->Frame;
		return CFrame();
	};

	Fall fall;
	Entity arm;
	const std::vector<physics::LimbPose> pose = reported(fall, arm);
	const auto refuses = [&](const std::vector<physics::LimbPose> &wrong) {
		return !physics::ReportLimbPose(fall.Store, fall.Humanoid, wrong);
	};
	auto wrong = pose;
	wrong.pop_back();
	CHECK(refuses(wrong));
	wrong = pose;
	wrong.back() = wrong.front();
	CHECK(refuses(wrong));
	wrong = pose;
	wrong[0].InRig.Position.X = std::numeric_limits<float>::quiet_NaN();
	CHECK(refuses(wrong));
	wrong = pose;
	wrong[0].InRig = CFrame(wrong[0].InRig.Position, glm::quat(2, 0, 0, 0));
	CHECK(refuses(wrong));
	wrong = pose;
	wrong[0].InRig.Position = wrong[0].InRig.Position + Vector3{0, 20, 0};
	CHECK(refuses(wrong));
	REQUIRE(physics::ReportLimbPose(fall.Store, fall.Humanoid, pose));

	// Limb for limb from the reported pose, the arm up.
	const scene::RagdollLimbUse up = limbAt(fall, arm);
	const CFrame rig = scene::ResolveBone(fall.Store, arm) * scene::RestInRig(fall.Store, arm).Inverse();
	fall.Ask(true);
	REQUIRE(physics::StepRagdolls(fall.Store) == 1);
	const auto found =
		std::find_if(pose.begin(), pose.end(), [&](const auto &one) { return one.Bone == arm; });
	CHECK((bodyOf(fall, arm).Position - (rig * found->InRig * up.Limb.Offset).Position).Magnitude() < 1e-3f);
	CHECK(bodyOf(fall, arm).UpVector().Dot(rig.UpVector()) < -0.9f);
	CHECK(refuses(pose));

	// One from too long ago is not where the player has it now.
	Fall late;
	Entity lateArm;
	REQUIRE(physics::ReportLimbPose(late.Store, late.Humanoid, reported(late, lateArm)));
	late.Ticks(40);
	const CFrame standing = scene::ResolveBone(late.Store, lateArm) * limbAt(late, lateArm).Limb.Offset;
	late.Ask(true);
	REQUIRE(physics::StepRagdolls(late.Store) == 1);
	CHECK((bodyOf(late, lateArm).Position - standing.Position).Magnitude() < 1e-3f);
	CHECK(bodyOf(late, lateArm).UpVector().Dot(standing.UpVector()) > 0.99f);
}

TEST_CASE("a body under a ceiling stays down until there is room", "[physics][ragdoll]") {
	Fall fall;
	const float never = 1000.0f;
	REQUIRE(fall.Store.SetProperty(fall.Controller, core::Name("MinimumTime"), &never, sizeof(never)));
	fall.Ask(true);
	fall.Ticks(300);
	REQUIRE(fall.Row().Limp);
	const Vector3 lying = fall.Frame(fall.Bodies()[0]).Position;
	// Nobody balances on limp legs.
	CHECK(lying.Y < 1.8f);
	const Entity ceiling = fall.Box({lying.X, 3.2f, lying.Z}, {12, 0.5f, 12}, 0.0f);
	fall.Ticks(1);
	fall.Ask(false);
	fall.Ticks(60);
	CHECK(fall.Row().Limp);
	CHECK(fall.Row().Blocked);
	CHECK(fall.Bodies().size() == 6);
	CHECK((fall.Frame(fall.Bodies()[0]).Position - lying).Magnitude() < 0.3f);
	fall.Store.DestroyInstance(ceiling);
	fall.Ticks(20);
	CHECK_FALSE(fall.Row().Limp);
	CHECK_FALSE(fall.Row().Blocked);
	CHECK(fall.Bodies().empty());
	CHECK(fall.Frame(fall.Root).Position.Y == Approx(2.5f).margin(0.1));

	// The dead stay where they fell, whatever is asked.
	fall.Ask(true);
	fall.Ticks(1);
	fall.Store.GetMutable<scene::Humanoid>(fall.Humanoid)->Health = 0.0f;
	fall.Ask(false);
	fall.Ticks(30);
	CHECK(fall.Row().Limp);
	CHECK(fall.Bodies().size() == 6);
}

TEST_CASE("limbs of one named group pass through each other and others meet", "[physics][ragdoll]") {
	for (const bool together : {true, false}) {
		INFO(together);
		Fall fall({0, 6, 0});
		std::vector<scene::RagdollLimb> limbs = scene::R6RagdollLimbs();
		for (scene::RagdollLimb &limb : limbs) {
			if (limb.Bone == core::Name("LeftHip")) limb.Group = core::Name("Left");
			if (limb.Bone == core::Name("RightHip")) limb.Group = core::Name(together ? "Left" : "Right");
			const Entity made =
				fall.Store.CreateInstance(ecs::Classes::Find(core::Name("RagdollLimb")), "Limb");
			fall.Store.SetParent(made, fall.Controller);
			fall.Store.Set(made, limb);
		}
		fall.Ask(true);
		fall.Ticks(1);
		const std::vector<Entity> bodies = fall.Bodies();
		REQUIRE(bodies.size() == 6);
		const auto verdict = [&](size_t a, size_t b) {
			return physics::DiagnosePair(fall.Store, bodies[a], bodies[b]);
		};
		CHECK((verdict(4, 5) == physics::PairVerdict::Admitted) == !together);
		// A limb and the one it hangs from never meet; a head and an arm do.
		CHECK(physics::PairExcluded(fall.Store, bodies[1], bodies[2]) == false);
		CHECK(verdict(1, 2) == physics::PairVerdict::Admitted);
		fall.Ticks(120);
		CHECK(fall.Apart() < 0.08f);
	}
}

TEST_CASE("a ragdoll ends with what it belongs to, and gets out of a car", "[physics][ragdoll]") {
	// The same fall whoever drives the character, to the bit.
	std::vector<Vector3> ends;
	for (const bool player : {true, false}) {
		Fall fall;
		if (player) {
			const Entity ada = scene::AddPlayer(fall.Store, "Ada");
			REQUIRE(scene::SetPlayerCharacter(fall.Store, ada, fall.Model));
		}
		fall.Store.Set(fall.Root, scene::Motion{{6, 2, 0}, {}});
		fall.Ask(true);
		fall.Ticks(80);
		REQUIRE(fall.Row().Limp);
		ends.push_back(fall.Frame(fall.Bodies()[2]).Position);
	}
	CHECK(ends[0] == ends[1]);

	// Without its controller, or the body the root goes with, it stands up.
	for (const bool body : {true, false}) {
		INFO(body);
		Fall fall;
		fall.Ask(true);
		fall.Ticks(60);
		const std::vector<Entity> bodies = fall.Bodies();
		REQUIRE(bodies.size() == 6);
		fall.Store.DestroyInstance(body ? bodies[0] : fall.Controller);
		fall.Ticks(2);
		CHECK(scene::HoldOf(fall.Store, fall.Humanoid) == nullptr);
		for (const Entity limb : bodies)
			CHECK_FALSE(fall.Store.Alive(limb));
		if (body) CHECK_FALSE(fall.Row().Active);
	}

	// Losing an arm is not the end of it.
	Fall fall;
	fall.Ask(true);
	fall.Ticks(10);
	fall.Store.DestroyInstance(fall.Bodies()[2]);
	fall.Ticks(10);
	CHECK(fall.Row().Limp);
	CHECK(fall.Bodies().size() == 5);

	// Out of a seat: the seat lets go, the car is not pushed about, and the body
	// ends up on the ground.
	Fall driver({8, 2.5f, 0});
	const auto car = driver.Build({0, 0, 0});
	const Entity seat = driver.Store.CreateInstance(ecs::Classes::Find(core::Name("Seat")), "Seat");
	driver.Store.SetParent(seat, car.Chassis);
	REQUIRE(scene::Sit(driver.Store, seat, driver.Humanoid));
	driver.Ticks(60);
	const Vector3 parked = driver.Frame(car.Chassis).Position;
	driver.Ask(true);
	driver.Ticks(60);
	CHECK(driver.Store.Get<scene::Seat>(seat)->Occupant == ecs::NULL_ENTITY);
	CHECK(driver.Row().Limp);
	CHECK((driver.Frame(car.Chassis).Position - parked).Magnitude() < 0.05f);
	driver.Ticks(400);
	CHECK_FALSE(driver.Row().Limp);
	CHECK(driver.Frame(driver.Root).Position.Y > 2.3f);
}
