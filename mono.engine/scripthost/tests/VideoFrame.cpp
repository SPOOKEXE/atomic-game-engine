// `VideoFrame:Play()`, `:Pause()` and its five signals, from both languages.

#include "e2e/ScriptWorld.hpp"

#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Video.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("engine.scripthost.video_frame")
TEST_DEPENDS("engine.gui.registration")

using namespace engine;
using namespace engine::scripthost::e2e;

TEST_CASE("a script plays, pauses and hears a VideoFrame in both languages", "[script][gui][videos]") {
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		const bool luau = language == script::Language::Luau;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		ecs::Store store("script.video_frame");
		scene::InstallServices(store);
		const ecs::Entity screen =
			store.CreateInstance(ecs::Classes::Find(core::Name("VideoFrame")), "Screen");
		REQUIRE(store.SetParent(screen, scene::WorkspaceOf(store)));
		store.Set(screen, gui::VideoSource{.Video = core::Name("intro")});

		// Reported before the runtime exists, so it never hears this one.
		gui::ReportVideo(store, screen, gui::VideoEventKind::Loaded, core::Name("early"));
		const auto runtime = script::MakeRuntime(store, language);

		MustRunNoted(
			*runtime,
			language,
			luau ? R"(
local screen = workspace.Screen
for _, name in { 'Loaded', 'Played', 'Paused', 'DidLoop', 'Ended' } do
	screen[name]:Connect(function(video) note(name .. ' ' .. video) end)
end
assert(not screen.Playing)
screen:Play()
assert(screen.Playing)
assert(not pcall(function() workspace:Pause() end))
assert(not pcall(function() workspace:Play() end))
)"
				 : R"(
const screen = workspace.FindFirstChild('Screen');
for (const name of ['Loaded', 'Played', 'Paused', 'DidLoop', 'Ended']) {
	screen[name].Connect((video) => note(name + ' ' + video));
}
if (screen.Playing) throw new Error('playing before Play');
screen.Play();
if (!screen.Playing) throw new Error('Play did nothing');
for (const method of ['Pause', 'Play']) {
	let refused = false;
	try { workspace[method](); } catch (error) { refused = true; }
	if (!refused) throw new Error(method + ' on Workspace');
}
)"
		);
		CHECK(store.Get<gui::VideoPlaying>(screen)->Playing);

		using enum gui::VideoEventKind;
		for (const gui::VideoEventKind kind : {Loaded, Played, DidLoop, Paused, Ended}) {
			gui::ReportVideo(store, screen, kind, core::Name("intro"));
		}
		Beat(store, *runtime);
		const std::string once = "Loaded intro;Played intro;DidLoop intro;Paused intro;Ended intro;";
		CHECK(Log(store) == once);

		MustRun(
			*runtime, luau ? "workspace.Screen:Pause()" : "workspace.FindFirstChild('Screen').Pause();"
		);
		CHECK_FALSE(store.Get<gui::VideoPlaying>(screen)->Playing);

		// Each report is delivered once, and one about a destroyed element never.
		gui::ReportVideo(store, screen, Paused, core::Name("intro"));
		store.Destroy(screen);
		Beat(store, *runtime);
		CHECK(Log(store) == once);
	}
}
