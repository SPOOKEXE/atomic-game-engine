// A music player's script against `Sound` and `SoundGroup`, from both languages.

#include "e2e/ScriptWorld.hpp"

#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>

TEST_SUITE_ID("engine.scripthost.sound")
TEST_DEPENDS("engine.scene.sound")
TEST_DEPENDS("engine.scripthost.soundservice")

using namespace engine;
using namespace engine::scripthost::e2e;

namespace {
	constexpr float TICK = 0.125f;

	struct Room {
		ecs::Store World;

		explicit Room(const char *name) : World(Prepared(name)) {
			scene::InstallServices(World);
			Deliver("audio/one.mp3", 1.0);
			World.AdvanceTick(TICK);
		}

		static const char *Prepared(const char *name) {
			scene::RegisterSceneClasses();
			return name;
		}

		void Deliver(const char *clip, double seconds) {
			scene::RecordSoundLength(Lengths, core::Name(clip), seconds);
			scene::PublishSoundLengths(World, Lengths);
		}

		void Run(script::Runtime &runtime, int beats) {
			for (int beat = 0; beat < beats; beat++) {
				World.ClearChanges();
				World.AdvanceTick(TICK);
				scene::AdvanceSounds(World);
				REQUIRE(runtime.Heartbeat(TICK));
				World.FlushSignals();
			}
		}

		scene::SoundLengths Lengths;
	};
}

TEST_CASE("a script plays a list of songs, seeks and hears each one end", "[script][sound]") {
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		const bool luau = language == script::Language::Luau;
		Room room("script.sound.player");
		const auto runtime = script::MakeRuntime(room.World, language);
		MustRunNoted(
			*runtime,
			language,
			luau ? R"(
local music = Instance.new('Sound')
music.Name = 'Music'
music.Parent = workspace
local songs, at = { 'audio/one.mp3', 'audio/two.mp3' }, 1
for _, name in { 'Loaded', 'Played', 'Paused', 'Resumed', 'Stopped', 'Ended' } do
	music[name]:Connect(function(id) note(name .. ' ' .. id) end)
end
music.DidLoop:Connect(function(id, count) note('DidLoop ' .. id .. ' ' .. count) end)
music.Ended:Connect(function()
	at += 1
	if songs[at] then
		music.SoundId = songs[at]
		music:Play()
	end
end)
music.SoundId = songs[1]
assert(music.IsLoaded and music.TimeLength == 1 and music.TimePosition == 0)
music:Play()
assert(music.Playing and music.IsPlaying and not music.IsPaused)
assert(not pcall(function() workspace:Stop() end))
assert(not pcall(function() workspace:Resume() end))
)"
				 : R"(
const music = Instance.new('Sound');
music.Name = 'Music';
music.Parent = workspace;
const songs = ['audio/one.mp3', 'audio/two.mp3'];
let at = 0;
for (const name of ['Loaded', 'Played', 'Paused', 'Resumed', 'Stopped', 'Ended'])
	music[name].Connect((id) => note(name + ' ' + id));
music.DidLoop.Connect((id, count) => note('DidLoop ' + id + ' ' + count));
music.Ended.Connect(() => {
	at += 1;
	if (songs[at]) {
		music.SoundId = songs[at];
		music.Play();
	}
});
music.SoundId = songs[0];
if (!(music.IsLoaded && music.TimeLength === 1 && music.TimePosition === 0)) throw new Error('not loaded');
music.Play();
if (!music.Playing || !music.IsPlaying || music.IsPaused) throw new Error('not playing');
for (const method of ['Stop', 'Resume']) {
	let refused = false;
	try { workspace[method](); } catch (error) { refused = true; }
	if (!refused) throw new Error(method + ' on Workspace');
}
)"
		);
		room.Run(*runtime, 2);
		const std::string music =
			luau ? "local music = workspace.Music\n" : "const music = workspace.FindFirstChild('Music');\n";
		const auto run = [&](const char *inLuau, const char *inJavaScript) {
			MustRunNoted(*runtime, language, music + (luau ? inLuau : inJavaScript));
		};
		run("assert(music.TimePosition == 0.25)\nmusic:Pause()\nmusic.TimePosition = 0.5",
			"if (music.TimePosition !== 0.25) throw new Error('at ' + music.TimePosition);\n"
			"music.Pause(); music.TimePosition = 0.5;");
		room.Run(*runtime, 5);
		run("assert(music.TimePosition == 0.5)\nmusic:Resume()",
			"if (music.TimePosition !== 0.5) throw new Error('at ' + music.TimePosition);\nmusic.Resume();");
		// It ends, and the next song waits for its clip.
		room.Run(*runtime, 9);
		CHECK(
			Log(room.World) == "Loaded audio/one.mp3;Played audio/one.mp3;Paused audio/one.mp3;"
							   "Resumed audio/one.mp3;Ended audio/one.mp3;Played audio/two.mp3;"
		);
		run("assert(music.Playing and music.TimeLength == 0 and music.TimePosition == 0)\nmusic.Looped = "
			"true",
			"if (!music.Playing || music.TimeLength !== 0 || music.TimePosition !== 0)\n"
			"	throw new Error('did not wait');\nmusic.Looped = true;");
		room.Deliver("audio/two.mp3", 0.5);
		room.Run(*runtime, 10);
		run("assert(music.TimePosition < 0.5)\nmusic:Stop()\nassert(music.TimePosition == 0)",
			"if (music.TimePosition >= 0.5) throw new Error('did not wrap');\nmusic.Stop();\n"
			"if (music.TimePosition !== 0) throw new Error('Stop kept the position');");
		room.Run(*runtime, 2);
		CHECK(Log(room.World)
				  .ends_with(
					  "Played audio/two.mp3;Loaded audio/two.mp3;DidLoop audio/two.mp3 1;"
					  "DidLoop audio/two.mp3 2;Stopped audio/two.mp3;"
				  ));
	}
}

