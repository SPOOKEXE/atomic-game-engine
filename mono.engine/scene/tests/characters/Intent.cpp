// Character intent, driver leases, the roster and possession, and outfits.
//
// The cases follow the stage-A contract: a character needs no `Players` to be
// driven; a player keeps several bodies and swaps between them in one
// transaction; a lease is refused while another driver holds it and goes stale
// the moment it is released; a player's intent lapses when input stops; and an
// outfit preset dresses the rig it names.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Accessories.hpp>
#include <engine/scene/characters/CharacterOutfits.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.scene.intent")
TEST_DEPENDS("engine.scene.characters")

using namespace engine::scene;
using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	// A world with every service, as a host installs it.
	struct Hosted {
		Store Store_{"intent-hosted"};
		Hosted() {
			RegisterSceneClasses();
			InstallServices(Store_);
		}
	};

	Entity HumanoidOf(const Store &store, Entity model) {
		return store.Get<Character>(model)->Humanoid;
	}

	Entity RootOf(const Store &store, Entity model) {
		return store.Get<Character>(model)->Root;
	}

	std::vector<CharacterChange> Changes(Store &store, uint64_t &cursor) {
		std::vector<CharacterChange> changes;
		TakeCharacterChanges(store, cursor, changes);
		return changes;
	}
}

TEST_CASE("a world with no Players runs a character through a script lease", "[scene][intent]") {
	Store store{"intent-playerless"};
	RegisterSceneClasses();
	const Entity workspace =
		store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Workspace")), "Workspace");
	REQUIRE(workspace != NULL_ENTITY);
	REQUIRE(PlayersOf(store) == NULL_ENTITY);

	const Entity model = MakeCharacter(store, CharacterDesc{});
	REQUIRE(model != NULL_ENTITY);
	const Entity humanoid = HumanoidOf(store, model);

	// Built player-free: no driver, no roster, neutral.
	CHECK(DriverOf(store, humanoid) == DriverKind::None);
	CHECK(PlayerOf(store, model) == NULL_ENTITY);
	CHECK_FALSE(store.Has<RosterMember>(model));

	const uint32_t token = AcquireDriver(store, humanoid, DriverKind::Script, NULL_ENTITY);
	REQUIRE(token != 0);
	CHECK(DriverOf(store, humanoid) == DriverKind::Script);
	REQUIRE(WriteIntent(store, humanoid, token, Vector3{3.0f, 0.0f, 0.0f}, false));

	// Longer than one is clamped to one, so a script cannot outrun WalkSpeed.
	CHECK(CommandOf(store, humanoid).Move.Magnitude() == Approx(1.0f));

	// A script's intent does not lapse: it holds until the script changes it.
	for (int tick = 0; tick < 120; tick++)
		store.AdvanceTick(TICK);
	CHECK(CommandOf(store, humanoid).Move.X == Approx(1.0f));

	// Releasing writes neutral intent and the old token is refused from then on.
	REQUIRE(ReleaseDriver(store, humanoid, token));
	CHECK(DriverOf(store, humanoid) == DriverKind::None);
	CHECK(CommandOf(store, humanoid).Move.Magnitude() == Approx(0.0f));
	CHECK_FALSE(WriteIntent(store, humanoid, token, Vector3{1.0f, 0.0f, 0.0f}, false));
	CHECK_FALSE(ReleaseDriver(store, humanoid, token));
}

TEST_CASE("a non-finite intent is refused and the jump latches until consumed", "[scene][intent]") {
	Hosted world;
	Store &store = world.Store_;
	const Entity model = MakeCharacter(store, CharacterDesc{});
	const Entity humanoid = HumanoidOf(store, model);
	const uint32_t token = AcquireDriver(store, humanoid, DriverKind::Replay, NULL_ENTITY);
	REQUIRE(token != 0);

	CHECK_FALSE(WriteIntent(store, humanoid, token, Vector3{NAN, 0.0f, 0.0f}, false));
	CHECK_FALSE(WriteIntent(store, humanoid, token, Vector3{}, false, Vector3{0.0f, INFINITY, 0.0f}));

	REQUIRE(WriteIntent(store, humanoid, token, Vector3{}, true));
	// A later write that does not jump keeps the latched press.
	REQUIRE(WriteIntent(store, humanoid, token, Vector3{0.0f, 0.0f, -1.0f}, false));
	CHECK(CommandOf(store, humanoid).Jump);
	ConsumeJump(store, humanoid);
	CHECK_FALSE(CommandOf(store, humanoid).Jump);
}

