// One player's character from join to leave, driven through the scene passes a
// server tick runs: the first spawn, a life, a death, the wait where the body
// fell, the respawn, and the collection of the body once the player is gone.
//
// Walking, jumping and landing need the physics step and live in `game`'s
// end-to-end suites. Everything here is what `scene` decides by itself.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.scene.e2e.characterlife")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.characters")
TEST_DEPENDS("engine.scene.services")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::Character;
using engine::scene::CharacterChangeKind;
using engine::scene::CharacterOf;
using engine::scene::Humanoid;
using engine::scene::Transform;

namespace {
	size_t Children(const Store &store, Entity container) {
		size_t found = 0;
		store.EachChild(container, [&](Entity) { found++; });
		return found;
	}
}

TEST_CASE(
	"a player joins, spawns on the pad, dies, respawns refilled, and leaves", "[scene][e2e][characters]"
) {
	engine::scene::RegisterSceneClasses();
	Store store("e2e.character-life");
	const Entity workspace = engine::scene::InstallServices(store);
	REQUIRE(workspace != NULL_ENTITY);
	store.SetResource(engine::scene::InputState{});
	store.SetResource(engine::scene::ActiveCamera{store.CreateInstance(engine::scene::CameraClass(), "Eye")});

	auto *settings =
		store.GetMutable<engine::scene::PlayersServiceComponent>(engine::scene::PlayersOf(store));
	REQUIRE(settings != nullptr);
	settings->RespawnTime = 0.5f;

	// With no spawn the answer is the origin, the honest one for a world
	// nobody has furnished. A pad puts a character on its top face, y = 9.
	CHECK(engine::scene::FindSpawn(store).Position.Y == Approx(0.0f));
	engine::scene::PartDesc pad;
	pad.Frame = CFrame(Vector3{5.0f, 8.0f, 5.0f});
	pad.Size = Vector3{12.0f, 2.0f, 12.0f};
	const Entity spawn = engine::scene::MakePart(store, pad);
	store.SetInstanceName(spawn, "SpawnLocation");
	REQUIRE(store.SetParent(spawn, workspace));

	// The game's templates: a character script copied every life, gear handed
	// out every life, and a pack copied once at the join.
	const auto plain = engine::ecs::Classes::Find(Name("Instance"));
	const Entity starterPlayer = store.FindFirstRoot("StarterPlayer");
	const Entity characterScripts = store.FindFirstChild(starterPlayer, "StarterCharacterScripts");
	REQUIRE(characterScripts != NULL_ENTITY);
	store.SetParent(store.CreateInstance(plain, "Animate"), characterScripts);
	store.SetParent(store.CreateInstance(plain, "Sword"), store.FindFirstRoot("StarterPack"));

	// The server's per-tick passes at a fixed sixty hertz, so every deadline
	// below is a tick count and not a wall-clock wait.
	std::vector<Entity> spawned;
	const auto advance = [&](size_t ticks) {
		size_t made = 0;
		for (size_t index = 0; index < ticks; index++) {
			store.AdvanceTick(1.0f / 60.0f);
			(void)engine::scene::LinkPlayerCharacters(store);
			made += engine::scene::UpdateRespawns(store, spawned);
			(void)engine::scene::ReclaimOrphanedCharacters(store);
		}
		return made;
	};
	uint64_t cursor = 0;
	const auto changes = [&] {
		std::vector<engine::scene::CharacterChange> out;
		engine::scene::TakeCharacterChanges(store, cursor, out);
		std::erase_if(out, [](const auto &change) { return change.Kind == CharacterChangeKind::Roster; });
		return out;
	};

	// --- the join ---------------------------------------------------------
	const Entity player = engine::scene::AddPlayer(store, "Hero", true);
	REQUIRE(player != NULL_ENTITY);
	const Entity backpack = store.FindFirstChild(player, engine::scene::BACKPACK_NAME);
	const Entity gear = store.FindFirstChild(player, engine::scene::STARTER_GEAR_NAME);
	REQUIRE(backpack != NULL_ENTITY);
	REQUIRE(gear != NULL_ENTITY);
	// Filling the backpack is the spawn's step, not the join's.
	CHECK(Children(store, backpack) == 0);
	CHECK(Children(store, gear) == 1);

	// --- the first spawn ----------------------------------------------------
	// A player with no character and auto-loading on waits RespawnTime like a
	// dead one. Half a second at sixty hertz is thirty ticks counted from the
	// tick the wait was noticed on, so the thirty-first spawns.
	CHECK(advance(30) == 0);
	CHECK(CharacterOf(store, player) == NULL_ENTITY);
	REQUIRE(advance(1) == 1);
	CHECK(spawned == std::vector<Entity>{player});
	const Entity firstBody = CharacterOf(store, player);
	REQUIRE(firstBody != NULL_ENTITY);

	std::vector<engine::scene::CharacterChange> recorded = changes();
	REQUIRE(recorded.size() == 1);
	CHECK(recorded[0].Kind == CharacterChangeKind::Added);
	CHECK(recorded[0].Character == firstBody);

	// Named after the player, standing on the pad's top face with its feet,
	// owned by its player, carrying the character script and the gear.
	const Character *rig = store.Get<Character>(firstBody);
	REQUIRE(rig != nullptr);
	CHECK(store.InstanceNameOf(firstBody) == Name("Hero"));
	CHECK(store.ParentOf(firstBody) == workspace);
	const Transform *root = store.Get<Transform>(rig->Root);
	REQUIRE(root != nullptr);
	CHECK(root->Frame.Position.X == Approx(5.0f));
	CHECK(root->Frame.Position.Y == Approx(9.0f + engine::scene::CHARACTER_HEIGHT * 0.5f));
	CHECK(engine::scene::NetworkOwnerOf(store, rig->Root) == player);
	CHECK(store.FindFirstChild(firstBody, "Animate") != NULL_ENTITY);
	CHECK(store.FindFirstChild(backpack, "Sword") != NULL_ENTITY);

	// --- a life -------------------------------------------------------------
	// The local player's keys reach this humanoid.
	const Entity humanoid = rig->Humanoid;
	REQUIRE(engine::scene::SetLocalMove(store, Vector3{0.0f, 0.0f, -1.0f}, false));
	CHECK(engine::scene::ApplyLocalIntent(store));
	CHECK(engine::scene::CommandOf(store, humanoid).Move.Magnitude() > 0.5f);

	// A living player is never waiting, however long they live.
	CHECK(advance(120) == 0);
	CHECK(CharacterOf(store, player) == firstBody);

	// Gear granted during the life goes in StarterGear and survives; a thing
	// dropped straight into the Backpack does not.
	store.SetParent(store.CreateInstance(plain, "Torch"), gear);
	store.SetParent(store.CreateInstance(plain, "Rubbish"), backpack);

	// --- a death ------------------------------------------------------------
	// Only the hit that reaches zero reports the death, and a later hit kills
	// nobody twice.
	CHECK_FALSE(engine::scene::TakeDamage(store, humanoid, 60.0f));
	REQUIRE(engine::scene::TakeDamage(store, humanoid, 60.0f));
	CHECK_FALSE(engine::scene::TakeDamage(store, humanoid, 60.0f));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(0.0f));

	// The body waits where it fell for RespawnTime, still the player's.
	CHECK(advance(30) == 0);
	CHECK(store.Alive(firstBody));
	CHECK(CharacterOf(store, player) == firstBody);

	// --- the respawn --------------------------------------------------------
	REQUIRE(advance(1) == 1);
	const Entity secondBody = CharacterOf(store, player);
	REQUIRE(secondBody != NULL_ENTITY);
	CHECK(secondBody != firstBody);
	CHECK_FALSE(store.Alive(firstBody));
	CHECK(store.Get<Humanoid>(store.Get<Character>(secondBody)->Humanoid)->Health == Approx(100.0f));

	// The new body has its own copy of the character script, and the backpack
	// was emptied and refilled from StarterGear.
	const Entity animate = store.FindFirstChild(secondBody, "Animate");
	REQUIRE(animate != NULL_ENTITY);
	CHECK(animate != store.FindFirstChild(characterScripts, "Animate"));
	CHECK(Children(store, backpack) == 2);
	CHECK(store.FindFirstChild(backpack, "Sword") != NULL_ENTITY);
	CHECK(store.FindFirstChild(backpack, "Torch") != NULL_ENTITY);
	CHECK(store.FindFirstChild(backpack, "Rubbish") == NULL_ENTITY);

	// The destroyed body is the removal hook's to report, so the queue holds
	// only the arrival.
	recorded = changes();
	REQUIRE(recorded.size() == 1);
	CHECK(recorded[0].Kind == CharacterChangeKind::Added);
	CHECK(recorded[0].Character == secondBody);

	// --- the player leaves ----------------------------------------------------
	// Destroyed without anyone calling `RemoveCharacter` first, as most paths
	// that end a player do. The next tick collects the body and its limbs.
	const Entity secondRoot = store.Get<Character>(secondBody)->Root;
	store.DestroyInstance(player);
	CHECK(advance(1) == 0);
	CHECK_FALSE(store.Alive(secondBody));
	CHECK_FALSE(store.Alive(secondRoot));
	CHECK(store.Alive(spawn));
}
