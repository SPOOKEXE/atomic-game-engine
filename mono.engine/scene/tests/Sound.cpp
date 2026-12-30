#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WallClock.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <vector>

TEST_SUITE_ID("engine.scene.sound")
TEST_DEPENDS("engine.scene.part")

using Catch::Approx;
using engine::core::DeltaProfile;
using engine::core::DeltaSample;
using engine::core::DeltaSource;
using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::ClassId;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::AdvanceSounds;
using engine::scene::MakePart;
using engine::scene::PartDesc;
using engine::scene::PauseSound;
using engine::scene::PlaySound;
using engine::scene::PlaySoundCopy;
using engine::scene::PublishSoundLengths;
using engine::scene::RecordSoundLength;
using engine::scene::RegisterSceneClasses;
using engine::scene::ResumeSound;
using engine::scene::Sound;
using engine::scene::SoundAction;
using engine::scene::SoundClass;
using engine::scene::SoundEvent;
using engine::scene::SoundEventKind;
using engine::scene::SoundGroupVolume;
using engine::scene::SoundLengths;
using engine::scene::SoundPlayback;
using engine::scene::SoundPlaying;
using engine::scene::StopSound;
using engine::scene::TakeSoundEvents;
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
	CHECK_FALSE(SoundPlaying(store, sound));
	CHECK_FALSE(made->Looped);

	// The manifest's spelling, extension included, as `MeshId` carries a mesh.
	const Name track("audio/lilium-lainu.mp3");
	REQUIRE(Write(store, sound, "SoundId", track));
	CHECK(store.Get<Sound>(sound)->SoundId == track);

	REQUIRE(Write(store, sound, "Playing", true));
	REQUIRE(Write(store, sound, "Looped", true));
	CHECK(SoundPlaying(store, sound));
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

namespace {
	constexpr float TICK = 0.125f;

	// A world with one sound of `seconds` in it, and the kinds it reports.
	struct Played {
		Store World;
		Entity Sound_;
		uint64_t Cursor = 1;

		explicit Played(const char *name, double seconds = 2.0) : World(name) {
			RegisterSceneClasses();
			if (seconds > 0.0) Deliver(seconds);
			Sound_ = NewSound(World);
			REQUIRE(Write(World, Sound_, "SoundId", Name("audio/track.wav")));
		}

		void Deliver(double seconds) {
			SoundLengths lengths;
			RecordSoundLength(lengths, Name("audio/track.wav"), seconds);
			PublishSoundLengths(World, lengths);
		}

		void Run(int ticks, float delta = TICK) {
			for (int tick = 0; tick < ticks; tick++) {
				World.AdvanceTick(delta);
				AdvanceSounds(World);
			}
		}

		double Position() const {
			return Read<double>(World, Sound_, "TimePosition");
		}

		std::vector<SoundEventKind> Reports() {
			std::vector<SoundEventKind> kinds;
			for (const SoundEvent &event : TakeSoundEvents(World, Cursor))
				kinds.push_back(event.Kind);
			return kinds;
		}
	};

	using Kinds = std::vector<SoundEventKind>;
}

TEST_CASE("a playing sound's position moves at its speed and ends at the clip's end", "[scene][sound]") {
	Played played("sound_test.ends");
	Store &store = played.World;
	const Entity sound = played.Sound_;
	played.Run(1);
	CHECK(played.Reports() == Kinds{SoundEventKind::Loaded});
	CHECK(Read<double>(store, sound, "TimeLength") == 2.0);
	CHECK(Read<bool>(store, sound, "IsLoaded"));

	REQUIRE(PlaySound(store, sound));
	const uint32_t revision = store.Get<SoundPlayback>(sound)->Revision;
	played.Run(4);
	CHECK(played.Position() == Approx(0.5));
	// Nothing is written while it plays, which is what keeps it off the wire.
	CHECK(store.Get<SoundPlayback>(sound)->Revision == revision);

	// A speed change keeps the position, and so does a tick of another length.
	REQUIRE(Write(store, sound, "PlaybackSpeed", 2.0f));
	CHECK(played.Position() == Approx(0.5));
	played.Run(2);
	CHECK(played.Position() == Approx(1.0));
	played.Run(1, TICK * 2.0f);
	CHECK(played.Position() == Approx(1.5));

	REQUIRE(PauseSound(store, sound));
	played.Run(3);
	CHECK(played.Position() == Approx(1.5));
	REQUIRE(ResumeSound(store, sound));
	CHECK(played.Reports() == Kinds{SoundEventKind::Played, SoundEventKind::Paused, SoundEventKind::Resumed});

	played.Run(2);
	CHECK_FALSE(SoundPlaying(store, sound));
	CHECK(played.Position() == 0.0);
	CHECK(played.Reports() == Kinds{SoundEventKind::Ended});

	// Stopping what is already over reports nothing.
	REQUIRE(StopSound(store, sound));
	CHECK(played.Reports().empty());
}

