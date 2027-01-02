#include "../../mono.engine/videocodec/tests/fixtures/Ramp.hpp"

#include <engine/audio/Mixer.hpp>
#include <engine/audio/Sample.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Video.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <chrono>
#include <client/Videos.hpp>
#include <cmath>
#include <optional>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("client.videos")
TEST_DEPENDS("engine.video.decoder")
TEST_DEPENDS("engine.audio.mixer")
TEST_DEPENDS("engine.gui.registration")

using Catch::Matchers::WithinAbs;
using client::LoadedVideo;
using client::VideoAuthority;
using client::VideoCatalogue;
using client::VideoStage;
using client::VideoWorker;
using engine::audio::AudioMixer;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::gui::VideoEventKind;
using engine::gui::VideoPlayback;
using engine::gui::VideoPlaying;
using engine::gui::VideoSource;

namespace {
	// The fixture is twelve pictures at 25 a second.
	constexpr double PICTURE = 0.04;
	constexpr double LENGTH = 0.48;

	LoadedVideo Open() {
		std::string failure;
		auto video = client::OpenVideo(std::as_bytes(std::span(engine::video::fixtures::RAMP)), {}, failure);
		REQUIRE(video.has_value());
		return *video;
	}

	// One world with one `VideoFrame`, the stage that plays it, and a stand-in
	// for the renderer.
	struct Screen {
		Store World{"Screen"};
		VideoCatalogue Catalogue;
		VideoStage Stage;
		Entity Frame;
		uint64_t Cursor = 0;

		// Which picture the texture holds, and how often it changed.
		std::optional<int> Picture;
		size_t Uploads = 0;
		std::vector<Name> Dropped;

		explicit Screen(VideoWorker *worker = nullptr) : Stage(worker) {
			engine::scene::RegisterSceneClasses();
			engine::gui::RegisterGuiClasses();
			Frame = World.CreateInstance(engine::ecs::Classes::Find(Name("VideoFrame")));
			REQUIRE(Frame != engine::ecs::NULL_ENTITY);
			World.GetMutable<VideoSource>(Frame)->Video = Name("clip.mpg");
			Draw(true);
		}

		// Says whether the layout put the element on screen.
		void Draw(bool rendered) {
			engine::gui::Resolved resolved;
			resolved.Rendered = rendered;
			World.Set(Frame, resolved);
		}

		void Play(bool playing = true) {
			World.Set(Frame, VideoPlaying{playing});
		}

		void Loop() {
			World.GetMutable<VideoSource>(Frame)->Looped = true;
		}

		void Arrive() {
			REQUIRE(Catalogue.Add(Name("clip.mpg"), Open()));
		}

		void Seek(double position) {
			auto *playback = World.GetMutable<VideoPlayback>(Frame);
			playback->TimePosition = position;
			++playback->Seeks;
		}

		void Step(double seconds, VideoAuthority authority = VideoAuthority::Run) {
			Stage.Advance(World, Catalogue, seconds, authority);
			Stage.TakePictures(
				[&](Name texture, uint32_t width, uint32_t height, std::span<const std::byte> pixels) {
					CHECK(texture == engine::gui::VideoTextureName(Frame));
					REQUIRE(pixels.size() == size_t{width} * height * 4);
					// Picture N is a grey of luma 30 + 16 * N, in video range.
					const int grey = static_cast<int>(pixels[(size_t{16} * width + 30) * 4 + 1]);
					Picture = static_cast<int>(std::lround((grey / 1.164 + 16.0 - 30.0) / 16.0));
					++Uploads;
				},
				[&](Name texture) { Dropped.push_back(texture); }
			);
		}

		const VideoPlayback &Playback() {
			return *World.Get<VideoPlayback>(Frame);
		}

		bool Playing() {
			return World.Get<VideoPlaying>(Frame)->Playing;
		}

		std::vector<VideoEventKind> Events() {
			std::vector<VideoEventKind> kinds;
			for (const auto &event : engine::gui::TakeVideoEvents(World, Cursor)) {
				CHECK(event.Instance == Frame);
				CHECK(event.Video == Name("clip.mpg"));
				kinds.push_back(event.Kind);
			}
			return kinds;
		}
	};

	using Kinds = std::vector<VideoEventKind>;
}

