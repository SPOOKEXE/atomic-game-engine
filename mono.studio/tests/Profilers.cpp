// The three profiler panels while a scene is played.
//
// Play puts the simulation in one world and what the person watches in another,
// each with scripts of its own. A panel that asks the edited scene alone is empty
// exactly when somebody opens it, so every case here starts a real Play.

#include "AssetProfilerSort.hpp"
#include "EditorState.hpp"
#include "PanelPicture.hpp"
#include "ScriptProfileModel.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <vector>

TEST_SUITE_ID("studio.profilers")
TEST_DEPENDS("studio.playlink")
TEST_DEPENDS("studio.renderpipelineframes")
TEST_DEPENDS("studio.assetprofiler")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::world::WorldId;

namespace studio {
	struct ToolsProbe {
		static void ProfilerShowScripts(Editor &editor, bool shown) {
			editor.ShowScriptProfile = shown;
			editor.SampleScripts(shown);
		}
		static bool ProfilerPlay(Editor &editor, WorldId world) {
			editor.Active = world;
			return editor.BeginRun(world, RunMode::Play);
		}
		static void ProfilerStep(Editor &editor, int ticks) {
			for (int tick = 0; tick < ticks; tick++) {
				for (auto &run : editor.Runs) {
					std::vector<PlayLink *> links;
					for (const auto &link : run.Links)
						links.push_back(link.get());
					PlayLink::StepMany(*editor.Universe, links);
				}
				editor.Universe->Tick(1.0f / 60.0f);
			}
		}
		static std::vector<ProfiledRuntime> ProfilerRuntimes(const Editor &editor) {
			return editor.ProfiledRuntimes();
		}
		static void ProfilerDrawScripts(Editor &editor) {
			editor.DrawScriptProfile();
		}

		static PipelineProfileSource &ProfilerPipeline(Editor &editor) {
			return editor.State->PipelineProfile;
		}
		// The panel that shows a world, or zero for the main one.
		static size_t ProfilerPanelOf(const Editor &editor, WorldId world) {
			for (size_t index = 0; index < editor.Extras.size(); index++)
				if (editor.Extras[index].Open && editor.Extras[index].World == world) return index + 1;
			return 0;
		}
		// What drawing the viewports leaves behind, with only `panel` on screen.
		static void ProfilerOnScreen(Editor &editor, size_t panel, uint32_t width, uint32_t height) {
			editor.Overlays.resize(editor.Extras.size() + 1);
			for (size_t index = 0; index < editor.Overlays.size(); index++)
				editor.Overlays[index].Drawn = index == panel;
			(panel == 0 ? editor.WorldTarget : editor.Extras[panel - 1].Target) = {width, height};
		}
		static void ProfilerHideViewports(Editor &editor) {
			for (auto &overlay : editor.Overlays)
				overlay.Drawn = false;
		}
		static void ProfilerInstalled(
			Editor &editor, WorldId world, Name key, const engine::render::WorldFrame &asked = {}
		) {
			editor.PipelineSelected[world.Index] = key;
			editor.PipelineRequested[world.Index] = asked;
		}
		static bool ProfilerAim(Editor &editor) {
			return editor.AimPipelineProfile();
		}
		static void ProfilerDrawPipeline(Editor &editor) {
			editor.ShowPipelineProfile = true;
			editor.DrawPipelineProfile();
		}

		static void ProfilerDelivered(Editor &editor, Name name) {
			editor.RecordContentAssetPull(name, engine::assets::AssetKind::Mesh, 100);
			editor.RecordContentAssetFootprint(name, 400, 400, 400);
		}
		static void ProfilerNewContentClient(Editor &editor) {
			editor.RebuildContentClients();
		}
		static size_t ProfilerDeliveredBytes(const Editor &editor, Name name) {
			const auto found = editor.ContentAssetProfiles.find(name.Id());
			return found == editor.ContentAssetProfiles.end() ? 0 : found->second.CpuResidentBytes;
		}
		static void ProfilerDrawAssets(Editor &editor) {
			editor.ShowAssetProfiler = true;
			editor.DrawAssetProfiler();
		}
	};
}

namespace {
	using Probe = studio::ToolsProbe;

	struct ScratchConfiguration {
		std::filesystem::path Previous = studio::ConfigRoot();
		ScratchConfiguration() {
			const auto scratch = std::filesystem::temp_directory_path() / "studio-profilers";
			std::filesystem::create_directories(scratch);
			studio::SetConfigRoot(scratch);
		}
		~ScratchConfiguration() {
			studio::SetConfigRoot(Previous);
		}
	};

	// A scene shaped like the Island demo: the server's script builds and ends, and
	// the client's does the work of every frame.
	struct Played {
		ScratchConfiguration Configuration;
		panelpicture::Context Context;
		studio::Editor Editor;
		WorldId Scene;