TEST_CASE("Play starts at the last position a script set, also one set while stopped", "[scene][sound]") {
	Played played("sound_test.seek");
	Store &store = played.World;
	const Entity sound = played.Sound_;
	REQUIRE(Write(store, sound, "TimePosition", 0.75));
	CHECK(played.Position() == Approx(0.75));
	REQUIRE(PlaySound(store, sound));
	played.Run(2);
	CHECK(played.Position() == Approx(1.0));

	REQUIRE(StopSound(store, sound));
	CHECK(played.Position() == 0.0);
	REQUIRE(PlaySound(store, sound));
	CHECK(played.Position() == Approx(0.75));

	// Past the end is the end, and another clip has none of it.
	REQUIRE(Write(store, sound, "TimePosition", 50.0));
	CHECK(played.Position() == Approx(2.0));
	CHECK_FALSE(Write(store, sound, "TimePosition", std::numeric_limits<double>::quiet_NaN()));
	REQUIRE(Write(store, sound, "SoundId", Name("audio/other.wav")));
	CHECK(played.Position() == 0.0);
	CHECK_FALSE(Read<bool>(store, sound, "IsLoaded"));
}

TEST_CASE("a looped sound wraps and counts its loops", "[scene][sound]") {
	Played played("sound_test.loops");
	Store &store = played.World;
	const Entity sound = played.Sound_;
	REQUIRE(Write(store, sound, "Looped", true));
	REQUIRE(PlaySound(store, sound));
	played.Run(34);
	CHECK(played.Position() == Approx(0.25));
	const std::vector<SoundEvent> events = TakeSoundEvents(store, played.Cursor);
	REQUIRE(events.size() == 4);
	CHECK(events[2].Kind == SoundEventKind::DidLoop);
	CHECK(events[2].Loops == 1);
	CHECK(events[3].Loops == 2);

	// Letting go of the loop plays out the pass it is in, not all of them.
	REQUIRE(Write(store, sound, "Looped", false));
	CHECK(played.Position() == Approx(0.25));
	played.Run(13);
	CHECK(SoundPlaying(store, sound));
	played.Run(1);
	CHECK_FALSE(SoundPlaying(store, sound));
}

TEST_CASE("a sound played before its clip arrives starts when it does", "[scene][sound]") {
	Played played("sound_test.waits", 0.0);
	Store &store = played.World;
	const Entity sound = played.Sound_;
	REQUIRE(PlaySound(store, sound));
	played.Run(40);
	CHECK(SoundPlaying(store, sound));
	CHECK(played.Position() == 0.0);
	played.Deliver(2.0);
	played.Run(1);
	CHECK(played.Position() == 0.0);
	played.Run(2);
	CHECK(played.Position() == Approx(0.25));
	CHECK(played.Reports() == Kinds{SoundEventKind::Played, SoundEventKind::Loaded});
}

TEST_CASE("a sound's group multiplies through the groups it is inside", "[scene][sound]") {
	Store store("sound_test.groups");
	RegisterSceneClasses();
	const ClassId groupClass = Classes::Find(Name("SoundGroup"));
	const Entity outer = store.CreateInstance(groupClass, "Master");
	const Entity inner = store.CreateInstance(groupClass, "Music");
	REQUIRE(store.SetParent(inner, outer));
	REQUIRE(Write(store, outer, "Volume", 0.5f));
	REQUIRE(Write(store, inner, "Volume", 4.0f));
	CHECK(SoundGroupVolume(store, inner) == Approx(2.0f));
	CHECK(SoundGroupVolume(store, NULL_ENTITY) == 1.0f);

	const Entity sound = NewSound(store);
	REQUIRE(Write(store, sound, "SoundGroup", inner));
	CHECK(Read<Entity>(store, sound, "SoundGroup") == inner);
	CHECK_FALSE(Write(store, sound, "SoundGroup", sound));
}

