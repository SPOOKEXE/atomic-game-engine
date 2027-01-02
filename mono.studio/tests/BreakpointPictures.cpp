// The breakpoint panels over a script somebody would really look at: a chase
// with a slow frame in it, a measured span, a second script and 36 iterations.
//
// The panels are drawn with the studio's own fonts and colours, so the pictures
// `SavePanelPicture` writes are what a person sees at 1280 by 720.

#include "EditorState.hpp"
#include "PanelPicture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/BreakHistory.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.breakpoint-pictures")
TEST_DEPENDS("engine.ui.interface")
TEST_DEPENDS("studio.tools")

using engine::core::Name;
using engine::ecs::Entity;
using engine::script::BreakAction;
using engine::script::Breakpoint;
using engine::script::HistoryColumn;

namespace studio {
	struct ToolsProbe {
		static bool BreakpointBegin(Editor &editor) {
			return editor.BeginRun(editor.Active, RunMode::Server);
		}
		static void BreakpointAdd(Editor &editor, const Breakpoint &point) {
			REQUIRE(editor.BreakpointsHost().Add(point));
		}
		static engine::script::Runtime &BreakpointRuntime(Editor &editor) {
			auto *run = editor.RunOf(editor.Active);
			REQUIRE(run != nullptr);
			return *run->Runtime;
		}
		static BreakpointHistoryView &BreakpointView(Editor &editor) {
			return editor.State->BreakHistory;
		}
		static void BreakpointShow(Editor &editor, const std::string &source, int line, int endLine = 0) {
			editor.ShowHistoryOf(source, line, endLine);
			editor.State->BreakHistory.Filter.clear();
		}
		static void BreakpointHistoryDraw(Editor &editor) {
			editor.DrawBreakpointHistory();
		}
		static void BreakpointDebuggerDraw(Editor &editor) {
			editor.ShowDebugger = true;
			editor.DrawDebugger();
		}
		static void BreakpointPick(Editor &editor, uint64_t capture) {
			editor.SelectedRuntime = BreakpointRuntime(editor).Identity();
			editor.SelectedHit = capture;
			editor.SelectedFrame = 0;
		}
		static void BreakpointScriptsDraw(Editor &editor) {
			editor.DrawScripts();
		}
		static OpenScript &BreakpointOpen(Editor &editor, Entity script) {
			editor.OpenScriptTab(editor.Active, script);
			editor.ShowScripts = true;
			editor.Prefs.ScriptMinimap = false;
			return editor.Scripts.back();
		}
	};
}

using studio::ToolsProbe;

namespace {
	constexpr int ITERATIONS = 36;
	constexpr int SLOW = 23;

	constexpr const char *ENEMY = R"(local RunService = game:GetService("RunService")
local enemies = {}
local step = 0

local function scan(count)
	local found = {}
	for index = 1, count do
		found[index] = { id = index, seen = true }
	end
	return found
end

local function chase(target, health)
	local distance = 40 - target * 0.8
	local speed = 12 + math.sin(target / 3) * 4
	local state = if distance < 15 then "attack" elseif distance < 28 then "chase" else "idle"
	enemies = scan(if target == 23 then 1800 else 12 + target % 5)
	local reward = #enemies * health
	return reward, speed, state
end

RunService.Heartbeat:Connect(function()
	step += 1
	chase(step, math.max(0, 100 - step * 2))
end)
)";

	constexpr const char *LOOT = R"(local RunService = game:GetService("RunService")
local dropped = 0

RunService.Heartbeat:Connect(function()
	local rarity = if dropped % 7 == 6 then "rare" else "common"
	dropped += 1
	script:SetAttribute("Last", rarity)
end)
)";

	struct PictureConfiguration {
		std::filesystem::path Previous = studio::ConfigRoot();
		PictureConfiguration() {
			const auto scratch = std::filesystem::temp_directory_path() / "studio-breakpoint-pictures";
			std::filesystem::create_directories(scratch);
			studio::SetConfigRoot(scratch);
		}
		~PictureConfiguration() {
			studio::SetConfigRoot(Previous);
		}
	};

	Breakpoint At(const char *source, int line, BreakAction action, int endLine = 0) {
		Breakpoint point;
		point.Source = source;
		point.Line = line;
		point.EndLine = endLine;
		point.Action = action;
		return point;
	}
}