		Played() {
			engine::scene::RegisterSceneClasses();
			Editor.Universe = std::make_unique<engine::world::Universe>();
			Scene = Editor.Universe->Create({.Name = Name("profiled")});
			Editor.Universe->Enter(Scene, [](Store &store) {
				engine::scene::InstallServices(store);
				engine::script::RegisterScriptComponents();
				engine::script::SourceCache sources;
				sources.Set(
					Name("server/build.luau"),
					"local built = 0\nfor index = 1, 200 do\n\tbuilt += index\nend\n"
				);
				sources.Set(
					Name("client/view.luau"),
					"local total = 0\n"
					"local function turn()\n\tfor index = 1, 200 do\n\t\ttotal += index\n\tend\nend\n"
					"game:GetService('RunService').Heartbeat:Connect(function()\n\tturn()\nend)\n"
				);
				store.SetResource(sources);
				const Entity build = engine::script::MakeScript(store, "server/build.luau", "Build", false);
				REQUIRE(store.SetParent(build, engine::scene::WorkspaceOf(store)));
				const Entity view = engine::script::MakeScript(store, "client/view.luau", "View", true);
				REQUIRE(store.SetParent(
					view, engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ReplicatedFirst")))
				));
			});
		}
		~Played() {
			Editor.EndAllRuns();
		}

		// Starts Play and returns the client's world.
		WorldId Play() {
			REQUIRE(Probe::ProfilerPlay(Editor, Scene));
			const auto runtimes = Probe::ProfilerRuntimes(Editor);
			REQUIRE(runtimes.size() == 2);
			REQUIRE(runtimes[1].Client);
			return runtimes[1].World;
		}
	};

	bool Sampled(const engine::script::Runtime &runtime, std::string_view source) {
		return std::ranges::any_of(runtime.Profile().Nodes(), [source](const auto &node) {
			return node.Source.find(source) != std::string::npos && node.Samples > 0;
		});
	}

	bool Lists(const studio::ScriptCostTable &table, std::string_view script) {
		return std::ranges::any_of(table.Rows, [script](const auto &row) {
			return row.Name == script && row.Steps > 0 && row.Completed;
		});
	}
}

TEST_CASE("the script profiler shows the server and every client of a play", "[studio][profilers]") {
	Played played;
	studio::Editor &editor = played.Editor;
	CHECK(Probe::ProfilerRuntimes(editor).empty());

	SECTION("open before Play") {
		Probe::ProfilerShowScripts(editor, true);
		const WorldId client = played.Play();
		Probe::ProfilerStep(editor, 40);
		const auto runtimes = Probe::ProfilerRuntimes(editor);
		REQUIRE(runtimes.size() == 2);
		CHECK(runtimes[0].World == played.Scene);
		CHECK_FALSE(runtimes[0].Client);
		CHECK(runtimes[1].World == client);

		// The server's script ended in its top level, so it is only seen when the
		// sampling was on before the first script.
		CHECK(Sampled(*runtimes[0].Runtime, "server/build.luau"));
		CHECK(Sampled(*runtimes[1].Runtime, "client/view.luau"));

		std::array<studio::ScriptCostTable, 2> costs;
		for (size_t index = 0; index < costs.size(); index++)
			editor.Universe->Enter(runtimes[index].World, [&](Store &store) {
				costs[index] = studio::ScriptCostsOf(store, *runtimes[index].Runtime);
			});
		CHECK(Lists(costs[0], "Build"));
		CHECK_FALSE(Lists(costs[0], "View"));
		CHECK(Lists(costs[1], "View"));
		CHECK(std::ranges::is_sorted(costs[1].Rows, std::ranges::greater{}, &studio::ScriptCostRow::Steps));

		panelpicture::Frame([&] { Probe::ProfilerDrawScripts(editor); });
		CHECK(panelpicture::TableOf(7) != nullptr);
	}

	SECTION("opened during Play, then closed") {
		(void)played.Play();
		Probe::ProfilerStep(editor, 40);
		auto runtimes = Probe::ProfilerRuntimes(editor);
		CHECK(runtimes[1].Runtime->Profile().Nodes().empty());
		CHECK(studio::NoScriptSamples(*runtimes[1].Runtime) != nullptr);

		Probe::ProfilerShowScripts(editor, true);
		Probe::ProfilerStep(editor, 5);
		runtimes = Probe::ProfilerRuntimes(editor);
		CHECK(Sampled(*runtimes[1].Runtime, "client/view.luau"));
		CHECK(studio::NoScriptSamples(*runtimes[1].Runtime) == nullptr);
		// Nothing of the server's runs any more, and the panel says so.
		CHECK_FALSE(Sampled(*runtimes[0].Runtime, "server/build.luau"));

		Probe::ProfilerShowScripts(editor, false);
		CHECK_FALSE(runtimes[0].Runtime->Profile().Enabled());
		CHECK_FALSE(runtimes[1].Runtime->Profile().Enabled());
	}
}

