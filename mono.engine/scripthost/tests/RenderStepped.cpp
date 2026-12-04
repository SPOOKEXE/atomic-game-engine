// `RunService.RenderStepped` in both languages: fired by the host once per
// presented frame with the frame's seconds, and never by a heartbeat.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.scripthost.renderstepped")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

TEST_CASE(
	"RenderStepped fires once per frame with the frame's seconds, and not on a heartbeat",
	"[scripting][runservice]"
) {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("render_stepped");
		engine::scene::InstallServices(store);
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		// The workspace's name carries the answer out: frames seen, then the last delta in milliseconds.
		const std::string source =
			language == Language::Luau
				? "local frames = 0\n"
				  "game:GetService('RunService').RenderStepped:Connect(function(delta)\n"
				  "\tframes += 1\n"
				  "\tworkspace.Name = tostring(frames) .. ' ' .. tostring(math.floor(delta * 1000 + 0.5))\n"
				  "end)\n"
				: "let frames = 0;\n"
				  "game.GetService('RunService').RenderStepped.Connect((delta) => {\n"
				  "\tframes += 1;\n"
				  "\tworkspace.Name = String(frames) + ' ' + String(Math.round(delta * 1000));\n"
				  "});\n";
		REQUIRE(runtime->Run(source.c_str()));
		const engine::ecs::Entity workspace = engine::scene::WorkspaceOf(store);
		const auto name = [&] { return std::string(store.InstanceNameOf(workspace).Text()); };

		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		CHECK(name() == "Workspace");
		REQUIRE(runtime->RenderStepped(0.016f));
		CHECK(name() == "1 16");
		REQUIRE(runtime->RenderStepped(0.007f));
		CHECK(name() == "2 7");
	}
}
