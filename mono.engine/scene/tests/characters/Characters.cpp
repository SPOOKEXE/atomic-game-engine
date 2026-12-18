// The blocky character: what it is made of, and who is allowed to drive it.
//
// **The rig's numbers have to add up or nothing else works**, which is the
// first case: the capsule's extent says where the feet are, so a rig whose
// parts sum to something else stands in or above its own floor. The height,
// the limb layout and the feet-not-centre convention are one arithmetic fact
// checked from three directions.
//
// The rest is the multiplayer case that has no other check: two players in one
// world, and a keyboard that must reach exactly one of them.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.scene.characters")
TEST_DEPENDS("engine.scene.part")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::AddPlayer;
using engine::scene::BodyKind;
using engine::scene::Bounds;
using engine::scene::Character;
using engine::scene::CHARACTER_HEIGHT;
using engine::scene::CharacterDesc;
using engine::scene::CharacterLimb;
using engine::scene::CharacterOf;
using engine::scene::CharacterRoot;
using engine::scene::Collider;
using engine::scene::Humanoid;
using engine::scene::InputState;
using engine::scene::KeyCode;
using engine::scene::LinkPlayerCharacters;
using engine::scene::LoadCharacter;
using engine::scene::LocalPlayer;
using engine::scene::MakeCharacter;
using engine::scene::MakePart;
using engine::scene::Motion;
using engine::scene::NetworkOwnerOf;
using engine::scene::PartDesc;
using engine::scene::PoseCharacters;
using engine::scene::R6_CAPSULE_HALF_SEGMENT;
using engine::scene::R6_CAPSULE_RADIUS;
using engine::scene::RemoveCharacter;
using engine::scene::RigidBody;
using engine::scene::SetPlayerCharacter;
using engine::scene::ShapeKind;
using engine::scene::TakeDamage;
using engine::scene::Transform;

namespace {
	// The possession changes since the last drain, without the roster records
	// that accompany them.
	std::vector<engine::scene::CharacterChange> Possessions(Store &store, uint64_t &cursor) {
		std::vector<engine::scene::CharacterChange> changes;
		engine::scene::TakeCharacterChanges(store, cursor, changes);
		std::erase_if(changes, [](const engine::scene::CharacterChange &change) {
			return change.Kind == engine::scene::CharacterChangeKind::Roster;
		});
		return changes;
	}

	// A furnished world: the classes registered, the services installed, and
	// the two control resources a client would have left behind.
	struct World {
		Store Store_{"characters-test"};
		Entity Eye;

		World() {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(Store_);
			Store_.SetResource(InputState{});
			Eye = Store_.CreateInstance(engine::scene::CameraClass(), "Eye");
			Store_.SetResource(engine::scene::ActiveCamera{Eye});
		}

		InputState &Input() {
			return *Store_.ResourceMutable<InputState>();
		}
	};

	// The character's parts, by the names Roblox uses. A rig that renamed one
	// would break every script written against it, so the names are part of
	// the contract rather than an implementation detail.
	Entity Limb(Store &store, Entity model, std::string_view name) {
		return store.FindFirstChild(model, name);
	}
}

