#include <engine/audio/Mixer.hpp>
#include <engine/audio/Sample.hpp>
#include <engine/audio/Spatial.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <client/Sounds.hpp>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("client.sounds")
TEST_DEPENDS("engine.scene.sound")
TEST_DEPENDS("engine.audio.mixer")

using client::DecodeAudio;
using client::SoundCatalogue;
using client::SoundStage;
using client::Voice;
using engine::audio::AudioMixer;
using engine::audio::SampleBuffer;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::MakePart;
using engine::scene::PartDesc;
using engine::scene::SoundClass;

namespace {
	constexpr Vector3 EAR{0.0f, 0.0f, 0.0f};

	// A second of something audible, in the mixer's own format.
	std::shared_ptr<const SampleBuffer> Tone(size_t frames = 48000) {
		std::vector<float> samples(frames * 2, 0.25f);
		return std::make_shared<const SampleBuffer>(engine::audio::AudioFormat{}, samples);
	}

	Entity NewSound(Store &store, std::string_view id, bool playing = true) {
		const Entity instance = store.CreateInstance(SoundClass());
		REQUIRE(instance != NULL_ENTITY);

		engine::scene::Sound *sound = store.GetMutable<engine::scene::Sound>(instance);
		REQUIRE(sound != nullptr);
		sound->SoundId = Name(id);
		if (playing) REQUIRE(engine::scene::PlaySound(store, instance));
		return instance;
	}

	// A catalogue holding one track under the name a script would write.
	SoundCatalogue With(std::string_view id) {
		SoundCatalogue catalogue;
		REQUIRE(catalogue.Add(Name(id), Tone()));
		return catalogue;
	}
}

TEST_CASE("a decoder is picked from the bytes and a catalogue holds only keyed sounds", "[client][sounds]") {
	// The name is what a publisher typed and the content is what arrived, and
	// the two disagree the first time somebody renames a file.
	const std::vector<std::byte> nothing;
	CHECK_FALSE(DecodeAudio(nothing).has_value());

	const char text[] = "this is not audio at all, by any reading of it";
	const std::span<const std::byte> prose(
		reinterpret_cast<const std::byte *>(text), reinterpret_cast<const std::byte *>(text) + sizeof(text)
	);
	CHECK_FALSE(DecodeAudio(prose).has_value());

	// A catalogue refuses what it cannot key or hold.
	SoundCatalogue catalogue;

	CHECK_FALSE(catalogue.Add(Name(), Tone()));
	CHECK_FALSE(catalogue.Add(Name("audio/track.mp3"), nullptr));
	CHECK(catalogue.Count() == 0);

	REQUIRE(catalogue.Add(Name("audio/track.mp3"), Tone()));
	CHECK(catalogue.Count() == 1);
	CHECK(catalogue.Find(Name("audio/track.mp3")) != nullptr);

	// A miss is the ordinary state while content is still streaming, not an
	// error - which is what lets a script set `Playing` before the asset has
	// arrived and still have it start when it does.
	CHECK(catalogue.Find(Name("audio/other.mp3")) == nullptr);

	// A forgotten sound is gone from the names at once and is freed by the
	// catalogue, never by the voice that played it last.
	auto playing = catalogue.Find(Name("audio/track.mp3"));
	const std::weak_ptr<const SampleBuffer> samples = playing;
	CHECK(catalogue.Remove(Name("audio/track.mp3")));
	CHECK_FALSE(catalogue.Remove(Name("audio/track.mp3")));
	CHECK(catalogue.Find(Name("audio/track.mp3")) == nullptr);
	playing.reset();
	CHECK_FALSE(samples.expired());
	CHECK_FALSE(catalogue.Remove(Name("audio/other.mp3")));
	CHECK(samples.expired());

	// Decoded sounds share one budget, so a game that names many long tracks
	// is refused the next one until an old one is given up.
	const auto track = std::make_shared<const SampleBuffer>(
		engine::audio::AudioFormat{}, client::MAXIMUM_SOUND_HELD_BYTES / (8 * 2 * sizeof(float))
	);
	SoundCatalogue playlist;
	for (int index = 0; index < 8; ++index) {
		CHECK(playlist.Add(Name("audio/long" + std::to_string(index) + ".mp3"), track));
	}
	CHECK_FALSE(playlist.Fits(1));
	CHECK_FALSE(playlist.Add(Name("audio/one-more.mp3"), track));
	CHECK(playlist.Find(Name("audio/one-more.mp3")) == nullptr);
	CHECK(playlist.Remove(Name("audio/long0.mp3")));
	CHECK_FALSE(playlist.Fits(client::MAXIMUM_SOUND_HELD_BYTES + size_t{1}));
}