TEST_CASE("the pipeline profile measures the client's viewport of a play", "[studio][profilers]") {
	Played played;
	studio::Editor &editor = played.Editor;
	const WorldId client = played.Play();
	Probe::ProfilerStep(editor, 4);
	const size_t panel = Probe::ProfilerPanelOf(editor, client);
	REQUIRE(panel != 0);

	// Nothing on screen is said, not shown as an empty table.
	Probe::ProfilerHideViewports(editor);
	CHECK_FALSE(Probe::ProfilerAim(editor));

	// Only the client's view is on screen, whichever panel has the focus. It has no
	// frame yet.
	Probe::ProfilerOnScreen(editor, panel, 1280, 720);
	REQUIRE(Probe::ProfilerAim(editor));
	studio::PipelineProfileSource &source = Probe::ProfilerPipeline(editor);
	CHECK(source.Target().World == client);
	CHECK(source.Target().View.Slot == panel);
	CHECK(source.Pipelines.Trace() == nullptr);

	// The world behind the client's says what it is drawn with.
	const Name key("Default PBR#" + std::to_string(played.Scene.Index));
	Probe::ProfilerInstalled(editor, played.Scene, key);
	REQUIRE(Probe::ProfilerAim(editor));
	CHECK(source.Target().Installed == key);
	CHECK(source.Document() == Name("Default PBR"));
	CHECK(source.Target().Width == 1280);
	REQUIRE(source.Pipelines.Trace() != nullptr);
	const engine::graph::PipelineProfile untimed = source.Profile();
	REQUIRE_FALSE(untimed.Passes.empty());
	CHECK(source.WantsFrame(false));

	// A frame of this viewport fills its rows; the server's viewport, which draws the
	// same pipeline, does not.
	const auto ran = [&](size_t slot, uint64_t frame, double milliseconds) {
		engine::render::RenderNodeRecord record;
		record.Boundary = engine::render::RenderBoundary::Node;
		record.Name = untimed.Passes.front().Name;
		record.Source.Sequence = record.Source.Frame = frame;
		record.Source.ViewSlot = slot;
		record.Source.Pipeline = key;
		record.CpuMilliseconds = milliseconds;
		return record;
	};
	source.Frames.Read(source.Target().Installed, source.Target().View);
	source.Frames.Add(std::array{ran(panel, 1, 2.0), ran(0, 2, 9.0)});
	CHECK(source.Profile().Passes.front().Wall == 2000.0);

	// An upscaled frame lists the passes that upscale it, and the plain one comes back after.
	const size_t plain = untimed.Passes.size();
	engine::render::WorldFrame upscaled;
	upscaled.Upscale.emplace().Method = engine::scene::Upscaler::None;
	upscaled.Upscale->TargetLines = 1440;
	Probe::ProfilerInstalled(editor, played.Scene, key, upscaled);
	REQUIRE(Probe::ProfilerAim(editor));
	CHECK(source.Profile().Passes.size() > plain);
	Probe::ProfilerInstalled(editor, played.Scene, key);
	REQUIRE(Probe::ProfilerAim(editor));
	CHECK(source.Profile().Passes.size() == plain);

	// The open panel asks for full timing by itself, and only while it is on screen.
	CHECK(source.Wanted() == engine::render::ProfilingTier::Off);
	panelpicture::Frame([&] { Probe::ProfilerDrawPipeline(editor); });
	CHECK(source.Wanted() == engine::render::ProfilingTier::Full);
	CHECK(panelpicture::TableOf(3) != nullptr);
}

TEST_CASE("the pipeline profile picks the viewport on screen", "[studio][profilers]") {
	using studio::ChooseProfiledViewport;
	using studio::ProfiledViewport;
	const ProfiledViewport hidden{.Drawn = false, .Focused = true, .Client = true};
	const ProfiledViewport server{.Drawn = true, .Focused = false, .Client = false};
	const ProfiledViewport client{.Drawn = true, .Focused = false, .Client = true};
	const ProfiledViewport focused{.Drawn = true, .Focused = true, .Client = false};
	CHECK_FALSE(ChooseProfiledViewport({}));
	CHECK_FALSE(ChooseProfiledViewport(std::array{hidden}));
	CHECK(ChooseProfiledViewport(std::array{hidden, server, client}) == 2);
	CHECK(ChooseProfiledViewport(std::array{client, focused}) == 1);
	CHECK(ChooseProfiledViewport(std::array{server, server}) == 0);
}

TEST_CASE("the asset profiler lists what a play holds, delivered or made", "[studio][profilers]") {
	Played played;
	studio::Editor &editor = played.Editor;
	const Name rock("profilers/rock.amesh");
	Probe::ProfilerDelivered(editor, rock);
	(void)played.Play();
	Probe::ProfilerStep(editor, 4);
	panelpicture::Frame([&] { Probe::ProfilerDrawAssets(editor); });
	CHECK(panelpicture::TableOf(9) != nullptr);

	// New sources do not unload a mesh, and it is not decoded a second time.
	Probe::ProfilerNewContentClient(editor);
	CHECK(Probe::ProfilerDeliveredBytes(editor, rock) == 400);
}