TEST_CASE("a character's parts add up to its stated height", "[scene][characters]") {
	World world;
	Store &store = world.Store_;

	CharacterDesc desc;
	desc.Frame = CFrame(Vector3{10.0f, 0.0f, -4.0f});

	const Entity model = MakeCharacter(store, desc);
	REQUIRE(model != NULL_ENTITY);

	const Character *character = store.Get<Character>(model);
	REQUIRE(character != nullptr);

	// **The frame is the feet and the root is the centre.** An author places a
	// character on a floor; the half-height conversion happens once, in
	// `MakeCharacter`, and this is what pins it there.
	const Transform *root = store.Get<Transform>(character->Root);
	REQUIRE(root != nullptr);
	CHECK(root->Frame.Position.Y == Approx(CHARACTER_HEIGHT * 0.5f));
	CHECK(root->Frame.Position.X == Approx(10.0f));

	// The collider is the whole capsule, which is what makes the character one
	// body rather than six: radius and half segment in its extent, reaching
	// the feet, and the part's bounds its full size.
	const Collider *capsule = store.Get<Collider>(character->Root);
	REQUIRE(capsule != nullptr);
	CHECK(capsule->Shape == ShapeKind::Capsule);
	CHECK(capsule->Extent.X == Approx(R6_CAPSULE_RADIUS));
	CHECK(capsule->Extent.Y == Approx(R6_CAPSULE_HALF_SEGMENT));
	CHECK(capsule->Extent.X + capsule->Extent.Y == Approx(CHARACTER_HEIGHT * 0.5f));
	const Bounds *bounds = store.Get<Bounds>(character->Root);
	REQUIRE(bounds != nullptr);
	CHECK(bounds->HalfExtent.Y == Approx(CHARACTER_HEIGHT * 0.5f));
	CHECK(bounds->HalfExtent.X == Approx(R6_CAPSULE_RADIUS));

	// Crown to sole, from the limbs themselves. **This is the check that keeps
	// the rig honest**: the capsule's extent says where the feet are, so the
	// parts have to reach exactly that far.
	const Entity head = Limb(store, model, "Head");
	const Entity leg = Limb(store, model, "Left Leg");
	REQUIRE(head != NULL_ENTITY);
	REQUIRE(leg != NULL_ENTITY);

	const float crown = store.Get<Transform>(head)->Frame.Position.Y + store.Get<Bounds>(head)->HalfExtent.Y;
	const float sole = store.Get<Transform>(leg)->Frame.Position.Y - store.Get<Bounds>(leg)->HalfExtent.Y;
	CHECK(crown - sole == Approx(CHARACTER_HEIGHT));
	CHECK(sole == Approx(0.0f));

	// The humanoid steers a part it does not sit on, which is the whole reason
	// `Humanoid::RootPart` exists.
	const Humanoid *humanoid = store.Get<Humanoid>(character->Humanoid);
	REQUIRE(humanoid != nullptr);
	CHECK(humanoid->RootPart == character->Root);
	// Roblox's R6 hip height: the legs reach the ground.
	CHECK(humanoid->HipHeight == Approx(0.0f));

	// One kinematic body the controller step moves, and five passengers. A
	// limb with a `Motion` would be integrated and fight the pose pass every
	// tick.
	CHECK(store.Get<Motion>(character->Root) != nullptr);
	CHECK(store.Get<RigidBody>(character->Root)->Kind == BodyKind::Kinematic);
	CHECK(store.Has<CharacterRoot>(character->Root));
	CHECK(store.Get<Motion>(leg) == nullptr);
}

TEST_CASE("limbs follow the root and their bones, and the root stays the only body", "[scene][characters]") {
	World world;
	Store &store = world.Store_;

	const Entity model = MakeCharacter(store, CharacterDesc{});
	const Character *character = store.Get<Character>(model);
	REQUIRE(character != nullptr);

	// Moving the root moves every limb by the same offset. Six limbs and the
	// model itself, which carries an identity limb row so its own placement
	// does not stay behind.
	const Entity head = Limb(store, model, "Head");
	const CFrame rest = engine::scene::CharacterLimbFrame(store, *store.Get<CharacterLimb>(head));
	store.Set(character->Root, Transform{CFrame(Vector3{100.0f, 20.0f, -3.0f})});
	CHECK(PoseCharacters(store) == 7);
	CHECK(store.Get<Transform>(head)->Frame.Position.X == Approx(100.0f + rest.Position.X));
	CHECK(store.Get<Transform>(head)->Frame.Position.Y == Approx(20.0f + rest.Position.Y));
	CHECK(store.Get<Transform>(model)->Frame.Position.Y == Approx(20.0f));

	// The R6 rig is on the root and the animator under the humanoid poses it.
	const auto *skeleton = store.Get<engine::scene::Skeleton>(character->Root);
	REQUIRE(skeleton != nullptr);
	CHECK(skeleton->JointCount == 7);
	CHECK(engine::scene::AnimatorFor(store, character->Root) != NULL_ENTITY);
	CHECK(
		engine::scene::RigFor(store, engine::scene::AnimatorFor(store, character->Root)) == character->Root
	);

	const Entity arm = Limb(store, model, "Right Arm");
	const Entity leg = Limb(store, model, "Left Leg");
	const CharacterLimb *row = store.Get<CharacterLimb>(arm);
	REQUIRE(row != nullptr);
	REQUIRE(row->Bone != NULL_ENTITY);
	CHECK(store.InstanceNameOf(row->Bone) == engine::core::Name("RightShoulder"));
	const CFrame legRest = engine::scene::CharacterLimbFrame(store, *store.Get<CharacterLimb>(leg));

	// Swing the shoulder forward a quarter turn about the joint, as a sampled
	// clip would. The arm's centre sits (0.5, -0.5, 0) from the shoulder pivot
	// at (1, 1, 0) in the root, so it swings up to pivot height and forward (-Z).
	store.Set(character->Root, Transform{CFrame(Vector3{10.0f, 2.5f, 0.0f})});
	engine::scene::Bone bone = *store.Get<engine::scene::Bone>(row->Bone);
	bone.Transform = CFrame::Angles(1.5707963f, 0.0f, 0.0f);
	store.Set(row->Bone, bone);
	CHECK(PoseCharacters(store) == 7);

	const Vector3 centre = store.Get<Transform>(arm)->Frame.Position;
	CHECK(centre.X == Approx(10.0f + 1.5f));
	CHECK(centre.Y == Approx(2.5f + 1.0f));
	CHECK(centre.Z == Approx(-0.5f).margin(1e-4));

	// The other limbs keep their rest pose, and only the root simulates.
	CHECK(store.Get<Transform>(leg)->Frame.Position.X == Approx(legRest.Position.X + 10.0f));
	size_t simulated = 0;
	store.EachDescendant(model, [&](Entity entity) {
		if (store.Get<Motion>(entity) != nullptr) simulated++;
	});
	CHECK(simulated == 1);
	CHECK(store.Get<Motion>(character->Root) != nullptr);

	// A root that has gone leaves its limbs where they fell rather than
	// collapsing them onto the origin.
	const float fell = store.Get<Transform>(head)->Frame.Position.X;
	store.DestroyInstance(character->Root);
	CHECK(PoseCharacters(store) == 0);
	CHECK(store.Get<Transform>(head)->Frame.Position.X == Approx(fell));
}