TEST_CASE("a sound's voice follows its row from arrival to destruction", "[client][sounds]") {
	Store store("sounds_test.lifecycle");
	AudioMixer mixer;
	SoundStage stage;

	SoundCatalogue catalogue;
	REQUIRE(catalogue.Add(Name("audio/track.mp3"), Tone()));
	REQUIRE(catalogue.Add(Name("audio/two.mp3"), Tone()));
	const auto sync = [&](const SoundCatalogue &with) {
		stage.Sync(store, mixer, with, EAR, mixer.Format().SampleRate);
	};

	// A sound that is not playing has no voice.
	const Entity sound = NewSound(store, "audio/track.mp3", false);
	sync(catalogue);
	CHECK(stage.Count() == 0);

	// Playing, with the asset still streaming: not an error and not a refusal.
	// The row keeps asking, and the frame the asset lands is the frame it
	// starts.
	REQUIRE(engine::scene::PlaySound(store, sound));
	const SoundCatalogue nothing;
	sync(nothing);
	CHECK(stage.Count() == 0);

	sync(catalogue);
	CHECK(stage.Count() == 1);
	const Voice *voice = stage.Find(sound);
	REQUIRE(voice != nullptr);
	CHECK(voice->Player.IsValid());
	CHECK(voice->Fader.IsValid());

	// **No emitter**, because nothing gave this sound a parent with a place in
	// the world. Under a service it is heard everywhere at one level, which is
	// the case a music track is.
	CHECK_FALSE(voice->Placement.IsValid());
	const engine::audio::NodeId unplaced = voice->Player;

	// Inside a part it is positional. A different chain shape, so a rebuild
	// rather than a repoint: the emitter has to sit between the fader and the
	// output and there is no command that inserts one.
	const Entity part = MakePart(store, PartDesc{});
	REQUIRE(store.SetParent(sound, part));
	sync(catalogue);
	REQUIRE(stage.Find(sound) != nullptr);
	CHECK(stage.Find(sound)->Placement.IsValid());
	CHECK_FALSE(stage.Find(sound)->Player == unplaced);
	const engine::audio::NodeId placed = stage.Find(sound)->Player;

	// Changing SoundId rebuilds rather than repoints. `SetSound` rewinds, and
	// somebody who wrote a different name meant a different sound rather than
	// a seek.
	store.GetMutable<engine::scene::Sound>(sound)->SoundId = Name("audio/two.mp3");
	sync(catalogue);
	REQUIRE(stage.Find(sound) != nullptr);
	CHECK_FALSE(stage.Find(sound)->Player == placed);
	CHECK(stage.Find(sound)->Sound == Name("audio/two.mp3"));

	// Stopping releases the nodes rather than leaving a silent player walking
	// a buffer forever.
	REQUIRE(engine::scene::StopSound(store, sound));
	sync(catalogue);
	CHECK(stage.Count() == 0);

	// And a destroyed sound takes its voice with it. Otherwise the mixer
	// accumulates players walking buffers nothing references - a leak that is
	// inaudible right up until it is not.
	REQUIRE(engine::scene::PlaySound(store, sound));
	sync(catalogue);
	REQUIRE(stage.Count() == 1);
	store.Destroy(sound);
	sync(catalogue);
	CHECK(stage.Count() == 0);
	CHECK(stage.Find(sound) == nullptr);
}