TEST_CASE("one player keeps two characters and swaps between them atomically", "[scene][intent][roster]") {
	uint64_t cursor = 0;
	Hosted world;
	Store &store = world.Store_;
	const Entity player = AddPlayer(store, "Swapper");
	const Entity first = LoadCharacter(store, player);
	REQUIRE(first != NULL_ENTITY);
	CharacterDesc desc;
	desc.Frame = CFrame(Vector3{6.0f, 0.0f, 0.0f});
	const Entity second = MakeCharacter(store, desc);
	REQUIRE(second != NULL_ENTITY);
	(void)Changes(store, cursor);

	REQUIRE(AddRosterCharacter(store, player, second));
	CHECK(RosterOf(store, player) == std::vector<Entity>{first, second});
	CHECK(CharacterOf(store, player) == first);
	CHECK(PlayerOf(store, second) == player);
	CHECK(PossessorOf(store, second) == NULL_ENTITY);

	// The player is walking the first body when the swap happens.
	const uint32_t revision = PossessionRevisionOf(store, player);
	const Entity firstHumanoid = HumanoidOf(store, first);
	const Entity secondHumanoid = HumanoidOf(store, second);
	REQUIRE(WriteIntent(
		store, firstHumanoid, PlayerDriverOf(store, firstHumanoid, player), Vector3{1.0f, 0.0f, 0.0f}, true
	));
	(void)Changes(store, cursor);

	REQUIRE(SetActiveCharacter(store, player, second));

	// The old body is released with neutral intent; the new one holds the lease.
	CHECK(DriverOf(store, firstHumanoid) == DriverKind::None);
	CHECK(CommandOf(store, firstHumanoid).Move.Magnitude() == Approx(0.0f));
	CHECK_FALSE(CommandOf(store, firstHumanoid).Jump);
	CHECK(PlayerDriverOf(store, secondHumanoid, player) != 0);
	CHECK(CharacterOf(store, player) == second);
	CHECK(PossessionRevisionOf(store, player) == revision + 1);
	CHECK(NetworkOwnerOf(store, RootOf(store, second)) == player);

	// Removal first, then arrival, and both bodies are still alive to read.
	const std::vector<CharacterChange> swapped = Changes(store, cursor);
	REQUIRE(swapped.size() == 2);
	CHECK(swapped[0].Kind == CharacterChangeKind::Removing);
	CHECK(swapped[0].Character == first);
	CHECK(swapped[1].Kind == CharacterChangeKind::Added);
	CHECK(swapped[1].Character == second);
	CHECK(store.Alive(first));

	// Possessing the active one again changes nothing.
	REQUIRE(SetActiveCharacter(store, player, second));
	CHECK(PossessionRevisionOf(store, player) == revision + 1);
	CHECK(Changes(store, cursor).empty());

	// A model outside the roster cannot be possessed.
	const Entity stranger = MakeCharacter(store, CharacterDesc{});
	CHECK_FALSE(SetActiveCharacter(store, player, stranger));
	CHECK(CharacterOf(store, player) == second);

	// Removing the active one deactivates and chooses no replacement.
	REQUIRE(RemoveRosterCharacter(store, player, second));
	CHECK(CharacterOf(store, player) == NULL_ENTITY);
	CHECK(RosterOf(store, player) == std::vector<Entity>{first});
	CHECK(DriverOf(store, secondHumanoid) == DriverKind::None);
	CHECK(NetworkOwnerOf(store, RootOf(store, second)) == NULL_ENTITY);
	CHECK_FALSE(store.Has<RosterMember>(second));
}

TEST_CASE("a character belongs to one roster, and a roster is bounded", "[scene][intent][roster]") {
	Hosted world;
	Store &store = world.Store_;
	const Entity ada = AddPlayer(store, "Ada");
	const Entity bo = AddPlayer(store, "Bo");
	const Entity shared = MakeCharacter(store, CharacterDesc{});

	REQUIRE(AddRosterCharacter(store, ada, shared));
	CHECK(AddRosterCharacter(store, ada, shared));
	CHECK_FALSE(AddRosterCharacter(store, bo, shared));
	CHECK_FALSE(SetPlayerCharacter(store, bo, shared));
	CHECK(PlayerOf(store, shared) == ada);

	// A model with no humanoid is refused before anything is written.
	const Entity crate = MakePart(store, PartDesc{});
	CHECK_FALSE(AddRosterCharacter(store, bo, crate));
	CHECK(RosterOf(store, bo).empty());

	for (uint32_t index = 0; index < MAXIMUM_ROSTER_CHARACTERS; index++) {
		REQUIRE(AddRosterCharacter(store, bo, MakeCharacter(store, CharacterDesc{})));
	}
	const Entity extra = MakeCharacter(store, CharacterDesc{});
	CHECK_FALSE(AddRosterCharacter(store, bo, extra));
	CHECK(RosterOf(store, bo).size() == MAXIMUM_ROSTER_CHARACTERS);

	// A destroyed entry makes room again.
	store.DestroyInstance(RosterOf(store, bo).front());
	CHECK(AddRosterCharacter(store, bo, extra));
}