// The pass shares each bone's product between a character's limbs, and must
// land every limb on the very bits the one-limb walk gives.
TEST_CASE("posed limbs are the bits of their own bone chain walk", "[scene][characters]") {
	World world;
	Store &store = world.Store_;
	std::vector<Entity> models;
	for (int index = 0; index < 3; index++) {
		CharacterDesc desc;
		desc.Frame = CFrame(Vector3{static_cast<float>(index) * 5.0f, 3.0f, 0.0f});
		models.push_back(MakeCharacter(store, desc));
	}
	// A different turn on every bone, so no two chains multiply alike.
	float angle = 0.1f;
	store.Each<engine::scene::Bone>([&](Entity, engine::scene::Bone &bone) {
		bone.Transform =
			CFrame::Angles(angle, angle * 0.7f, -angle * 0.3f) * CFrame(Vector3{angle, 0.0f, 0.0f});
		angle += 0.137f;
	});
	for (const Entity model : models) {
		const Character *character = store.Get<Character>(model);
		REQUIRE(character != nullptr);
		store.Set(
			character->Root, Transform{CFrame(Vector3{1.25f, 7.5f, -2.0f}) * CFrame::Angles(0.0f, 0.4f, 0.0f)}
		);
	}
	REQUIRE(PoseCharacters(store) == 21);

	size_t compared = 0;
	store.Each<const CharacterLimb, const Transform>(
		[&](Entity, const CharacterLimb &limb, const Transform &placed) {
			const CFrame expected =
				store.Get<Transform>(limb.Root)->Frame * engine::scene::CharacterLimbFrame(store, limb);
			CHECK(placed.Frame.Position.X == expected.Position.X);
			CHECK(placed.Frame.Position.Y == expected.Position.Y);
			CHECK(placed.Frame.Position.Z == expected.Position.Z);
			CHECK(placed.Frame.QuaternionX == expected.QuaternionX);
			CHECK(placed.Frame.QuaternionY == expected.QuaternionY);
			CHECK(placed.Frame.QuaternionZ == expected.QuaternionZ);
			CHECK(placed.Frame.QuaternionW == expected.QuaternionW);
			compared++;
		}
	);
	CHECK(compared == 21);
}

TEST_CASE("a cloned character is its own rig", "[scene][characters]") {
	World world;
	Store &store = world.Store_;

	const Entity model = MakeCharacter(store, CharacterDesc{});
	const Entity copy = store.CloneInstance(model);
	REQUIRE(copy != NULL_ENTITY);
	const Character rig = *store.Get<Character>(model);
	const Character copied = *store.Get<Character>(copy);
	CHECK(store.ParentOf(copied.Root) == copy);
	CHECK(store.ParentOf(copied.Humanoid) == copy);

	// The original walks away and the copy's limbs stay with the copy's root.
	const Entity head = Limb(store, copy, "Head");
	const CFrame rest = engine::scene::CharacterLimbFrame(store, *store.Get<CharacterLimb>(head));
	store.Set(rig.Root, Transform{CFrame(Vector3{100.0f, 20.0f, -3.0f})});
	store.Set(copied.Root, Transform{CFrame(Vector3{-5.0f, 0.0f, 0.0f})});
	PoseCharacters(store);
	CHECK(store.Get<Transform>(head)->Frame.Position.X == Approx(-5.0f + rest.Position.X));
	CHECK(store.Get<Transform>(head)->Frame.Position.Y == Approx(rest.Position.Y));
}