TEST_CASE("a pass that changed nothing posts nothing", "[client][sounds]") {
	// The property the whole file is shaped around. The queue is bounded and a
	// full one drops rather than blocks, so a sync that reposted its state
	// every frame would fill it with no-ops and start dropping the commands
	// that were real changes.
	Store store("sounds_test.quiet");
	AudioMixer mixer;
	SoundStage stage;
	const SoundCatalogue catalogue = With("audio/track.mp3");

	NewSound(store, "audio/track.mp3");
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);

	// Drain what opening the voice posted, so what follows is measured against
	// an empty queue.
	SampleBuffer block(mixer.Format(), 512);
	mixer.Render(block);
	const size_t settled = mixer.Commands().Pending();

	for (int pass = 0; pass < 8; ++pass) {
		stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	}

	// **Nothing at all, including the listener.** `SetListener` used to be
	// posted unconditionally, which was one command per world per frame saying
	// where the ear already was - the one place in this file that broke the rule
	// the rest of it is built around.
	CHECK(mixer.Commands().Pending() == settled);
}

// --- a full queue, and what each kind of refusal owes -----------------------
//
// **The failure these are about is not the drop, it is the bookkeeping.** A
// command queue that is briefly full is an ordinary condition with a deadline on
// the far side of it; a stage that recorded the refused command as landed turns
// that transient into a permanently silent voice, a fader stuck at the old
// level, or a node nothing can ever remove. `audio/Commands.hpp` names the three
// classes.

namespace {
	// Fills the mixer's command queue, leaving `spare` slots.
	//
	// The commands name no node, so applying them does nothing - which is what
	// makes this a test of the queue being full rather than of what was in it.
	void Flood(AudioMixer &mixer, size_t spare = 0) {
		auto &queue = mixer.Commands();
		while (queue.Free() > spare) {
			engine::audio::Command filler;
			filler.Kind = engine::audio::CommandKind::SetGain;
			REQUIRE(queue.Post(filler));
		}
	}

	// Empties it again, the way the device thread would.
	void Drain(AudioMixer &mixer) {
		SampleBuffer block(mixer.Format(), 64);
		mixer.Render(block);
	}
}

TEST_CASE("a voice the queue had no room for is built by the next pass", "[client][sounds]") {
	Store store("sounds_test.refused_open");
	AudioMixer mixer;
	SoundStage stage;
	const SoundCatalogue catalogue = With("audio/track.mp3");

	const Entity sound = NewSound(store, "audio/track.mp3");

	// Two commands short of what a non-positional voice needs, so the
	// reservation refuses and - this is the half that matters - posts none of
	// them. A stage that posted until it ran out would have left a player wired
	// to nothing, with the id of every node in it already spent.
	Flood(mixer, 4);
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	CHECK(stage.Count() == 0);
	CHECK(stage.Find(sound) == nullptr);
	CHECK(stage.Refused() > 0);

	Drain(mixer);
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	REQUIRE(stage.Find(sound) != nullptr);

	// And it is a whole voice rather than the remains of the refused one.
	float loudest = 0.0f;
	SampleBuffer block(mixer.Format(), 512);
	for (int rendered = 0; rendered < 32; ++rendered) {
		block.Silence();
		mixer.Render(block);
		loudest = std::max(loudest, block.Peak());
	}
	CHECK(loudest > 0.0f);
}