TEST_CASE(
	"a bot takes over a released idle character and is refused while a player holds it", "[scene][intent]"
) {
	Hosted world;
	Store &store = world.Store_;
	const Entity player = AddPlayer(store, "Driver");
	const Entity first = LoadCharacter(store, player);
	const Entity second = MakeCharacter(store, CharacterDesc{});
	REQUIRE(AddRosterCharacter(store, player, second));
	const Entity firstHumanoid = HumanoidOf(store, first);

	// Possessed: a bot is refused and a player lease is never acquirable.
	CHECK(AcquireDriver(store, firstHumanoid, DriverKind::Bot, NULL_ENTITY) == 0);
	CHECK(AcquireDriver(store, firstHumanoid, DriverKind::Player, player) == 0);
	CHECK(ImplicitScriptDriver(store, firstHumanoid) == 0);

	// Released by the swap, it idles in the roster and a bot may drive it.
	REQUIRE(SetActiveCharacter(store, player, second));
	const uint32_t bot = AcquireDriver(store, firstHumanoid, DriverKind::Bot, NULL_ENTITY);
	REQUIRE(bot != 0);
	CHECK(DriverOf(store, firstHumanoid) == DriverKind::Bot);
	CHECK(PlayerOf(store, first) == player);

	// Another kind is refused while the bot holds it.
	CHECK(AcquireDriver(store, firstHumanoid, DriverKind::Script, NULL_ENTITY) == 0);
	REQUIRE(WriteIntent(store, firstHumanoid, bot, Vector3{0.0f, 0.0f, 1.0f}, false));

	// Possession outranks every other driver: the bot's token goes stale.
	REQUIRE(SetActiveCharacter(store, player, first));
	CHECK(PlayerDriverOf(store, firstHumanoid, player) != 0);
	CHECK(CommandOf(store, firstHumanoid).Move.Magnitude() == Approx(0.0f));
	CHECK_FALSE(WriteIntent(store, firstHumanoid, bot, Vector3{0.0f, 0.0f, 1.0f}, false));
}

TEST_CASE("two bots never drive one character", "[scene][intent]") {
	Hosted world;
	Store &store = world.Store_;
	const Entity humanoid = HumanoidOf(store, MakeCharacter(store, CharacterDesc{}));
	const Entity first = store.Create();
	const Entity second = store.Create();

	const uint32_t token = AcquireDriver(store, humanoid, DriverKind::Bot, first);
	REQUIRE(token != 0);
	CHECK(AcquireDriver(store, humanoid, DriverKind::Bot, second) == 0);
	CHECK(AcquireDriver(store, humanoid, DriverKind::Bot, NULL_ENTITY) == 0);
	CHECK(WriteIntent(store, humanoid, token, Vector3{0.0f, 0.0f, 1.0f}, false));
	// The same one again gets a fresh token.
	const uint32_t again = AcquireDriver(store, humanoid, DriverKind::Bot, first);
	REQUIRE(again != 0);
	CHECK_FALSE(WriteIntent(store, humanoid, token, Vector3{0.0f, 0.0f, 1.0f}, false));

	// A bot that is gone holds nothing, whatever the next one is.
	store.Destroy(first);
	const uint32_t script = AcquireDriver(store, humanoid, DriverKind::Script, second);
	REQUIRE(script != 0);

	// A script with the lease in its name keeps others off `Humanoid:Move`.
	const Entity third = store.Create();
	CHECK(ImplicitScriptDriver(store, humanoid, second) == script);
	CHECK(ImplicitScriptDriver(store, humanoid, third) == 0);
	CHECK(ImplicitScriptDriver(store, humanoid) == script);

	// What `Humanoid:Move` took by itself is anybody's.
	REQUIRE(ReleaseDriver(store, humanoid, script));
	const uint32_t shared = ImplicitScriptDriver(store, humanoid, second);
	REQUIRE(shared != 0);
	CHECK(ImplicitScriptDriver(store, humanoid, third) == shared);
	CHECK(AcquireDriver(store, humanoid, DriverKind::Script, third) != 0);
}