TEST_CASE("a video frame waits for its video, plays it once and stops", "[videos]") {
	Screen screen;
	screen.Play();
	screen.Step(PICTURE);
	CHECK(screen.Events() == Kinds{VideoEventKind::Played});
	CHECK_FALSE(screen.Playback().IsLoaded);
	CHECK(screen.Playback().TimePosition == 0.0);
	CHECK(screen.Uploads == 0);

	screen.Arrive();
	screen.Step(PICTURE);
	CHECK(screen.Events() == Kinds{VideoEventKind::Loaded});
	CHECK(screen.Playback().IsLoaded);
	CHECK_THAT(screen.Playback().TimeLength, WithinAbs(LENGTH, 1.0e-9));
	CHECK(screen.Playback().Resolution.X == 48.0f);
	CHECK(screen.Playback().Resolution.Y == 32.0f);
	// The wait for the file is not playing time.
	CHECK(screen.Playback().TimePosition == 0.0);
	CHECK(screen.Picture == 0);

	screen.Step(PICTURE * 3.5);
	CHECK_THAT(screen.Playback().TimePosition, WithinAbs(PICTURE * 3.5, 1.0e-9));
	CHECK(screen.Picture == 3);

	screen.Step(10.0);
	CHECK(screen.Events() == Kinds{VideoEventKind::Ended});
	CHECK_FALSE(screen.Playing());
	CHECK_THAT(screen.Playback().TimePosition, WithinAbs(LENGTH, 1.0e-9));
	CHECK(screen.Picture == 11);

	// Playing it again starts over.
	screen.Play();
	screen.Step(PICTURE);
	CHECK(screen.Events() == Kinds{VideoEventKind::Played});
	CHECK(screen.Playback().TimePosition == 0.0);
	CHECK(screen.Picture == 0);
}

TEST_CASE("pausing holds the position and seeking moves it", "[videos]") {
	Screen screen;
	screen.Arrive();
	screen.Play();
	screen.Step(0.0);
	screen.Step(PICTURE * 4.5);
	screen.Play(false);
	screen.Step(1.0);
	CHECK(screen.Events() == Kinds{VideoEventKind::Loaded, VideoEventKind::Played, VideoEventKind::Paused});
	CHECK_THAT(screen.Playback().TimePosition, WithinAbs(PICTURE * 4.5, 1.0e-9));
	CHECK(screen.Picture == 4);

	// A paused video shows where it was sent.
	screen.Seek(PICTURE * 9.5);
	screen.Step(1.0);
	CHECK(screen.Picture == 9);
	CHECK_THAT(screen.Playback().TimePosition, WithinAbs(PICTURE * 9.5, 1.0e-9));

	// Back again, before the start, and past the end.
	screen.Seek(PICTURE * 1.5);
	screen.Step(1.0);
	CHECK(screen.Picture == 1);
	screen.Seek(-5.0);
	screen.Step(1.0);
	CHECK(screen.Playback().TimePosition == 0.0);
	screen.Seek(99.0);
	screen.Step(1.0);
	CHECK_THAT(screen.Playback().TimePosition, WithinAbs(LENGTH, 1.0e-9));
	CHECK(screen.Events().empty());
}

TEST_CASE("a looped video goes round without stopping", "[videos]") {
	Screen screen;
	screen.Arrive();
	screen.Loop();
	screen.Play();
	screen.Step(0.0);
	(void)screen.Events();

	screen.Step(LENGTH - PICTURE / 2.0);
	CHECK(screen.Picture == 11);
	screen.Step(PICTURE * 2.0);
	CHECK(screen.Events() == Kinds{VideoEventKind::DidLoop});
	CHECK(screen.Playing());
	CHECK_THAT(screen.Playback().TimePosition, WithinAbs(PICTURE * 1.5, 1.0e-9));
	CHECK(screen.Picture == 1);

	// One report for one late frame, however many turns it hid.
	screen.Step(LENGTH * 3.0);
	CHECK(screen.Events() == Kinds{VideoEventKind::DidLoop});
}

TEST_CASE("naming another video starts it from its beginning", "[videos]") {
	Screen screen;
	screen.Arrive();
	REQUIRE(screen.Catalogue.Add(Name("other.mpg"), Open()));
	screen.Play();
	screen.Step(0.0);
	screen.Step(PICTURE * 5.5);
	CHECK(screen.Picture == 5);

	screen.World.GetMutable<VideoSource>(screen.Frame)->Video = Name("missing.mpg");
	screen.Step(PICTURE);
	CHECK_FALSE(screen.Playback().IsLoaded);
	CHECK(screen.Playback().TimeLength == 0.0);
	CHECK(screen.Playback().TimePosition == 0.0);
	// The old picture is not left on screen under the new name.
	CHECK(screen.Dropped.size() == 1);

	screen.World.GetMutable<VideoSource>(screen.Frame)->Video = Name("other.mpg");
	screen.Step(PICTURE);
	CHECK(screen.Playback().IsLoaded);
	CHECK(screen.Picture == 0);
}