TEST_CASE("a refused gain is posted again rather than coalesced away", "[client][sounds]") {
	Store store("sounds_test.refused_gain");
	AudioMixer mixer;
	SoundStage stage;
	const SoundCatalogue catalogue = With("audio/track.mp3");

	const Entity sound = NewSound(store, "audio/track.mp3");
	store.GetMutable<engine::scene::Sound>(sound)->Volume = 0.75f;
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	Drain(mixer);
	REQUIRE(stage.Find(sound) != nullptr);
	REQUIRE(stage.Find(sound)->Level == 0.75f);

	store.GetMutable<engine::scene::Sound>(sound)->Volume = 0.25f;

	Flood(mixer);
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);

	// **The last-posted value has not moved**, which is the whole repair: the
	// compare next pass still differs, so the gain is posted again. Recording
	// `0.25` here would leave the fader at `0.75` for the life of the world
	// with every side of the system reporting it as correct.
	CHECK(stage.Find(sound)->Level == 0.75f);

	Drain(mixer);
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	CHECK(stage.Find(sound)->Level == 0.25f);

	mixer.ApplyPending();
	const engine::audio::Node *fader = mixer.Graph().Find(stage.Find(sound)->Fader);
	REQUIRE(fader != nullptr);
	CHECK(fader->Gain == 0.25f);
}

TEST_CASE("Sound Pan posts a signed stereo placement", "[client][sounds]") {
	Store store("sounds_test.pan");
	AudioMixer mixer;
	SoundStage stage;
	const Entity sound = NewSound(store, "audio/track.mp3");
	store.GetMutable<engine::scene::Sound>(sound)->Pan = -0.65f;

	stage.Sync(store, mixer, With("audio/track.mp3"), EAR, mixer.Format().SampleRate);
	REQUIRE(stage.Find(sound) != nullptr);
	CHECK(stage.Find(sound)->Pan == -0.65f);

	mixer.ApplyPending();
	const engine::audio::Node *fader = mixer.Graph().Find(stage.Find(sound)->Fader);
	REQUIRE(fader != nullptr);
	CHECK(fader->Pan == -0.65f);

	store.GetMutable<engine::scene::Sound>(sound)->Pan = 0.45f;
	stage.Sync(store, mixer, With("audio/track.mp3"), EAR, mixer.Format().SampleRate);
	mixer.ApplyPending();
	CHECK(fader->Pan == 0.45f);
}

TEST_CASE("a refused start is retried until the voice is audible", "[client][sounds]") {
	Store store("sounds_test.refused_play");
	AudioMixer mixer;
	SoundStage stage;
	const SoundCatalogue catalogue = With("audio/track.mp3");

	const Entity sound = NewSound(store, "audio/track.mp3");

	// Exactly the opening burst and nothing more: six commands build the
	// chain, and the `SetGain`, `SetLooping` and `Play` that follow it are
	// refused. That is the worst of the three - a fully built, correctly wired,
	// permanently silent voice that nothing downstream could ever notice.
	Flood(mixer, 6);
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	REQUIRE(stage.Find(sound) != nullptr);
	CHECK_FALSE(stage.Find(sound)->Started);

	Drain(mixer);
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	CHECK(stage.Find(sound)->Started);

	SampleBuffer block(mixer.Format(), 512);
	float loudest = 0.0f;
	for (int rendered = 0; rendered < 32; ++rendered) {
		block.Silence();
		mixer.Render(block);
		loudest = std::max(loudest, block.Peak());
	}
	CHECK(loudest > 0.0f);
}

TEST_CASE("a teardown the queue refused is held and retried", "[client][sounds]") {
	Store store("sounds_test.refused_close");
	AudioMixer mixer;
	SoundStage stage;
	const SoundCatalogue catalogue = With("audio/track.mp3");

	const Entity sound = NewSound(store, "audio/track.mp3");
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	REQUIRE(stage.Find(sound) != nullptr);
	const engine::audio::NodeId player = stage.Find(sound)->Player;
	Drain(mixer);

	store.Destroy(sound);
	Flood(mixer);
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);

	// The row has gone, so nothing in the world will ever ask for this teardown
	// again. It is remembered here or it is not remembered at all.
	CHECK(stage.Count() == 0);
	CHECK(stage.PendingCloses() == 1);

	Drain(mixer);
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	CHECK(stage.PendingCloses() == 0);

	mixer.ApplyPending();
	CHECK(mixer.Graph().Find(player) == nullptr);
}

