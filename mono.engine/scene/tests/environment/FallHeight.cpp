#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>

TEST_SUITE_ID("engine.scene.fall-height")
TEST_DEPENDS("engine.scene.part")

using namespace engine::scene;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

TEST_CASE(
	"what falls below a world's lowest height is removed, and a character dies", "[scene][fall-height]"
) {
	RegisterSceneClasses();
	RegisterSceneComponents();
	Store store("fall-height");
	InstallServices(store);
	const Entity workspace = WorkspaceOf(store);

	const auto part = [&](float height, Entity parent) {
		PartDesc desc;
		desc.Frame = CFrame(Vector3{0.0f, height, 0.0f});
		const Entity made = MakePart(store, desc);
		store.SetParent(made, parent);
		store.Set(made, Simulated{});
		return made;
	};
	const Entity crate = store.CreateInstance(ModelClass(), "Crate");
	store.SetParent(crate, workspace);
	const Entity loose = part(-600.0f, crate);
	const Entity safe = part(-400.0f, workspace);
	const Entity player = AddPlayer(store, "Player1");
	const Entity model = LoadCharacter(store, player);
	const Character rig = *store.Get<Character>(model);
	store.GetMutable<Transform>(rig.Root)->Frame.Position.Y = -600.0f;

	// No height is set: a world falls for ever, as it says nothing else.
	CHECK(RemoveFallen(store) == 0);

	const auto set = [&](float height) {
		REQUIRE(store.SetProperty(workspace, Name("FallenPartsDestroyHeight"), &height, sizeof(height)));
	};
	set(std::numeric_limits<float>::quiet_NaN());
	CHECK(RemoveFallen(store) == 0);

	set(-500.0f);
	CHECK(RemoveFallen(store) == 2);
	CHECK_FALSE(store.Alive(loose));
	CHECK_FALSE(store.Alive(crate));
	CHECK(store.Alive(safe));
	CHECK(IsDead(*store.Get<Humanoid>(rig.Humanoid)));
	// The respawn replaces the body, so it stays until then.
	CHECK(store.Alive(model));
	CHECK(RemoveFallen(store) == 0);

	// Only the body's own model is a character: not the world a dead humanoid
	// lies loose in, nor a town that keeps a character further down.
	const Entity stray = store.CreateInstance(HumanoidClass(), "Humanoid");
	store.SetParent(stray, workspace);
	REQUIRE(TakeDamage(store, stray, std::numeric_limits<float>::max()));
	const Entity town = store.CreateInstance(ModelClass(), "Town");
	store.SetParent(town, workspace);
	const Entity townsman = store.CreateInstance(ModelClass(), "Townsman");
	store.SetParent(townsman, town);
	store.SetParent(store.CreateInstance(HumanoidClass(), "Humanoid"), townsman);
	store.SetInstanceName(part(0.0f, townsman), "HumanoidRootPart");
	const Entity root = part(-600.0f, workspace);
	store.SetInstanceName(root, "HumanoidRootPart");
	const Entity brick = part(-600.0f, town);
	CHECK(RemoveFallen(store) == 2);
	CHECK_FALSE(store.Alive(root));
	CHECK_FALSE(store.Alive(brick));
	CHECK(store.Alive(workspace));
	CHECK(store.Alive(townsman));
	CHECK_FALSE(IsDead(*store.Get<Humanoid>(store.FindFirstChild(townsman, "Humanoid", false))));
}