TEST_CASE("the local player's input drives one character and never somebody else's", "[scene][characters]") {
	World world;
	Store &store = world.Store_;

	const Entity mine = AddPlayer(store, "Player1", true);
	const Entity theirs = AddPlayer(store, "Player2");
	REQUIRE(mine != NULL_ENTITY);
	REQUIRE(theirs != NULL_ENTITY);

	const Entity myModel = LoadCharacter(store, mine);
	const Entity theirModel = LoadCharacter(store, theirs);
	REQUIRE(myModel != NULL_ENTITY);
	REQUIRE(theirModel != NULL_ENTITY);

	// Named after the player, which is what makes `workspace:FindFirstChild(
	// player.Name)` the lookup a game script already knows how to write.
	CHECK(store.InstanceNameOf(myModel) == engine::core::Name("Player1"));

	// Each body belongs to its own player, so a client may move one and only
	// one.
	CHECK(NetworkOwnerOf(store, store.Get<Character>(myModel)->Root) == mine);
	CHECK(NetworkOwnerOf(store, store.Get<Character>(theirModel)->Root) == theirs);

	// What `Player:Move` records on this machine.
	REQUIRE(engine::scene::SetLocalMove(store, Vector3{0.0f, 0.0f, -1.0f}, false));

	// **One, and this is the case the whole scoping rule exists for.** Two
	// clients in one world writing every humanoid means each machine walks
	// both characters, and the two fight over one body every tick.
	CHECK(engine::scene::ApplyLocalIntent(store));
	CHECK(engine::scene::CommandOf(store, store.Get<Character>(myModel)->Humanoid).Move.Magnitude() > 0.5f);
	CHECK(
		engine::scene::CommandOf(store, store.Get<Character>(theirModel)->Humanoid).Move.Magnitude() ==
		Approx(0.0f)
	);

	// Between a death and a respawn there is no body, and keys pressed into
	// that gap must not reach anybody else's.
	CHECK(RemoveCharacter(store, mine));
	CHECK(CharacterOf(store, mine) == NULL_ENTITY);
	CHECK_FALSE(engine::scene::ApplyLocalIntent(store));
}

TEST_CASE("loading a character twice leaves one", "[scene][characters]") {
	World world;
	Store &store = world.Store_;

	const Entity player = AddPlayer(store, "Player1");
	const Entity first = LoadCharacter(store, player);
	const Entity second = LoadCharacter(store, player);

	REQUIRE(second != NULL_ENTITY);
	CHECK(first != second);

	// **The old one is destroyed rather than orphaned.** A player holding two
	// characters is two things a camera could follow and two humanoids the
	// controls would drive at once.
	CHECK(!store.Alive(first));
	CHECK(CharacterOf(store, player) == second);

	// Something that is not a player has no character to load.
	CHECK(LoadCharacter(store, engine::scene::WorkspaceOf(store)) == NULL_ENTITY);
}