TEST_CASE("a client's tween fades a server's sound and its group for itself", "[script][sound][tween]") {
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		const bool luau = language == script::Language::Luau;
		Room room("script.sound.client");
		ecs::Store &store = room.World;
		const ecs::Entity workspace = scene::WorkspaceOf(store);
		const ecs::Entity group = store.CreateInstance(ecs::Classes::Find(core::Name("SoundGroup")), "Songs");
		const ecs::Entity sound = store.CreateInstance(scene::SoundClass(), "Music");
		REQUIRE(store.SetParent(group, workspace));
		REQUIRE(store.SetParent(sound, workspace));
		scene::Sound row = *store.Get<scene::Sound>(sound);
		row.SoundId = core::Name("audio/one.mp3");
		row.Group = group;
		row.Looped = true;
		store.Set(sound, row);
		store.SetAdoptOnly(true);
		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfClient();
		const auto runtime = script::MakeRuntime(store, language, limits);

		MustRun(
			*runtime,
			luau ? R"(
local TweenService = game:GetService('TweenService')
local music = workspace.Music
assert(music.SoundGroup == workspace.Songs)
music:Play()
TweenService:Create(music, TweenInfo.new(1, Enum.EasingStyle.Linear), { Volume = 0 }):Play()
TweenService:Create(music.SoundGroup, TweenInfo.new(1, Enum.EasingStyle.Linear), { Volume = 0 }):Play()
)"
				 : R"({
const TweenService = game.GetService('TweenService');
const music = workspace.FindFirstChild('Music');
music.Play();
TweenService.Create(music, TweenInfo.new(1, Enum.EasingStyle.Linear), { Volume: 0 }).Play();
TweenService.Create(music.SoundGroup, TweenInfo.new(1, Enum.EasingStyle.Linear), { Volume: 0 }).Play();
})"
		);
		const uint64_t jump = scene::SoundJump(store, sound);
		room.Run(*runtime, 4);
		CHECK(scene::HeardSound(store, sound).Volume == Catch::Approx(0.25f));
		CHECK(scene::SoundGroupVolume(store, group) == Catch::Approx(0.25f));
		// The same playback: nothing started again for the fade.
		CHECK(scene::SoundJump(store, sound) == jump);
		CHECK(scene::SoundPosition(store, sound) == Catch::Approx(0.5));
		CHECK(store.Get<scene::Sound>(sound)->Volume == 0.5f);
		CHECK(store.Get<scene::SoundGroup>(group)->Volume == 0.5f);
		CHECK_FALSE(store.Get<scene::SoundPlayback>(sound)->Playing);
	}
}

TEST_CASE("PlayLocalSound plays a copy that goes when it has ended", "[script][sound]") {
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		const char *source = language == script::Language::Luau
								 ? "local s = workspace.Click\n"
								   "game:GetService('SoundService'):PlayLocalSound(s)\nassert(not s.Playing)"
								 : "game.GetService('SoundService').PlayLocalSound("
								   "workspace.FindFirstChild('Click'));";
		Room room("script.sound.local");
		ecs::Store &store = room.World;
		const ecs::Entity click = store.CreateInstance(scene::SoundClass(), "Click");
		REQUIRE(store.SetParent(click, scene::WorkspaceOf(store)));
		store.GetMutable<scene::Sound>(click)->SoundId = core::Name("audio/one.mp3");

		// A server has nobody to play it to.
		const auto server = script::MakeRuntime(store, language);
		CHECK_FALSE(server->Run(source));

		store.SetAdoptOnly(true);
		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfClient();
		const auto runtime = script::MakeRuntime(store, language, limits);
		const auto count = [&] {
			size_t sounds = 0;
			store.Each<const scene::Sound>([&](ecs::Entity, const scene::Sound &) { sounds++; });
			return sounds;
		};
		MustRun(*runtime, source);
		CHECK(count() == 2);
		room.Run(*runtime, 7);
		CHECK(count() == 2);
		room.Run(*runtime, 3);
		CHECK(count() == 1);
		CHECK(store.Alive(click));
	}
}
