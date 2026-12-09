#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.sound")
TEST_DEPENDS("engine.scene.part")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::ClassId;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::MakePart;
using engine::scene::PartDesc;
using engine::scene::RegisterSceneClasses;
using engine::scene::Sound;
using engine::scene::SoundClass;
using engine::scene::Transform;

namespace {
	template <class T> T Read(const Store &store, Entity instance, const char *property) {
		T value{};
		REQUIRE(store.GetProperty(instance, Name(property), &value, sizeof(T)));
		return value;
	}

	template <class T> bool Write(Store &store, Entity instance, const char *property, const T &value) {
		return store.SetProperty(instance, Name(property), &value, sizeof(T));
	}

	Entity NewSound(Store &store) {
		const Entity sound = store.CreateInstance(SoundClass());
		REQUIRE(sound != NULL_ENTITY);
		return sound;
	}
}

TEST_CASE("a sound is heard from whatever it is parented to", "[scene][sound]") {
	RegisterSceneClasses();
	Store store("sound_test.parent");

	// A sound has no place of its own: where it is heard from is its parent's.
	// A `Transform` here would be a second opinion about where a thing is.
	const ClassId soundClass = SoundClass();
	REQUIRE(soundClass.IsValid());
	CHECK(Classes::IsA(soundClass, Classes::Find(Name("Instance"))));
	CHECK_FALSE(Classes::IsA(soundClass, Classes::Find(Name("PVInstance"))));

	// A sound inside a part is that part's; the client walks these rows.
	const Entity part = MakePart(store, PartDesc{});
	REQUIRE(part != NULL_ENTITY);
	const Entity attached = NewSound(store);
	CHECK_FALSE(store.Has<Transform>(attached));
	REQUIRE(store.SetParent(attached, part));
	CHECK(store.Has<Transform>(store.ParentOf(attached)));

	// One whose parent has no place, as under a service, is heard everywhere.
	const Entity global = NewSound(store);
	CHECK_FALSE(store.Has<Transform>(store.ParentOf(global)));

	// A SoundGroup keeps an imported hierarchy of sounds.
	const Entity group = store.CreateInstance(Classes::Find(Name("SoundGroup")), "Interface");
	REQUIRE(group != NULL_ENTITY);
	REQUIRE(store.SetParent(global, group));
	CHECK(store.ParentOf(global) == group);
}

TEST_CASE("a sound starts silent and clamps volume and pan rather than refusing", "[scene][sound]") {
	Store store("sound_test.properties");
	const Entity sound = NewSound(store);

	// Nothing to play and not playing: a class whose instances made a noise
	// the moment they existed could not be created quietly.
	const Sound *made = store.Get<Sound>(sound);
	REQUIRE(made != nullptr);
	CHECK_FALSE(made->SoundId.IsValid());
	CHECK_FALSE(made->Playing);
	CHECK_FALSE(made->Looped);

	// The manifest's spelling, extension included, as `MeshId` carries a mesh.
	const Name track("audio/lilium-lainu.mp3");
	REQUIRE(Write(store, sound, "SoundId", track));
	CHECK(store.Get<Sound>(sound)->SoundId == track);

	// Playing is a property, because a method would be on every part.
	REQUIRE(Write(store, sound, "Playing", true));
	REQUIRE(Write(store, sound, "Looped", true));
	CHECK(store.Get<Sound>(sound)->Playing);
	CHECK(store.Get<Sound>(sound)->Looped);

	// Volume over full scale is legal, up to ten: the device clamps once, so a
	// quietly authored sound can be brought up. Continuous quantities clamp
	// rather than refuse, since a fade driven off a curve overshoots a hair.
	REQUIRE(Write(store, sound, "Volume", 4.0f));
	CHECK(Read<float>(store, sound, "Volume") == Approx(4.0f));
	REQUIRE(Write(store, sound, "Volume", 25.0f));
	CHECK(Read<float>(store, sound, "Volume") == Approx(10.0f));
	REQUIRE(Write(store, sound, "Volume", -3.0f));
	CHECK(Read<float>(store, sound, "Volume") == Approx(0.0f));

	// Pan stays within the stereo field.
	REQUIRE(Write(store, sound, "Pan", -0.75f));
	CHECK(Read<float>(store, sound, "Pan") == Approx(-0.75f));
	REQUIRE(Write(store, sound, "Pan", 2.0f));
	CHECK(Read<float>(store, sound, "Pan") == Approx(1.0f));
	REQUIRE(Write(store, sound, "Pan", -2.0f));
	CHECK(Read<float>(store, sound, "Pan") == Approx(-1.0f));

	REQUIRE(Write(store, sound, "RollOffMinDistance", 5.0f));
	REQUIRE(Write(store, sound, "RollOffMaxDistance", 90.0f));
	CHECK(Read<float>(store, sound, "RollOffMinDistance") == Approx(5.0f));
	CHECK(Read<float>(store, sound, "RollOffMaxDistance") == Approx(90.0f));
}