TEST_CASE("Player.Character is the one hook a game needs", "[scene][characters]") {
	World world;
	Store &store = world.Store_;

	const Entity player = AddPlayer(store, "Player1", true);
	REQUIRE(player != NULL_ENTITY);

	// **A rig a script built, not one `MakeCharacter` built**, which is the
	// whole point: a model with a humanoid and a root in it is a character,
	// however it got there.
	const Entity model = store.CreateInstance(engine::scene::ModelClass(), "Bob");
	store.SetParent(model, engine::scene::WorkspaceOf(store));
	store.Set(model, Transform{CFrame(Vector3{0.0f, 3.0f, 0.0f})});

	PartDesc rootDesc;
	rootDesc.Frame = CFrame(Vector3{0.0f, 3.0f, 0.0f});
	rootDesc.Size = Vector3{2.0f, CHARACTER_HEIGHT, 1.0f};
	rootDesc.Simulated = true;
	const Entity root = MakePart(store, rootDesc);
	store.SetInstanceName(root, "HumanoidRootPart");
	store.SetParent(root, model);

	const Entity humanoid = store.CreateInstance(engine::scene::HumanoidClass(), "Humanoid");
	store.SetParent(humanoid, model);
	store.Set(humanoid, Humanoid{});

	// Nothing is linked yet, so the two gates every mover reads are shut.
	CHECK(CharacterOf(store, player) == NULL_ENTITY);
	CHECK_FALSE(engine::scene::ApplyLocalIntent(store));

	// **The assignment, and it resolves the rig by itself.** `Humanoid::
	// RootPart` was never set by the script; without it the character step
	// would look for a collider on the humanoid instance, which has no place in
	// the world at all.
	REQUIRE(SetPlayerCharacter(store, player, model));
	CHECK(CharacterOf(store, player) == model);
	CHECK(store.Get<Character>(model)->Root == root);
	CHECK(store.Get<Character>(model)->Humanoid == humanoid);
	CHECK(engine::scene::PlayerOf(store, model) == player);
	CHECK(store.Get<Humanoid>(humanoid)->RootPart == root);

	// Ownership of the body follows the assignment, which is what lets the
	// client that owns it move it and no one else.
	CHECK(NetworkOwnerOf(store, root) == player);

	// The local player's input finds it now, and nothing was told anything
	// beyond the assignment above.
	REQUIRE(engine::scene::SetLocalMove(store, Vector3{0.0f, 0.0f, -1.0f}, false));
	CHECK(engine::scene::ApplyLocalIntent(store));
	CHECK(engine::scene::CommandOf(store, humanoid).Move.Magnitude() > 0.5f);

	// **Released mid-stride, and the body stops.** Revoking the lease writes
	// neutral intent; without it the humanoid would keep its last direction
	// for ever, because nobody drives it any more.
	REQUIRE(SetPlayerCharacter(store, player, NULL_ENTITY));
	CHECK(CharacterOf(store, player) == NULL_ENTITY);
	CHECK(store.Get<Humanoid>(humanoid)->MoveDirection.Magnitude() == Approx(0.0f));
	CHECK(engine::scene::CommandOf(store, humanoid).Move.Magnitude() == Approx(0.0f));
	CHECK(engine::scene::PossessorOf(store, model) == NULL_ENTITY);
	CHECK(engine::scene::PlayerOf(store, model) == player);
	CHECK_FALSE(engine::scene::ApplyLocalIntent(store));

	// **A model with no humanoid is refused where the mistake is made.** The
	// alternative is a player pointing at furniture and a W key that silently
	// does nothing, which is the bug this whole path exists to make loud.
	const Entity crate = MakePart(store, PartDesc{});
	CHECK(!SetPlayerCharacter(store, player, crate));
	CHECK(CharacterOf(store, player) == NULL_ENTITY);

	// The same assignment through the property a script reaches, which is the
	// whole of `player.Character = model`.
	const engine::ecs::PropertyDescriptor *property = nullptr;
	for (const auto &candidate : engine::ecs::Classes::Describe(engine::scene::PlayerClass()).Properties) {
		if (candidate.Name == engine::core::Name("Character")) {
			property = &candidate;
		}
	}
	REQUIRE(property != nullptr);
	REQUIRE(property->Writable);
	CHECK(property->Set(store, player, &model));
	CHECK(CharacterOf(store, player) == model);
	Entity read = NULL_ENTITY;
	CHECK(property->Get(store, player, &read));
	CHECK(read == model);
	const Entity cleared = NULL_ENTITY;
	CHECK(property->Set(store, player, &cleared));
	CHECK(CharacterOf(store, player) == NULL_ENTITY);
}

