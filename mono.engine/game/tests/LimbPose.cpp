#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/LimbPose.hpp>
#include <engine/game/ToolActivation.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.game.limb_pose")
TEST_DEPENDS("engine.physics.ragdolls")

using namespace engine;
using core::CFrame;
using ecs::Entity;

TEST_CASE("the limbs a player sees of itself reach the host as it has them", "[game][ragdoll]") {
	scene::RegisterSceneClasses();
	ecs::Store store("limbs");
	scene::InstallServices(store);
	const Entity player = scene::AddPlayer(store, "Ada", true, 7);
	const Entity model = scene::LoadCharacter(store, player);
	REQUIRE(model != ecs::NULL_ENTITY);

	// No ragdoll, nothing to fall with and nothing to say.
	CHECK(game::ReadLimbPose(store, player).empty());
	const Entity controller =
		store.CreateInstance(ecs::Classes::Find(core::Name("RagdollController")), "Ragdoll");
	store.SetParent(controller, model);

	const std::vector<scene::RagdollLimbUse> limbs = scene::RagdollLimbs(store, controller);
	REQUIRE_FALSE(limbs.empty());
	const Entity raised = limbs.back().Bone;
	store.GetMutable<scene::Bone>(raised)->Transform = CFrame::FromAxisAngle({1, 0, 0}, 2.0f);
	const std::vector<physics::LimbPose> read = game::ReadLimbPose(store, player);
	REQUIRE(read.size() == limbs.size());

	const std::vector<std::byte> bytes = game::EncodeLimbPose(read);
	CHECK(bytes.size() == 2 + 28 * read.size());
	std::vector<physics::LimbPose> out;
	REQUIRE(game::DecodeLimbPose(bytes, out));
	REQUIRE(out.size() == read.size());
	for (size_t at = 0; at < out.size(); at++) {
		CHECK(out[at].Bone == limbs[at].Bone);
		CHECK((out[at].InRig.Position - read[at].InRig.Position).Magnitude() < 1e-6f);
		CHECK(out[at].InRig.UpVector().Dot(read[at].InRig.UpVector()) > 0.9999f);
	}
	CHECK(out.back().InRig.UpVector().Dot(scene::RestInRig(store, raised).UpVector()) < 0.0f);
	CHECK(physics::ReportLimbPose(store, store.Get<scene::Character>(model)->Humanoid, out));

	// Anything else is refused, and what was there stays.
	const auto refuses = [&](std::span<const std::byte> wrong) {
		return !game::DecodeLimbPose(wrong, out) && out.size() == read.size();
	};
	auto wrong = bytes;
	wrong.push_back(std::byte{0});
	CHECK(refuses(wrong));
	CHECK(refuses(std::span(bytes).first(bytes.size() - 1)));
	CHECK(refuses(std::span(bytes).first(1)));
	wrong = bytes;
	wrong[1] = std::byte{255};
	CHECK(refuses(wrong));
	wrong = bytes;
	for (size_t at = 2 + 20; at < 2 + 28; at++)
		wrong[at] = std::byte{0};
	CHECK(refuses(wrong));
	CHECK(refuses(game::EncodeLimbPose({})));
	CHECK(refuses(game::EncodeToolActivation({.Tool = raised, .Active = true})));

	// Limp, the host's own limbs are the pose.
	store.GetMutable<scene::RagdollController>(controller)->Limp = true;
	CHECK(game::ReadLimbPose(store, player).empty());
}