TEST_CASE("a player's intent lapses to neutral when input stops arriving", "[scene][intent]") {
	Hosted world;
	Store &store = world.Store_;
	store.AdvanceTick(TICK);
	const Entity player = AddPlayer(store, "Quiet");
	const Entity model = LoadCharacter(store, player);
	const Entity humanoid = HumanoidOf(store, model);
	REQUIRE(
		WriteIntent(store, humanoid, PlayerDriverOf(store, humanoid, player), Vector3{1.0f, 0.0f, 0.0f}, true)
	);

	const int standing = static_cast<int>(std::ceil(PLAYER_INTENT_EXPIRY_SECONDS / TICK));
	for (int tick = 0; tick < standing; tick++)
		store.AdvanceTick(TICK);
	CHECK(CommandOf(store, humanoid).Move.X == Approx(1.0f));

	store.AdvanceTick(TICK);
	const IntentCommand lapsed = CommandOf(store, humanoid);
	CHECK(lapsed.Move.Magnitude() == Approx(0.0f));
	// A press that arrived is still owed.
	CHECK(lapsed.Jump);
}

TEST_CASE("an orphaned roster character is reclaimed and an NPC is not", "[scene][intent][roster]") {
	Hosted world;
	Store &store = world.Store_;
	const Entity player = AddPlayer(store, "Leaver");
	const Entity active = LoadCharacter(store, player);
	const Entity idle = MakeCharacter(store, CharacterDesc{});
	REQUIRE(AddRosterCharacter(store, player, idle));
	const Entity npc = MakeCharacter(store, CharacterDesc{});

	CHECK(ReclaimOrphanedCharacters(store) == 0);
	store.DestroyInstance(player);
	CHECK(ReclaimOrphanedCharacters(store) == 2);
	CHECK_FALSE(store.Alive(active));
	CHECK_FALSE(store.Alive(idle));
	CHECK(store.Alive(npc));
}

TEST_CASE("an outfit preset dresses the rig it names", "[scene][intent][outfit]") {
	Hosted world;
	Store &store = world.Store_;

	REQUIRE(OutfitPresets().size() >= 6);
	REQUIRE(OutfitPresets().front().Name == DEFAULT_OUTFIT);

	for (const OutfitPreset &preset : OutfitPresets()) {
		CAPTURE(preset.Name);
		CharacterDesc desc;
		desc.Outfit = preset.Name;
		const Entity model = MakeCharacter(store, desc);
		REQUIRE(model != NULL_ENTITY);
		CHECK(store.Get<CharacterOutfit>(model)->Preset == engine::core::Name(preset.Name));

		const auto tint = [&](std::string_view limb) {
			return store.Get<Visual>(store.FindFirstChild(model, limb))->Tint;
		};
		CHECK(tint("Head").R == Approx(preset.Head.R));
		CHECK(tint("Torso").G == Approx(preset.Torso.G));
		CHECK(tint("Left Arm").B == Approx(preset.Arms.B));
		CHECK(tint("Right Leg").R == Approx(preset.Legs.R));

		// The accessory is equipped through the accessory path: parented to the
		// model and carried by the root like a limb.
		size_t accessories = 0;
		store.EachChild(model, [&](Entity child) {
			if (!store.IsA(child, AccessoryClass())) return;
			accessories++;
			const Entity handle = store.FindFirstChild(child, "Handle");
			REQUIRE(handle != NULL_ENTITY);
			CHECK(store.Get<CharacterLimb>(handle)->Root == RootOf(store, model));
			CHECK(store.Get<Visual>(handle)->Tint.R == Approx(preset.AccessoryColour.R));
		});
		CHECK(accessories == (preset.Accessory == OutfitAccessory::None ? 0u : 1u));
	}

	// A name that is no preset builds nothing.
	CharacterDesc unknown;
	unknown.Outfit = "Nobody";
	CHECK(MakeCharacter(store, unknown) == NULL_ENTITY);

	// The player spawn policy reads `StarterPlayer.CharacterOutfit`.
	const Entity starterPlayer =
		ServiceOf(store, engine::ecs::Classes::Find(engine::core::Name("StarterPlayer")));
	const engine::core::Name medic("Medic");
	REQUIRE(store.SetProperty(starterPlayer, engine::core::Name("CharacterOutfit"), &medic, sizeof(medic)));
	const Entity player = AddPlayer(store, "Dressed");
	const Entity body = LoadCharacter(store, player);
	REQUIRE(body != NULL_ENTITY);
	CHECK(store.Get<CharacterOutfit>(body)->Preset == engine::core::Name("Medic"));

	// A name that is no preset falls back to Default rather than refusing a spawn.
	const engine::core::Name nobody("Nobody");
	REQUIRE(store.SetProperty(starterPlayer, engine::core::Name("CharacterOutfit"), &nobody, sizeof(nobody)));
	const Entity fallback = LoadCharacter(store, player);
	REQUIRE(fallback != NULL_ENTITY);
	CHECK(store.Get<CharacterOutfit>(fallback)->Preset == engine::core::Name(DEFAULT_OUTFIT));
}