TEST_CASE(
	"a client's own changes to a server's sound last until the server changes the same thing",
	"[scene][sound]"
) {
	Played played("sound_test.local");
	Store &store = played.World;
	const Entity sound = played.Sound_;
	const Entity group = store.CreateInstance(Classes::Find(Name("SoundGroup")), "Music");
	played.Run(1);
	store.SetAdoptOnly(true);
	played.Run(1);
	(void)played.Reports();

	REQUIRE(Write(store, sound, "Volume", 0.1f));
	REQUIRE(Write(store, group, "Volume", 0.25f));
	REQUIRE(PlaySound(store, sound));
	played.Run(2);
	CHECK(played.Position() == Approx(0.25));
	CHECK(SoundGroupVolume(store, group) == Approx(0.25f));
	CHECK(played.Reports() == Kinds{SoundEventKind::Played});
	// The server's rows are as they were sent.
	CHECK(store.Get<Sound>(sound)->Volume == 0.5f);
	CHECK_FALSE(store.Get<SoundPlayback>(sound)->Playing);

	// The server turns it down, and says nothing about the playback.
	Sound row = *store.Get<Sound>(sound);
	row.RollOffMaxDistance = 50.0f;
	store.Set(sound, row);
	played.Run(1);
	CHECK(Read<float>(store, sound, "Volume") == Approx(0.1f));
	row.Volume = 0.8f;
	store.Set(sound, row);
	played.Run(1);
	CHECK(Read<float>(store, sound, "Volume") == Approx(0.8f));
	CHECK(SoundPlaying(store, sound));

	// Then it stops the sound for everybody.
	SoundPlayback playback = *store.Get<SoundPlayback>(sound);
	playback.Revision++;
	playback.Action = SoundAction::Stop;
	store.Set(sound, playback);
	played.Run(1);
	CHECK_FALSE(SoundPlaying(store, sound));
	CHECK(played.Reports() == Kinds{SoundEventKind::Stopped});
}

TEST_CASE("a client that joins late hears a looping track where the server is", "[scene][sound]") {
	Played client("sound_test.late", 2.0);
	Store &store = client.World;
	store.SetAdoptOnly(true);

	// What the server sent: played at its tick 100, read at its tick 117.
	SoundPlayback playback;
	playback.Tick = 100;
	playback.Step = 0.25;
	playback.Playing = true;
	playback.Action = SoundAction::Play;
	playback.Revision = 1;
	store.Set(client.Sound_, playback);
	Sound row = *store.Get<Sound>(client.Sound_);
	row.Looped = true;
	store.Set(client.Sound_, row);
	store.SetResource(engine::world::AuthorityTick{117, store.Time().Elapsed});
	CHECK(client.Position() == Approx(0.25));

	// Its own clock carries on between messages, and the past is not reported.
	client.Run(1);
	CHECK(client.Position() == Approx(0.25 + TICK));
	CHECK(client.Reports() == Kinds{SoundEventKind::Loaded});
	client.Run(13);
	CHECK(client.Reports() == Kinds{SoundEventKind::DidLoop});
}

TEST_CASE("silent sounds are looked at again only once a row of theirs was written", "[scene][sound]") {
	Played played("sound_test.rest");
	Store &store = played.World;
	std::vector<Entity> silent;
	for (int made = 0; made < 40; made++) {
		silent.push_back(NewSound(store));
		REQUIRE(Write(store, silent.back(), "SoundId", Name("audio/later.wav")));
	}
	REQUIRE(PlaySound(store, played.Sound_));

	// How many sounds a tick looked at.
	const auto looked = [&](int ticks = 1) {
		DeltaProfile::Reset();
		DeltaProfile::SetEnabled(true);
		played.Run(ticks);
		DeltaProfile::EndFrame();
		DeltaProfile::SetEnabled(false);
		DeltaSample sample;
		DeltaProfile::Read(sample);
		for (const DeltaSource &source : sample.Sources)
			if (source.Name == "scene.sounds.advance") return source.Shown.Visited;
		return uint64_t{0};
	};
	CHECK(looked() == 41);
	CHECK(looked(2) == 42);
	CHECK(looked() == 1);

	// A clip that arrives, for one that plays and for the silent ones.
	SoundLengths lengths = *store.Resource<SoundLengths>();
	RecordSoundLength(lengths, Name("audio/later.wav"), 1.0);
	PublishSoundLengths(store, lengths);
	(void)played.Reports();
	CHECK(looked() == 41);
	CHECK(played.Reports() == Kinds(40, SoundEventKind::Loaded));

	// One that starts is heard to its end, and the first one to its own.
	REQUIRE(PlaySound(store, silent[7]));
	played.Run(7);
	CHECK(SoundPlaying(store, silent[7]));
	CHECK(looked() == 2);
	played.Run(1);
	CHECK_FALSE(SoundPlaying(store, silent[7]));
	played.Run(8);
	CHECK_FALSE(SoundPlaying(store, played.Sound_));
	CHECK(looked() == 0);

	// A new one, and one that is taken away.
	const Entity late = NewSound(store);
	CHECK(looked() == 42);
	store.DestroyInstance(late);
	played.Run(2);
	CHECK(looked() == 0);

	// A copy that waits for a clip that never comes is still destroyed.
	REQUIRE(Write(store, silent[3], "SoundId", Name("audio/never.wav")));
	const Entity copy = PlaySoundCopy(store, silent[3]);
	REQUIRE(copy != NULL_ENTITY);
	played.Run(3);
	CHECK(looked() == 1);
	played.Run(static_cast<int>(61.0f / TICK));
	CHECK_FALSE(store.Alive(copy));
}