TEST_CASE("an element nobody draws holds still and gives its texture back", "[videos]") {
	Screen screen;
	screen.Arrive();
	screen.Play();
	screen.Step(0.0);
	screen.Step(PICTURE * 2.5);
	REQUIRE(screen.Picture == 2);

	screen.Draw(false);
	screen.Step(0.5);
	CHECK(screen.Dropped.empty());
	screen.Step(0.75);
	CHECK(screen.Dropped == std::vector<Name>{engine::gui::VideoTextureName(screen.Frame)});
	CHECK_THAT(screen.Playback().TimePosition, WithinAbs(PICTURE * 2.5, 1.0e-9));
	CHECK(screen.Playing());

	screen.Picture.reset();
	screen.Draw(true);
	screen.Step(PICTURE);
	CHECK(screen.Picture == 2);

	// And one that is gone is gone from the stage.
	screen.World.Destroy(screen.Frame);
	screen.Stage.Advance(screen.World, screen.Catalogue, PICTURE);
	CHECK(screen.Stage.Count() == 0);
}

TEST_CASE("an edited document previews and stays as authored", "[videos]") {
	Screen screen;
	screen.Arrive();
	screen.Play();
	screen.Step(0.0, VideoAuthority::Edit);
	screen.Step(PICTURE * 6.5, VideoAuthority::Edit);
	CHECK(screen.Picture == 6);
	screen.Step(5.0, VideoAuthority::Edit);
	screen.Step(5.0, VideoAuthority::Edit);
	CHECK(screen.Picture == 11);
	CHECK(screen.Playing());
	CHECK(screen.Events().empty());
}

TEST_CASE("the same picture is uploaded once", "[videos]") {
	Screen screen;
	screen.Arrive();
	screen.Play();
	for (int step = 0; step < 12; ++step) {
		screen.Step(PICTURE / 4.0);
	}
	// Eleven quarter pictures of time is three pictures after the first.
	CHECK(screen.Picture == 2);
	CHECK(screen.Uploads == 3);
}