TEST_CASE("a replicated assignment builds the same rig", "[scene][characters]") {
	World world;
	Store &store = world.Store_;

	const Entity player = AddPlayer(store, "Player1", true);
	const Entity model = LoadCharacter(store, player);
	REQUIRE(model != NULL_ENTITY);

	const Entity humanoid = store.Get<Character>(model)->Humanoid;

	// **What a client receives: the `PlayerCharacters` row and nothing else
	// resolved.** `Character` crosses the wire too, but the two arrive as
	// separate component streams and the frame between them is real - and a
	// client whose `SubmitMove` refuses on that frame sends no keys at all.
	store.Remove<Character>(model);
	REQUIRE(engine::scene::SetLocalMove(store, Vector3{0.0f, 0.0f, -1.0f}, false));
	CHECK_FALSE(engine::scene::ApplyLocalIntent(store));

	CHECK(LinkPlayerCharacters(store) == 1);
	CHECK(store.Get<Character>(model)->Humanoid == humanoid);

	// Settled, it costs two reads and reports nothing.
	CHECK(LinkPlayerCharacters(store) == 0);

	CHECK(engine::scene::ApplyLocalIntent(store));

	// **A model destroyed under its player releases the player.** Left alone
	// the reference dangles and the pass retries the same dead entity every
	// tick for the life of the world.
	store.DestroyInstance(model);
	CHECK(LinkPlayerCharacters(store) == 1);
	CHECK(CharacterOf(store, player) == NULL_ENTITY);
	CHECK(engine::scene::RosterOf(store, player).empty());
	CHECK(LinkPlayerCharacters(store) == 0);
}

TEST_CASE("an NPC is never collected, because it never had an owner", "[scene][characters]") {
	// Roster membership is the test rather than the presence of a `Character`,
	// and a scripted character is in no roster. Collecting those would empty
	// every examples scene in the repository on its first tick.
	World world;
	Store &store = world.Store_;

	CharacterDesc desc;
	desc.Frame = CFrame(Vector3{4.0f, 0.0f, 0.0f});
	const Entity npc = MakeCharacter(store, desc);
	REQUIRE(npc != NULL_ENTITY);

	const Character *rig = store.Get<Character>(npc);
	REQUIRE(rig != nullptr);
	REQUIRE(engine::scene::PlayerOf(store, npc) == NULL_ENTITY);

	CHECK(engine::scene::ReclaimOrphanedCharacters(store) == 0);
	CHECK(store.Alive(npc));
}

TEST_CASE("a replica may not take health off anybody", "[scene][characters]") {
	// **The authority decision, and it is one rule with two doors.**
	// `ecs::Store::SetProperty` already refuses every property write in a
	// replica - that is where this engine answers "who owns a row" - and
	// `TakeDamage` makes the same refusal for the C++ door. A client holds a
	// copy of every `scene.Humanoid` in the world, so a client allowed to
	// subtract from one is a client deciding who died.
	World world;
	Store &store = world.Store_;

	const Entity player = AddPlayer(store, "Owned");
	const Entity body = LoadCharacter(store, player);
	REQUIRE(body != NULL_ENTITY);
	const Entity humanoid = store.Get<Character>(body)->Humanoid;

	const engine::ecs::PropertyDescriptor *health = nullptr;
	for (const auto &property : engine::ecs::Classes::Describe(engine::scene::HumanoidClass()).Properties) {
		if (property.Name == engine::core::Name("Health")) {
			health = &property;
		}
	}

	// **Writable, deliberately.** Declaring it read-only would have stopped the
	// *server* script that wants to kill somebody, which is the ordinary way a
	// game does it - the question is who is asking, not whether the value has a
	// meaningful assignment.
	REQUIRE(health != nullptr);
	REQUIRE(health->Writable);

	store.SetAdoptOnly(true);

	// **Lethal, so the *return* is an assertion too.** A replica allowed to run
	// this would report the kill as well as taking the health, and a case that
	// only ever asked for a scratch would pass on the return value whether the
	// refusal was there or not.
	CHECK_FALSE(TakeDamage(store, humanoid, 1000.0f));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(100.0f));

	const float wanted = 1000.0f;
	CHECK_FALSE(store.SetProperty(humanoid, *health, &wanted, sizeof(float)));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(100.0f));

	// The same two calls against the authority, so the refusal above is about
	// the world and not about the arguments.
	store.SetAdoptOnly(false);
	CHECK_FALSE(TakeDamage(store, humanoid, 25.0f));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(75.0f));
	CHECK(store.SetProperty(humanoid, *health, &wanted, sizeof(float)));
}