TEST_CASE("what the stage built actually mixes", "[client][sounds]") {
	// **The case that proves the chain rather than the bookkeeping.** Every
	// test above checks that the right nodes exist; this one renders past the
	// scheduled start and asks whether anything came out. A wiring mistake -
	// the fader connected to nothing, the player never told to play, the start
	// scheduled at a deadline that never arrives - passes all of them and
	// produces silence.
	Store store("sounds_test.audible");
	AudioMixer mixer;
	SoundStage stage;

	NewSound(store, "audio/track.mp3");
	stage.Sync(store, mixer, With("audio/track.mp3"), EAR, mixer.Format().SampleRate);

	// The start is a tenth of a second ahead, on purpose: a command applied at
	// the top of whichever block it lands in quantises to the block. So render
	// past it rather than once.
	SampleBuffer block(mixer.Format(), 512);
	float loudest = 0.0f;
	for (int rendered = 0; rendered < 32; ++rendered) {
		block.Silence();
		mixer.Render(block);
		loudest = std::max(loudest, block.Peak());
	}

	CHECK(loudest > 0.0f);
}

TEST_CASE("nothing is mixed before the scheduled start", "[client][sounds]") {
	// The other half of the same property. A `Play` carries a sample deadline
	// and `audio/AGENTS.md` names this as the one place "close enough to the
	// frame" is wrong - so a block rendered before the deadline must be silent
	// rather than nearly so.
	Store store("sounds_test.deadline");
	AudioMixer mixer;
	SoundStage stage;

	NewSound(store, "audio/track.mp3");
	stage.Sync(store, mixer, With("audio/track.mp3"), EAR, mixer.Format().SampleRate);

	// One block is 512 frames and the start is 4800 away, so this is well
	// inside the wait.
	SampleBuffer block(mixer.Format(), 512);
	mixer.Render(block);
	CHECK(block.Peak() == 0.0f);
}

TEST_CASE("clearing a stage releases every voice", "[client][sounds]") {
	Store store("sounds_test.clear");
	AudioMixer mixer;
	SoundStage stage;
	const SoundCatalogue catalogue = With("audio/track.mp3");

	NewSound(store, "audio/track.mp3");
	NewSound(store, "audio/track.mp3");
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	REQUIRE(stage.Count() == 2);

	// What a world teardown calls. Without it the nodes outlive the entities
	// they stood in for.
	stage.Clear(mixer);
	CHECK(stage.Count() == 0);
}

// --- what a script decided, arriving through `scene::AudioState` -------------
//
// **The tier seam, from the acting end.** `engine::audio` is `client` and the
// script layer is `shared`, so `SoundService` cannot reach a mixer - it writes a
// resource and this file is what reads it. These cases are the client half of
// `engine.script.soundservice`.

TEST_CASE("a world's master volume scales every voice", "[client][sounds]") {
	Store store("sounds_test.master");
	AudioMixer mixer;
	SoundStage stage;
	const SoundCatalogue catalogue = With("audio/track.mp3");

	const Entity sound = NewSound(store, "audio/track.mp3");
	store.GetMutable<engine::scene::Sound>(sound)->Volume = 0.8f;

	// No resource at all is the ordinary state of a world nobody has told, and
	// it means "as authored" rather than silence.
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	REQUIRE(stage.Find(sound) != nullptr);
	CHECK(stage.Find(sound)->Level == 0.8f);

	engine::scene::AudioState settings;
	settings.MasterVolume = 0.5f;
	store.SetResource(settings);

	// **The product, because `Level` is what was last posted** and the whole
	// file's change detection compares against that. A stage that stored the
	// sound's own volume here would post nothing on the next pass and the world
	// would stay loud.
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	CHECK(stage.Find(sound)->Level == 0.4f);

	mixer.ApplyPending();
	const engine::audio::Node *fader = mixer.Graph().Find(stage.Find(sound)->Fader);
	REQUIRE(fader != nullptr);
	CHECK(fader->Gain == 0.4f);

	// A negative gain is a phase inversion rather than a quieter sound, and a
	// script that wrote one meant silence. Clamped here rather than in the
	// property setter, so the resource keeps what was written.
	store.ResourceMutable<engine::scene::AudioState>()->MasterVolume = -2.0f;
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate);
	CHECK(stage.Find(sound)->Level == 0.0f);
}

