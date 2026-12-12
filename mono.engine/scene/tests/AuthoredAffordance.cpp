#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.authoredaffordance")

TEST_CASE(
	"part affordances are explicitly authored and survive cloning and snapshots",
	"[scene][affordance][optional]"
) {
	using namespace engine;
	scene::RegisterSceneComponents();
	ecs::Store store("authored-affordance");
	const auto plain = store.CreateInstance(scene::PartClass(), "Plain");
	REQUIRE(plain != ecs::NULL_ENTITY);
	CHECK_FALSE(store.Get<scene::AuthoredAffordance>(plain));
	core::Name id, kind;
	bool enabled = true;
	REQUIRE(store.GetProperty(plain, core::Name("AffordanceId"), &id, sizeof(id)));
	REQUIRE(store.GetProperty(plain, core::Name("AffordanceKind"), &kind, sizeof(kind)));
	REQUIRE(store.GetProperty(plain, core::Name("AffordanceEnabled"), &enabled, sizeof(enabled)));
	CHECK_FALSE(id.IsValid());
	CHECK(kind == core::Name("None"));
	CHECK_FALSE(enabled);
	REQUIRE(store.SetProperty(plain, core::Name("AffordanceId"), &id, sizeof(id)));
	REQUIRE(store.SetProperty(plain, core::Name("AffordanceKind"), &kind, sizeof(kind)));
	REQUIRE(store.SetProperty(plain, core::Name("AffordanceEnabled"), &enabled, sizeof(enabled)));
	CHECK_FALSE(store.Get<scene::AuthoredAffordance>(plain));

	const auto authored = store.CreateInstance(scene::PartClass(), "Authored");
	id = core::Name("door/interact");
	kind = core::Name("Interactable");
	enabled = true;
	REQUIRE(store.SetProperty(authored, core::Name("AffordanceKind"), &kind, sizeof(kind)));
	REQUIRE(store.SetProperty(authored, core::Name("AffordanceId"), &id, sizeof(id)));
	REQUIRE(store.SetProperty(authored, core::Name("AffordanceEnabled"), &enabled, sizeof(enabled)));
	const auto clone = store.CloneInstance(authored);
	REQUIRE(clone != ecs::NULL_ENTITY);
	const auto plainClone = store.CloneInstance(plain);
	REQUIRE(plainClone != ecs::NULL_ENTITY);
	CHECK_FALSE(store.Get<scene::AuthoredAffordance>(plainClone));
	core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	ecs::Store restored("affordance-restored");
	core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	for (const auto entity : {authored, clone}) {
		const auto *value = restored.Get<scene::AuthoredAffordance>(entity);
		REQUIRE(value);
		CHECK(value->Id == id);
		CHECK(value->Kind == scene::AuthoredAffordanceKind::Interactable);
		CHECK(value->Enabled);
	}
	CHECK_FALSE(restored.Get<scene::AuthoredAffordance>(plain));
	CHECK_FALSE(restored.Get<scene::AuthoredAffordance>(plainClone));

	// Disabling a tag keeps its authored identity. Clearing every field removes it.
	enabled = false;
	REQUIRE(restored.SetProperty(clone, core::Name("AffordanceEnabled"), &enabled, sizeof(enabled)));
	REQUIRE(restored.Get<scene::AuthoredAffordance>(clone));
	CHECK(restored.Get<scene::AuthoredAffordance>(clone)->Id == id);
	id = {};
	kind = core::Name("None");
	REQUIRE(restored.SetProperty(clone, core::Name("AffordanceId"), &id, sizeof(id)));
	REQUIRE(restored.SetProperty(clone, core::Name("AffordanceKind"), &kind, sizeof(kind)));
	CHECK_FALSE(restored.Get<scene::AuthoredAffordance>(clone));
}

namespace {
	// A world with a character at the origin and three tagged parts around it.
	struct Neighbourhood {
		engine::ecs::Store World{"affordance-neighbourhood"};
		engine::ecs::Entity Model;
		engine::ecs::Entity Door;
		engine::ecs::Entity FarDoor;
		engine::ecs::Entity Crate;

		engine::ecs::Entity
		Place(engine::core::Vector3 centre, engine::scene::AuthoredAffordance affordance) {
			engine::scene::PartDesc desc;
			desc.Frame = engine::core::CFrame(centre);
			desc.Size = engine::core::Vector3{2.0f, 2.0f, 2.0f};
			desc.Simulated = false;
			const auto part = engine::scene::MakePart(World, desc);
			World.SetParent(part, engine::scene::WorkspaceOf(World));
			World.Set<engine::scene::AuthoredAffordance>(part, affordance);
			return part;
		}

		Neighbourhood() {
			using engine::core::Name;
			using engine::scene::AuthoredAffordanceKind;
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(World);
			Model = engine::scene::MakeCharacter(World, engine::scene::CharacterDesc{});
			Door =
				Place({0.0f, 3.0f, 6.0f}, {Name("door/front"), AuthoredAffordanceKind::Interactable, true});
			FarDoor =
				Place({0.0f, 3.0f, 40.0f}, {Name("door/far"), AuthoredAffordanceKind::Interactable, true});
			Crate = Place({4.0f, 1.0f, 0.0f}, {Name("cover/crate"), AuthoredAffordanceKind::Cover, true});
		}
	};
}

TEST_CASE("affordances are found by id and by distance", "[scene][affordance]") {
	using namespace engine;
	Neighbourhood world;
	CHECK(scene::FindAffordance(world.World, core::Name("door/far")) == world.FarDoor);
	CHECK(scene::FindAffordance(world.World, core::Name("door/missing")) == ecs::NULL_ENTITY);

	const auto cover =
		scene::AffordancesNear(world.World, scene::AuthoredAffordanceKind::Cover, {0.0f, 1.0f, 0.0f}, 10.0f);
	REQUIRE(cover.size() == 1);
	CHECK(cover[0].Id == core::Name("cover/crate"));
	CHECK(cover[0].DistanceStuds == Catch::Approx(3.0f));

	// Disabled affordances drop out of every lookup.
	world.World.GetMutable<scene::AuthoredAffordance>(world.Crate)->Enabled = false;
	CHECK(scene::AffordancesNear(world.World, scene::AuthoredAffordanceKind::Cover, {}, 10.0f).empty());
	CHECK(scene::FindAffordance(world.World, core::Name("cover/crate")) == ecs::NULL_ENTITY);
}

TEST_CASE("an interaction is accepted only within reach and is logged by id", "[scene][affordance]") {
	using namespace engine;
	Neighbourhood world;
	CHECK(scene::NearestInteractable(world.World, world.Model).Id == core::Name("door/front"));
	CHECK(
		scene::Interact(world.World, world.Model, core::Name("door/far")) ==
		scene::InteractionResult::OutOfRange
	);
	CHECK(
		scene::Interact(world.World, world.Model, core::Name("cover/crate")) ==
		scene::InteractionResult::UnknownAffordance
	);
	CHECK_FALSE(world.World.Resource<scene::AffordanceInteractionLog>());

	REQUIRE(
		scene::Interact(world.World, world.Model, core::Name("door/front")) ==
		scene::InteractionResult::Interacted
	);
	const auto *log = world.World.Resource<scene::AffordanceInteractionLog>();
	REQUIRE(log);
	REQUIRE(log->Records.size() == 1);
	CHECK(log->Records[0].Part == world.Door);
	CHECK(log->Records[0].Character == world.Model);
	CHECK(log->Records[0].Id == core::Name("door/front"));
}