TEST_CASE("health and its ceiling are clamped against each other on every door", "[scene][characters]") {
	// `Health` clamps against `MaxHealth`, and lowering the ceiling pulls the
	// health down, so the ceiling means something beyond a bar a game draws.
	World world;
	Store &store = world.Store_;

	const Entity model = MakeCharacter(store, CharacterDesc{});
	const Entity humanoid = store.Get<Character>(model)->Humanoid;

	const auto property = [&](std::string_view name) {
		const engine::ecs::PropertyDescriptor *found = nullptr;
		for (const auto &candidate :
			 engine::ecs::Classes::Describe(engine::scene::HumanoidClass()).Properties) {
			if (candidate.Name == engine::core::Name(name)) {
				found = &candidate;
			}
		}
		return found;
	};

	const engine::ecs::PropertyDescriptor *health = property("Health");
	const engine::ecs::PropertyDescriptor *ceiling = property("MaxHealth");
	REQUIRE(health != nullptr);
	REQUIRE(ceiling != nullptr);

	// Clamped rather than refused, which is `ClampedProperty`'s own argument: a
	// bar driven off a falling number overshoots at both ends, and a refusal
	// would leave a character alive on the frame a game meant to kill them.
	float wanted = 5000.0f;
	CHECK(health->Set(store, humanoid, &wanted));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(100.0f));

	wanted = -5.0f;
	CHECK(health->Set(store, humanoid, &wanted));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(0.0f));
	CHECK(engine::scene::IsDead(*store.Get<Humanoid>(humanoid)));

	wanted = 250.0f;
	CHECK(ceiling->Set(store, humanoid, &wanted));
	wanted = 250.0f;
	CHECK(health->Set(store, humanoid, &wanted));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(250.0f));

	// **The ceiling takes the health down with it**, which is Roblox's rule and
	// the only one that leaves the two numbers able to agree: without it a
	// humanoid reports more life than it is allowed to have and nothing can say
	// which of the two is wrong.
	wanted = 40.0f;
	CHECK(ceiling->Set(store, humanoid, &wanted));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(40.0f));

	float read = 0.0f;
	CHECK(ceiling->Get(store, humanoid, &read));
	CHECK(read == Approx(40.0f));

	// A ceiling of zero is a thing that cannot be alive, and it falls out of the
	// clamp rather than being a second rule.
	wanted = 0.0f;
	CHECK(ceiling->Set(store, humanoid, &wanted));
	CHECK(engine::scene::IsDead(*store.Get<Humanoid>(humanoid)));

	// A row written past the property doors (a replicated delta, a loaded file,
	// a raw `Store::Set`) is pulled back by the next damage or clamp.
	wanted = 100.0f;
	CHECK(ceiling->Set(store, humanoid, &wanted));

	store.GetMutable<Humanoid>(humanoid)->Health = 500.0f;
	CHECK_FALSE(TakeDamage(store, humanoid, 10.0f));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(100.0f));

	store.GetMutable<Humanoid>(humanoid)->Health = 500.0f;
	store.GetMutable<Humanoid>(humanoid)->MaxHealth = 60.0f;
	CHECK(engine::scene::ClampHealth(*store.GetMutable<Humanoid>(humanoid)));
	CHECK(store.Get<Humanoid>(humanoid)->Health == Approx(60.0f));

	store.GetMutable<Humanoid>(humanoid)->MaxHealth = -4.0f;
	CHECK(engine::scene::ClampHealth(*store.GetMutable<Humanoid>(humanoid)));
	CHECK(store.Get<Humanoid>(humanoid)->MaxHealth == 0.0f);
	CHECK(engine::scene::IsDead(*store.Get<Humanoid>(humanoid)));
}

TEST_CASE("a wounded character comes back wounded from a file", "[scene][characters]") {
	// **Health is on `scene.Humanoid`, which is registered with the generated
	// serialiser** - so this is not a check that somebody wrote a field into a
	// hand-written pair. It is a check that the two floats went into the object
	// representation rather than off the end of it: a world saved mid-fight and
	// reopened at full health would be a save format that quietly discards the
	// fact the whole entry is about.
	World world;
	Store &store = world.Store_;

	const Entity player = AddPlayer(store, "Wounded");
	const Entity body = LoadCharacter(store, player);
	REQUIRE(body != NULL_ENTITY);
	const Entity humanoid = store.Get<Character>(body)->Humanoid;

	REQUIRE_FALSE(TakeDamage(store, humanoid, 30.0f));
	store.GetMutable<Humanoid>(humanoid)->MaxHealth = 120.0f;

	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));

	Store restored("characters-test.restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const Humanoid *back = restored.Get<Humanoid>(humanoid);
	REQUIRE(back != nullptr);
	CHECK(back->Health == Approx(70.0f));
	CHECK(back->MaxHealth == Approx(120.0f));
	CHECK_FALSE(engine::scene::IsDead(*back));
}