TEST_CASE("a world may move the ear off the camera", "[client][sounds]") {
	Store store("sounds_test.listener");
	PartDesc where;
	where.Frame.Position = Vector3{40.0f, 0.0f, 0.0f};
	const Entity ear = MakePart(store, where);
	// The default is the camera's position, which is what the caller passes.
	CHECK(client::ResolveListener(store, EAR).X == 0.0f);

	engine::scene::AudioState settings;
	settings.Mode = engine::scene::ListenerMode::ObjectPosition;
	settings.Listener = ear;
	store.SetResource(settings);
	CHECK(client::ResolveListener(store, EAR).X == 40.0f);

	// **A listener that has gone away falls back rather than teleporting the ear
	// to the origin.** The setting outlives the instance - a script sets it once
	// and something else destroys the part - and a scene that went quiet with
	// nothing said would be the harder of the two to explain.
	store.Destroy(ear);
	CHECK(client::ResolveListener(store, EAR).X == 0.0f);
}

TEST_CASE("a sound stays on the side the listener sees it on", "[client][sounds]") {
	Store store("sounds_test.facing");
	AudioMixer mixer;
	SoundStage stage;
	const SoundCatalogue catalogue = With("audio/track.mp3");

	// Behind the world's zero, which is ahead of a camera that has not turned.
	PartDesc where;
	where.Frame.Position = Vector3{0.0f, 0.0f, -5.0f};
	const Entity part = MakePart(store, where);
	const Entity sound = NewSound(store, "audio/track.mp3");
	REQUIRE(store.SetParent(sound, part));

	const auto heardFrom = [&](Vector3 right) {
		stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate, right);
		mixer.ApplyPending();
		const engine::audio::Node *emitter = mixer.Graph().Find(stage.Find(sound)->Placement);
		REQUIRE(emitter != nullptr);
		return engine::audio::Place(mixer.Graph().Listener(), emitter->Placement);
	};

	const engine::audio::StereoGain ahead = heardFrom({1.0f, 0.0f, 0.0f});
	CHECK(ahead.Left == Catch::Approx(ahead.Right));

	// Looking along +X the same part is on the left, and along -X on the right.
	const engine::audio::StereoGain left = heardFrom({0.0f, 0.0f, 1.0f});
	CHECK(left.Left > left.Right + 0.5f);
	const engine::audio::StereoGain right = heardFrom({0.0f, 0.0f, -1.0f});
	CHECK(right.Right > right.Left + 0.5f);

	// A listener that keeps still posts nothing more.
	heardFrom({0.0f, 0.0f, -1.0f});
	stage.Sync(store, mixer, catalogue, EAR, mixer.Format().SampleRate, {0.0f, 0.0f, -1.0f});
	CHECK(mixer.Commands().Pending() == 0);
}