TEST_CASE("the breakpoint panels read well over a real run", "[studio][debugger][pictures]") {
	PictureConfiguration configuration;
	engine::scene::RegisterSceneClasses();
	engine::script::ScriptClass();

	studio::Editor editor;
	engine::ui::InterfaceSettings interface;
	interface.DisplayWidth = 1280;
	interface.DisplayHeight = 720;
	REQUIRE(editor.Interface.Initialise(editor.Renderer, nullptr, interface));
	ImGui::GetIO().IniFilename = nullptr;
	ImGui::GetIO().DisplaySize = {1280.0f, 720.0f};
	ImGui::GetIO().DeltaTime = 1.0f / 60.0f;

	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("Arena")});
	Entity enemy = engine::ecs::NULL_ENTITY;
	editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
		engine::scene::InstallServices(store);
		if (store.Resource<engine::script::SourceCache>() == nullptr)
			store.SetResource(engine::script::SourceCache{});
		const Entity service = store.FindFirstRoot("ServerScriptService");
		const auto add = [&](const char *name, const char *path, const char *source) {
			const Entity script = store.CreateInstance(engine::script::ScriptClass(), name);
			engine::script::SetSourcePath(store, script, Name(path));
			store.ResourceMutable<engine::script::SourceCache>()->Set(Name(path), source);
			store.SetParent(script, service);
			return script;
		};
		enemy = add("Enemy", "server/Enemy.luau", ENEMY);
		add("Loot", "server/Loot.luau", LOOT);
	});

	const BreakAction both = BreakAction::Capture | BreakAction::Profile;
	ToolsProbe::BreakpointAdd(editor, At("server/Enemy.luau", 18, both));
	ToolsProbe::BreakpointAdd(editor, At("server/Enemy.luau", 14, BreakAction::Profile, 17));
	ToolsProbe::BreakpointAdd(editor, At("server/Enemy.luau", 14, BreakAction::Profile));
	ToolsProbe::BreakpointAdd(editor, At("server/Loot.luau", 6, BreakAction::Capture));
	REQUIRE(ToolsProbe::BreakpointBegin(editor));
	engine::script::Debugger &debug = ToolsProbe::BreakpointRuntime(editor).Debug();
	for (int tick = 0; tick < 4 * ITERATIONS; tick++) {
		const Breakpoint *point = debug.Find("server/Enemy.luau", 18);
		if (point != nullptr && point->Hits >= ITERATIONS) break;
		editor.Universe->Tick(1.0f / 60.0f);
	}
	REQUIRE(debug.Find("server/Enemy.luau", 18)->Hits == ITERATIONS);

	studio::BreakpointHistoryView &view = ToolsProbe::BreakpointView(editor);
	const auto history = [&] { ToolsProbe::BreakpointHistoryDraw(editor); };
	const auto settle = [](const auto &draw) {
		for (int frame = 0; frame < 4; frame++)
			panelpicture::Frame(draw);
	};

	// A row of the middle of the chase, with its stack and locals.
	ToolsProbe::BreakpointShow(editor, "server/Enemy.luau", 18);
	settle(history);
	REQUIRE(view.Table.Rows.size() == ITERATIONS);
	view.Picked = view.Table.Rows[ITERATIONS - 4]->CaptureId;
	settle(history);
	panelpicture::SavePanelPicture("breakpoint-history");

	// The table after the slow frame is shorter than the one before it, though
	// both show their first 16 entries.
	const auto enemies = std::ranges::find(view.Table.Columns, "enemies", &HistoryColumn::Name);
	REQUIRE(enemies != view.Table.Columns.end());
	CHECK(view.Table.At(SLOW, static_cast<size_t>(enemies - view.Table.Columns.begin())).Changed);

	// Docked at the bottom, where the stack goes back to a tab of its own.
	ImGui::GetIO().DisplaySize = {760.0f, 300.0f};
	settle(history);
	CHECK(panelpicture::TabAt("Call Stack").x > 0.0f);
	panelpicture::SavePanelPicture("breakpoint-history-docked");
	ImGui::GetIO().DisplaySize = {1280.0f, 720.0f};
	settle(history);
	CHECK(panelpicture::TabAt("Call Stack").x < 0.0f);

	view.Compared = view.Table.Rows[ITERATIONS - 9]->CaptureId;
	settle(history);
	panelpicture::SavePanelPicture("breakpoint-compare");

	// The slow iteration of the whole function.
	ToolsProbe::BreakpointShow(editor, "server/Enemy.luau", 14);
	settle(history);
	panelpicture::Click(history, panelpicture::TabAt("Profile"));
	settle(history);
	panelpicture::SavePanelPicture("breakpoint-profile-all");
	const engine::script::BreakHistory *cost = debug.HistoryOf(debug.Find("server/Enemy.luau", 14)->Id);
	REQUIRE(cost != nullptr);
	REQUIRE(cost->Worst.has_value());
	view.Iteration = cost->Worst->Index;
	settle(history);
	panelpicture::SavePanelPicture("breakpoint-profile");
	// What was picked in one place says nothing in the next.
	ToolsProbe::BreakpointShow(editor, "server/Enemy.luau", 14, 17);
	CHECK(view.Iteration == 0);
	settle(history);
	panelpicture::SavePanelPicture("breakpoint-profile-span");

	// The list of them all, with a capture open under it.
	const auto debugger = [&] { ToolsProbe::BreakpointDebuggerDraw(editor); };
	ToolsProbe::BreakpointPick(editor, debug.Latest(1).back()->CaptureId);
	settle(debugger);
	panelpicture::SavePanelPicture("breakpoint-debugger");

	// The three marks, one of them switched off, and the span beside its lines.
	ToolsProbe::BreakpointAdd(editor, At("server/Enemy.luau", 24, BreakAction::Stop));
	Breakpoint off = At("server/Enemy.luau", 8, BreakAction::Capture);
	off.Enabled = false;
	ToolsProbe::BreakpointAdd(editor, off);
	ToolsProbe::BreakpointOpen(editor, enemy);
	const auto scripts = [&] { ToolsProbe::BreakpointScriptsDraw(editor); };
	settle(scripts);
	panelpicture::SavePanelPicture("breakpoint-gutter");
}