TEST_CASE("a character arriving and leaving is recorded once, in order", "[scene][characters]") {
	uint64_t cursor = 0;
	// **What `Player.CharacterAdded` and `CharacterRemoving` are built on, and
	// the queue deliberately does not carry all of it.** `scene` is L7 and a
	// signal is L9, so the transitions are written down here and whoever owns a
	// scripting layer drains them - the same split `ecs::Store::TakeTreeChanges`
	// is on.
	//
	// **A body that is *destroyed* is not this queue's to report.** Dying in this
	// engine is being destroyed, so a queue drained a tick later would hand a
	// handler a model it cannot read a property off - `script` fires
	// `CharacterRemoving` from `Store::OnDescendantRemoving` instead, while the
	// model is still whole. What is left here is the release that did not
	// destroy, which is `player.Character = nil`.
	World world;
	Store &store = world.Store_;

	const Entity player = AddPlayer(store, "Recorded");
	REQUIRE(player != NULL_ENTITY);

	std::vector<engine::scene::CharacterChange> changes;
	changes = Possessions(store, cursor);
	CHECK(changes.empty());

	const Entity firstBody = LoadCharacter(store, player);
	REQUIRE(firstBody != NULL_ENTITY);

	changes = Possessions(store, cursor);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Kind == engine::scene::CharacterChangeKind::Added);
	CHECK(changes[0].Player == player);
	CHECK(changes[0].Character == firstBody);

	// **Drained, not read**, so a handler that respawns somebody records into an
	// empty list rather than appending to the one being walked.
	changes = Possessions(store, cursor);
	CHECK(changes.empty());

	// **A release that keeps the body is the one departure this queue carries**,
	// and the model is deliberately still alive afterwards - Roblox's
	// `player.Character = nil` does not destroy anything either.
	REQUIRE(SetPlayerCharacter(store, player, NULL_ENTITY));
	CHECK(store.Alive(firstBody));

	changes = Possessions(store, cursor);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Kind == engine::scene::CharacterChangeKind::Removing);
	CHECK(changes[0].Character == firstBody);

	// **A respawn over a live body records the arrival and nothing else.** The
	// old model is destroyed, which is the hook's to report; a version that
	// queued it as well would fire twice in the language bindings.
	const Entity secondBody = LoadCharacter(store, player);
	REQUIRE(secondBody != NULL_ENTITY);
	const Entity thirdBody = LoadCharacter(store, player);
	REQUIRE(thirdBody != NULL_ENTITY);
	CHECK_FALSE(store.Alive(secondBody));

	changes = Possessions(store, cursor);
	REQUIRE(changes.size() == 2);
	CHECK(changes[0].Kind == engine::scene::CharacterChangeKind::Added);
	CHECK(changes[0].Character == secondBody);
	CHECK(changes[1].Kind == engine::scene::CharacterChangeKind::Added);
	CHECK(changes[1].Character == thirdBody);

	// **Re-linking the body a player already holds records nothing**, which is
	// what makes `LinkPlayerCharacters` cheap to run every tick - a version that
	// recorded would fire `CharacterAdded` once per tick for ever.
	CHECK(SetPlayerCharacter(store, player, thirdBody));
	(void)LinkPlayerCharacters(store);
	changes = Possessions(store, cursor);
	CHECK(changes.empty());
}

TEST_CASE("A replica reports the characters it adopts", "[scene][characters]") {
	uint64_t cursor = 0;
	// The rows arrive from a snapshot, as a client's do, so nothing here goes
	// through the calls that record a change.
	World world;
	Store &store = world.Store_;
	const Entity player = AddPlayer(store, "Adopted");
	const Entity first = LoadCharacter(store, player);
	REQUIRE(first != NULL_ENTITY);
	const auto held = *store.Get<engine::scene::PlayerCharacters>(player);
	(void)Possessions(store, cursor);

	store.SetAdoptOnly(true);

	// Met already holding one.
	CHECK(Possessions(store, cursor).empty());

	const auto adopt = [&](Entity active) {
		store.SetAdoptOnly(false);
		auto row = held;
		row.Active = active;
		store.Set(player, row);
		store.SetAdoptOnly(true);
		return Possessions(store, cursor);
	};

	std::vector<engine::scene::CharacterChange> changes = adopt(NULL_ENTITY);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Kind == engine::scene::CharacterChangeKind::Removing);
	CHECK(changes[0].Character == first);

	changes = adopt(first);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Kind == engine::scene::CharacterChangeKind::Added);
	CHECK(changes[0].Player == player);
	CHECK(changes[0].Character == first);
	CHECK(Possessions(store, cursor).empty());
}
