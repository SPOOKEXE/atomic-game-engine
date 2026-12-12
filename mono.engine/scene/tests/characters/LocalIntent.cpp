// The local player's own move request, and where its character is drawn.
//
// The cases a client relies on: a jump tapped between two ticks still reaches
// one, `relativeToCamera` turns W into "away from the camera", and a predicted
// root is read where it is drawn rather than where its row is.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <numbers>

TEST_SUITE_ID("engine.scene.localintent")
TEST_DEPENDS("engine.scene.intent")

using namespace engine::scene;
using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	// A world with a local player standing in a character, and a camera.
	struct Local {
		Store Store_{"local-intent"};
		Entity Player, Model, Eye;
		Local() {
			RegisterSceneClasses();
			InstallServices(Store_);
			Player = AddPlayer(Store_, "Player", true, 1);
			Model = LoadCharacter(Store_, Player, CFrame{});
			Eye = Store_.CreateInstance(CameraClass(), "Eye");
			Store_.Set(Eye, Transform{});
			Store_.SetResource(ActiveCamera{Eye});
		}
		Entity Humanoid() const {
			return Store_.Get<Character>(Model)->Humanoid;
		}
	};
}

TEST_CASE("a jump tapped between two ticks reaches one tick, once", "[scene][localintent]") {
	Local world;
	REQUIRE(LocalActiveHumanoid(world.Store_) == world.Humanoid());
	REQUIRE(SetLocalJump(world.Store_, true));
	REQUIRE(SetLocalJump(world.Store_, false));
	CHECK(LocalJumpWanted(world.Store_));
	REQUIRE(ApplyLocalIntent(world.Store_));
	CHECK(CommandOf(world.Store_, world.Humanoid()).Jump);
	CHECK_FALSE(LocalJumpWanted(world.Store_));

	// Held, it is wanted every tick until released.
	REQUIRE(SetLocalJump(world.Store_, true));
	ConsumeLocalJump(world.Store_);
	CHECK(LocalJumpWanted(world.Store_));

	// On a replica, `Humanoid.Jump` on the local character is this request and
	// is accepted; on anybody else's it is refused.
	REQUIRE(SetLocalJump(world.Store_, false));
	ConsumeLocalJump(world.Store_);
	const Entity other = LoadCharacter(world.Store_, AddPlayer(world.Store_, "Other", false, 2), CFrame{});
	world.Store_.SetAdoptOnly(true);
	const bool jump = true;
	CHECK(world.Store_.SetProperty(world.Humanoid(), engine::core::Name("Jump"), &jump, sizeof(jump)));
	CHECK(LocalJumpWanted(world.Store_));
	CHECK_FALSE(world.Store_.SetProperty(
		world.Store_.Get<Character>(other)->Humanoid, engine::core::Name("Jump"), &jump, sizeof(jump)
	));
}

TEST_CASE("relative to the camera, forward is where the camera looks", "[scene][localintent]") {
	Local world;
	// Looking along +X: W (camera-space -Z) walks +X, D walks +Z.
	world.Store_.Set(world.Eye, Transform{CFrame::Angles(0.0f, -std::numbers::pi_v<float> / 2, 0.0f)});
	const Vector3 forward = CameraRelative(world.Store_, Vector3{0.0f, 0.0f, -1.0f});
	CHECK(forward.X == Approx(1.0f).margin(1e-5f));
	CHECK(forward.Z == Approx(0.0f).margin(1e-5f));
	const Vector3 right = CameraRelative(world.Store_, Vector3{1.0f, 0.0f, 0.0f});
	CHECK(right.Z == Approx(1.0f).margin(1e-5f));

	// Pitched down, forward stays level and full length.
	world.Store_.Set(
		world.Eye,
		Transform{
			CFrame::Angles(0.0f, -std::numbers::pi_v<float> / 2, 0.0f) * CFrame::Angles(-1.2f, 0.0f, 0.0f)
		}
	);
	const Vector3 level = CameraRelative(world.Store_, Vector3{0.0f, 0.0f, -1.0f});
	CHECK(level.Y == Approx(0.0f).margin(1e-5f));
	CHECK(level.Magnitude() == Approx(1.0f));

	REQUIRE(SetLocalMove(world.Store_, Vector3{0.0f, 0.0f, -2.0f}, true));
	CHECK(world.Store_.Resource<LocalMoveIntent>()->Direction.Magnitude() == Approx(1.0f));
}

TEST_CASE("a drawn root is read where it is drawn", "[scene][localintent]") {
	Local world;
	const Entity root = world.Store_.Get<Character>(world.Model)->Root;
	const CFrame row = world.Store_.Get<Transform>(root)->Frame;
	world.Store_.Set(root, PreviousTransform{row});
	CFrame frame;
	REQUIRE(RenderFrameOf(world.Store_, root, frame));
	CHECK((frame.Position - row.Position).Magnitude() == Approx(0.0f).margin(1e-4f));

	const CFrame drawn = row * CFrame(Vector3{3.0f, 0.0f, 0.0f});
	world.Store_.SetResource(RenderPose{.Root = root, .Frame = drawn, .TransitFrame = {}});
	REQUIRE(RenderFrameOf(world.Store_, root, frame));
	CHECK((frame.Position - drawn.Position).Magnitude() == Approx(0.0f).margin(1e-4f));
}