TEST_CASE("the worker decodes off the caller's thread and late pictures are skipped", "[videos]") {
	VideoWorker worker;
	Screen screen(&worker);
	screen.Arrive();
	screen.Play();
	screen.Step(0.0);
	screen.Step(PICTURE * 4.5);
	screen.Step(PICTURE * 4.0);

	// The clock is at picture 8 whatever the worker has managed.
	CHECK_THAT(screen.Playback().TimePosition, WithinAbs(PICTURE * 8.5, 1.0e-9));
	screen.Play(false);
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (screen.Picture != 8 && std::chrono::steady_clock::now() < until) {
		screen.Step(0.0);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	CHECK(screen.Picture == 8);
	CHECK(screen.Uploads <= 3);
}

namespace {
	// Runs a screen against a mixer whose clock keeps its own pace.
	struct Speaker {
		AudioMixer Mixer;

		// Renders some seconds and answers the loudest sample.
		float Hear(double seconds) {
			float loudest = 0.0f;
			auto frames = static_cast<size_t>(std::lround(seconds * 48000.0));
			while (frames > 0) {
				const size_t now = std::min<size_t>(frames, 480);
				engine::audio::SampleBuffer block(Mixer.Format(), now);
				Mixer.Render(block);
				for (const float sample : block.Data()) {
					loudest = std::max(loudest, std::abs(sample));
				}
				frames -= now;
			}
			return loudest;
		}

		void Step(Screen &screen, double seconds) {
			screen.Step(seconds);
			screen.Stage.SyncAudio(screen.World, Mixer, seconds);
		}
	};
}

TEST_CASE("a playing video is heard at its volume and a paused one is not", "[videos]") {
	Screen screen;
	Speaker speaker;
	screen.Arrive();
	screen.Loop();
	REQUIRE(screen.Catalogue.Find(Name("clip.mpg"))->Sound != nullptr);

	speaker.Step(screen, 0.0);
	CHECK(screen.Stage.Voices() == 0);
	CHECK(speaker.Hear(0.1) == 0.0f);

	screen.Play();
	speaker.Step(screen, 0.0);
	CHECK(screen.Stage.Voices() == 1);
	const float full = speaker.Hear(0.2);
	CHECK(full > 0.01f);

	// Silence is the absence of the voice, and `Volume` scales it like a Sound.
	screen.Seek(0.0);
	screen.World.GetMutable<VideoSource>(screen.Frame)->Volume = 0.5f;
	speaker.Step(screen, 0.0);
	(void)speaker.Hear(0.06);
	CHECK_THAT(speaker.Hear(0.1), WithinAbs(full * 0.5, full * 0.1));

	engine::scene::AudioState quiet;
	quiet.MasterVolume = 0.0f;
	screen.World.SetResource(quiet);
	speaker.Step(screen, 0.0);
	(void)speaker.Hear(0.02);
	CHECK(speaker.Hear(0.05) == 0.0f);

	screen.Play(false);
	speaker.Step(screen, 0.0);
	CHECK(screen.Stage.Voices() == 0);
	speaker.Step(screen, 0.0);
	(void)speaker.Hear(0.01);
	// The output alone is left.
	CHECK(speaker.Mixer.Graph().Order().size() == 1);
}

namespace {
	// How many frames one turn of the video takes beside a device that runs at
	// `pace` times real time.
	int FramesPerTurn(double pace) {
		constexpr double FRAME = 1.0 / 240.0;
		Screen screen;
		Speaker speaker;
		screen.Arrive();
		screen.Loop();
		screen.Play();
		speaker.Step(screen, 0.0);
		(void)screen.Events();
		int frames = 0;
		do {
			(void)speaker.Hear(FRAME * pace);
			speaker.Step(screen, FRAME);
			++frames;
		} while (screen.Events().empty() && frames < 1000);
		CHECK(screen.Stage.Voices() == 1);
		return frames;
	}
}

TEST_CASE("the picture leans towards a sound that runs at another pace", "[videos]") {
	const int real = FramesPerTurn(1.0);
	CHECK(real >= 115);
	CHECK(real <= 117);
	CHECK(FramesPerTurn(1.5) < real - 4);
	CHECK(FramesPerTurn(0.5) > real + 4);
}

TEST_CASE("a stopped device does not hold the picture back", "[videos]") {
	Screen screen;
	Speaker speaker;
	screen.Arrive();
	screen.Loop();
	screen.Play();
	speaker.Step(screen, 0.0);
	double played = 0.0;
	double last = 0.0;
	for (int step = 0; step < 120; ++step) {
		speaker.Step(screen, 1.0 / 60.0);
		const double position = screen.Playback().TimePosition;
		played += position - last + (position < last ? LENGTH : 0.0);
		last = position;
	}
	// A lean for the first moments, then real time.
	CHECK(played > 1.97);
	// Nothing drains the queue, so nothing may keep filling it.
	CHECK(speaker.Mixer.Commands().Pending() < 64);
}

TEST_CASE("clearing a stage leaves no node in the mixer", "[videos]") {
	Screen screen;
	Speaker speaker;
	screen.Arrive();
	screen.Play();
	speaker.Step(screen, 0.0);
	(void)speaker.Hear(0.01);
	REQUIRE(speaker.Mixer.Graph().Order().size() == 3);
	CHECK(screen.Stage.Clear(&speaker.Mixer));
	(void)speaker.Hear(0.01);
	CHECK(speaker.Mixer.Graph().Order().size() == 1);
}

TEST_CASE("bytes that are not a video are refused with a reason", "[videos]") {
	std::string failure;
	const std::vector<std::byte> bytes(64, std::byte{7});
	CHECK_FALSE(client::OpenVideo(bytes, {}, failure).has_value());
	CHECK_FALSE(failure.empty());

	VideoCatalogue catalogue;
	CHECK_FALSE(catalogue.Add(Name("clip.mpg"), LoadedVideo{}));
	CHECK(catalogue.Find(Name("clip.mpg")) == nullptr);
}

TEST_CASE("open videos stay inside one memory budget", "[videos]") {
	client::VideoLibrary library;
	library.DecodeInline();
	const std::span<const std::byte> file = std::as_bytes(std::span(engine::video::fixtures::RAMP));
	const auto bytes = [&] { return std::vector<std::byte>(file.begin(), file.end()); };

	// Read from where it lies, a video costs its sound and nothing else.
	library.Open(
		Name("disk.mpg"),
		engine::video::VideoFile{
			.Bytes = file.size(),
			.Read =
				[file](uint64_t offset, std::span<std::byte> into) {
					std::ranges::copy(file.subspan(offset, into.size()), into.begin());
					return true;
				},
		},
		{}
	);
	const LoadedVideo *disk = library.Catalogue().Find(Name("disk.mpg"));
	REQUIRE(disk != nullptr);
	REQUIRE(disk->Sound != nullptr);
	CHECK(disk->FileBytes == 0);
	CHECK(library.Catalogue().HeldBytes() == disk->Sound->Data().size_bytes());

	library.Open(Name("memory.mpg"), bytes(), {});
	const LoadedVideo kept = *library.Catalogue().Find(Name("memory.mpg"));
	CHECK(kept.FileBytes == file.size());

	// A file padded to just under the budget pushes out what nobody plays and
	// leaves what is playing.
	std::vector<std::byte> padded = bytes();
	padded.resize(engine::video::MAXIMUM_VIDEO_BYTES, std::byte{0xFF});
	library.Open(Name("first.mpg"), padded, {});
	const LoadedVideo first = *library.Catalogue().Find(Name("first.mpg"));
	library.Open(Name("second.mpg"), padded, {});
	CHECK(library.Catalogue().Find(Name("disk.mpg")) == nullptr);
	CHECK(library.Catalogue().Find(Name("memory.mpg")) != nullptr);
	CHECK(library.Catalogue().Find(Name("first.mpg")) != nullptr);
	CHECK(library.TakeReleased() == std::vector<Name>{Name("disk.mpg")});

	// Nothing left to give back, so the next one is refused.
	CHECK(library.Catalogue().Find(Name("second.mpg")) == nullptr);
	CHECK(library.Catalogue().HeldBytes() <= client::MAXIMUM_VIDEO_HELD_BYTES);
}

TEST_CASE("a game that names videos without end keeps only so many open", "[videos]") {
	client::VideoLibrary library;
	library.DecodeInline();
	const auto bytes = std::as_bytes(std::span(engine::video::fixtures::RAMP));
	const std::vector<std::byte> file(bytes.begin(), bytes.end());
	std::vector<LoadedVideo> playing;
	for (size_t index = 0; index < client::MAXIMUM_OPEN_VIDEOS; ++index) {
		const Name name("wall-" + std::to_string(index) + ".mpg");
		library.Open(name, file, {});
		REQUIRE(library.Catalogue().Find(name) != nullptr);
		playing.push_back(*library.Catalogue().Find(name));
	}
	library.Open(Name("late.mpg"), file, {});
	CHECK(library.Catalogue().Find(Name("late.mpg")) == nullptr);
	CHECK(library.Catalogue().Count() == client::MAXIMUM_OPEN_VIDEOS);

	// The ones nobody plays any more make room.
	playing.resize(1);
	library.Open(Name("late.mpg"), file, {});
	CHECK(library.Catalogue().Find(Name("late.mpg")) != nullptr);
	CHECK(library.Catalogue().Count() == 2);
}

TEST_CASE("a wall of videos decodes only so many pictures at once", "[videos]") {
	Screen screen;
	screen.Arrive();
	// The fixture is small, so the wall is wide.
	const auto &info = screen.Catalogue.Find(Name("clip.mpg"))->Clip->Info();
	const size_t fits = client::MAXIMUM_VIDEO_LIVE_PIXELS / (size_t{info.Width} * info.Height);
	const auto klass = engine::ecs::Classes::Find(Name("VideoFrame"));
	engine::gui::Resolved resolved;
	resolved.Rendered = true;
	for (size_t extra = 0; extra < fits + 8; ++extra) {
		const Entity frame = screen.World.CreateInstance(klass);
		REQUIRE(frame != engine::ecs::NULL_ENTITY);
		screen.World.GetMutable<VideoSource>(frame)->Video = Name("clip.mpg");
		screen.World.Set(frame, resolved);
	}
	screen.Stage.Advance(screen.World, screen.Catalogue, 0.0, VideoAuthority::Run);
	const size_t shown =
		screen.Stage.TakePictures([](Name, uint32_t, uint32_t, std::span<const std::byte>) {}, [](Name) {});
	CHECK(shown == fits);
}