TEST_CASE("a part or an attachment places a sound and a model does not", "[client][sounds]") {
	engine::scene::RegisterSceneClasses();
	Store store("sounds_test.place");
	const auto under = [&](std::string_view klass, Entity parent) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(klass)), klass);
		REQUIRE(made != engine::ecs::NULL_ENTITY);
		if (parent != engine::ecs::NULL_ENTITY) REQUIRE(store.SetParent(made, parent));
		return made;
	};
	PartDesc where;
	where.Frame.Position = Vector3{40.0f, 0.0f, 0.0f};
	const Entity part = MakePart(store, where);
	const auto place = client::SoundPlace(store, part);
	REQUIRE(place.has_value());
	CHECK(place->X == 40.0f);
	const auto point = client::SoundPlace(store, under("Attachment", part));
	REQUIRE(point.has_value());
	CHECK(point->X == 40.0f);

	// Music under `Workspace` is as loud wherever the player stands.
	CHECK_FALSE(client::SoundPlace(store, under("Model", engine::ecs::NULL_ENTITY)).has_value());
	CHECK_FALSE(client::SoundPlace(store, under("Workspace", engine::ecs::NULL_ENTITY)).has_value());
	const Entity service = under("SoundService", engine::ecs::NULL_ENTITY);
	CHECK_FALSE(client::SoundPlace(store, service).has_value());
	CHECK_FALSE(client::SoundPlace(store, under("Folder", service)).has_value());
	CHECK_FALSE(client::SoundPlace(store, engine::ecs::NULL_ENTITY).has_value());
}

// --- where a voice is in its clip --------------------------------------------

namespace {
	// Half a tick of samples, which a mixer block holds.
	constexpr size_t BLOCK = 400;

	// A world, its mixer and its stage, stepped together at sixty a second.
	struct Playing {
		Store World;
		AudioMixer Mixer;
		SoundStage Stage;
		SoundCatalogue Catalogue;
		Entity Sound_;
		float Peak = 0.0f;

		explicit Playing(const char *name, double seconds = 1.0) : World(name) {
			REQUIRE(Catalogue.Add(Name("audio/track.mp3"), Tone(static_cast<size_t>(seconds * 48000.0))));
			Sound_ = NewSound(World, "audio/track.mp3", false);
			engine::scene::PublishSoundLengths(World, Catalogue.Lengths());
			Tick();
		}

		void Tick() {
			World.AdvanceTick(1.0f / 60.0f);
			engine::scene::AdvanceSounds(World);
		}

		void Frame(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++)
				Tick();
			Stage.Sync(World, Mixer, Catalogue, EAR, Mixer.Format().SampleRate);
			Peak = 0.0f;
			for (int half = 0; half < ticks * 2; half++) {
				SampleBuffer block(Mixer.Format(), BLOCK);
				Mixer.Render(block);
				Peak = std::max(Peak, block.Peak());
			}
		}

		// The mixer's place in the clip, in seconds.
		double Cursor() const {
			const Voice *voice = Stage.Find(Sound_);
			REQUIRE(voice != nullptr);
			return const_cast<AudioMixer &>(Mixer).Graph().Find(voice->Player)->Cursor / 48000.0;
		}

		double Position() const {
			return engine::scene::SoundPosition(World, Sound_);
		}
	};
}

TEST_CASE("a voice starts, seeks and changes speed where its row does", "[client][sounds]") {
	Playing world("sounds_test.follow", 10.0);
	REQUIRE(engine::scene::SeekSound(world.World, world.Sound_, 4.0));
	REQUIRE(engine::scene::PlaySound(world.World, world.Sound_));
	for (int frame = 0; frame < 30; frame++)
		world.Frame();
	CHECK(std::abs(world.Position() - 4.5) < 0.02);
	CHECK(std::abs(world.Cursor() - 4.5) < 0.04);

	const engine::audio::NodeId player = world.Stage.Find(world.Sound_)->Player;
	REQUIRE(engine::scene::SeekSound(world.World, world.Sound_, 1.0));
	REQUIRE(engine::scene::SetSoundSpeed(world.World, world.Sound_, 2.0f));
	for (int frame = 0; frame < 30; frame++)
		world.Frame();
	CHECK(std::abs(world.Position() - 2.0) < 0.04);
	CHECK(std::abs(world.Cursor() - world.Position()) < 0.08);
	// On the voice it had.
	CHECK(world.Stage.Find(world.Sound_)->Player == player);

	// A client that finds the row playing, as one that just joined does, starts
	// in the middle of it.
	SoundStage late;
	AudioMixer heard;
	late.Sync(world.World, heard, world.Catalogue, EAR, heard.Format().SampleRate);
	heard.ApplyPending();
	CHECK(heard.Graph().Find(late.Find(world.Sound_)->Player)->Cursor / 48000.0 > 1.9);
}

