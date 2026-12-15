#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

// Persistent body identities: their codec, the authority that mints them, and
// the identity a character root receives.

TEST_SUITE_ID("engine.scene.bodyidentity")

using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

TEST_CASE("body identity has a stable codec and refuses a live key collision", "[scene][body-identity]") {
	RegisterSceneClasses();
	Store store("body identity identity");
	const Entity first = store.Create();
	const Entity second = store.Create();
	const BodyIdentity identity{{17, 23}, 4};
	REQUIRE(AssignBodyIdentity(store, first, identity));
	CHECK_FALSE(AssignBodyIdentity(store, second, identity));

	engine::core::ByteWriter writer;
	WriteBodyIdentities(writer, &identity, 1);
	BodyIdentity decoded{};
	engine::core::ByteReader reader(writer.Bytes());
	ReadBodyIdentities(reader, &decoded, 1);
	CHECK_FALSE(reader.Failed());
	CHECK(decoded.Key == identity.Key);
	CHECK(decoded.Generation == identity.Generation);
}

TEST_CASE(
	"authority identity allocation is deterministic, monotone, and persisted in the store",
	"[scene][body-identity]"
) {
	RegisterSceneClasses();
	Store store("body identity authority");
	REQUIRE(ConfigureBodyIdentityAuthority(store, 0x1234, 41));
	const BodyIdentity first = MintBodyIdentity(store);
	const BodyIdentity second = MintBodyIdentity(store);
	CHECK(first.Key == BodyKey{0x1234, 41});
	CHECK(second.Key == BodyKey{0x1234, 42});
	CHECK(first.Generation == 1);
	CHECK_FALSE(ConfigureBodyIdentityAuthority(store, 0x9876, 1));
}

TEST_CASE(
	"characters a scene made before its world was hosted join the host's keys", "[scene][body-identity]"
) {
	RegisterSceneClasses();
	Store store("body identity scene");
	InstallServices(store);
	const Entity first = store.Get<Character>(MakeCharacter(store, CharacterDesc{}))->Root;
	const Entity second = store.Get<Character>(MakeCharacter(store, CharacterDesc{}))->Root;
	REQUIRE(ConfigureBodyIdentityAuthority(store, 0x1234));
	CHECK(store.Get<BodyIdentity>(first)->Key == BodyKey{0x1234, 1});
	CHECK(store.Get<BodyIdentity>(second)->Key == BodyKey{0x1234, 2});
	CHECK(MintBodyIdentity(store).Key == BodyKey{0x1234, 3});
	CHECK_FALSE(ConfigureBodyIdentityAuthority(store, 0x9876));
}

TEST_CASE(
	"a newly spawned or cloned character root receives one unique body identity", "[scene][body-identity]"
) {
	RegisterSceneClasses();
	Store store("body identity characters");
	InstallServices(store);
	const Entity first = MakeCharacter(store, CharacterDesc{});
	const Entity second = MakeCharacter(store, CharacterDesc{});
	REQUIRE(first != engine::ecs::NULL_ENTITY);
	REQUIRE(second != engine::ecs::NULL_ENTITY);
	const Entity firstRoot = store.Get<Character>(first)->Root;
	const Entity secondRoot = store.Get<Character>(second)->Root;
	const auto *firstIdentity = store.Get<BodyIdentity>(firstRoot);
	const auto *secondIdentity = store.Get<BodyIdentity>(secondRoot);
	REQUIRE(firstIdentity != nullptr);
	REQUIRE(secondIdentity != nullptr);
	CHECK(firstIdentity->Key != secondIdentity->Key);

	const Entity copiedRoot = store.CloneInstance(firstRoot);
	REQUIRE(copiedRoot != engine::ecs::NULL_ENTITY);
	BodyIdentity copyIdentity;
	REQUIRE(EnsureBodyIdentity(store, copiedRoot, copyIdentity));
	CHECK(copyIdentity.Key != firstIdentity->Key);
}