TEST_CASE("a fade through a sound and its groups is heard without a restart", "[client][sounds]") {
	Playing world("sounds_test.fade", 10.0);
	const engine::ecs::ClassId groupClass = engine::ecs::Classes::Find(Name("SoundGroup"));
	const Entity outer = world.World.CreateInstance(groupClass, "Master");
	const Entity inner = world.World.CreateInstance(groupClass, "Music");
	REQUIRE(world.World.SetParent(inner, outer));
	world.World.Set(outer, engine::scene::SoundGroup{0.5f});
	world.World.Set(inner, engine::scene::SoundGroup{1.0f});
	auto *row = world.World.GetMutable<engine::scene::Sound>(world.Sound_);
	row->Group = inner;
	row->Volume = 1.0f;
	REQUIRE(engine::scene::PlaySound(world.World, world.Sound_));
	for (int frame = 0; frame < 12; frame++)
		world.Frame();
	const engine::audio::NodeId player = world.Stage.Find(world.Sound_)->Player;
	const float loud = world.Peak;
	REQUIRE(loud > 0.0f);

	float last = loud;
	for (int step = 1; step <= 4; step++) {
		world.World.Set(inner, engine::scene::SoundGroup{1.0f - 0.2f * static_cast<float>(step)});
		world.Frame();
		CHECK(world.Peak < last);
		last = world.Peak;
	}
	CHECK(std::abs(last - loud * 0.2f) < 0.001f);
	CHECK(world.Stage.Find(world.Sound_)->Player == player);
	CHECK(world.Cursor() > 0.0);
}

TEST_CASE("a clip is heard to its end, also when its sound is destroyed there", "[client][sounds]") {
	Playing world("sounds_test.tail", 0.5);
	REQUIRE(engine::scene::PlaySound(world.World, world.Sound_));
	int heard = 0;
	for (int frame = 0; frame < 60; frame++) {
		world.Frame();
		heard += world.Peak > 0.0f ? 1 : 0;
		if (world.World.Alive(world.Sound_) && frame > 5 &&
			!engine::scene::SoundPlaying(world.World, world.Sound_))
			world.World.Destroy(world.Sound_);
	}
	// Half a second is thirty frames, and one more when it starts inside one.
	CHECK(heard >= 30);
	CHECK(heard <= 31);
	world.Mixer.ApplyPending();
	CHECK(world.Mixer.Graph().Count() == 1);

	// One that is stopped is cut at once.
	world.Sound_ = NewSound(world.World, "audio/track.mp3");
	for (int frame = 0; frame < 12; frame++)
		world.Frame();
	REQUIRE(world.Peak > 0.0f);
	REQUIRE(engine::scene::StopSound(world.World, world.Sound_));
	world.Frame();
	CHECK(world.Peak == 0.0f);
}

TEST_CASE("a click shorter than a slow frame is still heard, once", "[client][sounds]") {
	Playing world("sounds_test.click", 0.05);
	world.Frame();
	REQUIRE(engine::scene::PlaySound(world.World, world.Sound_));
	world.Frame(12);
	float loudest = world.Peak;
	for (int frame = 0; frame < 4; frame++) {
		world.Frame(6);
		if (frame == 3) CHECK(world.Peak == 0.0f);
		loudest = std::max(loudest, world.Peak);
	}
	CHECK(loudest > 0.0f);
	CHECK(world.Stage.Count() == 0);
}
