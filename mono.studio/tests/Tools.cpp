// Locking, anchoring and the pivot, as the tools panel writes them.
// Studio automation also covers RPC-driven text and wheel input through SDL.
//
// The one that is worth a case of its own is `Locked` leaving a part out of the
// pick grid rather than filtering it out of the hit. The difference only shows
// up when something is *behind* the locked thing, which is exactly the case
// locking a wall is for - and the version that filters the hit passes every
// simpler test.

#include "DataFactoryHost.hpp"
#include "EditorState.hpp"
#include "ExternalEditor.hpp"
#include "ImageComposer.hpp"
#include "PanelPicture.hpp"
#include "RenderPipelineDocumentAdapter.hpp"
#include "StreamedWorlds.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/control/Surface.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Clock.hpp>
#include <engine/script/Host.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/Query.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/ui/NodeGraphPainter.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cdn/LocalPublish.hpp>
#include <chrono>
#include <csignal>
#include <fstream>
#include <functional>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <studio/CommandList.hpp>
#include <studio/Config.hpp>
#include <studio/EditStream.hpp>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <studio/Plugins.hpp>
#include <studio/RenderPipelineGraph.hpp>
#include <studio/Termination.hpp>
#include <thread>
#include <utility>
#include <vector>

TEST_SUITE_ID("studio.tools")
TEST_DEPENDS("engine.scene.part")
TEST_DEPENDS("engine.control.input_tools")
TEST_DEPENDS("engine.ui.interface")

using engine::core::AABB;
using engine::core::Name;
using engine::core::OrientedBoxBounds;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::Bounds;
using engine::scene::Transform;
using engine::scene::Visual;

namespace delete_history_test {
	std::function<void()> OnDestroy;

	struct ReentrantComponent {
		int Value = 0;
		~ReentrantComponent() {
			if (OnDestroy) {
				auto callback = std::move(OnDestroy);
				callback();
			}
		}
	};
}

namespace studio {
	struct ToolsProbe {
		static std::vector<EditorCommand> ToggleCommands(Editor &editor) {
			return editor.ToggleCommands();
		}
		static void PrepareCommandHistory(Editor &editor, std::string first, std::string second) {
			editor.ShowCommandBar = true;
			editor.CommandHistory = {std::move(first), std::move(second)};
		}
		static bool CommandPopupOpen(const Editor &editor) {
			return editor.CommandPopupOpen;
		}
		static void DrawCommandBar(Editor &editor) {
			editor.DrawCommandBar();
		}
		static std::string CommandText(const Editor &editor) {
			return editor.CommandField;
		}
		static bool CommandActive(const Editor &editor) {
			return editor.CommandFieldActive;
		}

		static void OpenPalette(Editor &editor) {
			editor.RegisterOperators();
			editor.ShowPalette = true;
		}
		static void DrawPalette(Editor &editor) {
			editor.DrawPalette();
		}
		// Whether the settings of the client are still open after they were drawn once.
		static bool ClientSettingsStayOpen(Editor &editor) {
			ImGui::NewFrame();
			editor.DrawClientSettings();
			ImGui::Render();
			return editor.ShowClientSettings;
		}
		static bool PaletteOpen(const Editor &editor) {
			return editor.ShowPalette;
		}
		static const std::string &PaletteQuery(const Editor &editor) {
			return editor.PaletteQuery;
		}
		static void PrepareScriptTabs(Editor &editor, size_t count, int active) {
			editor.Scripts.resize(count);
			for (size_t i = 0; i < count; ++i)
				editor.Scripts[i].Text = std::to_string(i);
			editor.ActiveScript = active;
		}

		static void CloseScriptTab(Editor &editor, size_t index) {
			editor.CloseScriptTab(index);
		}

		static int ActiveScript(const Editor &editor) {
			return editor.ActiveScript;
		}

		static const std::string &ActiveScriptText(const Editor &editor) {
			return editor.Scripts[static_cast<size_t>(editor.ActiveScript)].Text;
		}

		static void DrawGutter(Editor &editor, const OpenScript &tab) {
			editor.DrawScriptGutter(tab, 0);
		}

		static void ToggleBreakpoint(Editor &editor, Name path, int line) {
			editor.ToggleBreakpoint(path, line);
		}

		static size_t BreakpointCount(const Editor &editor) {
			return editor.Breakpoints.Breakpoints().size();
		}
		static bool BreakpointEnabled(const Editor &editor) {
			return editor.Breakpoints.Breakpoints().front().Enabled;
		}
		static uint64_t BreakpointId(const Editor &editor) {
			return editor.Breakpoints.Breakpoints().front().Id;
		}
		static void DrawDebugger(Editor &editor) {
			editor.ShowDebugger = true;
			editor.DrawDebugger();
		}
		static void RecordDebuggerHit(Editor &editor, WorldId world, int line) {
			auto *run = editor.RunOf(world);
			REQUIRE(run != nullptr);
			REQUIRE(run->Runtime != nullptr);
			engine::script::DebugHit hit;
			hit.Source = "probe.luau";
			hit.Line = line;
			RecordHit(run->Runtime->Debug(), std::move(hit));
		}
		// Every hit of these tests belongs to one breakpoint, so one ring holds them.
		static void RecordHit(engine::script::Debugger &debug, engine::script::DebugHit hit) {
			if (debug.Find("probe.luau", 1) == nullptr) REQUIRE(debug.Add("probe.luau", 1));
			debug.Record(debug.Find("probe.luau", 1)->Id, std::move(hit));
		}
		static std::vector<const engine::script::DebugHit *> DebuggerHits(Editor &editor, WorldId world) {
			auto *run = editor.RunOf(world);
			REQUIRE(run != nullptr);
			return run->Runtime->Debug().Latest(engine::script::Debugger::MAXIMUM_CAPTURES);
		}
		static uint64_t DebuggerHitId(Editor &editor, WorldId world, size_t index) {
			return DebuggerHits(editor, world)[index]->CaptureId;
		}
		static uint64_t RuntimeId(Editor &editor, WorldId world) {
			auto *run = editor.RunOf(world);
			REQUIRE(run != nullptr);
			return run->Runtime->Identity();
		}
		// Runs a chunk in a started world, with breakpoints set as a person does.
		static void
		RunProbe(Editor &editor, WorldId world, const engine::script::Breakpoint &point, const char *source) {
			REQUIRE(editor.BreakpointsHost().Add(point));
			auto *run = editor.RunOf(world);
			REQUIRE(run != nullptr);
			REQUIRE(run->Runtime->Run(source, point.Source));
		}
		static void DrawHistory(Editor &editor) {
			editor.DrawBreakpointHistory();
		}
		static void ShowHistory(Editor &editor, const std::string &source, int line) {
			editor.ShowHistoryOf(source, line);
		}
		static BreakpointHistoryView &HistoryView(Editor &editor) {
			return editor.State->BreakHistory;
		}
		static std::vector<engine::script::DebugRun> DebugRuns(Editor &editor) {
			return editor.BreakpointsHost().Runs();
		}
		static void DrawCallStack(Editor &editor) {
			editor.ShowCallStack = true;
			editor.DrawCallStack();
		}
		static void PrepareRecursiveCapture(Editor &editor, WorldId world) {
			auto *run = editor.RunOf(world);
			REQUIRE(run != nullptr);
			engine::script::DebugHit hit;
			hit.Source = "probe.luau";
			for (int line : {10, 20}) {
				engine::script::DebugFrame frame;
				frame.Source = hit.Source;
				frame.Function = "recur";
				frame.Line = line;
				hit.Frames.push_back(std::move(frame));
			}
			RecordHit(run->Runtime->Debug(), std::move(hit));
			editor.SelectedRuntime = run->Runtime->Identity();
			editor.SelectedHit = DebuggerHits(editor, world).back()->CaptureId;
			editor.SelectedFrame = 1;
		}
		static size_t SelectedDebuggerFrame(const Editor &editor) {
			return editor.SelectedFrame;
		}
		static void ClearDebuggerHits(Editor &editor, WorldId world) {
			auto *run = editor.RunOf(world);
			REQUIRE(run != nullptr);
			run->Runtime->Debug().ClearHits();
		}
		static size_t DebuggerHitCount(Editor &editor, WorldId world) {
			return DebuggerHits(editor, world).size();
		}
		static int SelectedDebuggerLine(Editor &editor, WorldId world) {
			auto *run = editor.RunOf(world);
			REQUIRE(run != nullptr);
			if (editor.SelectedRuntime != run->Runtime->Identity()) return -1;
			for (const auto *hit : DebuggerHits(editor, world)) {
				if (hit->CaptureId == editor.SelectedHit) return hit->Line;
			}
			return -1;
		}

		static void PrepareRecentMenu(Editor &editor, const std::filesystem::path &path) {
			editor.Universe = std::make_unique<engine::world::Universe>();
			editor.Recent.Paths.push_back(path);
		}

		static void DrawMenuBar(Editor &editor) {
			editor.RegisterOperators();
			editor.DrawMenuBar();
		}

		static bool RecentEmpty(const Editor &editor) {
			return editor.Recent.Paths.empty();
		}

		static void AddRecent(Editor &editor, const std::filesystem::path &path) {
			editor.Recent.Paths.push_back(path);
		}

		static const std::filesystem::path &GamePath(const Editor &editor) {
			return editor.GamePath;
		}

		static void PrepareUnsavedGame(Editor &editor) {
			editor.Universe = std::make_unique<engine::world::Universe>();
			editor.Universe->Create({.Name = Name("unsaved-scene")});
			editor.Modified = true;
		}
		static void PrepareSavedChangeCollision(Editor &editor) {
			editor.GamePath = "saved.agame";
			editor.SavedChangesFor = editor.GamePath;
			editor.DiffLoaded = true;
			editor.ShowDiff = true;
			editor.SavedChanges = {
				{.SavedAt = "2026-01-01T00:00:00.000Z", .Before = "a", .After = "b", .Source = "first.xml"},
				{.SavedAt = "2026-01-01T00:00:00.000Z", .Before = "c", .After = "d", .Source = "second.xml"},
			};
			editor.SavedChangeSelection = 0;
		}
		static void DrawDiff(Editor &editor) {
			editor.DrawDiff();
		}
		static int SavedChangeSelection(const Editor &editor) {
			return editor.SavedChangeSelection;
		}
		static void PrepareWorldNameCollision(Editor &editor) {
			editor.Universe = std::make_unique<engine::world::Universe>();
			editor.Active = editor.Universe->Create({.Name = Name("World 2")});
			editor.Universe->Enter(editor.Active, [&](Store &store) {
				engine::scene::InstallServices(store);
			});
			editor.ShowWorlds = true;
		}
		static engine::world::WorldId AddWorld(Editor &editor, Name name) {
			return editor.AddWorld(name);
		}
		static void DrawWorlds(Editor &editor) {
			editor.DrawWorlds();
		}
		static const std::string &WorldNameBuffer(const Editor &editor) {
			return editor.NameBuffer;
		}
		static bool AskingNewWorld(const Editor &editor) {
			return editor.AskingNewWorld;
		}

		static engine::world::WorldId StartReplica(Editor &editor, engine::world::WorldId authority) {
			auto link = std::make_unique<PlayLink>();
			std::string error;
			REQUIRE(link->Start(*editor.Universe, authority, 60, error));
			const auto replica = link->ReplicaWorld();
			auto &run = editor.Runs.emplace_back();
			run.World = authority;
			run.Links.push_back(std::move(link));
			return replica;
		}

		static bool HasUnsavedScene(const Editor &editor) {
			for (auto world : editor.Universe->Worlds()) {
				if (editor.Universe->NameOf(world) == Name("unsaved-scene")) return true;
			}
			return false;
		}

		static bool PendingDiscard(const Editor &editor) {
			return editor.PendingDestructiveAction != Editor::DestructiveAction::None;
		}

		static const std::filesystem::path &PendingPath(const Editor &editor) {
			return editor.PendingDestructivePath;
		}

		static void DrawDialogs(Editor &editor) {
			editor.DrawDialogs();
		}

		static void DrawUiAuthoring(Editor &editor) {
			editor.ShowUiAuthoring = true;
			editor.DrawUiAuthoring();
		}

		static void RequestNew(Editor &editor) {
			editor.RequestDestructiveAction(Editor::DestructiveAction::NewGame);
		}

		static void RequestOpen(Editor &editor, const std::filesystem::path &path) {
			editor.RequestDestructiveAction(Editor::DestructiveAction::OpenGame, path);
		}

		static void RequestExit(Editor &editor) {
			editor.QuitRequested = true;
		}

		static bool QuitRequested(const Editor &editor) {
			return editor.QuitRequested;
		}

		static void RunOperator(Editor &editor, Action action) {
			editor.RegisterOperators();
			editor.Operators.Run(action);
		}

		static WorldId FocusViewportOn(Editor &editor, WorldId world) {
			editor.FocusedViewport = editor.ShowWorldInViewport(world);
			return editor.ViewportWorld(editor.FocusedViewport);
		}

		static bool BeginRun(Editor &editor, WorldId world, RunMode mode) {
			return editor.BeginRun(world, mode);
		}

		static bool Ready(Editor &editor, Action action) {
			editor.RegisterOperators();
			const Operator *op = editor.Operators.Find(action);
			return op != nullptr && op->Poll().Ready;
		}

		static void RunNewOperator(Editor &editor) {
			editor.RegisterOperators();
			editor.Operators.Run(Action::NewGame);
		}

		// Keys run through the operator table, which `Init` fills in a real
		// editor. A second registration is refused per action, so this is safe
		// to repeat every frame.
		static void DrawShortcuts(Editor &editor, bool modalAtFrameStart = false) {
			editor.RegisterOperators();
			editor.DrawShortcuts(modalAtFrameStart);
		}

		static void StartRebinding(Editor &editor, Action action) {
			for (const Keybind &binding : Keybinds::All()) {
				if (binding.Bound == action) editor.RebindingId = binding.Id;
			}
			editor.RebindingCapture.Begin(Keybinds::HeldKeys());
		}

		static void StartRebindingThisFrame(Editor &editor, Action action) {
			StartRebinding(editor, action);
			editor.RebindingStartFrame = ImGui::GetFrameCount();
		}

		static void DrawKeybindSettings(Editor &editor) {
			editor.DrawKeybindSettings();
		}

		static void FinishKeybindCapture(Editor &editor, bool modalAtFrameStart = false) {
			editor.FinishKeybindCapture(modalAtFrameStart);
		}

		static const std::string &KeybindFilter(const Editor &editor) {
			return editor.KeybindFilter;
		}

		static void ShowPreferences(Editor &editor, bool show) {
			editor.ShowSettings = show;
		}

		static void DrawPreferences(Editor &editor) {
			editor.DrawSettings();
		}

		static bool CapturingKeybind(const Editor &editor) {
			return !editor.RebindingId.empty();
		}

		static std::pair<engine::angview::View *, engine::ang::Graph *> RenderGraph(Editor &editor) {
			editor.PrepareRenderPipelineCanvas();
			return {editor.RenderPipelineCanvas.get(), &editor.State->RenderPipelines.ViewedCanvas()};
		}

		static ImageComposerState &ImageComposer(Editor &editor) {
			editor.ImageComposer = std::make_unique<ImageComposerState>();
			InitialiseImageComposer(*editor.ImageComposer);
			return *editor.ImageComposer;
		}

		static void SelectInstance(Editor &editor, WorldId world, Entity instance) {
			editor.SelectionWorld = world;
			editor.Selection = {instance};
		}

		static bool IsSelected(const Editor &editor, Entity instance) {
			return editor.Selection == std::vector<Entity>{instance};
		}

		static void PreparePanelShortcuts(Editor &editor) {
			editor.RegisterOperators();
			editor.ShowHeap = false;
			editor.ShowSettings = false;
		}

		static bool HistoryVisible(const Editor &editor) {
			return editor.ShowHistory;
		}

		static void ClearPlugins(Editor &editor) {
			editor.Plugins.clear();
		}

		static bool HeapVisible(const Editor &editor) {
			return editor.ShowHeap;
		}
		static bool SettingsVisible(const Editor &editor) {
			return editor.ShowSettings;
		}

		static void ResolveFocusedViewport(Editor &editor) {
			editor.ResolveFocusedViewport();
		}

		static bool AskingSaveAs(const Editor &editor) {
			return editor.AskingSaveAs;
		}

		static bool UniversePermissionPending(const Editor &editor) {
			return editor.AskingUniverseLoadPermissions;
		}

		static void AcceptUniverse(Editor &editor) {
			editor.AcceptUniverseOpen();
		}

		static ContentSources &Sources(Editor &editor) {
			return editor.Content;
		}
		static engine::world::Universe &Worlds(Editor &editor) {
			return *editor.Universe;
		}
		static bool WaitingForCells(const Editor &editor) {
			return editor.State->CellWait != nullptr;
		}
		static void CancelCellWait(Editor &editor) {
			editor.State->CellWait->Cancelled.store(true);
		}

		static void Discard(Editor &editor) {
			editor.ExecuteDestructiveAction();
		}

		static void ScriptOnlyDirty(Editor &editor) {
			editor.Modified = false;
			editor.Scripts.emplace_back().Modified = true;
		}

		static void SetModified(Editor &editor, bool modified) {
			editor.Modified = modified;
		}

		static void StartSaveAs(Editor &editor, const std::filesystem::path &path) {
			editor.PathBuffer = path.string();
			editor.AskingSaveAs = true;
		}

		static void StartOpen(Editor &editor, const std::filesystem::path &path) {
			editor.PathBuffer = path.string();
			editor.AskingOpen = true;
		}

		static void SetRunning(Editor &editor, bool running) {
			editor.Running = running;
		}

		static void SetWindow(Editor &editor, SDL_Window *window) {
			editor.Window = window;
		}

		static bool GameModified(const Editor &editor) {
			return editor.Modified;
		}

		static void OpenScriptTab(Editor &editor, engine::world::WorldId world, Entity script) {
			editor.OpenScriptTab(world, script);
		}
		static studio::OpenScript &ScriptTab(Editor &editor, size_t index) {
			return editor.Scripts.at(index);
		}
		static void FollowScriptSources(Editor &editor) {
			editor.FollowScriptSources();
		}

		static void AddUnsavedScript(Editor &editor) {
			auto &script = editor.Scripts.emplace_back();
			script.Modified = true;
			script.Text = "unsaved source";
		}

		static void PrepareDeletedScript(Editor &editor) {
			engine::scene::RegisterSceneClasses();
			const auto world = editor.Universe->Worlds().front();
			Entity script;
			editor.Universe->Enter(world, [&](Store &store) {
				script = store.CreateInstance(engine::script::ScriptClass(), "Script");
			});
			editor.OpenScriptTab(world, script);
			editor.Scripts.front().Text = "unsaved source";
			editor.Scripts.front().Modified = true;
			editor.ShowScripts = true;
			editor.Universe->Enter(world, [&](Store &store) { store.DestroyInstance(script); });
		}

		static void PrepareLiveUnwritableScript(Editor &editor) {
			engine::scene::RegisterSceneClasses();
			const auto world = editor.Universe->Worlds().front();
			Entity script;
			editor.Universe->Enter(world, [&](Store &store) {
				script = store.CreateInstance(engine::scene::ShaderScriptClass(), "Shader");
			});
			editor.OpenScriptTab(world, script);
			editor.Scripts.front().Text = "unsaved source";
			editor.Scripts.front().Modified = true;
			editor.ShowScripts = true;
			editor.Universe->Enter(world, [&](Store &store) {
				store.Remove<engine::scene::ShaderSource>(script);
			});
		}

		static bool SaveGame(Editor &editor, const std::filesystem::path &path) {
			return editor.SaveGame(path);
		}

		static bool ExportWorld(Editor &editor, const std::filesystem::path &path) {
			const WorldId active = std::exchange(editor.Active, editor.Universe->Worlds().front());
			studio::ExportRequest request;
			request.Destination = path;
			const bool started = editor.BeginExport(request);
			editor.Active = active;
			return started;
		}

		static bool BeginServer(Editor &editor) {
			return editor.BeginRun(editor.Universe->Worlds().front(), RunMode::Server);
		}

		static WorldId PlayerWorld(const Editor &editor) {
			return editor.PlayerWorld;
		}

		// The Worlds panel's count, recounted now rather than from its cache.
		static size_t FreshInstanceCount(Editor &editor, WorldId world) {
			editor.InstanceCounts.clear();
			return editor.InstanceCountOf(world);
		}

		static bool SpawnPlayer(Editor &editor, WorldId world) {
			return editor.SpawnPlayer(world);
		}

		static bool RemovePlayer(Editor &editor, WorldId world) {
			return editor.RemovePlayer(world);
		}

		static void StopReplica(Editor &editor, WorldId authority, WorldId replica) {
			auto *run = editor.RunOf(authority);
			REQUIRE(run != nullptr);
			for (auto &link : run->Links) {
				if (link->ReplicaWorld() == replica) {
					editor.StopPlayLink(*link);
					return;
				}
			}
			FAIL("replica link missing");
		}

		static Entity ClientPlayer(Editor &editor, WorldId world) {
			auto *run = editor.RunOf(world);
			REQUIRE(run != nullptr);
			REQUIRE(run->Links.size() == 1);
			return run->Links.front()->Player();
		}

		static void FollowTeleports(Editor &editor) {
			editor.FollowTeleports();
		}

		static std::vector<WorldId> ReplicaWorlds(Editor &editor, WorldId world) {
			std::vector<WorldId> result;
			auto *run = editor.RunOf(world);
			if (run == nullptr) return result;
			for (const auto &link : run->Links)
				result.push_back(link->ReplicaWorld());
			return result;
		}

		static std::vector<uint64_t> ReplicaIdentities(Editor &editor, WorldId world) {
			std::vector<uint64_t> result;
			auto *run = editor.RunOf(world);
			if (run == nullptr) return result;
			for (const auto &link : run->Links)
				result.push_back(link->ReplicaIdentity());
			return result;
		}

		// Every panel's open flag, then the frames left to pull each in front.
		static std::vector<int> PanelState(Editor &editor) {
			std::vector<int> state;
			for (const auto &panel : editor.PanelToggles())
				state.push_back(*panel.Open ? 1 : 0);
			state.push_back(editor.FocusWorlds);
			state.push_back(editor.FocusScripts);
			return state;
		}

		// Opens or closes every panel but the main viewport, which stays open.
		static void SetToolPanels(Editor &editor, bool open) {
			for (const auto &panel : editor.PanelToggles())
				*panel.Open = open || panel.Open == &editor.ShowViewport;
		}

		struct ClientPanel {
			size_t Index = 0;
			size_t SplitBeside = 0;
			size_t TabBeside = 0;
			bool Open = false;
		};
		// The panel that shows `world`, a client of a run.
		static ClientPanel PanelOf(const Editor &editor, WorldId world) {
			for (size_t index = 0; index < editor.Extras.size(); index++) {
				const auto &view = editor.Extras[index];
				if (view.World == world) return {index + 1, view.SplitBeside, view.TabBeside, view.Open};
			}
			return {};
		}
		static bool AnyPanelAwaitsDock(const Editor &editor) {
			return std::any_of(editor.Extras.begin(), editor.Extras.end(), [](const auto &view) {
				return view.AwaitsDock();
			});
		}

		static bool HasOpenViewport(const Editor &editor, WorldId world) {
			for (const auto &view : editor.Extras) {
				if (view.Open && view.World == world) return true;
			}
			return false;
		}

		// Whether the next picture could be of this world, once its panel has a size.
		static bool NextFrameMayDraw(Editor &editor, WorldId world) {
			for (auto &view : editor.Extras) {
				if (view.World == world) view.Target = {.Width = 64, .Height = 64};
			}
			editor.GatherOpenPanels();
			return std::any_of(editor.Candidates.begin(), editor.Candidates.end(), [&](size_t index) {
				return index > 0 && editor.Extras[index - 1].World == world;
			});
		}

		static void
		ConfigureWorldPanels(Editor &editor, engine::world::WorldId first, engine::world::WorldId second) {
			editor.Active = first;
			editor.AddExtraViewport();
			editor.Extras.front().World = second;
		}

		static void CaptureWorldInput(Editor &editor, size_t index, engine::world::WorldId world) {
			using namespace engine;
			editor.Universe->Enter(world, [&](Store &store) {
				const Entity workspace = scene::InstallServices(store);
				const Entity screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
				store.SetParent(screen, store.FindFirstRoot("StarterGui"));
				const Entity button = store.CreateInstance(gui::GuiClass("TextButton"), "Button");
				store.SetParent(button, screen);
				gui::Element element;
				element.Size = core::UDim2{0, 100, 0, 100};
				store.Set(button, element);
				gui::CompileRequest request;
				request.Display.Width = 300;
				request.Display.Height = 220;
				editor.GuiLists[index].Rebuild(store, request);
				gui::Pointer pointer;
				pointer.Position = {20, 20};
				pointer.Down = true;
				editor.GuiRouters[index].Update(store, editor.GuiLists[index].Commands(), pointer);
				REQUIRE(editor.GuiRouters[index].Pressed() == button);
				const Entity part = store.CreateInstance(scene::PartClass(), "Part");
				store.SetParent(part, workspace);
				store.Set(part, scene::Transform{core::CFrame(core::Vector3::Zero)});
				store.Set(part, scene::PreviousTransform{core::CFrame(core::Vector3::Zero)});
				store.Set(part, scene::Bounds{core::Vector3{1, 1, 1}});
				const Entity adornment = store.CreateInstance(gui::GuiClass("SelectionBox"), "Box");
				store.SetParent(adornment, part);
				store.Set(adornment, gui::AdornmentInteraction{.Enabled = true});
				render::AdornmentPointer ray;
				ray.Ray = core::Ray{{1.01f, 1.01f, 5}, {0, 0, -1}};
				ray.PrimaryDown = true;
				REQUIRE_FALSE(editor.AdornmentRouters[index].Update(store, ray, 0.05f).empty());
			});
			editor.GuiRouterWorlds[index] = world;
			editor.Overlays[index].Presented = true;
			editor.Overlays[index].PresentedWorld = world;
			if (index == 0) {
				editor.FollowCamera = Entity{42};
				editor.GuiDragging.World = world;
				editor.PendingGuiEdit.World = world;
				editor.PendingGuiEdit.Wanted = true;
				editor.SurfaceGesture.World = world;
				editor.SurfaceGesture.Active = true;
				editor.PendingPick.Viewport = index;
				editor.PendingPick.Wanted = true;
			} else
				editor.Extras[index - 1].Follow = Entity{42};
		}

		static bool WorldGesturesCleared(const Editor &editor) {
			return !editor.GuiDragging.World.IsValid() && !editor.PendingGuiEdit.Wanted &&
				   !editor.SurfaceGesture.Active && !editor.PendingPick.Wanted;
		}

		static Entity Pressed(const Editor &editor, size_t index) {
			return editor.GuiRouters[index].Pressed();
		}

		static bool Presented(const Editor &editor, size_t index) {
			return editor.Overlays[index].Presented;
		}

		static bool Following(const Editor &editor, size_t index) {
			return (index == 0 ? editor.FollowCamera : editor.Extras[index - 1].Follow) != NULL_ENTITY;
		}

		static size_t ReleaseAdornment(Editor &editor, size_t index, engine::world::WorldId world) {
			size_t count = 0;
			editor.Universe->Enter(world, [&](Store &store) {
				engine::render::AdornmentPointer ray;
				ray.Ray = engine::core::Ray{{1.01f, 1.01f, 5}, {0, 0, -1}};
				count = editor.AdornmentRouters[index].Update(store, ray, 0.05f).size();
			});
			return count;
		}

		static bool DuplicateWorldWithEdits(Editor &editor, engine::world::WorldId world) {
			return editor.DuplicateWorld(world);
		}

		static Entity DuplicateInstance(Editor &editor, engine::world::WorldId world, Entity instance) {
			editor.SelectionWorld = world;
			editor.Selection = {instance};
			editor.DuplicateSelection();
			return editor.Selection.empty() ? NULL_ENTITY : editor.Selection.front();
		}

		static std::vector<Entity>
		DuplicateSelection(Editor &editor, engine::world::WorldId world, std::vector<Entity> instances) {
			editor.SelectionWorld = world;
			editor.Selection = std::move(instances);
			editor.DuplicateSelection();
			return editor.Selection;
		}

		static bool RenameWorld(Editor &editor, engine::world::WorldId world) {
			return editor.RenameWorld(world, Name("renamed"));
		}
		static bool MoveScriptParent(
			Editor &editor, engine::world::WorldId source, Entity parent, engine::world::WorldId target
		) {
			return editor.MoveInstanceToWorld(source, parent, target, NULL_ENTITY);
		}

		static void StopWorld(Editor &editor, engine::world::WorldId world) {
			editor.EndRun(world);
		}

		static void OpenRuntimeOnlyScript(Editor &editor, engine::world::WorldId world, bool hasPath = true) {
			Entity script;
			editor.Universe->Enter(world, [&](Store &store) {
				script = store.CreateInstance(engine::script::ScriptClass(), "RuntimeOnly");
				if (hasPath) {
					const Name path("Scripts/runtime-only.luau");
					engine::script::SetSourcePath(store, script, path);
					if (store.Resource<engine::script::SourceCache>() == nullptr)
						store.SetResource(engine::script::SourceCache{});
					if (store.Resource<engine::script::SourceCache>()->Find(path) == nullptr)
						store.ResourceMutable<engine::script::SourceCache>()->Set(path, "");
				}
			});
			editor.OpenScriptTab(world, script);
			editor.Scripts.back().Text = "unsaved source";
			editor.Scripts.back().Modified = true;
		}

		static void OpenMoveScript(Editor &editor, engine::world::WorldId world, Entity instance) {
			editor.OpenScriptTab(world, instance);
			editor.Scripts.back().Text = "edited javascript";
			editor.Scripts.back().Modified = true;
		}

		static bool DuplicateScriptEditsIntact(const Editor &editor) {
			return editor.Scripts.size() == 2 && editor.Scripts[0].Modified &&
				   editor.Scripts[0].Text == "edited javascript" && editor.Scripts[1].Modified &&
				   editor.Scripts[1].Text == "edited shader";
		}

		static bool TwoScriptEditsDirty(const Editor &editor) {
			return editor.Scripts.size() == 2 && editor.Scripts[0].Modified && editor.Scripts[1].Modified;
		}

		static bool MoveScriptEditIntact(const Editor &editor) {
			return editor.Scripts.size() == 1 && editor.Scripts.front().Modified &&
				   editor.Scripts.front().Text == "edited javascript";
		}

		static Entity LastMoveScriptInstance(const Editor &editor) {
			return editor.Scripts.back().Instance;
		}

		static void SetLastMoveScriptText(Editor &editor, std::string text) {
			editor.Scripts.back().Text = std::move(text);
		}

		static bool ScriptDetached(const Editor &editor) {
			return !editor.Scripts.empty() && editor.Scripts.back().Instance == NULL_ENTITY &&
				   editor.Scripts.back().Modified && editor.Scripts.back().Text == "unsaved source";
		}

		static bool SaveFirstScript(Editor &editor) {
			return editor.SaveScriptTab(editor.Scripts.front());
		}

		static OpenScript &FirstScript(Editor &editor) {
			return editor.Scripts.front();
		}

		static void MarkGameClean(Editor &editor) {
			editor.Modified = false;
		}

		static bool StartFactory(Editor &editor) {
			return editor.StartDataFactoryHost();
		}

		static engine::world::DataFactorySession &FactorySession(Editor &editor) {
			return *editor.FactoryHost->Session();
		}

		static WorldId FirstScriptWorld(const Editor &editor) {
			return editor.Scripts.front().World;
		}

		static void CloseFirstScript(Editor &editor) {
			editor.CloseScriptTab(0);
		}

		static bool ScriptWindowIdsDistinct(const Editor &editor) {
			return editor.Scripts.size() == 2 &&
				   (editor.Scripts[0].WindowWorld != editor.Scripts[1].WindowWorld ||
					editor.Scripts[0].WindowInstance != editor.Scripts[1].WindowInstance);
		}

		static void InstallFactoryTools(Editor &editor, engine::control::Surface &surface) {
			editor.FactoryHost->InstallTools({.Surface = surface});
		}

		static void AddPinnedViewport(Editor &editor, engine::world::WorldId world) {
			const size_t index = editor.AddExtraViewport();
			editor.Extras[index - 1].World = world;
		}

		static engine::world::WorldId PinnedWorld(const Editor &editor, size_t index) {
			return editor.Extras[index].World;
		}

		static void RemoveWorld(Editor &editor, engine::world::WorldId world) {
			editor.RemoveWorld(world);
		}

		static void DeleteSelection(Editor &editor, WorldId world, Entity instance) {
			editor.SelectionWorld = world;
			editor.Selection = {instance};
			editor.DeleteSelection();
		}

		static uint64_t
		PreparedMove(Editor &editor, Store &store, WorldId world, Entity instance, Entity parent) {
			auto prepared = editor.Commands->PrepareReparent(
				world, instance, store.ParentOf(instance), parent, "callback reparent"
			);
			REQUIRE(store.SetParent(instance, parent));
			engine::core::HeapProfile::Scope scope("test.prepared-reparent-commit");
			const auto node = engine::core::HeapProfile::Current();
			const auto before = engine::core::HeapProfile::Node(node).TotalBlocks;
			editor.Commands->CommitReparent(std::move(prepared));
			return engine::core::HeapProfile::Node(node).TotalBlocks - before;
		}

		static uint64_t PreparedMoves(
			Editor &editor, Store &store, WorldId world, Entity first, Entity second, Entity parent
		) {
			auto one =
				editor.Commands->PrepareReparent(world, first, store.ParentOf(first), parent, "first move");
			auto two = editor.Commands->PrepareReparent(
				world, second, store.ParentOf(second), parent, "second move"
			);
			REQUIRE(store.SetParent(first, parent));
			REQUIRE(store.SetParent(second, parent));
			engine::core::HeapProfile::Scope scope("test.prepared-reparent-overlap");
			const auto node = engine::core::HeapProfile::Current();
			const auto before = engine::core::HeapProfile::Node(node).TotalBlocks;
			editor.Commands->CommitReparent(std::move(two));
			editor.Commands->CommitReparent(std::move(one));
			return engine::core::HeapProfile::Node(node).TotalBlocks - before;
		}

		static uint64_t PreparedMoveAroundDelete(
			Editor &editor, WorldId world, Entity instance, Entity parent, Entity doomed
		) {
			auto prepared = editor.Commands->PrepareReparent(
				world, instance, NULL_ENTITY, parent, "move after nested delete"
			);
			editor.DeleteInstances(world, {doomed});
			editor.Universe->Enter(world, [&](Store &store) { REQUIRE(store.SetParent(instance, parent)); });
			engine::core::HeapProfile::Scope scope("test.prepared-reparent-after-nested-batch");
			const auto node = engine::core::HeapProfile::Current();
			const auto before = engine::core::HeapProfile::Node(node).TotalBlocks;
			editor.Commands->CommitReparent(std::move(prepared));
			return engine::core::HeapProfile::Node(node).TotalBlocks - before;
		}

		static void DeleteSelection(Editor &editor, WorldId world, const std::vector<Entity> &instances) {
			editor.SelectionWorld = world;
			editor.Selection = instances;
			editor.DeleteSelection();
		}

		static void ApplySelectionTool(
			Editor &editor, WorldId world, const std::vector<Entity> &instances, const char *property
		) {
			editor.SelectionWorld = world;
			editor.Selection = instances;
			if (property == nullptr) {
				editor.ResetSelectionPivot();
			} else {
				editor.SetSelectionFlag(property, true, property);
			}
		}

		static void DrawScripts(Editor &editor) {
			editor.DrawScripts();
		}
		static void
		PrepareReplace(Editor &editor, std::string text, std::string find, std::string replacement) {
			editor.Scripts.front().Text = std::move(text);
			editor.Scripts.front().SourceBaseline = editor.Scripts.front().Text;
			editor.Scripts.front().SourceBaselineReadable = true;
			editor.Scripts.front().Modified = false;
			editor.ShowFind = true;
			editor.FindText = std::move(find);
			editor.ReplaceText = std::move(replacement);
		}
		static bool ScriptModified(const Editor &editor) {
			return editor.Scripts.front().Modified;
		}
		static void RebindScriptToNewEntity(Editor &editor) {
			auto &tab = editor.Scripts.front();
			editor.Universe->Enter(tab.World, [&](Store &store) {
				tab.Instance = store.CreateInstance(engine::script::ScriptClass(), "RuntimeOnly");
			});
		}

		static void ShowScriptTabs(Editor &editor) {
			editor.ShowScripts = true;
		}

		static void ReopenScript(Editor &editor, WorldId world, Entity instance) {
			editor.OpenScriptTab(world, instance);
			editor.Scripts.back().Text = "unsaved source";
			editor.Scripts.back().Modified = true;
		}

		static void UpdateCompletion(Editor &editor, OpenScript &tab, bool changed) {
			editor.UpdateScriptCompletion(tab, changed, false);
		}

		static bool CompletionOpen(const Editor &editor) {
			return editor.ScriptPopupOpen;
		}

		static bool CompletionContains(const Editor &editor, std::string_view value) {
			return std::any_of(
				editor.ScriptCompletions.begin(), editor.ScriptCompletions.end(), [&](const auto &entry) {
					return entry.Text == value;
				}
			);
		}

		static void SeedCompletionOwner(Editor &editor, size_t owner) {
			for (size_t index = 0; index < editor.Scripts.size(); ++index)
				editor.Scripts[index].Instance = Entity(index + 1);
			editor.ScriptPopupWorld = editor.Scripts[owner].World;
			editor.ScriptPopupInstance = editor.Scripts[owner].Instance;
			editor.ScriptPopupOpen = true;
			editor.ScriptHoverWorld = editor.Scripts[owner].World;
			editor.ScriptHoverInstance = editor.Scripts[owner].Instance;
			editor.ScriptHoverWord = "cached";
		}

		static void DrawScriptHover(Editor &editor, OpenScript &tab, ImVec2 origin) {
			editor.DrawScriptHover(tab, origin, true, 0);
		}

		static const std::string &ScriptHoverWord(const Editor &editor) {
			return editor.ScriptHoverWord;
		}

		static const std::string &ScriptHoverText(const Editor &editor) {
			return editor.ScriptHoverText;
		}

		static bool HasUnsavedScript(const Editor &editor) {
			return editor.Scripts.size() == 1 && editor.Scripts.front().Modified &&
				   editor.Scripts.front().Text == "unsaved source";
		}

		static Entity FirstScriptInstance(const Editor &editor) {
			return editor.Scripts.empty() ? NULL_ENTITY : editor.Scripts.front().Instance;
		}

		static void OpenTab(Editor &editor, engine::world::WorldId world, Entity instance) {
			editor.OpenScriptTab(world, instance);
		}

		static void CloseTab(Editor &editor, size_t index) {
			editor.CloseScriptTab(index);
		}

		static Entity ScriptAt(const Editor &editor, size_t index) {
			return editor.Scripts.at(index).Instance;
		}

		static bool UnsavedAt(const Editor &editor, size_t index) {
			return editor.Scripts.at(index).Modified && editor.Scripts.at(index).Text == "unsaved source";
		}

		static void ClearHistoryAndTrack(Editor &editor, engine::world::WorldId world, Entity instance) {
			editor.Commands->Clear();
			editor.Commands->Track(world, instance);
		}

		static void RebindTabs(Editor &editor) {
			editor.RebindScriptTabs();
		}

		static void MarkFirstScriptClean(Editor &editor) {
			editor.Scripts.front().Modified = false;
		}

		static void MarkFirstScriptDirty(Editor &editor) {
			editor.Scripts.front().Modified = true;
		}

		static size_t ScriptCount(const Editor &editor) {
			return editor.Scripts.size();
		}

		static void PrepareCommands(Editor &editor) {
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
		}

		static void RecordCreate(Editor &editor, engine::world::WorldId world, Entity root, Entity tracked) {
			editor.Universe->Enter(world, [&](Store &store) {
				if (tracked != NULL_ENTITY) editor.Commands->Track(world, tracked);
				editor.Commands->RecordCreate(store, world, root, "Create instance");
			});
		}

		static void RecordCreateInStore(Editor &editor, Store &store, WorldId world, Entity root) {
			editor.Commands->RecordCreate(store, world, root, "Create instance");
		}

		static void UndoEdit(Editor &editor) {
			editor.UndoEdit();
		}

		static void RedoEdit(Editor &editor) {
			editor.RedoEdit();
		}

		static void WatchRedo(Editor &editor, std::function<void()> callback) {
			CommandLog::Watcher watcher;
			watcher.Redone = [callback = std::move(callback)](std::string_view) { callback(); };
			editor.Commands->Watch(std::move(watcher));
		}

		static void WatchDeleteHistory(
			Editor &editor,
			size_t &commits,
			size_t &commands,
			size_t &starts,
			size_t &finishes,
			bool &inside,
			std::function<void()> onCommit = {}
		) {
			CommandLog::Watcher watcher;
			watcher.Committed = [&,
								 onCommit = std::move(onCommit)](uint64_t, std::span<const Command> batch) {
				++commits;
				commands += batch.size();
				inside = editor.Universe->IsEntering();
				if (onCommit) onCommit();
			};
			watcher.RecordingStarted = [&](const Recording &) { ++starts; };
			watcher.RecordingFinished = [&](const Recording &, FinishOperation) { ++finishes; };
			editor.Commands->Watch(std::move(watcher));
		}

		static bool RecordingActive(const Editor &editor, std::string_view id) {
			return editor.Commands->IsRecordingInProgress(id);
		}

		static void ClearHistoryWatch(Editor &editor) {
			editor.Commands->Watch({});
		}

		static void WatchCommits(Editor &editor, std::function<void(std::span<const Command>)> callback) {
			CommandLog::Watcher watcher;
			watcher.Committed = [callback =
									 std::move(callback)](uint64_t, std::span<const Command> commands) {
				callback(commands);
			};
			editor.Commands->Watch(std::move(watcher));
		}

		static std::vector<EditRecord> Describe(Editor &editor, std::span<const Command> commands) {
			return DescribeEdits(*editor.Commands, *editor.Universe, commands);
		}

		static size_t Apply(Editor &editor, std::span<const EditRecord> records) {
			return ApplyEdits(*editor.Commands, *editor.Universe, records);
		}

		static void ResetHistory(Editor &editor) {
			editor.Commands->ResetWaypoints();
		}

		static void ClearHistory(Editor &editor) {
			editor.Commands->Clear();
		}

		static void ForgetHistoryWorld(Editor &editor, WorldId world) {
			editor.Commands->Forget(world);
		}

		static void SetHistoryEnabled(Editor &editor, bool enabled) {
			editor.Commands->SetEnabled(enabled);
		}

		static bool HistoryEnabled(const Editor &editor) {
			return editor.Commands->Enabled();
		}

		static void WatchFinish(Editor &editor, std::function<void()> callback) {
			CommandLog::Watcher watcher;
			watcher.RecordingFinished = [callback = std::move(callback)](const Recording &, FinishOperation) {
				callback();
			};
			editor.Commands->Watch(std::move(watcher));
		}

		static bool CancelEditorRecording(Editor &editor, std::string_view id) {
			return editor.FinishRecording(id, FinishOperation::Cancel);
		}

		static bool FinishEditorRecording(Editor &editor, std::string_view id, FinishOperation operation) {
			return editor.FinishRecording(id, operation);
		}

		static const engine::world::Universe *UniverseAddress(const Editor &editor) {
			return editor.Universe.get();
		}

		static bool MainViewportShowsFirstWorld(const Editor &editor) {
			return !editor.Universe->Worlds().empty() && editor.Active == editor.Universe->Worlds().front();
		}

		static void PrepareUndoHistory(Editor &editor) {
			engine::scene::RegisterSceneClasses();
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			const auto world = editor.Universe->Worlds().front();
			editor.Universe->Enter(world, [&](Store &store) {
				const auto workspace = engine::scene::InstallServices(store);
				const auto part = store.CreateInstance(engine::scene::PartClass(), "Undoable");
				store.SetParent(part, workspace);
				editor.Commands->RecordCreate(store, world, part, "Insert");
			});
		}

		static bool CanUndo(const Editor &editor) {
			return editor.Commands->CanUndo();
		}

		static size_t HistoryDepth(const Editor &editor) {
			return editor.Commands->Depth();
		}

		static void RejectWorldRename(Editor &editor) {
			editor.Commands->SetWorldRenameCoordinator([](WorldId, Name, Name) { return false; });
		}

		static bool RenameTrackedWorld(Editor &editor, WorldId world, Name name) {
			return editor.Commands->RenameWorld(world, name);
		}

		static bool CanRedo(const Editor &editor) {
			return editor.Commands->CanRedo();
		}

		static bool Undo(Editor &editor) {
			return editor.Commands->Undo();
		}

		static bool Redo(Editor &editor) {
			return editor.Commands->Redo();
		}

		static std::optional<std::string> BeginRecording(Editor &editor) {
			return editor.Commands->TryBeginRecording("open edit");
		}

		static bool CancelRecording(Editor &editor, std::string_view id) {
			return editor.Commands->FinishRecording(id, FinishOperation::Cancel);
		}

		static void RecordWorldPart(Editor &editor, engine::world::WorldId world, const char *description) {
			editor.Universe->Enter(world, [&](Store &store) {
				const auto workspace = engine::scene::InstallServices(store);
				const auto part = store.CreateInstance(engine::scene::PartClass(), description);
				store.SetParent(part, workspace);
				editor.Commands->RecordCreate(store, world, part, description);
			});
		}

		static std::string_view NextUndo(const Editor &editor) {
			return editor.Commands->NextUndo();
		}

		static std::string_view NextRedo(const Editor &editor) {
			return editor.Commands->NextRedo();
		}

		static EditId Track(Editor &editor, engine::world::WorldId world, Entity instance) {
			return editor.Commands->Track(world, instance);
		}

		static Entity Resolve(const Editor &editor, EditId id) {
			return editor.Commands->Resolve(id);
		}

		static void HideOutput(Editor &editor) {
			editor.ShowOutput = false;
			editor.ShowWarnings = false;
		}

		static bool OutputVisible(const Editor &editor) {
			return editor.ShowOutput;
		}

		static bool OutputWillFocus(const Editor &editor) {
			return editor.FocusOutput > 0 && editor.ShowWarnings;
		}

		static void SetActiveWorld(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
		}

		static void AskForFrameGraph(Editor &editor) {
			editor.Settings.ShowFrameGraph = true;
		}
		static void RestoreOpenPanels(Editor &editor) {
			editor.RestoreOpenPanels();
		}
		static void SaveOpenPanels(Editor &editor) {
			editor.SaveOpenPanels();
		}
		static bool &FrameGraphOpen(Editor &editor) {
			return editor.ShowFrameGraph;
		}

		static void SelectWorldWorkspace(Editor &editor, engine::world::WorldId world) {
			editor.SelectionWorld = world;
			editor.Universe->Enter(world, [&](Store &store) {
				editor.Selection = {engine::scene::WorkspaceOf(store)};
			});
		}

		static bool HasWorldSelection(const Editor &editor, engine::world::WorldId world) {
			return editor.SelectionWorld == world && editor.Selection.size() == 1 &&
				   editor.Selection.front() != NULL_ENTITY;
		}

		static void SelectRoot(Editor &editor, engine::world::WorldId world, bool universe) {
			editor.Selection.clear();
			editor.SelectionWorld = world;
			editor.UniverseSelected = universe;
			editor.SelectedWorldRow = universe ? engine::world::WorldId{} : world;
		}

		static bool HasRootSelection(const Editor &editor) {
			return editor.UniverseSelected || editor.SelectedWorldRow.IsValid();
		}

		static engine::world::WorldId SelectionWorld(const Editor &editor) {
			return editor.SelectionWorld;
		}

		static void QueueWorldActivation(Editor &editor, engine::world::WorldId world) {
			editor.PendingActivate = world;
			editor.PendingRuns.push_back({world, RunMode::Edit, false});
			editor.PendingDuplicateWorld = world;
			editor.PendingTeleport = world;
			editor.PendingWorldState = world;
			editor.PendingRenameWorld = world;
			editor.PendingRenameTo = "stale";
			editor.RenamingWorld = world;
		}

		static bool HasQueuedWorldAction(const Editor &editor) {
			return editor.PendingActivate.IsValid() || !editor.PendingRuns.empty() ||
				   editor.PendingDuplicateWorld.IsValid() || editor.PendingTeleport.IsValid() ||
				   editor.PendingWorldState.IsValid() || editor.PendingRenameWorld.IsValid() ||
				   editor.RenamingWorld.IsValid() || !editor.PendingRenameTo.empty();
		}

		static void ApplyWorldActions(Editor &editor) {
			editor.ApplyPendingWorldActions();
		}

		static void LoadStudioPlugins(Editor &editor) {
			editor.LoadPlugins();
		}

		static void PumpStudioPlugins(Editor &editor) {
			editor.PumpPlugins(0.016f);
		}

		static void ClearFirstScriptRecovery(Editor &editor) {
			editor.Scripts.front().RecoveryId = {};
		}

		static bool FirstScriptHasRecovery(const Editor &editor) {
			return static_cast<bool>(editor.Scripts.front().RecoveryId);
		}

		static bool HasStudioPlugins(const Editor &editor) {
			return !editor.Plugins.empty();
		}

		static bool RunCommand(Editor &editor) {
			return editor.RunCommand("local value = 1");
		}

		static engine::world::WorldId CommandWorld(const Editor &editor) {
			return editor.CommandWorld;
		}

		static bool StartServer(Editor &editor, engine::world::WorldId world) {
			return editor.BeginRun(world, RunMode::Server);
		}

		static const void *ServerRuntime(const Editor &editor, engine::world::WorldId world) {
			const auto *run = editor.RunOf(world);
			return run == nullptr ? nullptr : run->Runtime.get();
		}

		static const void *PlaytestPlugins(const Editor &editor, engine::world::WorldId world) {
			for (const auto &set : editor.PlaytestPluginSets) {
				if (set->World == world) return set.get();
			}
			return nullptr;
		}

		static uint64_t PresentationSession(const Editor &editor) {
			return editor.Universe->LocalPresentationDirectory().Session;
		}

		// Frames the world's contents and returns where the main viewport then stands.
		static engine::core::CFrame Framed(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
			REQUIRE(editor.FrameWorldContents(world));
			return editor.CameraFrame;
		}

		static void PrepareOldViewportState(Editor &editor) {
			const auto world = editor.Universe->Worlds().front();
			editor.AddExtraViewport();
			editor.Extras.front().World = world;
			editor.Extras.front().Follow = Entity{42};
			editor.FollowCamera = Entity{43};
			editor.PendingFrame.push_back(world);
			editor.PendingPick.Wanted = true;
			editor.PendingGuiEdit.Wanted = true;
			editor.GuiDragging.World = world;
			editor.Overlays.front().Presented = true;
			editor.Overlays.front().PresentedWorld = world;
			editor.GuiRouterWorlds.front() = world;
		}

		static bool OldViewportStateCleared(const Editor &editor) {
			return !editor.Extras.front().World.IsValid() && editor.Extras.front().Follow == NULL_ENTITY &&
				   editor.FollowCamera == NULL_ENTITY && editor.PendingFrame.empty() &&
				   !editor.PendingPick.Wanted && !editor.PendingGuiEdit.Wanted &&
				   !editor.GuiDragging.World.IsValid() && !editor.Overlays.front().Presented &&
				   !editor.GuiRouterWorlds.front().IsValid();
		}

		static bool IsRunning(const Editor &editor) {
			return editor.Running;
		}

		static void DrawViewMenu(Editor &editor) {
			editor.DrawTopbarMenu("View");
		}

		static void DrawDemosMenu(Editor &editor) {
			editor.DrawTopbarMenu("Demos");
		}

		static bool UiAuthoringOpen(const Editor &editor) {
			return editor.ShowUiAuthoring;
		}

		static bool ProceduralOpen(const Editor &editor) {
			return editor.ShowProcedural;
		}

		static void OpenExtraViewport(Editor &editor) {
			editor.AddExtraViewport();
		}

		static void AllocateExtraViewports(Editor &editor, size_t count) {
			editor.ResizeViewports(count);
		}

		static bool ExtraViewportOpen(const Editor &editor, size_t index = 0) {
			return editor.Extras[index].Open;
		}

		static void CloseExtraViewport(Editor &editor) {
			editor.Extras.front().Open = false;
		}

		static void InvalidateClientViewport(Editor &editor) {
			const engine::world::WorldId replica{7};
			editor.Extras.front().World = replica;
			editor.CloseClientViewports(replica);
		}

		static void Draw(Editor &editor, BuiltinStudioTool tool) {
			editor.DrawingBuiltinTool = tool;
			editor.DrawHomeTools();
		}

		static void PrepareTransport(Editor &editor) {
			editor.Universe = std::make_unique<engine::world::Universe>();
			editor.Active = editor.Universe->Create({.Name = Name("toolbar-transport-test")});
		}

		static void SetTransportRunning(Editor &editor, bool paused) {
			editor.Runs.clear();
			editor.Runs.emplace_back();
			editor.Runs.back().World = editor.Active;
			editor.Runs.back().Mode = RunMode::Server;
			editor.Runs.back().Paused = paused;
		}

		static void FinishTransport(Editor &editor) {
			editor.Runs.clear();
		}

		static void DrawTransport(Editor &editor, BuiltinStudioTool tool) {
			editor.DrawingBuiltinTool = tool;
			editor.DrawTransportTools();
		}

		static bool IsInactive(const Editor &editor) {
			return editor.CurrentTool == Editor::ToolMode::None;
		}

		static bool IsSelect(const Editor &editor) {
			return editor.CurrentTool == Editor::ToolMode::Select;
		}

		static void SetSelected(Editor &editor, engine::ecs::Entity instance) {
			editor.Selection = {instance};
		}

		static bool HasSelection(const Editor &editor) {
			return !editor.Selection.empty();
		}

		static void AddPlugin(Editor &editor, LoadedCppPlugin &plugin) {
			editor.Plugins.push_back(&plugin);
			editor.ToolbarLayoutDirty = true;
		}

		static void DrawPluginToolbar(Editor &editor) {
			editor.DrawPluginToolbar();
		}

		static void PumpInput(Editor &editor) {
			editor.PumpEvents();
		}

		static void FinishInputFrame(Editor &editor) {
			editor.FinishControlAutomationFrame();
		}

		static bool HasPendingControlClick(const Editor &editor) {
			return editor.PendingControlClick.has_value();
		}
	};
}

namespace {
	struct TemporaryConfig {
		std::filesystem::path Root;

		TemporaryConfig() {
			const auto base = std::filesystem::temp_directory_path();
			for (size_t index = 0;; ++index) {
				Root = base / ("studio-recent-menu-" + std::to_string(SDL_GetTicksNS()) + "-" +
							   std::to_string(index));
				if (std::filesystem::create_directory(Root)) break;
			}
			studio::SetConfigRoot(Root);
		}

		~TemporaryConfig() {
			std::error_code error;
			std::filesystem::remove_all(Root, error);
		}
	};

	class Context {
	  public:
		Context() {
			IMGUI_CHECKVERSION();
			Handle = ImGui::CreateContext();
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2(1280.0f, 720.0f);
			io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}

		~Context() {
			ImGui::DestroyContext(Handle);
		}

		Context(const Context &) = delete;
		Context &operator=(const Context &) = delete;

	  private:
		ImGuiContext *Handle = nullptr;
	};

	ImVec2 DrawTool(studio::Editor &editor, studio::BuiltinStudioTool tool, ImVec2 mouse, bool down) {
		ImGuiIO &io = ImGui::GetIO();
		io.AddMousePosEvent(mouse.x, mouse.y);
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
		ImGui::NewFrame();
		ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(600.0f, 120.0f), ImGuiCond_Always);
		ImGui::Begin("Tools test");
		studio::ToolsProbe::Draw(editor, tool);
		const ImVec2 minimum = ImGui::GetItemRectMin();
		const ImVec2 maximum = ImGui::GetItemRectMax();
		ImGui::End();
		ImGui::Render();
		return ImVec2((minimum.x + maximum.x) * 0.5f, (minimum.y + maximum.y) * 0.5f);
	}

	void ClickTool(studio::Editor &editor, studio::BuiltinStudioTool tool) {
		const ImVec2 point = DrawTool(editor, tool, ImVec2(-1.0f, -1.0f), false);
		DrawTool(editor, tool, point, false);
		DrawTool(editor, tool, point, true);
		DrawTool(editor, tool, point, false);
	}

	void DrawPluginToolbar(studio::Editor &editor, ImVec2 mouse, bool down) {
		ImGuiIO &io = ImGui::GetIO();
		io.AddMousePosEvent(mouse.x, mouse.y);
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
		ImGui::NewFrame();
		ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(600.0f, 140.0f), ImGuiCond_Always);
		ImGui::Begin("Plugin toolbar callback test");
		studio::ToolsProbe::DrawPluginToolbar(editor);
		ImGui::End();
		ImGui::Render();
	}

	// A part at a place, one stud on a side.
	Entity Place(Store &store, const char *name, float z) {
		const Entity part = store.CreateInstance(engine::scene::PartClass(), name);
		REQUIRE(part != NULL_ENTITY);

		Transform placed;
		placed.Frame = engine::core::CFrame(Vector3{0.0f, 0.0f, z});
		store.Set<Transform>(part, placed);

		Bounds box;
		box.HalfExtent = Vector3{0.5f, 0.5f, 0.5f};
		store.Set<Bounds>(part, box);
		return part;
	}

	// The pick, as `Editor::PickInViewport` builds it: every drawable that is
	// not locked, in a grid, hit by one ray.
	//
	// **A copy of the rule rather than a call into the editor**, because the
	// editor's own function needs a window, a projection and a universe. What is
	// under test is the rule, and a copy that drifted from the original would
	// fail this case the moment it did - the exclusion is one `if`.
	Entity PickThrough(Store &store, const Ray &ray) {
		std::vector<engine::spatial::Proxy> proxies;

		store.Each<Transform, Bounds>([&](Entity entity, const Transform &transform, const Bounds &bounds) {
			if (const auto *visual = store.Get<Visual>(entity); visual != nullptr && visual->Locked) {
				return;
			}

			engine::spatial::Proxy proxy;
			proxy.Id = entity.Id;
			proxy.Bounds = OrientedBoxBounds(transform.Frame, bounds.HalfExtent);
			proxy.Layers = engine::spatial::LayerMask::All();
			proxies.push_back(proxy);
		});

		if (proxies.empty()) {
			return NULL_ENTITY;
		}

		engine::spatial::HashGrid grid;
		grid.Rebuild(proxies);

		const std::optional<engine::core::RayHit> hit = engine::spatial::Raycast(grid, ray, 1000.0f);
		return hit.has_value() ? Entity(hit->Id) : NULL_ENTITY;
	}
}

TEST_CASE("the view menu and top bar list every panel and binding once", "[studio][tools][view_menu]") {
	SECTION("view menu shows and hides all panels") {
		Context context;
		studio::Editor editor;
		ImGui::GetIO().DisplaySize = ImVec2(1280.0f, 2400.0f);
		const auto draw = [&](ImVec2 mouse, bool down) {
			ImGuiIO &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(400.0f, 2300.0f), ImGuiCond_Always);
			ImGui::Begin("View menu test");
			studio::ToolsProbe::DrawViewMenu(editor);
			const ImVec2 min = ImGui::GetItemRectMin();
			const ImVec2 max = ImGui::GetItemRectMax();
			const ImVec2 reset((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
			ImGui::End();
			ImGui::Render();
			return reset;
		};
		const auto click = [&](int rowsAboveReset) {
			const ImVec2 reset = draw(ImVec2(-1.0f, -1.0f), false);
			const ImVec2 point(reset.x, reset.y - rowsAboveReset * ImGui::GetTextLineHeightWithSpacing());
			draw(point, false);
			draw(point, true);
			draw(point, false);
		};
		click(2);
		CHECK(studio::ToolsProbe::UiAuthoringOpen(editor));
		CHECK(studio::ToolsProbe::ProceduralOpen(editor));
		studio::ToolsProbe::AllocateExtraViewports(editor, 2);
		studio::ToolsProbe::OpenExtraViewport(editor);
		REQUIRE(studio::ToolsProbe::ExtraViewportOpen(editor));
		click(1);
		CHECK_FALSE(studio::ToolsProbe::UiAuthoringOpen(editor));
		CHECK_FALSE(studio::ToolsProbe::ProceduralOpen(editor));
		CHECK_FALSE(studio::ToolsProbe::ExtraViewportOpen(editor));
		click(1);
		click(2);
		CHECK(studio::ToolsProbe::ExtraViewportOpen(editor));
		CHECK_FALSE(studio::ToolsProbe::ExtraViewportOpen(editor, 1));
		click(1);
		studio::ToolsProbe::OpenExtraViewport(editor);
		studio::ToolsProbe::CloseExtraViewport(editor);
		click(2);
		CHECK_FALSE(studio::ToolsProbe::ExtraViewportOpen(editor));
		studio::ToolsProbe::OpenExtraViewport(editor);
		click(1);
		studio::ToolsProbe::InvalidateClientViewport(editor);
		click(2);
		CHECK_FALSE(studio::ToolsProbe::ExtraViewportOpen(editor));
	}

	SECTION("top bar rows come in bar order and name each binding once") {
		studio::Editor editor;
		const std::vector<studio::TopbarItem> rows = editor.TopbarItems();

		const auto menuIndex = [](std::string_view menu) {
			const auto found =
				std::find(std::begin(studio::TOPBAR_MENUS), std::end(studio::TOPBAR_MENUS), menu);
			return found - std::begin(studio::TOPBAR_MENUS);
		};
		std::set<std::pair<std::string, std::string>> bindable;
		ptrdiff_t previous = 0;
		for (const studio::TopbarItem &row : rows) {
			const ptrdiff_t index = menuIndex(row.Menu);
			REQUIRE(index < std::ssize(studio::TOPBAR_MENUS));
			CHECK(index >= previous);
			previous = index;
			const int kinds =
				(row.Toggle != nullptr) + row.Command.has_value() + bool(row.Run) + bool(row.Draw);
			CHECK(kinds == 1);
			if (!row.Draw) {
				CHECK(bindable.insert({row.Menu, row.Label}).second);
			}
		}

		const auto find = [&](std::string_view menu, std::string_view label) -> const studio::TopbarItem * {
			for (const studio::TopbarItem &row : rows) {
				if (row.Menu == menu && row.Label == label) return &row;
			}
			return nullptr;
		};
		REQUIRE(find("Profilers", "GPU FrameGraph") != nullptr);
		CHECK(std::string_view(find("Profilers", "GPU FrameGraph")->Section) == "Frame Graphs");
		for (const std::string_view graph : {"CPU Memory Graph", "GPU Memory Graph"}) {
			REQUIRE(find("Profilers", graph) != nullptr);
			CHECK(std::string_view(find("Profilers", graph)->Section) == "Frame Graphs");
			// Right below the two frame graphs.
			CHECK(find("Profilers", graph) - find("Profilers", "GPU FrameGraph") <= 2);
			CHECK(find("Profilers", graph) > find("Profilers", "GPU FrameGraph"));
		}
		REQUIRE(find("Profilers", "Updates") != nullptr);
		CHECK(std::string_view(find("Profilers", "Updates")->Section) == "Frame Graphs");
		CHECK(std::string_view(find("Profilers", "GPU Heap")->Section) == "Heaps");
		CHECK(std::string_view(find("Profilers", "Asset Profiler")->Section) == "Profilers");
		CHECK(find("View", "Explorer") == nullptr);
		CHECK(find("View", "Viewport") != nullptr);
		CHECK(std::string_view(find("Windows", "Debugger")->Section) == "Script");
		CHECK(find("Windows", "Preferences") != nullptr);
		CHECK(find("Plugins", "Plugin Widgets") != nullptr);
		CHECK(find("UI", "Plugin Widgets") == nullptr);

		// One dropdown's rows are that dropdown's rows and no others.
		const std::vector<studio::TopbarItem> window = editor.TopbarItems("Windows");
		CHECK(
			window.size() ==
			size_t(std::count_if(rows.begin(), rows.end(), [](const studio::TopbarItem &row) {
				return std::string_view(row.Menu) == "Windows";
			}))
		);

		// Every toggle or call row is a command, so it has a keybind row: by
		// its own id, or merged into the panel or view toggle holding its flag.
		const std::vector<studio::EditorCommand> commands = studio::ToolsProbe::ToggleCommands(editor);
		for (const studio::TopbarItem &row : rows) {
			if (row.Command || row.Draw) continue;
			const bool listed = std::any_of(commands.begin(), commands.end(), [&](const auto &command) {
				return command.Id == studio::CommandId(row.Menu, row.Label) ||
					   (row.Toggle != nullptr && command.Flag == row.Toggle);
			});
			INFO(row.Menu << " > " << row.Label);
			CHECK(listed);
		}

		// A greyed row refuses in the palette too, with its hint as the reason,
		// even where it merged into a panel toggle. Scripts is greyed until a
		// script is open, and the palette listed it as ready.
		const studio::OperatorTable operators;
		const auto commandFor = [&](const studio::TopbarItem &row) -> const studio::EditorCommand * {
			for (const studio::EditorCommand &command : commands) {
				if (command.Id == studio::CommandId(row.Menu, row.Label) ||
					(row.Toggle != nullptr && command.Flag == row.Toggle))
					return &command;
			}
			return nullptr;
		};
		for (const studio::TopbarItem &row : rows) {
			if (row.Command || row.Draw) continue;
			const studio::EditorCommand *command = commandFor(row);
			REQUIRE(command != nullptr);
			INFO(row.Menu << " > " << row.Label);
			CHECK(studio::CommandAvailability(*command, operators).Ready == row.Enabled);
		}
		const studio::TopbarItem *scripts = find("Windows", "Scripts");
		REQUIRE(scripts != nullptr);
		CHECK_FALSE(scripts->Enabled);
		const studio::EditorCommand *scriptsCommand = commandFor(*scripts);
		REQUIRE(scriptsCommand != nullptr);
		CHECK(scriptsCommand->Id == "panel.scripts");
		const studio::Availability refused = studio::CommandAvailability(*scriptsCommand, operators);
		CHECK(refused.Reason == "open a script from the Explorer first");
		CHECK_FALSE(studio::RunCommand(*scriptsCommand, operators));
	}
}

TEST_CASE(
	"plugin selection keeps the focused world and replaces the root selection", "[studio][tools][plugins]"
) {
	SECTION("plugin selection keeps the focused viewport world") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto mainWorld = editor.Universe->Worlds().front();
		const auto otherWorld = editor.Universe->Create({.Name = Name("plugin-selection-other")});
		studio::ToolsProbe::SetActiveWorld(editor, mainWorld);
		editor.Universe->Enter(otherWorld, [](Store &store) { engine::scene::InstallServices(store); });
		studio::ToolsProbe::SelectWorldWorkspace(editor, otherWorld);
		REQUIRE(studio::ToolsProbe::HasWorldSelection(editor, otherWorld));

		studio::LoadedPlugin plugin;
		std::unique_ptr<engine::script::HostSurface> surface;
		Entity workspace;
		editor.Universe->Enter(otherWorld, [&](Store &store) {
			workspace = engine::scene::WorkspaceOf(store);
			surface = studio::MakePluginSurface(editor, plugin, store);
		});
		const auto selection = engine::script::HostValue::List({engine::script::HostValue::Of(workspace)});
		engine::script::HostValue result;
		std::string failure;
		REQUIRE(surface->Call("Selection.Set", std::span(&selection, 1), result, failure));
		CHECK(studio::ToolsProbe::HasWorldSelection(editor, otherWorld));
		studio::ToolsProbe::SelectWorldWorkspace(editor, otherWorld);
		REQUIRE(surface->Call("Selection.Add", std::span(&selection, 1), result, failure));
		CHECK(studio::ToolsProbe::HasWorldSelection(editor, otherWorld));
	}

	SECTION("plugin selection add replaces root selection") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		studio::LoadedPlugin plugin;
		std::unique_ptr<engine::script::HostSurface> surface;
		Entity workspace;
		editor.Universe->Enter(world, [&](Store &store) {
			engine::scene::InstallServices(store);
			workspace = engine::scene::WorkspaceOf(store);
			surface = studio::MakePluginSurface(editor, plugin, store);
		});
		const auto selection = engine::script::HostValue::List({engine::script::HostValue::Of(workspace)});
		engine::script::HostValue result;
		std::string failure;
		for (bool universe : {true, false}) {
			studio::ToolsProbe::SelectRoot(editor, world, universe);
			REQUIRE(studio::ToolsProbe::HasRootSelection(editor));
			const auto empty = engine::script::HostValue::List({});
			REQUIRE(surface->Call("Selection.Add", std::span(&empty, 1), result, failure));
			CHECK(studio::ToolsProbe::HasRootSelection(editor));
			REQUIRE(surface->Call("Selection.Add", std::span(&selection, 1), result, failure));
			CHECK(studio::ToolsProbe::HasWorldSelection(editor, world));
			CHECK_FALSE(studio::ToolsProbe::HasRootSelection(editor));
		}
	}
}

TEST_CASE("removing or renaming a world touches only that world", "[studio][tools][world_rebuild]") {
	SECTION("rebuilding one world releases only its viewport captures") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		engine::gui::RegisterGuiClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto first = editor.Universe->Worlds().front();
		const auto second = editor.Universe->Create({.Name = Name("other")});
		studio::ToolsProbe::ConfigureWorldPanels(editor, first, second);
		editor.Universe->Enter(first, [](Store &store) { engine::scene::InstallServices(store); });
		SECTION("rename") {
			studio::ToolsProbe::PrepareUndoHistory(editor);
			studio::ToolsProbe::CaptureWorldInput(editor, 0, first);
			studio::ToolsProbe::CaptureWorldInput(editor, 1, second);
			studio::ToolsProbe::SelectWorldWorkspace(editor, first);
			studio::ToolsProbe::OpenRuntimeOnlyScript(editor, first);
			uint64_t identity = 0;
			editor.Universe->Enter(first, [&](Store &store) { identity = store.Identity(); });
			REQUIRE(studio::ToolsProbe::RenameWorld(editor, first));
			CHECK(editor.Universe->NameOf(first) == Name("renamed"));
			editor.Universe->Enter(first, [&](Store &store) { CHECK(store.Identity() == identity); });
			CHECK(studio::ToolsProbe::HasWorldSelection(editor, first));
			CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
			CHECK(studio::ToolsProbe::Pressed(editor, 0) != NULL_ENTITY);
			CHECK(studio::ToolsProbe::Following(editor, 0));
			CHECK_FALSE(studio::ToolsProbe::WorldGesturesCleared(editor));
			CHECK(studio::ToolsProbe::ReleaseAdornment(editor, 0, first) == 1);
			return;
		}
		SECTION("stop") {
			REQUIRE(studio::ToolsProbe::BeginServer(editor));
			studio::ToolsProbe::CaptureWorldInput(editor, 0, first);
			studio::ToolsProbe::CaptureWorldInput(editor, 1, second);
			studio::ToolsProbe::OpenRuntimeOnlyScript(editor, first);
			studio::ToolsProbe::StopWorld(editor, first);
			CHECK(studio::ToolsProbe::ScriptDetached(editor));
		}
		SECTION("remove") {
			studio::ToolsProbe::CaptureWorldInput(editor, 0, first);
			studio::ToolsProbe::CaptureWorldInput(editor, 1, second);
			studio::ToolsProbe::AddPinnedViewport(editor, first);
			studio::ToolsProbe::RemoveWorld(editor, first);
			CHECK_FALSE(studio::ToolsProbe::PinnedWorld(editor, 1).IsValid());
			CHECK(studio::ToolsProbe::PinnedWorld(editor, 0) == second);
			CHECK(editor.Universe->Create({.Name = Name("reused")}) == first);
			CHECK_FALSE(studio::ToolsProbe::PinnedWorld(editor, 1).IsValid());
		}
		CHECK(studio::ToolsProbe::Pressed(editor, 0) == NULL_ENTITY);
		CHECK(studio::ToolsProbe::Pressed(editor, 1) != NULL_ENTITY);
		CHECK_FALSE(studio::ToolsProbe::Presented(editor, 0));
		CHECK(studio::ToolsProbe::Presented(editor, 1));
		CHECK_FALSE(studio::ToolsProbe::Following(editor, 0));
		CHECK(studio::ToolsProbe::Following(editor, 1));
		CHECK(studio::ToolsProbe::WorldGesturesCleared(editor));
		CHECK(studio::ToolsProbe::ReleaseAdornment(editor, 0, first) == 0);
		CHECK(studio::ToolsProbe::ReleaseAdornment(editor, 1, second) == 1);
	}

	SECTION("removing a world refuses to discard an unsaved script") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Create({.Name = Name("other")});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		studio::ToolsProbe::HideOutput(editor);
		studio::ToolsProbe::RemoveWorld(editor, world);
		REQUIRE(studio::ToolsProbe::HasUnsavedScene(editor));
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		CHECK(studio::ToolsProbe::OutputVisible(editor));
		CHECK(studio::ToolsProbe::OutputWillFocus(editor));
		REQUIRE(studio::ToolsProbe::SaveFirstScript(editor));
		studio::ToolsProbe::RemoveWorld(editor, world);
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScene(editor));
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScript(editor));
	}

	SECTION("renaming a world updates wormhole destination worlds and remains undoable") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto target = editor.Universe->Worlds().front();
		const auto other = editor.Universe->Create({.Name = Name("other")});
		studio::ToolsProbe::PrepareUndoHistory(editor);
		studio::ToolsProbe::RecordWorldPart(editor, target, "Before rename");
		Entity part = NULL_ENTITY;
		editor.Universe->Enter(other, [&](Store &store) {
			part = store.CreateInstance(engine::ecs::Classes::Find(Name("Wormhole")), "Mouth");
			engine::scene::Wormhole mouth;
			mouth.DestinationWorld = Name("unsaved-scene");
			store.Set(part, mouth);
		});
		const auto destination = [&]() {
			Name result;
			editor.Universe->Enter(other, [&](Store &store) {
				result = store.Get<engine::scene::Wormhole>(part)->DestinationWorld;
			});
			return result;
		};
		REQUIRE(studio::ToolsProbe::RenameWorld(editor, target));
		CHECK(editor.Universe->NameOf(target) == Name("renamed"));
		CHECK(destination() == Name("renamed"));
		REQUIRE(studio::ToolsProbe::Undo(editor));
		CHECK(editor.Universe->NameOf(target) == Name("unsaved-scene"));
		CHECK(destination() == Name("unsaved-scene"));
		CHECK(studio::ToolsProbe::NextUndo(editor) == "Before rename");
		REQUIRE(studio::ToolsProbe::Redo(editor));
		CHECK(editor.Universe->NameOf(target) == Name("renamed"));
		CHECK(destination() == Name("renamed"));
	}

	SECTION("renaming a world refuses an active edit recording") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::PrepareUndoHistory(editor);
		const auto recording = studio::ToolsProbe::BeginRecording(editor);
		REQUIRE(recording.has_value());
		CHECK_FALSE(studio::ToolsProbe::RenameWorld(editor, world));
		CHECK(studio::ToolsProbe::CancelRecording(editor, *recording));
		CHECK(editor.Universe->NameOf(world) == Name("unsaved-scene"));
		CHECK(studio::ToolsProbe::OutputWillFocus(editor));
	}

	SECTION("removing a world forgets only its undo and redo history") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto removed = editor.Universe->Worlds().front();
		const auto kept = editor.Universe->Create({.Name = Name("kept")});
		studio::ToolsProbe::PrepareUndoHistory(editor);
		studio::ToolsProbe::RecordWorldPart(editor, kept, "Kept one");
		studio::ToolsProbe::RecordWorldPart(editor, kept, "Kept two");
		studio::ToolsProbe::RecordWorldPart(editor, removed, "Removed");
		const auto oldId = studio::ToolsProbe::Track(editor, removed, Entity{12345});
		const auto keptId = studio::ToolsProbe::Track(editor, kept, Entity{67890});
		REQUIRE(studio::ToolsProbe::Undo(editor));
		REQUIRE(studio::ToolsProbe::Undo(editor));
		studio::ToolsProbe::RemoveWorld(editor, removed);
		REQUIRE(editor.Universe->Create({.Name = Name("reused")}) == removed);
		CHECK(studio::ToolsProbe::Resolve(editor, oldId) == NULL_ENTITY);
		CHECK(studio::ToolsProbe::Resolve(editor, keptId) == Entity{67890});
		CHECK(studio::ToolsProbe::Track(editor, removed, Entity{12345}) != oldId);
		CHECK(studio::ToolsProbe::NextUndo(editor) == "Kept one");
		CHECK(studio::ToolsProbe::NextRedo(editor) == "Kept two");
		REQUIRE(studio::ToolsProbe::Undo(editor));
		CHECK_FALSE(studio::ToolsProbe::CanUndo(editor));
	}

	SECTION("removing a non-active world clears its selection and queued activation") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto active = editor.Universe->Worlds().front();
		const auto removed = editor.Universe->Create({.Name = Name("removed")});
		studio::ToolsProbe::SetActiveWorld(editor, active);
		editor.Universe->Enter(removed, [](Store &store) { engine::scene::InstallServices(store); });
		studio::ToolsProbe::SelectWorldWorkspace(editor, removed);
		REQUIRE(studio::ToolsProbe::HasWorldSelection(editor, removed));
		studio::ToolsProbe::QueueWorldActivation(editor, removed);
		studio::ToolsProbe::RemoveWorld(editor, removed);
		CHECK(studio::ToolsProbe::SelectionWorld(editor) == active);
		CHECK_FALSE(studio::ToolsProbe::HasQueuedWorldAction(editor));
		REQUIRE(editor.Universe->Create({.Name = Name("reused")}) == removed);
		studio::ToolsProbe::ApplyWorldActions(editor);
		CHECK(studio::ToolsProbe::SelectionWorld(editor) == active);
	}

	SECTION("removing a running world is refused") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Create({.Name = Name("other")});
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		studio::ToolsProbe::HideOutput(editor);
		CHECK_FALSE(studio::ToolsProbe::RenameWorld(editor, world));
		CHECK(editor.Universe->NameOf(world) == Name("unsaved-scene"));
		studio::ToolsProbe::RemoveWorld(editor, world);
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		CHECK(studio::ToolsProbe::OutputVisible(editor));
		CHECK(studio::ToolsProbe::OutputWillFocus(editor));
		studio::ToolsProbe::StopWorld(editor, world);
	}

	SECTION("removing a world waits for the current edit recording") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Create({.Name = Name("other")});
		studio::ToolsProbe::PrepareUndoHistory(editor);
		const auto recording = studio::ToolsProbe::BeginRecording(editor);
		REQUIRE(recording.has_value());
		studio::ToolsProbe::RemoveWorld(editor, world);
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		REQUIRE(studio::ToolsProbe::CancelRecording(editor, *recording));
		studio::ToolsProbe::RemoveWorld(editor, world);
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScene(editor));
	}

	SECTION("removing the active world rebinds its studio services") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto removed = editor.Universe->Worlds().front();
		const auto kept = editor.Universe->Create({.Name = Name("kept")});
		for (const auto world : {removed, kept}) {
			editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		}
		studio::ToolsProbe::SetActiveWorld(editor, removed);
		REQUIRE(studio::ToolsProbe::StartServer(editor, kept));
		studio::ToolsProbe::LoadStudioPlugins(editor);
		REQUIRE(studio::ToolsProbe::HasStudioPlugins(editor));
		const void *const runtime = studio::ToolsProbe::ServerRuntime(editor, kept);
		const void *const playtest = studio::ToolsProbe::PlaytestPlugins(editor, kept);
		REQUIRE(runtime != nullptr);
		REQUIRE(playtest != nullptr);
		REQUIRE(studio::ToolsProbe::RunCommand(editor));
		REQUIRE(studio::ToolsProbe::CommandWorld(editor) == removed);
		studio::ToolsProbe::SelectWorldWorkspace(editor, kept);
		REQUIRE(studio::ToolsProbe::HasWorldSelection(editor, kept));
		studio::ToolsProbe::RemoveWorld(editor, removed);
		CHECK(studio::ToolsProbe::HasStudioPlugins(editor));
		CHECK(studio::ToolsProbe::ServerRuntime(editor, kept) == runtime);
		CHECK(studio::ToolsProbe::PlaytestPlugins(editor, kept) == playtest);
		CHECK(studio::ToolsProbe::HasWorldSelection(editor, kept));
		CHECK_FALSE(studio::ToolsProbe::CommandWorld(editor).IsValid());
		REQUIRE(studio::ToolsProbe::RunCommand(editor));
		CHECK(studio::ToolsProbe::CommandWorld(editor) == kept);
		studio::ToolsProbe::StopWorld(editor, kept);
		CHECK_FALSE(studio::ToolsProbe::CommandWorld(editor).IsValid());
	}
}

TEST_CASE("replacing the game asks before discarding unsaved work", "[studio][tools][unsaved]") {
	SECTION("new game asks before discarding unsaved work") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawMenuBar(editor);
			studio::ToolsProbe::DrawDialogs(editor);
			ImGui::Render();
		};
		const ImVec2 file(15.0f, 10.0f);
		frame(file, false);
		frame(file, true);
		frame(file, false);
		ImGuiWindow *fileMenu = ImGui::FindWindowByName("File###Menu_00");
		REQUIRE(fileMenu != nullptr);
		const ImVec2 item(
			fileMenu->Pos.x + 30.0f,
			fileMenu->Pos.y + ImGui::GetStyle().WindowPadding.y + ImGui::GetTextLineHeightWithSpacing() * 0.5f
		);
		frame(item, false);
		frame(item, true);
		frame(item, false);
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
		frame(item, false);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
		frame(item, false);
		CHECK_FALSE(studio::ToolsProbe::PendingDiscard(editor));
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		studio::ToolsProbe::RequestNew(editor);
		frame(item, false);
		const ImGuiWindow *popup = ImGui::FindWindowByName("Unsaved Changes");
		REQUIRE(popup != nullptr);
		// Discard is the second button, after Save.
		const ImVec2 discard(
			popup->DC.CursorStartPos.x + ImGui::CalcTextSize("Save").x +
				ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x + 25.0f,
			popup->DC.CursorStartPos.y + ImGui::GetTextLineHeightWithSpacing() +
				ImGui::GetFrameHeight() * 0.5f
		);
		frame(discard, false);
		frame(discard, true);
		frame(discard, false);
		CHECK_FALSE(studio::ToolsProbe::PendingDiscard(editor));
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScene(editor));
	}

	SECTION("unsaved script buffers protect replacement and exit") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::ScriptOnlyDirty(editor);
		studio::ToolsProbe::SetRunning(editor, true);
		studio::ToolsProbe::RequestNew(editor);
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		studio::ToolsProbe::RequestExit(editor);
		CHECK(studio::ToolsProbe::IsRunning(editor));
		studio::ToolsProbe::SetRunning(editor, false);
		studio::ToolsProbe::Discard(editor);
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScene(editor));
	}

	SECTION("unsaved replacement retains its target and exit waits for discard") {
		Context context;
		TemporaryConfig config;
		const auto path = config.Root / "target.agame";
		engine::world::Universe source;
		source.Create({.Name = Name("target-scene")});
		std::string error;
		REQUIRE(engine::game::SaveGame(source, Name("Target"), path, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto *originalUniverse = studio::ToolsProbe::UniverseAddress(editor);
		studio::ToolsProbe::RequestOpen(editor, path);
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		CHECK(studio::ToolsProbe::PendingPath(editor) == path);
		studio::ToolsProbe::RequestExit(editor);
		CHECK(studio::ToolsProbe::PendingPath(editor) == path);
		studio::ToolsProbe::Discard(editor);
		CHECK(studio::ToolsProbe::GamePath(editor) == path);
		CHECK(studio::ToolsProbe::UniverseAddress(editor) == originalUniverse);
		CHECK(studio::ToolsProbe::PresentationSession(editor) == 1);
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScene(editor));
		studio::ToolsProbe::ScriptOnlyDirty(editor);
		studio::ToolsProbe::SetRunning(editor, true);
		studio::ToolsProbe::RequestExit(editor);
		CHECK(studio::ToolsProbe::IsRunning(editor));
		ImGui::NewFrame();
		studio::ToolsProbe::DrawDialogs(editor);
		ImGui::Render();
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		studio::ToolsProbe::Discard(editor);
		CHECK_FALSE(studio::ToolsProbe::IsRunning(editor));
	}

	SECTION("unsaved universe open keeps the permission step") {
		Context context;
		TemporaryConfig config;
		const auto path = config.Root / "target.auniverse";
		engine::world::Universe source;
		source.Create({.Name = Name("target-scene")});
		std::string error;
		REQUIRE(engine::game::SaveUniverse(source, Name("Target"), {}, path, {}, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::RequestOpen(editor, path);
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		CHECK_FALSE(studio::ToolsProbe::UniversePermissionPending(editor));
		studio::ToolsProbe::Discard(editor);
		CHECK(studio::ToolsProbe::UniversePermissionPending(editor));
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		studio::ToolsProbe::AcceptUniverse(editor);
		CHECK(studio::ToolsProbe::GamePath(editor) == path);
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScene(editor));
	}

	SECTION("a game whose cells are in bundles opens once they are in") {
		namespace game = engine::game;
		Context context;
		TemporaryConfig config;
		game::RegisterGameClasses();
		const auto paths = engine::assets::LocalPathsUnder(config.Root / "store");
		REQUIRE(engine::assets::EnsureLocalStore(paths));
		engine::world::Universe source;
		const auto town = source.Create({.Name = Name("Town")});
		(void)source.Enter(town, [](Store &store) {
			const Entity workspace = engine::scene::InstallServices(store);
			const bool on = true;
			REQUIRE(store.SetProperty(
				engine::scene::WorldStreamingServiceOf(store), Name("Enabled"), &on, sizeof(on)
			));
			const Entity house = store.CreateInstance(engine::scene::PartClass(), "House");
			REQUIRE(store.SetParent(house, workspace));
		});
		size_t cells = 0;
		std::string error;
		REQUIRE(studio::BakeStreamedWorlds(source, paths.Baked, cells, error));
		REQUIRE(cells == 1);
		const auto signing = engine::assets::SigningKey::FromSeed(std::vector<std::byte>(32, std::byte{7}));
		REQUIRE(cdn::PublishLocal(paths, *signing, 1).has_value());
		const auto path = config.Root / "town.auniverse";
		game::UniverseFileOptions options;
		options.BakedCells = paths.Baked;
		REQUIRE(game::SaveUniverse(source, Name("Game"), {}, path, options, error));

		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::SetModified(editor, false);
		studio::ContentSources &content = studio::ToolsProbe::Sources(editor);
		content.Sources = {
			{.Name = "here",
			 .Kind = engine::delivery::SourceKind::Directory,
			 .Location = paths.Processed.string(),
			 .Enabled = true,
			 .Role = engine::delivery::SourceRole::Read}
		};
		content.PublisherKey = signing->Public().ToHex();
		const auto open = [&](bool cancel) {
			studio::ToolsProbe::RequestOpen(editor, path);
			REQUIRE(studio::ToolsProbe::UniversePermissionPending(editor));
			studio::ToolsProbe::AcceptUniverse(editor);
			// Nothing is replaced while the window is up.
			REQUIRE(studio::ToolsProbe::WaitingForCells(editor));
			CHECK(studio::ToolsProbe::GamePath(editor) != path);
			if (cancel) studio::ToolsProbe::CancelCellWait(editor);
			for (int frame = 0; frame < 4'000 && studio::ToolsProbe::WaitingForCells(editor); frame++) {
				ImGui::NewFrame();
				studio::ToolsProbe::DrawDialogs(editor);
				ImGui::Render();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			REQUIRE_FALSE(studio::ToolsProbe::WaitingForCells(editor));
		};
		open(true);
		CHECK(studio::ToolsProbe::GamePath(editor) != path);
		open(false);
		CHECK(studio::ToolsProbe::GamePath(editor) == path);
		engine::world::Universe &opened = studio::ToolsProbe::Worlds(editor);
		bool here = false;
		(void)opened.Enter(opened.Find(Name("Town")), [&](Store &store) {
			here =
				store.FindFirstChild(engine::scene::WorkspaceOf(store), "House") != engine::ecs::NULL_ENTITY;
		});
		CHECK(here);
	}

	SECTION("new game palette and shortcut ask before replacing work") {
		Context context;
		TemporaryConfig config;
		studio::Editor palette;
		studio::ToolsProbe::PrepareUnsavedGame(palette);
		studio::ToolsProbe::RunNewOperator(palette);
		CHECK(studio::ToolsProbe::PendingDiscard(palette));
		CHECK(studio::ToolsProbe::HasUnsavedScene(palette));

		studio::Editor shortcut;
		studio::ToolsProbe::PrepareUnsavedGame(shortcut);
		const auto original = studio::Keybinds::Of(studio::Action::NewGame);
		studio::Keybinds::Set(studio::Action::NewGame, studio::Chord{ImGuiKey_F24});
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, true);
		ImGui::NewFrame();
		studio::ToolsProbe::DrawShortcuts(shortcut);
		ImGui::Render();
		studio::Keybinds::Set(studio::Action::NewGame, original);
		CHECK(studio::ToolsProbe::PendingDiscard(shortcut));
		CHECK(studio::ToolsProbe::HasUnsavedScene(shortcut));
	}

	SECTION("global shortcuts do not act behind universe permission modal") {
		Context context;
		TemporaryConfig config;
		const auto path = config.Root / "target.auniverse";
		engine::world::Universe source;
		source.Create({.Name = Name("target-scene")});
		std::string error;
		REQUIRE(engine::game::SaveUniverse(source, Name("Target"), {}, path, {}, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::SetModified(editor, false);
		studio::ToolsProbe::RequestOpen(editor, path);
		REQUIRE(studio::ToolsProbe::UniversePermissionPending(editor));
		studio::ToolsProbe::SetModified(editor, true);
		const auto original = studio::Keybinds::Of(studio::Action::NewGame);
		studio::Keybinds::Set(studio::Action::NewGame, studio::Chord{ImGuiKey_F24});
		ImGui::NewFrame();
		studio::ToolsProbe::DrawDialogs(editor);
		ImGui::Render();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, true);
		ImGui::NewFrame();
		studio::ToolsProbe::DrawDialogs(editor);
		studio::ToolsProbe::DrawShortcuts(editor);
		ImGui::Render();
		CHECK_FALSE(studio::ToolsProbe::PendingDiscard(editor));
		CHECK(studio::ToolsProbe::UniversePermissionPending(editor));
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, false);
		ImGui::NewFrame();
		studio::ToolsProbe::DrawDialogs(editor);
		ImGui::Render();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, true);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
		ImGui::NewFrame();
		const bool modalAtFrameStart = ImGui::GetTopMostPopupModal() != nullptr;
		studio::ToolsProbe::DrawDialogs(editor);
		studio::ToolsProbe::DrawShortcuts(editor, modalAtFrameStart);
		ImGui::Render();
		studio::Keybinds::Set(studio::Action::NewGame, original);
		CHECK_FALSE(studio::ToolsProbe::UniversePermissionPending(editor));
		CHECK_FALSE(studio::ToolsProbe::PendingDiscard(editor));
	}

	SECTION("missing replacement file keeps the unsaved game") {
		Context context;
		TemporaryConfig config;
		const auto path = config.Root / "missing.agame";
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::RequestOpen(editor, path);
		REQUIRE(studio::ToolsProbe::PendingDiscard(editor));
		studio::ToolsProbe::Discard(editor);
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		CHECK(studio::ToolsProbe::GameModified(editor));
	}

	SECTION("malformed replacement preserves unsaved world and script") {
		Context context;
		TemporaryConfig config;
		const auto path = config.Root / "broken.agame";
		std::ofstream(
			path
		) << R"(<Game format="1" name="Broken"><World name="Bad"><Item class="NoSuchClassExists" /></World></Game>)";
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::AddUnsavedScript(editor);
		studio::ToolsProbe::PrepareOldViewportState(editor);
		const auto *universe = studio::ToolsProbe::UniverseAddress(editor);
		studio::ToolsProbe::RequestOpen(editor, path);
		REQUIRE(studio::ToolsProbe::PendingDiscard(editor));
		studio::ToolsProbe::Discard(editor);
		CHECK(studio::ToolsProbe::UniverseAddress(editor) == universe);
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		CHECK(studio::ToolsProbe::GameModified(editor));
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
		CHECK_FALSE(studio::ToolsProbe::OldViewportStateCleared(editor));
	}

	SECTION("opening a game clears old viewport world handles") {
		Context context;
		TemporaryConfig config;
		const auto path = config.Root / "replacement.agame";
		engine::world::Universe source;
		source.Create({.Name = Name("replacement")});
		std::string error;
		REQUIRE(engine::game::SaveGame(source, Name("Replacement"), path, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareOldViewportState(editor);
		const auto oldWorld = studio::ToolsProbe::UniverseAddress(editor)->Worlds().front();
		studio::ToolsProbe::RequestOpen(editor, path);
		studio::ToolsProbe::Discard(editor);
		CHECK(studio::ToolsProbe::GamePath(editor) == path);
		CHECK(studio::ToolsProbe::UniverseAddress(editor)->Worlds().front() == oldWorld);
		CHECK(studio::ToolsProbe::MainViewportShowsFirstWorld(editor));
		CHECK(studio::ToolsProbe::ExtraViewportOpen(editor));
		CHECK(studio::ToolsProbe::OldViewportStateCleared(editor));
	}

	SECTION("new game clears undo and redo from the old world") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareUndoHistory(editor);
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		SECTION("undo history") {}
		SECTION("redo history") {
			REQUIRE(studio::ToolsProbe::Undo(editor));
			REQUIRE(studio::ToolsProbe::CanRedo(editor));
		}
		studio::ToolsProbe::RequestNew(editor);
		REQUIRE(studio::ToolsProbe::PendingDiscard(editor));
		studio::ToolsProbe::Discard(editor);
		CHECK_FALSE(studio::ToolsProbe::CanUndo(editor));
		CHECK_FALSE(studio::ToolsProbe::CanRedo(editor));
	}
}

TEST_CASE(
	"factory swaps keep history and dirty tabs bound to their original world",
	"[studio][tools][factory-history][factory][scripts]"
) {
	SECTION("factory replacement keeps undo bound to its original world") {
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<engine::world::Universe>();
		REQUIRE(studio::ToolsProbe::StartFactory(editor));
		studio::ToolsProbe::PrepareCommands(editor);
		auto &session = studio::ToolsProbe::FactorySession(editor);
		engine::world::DataFactoryWorldRequest create{
			.InstanceId = "factory-history", .Seed = 41, .TickRate = 60.0, .OperationId = "history-create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == engine::world::DataFactoryStatus::Ok);
		const auto hole = editor.Universe->Create({.Name = Name("history-hole")});
		const auto original = editor.Universe->Create({.Name = Name("history-original")});
		const auto other = editor.Universe->Create({.Name = Name("history-other")});
		REQUIRE(editor.Universe->Destroy(hole) == engine::world::WorldStatus::Ok);
		Entity first = NULL_ENTITY;
		Entity second = NULL_ENTITY;
		editor.Universe->Enter(original, [&](Store &store) {
			first = store.CreateInstance(engine::scene::PartClass(), "original part");
		});
		editor.Universe->Enter(other, [&](Store &store) {
			second = store.CreateInstance(engine::scene::PartClass(), "other part");
		});
		REQUIRE(first == second);
		studio::ToolsProbe::RecordCreate(editor, original, first, NULL_ENTITY);
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		auto reset = create;
		reset.OperationId = "history-reset";
		reset.ExpectedWorldEpoch = created.WorldEpoch;
		reset.ExpectedWorldVersion = created.WorldVersion;
		reset.ExpectedTick = created.Clock.Tick;
		REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
		const auto movedOther = editor.Universe->Find(Name("history-other"));
		REQUIRE(movedOther == other);
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(movedOther, [&](const Store &store) {
			CHECK(store.Alive(second));
			CHECK(store.InstanceNameOf(second) == Name("other part"));
		});
	}

	SECTION("retired factory history cannot edit a reused world") {
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<engine::world::Universe>();
		REQUIRE(studio::ToolsProbe::StartFactory(editor));
		studio::ToolsProbe::PrepareCommands(editor);
		auto &session = studio::ToolsProbe::FactorySession(editor);
		engine::world::DataFactoryWorldRequest create{
			.InstanceId = "retired-history", .Seed = 41, .TickRate = 60.0, .OperationId = "retire-create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == engine::world::DataFactoryStatus::Ok);
		const auto original = editor.Universe->Find(Name("retired-history"));
		Entity first = NULL_ENTITY;
		editor.Universe->Enter(original, [&](Store &store) {
			first = store.CreateInstance(engine::scene::PartClass(), "original part");
		});
		studio::ToolsProbe::RecordCreate(editor, original, first, NULL_ENTITY);
		auto retire = create;
		retire.OperationId = "retire-history";
		retire.ExpectedWorldEpoch = created.WorldEpoch;
		retire.ExpectedWorldVersion = created.WorldVersion;
		retire.ExpectedTick = created.Clock.Tick;
		REQUIRE(session.RetireWorld(retire).Status == engine::world::DataFactoryStatus::Ok);
		const auto replacement = editor.Universe->Create({.Name = Name("retire-replacement")});
		REQUIRE(replacement == original);
		editor.PrepareWorldIn(replacement);
		Entity second = NULL_ENTITY;
		editor.Universe->Enter(replacement, [&](Store &store) {
			second = store.CreateInstance(engine::scene::PartClass(), "replacement part");
		});
		REQUIRE(first == second);
		CHECK_FALSE(studio::ToolsProbe::Undo(editor));
		CHECK(studio::ToolsProbe::CanUndo(editor));
		editor.Universe->Enter(replacement, [&](const Store &store) { CHECK(store.Alive(second)); });
	}

	SECTION("factory replacement preserves unaffected history and protects affected recordings") {
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<engine::world::Universe>();
		REQUIRE(studio::ToolsProbe::StartFactory(editor));
		studio::ToolsProbe::PrepareCommands(editor);
		auto &session = studio::ToolsProbe::FactorySession(editor);
		engine::world::DataFactoryWorldRequest create{
			.InstanceId = "factory-history-groups",
			.Seed = 41,
			.TickRate = 60.0,
			.OperationId = "groups-create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == engine::world::DataFactoryStatus::Ok);
		const auto factory = editor.Universe->Find(Name("factory-history-groups"));
		const auto hole = editor.Universe->Create({.Name = Name("history-groups-hole")});
		const auto original = editor.Universe->Create({.Name = Name("history-groups-original")});
		REQUIRE(editor.Universe->Destroy(hole) == engine::world::WorldStatus::Ok);
		auto reset = create;
		reset.OperationId = "groups-reset";
		reset.ExpectedWorldEpoch = created.WorldEpoch;
		reset.ExpectedWorldVersion = created.WorldVersion;
		reset.ExpectedTick = created.Clock.Tick;
		auto add = [&](engine::world::WorldId world, const char *name) {
			Entity part = NULL_ENTITY;
			editor.Universe->Enter(world, [&](Store &store) {
				part = store.CreateInstance(engine::scene::PartClass(), name);
			});
			studio::ToolsProbe::RecordCreate(editor, world, part, NULL_ENTITY);
			return part;
		};
		SECTION("a mixed waypoint is not partially undone") {
			const auto recording = studio::ToolsProbe::BeginRecording(editor);
			REQUIRE(recording);
			(void)add(factory, "affected part");
			const Entity unaffected = add(original, "unaffected part");
			REQUIRE(
				studio::ToolsProbe::FinishEditorRecording(editor, *recording, studio::FinishOperation::Commit)
			);
			const auto depth = studio::ToolsProbe::HistoryDepth(editor);
			REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
			CHECK_FALSE(studio::ToolsProbe::Undo(editor));
			CHECK(studio::ToolsProbe::HistoryDepth(editor) == depth);
			const auto restored = editor.Universe->Find(Name("history-groups-original"));
			editor.Universe->Enter(restored, [&](const Store &store) { CHECK(store.Alive(unaffected)); });
		}
		SECTION("an open affected recording remains intact") {
			const auto recording = studio::ToolsProbe::BeginRecording(editor);
			REQUIRE(recording);
			(void)add(factory, "affected part");
			const auto depth = studio::ToolsProbe::HistoryDepth(editor);
			REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
			studio::FinishOperation operation = studio::FinishOperation::Commit;
			SECTION("commit") {
				operation = studio::FinishOperation::Commit;
			}
			SECTION("append") {
				operation = studio::FinishOperation::Append;
			}
			SECTION("cancel") {
				operation = studio::FinishOperation::Cancel;
			}
			CHECK_FALSE(studio::ToolsProbe::FinishEditorRecording(editor, *recording, operation));
			CHECK(studio::ToolsProbe::RecordingActive(editor, *recording));
			CHECK(studio::ToolsProbe::HistoryDepth(editor) == depth);
		}
		SECTION("new unaffected work can still be undone") {
			(void)add(factory, "affected part");
			REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
			const auto restored = editor.Universe->Find(Name("history-groups-original"));
			const Entity unaffected = add(restored, "later part");
			REQUIRE(studio::ToolsProbe::Undo(editor));
			editor.Universe->Enter(restored, [&](const Store &store) {
				CHECK_FALSE(store.Alive(unaffected));
			});
			CHECK_FALSE(studio::ToolsProbe::Undo(editor));
			CHECK(studio::ToolsProbe::CanUndo(editor));
		}
		SECTION("a failed rename retains already tracked wormhole history") {
			Entity mouth = NULL_ENTITY;
			editor.Universe->Enter(original, [&](Store &store) {
				mouth = store.CreateInstance(engine::ecs::Classes::Find(Name("Wormhole")), "tracked mouth");
				engine::scene::Wormhole value;
				value.DestinationWorld = Name("history-groups-original");
				store.Set(mouth, value);
			});
			studio::ToolsProbe::RecordCreate(editor, original, mouth, NULL_ENTITY);
			REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
			const auto restored = editor.Universe->Find(Name("history-groups-original"));
			studio::ToolsProbe::RejectWorldRename(editor);
			CHECK_FALSE(studio::ToolsProbe::RenameTrackedWorld(editor, restored, Name("rename-refused")));
			REQUIRE(studio::ToolsProbe::Undo(editor));
			editor.Universe->Enter(restored, [&](const Store &store) { CHECK_FALSE(store.Alive(mouth)); });
		}
	}

	SECTION("factory reset preserves a deferred run request") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<engine::world::Universe>();
		REQUIRE(studio::ToolsProbe::StartFactory(editor));
		auto &session = studio::ToolsProbe::FactorySession(editor);
		engine::world::DataFactoryWorldRequest create{
			.InstanceId = "factory-pending-run", .Seed = 41, .TickRate = 60.0, .OperationId = "create-run"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == engine::world::DataFactoryStatus::Ok);
		const auto world = editor.Universe->Find(Name(create.InstanceId));
		REQUIRE(world.IsValid());
		REQUIRE(editor.Universe->Enter(world, [&](Store &) {
			editor.SetRunMode(world, studio::RunMode::Server);
		}) == engine::world::WorldStatus::Ok);
		CHECK_FALSE(editor.IsRunning(world));

		auto operation = create;
		operation.ExpectedWorldEpoch = created.WorldEpoch;
		operation.ExpectedWorldVersion = created.WorldVersion;
		operation.ExpectedTick = created.Clock.Tick;
		SECTION("reset resumes the request on the same logical world") {
			operation.OperationId = "reset-pending-run";
			REQUIRE(session.ResetWorld(operation).Status == engine::world::DataFactoryStatus::Ok);
			const auto replaced = editor.Universe->Find(Name(create.InstanceId));
			REQUIRE(replaced.IsValid());
			studio::ToolsProbe::ApplyWorldActions(editor);
			CHECK(editor.ModeOf(replaced) == studio::RunMode::Server);
		}
		SECTION("retirement drops the request before a slot is reused") {
			operation.OperationId = "retire-pending-run";
			REQUIRE(session.RetireWorld(operation).Status == engine::world::DataFactoryStatus::Ok);
			const auto replacement = editor.Universe->Create({.Name = Name("factory-slot-reuse")});
			REQUIRE(replacement == world);
			studio::ToolsProbe::ApplyWorldActions(editor);
			CHECK(editor.ModeOf(replacement) == studio::RunMode::Edit);
		}
		SECTION("package replacement resumes the request") {
			editor.Universe->Enter(world, [&](Store &store) {
				auto *physics = store.ResourceMutable<engine::physics::PhysicsClock>();
				auto *script = store.ResourceMutable<engine::script::ScriptClock>();
				REQUIRE(physics);
				REQUIRE(script);
				physics->Rate = 120.0;
				physics->Accumulator = 0.125;
				physics->Steps = 17;
				physics->Paused = true;
				script->Rate = 17.0;
				script->Accumulator = 0.03125;
				script->ObservedTick = 0;
			});
			engine::control::Surface surface("studio-test", "test");
			studio::ToolsProbe::InstallFactoryTools(editor, surface);
			const auto tool =
				std::find_if(surface.Registered().begin(), surface.Registered().end(), [](const auto &entry) {
					return entry.Name == "run_script_package";
				});
			REQUIRE(tool != surface.Registered().end());
			const std::string source = "return";
			const std::string hash =
				engine::assets::Hasher::Of(std::as_bytes(std::span(source.data(), source.size()))).ToHex();
			const std::string manifest =
				"{\"format\":\"atomic.data-script.v1\",\"entry\":\"package.luau\",\"source_hash\":\"" + hash +
				"\",\"assets\":[],\"parameters\":[],\"capabilities\":[],\"budget\":{\"source_bytes\":1024,"
				"\"asset_bytes\":0,\"assets\":0,\"parameters\":0},\"seed\":0}";
			const nlohmann::json request = {
				{"instance_id", create.InstanceId},
				{"expected_tick", created.Clock.Tick},
				{"expected_world_epoch", created.WorldEpoch},
				{"expected_world_version", created.WorldVersion},
				{"operation_id", "package-pending-run"},
				{"language", "luau"},
				{"manifest", manifest},
				{"source_base64", "cmV0dXJu"},
				{"assets", nlohmann::json::array()}
			};
			std::string failure;
			const auto reply = tool->Call(request, failure);
			REQUIRE(failure.empty());
			REQUIRE(reply["terminal"] == "completed");
			const auto replaced = editor.Universe->Find(Name(create.InstanceId));
			editor.Universe->Enter(replaced, [&](const Store &store) {
				const auto *physics = store.Resource<engine::physics::PhysicsClock>();
				const auto *script = store.Resource<engine::script::ScriptClock>();
				REQUIRE(physics);
				REQUIRE(script);
				CHECK(physics->Rate == 120.0);
				CHECK(physics->Accumulator == 0.125);
				CHECK(physics->Steps == 17);
				CHECK(physics->Paused);
				CHECK(script->Rate == 17.0);
				CHECK(script->Accumulator == 0.03125);
				CHECK(script->ObservedTick == 0);
			});
			studio::ToolsProbe::ApplyWorldActions(editor);
			CHECK(editor.ModeOf(replaced) == studio::RunMode::Server);
		}
	}

	SECTION("factory swaps keep dirty script tabs on their original world") {
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<engine::world::Universe>();
		REQUIRE(studio::ToolsProbe::StartFactory(editor));
		auto &session = studio::ToolsProbe::FactorySession(editor);
		engine::world::DataFactoryWorldRequest create{
			.InstanceId = "factory", .Seed = 41, .TickRate = 60.0, .OperationId = "create-script-tab"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == engine::world::DataFactoryStatus::Ok);
		const auto hole = editor.Universe->Create({.Name = Name("script-hole")});
		const auto original = editor.Universe->Create({.Name = Name("script-original")});
		const auto other = editor.Universe->Create({.Name = Name("script-other")});
		REQUIRE(editor.Universe->Destroy(hole) == engine::world::WorldStatus::Ok);
		const Name path("Scripts/factory.js");
		auto createScript = [&](engine::world::WorldId world) {
			Entity script = NULL_ENTITY;
			editor.Universe->Enter(world, [&](Store &store) {
				script = store.CreateInstance(engine::script::ScriptClass(), "Script");
				engine::script::SetSourcePath(store, script, path);
				if (store.Resource<engine::script::SourceCache>() == nullptr)
					store.SetResource(engine::script::SourceCache{});
				store.ResourceMutable<engine::script::SourceCache>()->Set(path, "original source");
			});
			return script;
		};
		const Entity originalScript = createScript(original);
		const Entity otherScript = createScript(other);
		REQUIRE(originalScript == otherScript);
		studio::ToolsProbe::PrepareCommands(editor);
		studio::ToolsProbe::OpenMoveScript(editor, original, originalScript);
		auto reset = create;
		reset.OperationId = "reset-script-tab";
		reset.ExpectedWorldEpoch = created.WorldEpoch;
		reset.ExpectedWorldVersion = created.WorldVersion;
		reset.ExpectedTick = created.Clock.Tick;
		SECTION("failed replacement leaves the draft attached") {
			reset.ExpectedWorldVersion++;
			CHECK(session.ResetWorld(reset).Status != engine::world::DataFactoryStatus::Ok);
			CHECK(studio::ToolsProbe::FirstScriptWorld(editor) == original);
			REQUIRE(studio::ToolsProbe::SaveFirstScript(editor));
		}
		SECTION("successful replacement keeps the draft with its original world") {
			REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
			const auto restored = editor.Universe->Find(Name("script-original"));
			REQUIRE(editor.Universe->Find(Name("script-other")) == other);
			CHECK(studio::ToolsProbe::FirstScriptWorld(editor) == restored);
			REQUIRE(studio::ToolsProbe::SaveFirstScript(editor));
			editor.Universe->Enter(restored, [&](const Store &store) {
				std::string text, error;
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "edited javascript");
			});
			editor.Universe->Enter(other, [&](const Store &store) {
				std::string text, error;
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "original source");
			});
			studio::ToolsProbe::OpenMoveScript(editor, other, otherScript);
			CHECK(studio::ToolsProbe::ScriptWindowIdsDistinct(editor));
		}
		SECTION("undo after replacement rebinds the dirty script") {
			REQUIRE(studio::ToolsProbe::FirstScriptHasRecovery(editor));
			REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
			const auto restored = editor.Universe->Find(Name("script-original"));
			REQUIRE(restored.IsValid());
			CHECK(studio::ToolsProbe::FirstScriptHasRecovery(editor));
			studio::ToolsProbe::DeleteSelection(editor, restored, originalScript);
			REQUIRE(studio::ToolsProbe::CanUndo(editor));
			studio::ToolsProbe::UndoEdit(editor);
			CHECK(studio::ToolsProbe::FirstScriptWorld(editor) == restored);
			CHECK(studio::ToolsProbe::MoveScriptEditIntact(editor));
			const Entity rebound = studio::ToolsProbe::FirstScriptInstance(editor);
			editor.Universe->Enter(restored, [&](const Store &store) { CHECK(store.Alive(rebound)); });
		}
		SECTION("a script deleted before replacement is recovered by undo") {
			REQUIRE(studio::ToolsProbe::FirstScriptHasRecovery(editor));
			studio::ToolsProbe::DeleteSelection(editor, original, originalScript);
			REQUIRE(studio::ToolsProbe::CanUndo(editor));
			REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
			const auto restored = editor.Universe->Find(Name("script-original"));
			REQUIRE(restored.IsValid());
			studio::ToolsProbe::UndoEdit(editor);
			CHECK(studio::ToolsProbe::FirstScriptWorld(editor) == restored);
			CHECK(studio::ToolsProbe::MoveScriptEditIntact(editor));
			const Entity rebound = studio::ToolsProbe::FirstScriptInstance(editor);
			editor.Universe->Enter(restored, [&](const Store &store) { CHECK(store.Alive(rebound)); });
		}
		SECTION("resetting the script world detaches and preserves the draft") {
			studio::ToolsProbe::CloseFirstScript(editor);
			const auto factory = editor.Universe->Find(Name("factory"));
			const Entity script = createScript(factory);
			studio::ToolsProbe::OpenMoveScript(editor, factory, script);
			REQUIRE(session.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
			CHECK_FALSE(studio::ToolsProbe::FirstScriptWorld(editor).IsValid());
			CHECK_FALSE(studio::ToolsProbe::SaveFirstScript(editor));
			CHECK(studio::ToolsProbe::MoveScriptEditIntact(editor));
		}
		SECTION("retiring the script world detaches its draft") {
			studio::ToolsProbe::CloseFirstScript(editor);
			const auto factory = editor.Universe->Find(Name("factory"));
			const Entity script = createScript(factory);
			studio::ToolsProbe::OpenMoveScript(editor, factory, script);
			auto retire = reset;
			retire.OperationId = "retire-script-tab";
			REQUIRE(session.RetireWorld(retire).Status == engine::world::DataFactoryStatus::Ok);
			const auto replacement = editor.Universe->Create({.Name = Name("retire-replacement")});
			REQUIRE(replacement == factory);
			createScript(replacement);
			CHECK_FALSE(studio::ToolsProbe::FirstScriptWorld(editor).IsValid());
			CHECK_FALSE(studio::ToolsProbe::SaveFirstScript(editor));
			CHECK(studio::ToolsProbe::MoveScriptEditIntact(editor));
			editor.Universe->Enter(replacement, [&](const Store &store) {
				std::string text, error;
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "original source");
			});
		}
		SECTION("package replacement rebinds the draft") {
			engine::control::Surface surface("studio-test", "test");
			studio::ToolsProbe::InstallFactoryTools(editor, surface);
			const auto tool =
				std::find_if(surface.Registered().begin(), surface.Registered().end(), [](const auto &entry) {
					return entry.Name == "run_script_package";
				});
			REQUIRE(tool != surface.Registered().end());
			const std::string source = "return";
			const std::string hash =
				engine::assets::Hasher::Of(std::as_bytes(std::span(source.data(), source.size()))).ToHex();
			const std::string manifest =
				"{\"format\":\"atomic.data-script.v1\",\"entry\":\"package.luau\",\"source_hash\":\"" + hash +
				"\",\"assets\":[],\"parameters\":[],\"capabilities\":[],\"budget\":{\"source_bytes\":1024,"
				"\"asset_bytes\":0,\"assets\":0,\"parameters\":0},\"seed\":0}";
			const nlohmann::json request = {
				{"instance_id", "factory"},
				{"expected_tick", created.Clock.Tick},
				{"expected_world_epoch", created.WorldEpoch},
				{"expected_world_version", created.WorldVersion},
				{"operation_id", "package-script-tab"},
				{"language", "luau"},
				{"manifest", manifest},
				{"source_base64", "cmV0dXJu"},
				{"assets", nlohmann::json::array()}
			};
			std::string failure;
			const auto reply = tool->Call(request, failure);
			REQUIRE(failure.empty());
			REQUIRE(reply["terminal"] == "completed");
			const auto restored = editor.Universe->Find(Name("script-original"));
			CHECK(studio::ToolsProbe::FirstScriptWorld(editor) == restored);
			REQUIRE(studio::ToolsProbe::SaveFirstScript(editor));
			editor.Universe->Enter(restored, [&](const Store &store) {
				std::string text, error;
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "edited javascript");
			});
			editor.Universe->Enter(editor.Universe->Find(Name("script-other")), [&](const Store &store) {
				std::string text, error;
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "original source");
			});
		}
	}
}

TEST_CASE("selection tools record one undo step and only authority edits", "[studio][tools][history]") {
	SECTION("selection tools undo a multi-part action in one step") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity previous;
		Entity first;
		Entity second;
		const char *property = nullptr;
		SECTION("anchor") {
			property = "Anchored";
		}
		SECTION("lock") {
			property = "Locked";
		}
		SECTION("reset pivot") {}
		editor.Universe->Enter(world, [&](Store &store) {
			previous = store.CreateInstance(engine::scene::PartClass(), "EarlierEdit");
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
			if (property != nullptr) {
				const bool value = false;
				REQUIRE(store.SetProperty(first, Name(property), &value, sizeof(value)));
				REQUIRE(store.SetProperty(second, Name(property), &value, sizeof(value)));
			} else {
				engine::core::CFrame offset;
				offset.Position = Vector3{1.0f, 0.0f, 0.0f};
				REQUIRE(store.SetProperty(first, Name("PivotOffset"), &offset, sizeof(offset)));
				offset.Position = Vector3{2.0f, 0.0f, 0.0f};
				REQUIRE(store.SetProperty(second, Name("PivotOffset"), &offset, sizeof(offset)));
			}
		});
		studio::ToolsProbe::RecordCreate(editor, world, previous, NULL_ENTITY);
		size_t commits = 0;
		size_t commands = 0;
		studio::ToolsProbe::WatchCommits(editor, [&](std::span<const studio::Command> batch) {
			++commits;
			commands += batch.size();
		});
		studio::ToolsProbe::ApplySelectionTool(editor, world, {first, second}, property);
		CHECK(commits == 1);
		CHECK(commands == 2);
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(previous));
			if (property != nullptr) {
				bool a = true;
				bool b = true;
				REQUIRE(store.GetProperty(first, Name(property), &a, sizeof(a)));
				REQUIRE(store.GetProperty(second, Name(property), &b, sizeof(b)));
				CHECK_FALSE(a);
				CHECK_FALSE(b);
			} else {
				engine::core::CFrame a;
				engine::core::CFrame b;
				REQUIRE(store.GetProperty(first, Name("PivotOffset"), &a, sizeof(a)));
				REQUIRE(store.GetProperty(second, Name("PivotOffset"), &b, sizeof(b)));
				CHECK(a.Position.X == 1.0f);
				CHECK(b.Position.X == 2.0f);
			}
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) { CHECK_FALSE(store.Alive(previous)); });
		studio::ToolsProbe::ClearHistoryWatch(editor);
	}

	SECTION("selection tools preserve redo on a no-op and join an open recording") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity first;
		Entity second;
		Entity previous;
		editor.Universe->Enter(world, [&](Store &store) {
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
			previous = store.CreateInstance(engine::scene::PartClass(), "Previous");
		});
		SECTION("no-op preserves redo") {
			const bool value = true;
			editor.Universe->Enter(world, [&](Store &store) {
				REQUIRE(store.SetProperty(first, Name("Locked"), &value, sizeof(value)));
				REQUIRE(store.SetProperty(second, Name("Locked"), &value, sizeof(value)));
			});
			studio::ToolsProbe::RecordCreate(editor, world, previous, NULL_ENTITY);
			studio::ToolsProbe::UndoEdit(editor);
			REQUIRE(studio::ToolsProbe::CanRedo(editor));
			studio::ToolsProbe::ApplySelectionTool(editor, world, {first, second}, "Locked");
			CHECK(studio::ToolsProbe::CanRedo(editor));
		}
		SECTION("an open recording owns the change") {
			const bool value = false;
			editor.Universe->Enter(world, [&](Store &store) {
				REQUIRE(store.SetProperty(first, Name("Locked"), &value, sizeof(value)));
				REQUIRE(store.SetProperty(second, Name("Locked"), &value, sizeof(value)));
			});
			const auto recording = studio::ToolsProbe::BeginRecording(editor);
			REQUIRE(recording);
			studio::ToolsProbe::ApplySelectionTool(editor, world, {first, second}, "Locked");
			CHECK(studio::ToolsProbe::RecordingActive(editor, *recording));
			REQUIRE(
				studio::ToolsProbe::FinishEditorRecording(editor, *recording, studio::FinishOperation::Commit)
			);
			studio::ToolsProbe::UndoEdit(editor);
			editor.Universe->Enter(world, [&](Store &store) {
				bool a = true;
				bool b = true;
				REQUIRE(store.GetProperty(first, Name("Locked"), &a, sizeof(a)));
				REQUIRE(store.GetProperty(second, Name("Locked"), &b, sizeof(b)));
				CHECK_FALSE(a);
				CHECK_FALSE(b);
			});
		}
	}

	SECTION("selection tools do not record replica edits in authority history") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto authority = editor.Universe->Worlds().front();
		Entity previous;
		editor.Universe->Enter(authority, [&](Store &store) {
			previous = store.CreateInstance(engine::scene::PartClass(), "Previous");
		});
		studio::ToolsProbe::RecordCreate(editor, authority, previous, NULL_ENTITY);
		const auto replica = studio::ToolsProbe::StartReplica(editor, authority);
		Entity first;
		Entity second;
		editor.Universe->Enter(replica, [&](Store &store) {
			first = store.CreatePredictedInstance(engine::scene::PartClass(), "First");
			second = store.CreatePredictedInstance(engine::scene::PartClass(), "Second");
		});
		studio::ToolsProbe::ApplySelectionTool(editor, replica, {first, second}, "Locked");
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(authority, [&](Store &store) { CHECK_FALSE(store.Alive(previous)); });
		editor.Universe->Enter(replica, [&](Store &store) {
			bool a = false;
			bool b = false;
			REQUIRE(store.GetProperty(first, Name("Locked"), &a, sizeof(a)));
			REQUIRE(store.GetProperty(second, Name("Locked"), &b, sizeof(b)));
			CHECK(a);
			CHECK(b);
		});
	}
}

TEST_CASE("delete history keeps what removal callbacks change", "[studio][tools][delete][callback-history]") {
	SECTION("delete history captures removal callback changes") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject != child) return;
				const auto added = store.CreateInstance(engine::scene::PartClass(), "AddedByCallback");
				REQUIRE(store.SetParent(added, child));
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		editor.Universe->Enter(world, [&](Store &store) { store.ClearDescendantRemoving(); });
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			const auto restored = store.FindFirstChild(parent, "Child");
			REQUIRE(restored != NULL_ENTITY);
			CHECK(store.FindFirstChild(restored, "AddedByCallback") != NULL_ENTITY);
		});
	}

	SECTION("a prepared reparent can commit while deletion history is reserved") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent, child, moved, destination;
		uint64_t commitAllocations = 0;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			moved = store.CreateInstance(engine::scene::PartClass(), "Moved");
			destination = store.CreateInstance(engine::scene::PartClass(), "Destination");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject == child)
					commitAllocations =
						studio::ToolsProbe::PreparedMove(editor, store, world, moved, destination);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		if (engine::core::HeapProfile::IsCompiledIn()) CHECK(commitAllocations == 0);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK_FALSE(store.Alive(child));
			CHECK(store.ParentOf(moved) == destination);
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
			CHECK(store.ParentOf(moved) == NULL_ENTITY);
		});
	}

	SECTION("overlapping prepared reparents keep their reserved history slots") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent, child, first, second, destination;
		uint64_t commitAllocations = 0;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
			destination = store.CreateInstance(engine::scene::PartClass(), "Destination");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject == child)
					commitAllocations =
						studio::ToolsProbe::PreparedMoves(editor, store, world, first, second, destination);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		if (engine::core::HeapProfile::IsCompiledIn()) CHECK(commitAllocations == 0);
		editor.Universe->Enter(world, [&](Store &store) { store.ClearDescendantRemoving(); });
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
			CHECK(store.ParentOf(first) == NULL_ENTITY);
			CHECK(store.ParentOf(second) == NULL_ENTITY);
		});
	}

	SECTION("throwing removal callbacks do not record deletes") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity) { throw std::runtime_error("callback failure"); });
		});
		CHECK_THROWS_AS(studio::ToolsProbe::DeleteSelection(editor, world, child), std::runtime_error);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK(store.Alive(child));
		});
		CHECK(studio::ToolsProbe::HistoryDepth(editor) == 0);
	}

	SECTION("delete history retains an undo when a listener destroys the root") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject == child) store.DestroyInstance(child);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK_FALSE(store.Alive(child));
		});
		CHECK(studio::ToolsProbe::GameModified(editor));
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
		});
	}

	SECTION("delete history retains an undo when a listener destroys then throws") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject != child) return;
				store.DestroyInstance(child);
				throw std::runtime_error("callback failure");
			});
		});
		CHECK_THROWS_AS(studio::ToolsProbe::DeleteSelection(editor, world, child), std::runtime_error);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK_FALSE(store.Alive(child));
		});
		CHECK(studio::ToolsProbe::GameModified(editor));
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
		});
	}

	SECTION("delete history handles a reentrant Studio delete") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent, child, unrelated;
		bool invoked = false;
		bool deleteUnrelated = false;
		bool deleteAncestor = false;
		SECTION("same root") {}
		SECTION("unrelated root") {
			deleteUnrelated = true;
		}
		SECTION("ancestor") {
			deleteAncestor = true;
		}
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			unrelated = store.CreateInstance(engine::scene::PartClass(), "Other");
			REQUIRE(store.SetParent(child, parent));
			REQUIRE(store.SetParent(unrelated, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject != child || invoked) return;
				invoked = true;
				REQUIRE(store.SetInstanceName(child, "Edited"));
				studio::ToolsProbe::DeleteSelection(
					editor, world, deleteUnrelated ? unrelated : (deleteAncestor ? parent : child)
				);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK_FALSE(store.Alive(child));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			if (deleteAncestor) {
				parent = NULL_ENTITY;
				store.Each<const engine::ecs::InstanceName>([&](Entity instance,
																const engine::ecs::InstanceName &) {
					if (store.InstanceNameOf(instance).Text() == "Parent") parent = instance;
				});
				REQUIRE(parent != NULL_ENTITY);
			}
			CHECK(store.FindFirstChild(parent, "Edited") != NULL_ENTITY);
			CHECK(store.FindFirstChild(parent, "Child") == NULL_ENTITY);
			CHECK(store.FindFirstChild(parent, "Other") != NULL_ENTITY);
		});
		CHECK_FALSE(studio::ToolsProbe::CanUndo(editor));
	}

	SECTION("delete history retains edits before nested destruction") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject != child) return;
				REQUIRE(store.SetInstanceName(child, "Edited"));
				const auto added = store.CreateInstance(engine::scene::PartClass(), "Added");
				REQUIRE(store.SetParent(added, child));
				store.DestroyInstance(child);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		editor.Universe->Enter(world, [&](Store &store) { store.ClearDescendantRemoving(); });
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			const auto restored = store.FindFirstChild(parent, "Edited");
			REQUIRE(restored != NULL_ENTITY);
			CHECK(store.FindFirstChild(restored, "Added") != NULL_ENTITY);
		});
	}

	SECTION("delete history restores surviving children after nested raw destruction") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		Entity grandchild;
		bool changeIncoming = false;
		SECTION("restore the incoming reference") {}
		SECTION("preserve a later incoming reference edit") {
			changeIncoming = true;
		}
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::ecs::Classes::Find(Name("SurfaceCamera")), "Child");
			grandchild =
				store.CreateInstance(engine::ecs::Classes::Find(Name("SurfaceCamera")), "Grandchild");
			REQUIRE(store.SetParent(child, parent));
			REQUIRE(store.SetParent(grandchild, child));
			REQUIRE(store.SetProperty(child, Name("CameraSubject"), &grandchild, sizeof(grandchild)));
			REQUIRE(store.SetProperty(grandchild, Name("CameraSubject"), &child, sizeof(child)));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject == child) store.Destroy(child);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			REQUIRE(store.Alive(grandchild));
			if (changeIncoming)
				REQUIRE(store.SetProperty(grandchild, Name("CameraSubject"), &parent, sizeof(parent)));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			const auto restored = store.FindFirstChild(parent, "Child");
			REQUIRE(restored != NULL_ENTITY);
			CHECK(store.ParentOf(grandchild) == restored);
			CHECK(store.FindFirstChild(restored, "Grandchild") == grandchild);
			const auto *outgoing = store.Get<engine::scene::CameraSubject>(restored);
			const auto *incoming = store.Get<engine::scene::CameraSubject>(grandchild);
			REQUIRE(outgoing != nullptr);
			REQUIRE(incoming != nullptr);
			CHECK(outgoing->Target == grandchild);
			CHECK(incoming->Target == (changeIncoming ? parent : restored));
		});
		Entity laterChild;
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity restored = store.FindFirstChild(parent, "Child");
			laterChild = store.CreateInstance(engine::scene::PartClass(), "LaterChild");
			REQUIRE(store.SetParent(laterChild, restored));
		});
		REQUIRE(studio::ToolsProbe::CanRedo(editor));
		studio::ToolsProbe::RedoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") == NULL_ENTITY);
			CHECK(store.Alive(grandchild));
			CHECK(store.Alive(laterChild));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity restored = store.FindFirstChild(parent, "Child");
			REQUIRE(restored != NULL_ENTITY);
			CHECK(store.ParentOf(grandchild) == restored);
			CHECK(store.ParentOf(laterChild) == restored);
		});
	}

	SECTION("nested raw deletion publishes the original child path to another editor") {
		Context context;
		TemporaryConfig config;
		engine::game::RegisterGameClasses();
		studio::Editor sender, receiver;
		studio::ToolsProbe::PrepareUnsavedGame(sender);
		studio::ToolsProbe::PrepareUnsavedGame(receiver);
		studio::ToolsProbe::PrepareCommands(sender);
		studio::ToolsProbe::PrepareCommands(receiver);
		const auto senderWorld = sender.Universe->Worlds().front();
		const auto receiverWorld = receiver.Universe->Worlds().front();
		Entity senderNode, receiverNode, receiverChild;
		bool duplicateSender = false;
		bool duplicateReceiver = false;
		SECTION("unique paths") {}
		SECTION("ambiguous sender path") {
			duplicateSender = true;
		}
		SECTION("ambiguous receiver path") {
			duplicateReceiver = true;
		}
		for (auto *editor : {&sender, &receiver}) {
			const auto world = editor->Universe->Worlds().front();
			editor->Universe->Enter(world, [&](Store &store) {
				const Entity parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
				const Entity node =
					store.CreateInstance(engine::ecs::Classes::Find(Name("SurfaceCamera")), "Node");
				const Entity child = store.CreateInstance(engine::scene::PartClass(), "Child");
				REQUIRE(store.SetParent(node, parent));
				REQUIRE(store.SetParent(child, node));
				if ((editor == &sender && duplicateSender) || (editor == &receiver && duplicateReceiver)) {
					const Entity duplicate = store.CreateInstance(engine::scene::PartClass(), "Child");
					REQUIRE(store.SetParent(duplicate, node));
				}
				REQUIRE(store.SetProperty(node, Name("CameraSubject"), &child, sizeof(child)));
				if (editor == &sender) {
					senderNode = node;
					store.OnDescendantRemoving([&store, node](Entity, Entity subject) {
						if (subject == node) store.Destroy(node);
					});
				} else {
					receiverNode = node;
					receiverChild = child;
				}
			});
		}
		std::vector<studio::EditRecord> published;
		studio::ToolsProbe::WatchCommits(sender, [&](std::span<const studio::Command> commands) {
			published = studio::ToolsProbe::Describe(sender, commands);
		});
		studio::ToolsProbe::DeleteSelection(sender, senderWorld, senderNode);
		if (duplicateSender) {
			CHECK(published.empty());
			receiver.Universe->Enter(receiverWorld, [&](Store &store) {
				CHECK(store.Alive(receiverNode));
				CHECK(store.ParentOf(receiverChild) == receiverNode);
			});
			return;
		}
		REQUIRE(published.size() == 2);
		const auto decoded = studio::DecodeEdits(studio::EncodeEdits(published));
		REQUIRE(decoded.has_value());
		const size_t applied = studio::ToolsProbe::Apply(receiver, *decoded);
		if (duplicateReceiver) {
			CHECK(applied == 0);
			receiver.Universe->Enter(receiverWorld, [&](Store &store) {
				CHECK(store.Alive(receiverNode));
				CHECK(store.ParentOf(receiverChild) == receiverNode);
			});
			return;
		}
		REQUIRE(applied == 2);
		receiver.Universe->Enter(receiverWorld, [&](Store &store) {
			CHECK_FALSE(store.Alive(receiverNode));
			CHECK(store.Alive(receiverChild));
			CHECK(store.ParentOf(receiverChild) == NULL_ENTITY);
		});
	}

	SECTION("nested raw delete refuses a read-only incoming reference") {
		Context context;
		TemporaryConfig config;
		engine::game::RegisterGameClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity terrain;
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity workspace =
				store.CreateInstance(engine::ecs::Classes::Find(Name("Workspace")), "Workspace");
			terrain = store.CreateInstance(engine::ecs::Classes::Find(Name("Terrain")), "Terrain");
			REQUIRE(workspace != NULL_ENTITY);
			REQUIRE(terrain != NULL_ENTITY);
			REQUIRE(store.SetParent(terrain, workspace));
			Entity referenced = NULL_ENTITY;
			REQUIRE(store.GetProperty(workspace, Name("Terrain"), &referenced, sizeof(referenced)));
			REQUIRE(referenced == terrain);
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject == terrain) store.Destroy(terrain);
			});
		});
		CHECK_THROWS(studio::ToolsProbe::DeleteSelection(editor, world, terrain));
		editor.Universe->Enter(world, [&](Store &store) { CHECK(store.Alive(terrain)); });
	}

	SECTION("delete history restores an ancestor destroyed by a listener") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject == child) store.DestroyInstance(parent);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK_FALSE(store.Alive(parent));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			Entity restored = NULL_ENTITY;
			store.Each<const engine::ecs::InstanceName>([&](Entity instance,
															const engine::ecs::InstanceName &) {
				if (store.InstanceNameOf(instance).Text() == "Parent") restored = instance;
			});
			REQUIRE(restored != NULL_ENTITY);
			CHECK(store.FindFirstChild(restored, "Child") != NULL_ENTITY);
		});
	}

	SECTION("delete history restores an ancestor removed without its children") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		bool throwAfterRemoval = false;
		SECTION("listener returns") {}
		SECTION("listener throws after removal") {
			throwAfterRemoval = true;
		}
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject != child) return;
				store.Destroy(parent);
				if (throwAfterRemoval) throw std::runtime_error("listener failed");
			});
		});
		if (throwAfterRemoval) {
			CHECK_THROWS(studio::ToolsProbe::DeleteSelection(editor, world, child));
		} else {
			studio::ToolsProbe::DeleteSelection(editor, world, child);
		}
		editor.Universe->Enter(world, [&](Store &store) { store.ClearDescendantRemoving(); });
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			Entity restored = NULL_ENTITY;
			store.Each<const engine::ecs::InstanceName>([&](Entity instance,
															const engine::ecs::InstanceName &) {
				if (store.InstanceNameOf(instance).Text() == "Parent") restored = instance;
			});
			REQUIRE(restored != NULL_ENTITY);
			const Entity restoredChild = store.FindFirstChild(restored, "Child");
			REQUIRE(restoredChild != NULL_ENTITY);
			if (throwAfterRemoval) CHECK(restoredChild == child);
		});
	}

	SECTION("delete history keeps the parent selected by a removal callback") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity original;
		Entity replacement;
		Entity child;
		bool replacementNotified = false;
		editor.Universe->Enter(world, [&](Store &store) {
			original = store.CreateInstance(engine::scene::PartClass(), "Original");
			replacement = store.CreateInstance(engine::scene::PartClass(), "Replacement");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, original));
			store.OnDescendantRemoving([&](Entity ancestor, Entity subject) {
				if (ancestor == replacement && subject == child) replacementNotified = true;
				if (subject == child) REQUIRE(store.SetParent(child, replacement));
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		CHECK(replacementNotified);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK_FALSE(store.Alive(child));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(original, "Child") == NULL_ENTITY);
			CHECK(store.FindFirstChild(replacement, "Child") != NULL_ENTITY);
		});
	}

	SECTION("nested component teardown keeps the prepared delete record") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		std::vector<Entity> nested;
		unsigned calls = 0;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.Set<delete_history_test::ReentrantComponent>(child, {});
			for (size_t index = 0; index < 128; ++index)
				nested.push_back(store.CreateInstance(engine::scene::PartClass(), "Nested"));
			delete_history_test::OnDestroy = [&] {
				++calls;
				for (const Entity instance : nested)
					studio::ToolsProbe::RecordCreateInStore(editor, store, world, instance);
			};
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		delete_history_test::OnDestroy = {};
		CHECK(calls == 1);
		CHECK(studio::ToolsProbe::HistoryDepth(editor) == nested.size() + 1);
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
			for (const Entity instance : nested)
				CHECK_FALSE(store.Alive(instance));
		});
	}

	SECTION("component teardown can close a tab during deletion") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		studio::ToolsProbe::MarkFirstScriptClean(editor);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		Entity parent;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			REQUIRE(store.SetParent(script, parent));
			store.Set<delete_history_test::ReentrantComponent>(parent, {});
			delete_history_test::OnDestroy = [&] { studio::ToolsProbe::CloseScriptTab(editor, 0); };
		});
		studio::ToolsProbe::DeleteSelection(editor, world, parent);
		delete_history_test::OnDestroy = {};
		CHECK(studio::ToolsProbe::ScriptCount(editor) == 0);
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstRoot("Parent") != NULL_ENTITY);
		});
	}

	SECTION("a nested batch preserves an outstanding prepared reparent slot") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto authority = editor.Universe->Worlds().front();
		const auto replica = studio::ToolsProbe::StartReplica(editor, authority);
		REQUIRE(replica.IsValid());
		studio::ToolsProbe::PrepareCommands(editor);
		Entity moved, destination, nested;
		editor.Universe->Enter(authority, [&](Store &store) {
			moved = store.CreateInstance(engine::scene::PartClass(), "Moved");
			destination = store.CreateInstance(engine::scene::PartClass(), "Destination");
			nested = store.CreateInstance(engine::scene::PartClass(), "Nested delete");
		});
		Entity replicaParent, replicaChild;
		uint64_t commitAllocations = 0;
		size_t calls = 0;
		editor.Universe->Enter(replica, [&](Store &store) {
			replicaParent = store.CreatePredictedInstance(engine::scene::PartClass(), "Replica parent");
			replicaChild = store.CreatePredictedInstance(engine::scene::PartClass(), "Replica child");
			REQUIRE(store.SetParent(replicaChild, replicaParent));
			store.OnDescendantRemoving([&](Entity, Entity subject) {
				if (subject != replicaChild) return;
				++calls;
				commitAllocations = studio::ToolsProbe::PreparedMoveAroundDelete(
					editor, authority, moved, destination, nested
				);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, replica, replicaChild);
		CHECK(calls == 1);
		if (engine::core::HeapProfile::IsCompiledIn()) CHECK(commitAllocations == 0);
		editor.Universe->Enter(replica, [&](Store &store) { store.ClearDescendantRemoving(); });
		editor.Universe->Enter(authority, [&](Store &store) {
			CHECK_FALSE(store.Alive(nested));
			CHECK(store.ParentOf(moved) == destination);
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(authority, [&](Store &store) { CHECK(store.ParentOf(moved) == NULL_ENTITY); });
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(authority, [&](Store &store) {
			CHECK(store.FindFirstRoot("Nested delete") != NULL_ENTITY);
		});
	}
}

TEST_CASE("world state observers finish before shutdown, plugin pump or reload", "[studio][tools][world]") {
	SECTION("shutdown requested by a world state observer waits for the barrier") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		bool called = false;
		bool ticking = false;
		bool entering = true;
		bool liveAfterRequest = false;
		REQUIRE(editor.Universe->OnState([&](auto, Store &, auto) {
			called = true;
			ticking = editor.Universe->TickInFlight();
			entering = editor.Universe->IsEntering();
			editor.Shutdown();
			liveAfterRequest = editor.Universe != nullptr;
		}));
		CHECK(
			editor.Universe->SetState(world, engine::world::WorldState::Suspended) ==
			engine::world::WorldStatus::Ok
		);
		CHECK(called);
		CHECK(ticking);
		CHECK_FALSE(entering);
		CHECK(liveAfterRequest);
		REQUIRE(editor.Universe != nullptr);
		CHECK(editor.Run() == 0);
		CHECK(editor.Universe == nullptr);
	}

	SECTION("plugin pump waits for a world state observer to return") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		int heartbeats = 0;
		bool duringObserver = false;
		studio::CppPluginDefinition definition;
		definition.Manifest.Id = "test.state-observer-pump";
		definition.Manifest.Name = "State observer pump";
		definition.Open = [](studio::CppPluginContext &, std::string &) { return true; };
		definition.Heartbeat = [&](studio::CppPluginContext &, float, std::string &) {
			++heartbeats;
			duringObserver |= editor.Universe->TickInFlight();
			return true;
		};
		std::string error;
		auto registration = studio::RegisterCppPlugin(definition, error);
		INFO(error);
		REQUIRE(registration.IsOpen());
		editor.LoadPlugins();
		bool called = false;
		REQUIRE(editor.Universe->OnState([&](auto, Store &, auto) {
			called = true;
			editor.PumpPlugins(0.0f);
		}));
		CHECK(
			editor.Universe->SetState(world, engine::world::WorldState::Suspended) ==
			engine::world::WorldStatus::Ok
		);
		CHECK(called);
		CHECK_FALSE(duringObserver);
		CHECK(heartbeats == 0);
		editor.PumpPlugins(0.0f);
		CHECK(heartbeats == 1);
	}

	SECTION("plugin reload waits for a world state observer to return") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		int opened = 0;
		studio::CppPluginDefinition definition;
		definition.Manifest.Id = "test.state-observer-reload";
		definition.Manifest.Name = "State observer reload";
		definition.Open = [&](studio::CppPluginContext &, std::string &) {
			++opened;
			return true;
		};
		std::string error;
		auto registration = studio::RegisterCppPlugin(definition, error);
		INFO(error);
		REQUIRE(registration.IsOpen());
		editor.LoadPlugins();
		REQUIRE(opened == 1);
		bool called = false;
		REQUIRE(editor.Universe->OnState([&](auto, Store &, auto) {
			called = true;
			editor.LoadPlugins();
		}));
		CHECK(
			editor.Universe->SetState(world, engine::world::WorldState::Suspended) ==
			engine::world::WorldStatus::Ok
		);
		CHECK(called);
		CHECK(opened == 1);
		editor.PumpPlugins(0.0f);
		CHECK(opened == 2);
	}
}

TEST_CASE(
	"deletion callbacks cannot reenter history, replace worlds or shut down early", "[studio][tools][delete]"
) {
	SECTION("deleting a selection blocks history reentry during removal") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity previous;
		Entity parent;
		Entity first;
		Entity second;
		editor.Universe->Enter(world, [&](Store &store) {
			previous = store.CreateInstance(engine::scene::PartClass(), "EarlierEdit");
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
			REQUIRE(store.SetParent(first, parent));
			REQUIRE(store.SetParent(second, parent));
		});
		studio::ToolsProbe::RecordCreate(editor, world, previous, NULL_ENTITY);
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		studio::ToolsProbe::ClearFirstScriptRecovery(editor);
		std::optional<std::string> recording;
		std::optional<studio::FinishOperation> finishDuringRemoval;
		SECTION("without an existing recording") {}
		SECTION("with an existing recording") {
			recording = studio::ToolsProbe::BeginRecording(editor);
			REQUIRE(recording.has_value());
		}
		SECTION("commit during removal") {
			recording = studio::ToolsProbe::BeginRecording(editor);
			REQUIRE(recording.has_value());
			finishDuringRemoval = studio::FinishOperation::Commit;
		}
		SECTION("cancel during removal") {
			recording = studio::ToolsProbe::BeginRecording(editor);
			REQUIRE(recording.has_value());
			finishDuringRemoval = studio::FinishOperation::Cancel;
		}
		int calls = 0;
		bool undoAvailable = false;
		bool redoAvailable = false;
		bool priorAlive = false;
		bool finishedDuringRemoval = false;
		editor.Universe->Enter(world, [&](Store &store) {
			store.OnDescendantRemoving([&](Entity, Entity) {
				++calls;
				undoAvailable = undoAvailable || studio::ToolsProbe::CanUndo(editor);
				redoAvailable = redoAvailable || studio::ToolsProbe::CanRedo(editor);
				studio::ToolsProbe::UndoEdit(editor);
				if (recording && finishDuringRemoval) {
					finishedDuringRemoval |=
						studio::ToolsProbe::FinishEditorRecording(editor, *recording, *finishDuringRemoval);
				}
				priorAlive = store.Alive(previous);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, {first, second});
		editor.Universe->Enter(world, [&](Store &store) { store.ClearDescendantRemoving(); });
		CHECK(calls == 2);
		CHECK_FALSE(undoAvailable);
		CHECK_FALSE(redoAvailable);
		CHECK_FALSE(finishedDuringRemoval);
		CHECK(priorAlive);
		CHECK_FALSE(studio::ToolsProbe::FirstScriptHasRecovery(editor));
		if (recording) {
			CHECK(studio::ToolsProbe::RecordingActive(editor, *recording));
			REQUIRE(studio::ToolsProbe::CancelRecording(editor, *recording));
		} else {
			studio::ToolsProbe::UndoEdit(editor);
		}
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(previous));
			CHECK(store.FindFirstChild(parent, "First") != NULL_ENTITY);
			CHECK(store.FindFirstChild(parent, "Second") != NULL_ENTITY);
		});
	}

	SECTION("replica deletion blocks reentrant history without recording it") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto authority = editor.Universe->Worlds().front();
		const auto replica = studio::ToolsProbe::StartReplica(editor, authority);
		REQUIRE(replica.IsValid());
		studio::ToolsProbe::PrepareCommands(editor);
		Entity previous;
		editor.Universe->Enter(authority, [&](Store &store) {
			previous = store.CreateInstance(engine::scene::PartClass(), "EarlierEdit");
		});
		studio::ToolsProbe::RecordCreate(editor, authority, previous, NULL_ENTITY);
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, authority);
		studio::ToolsProbe::ClearFirstScriptRecovery(editor);
		Entity parent;
		Entity child;
		bool undoAvailable = false;
		int calls = 0;
		editor.Universe->Enter(replica, [&](Store &store) {
			parent = store.CreatePredictedInstance(engine::scene::PartClass(), "Parent");
			child = store.CreatePredictedInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity) {
				++calls;
				undoAvailable = studio::ToolsProbe::CanUndo(editor);
				studio::ToolsProbe::UndoEdit(editor);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, replica, {child});
		editor.Universe->Enter(replica, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK_FALSE(store.Alive(child));
		});
		CHECK(calls == 1);
		CHECK_FALSE(undoAvailable);
		CHECK_FALSE(studio::ToolsProbe::FirstScriptHasRecovery(editor));
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(authority, [&](Store &store) { CHECK_FALSE(store.Alive(previous)); });
	}

	SECTION("deletion blocks reentrant history reset and disable") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity previous;
		Entity parent;
		Entity first;
		Entity second;
		editor.Universe->Enter(world, [&](Store &store) {
			previous = store.CreateInstance(engine::scene::PartClass(), "EarlierEdit");
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
			REQUIRE(store.SetParent(first, parent));
			REQUIRE(store.SetParent(second, parent));
		});
		studio::ToolsProbe::RecordCreate(editor, world, previous, NULL_ENTITY);
		enum class ReentrantChange { Reset, Disable, Clear, Forget };
		ReentrantChange change = ReentrantChange::Reset;
		SECTION("reset") {
			change = ReentrantChange::Reset;
		}
		SECTION("disable") {
			change = ReentrantChange::Disable;
		}
		SECTION("clear") {
			change = ReentrantChange::Clear;
		}
		SECTION("forget") {
			change = ReentrantChange::Forget;
		}
		int calls = 0;
		editor.Universe->Enter(world, [&](Store &store) {
			store.OnDescendantRemoving([&](Entity, Entity) {
				++calls;
				switch (change) {
				case ReentrantChange::Reset:
					studio::ToolsProbe::ResetHistory(editor);
					break;
				case ReentrantChange::Disable:
					studio::ToolsProbe::SetHistoryEnabled(editor, false);
					break;
				case ReentrantChange::Clear:
					studio::ToolsProbe::ClearHistory(editor);
					break;
				case ReentrantChange::Forget:
					studio::ToolsProbe::ForgetHistoryWorld(editor, world);
					break;
				}
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, {first, second});
		editor.Universe->Enter(world, [&](Store &store) { store.ClearDescendantRemoving(); });
		CHECK(calls == 2);
		REQUIRE(studio::ToolsProbe::HistoryEnabled(editor));
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(previous));
			CHECK(store.FindFirstChild(parent, "First") != NULL_ENTITY);
			CHECK(store.FindFirstChild(parent, "Second") != NULL_ENTITY);
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) { CHECK_FALSE(store.Alive(previous)); });
	}

	SECTION("a throwing delete listener still marks the game modified") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity part;
		editor.Universe->Enter(world, [&](Store &store) {
			part = store.CreateInstance(engine::scene::PartClass(), "Part");
		});
		studio::ToolsProbe::SetModified(editor, false);
		studio::ToolsProbe::WatchCommits(editor, [](std::span<const studio::Command>) {
			throw std::runtime_error("listener failed");
		});
		try {
			studio::ToolsProbe::DeleteSelection(editor, world, part);
		} catch (const std::runtime_error &) {}
		studio::ToolsProbe::ClearHistoryWatch(editor);
		editor.Universe->Enter(world, [&](Store &store) { CHECK_FALSE(store.Alive(part)); });
		CHECK(studio::ToolsProbe::GameModified(editor));
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstRoot("Part") != NULL_ENTITY);
		});
	}

	SECTION("plugin history reports reset and disable refusal during deletion") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::LoadedPlugin plugin;
		std::unique_ptr<engine::script::HostSurface> surface;
		Entity parent;
		Entity child;
		bool accepted = true;
		std::string failure;
		bool reset = false;
		SECTION("reset") {
			reset = true;
		}
		SECTION("disable") {
			reset = false;
		}
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			surface = studio::MakePluginSurface(editor, plugin, store);
			store.OnDescendantRemoving([&](Entity, Entity) {
				engine::script::HostValue result;
				const auto argument = engine::script::HostValue::Of(false);
				accepted =
					reset ? surface->Call("ChangeHistoryService.ResetWaypoints", {}, result, failure)
						  : surface->Call(
								"ChangeHistoryService.SetEnabled", std::span(&argument, 1), result, failure
							);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		editor.Universe->Enter(world, [&](Store &store) { store.ClearDescendantRemoving(); });
		CHECK_FALSE(accepted);
		CHECK(failure.find("editor action") != std::string::npos);
		CHECK(studio::ToolsProbe::HistoryEnabled(editor));
		CHECK(studio::ToolsProbe::CanUndo(editor));
	}

	SECTION("shutdown requested during deletion waits for the world entry") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		bool called = false;
		bool universeAliveInCallback = false;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity) {
				called = true;
				editor.Shutdown();
				universeAliveInCallback = editor.Universe != nullptr;
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		CHECK(called);
		CHECK(universeAliveInCallback);
		REQUIRE(editor.Universe != nullptr);
		CHECK(editor.Run() == 0);
		CHECK(editor.Universe == nullptr);
	}

	SECTION("world removal cannot destroy a world during its deletion callback") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Create({.Name = Name("RemovalTarget")});
		REQUIRE(world.IsValid());
		Entity parent;
		Entity child;
		bool called = false;
		bool liveInCallback = false;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity) {
				called = true;
				studio::ToolsProbe::RemoveWorld(editor, world);
				liveInCallback = editor.Universe->NameOf(world).IsValid();
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		CHECK(called);
		CHECK(liveInCallback);
		REQUIRE(editor.Universe->NameOf(world).IsValid());
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK(store.Alive(parent));
			CHECK_FALSE(store.Alive(child));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
		});
	}

	SECTION("new game cannot replace a world during its deletion callback") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		bool called = false;
		bool originalAliveInCallback = false;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity) {
				called = true;
				editor.NewGame();
				originalAliveInCallback = editor.Universe->NameOf(world).IsValid();
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		CHECK(called);
		CHECK(originalAliveInCallback);
		REQUIRE(editor.Universe->NameOf(world).IsValid());
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK(store.Alive(parent));
			CHECK_FALSE(store.Alive(child));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
		});
	}

	SECTION("opening a game cannot replace a world during its deletion callback") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		const auto path = config.Root / "replacement.agame";
		engine::world::Universe replacement;
		replacement.Create({.Name = Name("Replacement")});
		std::string error;
		REQUIRE(engine::game::SaveGame(replacement, Name("Replacement"), path, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		bool called = false;
		bool opened = true;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity) {
				called = true;
				opened = editor.OpenGame(path);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		CHECK(called);
		CHECK_FALSE(opened);
		REQUIRE(editor.Universe->NameOf(world).IsValid());
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK(store.Alive(parent));
			CHECK_FALSE(store.Alive(child));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
		});
	}

	SECTION("stopping a run cannot replace a world during its deletion callback") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		const auto replica = studio::ToolsProbe::StartReplica(editor, world);
		REQUIRE(replica.IsValid());
		studio::ToolsProbe::PrepareCommands(editor);
		Entity parent;
		Entity child;
		bool called = false;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity) {
				called = true;
				editor.EndRun(world);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		CHECK(called);
		CHECK(editor.IsRunning(world));
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK(store.Alive(parent));
			CHECK_FALSE(store.Alive(child));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstChild(parent, "Child") != NULL_ENTITY);
		});
	}

	SECTION("shutdown stops running worlds outside callbacks") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		REQUIRE(studio::ToolsProbe::StartReplica(editor, world).IsValid());
		REQUIRE(editor.IsRunning(world));
		editor.Shutdown();
		CHECK(editor.Universe == nullptr);
	}

	SECTION("stopping all runs returns during a deletion callback") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		REQUIRE(studio::ToolsProbe::StartReplica(editor, world).IsValid());
		studio::ToolsProbe::PrepareCommands(editor);
		Entity parent;
		Entity child;
		bool returned = false;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
			REQUIRE(store.SetParent(child, parent));
			store.OnDescendantRemoving([&](Entity, Entity) {
				editor.EndAllRuns();
				returned = true;
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, child);
		CHECK(returned);
		CHECK(editor.IsRunning(world));
		editor.Universe->Enter(world, [&](Store &store) {
			store.ClearDescendantRemoving();
			CHECK(store.Alive(parent));
			CHECK_FALSE(store.Alive(child));
		});
		studio::ToolsProbe::ApplyWorldActions(editor);
		CHECK_FALSE(editor.IsRunning(world));
	}

	SECTION("shutdown requested by delete publication waits for the caller") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity part;
		editor.Universe->Enter(world, [&](Store &store) {
			part = store.CreateInstance(engine::scene::PartClass(), "Part");
		});
		size_t commits = 0;
		size_t commands = 0;
		size_t starts = 0;
		size_t finishes = 0;
		bool inside = false;
		bool universeAliveInCallback = false;
		studio::ToolsProbe::WatchDeleteHistory(editor, commits, commands, starts, finishes, inside, [&] {
			editor.Shutdown();
			universeAliveInCallback = editor.Universe != nullptr;
		});
		studio::ToolsProbe::DeleteSelection(editor, world, part);
		CHECK(commits == 1);
		CHECK_FALSE(inside);
		CHECK(universeAliveInCallback);
		REQUIRE(editor.Universe != nullptr);
		studio::ToolsProbe::ClearHistoryWatch(editor);
		editor.Shutdown();
		CHECK(editor.Universe == nullptr);
	}

	SECTION("nested commit preserves the outer delete publication") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity first;
		Entity second;
		editor.Universe->Enter(world, [&](Store &store) {
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
		});
		bool created = false;
		std::vector<std::string> events;
		studio::ToolsProbe::WatchCommits(editor, [&](std::span<const studio::Command> commands) {
			if (created) {
				events.push_back("nested");
				REQUIRE(commands.size() == 1);
				CHECK(commands[0].Kind == studio::CommandKind::Create);
				return;
			}
			REQUIRE(commands.size() == 2);
			const std::string firstDescription = commands[0].Description;
			const std::string secondDescription = commands[1].Description;
			events.push_back("outer before");
			created = true;
			Entity extra;
			editor.Universe->Enter(world, [&](Store &store) {
				extra = store.CreateInstance(engine::scene::PartClass(), "FromCommit");
			});
			studio::ToolsProbe::RecordCreate(editor, world, extra, NULL_ENTITY);
			events.push_back("outer after");
			CHECK(commands[0].Kind == studio::CommandKind::Destroy);
			CHECK(commands[1].Kind == studio::CommandKind::Destroy);
			CHECK(commands[0].Description == firstDescription);
			CHECK(commands[1].Description == secondDescription);
		});
		studio::ToolsProbe::DeleteSelection(editor, world, {first, second});
		CHECK(created);
		CHECK((events == std::vector<std::string>{"outer before", "nested", "outer after"}));
		studio::ToolsProbe::ClearHistoryWatch(editor);
	}
}

TEST_CASE("deleting a selection is one undo step that keeps protected instances", "[studio][tools][delete]") {
	SECTION("deleting a selected parent and child is one undo step") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "SelectedParent");
			child = store.CreateInstance(engine::scene::PartClass(), "SelectedChild");
			REQUIRE(store.SetParent(child, parent));
		});
		std::vector<Entity> selected;
		SECTION("parent first") {
			selected = {parent, child};
		}
		SECTION("child first") {
			selected = {child, parent};
		}
		studio::ToolsProbe::DeleteSelection(editor, world, selected);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK_FALSE(store.Alive(parent));
			CHECK_FALSE(store.Alive(child));
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity restored = store.FindFirstRoot("SelectedParent");
			REQUIRE(restored != NULL_ENTITY);
			CHECK(store.FindFirstChild(restored, "SelectedChild") != NULL_ENTITY);
		});
		CHECK_FALSE(studio::ToolsProbe::CanUndo(editor));
	}

	SECTION("deleting mixed selected subtrees preserves the preceding undo step") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity previous;
		Entity parent;
		Entity child;
		Entity sibling;
		editor.Universe->Enter(world, [&](Store &store) {
			previous = store.CreateInstance(engine::scene::PartClass(), "EarlierEdit");
			parent = store.CreateInstance(engine::scene::PartClass(), "SelectedParent");
			child = store.CreateInstance(engine::scene::PartClass(), "SelectedChild");
			sibling = store.CreateInstance(engine::scene::PartClass(), "SelectedSibling");
			REQUIRE(store.SetParent(child, parent));
		});
		studio::ToolsProbe::RecordCreate(editor, world, previous, NULL_ENTITY);
		size_t commits = 0;
		size_t commands = 0;
		size_t starts = 0;
		size_t finishes = 0;
		bool inside = true;
		bool completeAtCommit = false;
		studio::ToolsProbe::WatchDeleteHistory(editor, commits, commands, starts, finishes, inside, [&] {
			editor.Universe->Enter(world, [&](Store &store) {
				completeAtCommit = store.Alive(previous) && !store.Alive(parent) && !store.Alive(child) &&
								   !store.Alive(sibling);
			});
		});
		studio::ToolsProbe::DeleteSelection(editor, world, {child, sibling, parent});
		CHECK(commits == 1);
		CHECK(commands == 2);
		CHECK(starts == 0);
		CHECK(finishes == 0);
		CHECK_FALSE(inside);
		CHECK(completeAtCommit);
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(previous));
			const Entity restored = store.FindFirstRoot("SelectedParent");
			REQUIRE(restored != NULL_ENTITY);
			CHECK(store.FindFirstChild(restored, "SelectedChild") != NULL_ENTITY);
			CHECK(store.FindFirstRoot("SelectedSibling") != NULL_ENTITY);
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) { CHECK_FALSE(store.Alive(previous)); });
		studio::ToolsProbe::ClearHistoryWatch(editor);
	}

	SECTION("deleting a selection respects an open recording") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity first;
		Entity second;
		editor.Universe->Enter(world, [&](Store &store) {
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
		});
		const auto recording = studio::ToolsProbe::BeginRecording(editor);
		REQUIRE(recording.has_value());
		size_t commits = 0;
		size_t commands = 0;
		size_t starts = 0;
		size_t finishes = 0;
		bool inside = false;
		studio::ToolsProbe::WatchDeleteHistory(editor, commits, commands, starts, finishes, inside);
		studio::ToolsProbe::DeleteSelection(editor, world, {first, second});
		CHECK(studio::ToolsProbe::RecordingActive(editor, *recording));
		CHECK(commits == 0);
		CHECK(starts == 0);
		CHECK(finishes == 0);
		REQUIRE(studio::ToolsProbe::CancelRecording(editor, *recording));
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstRoot("First") != NULL_ENTITY);
			CHECK(store.FindFirstRoot("Second") != NULL_ENTITY);
		});
		studio::ToolsProbe::ClearHistoryWatch(editor);
	}

	SECTION("a protected-only delete preserves redo") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity previous;
		Entity protectedPart;
		editor.Universe->Enter(world, [&](Store &store) {
			previous = store.CreateInstance(engine::scene::PartClass(), "EarlierEdit");
			protectedPart = store.CreateInstance(engine::scene::PartClass(), "ProtectedPart");
			store.Protect(protectedPart);
		});
		studio::ToolsProbe::RecordCreate(editor, world, previous, NULL_ENTITY);
		studio::ToolsProbe::UndoEdit(editor);
		REQUIRE(studio::ToolsProbe::CanRedo(editor));
		studio::ToolsProbe::DeleteSelection(editor, world, protectedPart);
		CHECK(studio::ToolsProbe::CanRedo(editor));
		studio::ToolsProbe::RedoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.FindFirstRoot("EarlierEdit") != NULL_ENTITY);
			CHECK(store.Alive(protectedPart));
		});
	}

	SECTION("deleting a child selected with its protected parent keeps the parent") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "ProtectedParent");
			child = store.CreateInstance(engine::scene::PartClass(), "SelectedChild");
			REQUIRE(store.SetParent(child, parent));
			store.Protect(parent);
		});
		studio::ToolsProbe::DeleteSelection(editor, world, {child, parent});
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(parent));
			CHECK_FALSE(store.Alive(child));
		});
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(parent));
			CHECK(store.FindFirstChild(parent, "SelectedChild") != NULL_ENTITY);
		});
	}
}

TEST_CASE("duplicating a selection copies each subtree once as one undo step", "[studio][tools][duplicate]") {
	SECTION("duplicating independent selections is one undo step") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::RecordWorldPart(editor, world, "Prior");
		Entity first;
		Entity second;
		editor.Universe->Enter(world, [&](Store &store) {
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
		});
		size_t publications = 0;
		size_t publishedCommands = 0;
		bool publishedInsideEntry = false;
		studio::ToolsProbe::WatchCommits(editor, [&](std::span<const studio::Command> commands) {
			++publications;
			publishedCommands += commands.size();
			publishedInsideEntry = publishedInsideEntry || editor.Universe->IsEntering();
		});
		const auto copies = studio::ToolsProbe::DuplicateSelection(editor, world, {first, second});
		REQUIRE(copies.size() == 2);
		CHECK(publications == 1);
		CHECK(publishedCommands == 2);
		CHECK_FALSE(publishedInsideEntry);
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK_FALSE(store.Alive(copies[0]));
			CHECK_FALSE(store.Alive(copies[1]));
			CHECK(store.Alive(first));
			CHECK(store.Alive(second));
		});
		CHECK(studio::ToolsProbe::NextUndo(editor) == "Prior");
	}

	SECTION("duplicating a selection joins an existing recording") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity first;
		Entity second;
		editor.Universe->Enter(world, [&](Store &store) {
			first = store.CreateInstance(engine::scene::PartClass(), "First");
			second = store.CreateInstance(engine::scene::PartClass(), "Second");
		});
		const auto recording = studio::ToolsProbe::BeginRecording(editor);
		REQUIRE(recording.has_value());
		size_t publications = 0;
		studio::ToolsProbe::WatchCommits(editor, [&](std::span<const studio::Command>) { ++publications; });
		const auto copies = studio::ToolsProbe::DuplicateSelection(editor, world, {first, second});
		REQUIRE(copies.size() == 2);
		CHECK(studio::ToolsProbe::RecordingActive(editor, *recording));
		CHECK(publications == 0);
		REQUIRE(studio::ToolsProbe::CancelRecording(editor, *recording));
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK_FALSE(store.Alive(copies[0]));
			CHECK_FALSE(store.Alive(copies[1]));
			CHECK(store.Alive(first));
			CHECK(store.Alive(second));
		});
	}

	SECTION("duplicating independent replica instances does not record history") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto authority = editor.Universe->Worlds().front();
		const auto replica = studio::ToolsProbe::StartReplica(editor, authority);
		REQUIRE(replica.IsValid());
		Entity first;
		Entity second;
		editor.Universe->Enter(replica, [&](Store &store) {
			first = store.CreatePredictedInstance(engine::scene::PartClass(), "First");
			second = store.CreatePredictedInstance(engine::scene::PartClass(), "Second");
		});
		const auto copies = studio::ToolsProbe::DuplicateSelection(editor, replica, {first, second});
		REQUIRE(copies.size() == 2);
		CHECK(Store::IsPredicted(copies[0]));
		CHECK(Store::IsPredicted(copies[1]));
		CHECK_FALSE(studio::ToolsProbe::CanUndo(editor));
	}

	SECTION("duplicating a parent and child selection copies each subtree once") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "OriginalParent");
			child = store.CreateInstance(engine::scene::PartClass(), "OriginalChild");
			REQUIRE(store.SetParent(child, parent));
		});
		std::vector<Entity> selected;
		SECTION("parent selected first") {
			selected = {parent, child};
		}
		SECTION("child selected first") {
			selected = {child, parent};
		}
		SECTION("duplicate selection handles") {
			selected = {parent, child, parent};
		}
		const auto copies = studio::ToolsProbe::DuplicateSelection(editor, world, selected);
		REQUIRE(copies.size() == 1);
		editor.Universe->Enter(world, [&](Store &store) {
			size_t originalChildren = 0;
			store.EachChild(parent, [&](Entity) { ++originalChildren; });
			CHECK(originalChildren == 1);
			const Entity duplicateChild = store.FindFirstChild(copies.front(), "OriginalChild");
			REQUIRE(duplicateChild != NULL_ENTITY);
			CHECK(duplicateChild != child);
		});
		REQUIRE(studio::ToolsProbe::CanUndo(editor));
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK_FALSE(store.Alive(copies.front()));
			CHECK(store.Alive(parent));
			CHECK(store.Alive(child));
		});
		REQUIRE(studio::ToolsProbe::CanRedo(editor));
		studio::ToolsProbe::RedoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			size_t matchingRoots = 0;
			store.EachRoot([&](Entity root) {
				if (store.InstanceNameOf(root) == Name("OriginalParent")) {
					++matchingRoots;
					CHECK(store.FindFirstChild(root, "OriginalChild") != NULL_ENTITY);
				}
			});
			CHECK(matchingRoots == 2);
			size_t originalChildren = 0;
			store.EachChild(parent, [&](Entity) { ++originalChildren; });
			CHECK(originalChildren == 1);
		});
	}

	SECTION("duplicating a selected replica hierarchy creates one predicted subtree") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto authority = editor.Universe->Worlds().front();
		const auto replica = studio::ToolsProbe::StartReplica(editor, authority);
		REQUIRE(replica.IsValid());
		Entity parent;
		Entity child;
		editor.Universe->Enter(replica, [&](Store &store) {
			parent = store.CreatePredictedInstance(engine::scene::PartClass(), "Parent");
			child = store.CreatePredictedInstance(engine::scene::PartClass(), "Child");
			REQUIRE(parent != NULL_ENTITY);
			REQUIRE(child != NULL_ENTITY);
			REQUIRE(store.SetParent(child, parent));
		});
		std::vector<Entity> selected;
		SECTION("parent selected first") {
			selected = {parent, child};
		}
		SECTION("child selected first") {
			selected = {child, parent};
		}
		const auto copies = studio::ToolsProbe::DuplicateSelection(editor, replica, selected);
		REQUIRE(copies.size() == 1);
		editor.Universe->Enter(replica, [&](Store &store) {
			CHECK(Store::IsPredicted(copies.front()));
			const Entity copiedChild = store.FindFirstChild(copies.front(), "Child");
			REQUIRE(copiedChild != NULL_ENTITY);
			CHECK(Store::IsPredicted(copiedChild));
			size_t originalChildren = 0;
			store.EachChild(parent, [&](Entity) { ++originalChildren; });
			CHECK(originalChildren == 1);
		});
	}

	SECTION("duplicating selected children across non-archivable ancestors") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity child;
		Entity intermediate = NULL_ENTITY;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			child = store.CreateInstance(engine::scene::PartClass(), "Child");
		});
		SECTION("selected parent cannot be cloned") {
			editor.Universe->Enter(world, [&](Store &store) {
				store.Set(parent, engine::ecs::NotArchivable{});
				REQUIRE(store.SetParent(child, parent));
			});
			const auto copies = studio::ToolsProbe::DuplicateSelection(editor, world, {parent, child});
			REQUIRE(copies.size() == 1);
			editor.Universe->Enter(world, [&](Store &store) {
				CHECK(store.Alive(copies.front()));
				CHECK(copies.front() != child);
				CHECK(store.ParentOf(copies.front()) == parent);
			});
		}
		SECTION("intermediate subtree cannot be cloned") {
			editor.Universe->Enter(world, [&](Store &store) {
				intermediate = store.CreateInstance(engine::scene::PartClass(), "Intermediate");
				store.Set(intermediate, engine::ecs::NotArchivable{});
				REQUIRE(store.SetParent(intermediate, parent));
				REQUIRE(store.SetParent(child, intermediate));
			});
			const auto copies = studio::ToolsProbe::DuplicateSelection(editor, world, {parent, child});
			REQUIRE(copies.size() == 2);
			editor.Universe->Enter(world, [&](Store &store) {
				CHECK(store.FindFirstChild(copies.front(), "Intermediate") == NULL_ENTITY);
				CHECK(store.ParentOf(copies.back()) == intermediate);
				CHECK(copies.back() != child);
			});
		}
	}
}

TEST_CASE("duplicating instances and worlds carries unsaved script edits", "[studio][tools][scripts]") {
	SECTION("duplicating instances includes unsaved program and shader edits") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		const Name path("Scripts/duplicate-selection.js");
		Entity parent;
		Entity program;
		Entity shader;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "SourceParent");
			program = store.CreateInstance(engine::script::ScriptClass(), "SourceProgram");
			shader = store.CreateInstance(engine::scene::ShaderScriptClass(), "SourceShader");
			REQUIRE(store.SetParent(program, parent));
			REQUIRE(store.SetParent(shader, parent));
			engine::script::SetSourcePath(store, program, path);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "saved program");
			REQUIRE(engine::scene::SetShaderSource(store, shader, "saved shader"));
		});
		studio::ToolsProbe::OpenMoveScript(editor, world, program);
		studio::ToolsProbe::OpenMoveScript(editor, world, shader);
		studio::ToolsProbe::SetLastMoveScriptText(editor, "edited shader");
		Entity source = parent;
		SECTION("program") {
			source = program;
		}
		SECTION("shader") {
			source = shader;
		}
		SECTION("parent") {}
		const Entity copy = studio::ToolsProbe::DuplicateInstance(editor, world, source);
		REQUIRE(copy != NULL_ENTITY);
		REQUIRE(copy != source);
		CHECK(studio::ToolsProbe::DuplicateScriptEditsIntact(editor));
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity copiedProgram =
				source == parent ? store.FindFirstChild(copy, "SourceProgram") : copy;
			const Entity copiedShader = source == parent ? store.FindFirstChild(copy, "SourceShader") : copy;
			if (source != shader) {
				REQUIRE(copiedProgram != NULL_ENTITY);
				std::string text;
				std::string error;
				REQUIRE(
					engine::script::ReadSource(
						store, engine::script::ActiveSourceOf(store, copiedProgram), text, error
					)
				);
				CHECK(text == "edited javascript");
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "saved program");
			}
			if (source != program) {
				REQUIRE(copiedShader != NULL_ENTITY);
				const auto *copiedSource = store.Get<engine::scene::ShaderSource>(copiedShader);
				REQUIRE(copiedSource != nullptr);
				CHECK(copiedSource->Code == "edited shader");
				const auto *originalSource = store.Get<engine::scene::ShaderSource>(shader);
				REQUIRE(originalSource != nullptr);
				CHECK(originalSource->Code == "saved shader");
			}
		});
	}

	SECTION("duplicating unsaved instances separates shared source paths") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		const Name path("Scripts/duplicate-shared.js");
		Entity parent;
		Entity first;
		Entity second;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "SharedParent");
			first = store.CreateInstance(engine::script::ScriptClass(), "First");
			second = store.CreateInstance(engine::script::ScriptClass(), "Second");
			REQUIRE(store.SetParent(first, parent));
			REQUIRE(store.SetParent(second, parent));
			engine::script::SetSourcePath(store, first, path);
			engine::script::SetSourcePath(store, second, path);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "original source");
		});
		studio::ToolsProbe::OpenMoveScript(editor, world, first);
		studio::ToolsProbe::OpenMoveScript(editor, world, second);
		studio::ToolsProbe::SetLastMoveScriptText(editor, "second edit");
		const Entity copy = studio::ToolsProbe::DuplicateInstance(editor, world, parent);
		REQUIRE(copy != parent);
		CHECK(studio::ToolsProbe::TwoScriptEditsDirty(editor));
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity copiedFirst = store.FindFirstChild(copy, "First");
			const Entity copiedSecond = store.FindFirstChild(copy, "Second");
			REQUIRE(copiedFirst != NULL_ENTITY);
			REQUIRE(copiedSecond != NULL_ENTITY);
			const Name firstPath = engine::script::ActiveSourceOf(store, copiedFirst);
			const Name secondPath = engine::script::ActiveSourceOf(store, copiedSecond);
			CHECK(firstPath != path);
			CHECK(secondPath != path);
			CHECK(firstPath != secondPath);
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, firstPath, text, error));
			CHECK(text == "edited javascript");
			REQUIRE(engine::script::ReadSource(store, secondPath, text, error));
			CHECK(text == "second edit");
			REQUIRE(engine::script::ReadSource(store, path, text, error));
			CHECK(text == "original source");
		});
	}

	SECTION("duplicate refuses changed source without leaving a copy") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		const Name path("Scripts/duplicate-conflict.js");
		Entity parent;
		Entity program;
		Entity shader;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "ConflictParent");
			program = store.CreateInstance(engine::script::ScriptClass(), "Program");
			shader = store.CreateInstance(engine::scene::ShaderScriptClass(), "Shader");
			REQUIRE(store.SetParent(program, parent));
			REQUIRE(store.SetParent(shader, parent));
			engine::script::SetSourcePath(store, program, path);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "original source");
			REQUIRE(engine::scene::SetShaderSource(store, shader, "original shader"));
		});
		studio::ToolsProbe::OpenMoveScript(editor, world, shader);
		studio::ToolsProbe::OpenMoveScript(editor, world, program);
		editor.Universe->Enter(world, [&](Store &store) {
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "changed source");
		});
		CHECK(studio::ToolsProbe::DuplicateInstance(editor, world, parent) == parent);
		CHECK(studio::ToolsProbe::TwoScriptEditsDirty(editor));
		editor.Universe->Enter(world, [&](Store &store) {
			int parents = 0;
			store.EachRoot([&](Entity root) {
				if (store.InstanceNameOf(root) == Name("ConflictParent")) ++parents;
			});
			CHECK(parents == 1);
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, path, text, error));
			CHECK(text == "changed source");
			const auto *originalShader = store.Get<engine::scene::ShaderSource>(shader);
			REQUIRE(originalShader != nullptr);
			CHECK(originalShader->Code == "original shader");
		});
	}

	SECTION("duplicating a world includes unsaved program and shader edits") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto source = editor.Universe->Worlds().front();
		const Name path("Scripts/duplicate.js");
		Entity program;
		Entity shader;
		editor.Universe->Enter(source, [&](Store &store) {
			program = store.CreateInstance(engine::script::ScriptClass(), "DuplicatedProgram");
			shader = store.CreateInstance(engine::scene::ShaderScriptClass(), "DuplicatedShader");
			engine::script::SetSourcePath(store, program, path);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "saved program");
			REQUIRE(engine::scene::SetShaderSource(store, shader, "saved shader"));
		});
		studio::ToolsProbe::OpenMoveScript(editor, source, program);
		studio::ToolsProbe::OpenMoveScript(editor, source, shader);
		studio::ToolsProbe::SetLastMoveScriptText(editor, "edited shader");
		const auto copyName = Name(std::string(editor.Universe->NameOf(source).Text()) + " 2");
		SECTION("both edits are copied") {
			REQUIRE(studio::ToolsProbe::DuplicateWorldWithEdits(editor, source));
			CHECK(studio::ToolsProbe::DuplicateScriptEditsIntact(editor));
			editor.Universe->Enter(source, [&](Store &store) {
				std::string text;
				std::string error;
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "saved program");
				const auto *shaderSource = store.Get<engine::scene::ShaderSource>(shader);
				REQUIRE(shaderSource != nullptr);
				CHECK(shaderSource->Code == "saved shader");
			});
			const auto copy = editor.Universe->Find(copyName);
			REQUIRE(copy.IsValid());
			editor.Universe->Enter(copy, [&](Store &store) {
				const Entity copiedProgram = store.FindFirstRoot("DuplicatedProgram");
				const Entity copiedShader = store.FindFirstRoot("DuplicatedShader");
				REQUIRE(copiedProgram != NULL_ENTITY);
				REQUIRE(copiedShader != NULL_ENTITY);
				std::string text;
				std::string error;
				REQUIRE(
					engine::script::ReadSource(
						store, engine::script::ActiveSourceOf(store, copiedProgram), text, error
					)
				);
				CHECK(text == "edited javascript");
				const auto *shaderSource = store.Get<engine::scene::ShaderSource>(copiedShader);
				REQUIRE(shaderSource != nullptr);
				CHECK(shaderSource->Code == "edited shader");
			});
		}
		SECTION("conflicting source refuses duplication") {
			editor.Universe->Enter(source, [&](Store &store) {
				store.ResourceMutable<engine::script::SourceCache>()->Set(path, "new program");
			});
			CHECK_FALSE(studio::ToolsProbe::DuplicateWorldWithEdits(editor, source));
			CHECK_FALSE(editor.Universe->Find(copyName).IsValid());
			CHECK(studio::ToolsProbe::DuplicateScriptEditsIntact(editor));
			editor.Universe->Enter(source, [&](Store &store) {
				std::string text;
				std::string error;
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "new program");
				const auto *shaderSource = store.Get<engine::scene::ShaderSource>(shader);
				REQUIRE(shaderSource != nullptr);
				CHECK(shaderSource->Code == "saved shader");
			});
		}
	}

	SECTION("duplicating a world preserves clean script language containers") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto source = editor.Universe->Worlds().front();
		const Name luaPath("Scripts/clean-implicit.js");
		const Name jsPath("Scripts/clean-dual.js");
		editor.Universe->Enter(source, [&](Store &store) {
			const Entity implicit = store.CreateInstance(engine::script::ScriptClass(), "Implicit");
			store.Set(implicit, engine::script::LuaSourceContainer{.Path = luaPath});
			REQUIRE(store.Get<engine::script::JavaScriptSourceContainer>(implicit) == nullptr);
			REQUIRE(store.Get<engine::script::CodeSourceContainerSelector>(implicit) == nullptr);
			const Entity dual = store.CreateInstance(engine::script::ScriptClass(), "Dual");
			store.Set(dual, engine::script::LuaSourceContainer{.Path = luaPath});
			engine::script::SetSourcePath(store, dual, jsPath);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(luaPath, "inactive luau");
			store.ResourceMutable<engine::script::SourceCache>()->Set(jsPath, "active javascript");
		});
		REQUIRE(studio::ToolsProbe::DuplicateWorldWithEdits(editor, source));
		const auto copy =
			editor.Universe->Find(Name(std::string(editor.Universe->NameOf(source).Text()) + " 2"));
		REQUIRE(copy.IsValid());
		editor.Universe->Enter(copy, [&](Store &store) {
			const Entity implicit = store.FindFirstRoot("Implicit");
			const Entity dual = store.FindFirstRoot("Dual");
			REQUIRE(implicit != NULL_ENTITY);
			REQUIRE(dual != NULL_ENTITY);
			CHECK(engine::script::ActiveLanguageOf(store, implicit) == engine::script::Language::Luau);
			CHECK(store.Get<engine::script::JavaScriptSourceContainer>(implicit) == nullptr);
			const auto *lua = store.Get<engine::script::LuaSourceContainer>(dual);
			const auto *js = store.Get<engine::script::JavaScriptSourceContainer>(dual);
			REQUIRE(lua != nullptr);
			REQUIRE(js != nullptr);
			CHECK(lua->Path == luaPath);
			CHECK(js->Path == jsPath);
			CHECK(engine::script::ActiveLanguageOf(store, dual) == engine::script::Language::JavaScript);
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
			CHECK(text == "inactive luau");
		});
	}
}

TEST_CASE("play stop restores script tabs without aliasing", "[studio][tools][scripts]") {
	SECTION("play stop keeps same-named shader tabs distinct") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity first;
		Entity second;
		Entity firstParent;
		editor.Universe->Enter(world, [&](Store &store) {
			engine::scene::InstallServices(store);
			firstParent = store.CreateInstance(engine::scene::PartClass(), "First");
			const Entity secondParent = store.CreateInstance(engine::scene::PartClass(), "Second");
			first = store.CreateInstance(engine::scene::ShaderScriptClass(), "Shared");
			second = store.CreateInstance(engine::scene::ShaderScriptClass(), "Shared");
			REQUIRE(store.SetParent(first, firstParent));
			REQUIRE(store.SetParent(second, secondParent));
		});
		studio::ToolsProbe::OpenTab(editor, world, first);
		studio::ToolsProbe::OpenTab(editor, world, second);
		REQUIRE(studio::ToolsProbe::ScriptCount(editor) == 2);
		REQUIRE(studio::ToolsProbe::StartServer(editor, world));
		SECTION("history rebuilds an open instance during the run") {
			studio::ToolsProbe::MarkFirstScriptDirty(editor);
			studio::ToolsProbe::DeleteSelection(editor, world, firstParent);
			studio::ToolsProbe::UndoEdit(editor);
			CHECK(studio::ToolsProbe::ScriptAt(editor, 0) != first);
		}
		SECTION("no edits during the run") {}
		studio::ToolsProbe::StopWorld(editor, world);
		const auto restoredWorld = editor.Universe->Worlds().front();
		const Entity restoredFirst = studio::ToolsProbe::ScriptAt(editor, 0);
		const Entity restoredSecond = studio::ToolsProbe::ScriptAt(editor, 1);
		CHECK(restoredFirst != restoredSecond);
		editor.Universe->Enter(restoredWorld, [&](Store &store) {
			REQUIRE(store.Alive(restoredFirst));
			REQUIRE(store.Alive(restoredSecond));
			CHECK(store.InstanceNameOf(store.ParentOf(restoredFirst)) == Name("First"));
			CHECK(store.InstanceNameOf(store.ParentOf(restoredSecond)) == Name("Second"));
		});
	}

	SECTION("script recovery does not alias cleared or destroyed instances") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity original = studio::ToolsProbe::FirstScriptInstance(editor);
		Entity replacement;
		editor.Universe->Enter(world, [&](Store &store) {
			store.DestroyInstance(original);
			REQUIRE_FALSE(store.Alive(original));
			replacement = store.CreateInstance(engine::script::ScriptClass(), "Replacement");
			REQUIRE(replacement != NULL_ENTITY);
		});
		SECTION("after an external deletion") {
			studio::ToolsProbe::RebindTabs(editor);
			CHECK(studio::ToolsProbe::FirstScriptInstance(editor) == original);
			CHECK(studio::ToolsProbe::FirstScriptInstance(editor) != replacement);
		}
		SECTION("after clearing history") {
			studio::ToolsProbe::ClearHistoryAndTrack(editor, world, replacement);
			studio::ToolsProbe::RebindTabs(editor);
			CHECK(studio::ToolsProbe::FirstScriptInstance(editor) == original);
			CHECK(studio::ToolsProbe::FirstScriptInstance(editor) != replacement);
		}
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
	}

	SECTION("play stop restores a tab opened after undo during the run") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		Entity original;
		editor.Universe->Enter(world, [&](Store &store) {
			engine::scene::InstallServices(store);
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			original = store.CreateInstance(engine::scene::ShaderScriptClass(), "Shader");
			REQUIRE(store.SetParent(original, parent));
		});
		REQUIRE(studio::ToolsProbe::StartServer(editor, world));
		SECTION("a second run retains other-world history") {
			const auto other = editor.Universe->Create({.Name = Name("other-run")});
			editor.Universe->Enter(other, [&](Store &store) { engine::scene::InstallServices(store); });
			REQUIRE(studio::ToolsProbe::StartServer(editor, other));
		}
		SECTION("one run") {}
		studio::ToolsProbe::DeleteSelection(editor, world, parent);
		studio::ToolsProbe::UndoEdit(editor);
		Entity rebuilt;
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity restoredParent = store.FindFirstRoot("Parent");
			REQUIRE(restoredParent != NULL_ENTITY);
			rebuilt = store.FindFirstChild(restoredParent, "Shader");
			REQUIRE(rebuilt != NULL_ENTITY);
			CHECK(rebuilt != original);
		});
		studio::ToolsProbe::OpenTab(editor, world, rebuilt);
		REQUIRE(studio::ToolsProbe::ScriptCount(editor) == 1);
		studio::ToolsProbe::CloseTab(editor, 0);
		studio::ToolsProbe::OpenTab(editor, world, rebuilt);
		REQUIRE(studio::ToolsProbe::ScriptCount(editor) == 1);
		studio::ToolsProbe::StopWorld(editor, world);
		const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(editor.Universe->Worlds().front(), [&](Store &store) {
			REQUIRE(store.Alive(restored));
			CHECK(store.InstanceNameOf(store.ParentOf(restored)) == Name("Parent"));
		});
	}

	SECTION("play stop keeps an absent reopened tab across another run") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		editor.Universe->Enter(world, [&](Store &store) {
			engine::scene::InstallServices(store);
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
			const Entity shader = store.CreateInstance(engine::scene::ShaderScriptClass(), "Shader");
			REQUIRE(store.SetParent(shader, parent));
		});
		REQUIRE(studio::ToolsProbe::StartServer(editor, world));
		studio::ToolsProbe::DeleteSelection(editor, world, parent);
		studio::ToolsProbe::UndoEdit(editor);
		Entity rebuilt;
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity restoredParent = store.FindFirstRoot("Parent");
			REQUIRE(restoredParent != NULL_ENTITY);
			rebuilt = store.FindFirstChild(restoredParent, "Shader");
			REQUIRE(rebuilt != NULL_ENTITY);
		});
		studio::ToolsProbe::OpenTab(editor, world, rebuilt);
		studio::ToolsProbe::MarkFirstScriptDirty(editor);
		studio::ToolsProbe::DeleteSelection(editor, world, rebuilt);
		const auto other = editor.Universe->Create({.Name = Name("other-run")});
		editor.Universe->Enter(other, [&](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::StartServer(editor, other));
		studio::ToolsProbe::StopWorld(editor, world);
		const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(editor.Universe->Worlds().front(), [&](Store &store) {
			REQUIRE(store.Alive(restored));
			CHECK(store.InstanceNameOf(store.ParentOf(restored)) == Name("Parent"));
		});
	}
}

TEST_CASE(
	"undo, redo and cancel restore unsaved script tabs before listeners run",
	"[studio][tools][scripts][plugins]"
) {
	SECTION("undo restores an unsaved descendant script tab") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) { REQUIRE(store.SetParent(script, parent)); });
		studio::ToolsProbe::DeleteSelection(editor, world, parent);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		studio::ToolsProbe::UndoEdit(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(restored));
			CHECK(store.IsA(restored, engine::script::ScriptClass()));
		});
		studio::ToolsProbe::RedoEdit(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		editor.Universe->Enter(world, [&](Store &store) { CHECK_FALSE(store.Alive(restored)); });
		studio::ToolsProbe::UndoEdit(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		const Entity restoredAgain = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(restoredAgain));
			CHECK(store.IsA(restoredAgain, engine::script::ScriptClass()));
		});
	}

	SECTION("redo creation restores an unsaved script tab") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		studio::ToolsProbe::RecordCreate(editor, world, script, NULL_ENTITY);
		studio::ToolsProbe::UndoEdit(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		editor.Universe->Enter(world, [&](Store &store) { REQUIRE_FALSE(store.Alive(script)); });
		studio::ToolsProbe::RedoEdit(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(restored));
			CHECK(store.IsA(restored, engine::script::ScriptClass()));
		});
	}

	SECTION("redo creation reconnects an unsaved descendant tab") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) { REQUIRE(store.SetParent(script, parent)); });
		studio::ToolsProbe::RecordCreate(editor, world, parent, script);
		studio::ToolsProbe::DeleteSelection(editor, world, parent);
		studio::ToolsProbe::UndoEdit(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		const Entity afterDeleteUndo = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) { REQUIRE(store.Alive(afterDeleteUndo)); });
		studio::ToolsProbe::UndoEdit(editor);
		editor.Universe->Enter(world, [&](Store &store) { REQUIRE_FALSE(store.Alive(afterDeleteUndo)); });
		studio::ToolsProbe::RedoEdit(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(store.Alive(restored));
			CHECK(store.IsA(restored, engine::script::ScriptClass()));
		});
	}

	SECTION("redo listeners see the restored unsaved script tab") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		studio::ToolsProbe::RecordCreate(editor, world, script, NULL_ENTITY);
		studio::ToolsProbe::UndoEdit(editor);

		bool invoked = false;
		bool aliveDuringListener = false;
		studio::ToolsProbe::WatchRedo(editor, [&] {
			invoked = true;
			const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
			editor.Universe->Enter(world, [&](Store &store) { aliveDuringListener = store.Alive(restored); });
		});
		studio::ToolsProbe::RedoEdit(editor);
		CHECK(invoked);
		CHECK(aliveDuringListener);
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
	}

	SECTION("plugin heartbeat redo reconnects an unsaved descendant before listeners") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		const auto plugin = config.Root / "plugins" / "history-heartbeat";
		std::filesystem::create_directories(plugin);
		std::ofstream(plugin / "plugin.json") << R"({"name":"History Heartbeat"})";
		std::ofstream(plugin / "main.luau") << "local done = false\n"
											   "game:GetService('RunService').Heartbeat:Connect(function()\n"
											   "  if done then return end\n"
											   "  done = true\n"
											   "  ChangeHistoryService:Redo()\n"
											   "end)\n";
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		Entity parent;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) { REQUIRE(store.SetParent(script, parent)); });
		studio::ToolsProbe::RecordCreate(editor, world, parent, script);
		studio::ToolsProbe::UndoEdit(editor);
		REQUIRE(studio::ToolsProbe::CanRedo(editor));
		studio::ToolsProbe::LoadStudioPlugins(editor);
		SECTION("outside a world entry") {
			bool invoked = false;
			bool liveDuringListener = false;
			studio::ToolsProbe::WatchRedo(editor, [&] {
				invoked = true;
				const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
				editor.Universe->Enter(world, [&](Store &store) {
					liveDuringListener = store.Alive(restored);
				});
			});
			studio::ToolsProbe::PumpStudioPlugins(editor);
			CHECK_FALSE(studio::ToolsProbe::CanRedo(editor));
			CHECK(invoked);
			CHECK(liveDuringListener);
			CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
			const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
			editor.Universe->Enter(world, [&](Store &store) {
				CHECK(store.Alive(restored));
				CHECK(store.IsA(restored, engine::script::ScriptClass()));
			});
		}
		SECTION("inside a world entry") {
			REQUIRE(studio::ToolsProbe::FirstScriptHasRecovery(editor));
			const Entity before = studio::ToolsProbe::FirstScriptInstance(editor);
			bool invoked = false;
			bool listenerInsideEntry = false;
			bool liveDuringListener = false;
			studio::ToolsProbe::WatchRedo(editor, [&] {
				invoked = true;
				listenerInsideEntry = editor.Universe->IsEntering();
				if (!listenerInsideEntry) {
					const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
					editor.Universe->Enter(world, [&](Store &store) {
						liveDuringListener = store.Alive(restored);
					});
				}
			});
			editor.Universe->Enter(world, [&](Store &) { studio::ToolsProbe::PumpStudioPlugins(editor); });
			CHECK(studio::ToolsProbe::CanRedo(editor));
			CHECK_FALSE(invoked);
			CHECK(studio::ToolsProbe::FirstScriptHasRecovery(editor));
			CHECK(studio::ToolsProbe::FirstScriptInstance(editor) == before);
			studio::ToolsProbe::PumpStudioPlugins(editor);
			CHECK_FALSE(studio::ToolsProbe::CanRedo(editor));
			CHECK(invoked);
			CHECK_FALSE(listenerInsideEntry);
			CHECK(liveDuringListener);
			CHECK(studio::ToolsProbe::FirstScriptHasRecovery(editor));
			const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
			editor.Universe->Enter(world, [&](Store &store) { CHECK(store.Alive(restored)); });
		}
	}

	SECTION("plugin history waits for a safe point and resumes its caller") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		const auto plugin = config.Root / "plugins" / "history-resume";
		std::filesystem::create_directories(plugin);
		std::ofstream(plugin / "plugin.json") << R"({"name":"History Resume"})";
		// Two redos: the first has something to redo, the second does not and
		// raises where it waited. Each leaves a marker once it resumes.
		std::ofstream(plugin / "main.luau")
			<< "local beats = 0\n"
			   "local function mark(name)\n"
			   "  local folder = Instance.new('Folder')\n"
			   "  folder.Name = name\n"
			   "  folder.Parent = workspace\n"
			   "end\n"
			   "game:GetService('RunService').Heartbeat:Connect(function()\n"
			   "  beats += 1\n"
			   "  if beats > 2 then return end\n"
			   "  local ok = pcall(function() ChangeHistoryService:Redo() end)\n"
			   "  mark((if ok then 'redone-' else 'refused-') .. beats)\n"
			   "end)\n";
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		Entity parent;
		editor.Universe->Enter(world, [&](Store &store) {
			engine::scene::InstallServices(store);
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(world, [&](Store &store) { REQUIRE(store.SetParent(script, parent)); });
		studio::ToolsProbe::RecordCreate(editor, world, parent, script);
		studio::ToolsProbe::UndoEdit(editor);
		REQUIRE(studio::ToolsProbe::CanRedo(editor));
		studio::ToolsProbe::LoadStudioPlugins(editor);
		const auto marked = [&](std::string_view name) {
			bool found = false;
			editor.Universe->Enter(world, [&](Store &store) {
				const Entity workspace = engine::scene::WorkspaceOf(store);
				found = workspace != NULL_ENTITY && store.FindFirstChild(workspace, name) != NULL_ENTITY;
			});
			return found;
		};

		// The heartbeat asks inside the plugin's own call. The redo runs once the
		// beat has returned, and the caller is still waiting for its answer.
		bool invoked = false;
		bool insideEntry = true;
		studio::ToolsProbe::WatchRedo(editor, [&] {
			invoked = true;
			insideEntry = editor.Universe->IsEntering();
		});
		studio::ToolsProbe::PumpStudioPlugins(editor);
		CHECK(invoked);
		CHECK_FALSE(insideEntry);
		CHECK_FALSE(studio::ToolsProbe::CanRedo(editor));
		CHECK_FALSE(marked("redone-1"));
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));

		// It resumes at the next beat, which asks again with nothing left to redo.
		studio::ToolsProbe::PumpStudioPlugins(editor);
		CHECK(marked("redone-1"));
		CHECK_FALSE(marked("refused-2"));
		studio::ToolsProbe::PumpStudioPlugins(editor);
		CHECK(marked("refused-2"));
	}

	SECTION("startup history listeners see restored unsaved scripts") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		const auto plugin = config.Root / "plugins" / "history-startup";
		std::filesystem::create_directories(plugin);
		std::ofstream(plugin / "plugin.json") << R"({"name":"History Startup"})";
		std::ofstream(plugin / "main.luau") << "ChangeHistoryService:Redo()\n";
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		Entity parent;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity sibling = studio::ToolsProbe::ScriptAt(editor, 1);
		const auto other = editor.Universe->Create({.Name = Name("history-other")});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, other);
		const Entity otherScript = studio::ToolsProbe::ScriptAt(editor, 2);
		editor.Universe->Enter(world, [&](Store &store) {
			REQUIRE(store.SetParent(script, parent));
			REQUIRE(store.SetParent(sibling, parent));
		});
		studio::ToolsProbe::RecordCreate(editor, world, parent, script);
		studio::ToolsProbe::UndoEdit(editor);
		REQUIRE(studio::ToolsProbe::CanRedo(editor));
		bool invoked = false;
		bool liveDuringListener = false;
		bool siblingDuringListener = false;
		studio::ToolsProbe::WatchRedo(editor, [&] {
			invoked = true;
			const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
			const Entity restoredSibling = studio::ToolsProbe::ScriptAt(editor, 1);
			editor.Universe->Enter(world, [&](Store &store) {
				liveDuringListener = store.Alive(restored);
				siblingDuringListener = store.Alive(restoredSibling) && restoredSibling != restored &&
										store.ParentOf(restored) == store.ParentOf(restoredSibling);
			});
		});
		studio::ToolsProbe::LoadStudioPlugins(editor);
		CHECK_FALSE(studio::ToolsProbe::CanRedo(editor));
		CHECK(invoked);
		CHECK(liveDuringListener);
		CHECK(siblingDuringListener);
		CHECK(studio::ToolsProbe::ScriptAt(editor, 2) == otherScript);
		for (size_t index = 0; index < 3; ++index)
			CHECK(studio::ToolsProbe::UnsavedAt(editor, index));
	}

	SECTION("cancel listeners see the restored unsaved script tab") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		const auto recording = studio::ToolsProbe::BeginRecording(editor);
		REQUIRE(recording);
		studio::ToolsProbe::DeleteSelection(editor, world, script);

		bool invoked = false;
		bool aliveDuringListener = false;
		studio::ToolsProbe::WatchFinish(editor, [&] {
			invoked = true;
			const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
			editor.Universe->Enter(world, [&](Store &store) { aliveDuringListener = store.Alive(restored); });
		});
		REQUIRE(studio::ToolsProbe::CancelEditorRecording(editor, *recording));
		CHECK(invoked);
		CHECK(aliveDuringListener);
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
	}
}

TEST_CASE(
	"keybind capture and configured shortcuts act only where they are meant to",
	"[studio][tools][shortcuts][palette][input]"
) {
	SECTION("Escape clears a shortcut unless it has modifiers") {
		Context context;
		TemporaryConfig config;
		struct RestoreBindings {
			std::vector<studio::Chord> Keys;
			RestoreBindings() {
				for (const auto &binding : studio::Keybinds::All())
					Keys.push_back(binding.Keys);
			}
			~RestoreBindings() {
				auto bindings = studio::Keybinds::All();
				for (size_t index = 0; index < Keys.size(); index++)
					bindings[index].Keys = Keys[index];
			}
		} restore;
		studio::Editor editor;
		studio::Keybinds::Set(studio::Action::Duplicate, studio::Chord{ImGuiKey_F23});
		studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
		const auto frame = [&]() {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize({1000, 700}, ImGuiCond_Always);
			ImGui::Begin("Preferences###Studio Settings");
			studio::ToolsProbe::DrawKeybindSettings(editor);
			ImGui::End();
			studio::ToolsProbe::FinishKeybindCapture(editor);
			ImGui::Render();
		};
		frame();
		studio::Chord expected;
		SECTION("plain Escape clears the binding") {}
		SECTION("Control Escape is captured") {
			ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
			expected = studio::Chord{ImGuiKey_Escape, true};
		}
		SECTION("Shift Escape is captured") {
			ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true);
			expected = studio::Chord{ImGuiKey_Escape, false, true};
		}
		SECTION("Alt Escape is captured") {
			ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, true);
			expected = studio::Chord{ImGuiKey_Escape, false, false, true};
		}
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
		frame();
		// A chord with a modifier binds once its keys are let go.
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
		ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
		ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false);
		ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, false);
		frame();
		CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == expected);
	}

	SECTION("Shift held on the way to Shift+P binds Shift+P") {
		Context context;
		TemporaryConfig config;
		struct RestoreBindings {
			std::vector<studio::Chord> Keys;
			RestoreBindings() {
				for (const auto &binding : studio::Keybinds::All())
					Keys.push_back(binding.Keys);
			}
			~RestoreBindings() {
				auto bindings = studio::Keybinds::All();
				for (size_t index = 0; index < Keys.size(); index++)
					bindings[index].Keys = Keys[index];
			}
		} restore;
		studio::Editor editor;
		studio::Keybinds::Set(studio::Action::Duplicate, studio::Chord{ImGuiKey_F23});
		studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
		const auto frame = [&]() {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize({1000, 700}, ImGuiCond_Always);
			ImGui::Begin("Preferences###Studio Settings");
			studio::ToolsProbe::DrawKeybindSettings(editor);
			ImGui::End();
			studio::ToolsProbe::FinishKeybindCapture(editor);
			ImGui::Render();
		};
		frame();
		// A backend reports Shift as the left key and as imgui's mod key.
		ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftShift, true);
		ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true);
		frame();
		frame();
		CHECK(studio::ToolsProbe::CapturingKeybind(editor));
		CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == studio::Chord{ImGuiKey_F23});
		ImGui::GetIO().AddKeyEvent(ImGuiKey_P, true);
		frame();
		CHECK(studio::ToolsProbe::CapturingKeybind(editor));
		ImGui::GetIO().AddKeyEvent(ImGuiKey_P, false);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftShift, false);
		ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false);
		frame();
		frame();
		CHECK_FALSE(studio::ToolsProbe::CapturingKeybind(editor));
		CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == studio::Chord{ImGuiKey_P, false, true});
		CHECK(studio::Keybinds::Of(studio::Action::Duplicate).Text() == "Shift+P");
	}

	SECTION("typing a keybind search does not replace a shortcut being captured") {
		Context context;
		TemporaryConfig config;
		struct RestoreBindings {
			std::vector<studio::Chord> Keys;
			RestoreBindings() {
				for (const auto &binding : studio::Keybinds::All())
					Keys.push_back(binding.Keys);
			}
			~RestoreBindings() {
				auto bindings = studio::Keybinds::All();
				for (size_t index = 0; index < Keys.size(); index++)
					bindings[index].Keys = Keys[index];
			}
		} restore;
		studio::Editor editor;
		const studio::Chord original{ImGuiKey_F23};
		studio::Keybinds::Set(studio::Action::Duplicate, original);
		studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
		const auto frame = [&](bool focusSearch) {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize({1000, 700}, ImGuiCond_Always);
			ImGui::Begin("Preferences###Studio Settings");
			if (focusSearch) ImGui::SetKeyboardFocusHere();
			studio::ToolsProbe::DrawKeybindSettings(editor);
			ImGui::End();
			studio::ToolsProbe::FinishKeybindCapture(editor);
			ImGui::Render();
		};
		frame(true);
		frame(false);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_D, true);
		ImGui::GetIO().AddInputCharactersUTF8("d");
		frame(false);
		REQUIRE(studio::ToolsProbe::KeybindFilter(editor) == "d");
		CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == original);
	}

	SECTION("keybind capture ignores its activation key and closing modal") {
		Context context;
		TemporaryConfig config;
		struct RestoreBindings {
			std::vector<studio::Chord> Keys;
			RestoreBindings() {
				for (const auto &binding : studio::Keybinds::All())
					Keys.push_back(binding.Keys);
			}
			~RestoreBindings() {
				auto bindings = studio::Keybinds::All();
				for (size_t index = 0; index < Keys.size(); index++)
					bindings[index].Keys = Keys[index];
			}
		} restore;
		studio::Editor editor;
		const studio::Chord original{ImGuiKey_F23};
		studio::Keybinds::Set(studio::Action::Duplicate, original);
		const auto frame = [&](bool modalAtStart, bool activate = false) {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize({1000, 700}, ImGuiCond_Always);
			ImGui::SetNextWindowFocus();
			ImGui::Begin("Preferences###Studio Settings");
			studio::ToolsProbe::DrawKeybindSettings(editor);
			if (activate) studio::ToolsProbe::StartRebindingThisFrame(editor, studio::Action::Duplicate);
			ImGui::End();
			studio::ToolsProbe::FinishKeybindCapture(editor, modalAtStart);
			ImGui::Render();
		};
		frame(false);
		SECTION("keyboard activation does not bind Enter") {
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
			frame(false, true);
			CHECK(studio::ToolsProbe::CapturingKeybind(editor));
			CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == original);
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
			frame(false);
			ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, true);
			frame(false);
			ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, false);
			frame(false);
			CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == studio::Chord{ImGuiKey_F24});
		}
		SECTION("closing a modal does not unbind on Escape") {
			studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
			frame(true);
			CHECK_FALSE(studio::ToolsProbe::CapturingKeybind(editor));
			CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == original);
		}
	}

	SECTION("keybind capture ends when preferences loses focus or closes") {
		Context context;
		TemporaryConfig config;
		struct RestoreBindings {
			std::vector<studio::Chord> Keys;
			RestoreBindings() {
				for (const auto &binding : studio::Keybinds::All())
					Keys.push_back(binding.Keys);
			}
			~RestoreBindings() {
				auto bindings = studio::Keybinds::All();
				for (size_t index = 0; index < Keys.size(); index++)
					bindings[index].Keys = Keys[index];
			}
		} restore;
		studio::Editor editor;
		const studio::Chord original{ImGuiKey_F23};
		studio::Keybinds::Set(studio::Action::Duplicate, original);
		SECTION("another window receives keyboard focus") {
			const auto frame = [&](bool focusOther) {
				ImGui::NewFrame();
				ImGui::SetNextWindowSize({1000, 700}, ImGuiCond_Always);
				if (!focusOther) ImGui::SetNextWindowFocus();
				ImGui::Begin("Preferences###Studio Settings");
				studio::ToolsProbe::DrawKeybindSettings(editor);
				ImGui::End();
				if (focusOther) ImGui::SetNextWindowFocus();
				ImGui::Begin("Other panel");
				ImGui::End();
				studio::ToolsProbe::FinishKeybindCapture(editor);
				ImGui::Render();
			};
			frame(false);
			studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
			frame(true);
			ImGui::GetIO().AddKeyEvent(ImGuiKey_D, true);
			frame(true);
			CHECK_FALSE(studio::ToolsProbe::CapturingKeybind(editor));
			CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == original);
		}
		SECTION("another window receives focus in the same frame as a key") {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize({1000, 700}, ImGuiCond_Always);
			ImGui::SetNextWindowFocus();
			ImGui::Begin("Preferences###Studio Settings");
			studio::ToolsProbe::DrawKeybindSettings(editor);
			ImGui::End();
			studio::ToolsProbe::FinishKeybindCapture(editor);
			ImGui::Render();
			studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
			ImGui::GetIO().AddKeyEvent(ImGuiKey_D, true);
			ImGui::NewFrame();
			ImGui::Begin("Preferences###Studio Settings");
			studio::ToolsProbe::DrawKeybindSettings(editor);
			ImGui::End();
			ImGui::SetNextWindowFocus();
			ImGui::Begin("Other panel");
			ImGui::End();
			studio::ToolsProbe::FinishKeybindCapture(editor);
			ImGui::Render();
			CHECK(studio::Keybinds::Of(studio::Action::Duplicate) == original);
		}
		SECTION("preferences is closed") {
			studio::ToolsProbe::ShowPreferences(editor, false);
			studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawPreferences(editor);
			ImGui::Render();
			CHECK_FALSE(studio::ToolsProbe::CapturingKeybind(editor));
		}
		SECTION("preferences is collapsed") {
			studio::ToolsProbe::ShowPreferences(editor, true);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawPreferences(editor);
			ImGui::Render();
			studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
			ImGui::NewFrame();
			ImGui::SetNextWindowCollapsed(true, ImGuiCond_Always);
			studio::ToolsProbe::DrawPreferences(editor);
			ImGui::Render();
			const ImGuiWindow *preferences = ImGui::FindWindowByName("Preferences###Studio Settings");
			REQUIRE(preferences != nullptr);
			REQUIRE(preferences->Collapsed);
			CHECK_FALSE(studio::ToolsProbe::CapturingKeybind(editor));
		}
	}

	SECTION("preferences keep the tab strip fixed and remember each page scroll") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::ShowPreferences(editor, true);
		const auto draw = [&] {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(300, 220), ImGuiCond_Always);
			studio::ToolsProbe::DrawPreferences(editor);
			ImGui::Render();
		};
		for (int frame = 0; frame < 3; frame++)
			draw();
		ImGuiWindow *preferences = ImGui::FindWindowByName("Preferences###Studio Settings");
		REQUIRE(preferences != nullptr);
		ImGuiTabBar *bar = ImGui::GetCurrentContext()->TabBars.GetByKey(preferences->GetID("##settings"));
		REQUIRE(bar != nullptr);
		REQUIRE(bar->Tabs.Size == 7);
		CHECK((bar->Flags & ImGuiTabBarFlags_FittingPolicyScroll) != 0);
		CHECK(bar->ScrollButtonEnabled);
		REQUIRE(preferences->DC.ChildWindows.Size == 1);
		ImGuiWindow *general = preferences->DC.ChildWindows.front();
		REQUIRE(general->ScrollMax.y > 60.0f);
		const float stripTop = bar->BarRect.Min.y;
		ImGui::SetScrollY(general, 60.0f);
		draw();
		CHECK(general->Scroll.y == 60.0f);
		CHECK(preferences->Scroll.y == 0.0f);
		CHECK(bar->BarRect.Min.y == stripTop);
		CHECK(general->Pos.y >= bar->BarRect.Max.y);
		ImGui::TabBarQueueFocus(bar, &bar->Tabs[1]);
		for (int frame = 0; frame < 3; frame++)
			draw();
		REQUIRE(preferences->DC.ChildWindows.Size == 1);
		ImGuiWindow *appearance = preferences->DC.ChildWindows.front();
		REQUIRE(appearance != general);
		CHECK(appearance->Scroll.y == 0.0f);
		REQUIRE(appearance->ScrollMax.y > 90.0f);
		ImGui::SetScrollY(appearance, 90.0f);
		draw();
		CHECK(appearance->Scroll.y == 90.0f);
		ImGui::TabBarQueueFocus(bar, &bar->Tabs[0]);
		for (int frame = 0; frame < 3; frame++)
			draw();
		CHECK(general->Active);
		CHECK(general->Scroll.y == 60.0f);
		CHECK(bar->BarRect.Min.y == stripTop);
		ImGui::TabBarQueueFocus(bar, &bar->Tabs[1]);
		for (int frame = 0; frame < 3; frame++)
			draw();
		CHECK(appearance->Scroll.y == 90.0f);
		CHECK(preferences->ScrollMax.y == 0.0f);
		studio::ToolsProbe::StartRebinding(editor, studio::Action::Duplicate);
		draw();
		CHECK_FALSE(studio::ToolsProbe::CapturingKeybind(editor));
		ImGui::TabBarQueueFocus(bar, &bar->Tabs[6]);
		for (int frame = 0; frame < 3; frame++)
			draw();
		REQUIRE(preferences->DC.ChildWindows.Size == 1);
		ImGuiWindow *keybinds = preferences->DC.ChildWindows.front();
		REQUIRE(keybinds->DC.ChildWindows.Size == 1);
		ImGuiWindow *table = keybinds->DC.ChildWindows.front();
		CHECK(table->Size.y > 0.0f);
		CHECK(table->ScrollMax.y > 0.0f);
		CHECK(table->Size.y < keybinds->Size.y);
	}

	SECTION("graph shortcuts leave the world selection untouched") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity part = NULL_ENTITY;
		editor.Universe->Enter(world, [&](Store &store) {
			part = store.CreateInstance(engine::scene::PartClass(), "Selected part");
		});
		studio::ToolsProbe::SelectInstance(editor, world, part);
		const auto deleteBinding = studio::Keybinds::Of(studio::Action::Delete);
		const auto duplicateBinding = studio::Keybinds::Of(studio::Action::Duplicate);
		const auto priorScope = studio::Keybinds::CurrentScope();
		studio::Keybinds::Set(studio::Action::Delete, {ImGuiKey_Delete});
		studio::Keybinds::Set(studio::Action::Duplicate, {ImGuiKey_D, true});

		{
			auto [canvas, graph] = studio::ToolsProbe::RenderGraph(editor);
			REQUIRE(graph
						->Apply(
							engine::ang::edit::AddNode{
								{.Id = "shadow", .Def = "render.pass.shadow", .Position = {60.0f, 60.0f}}
							}
						)
						.Ok);
			canvas->GraphChanged();
			canvas->Select({"shadow"});
			const auto frame = [&](ImGuiKey key, bool down, bool control) {
				auto &io = ImGui::GetIO();
				io.AddMousePosEvent(200.0f, 200.0f);
				io.AddKeyEvent(ImGuiMod_Ctrl, control);
				io.AddKeyEvent(key, down);
				ImGui::NewFrame();
				ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
				ImGui::SetNextWindowSize(ImVec2(700.0f, 500.0f));
				ImGui::Begin("Render Pipeline");
				ImGui::BeginChild("canvas", ImVec2(500.0f, 400.0f));
				ImGui::SetWindowFocus();
				engine::ui::NodeGraphCanvas("##render-pipeline-graph", *canvas);
				ImGui::EndChild();
				ImGui::End();
				studio::ToolsProbe::ResolveFocusedViewport(editor);
				studio::ToolsProbe::DrawShortcuts(editor);
				ImGui::Render();
			};
			frame(ImGuiKey_D, false, false);
			frame(ImGuiKey_D, true, true);
			CHECK(graph->Nodes().size() == 2);
			CHECK(studio::ToolsProbe::IsSelected(editor, part));
			frame(ImGuiKey_D, false, false);
			frame(ImGuiKey_Delete, true, false);
			CHECK(graph->Nodes().size() == 1);
			CHECK(studio::ToolsProbe::IsSelected(editor, part));
			editor.Universe->Enter(world, [&](Store &store) { CHECK(store.Alive(part)); });
			frame(ImGuiKey_Delete, false, false);
			canvas->Select({});
			frame(ImGuiKey_Delete, true, false);
			CHECK(graph->Nodes().size() == 1);
			CHECK(studio::ToolsProbe::IsSelected(editor, part));
			editor.Universe->Enter(world, [&](Store &store) { CHECK(store.Alive(part)); });
			frame(ImGuiKey_Delete, false, false);
		}
		{
			// The Image Composer canvas is an angview View; its keys stay on the canvas too.
			auto &composer = studio::ToolsProbe::ImageComposer(editor);
			auto &canvas = studio::ImageComposerCanvas(composer);
			canvas.Select({composer.Graph.Nodes().front().Id});
			const auto frame = [&](ImGuiKey key, bool down, bool control) {
				auto &io = ImGui::GetIO();
				io.AddMousePosEvent(200.0f, 200.0f);
				io.AddKeyEvent(ImGuiMod_Ctrl, control);
				io.AddKeyEvent(key, down);
				ImGui::NewFrame();
				ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
				ImGui::SetNextWindowSize(ImVec2(700.0f, 500.0f));
				ImGui::Begin("Image Composer");
				ImGui::BeginChild("canvas", ImVec2(500.0f, 400.0f));
				ImGui::SetWindowFocus();
				studio::DrawImageComposerCanvas(composer);
				ImGui::EndChild();
				ImGui::End();
				studio::ToolsProbe::ResolveFocusedViewport(editor);
				studio::ToolsProbe::DrawShortcuts(editor);
				ImGui::Render();
			};
			frame(ImGuiKey_D, false, false);
			frame(ImGuiKey_D, true, true);
			CHECK(composer.Graph.Nodes().size() == 2);
			CHECK(studio::ToolsProbe::IsSelected(editor, part));
			frame(ImGuiKey_D, false, false);
			frame(ImGuiKey_Delete, true, false);
			CHECK(composer.Graph.Nodes().size() == 1);
			CHECK(studio::ToolsProbe::IsSelected(editor, part));
			editor.Universe->Enter(world, [&](Store &store) { CHECK(store.Alive(part)); });
			frame(ImGuiKey_Delete, false, false);
			canvas.Select({});
			frame(ImGuiKey_Delete, true, false);
			CHECK(composer.Graph.Nodes().size() == 1);
			editor.Universe->Enter(world, [&](Store &store) { CHECK(store.Alive(part)); });
			frame(ImGuiKey_Delete, false, false);
		}
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
		ImGui::NewFrame();
		ImGui::SetNextWindowFocus();
		ImGui::Begin("Explorer");
		ImGui::End();
		studio::ToolsProbe::ResolveFocusedViewport(editor);
		studio::ToolsProbe::DrawShortcuts(editor);
		ImGui::Render();
		editor.Universe->Enter(world, [&](Store &store) { CHECK_FALSE(store.Alive(part)); });

		// A viewport shows the same selection as the tree, so Delete works there.
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
		ImGui::NewFrame();
		ImGui::Render();
		Entity second = NULL_ENTITY;
		editor.Universe->Enter(world, [&](Store &store) {
			second = store.CreateInstance(engine::scene::PartClass(), "Viewport part");
		});
		studio::ToolsProbe::SelectInstance(editor, world, second);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
		ImGui::NewFrame();
		studio::Keybinds::SetScope(studio::Scope::Viewport);
		studio::ToolsProbe::DrawShortcuts(editor);
		ImGui::Render();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
		editor.Universe->Enter(world, [&](Store &store) { CHECK_FALSE(store.Alive(second)); });

		studio::Keybinds::Set(studio::Action::Delete, deleteBinding);
		studio::Keybinds::Set(studio::Action::Duplicate, duplicateBinding);
		studio::Keybinds::SetScope(priorScope);
	}

	SECTION("configured heap and preferences shortcuts open their panels") {
		Context context;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PreparePanelShortcuts(editor);
		const auto bindings = studio::Keybinds::All();
		std::vector<studio::Chord> originalChords;
		for (const auto &binding : bindings)
			originalChords.push_back(binding.Keys);
		const auto oldScope = studio::Keybinds::CurrentScope();
		studio::Keybinds::Set(studio::Action::ShowHeap, studio::Chord{ImGuiKey_F23});
		studio::Keybinds::Set(studio::Action::ShowPreferences, studio::Chord{ImGuiKey_F24});
		studio::Keybinds::SetScope(studio::Scope::Global);
		const auto draw = [&]() {
			ImGui::NewFrame();
			studio::ToolsProbe::DrawShortcuts(editor);
			ImGui::Render();
		};
		draw();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F23, true);
		draw();
		CHECK(studio::ToolsProbe::HeapVisible(editor));
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F23, false);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, true);
		draw();
		CHECK(studio::ToolsProbe::SettingsVisible(editor));
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, false);
		draw();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F23, true);
		draw();
		CHECK_FALSE(studio::ToolsProbe::HeapVisible(editor));
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F23, false);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, true);
		draw();
		CHECK_FALSE(studio::ToolsProbe::SettingsVisible(editor));
		for (size_t i = 0; i < bindings.size(); ++i)
			bindings[i].Keys = originalChords[i];
		studio::Keybinds::SetScope(oldScope);
	}

	SECTION("a key saved for a plugin widget works once the plugin runs, and a panel key toggles") {
		Context context;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto oldScope = studio::Keybinds::CurrentScope();
		studio::Keybinds::SetScope(studio::Scope::Global);

		// Read before the rows exist, as start-up does.
		TemporaryConfig config;
		const std::filesystem::path path = studio::ConfigPath("late-keybinds.ini");
		{
			std::ofstream out(path, std::ios::trunc);
			out << "plugin.test_late.panel = F21\n";
		}
		REQUIRE(studio::Keybinds::Load(path));

		const auto press = [&](ImGuiKey key) {
			ImGui::GetIO().AddKeyEvent(key, true);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawShortcuts(editor);
			ImGui::Render();
			ImGui::GetIO().AddKeyEvent(key, false);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawShortcuts(editor);
			ImGui::Render();
		};
		press(ImGuiKey_F21);
		CHECK(studio::Keybinds::Find("plugin.test_late.panel") == nullptr);

		studio::LoadedCppPlugin plugin;
		plugin.Manifest.Id = "test late";
		plugin.Manifest.Name = "Test Late";
		studio::PluginWidget widget;
		widget.Id = "panel";
		widget.Title = "Late Panel";
		plugin.Widgets.push_back(std::move(widget));
		studio::ToolsProbe::AddPlugin(editor, plugin);

		// Not running yet, so it has no row and its key does nothing.
		press(ImGuiKey_F21);
		CHECK(studio::Keybinds::Find("plugin.test_late.panel") == nullptr);

		// The first frame it runs gives it the row and the saved key.
		plugin.Running = true;
		press(ImGuiKey_F22);
		REQUIRE(studio::Keybinds::Find("plugin.test_late.panel") != nullptr);
		press(ImGuiKey_F21);
		CHECK(plugin.Widgets.front().Open);
		press(ImGuiKey_F21);
		CHECK_FALSE(plugin.Widgets.front().Open);

		// A panel with no `Action` toggles once per press.
		REQUIRE(studio::Keybinds::Set("panel.history", studio::Chord{ImGuiKey_F23}));
		const bool history = studio::ToolsProbe::HistoryVisible(editor);
		ImGui::NewFrame();
		ImGui::Render();
		press(ImGuiKey_F23);
		CHECK(studio::ToolsProbe::HistoryVisible(editor) != history);

		plugin.Running = false;
		press(ImGuiKey_F21);
		CHECK_FALSE(plugin.Widgets.front().Open);

		studio::ToolsProbe::ClearPlugins(editor);
		studio::Keybinds::Set("plugin.test_late.panel", {});
		studio::Keybinds::Set("panel.history", {});
		studio::Keybinds::SetScope(oldScope);
	}

	SECTION("Escape closes the command palette with no matches") {
		Context context;
		studio::Editor editor;
		studio::ToolsProbe::OpenPalette(editor);
		const auto frame = [&] {
			ImGui::NewFrame();
			ImGui::Begin("palette host");
			studio::ToolsProbe::DrawPalette(editor);
			ImGui::End();
			ImGui::Render();
		};
		frame();
		frame();
		auto &io = ImGui::GetIO();
		io.AddInputCharactersUTF8("zzzz-unmatched-query");
		frame();
		REQUIRE(studio::ToolsProbe::PaletteQuery(editor) == "zzzz-unmatched-query");
		io.AddKeyEvent(ImGuiKey_Escape, true);
		frame();
		io.AddKeyEvent(ImGuiKey_Escape, false);
		frame();
		CHECK_FALSE(studio::ToolsProbe::PaletteOpen(editor));
	}
}

TEST_CASE("deleting and moving instances keeps their unsaved script tabs", "[studio][tools][scripts]") {
	SECTION("deleting an instance keeps same-ID scripts in other worlds") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto first = editor.Universe->Worlds().front();
		const auto second = editor.Universe->Create({.Name = Name("other")});
		Entity firstInstance;
		editor.Universe->Enter(first, [&](Store &store) {
			firstInstance = store.CreateInstance(engine::scene::PartClass(), "Part");
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, second);
		const Entity secondInstance = studio::ToolsProbe::FirstScriptInstance(editor);
		REQUIRE(firstInstance == secondInstance);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		studio::ToolsProbe::DeleteSelection(editor, first, firstInstance);
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
	}

	SECTION("deleting a script retains its unsaved editor buffer") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		studio::ToolsProbe::DeleteSelection(editor, world, script);
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
		editor.Universe->Enter(world, [&](Store &store) { CHECK_FALSE(store.Alive(script)); });
	}

	SECTION("deleting a parent closes a clean descendant script tab") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity parent;
		editor.Universe->Enter(world, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "Parent");
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		studio::ToolsProbe::MarkFirstScriptClean(editor);
		editor.Universe->Enter(world, [&](Store &store) { REQUIRE(store.SetParent(script, parent)); });
		studio::ToolsProbe::DeleteSelection(editor, world, parent);
		CHECK(studio::ToolsProbe::ScriptCount(editor) == 0);
	}

	SECTION("moving a subtree preserves an unsaved descendant script") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto source = editor.Universe->Worlds().front();
		const auto target = editor.Universe->Create({.Name = Name("script-move-target")});
		Entity parent;
		editor.Universe->Enter(source, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "ScriptParent");
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(
				Name("Scripts/runtime-only.luau"), "saved source"
			);
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, source);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		editor.Universe->Enter(source, [&](Store &store) { REQUIRE(store.SetParent(script, parent)); });
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		CHECK_FALSE(
			studio::ToolsProbe::MoveScriptParent(editor, source, parent, engine::world::WorldId(123456))
		);
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
		editor.Universe->Enter(source, [&](Store &store) {
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, Name("Scripts/runtime-only.luau"), text, error));
			CHECK(text == "saved source");
		});
		REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, parent, target));
		editor.Universe->Enter(target, [&](Store &store) {
			const Entity moved = store.FindFirstRoot("ScriptParent");
			REQUIRE(moved != NULL_ENTITY);
			const Entity movedScript = store.FindFirstChild(moved, "RuntimeOnly");
			REQUIRE(movedScript != NULL_ENTITY);
			std::string text;
			std::string error;
			REQUIRE(
				engine::script::ReadSource(
					store, engine::script::ActiveSourceOf(store, movedScript), text, error
				)
			);
			CHECK(text == "unsaved source");
		});
	}

	SECTION("moving scripts preserves conflicting source paths and edits") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto source = editor.Universe->Worlds().front();
		const auto target = editor.Universe->Create({.Name = Name("script-move-conflict")});
		const Name path("Scripts/runtime-only.luau");
		Entity parent;
		editor.Universe->Enter(source, [&](Store &store) {
			parent = store.CreateInstance(engine::scene::PartClass(), "ScriptParent");
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "saved source");
		});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, source);
		const Entity first = studio::ToolsProbe::LastMoveScriptInstance(editor);
		editor.Universe->Enter(source, [&](Store &store) { REQUIRE(store.SetParent(first, parent)); });

		SECTION("target source is different") {
			Entity targetScript;
			editor.Universe->Enter(target, [&](Store &store) {
				targetScript = store.CreateInstance(engine::script::ScriptClass(), "Existing");
				engine::script::SetSourcePath(store, targetScript, path);
				if (store.Resource<engine::script::SourceCache>() == nullptr)
					store.SetResource(engine::script::SourceCache{});
				store.ResourceMutable<engine::script::SourceCache>()->Set(path, "target source");
			});
			REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, parent, target));
			editor.Universe->Enter(target, [&](Store &store) {
				std::string text;
				std::string error;
				CHECK(store.Alive(targetScript));
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "target source");
				const Entity moved = store.FindFirstRoot("ScriptParent");
				REQUIRE(moved != NULL_ENTITY);
				const Entity script = store.FindFirstChild(moved, "RuntimeOnly");
				REQUIRE(script != NULL_ENTITY);
				REQUIRE(
					engine::script::ReadSource(
						store, engine::script::ActiveSourceOf(store, script), text, error
					)
				);
				CHECK(text == "unsaved source");
			});
		}
		SECTION("source path changes after opening the tab") {
			const Name newPath("Scripts/renamed.luau");
			editor.Universe->Enter(source, [&](Store &store) {
				engine::script::SetSourcePath(store, first, newPath);
				store.ResourceMutable<engine::script::SourceCache>()->Set(newPath, "renamed source");
			});
			CHECK_FALSE(studio::ToolsProbe::MoveScriptParent(editor, source, parent, target));
			CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
			editor.Universe->Enter(source, [&](Store &store) {
				CHECK(store.Alive(first));
				CHECK(engine::script::ActiveSourceOf(store, first) == newPath);
				std::string text;
				std::string error;
				REQUIRE(engine::script::ReadSource(store, newPath, text, error));
				CHECK(text == "renamed source");
			});
			editor.Universe->Enter(target, [&](Store &store) {
				CHECK(store.FindFirstRoot("ScriptParent") == NULL_ENTITY);
			});
		}

		SECTION("dirty target tab does not later alter the moved script") {
			editor.Universe->Enter(target, [&](Store &store) {
				if (store.Resource<engine::script::SourceCache>() == nullptr)
					store.SetResource(engine::script::SourceCache{});
				store.ResourceMutable<engine::script::SourceCache>()->Set(path, "unsaved source");
			});
			studio::ToolsProbe::OpenRuntimeOnlyScript(editor, target);
			studio::ToolsProbe::SetLastMoveScriptText(editor, "target unsaved source");
			REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, parent, target));
			REQUIRE(studio::ToolsProbe::SaveFirstScript(editor));
			editor.Universe->Enter(target, [&](Store &store) {
				const Entity moved = store.FindFirstRoot("ScriptParent");
				REQUIRE(moved != NULL_ENTITY);
				const Entity script = store.FindFirstChild(moved, "RuntimeOnly");
				REQUIRE(script != NULL_ENTITY);
				std::string text;
				std::string error;
				REQUIRE(
					engine::script::ReadSource(
						store, engine::script::ActiveSourceOf(store, script), text, error
					)
				);
				CHECK(text == "unsaved source");
				REQUIRE(engine::script::ReadSource(store, path, text, error));
				CHECK(text == "target unsaved source");
			});
		}
		SECTION("both languages originally share one path") {
			editor.Universe->Enter(source, [&](Store &store) {
				store.Set(first, engine::script::JavaScriptSourceContainer{.Path = path});
				store.Set(
					first,
					engine::script::CodeSourceContainerSelector{
						.Active = engine::script::Language::JavaScript
					}
				);
			});
			REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, parent, target));
			editor.Universe->Enter(target, [&](Store &store) {
				const Entity moved = store.FindFirstRoot("ScriptParent");
				REQUIRE(moved != NULL_ENTITY);
				const Entity script = store.FindFirstChild(moved, "RuntimeOnly");
				REQUIRE(script != NULL_ENTITY);
				const auto *lua = store.Get<engine::script::LuaSourceContainer>(script);
				const auto *js = store.Get<engine::script::JavaScriptSourceContainer>(script);
				REQUIRE(lua != nullptr);
				REQUIRE(js != nullptr);
				std::string text;
				std::string error;
				REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
				CHECK(text == "unsaved source");
				REQUIRE(engine::script::ReadSource(store, js->Path, text, error));
				CHECK(text == "saved source");
				CHECK(
					engine::script::ActiveLanguageOf(store, script) == engine::script::Language::JavaScript
				);
			});
		}
		SECTION("inactive language source is retained") {
			const Name jsPath("Scripts/active.js");
			editor.Universe->Enter(source, [&](Store &store) {
				engine::script::SetSourcePath(store, first, jsPath);
				store.ResourceMutable<engine::script::SourceCache>()->Set(jsPath, "javascript source");
			});
			studio::ToolsProbe::MarkFirstScriptClean(editor);
			REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, parent, target));
			editor.Universe->Enter(target, [&](Store &store) {
				const Entity moved = store.FindFirstRoot("ScriptParent");
				REQUIRE(moved != NULL_ENTITY);
				const Entity script = store.FindFirstChild(moved, "RuntimeOnly");
				REQUIRE(script != NULL_ENTITY);
				const auto *lua = store.Get<engine::script::LuaSourceContainer>(script);
				REQUIRE(lua != nullptr);
				std::string text;
				std::string error;
				REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
				CHECK(text == "saved source");
				REQUIRE(
					engine::script::ReadSource(
						store, engine::script::ActiveSourceOf(store, script), text, error
					)
				);
				CHECK(text == "javascript source");
			});
		}
		SECTION("active language changes after opening the tab") {
			const Name jsPath("Scripts/switched.js");
			editor.Universe->Enter(source, [&](Store &store) {
				engine::script::SetSourcePath(store, first, jsPath);
				store.ResourceMutable<engine::script::SourceCache>()->Set(jsPath, "javascript source");
			});
			REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, parent, target));
			editor.Universe->Enter(target, [&](Store &store) {
				const Entity moved = store.FindFirstRoot("ScriptParent");
				REQUIRE(moved != NULL_ENTITY);
				const Entity script = store.FindFirstChild(moved, "RuntimeOnly");
				REQUIRE(script != NULL_ENTITY);
				CHECK(engine::script::ActiveSourceOf(store, script) == jsPath);
				const auto *lua = store.Get<engine::script::LuaSourceContainer>(script);
				REQUIRE(lua != nullptr);
				std::string text;
				std::string error;
				REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
				CHECK(text == "unsaved source");
				REQUIRE(engine::script::ReadSource(store, jsPath, text, error));
				CHECK(text == "javascript source");
			});
		}
		SECTION("dirty scripts share a source path") {
			studio::ToolsProbe::OpenRuntimeOnlyScript(editor, source);
			const Entity second = studio::ToolsProbe::LastMoveScriptInstance(editor);
			studio::ToolsProbe::SetLastMoveScriptText(editor, "second unsaved source");
			editor.Universe->Enter(source, [&](Store &store) { REQUIRE(store.SetParent(second, parent)); });
			REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, parent, target));
			editor.Universe->Enter(target, [&](Store &store) {
				const Entity moved = store.FindFirstRoot("ScriptParent");
				REQUIRE(moved != NULL_ENTITY);
				bool firstText = false;
				bool secondText = false;
				store.EachChild(moved, [&](Entity child) {
					std::string text;
					std::string error;
					REQUIRE(
						engine::script::ReadSource(
							store, engine::script::ActiveSourceOf(store, child), text, error
						)
					);
					firstText |= text == "unsaved source";
					secondText |= text == "second unsaved source";
				});
				CHECK(firstText);
				CHECK(secondText);
			});
		}
	}

	SECTION("moving a pathless dirty script after changing language preserves both bodies") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto source = editor.Universe->Worlds().front();
		const auto target = editor.Universe->Create({.Name = Name("pathless-target")});
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, source, false);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		const Name jsPath("Scripts/switched.js");
		editor.Universe->Enter(source, [&](Store &store) {
			engine::script::SetSourcePath(store, script, jsPath);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(jsPath, "javascript source");
		});
		REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, script, target));
		editor.Universe->Enter(target, [&](Store &store) {
			const Entity moved = store.FindFirstRoot("RuntimeOnly");
			REQUIRE(moved != NULL_ENTITY);
			CHECK(engine::script::ActiveLanguageOf(store, moved) == engine::script::Language::JavaScript);
			const auto *lua = store.Get<engine::script::LuaSourceContainer>(moved);
			REQUIRE(lua != nullptr);
			CHECK(lua->Path.IsValid());
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
			CHECK(text == "unsaved source");
			REQUIRE(engine::script::ReadSource(store, jsPath, text, error));
			CHECK(text == "javascript source");
		});
	}

	SECTION("moving a JavaScript tab with a shared language path preserves both bodies") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto source = editor.Universe->Worlds().front();
		const auto target = editor.Universe->Create({.Name = Name("shared-language-target")});
		const Name path("Scripts/shared.js");
		Entity script;
		editor.Universe->Enter(source, [&](Store &store) {
			script = store.CreateInstance(engine::script::ScriptClass(), "SharedScript");
			engine::script::SetSourcePath(store, script, path);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "original source");
		});
		studio::ToolsProbe::OpenMoveScript(editor, source, script);
		editor.Universe->Enter(source, [&](Store &store) {
			store.Set(script, engine::script::LuaSourceContainer{.Path = path});
			store.Set(
				script, engine::script::CodeSourceContainerSelector{.Active = engine::script::Language::Luau}
			);
		});
		REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, script, target));
		editor.Universe->Enter(target, [&](Store &store) {
			const Entity moved = store.FindFirstRoot("SharedScript");
			REQUIRE(moved != NULL_ENTITY);
			const auto *lua = store.Get<engine::script::LuaSourceContainer>(moved);
			const auto *js = store.Get<engine::script::JavaScriptSourceContainer>(moved);
			REQUIRE(lua != nullptr);
			REQUIRE(js != nullptr);
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
			CHECK(text == "original source");
			REQUIRE(engine::script::ReadSource(store, js->Path, text, error));
			CHECK(text == "edited javascript");
			CHECK(engine::script::ActiveLanguageOf(store, moved) == engine::script::Language::Luau);
		});
	}

	SECTION("moving an implicit Luau script preserves its language and containers") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto source = editor.Universe->Worlds().front();
		const auto target = editor.Universe->Create({.Name = Name("implicit-language-target")});
		const Name path("Scripts/implicit.js");
		Entity script;
		editor.Universe->Enter(source, [&](Store &store) {
			script = store.CreateInstance(engine::script::ScriptClass(), "ImplicitLanguage");
			store.Set(script, engine::script::LuaSourceContainer{.Path = path});
			REQUIRE(store.Get<engine::script::CodeSourceContainerSelector>(script) == nullptr);
			REQUIRE(store.Get<engine::script::JavaScriptSourceContainer>(script) == nullptr);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "luau body");
		});
		REQUIRE(studio::ToolsProbe::MoveScriptParent(editor, source, script, target));
		editor.Universe->Enter(target, [&](Store &store) {
			const Entity moved = store.FindFirstRoot("ImplicitLanguage");
			REQUIRE(moved != NULL_ENTITY);
			CHECK(engine::script::ActiveLanguageOf(store, moved) == engine::script::Language::Luau);
			CHECK(store.Get<engine::script::JavaScriptSourceContainer>(moved) == nullptr);
			const auto *lua = store.Get<engine::script::LuaSourceContainer>(moved);
			REQUIRE(lua != nullptr);
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
			CHECK(text == "luau body");
		});
	}

	SECTION("refused deletion keeps a protected script tab") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		studio::ToolsProbe::MarkFirstScriptClean(editor);
		editor.Universe->Enter(world, [&](Store &store) { store.Protect(script); });
		studio::ToolsProbe::DeleteSelection(editor, world, script);
		CHECK(studio::ToolsProbe::ScriptCount(editor) == 1);
		editor.Universe->Enter(world, [&](Store &store) { CHECK(store.Alive(script)); });
	}
}

TEST_CASE("script tabs keep their own completion and hover", "[studio][tools][scripts]") {
	SECTION("closing another script tab keeps the active script") {
		studio::Editor editor;
		studio::ToolsProbe::PrepareScriptTabs(editor, 4, 2);
		studio::ToolsProbe::CloseScriptTab(editor, 0);
		CHECK(studio::ToolsProbe::ActiveScript(editor) == 1);
		CHECK(studio::ToolsProbe::ActiveScriptText(editor) == "2");
		studio::ToolsProbe::CloseScriptTab(editor, 2);
		CHECK(studio::ToolsProbe::ActiveScriptText(editor) == "2");
		studio::ToolsProbe::CloseScriptTab(editor, 1);
		CHECK(studio::ToolsProbe::ActiveScript(editor) == 0);
		studio::ToolsProbe::CloseScriptTab(editor, 0);
		CHECK(studio::ToolsProbe::ActiveScript(editor) == -1);
	}

	SECTION("an inactive script does not close another script's completion") {
		Context context;
		studio::Editor editor;
		studio::OpenScript active;
		active.Instance = Entity(1);
		active.Path = Name("Scripts/first.luau");
		active.Text = "prin";
		active.Edit.Active = true;
		active.Edit.Caret = 4;
		studio::OpenScript inactive;
		inactive.Instance = Entity(2);
		inactive.Path = Name("Scripts/second.luau");
		studio::ToolsProbe::UpdateCompletion(editor, active, true);
		REQUIRE(studio::ToolsProbe::CompletionOpen(editor));
		studio::ToolsProbe::UpdateCompletion(editor, inactive, false);
		CHECK(studio::ToolsProbe::CompletionOpen(editor));
		active.Edit.Active = false;
		inactive.Edit.Active = true;
		inactive.Edit.Caret = 4;
		inactive.Text = "func";
		studio::ToolsProbe::UpdateCompletion(editor, inactive, false);
		CHECK(studio::ToolsProbe::CompletionOpen(editor));
		CHECK(studio::ToolsProbe::CompletionContains(editor, "function"));
		CHECK_FALSE(studio::ToolsProbe::CompletionContains(editor, "print"));
	}

	SECTION("closing a script retires only its own completion") {
		studio::Editor editor;
		studio::ToolsProbe::PrepareScriptTabs(editor, 2, 0);
		studio::ToolsProbe::SeedCompletionOwner(editor, 0);
		studio::ToolsProbe::CloseScriptTab(editor, 1);
		CHECK(studio::ToolsProbe::CompletionOpen(editor));
		CHECK(studio::ToolsProbe::ScriptHoverWord(editor) == "cached");
		studio::ToolsProbe::CloseScriptTab(editor, 0);
		CHECK_FALSE(studio::ToolsProbe::CompletionOpen(editor));
		CHECK(studio::ToolsProbe::ScriptHoverWord(editor).empty());
	}

	SECTION("completion in one script does not hide another script's hover") {
		Context context;
		studio::Editor editor;
		studio::ToolsProbe::PrepareScriptTabs(editor, 2, 0);
		studio::ToolsProbe::SeedCompletionOwner(editor, 0);
		studio::OpenScript other;
		other.Instance = Entity(2);
		other.Path = Name("Scripts/other.luau");
		other.Text = "print";
		auto &io = ImGui::GetIO();
		io.AddMousePosEvent(30, 30);
		ImGui::NewFrame();
		ImGui::Begin("hover test");
		studio::ToolsProbe::DrawScriptHover(editor, other, ImVec2(20, 20));
		CHECK(studio::ToolsProbe::ScriptHoverWord(editor) == "print");
		studio::OpenScript owner;
		owner.Instance = Entity(1);
		owner.Path = Name("Scripts/owner.luau");
		owner.Text = "print";
		studio::ToolsProbe::DrawScriptHover(editor, owner, ImVec2(20, 20));
		CHECK(studio::ToolsProbe::ScriptHoverWord(editor) == "print");
		ImGui::End();
		ImGui::Render();
	}

	SECTION("script hover cache follows the selected world") {
		Context context;
		studio::Editor editor;
		editor.Universe = std::make_unique<engine::world::Universe>();
		const auto jsWorld = editor.Universe->Create({.Name = Name("hover-js")});
		const auto luaWorld = editor.Universe->Create({.Name = Name("hover-lua")});
		studio::OpenScript js;
		studio::OpenScript lua;
		const auto create = [&](auto world, Name path, studio::OpenScript &tab) {
			tab.World = world;
			tab.Path = path;
			tab.Text = "let";
			editor.Universe->Enter(world, [&](Store &store) {
				tab.Instance = store.CreateInstance(engine::script::ScriptClass(), "Script");
				engine::script::SetSourcePath(store, tab.Instance, path);
			});
		};
		create(jsWorld, Name("Scripts/a.js"), js);
		create(luaWorld, Name("Scripts/a.luau"), lua);
		REQUIRE(js.Instance == lua.Instance);
		auto &io = ImGui::GetIO();
		io.AddMousePosEvent(30, 30);
		ImGui::NewFrame();
		ImGui::Begin("hover world test");
		studio::ToolsProbe::DrawScriptHover(editor, js, ImVec2(20, 20));
		REQUIRE_FALSE(studio::ToolsProbe::ScriptHoverText(editor).empty());
		studio::ToolsProbe::DrawScriptHover(editor, lua, ImVec2(20, 20));
		CHECK(studio::ToolsProbe::ScriptHoverText(editor).empty());
		ImGui::End();
		ImGui::Render();
	}

	SECTION("new game retires script popup and hover state") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareScriptTabs(editor, 1, 0);
		studio::ToolsProbe::SeedCompletionOwner(editor, 0);
		studio::ToolsProbe::RequestNew(editor);
		REQUIRE(studio::ToolsProbe::PendingDiscard(editor));
		studio::ToolsProbe::Discard(editor);
		CHECK_FALSE(studio::ToolsProbe::CompletionOpen(editor));
		CHECK(studio::ToolsProbe::ScriptHoverWord(editor).empty());
	}

	SECTION("opening a game retires script popup and hover state") {
		Context context;
		TemporaryConfig config;
		const auto path = config.Root / "replacement.agame";
		engine::world::Universe source;
		source.Create({.Name = Name("replacement")});
		std::string error;
		REQUIRE(engine::game::SaveGame(source, Name("Replacement"), path, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareScriptTabs(editor, 1, 0);
		studio::ToolsProbe::SeedCompletionOwner(editor, 0);
		studio::ToolsProbe::RequestOpen(editor, path);
		REQUIRE(studio::ToolsProbe::PendingDiscard(editor));
		studio::ToolsProbe::Discard(editor);
		CHECK(studio::ToolsProbe::GamePath(editor) == path);
		CHECK_FALSE(studio::ToolsProbe::CompletionOpen(editor));
		CHECK(studio::ToolsProbe::ScriptHoverWord(editor).empty());
	}
}

TEST_CASE(
	"unpolled external edits are protected before destructive actions", "[studio][tools][external_conflict]"
) {
	Context context;
	TemporaryConfig config;
	studio::Editor editor;
	studio::ToolsProbe::PrepareUnsavedGame(editor);
	const auto world = editor.Universe->Worlds().front();
	studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
	auto &tab = studio::ToolsProbe::FirstScript(editor);
	tab.Text.clear();
	tab.Modified = false;
	std::string error;
	REQUIRE(
		studio::StageExternalDocument(config.Root / "external" / "source.luau", tab.Text, tab.External, error)
	);
	const auto externalPath = tab.External.Path;
	const auto originalTime = tab.External.Written;
	std::ofstream(externalPath, std::ios::binary | std::ios::trunc) << "external draft";
	std::filesystem::last_write_time(externalPath, originalTime);
	tab.ExternalCheckAt = 1e100;
	SECTION("a known conflict refuses an explicit save") {
		tab.Text = "studio draft";
		tab.Modified = true;
		tab.External.Conflict = true;
		CHECK_FALSE(studio::ToolsProbe::SaveFirstScript(editor));
		CHECK(tab.Modified);
		CHECK(tab.Text == "studio draft");
	}
	SECTION("an unpolled conflict refuses export") {
		tab.Text = "studio draft";
		tab.Modified = true;
		CHECK_FALSE(studio::ToolsProbe::ExportWorld(editor, config.Root / "out.aworld"));
		CHECK(tab.External.Conflict);
		CHECK(tab.Text == "studio draft");
	}
	SECTION("an unpolled conflict refuses a cross-world move") {
		tab.Text = "studio draft";
		tab.Modified = true;
		const auto target = editor.Universe->Create({.Name = Name("target")});
		const Entity instance = tab.Instance;
		CHECK_FALSE(studio::ToolsProbe::MoveScriptParent(editor, world, instance, target));
		CHECK(tab.External.Conflict);
		editor.Universe->Enter(world, [&](const Store &store) { CHECK(store.Alive(instance)); });
	}
	SECTION("scene duplication includes an unpolled external draft") {
		REQUIRE(studio::ToolsProbe::DuplicateWorldWithEdits(editor, world));
		CHECK(tab.Modified);
		CHECK(tab.Text == "external draft");
		const auto copy = editor.Universe->Find(Name("unsaved-scene 2"));
		REQUIRE(copy.IsValid());
		editor.Universe->Enter(copy, [&](const Store &store) {
			std::string text;
			std::string readError;
			REQUIRE(engine::script::ReadSource(store, Name("Scripts/runtime-only.luau"), text, readError));
			CHECK(text == "external draft");
		});
	}
	SECTION("unreadable external documents prevent saving") {
		std::filesystem::remove(externalPath);
		CHECK_FALSE(studio::ToolsProbe::SaveGame(editor, config.Root / "game.agame"));
		CHECK(tab.External.Active());
		CHECK_FALSE(std::filesystem::exists(config.Root / "game.agame"));
	}
	SECTION("an unpolled external draft requests confirmation before a new game") {
		studio::ToolsProbe::MarkGameClean(editor);
		studio::ToolsProbe::RequestNew(editor);
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		REQUIRE(studio::ToolsProbe::ScriptCount(editor) == 1);
		CHECK(tab.Modified);
		CHECK(tab.Text == "external draft");
	}
	SECTION("closing a conflicting tab retains both drafts") {
		tab.Text = "studio draft";
		tab.Modified = true;
		studio::ToolsProbe::ShowScriptTabs(editor);
		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(600, 300), ImGuiCond_Once);
			studio::ToolsProbe::DrawScripts(editor);
			ImGui::Render();
		};
		frame(ImVec2(-1, -1), false);
		frame(ImVec2(-1, -1), false);
		ImGuiWindow *window = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (std::string_view(candidate->Name).starts_with("RuntimeOnly") &&
				(candidate->Flags & ImGuiWindowFlags_ChildWindow) == 0)
				window = candidate;
		}
		REQUIRE(window != nullptr);
		const ImVec2 close(
			window->Pos.x + window->Size.x - ImGui::GetStyle().FramePadding.x - ImGui::GetFontSize() * 0.5f,
			window->Pos.y + window->TitleBarHeight * 0.5f
		);
		frame(close, false);
		frame(close, true);
		frame(close, false);
		REQUIRE(studio::ToolsProbe::ScriptCount(editor) == 1);
		CHECK(tab.External.Conflict);
		CHECK(tab.Text == "studio draft");
		std::ifstream external(externalPath);
		std::string text;
		std::getline(external, text);
		CHECK(text == "external draft");
	}
	SECTION("closing a clean-looking tab saves an unpolled external draft") {
		studio::ToolsProbe::ShowScriptTabs(editor);
		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(600, 300), ImGuiCond_Once);
			studio::ToolsProbe::DrawScripts(editor);
			ImGui::Render();
		};
		frame(ImVec2(-1, -1), false);
		frame(ImVec2(-1, -1), false);
		ImGuiWindow *window = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (std::string_view(candidate->Name).starts_with("RuntimeOnly") &&
				(candidate->Flags & ImGuiWindowFlags_ChildWindow) == 0)
				window = candidate;
		}
		REQUIRE(window != nullptr);
		const ImVec2 close(
			window->Pos.x + window->Size.x - ImGui::GetStyle().FramePadding.x - ImGui::GetFontSize() * 0.5f,
			window->Pos.y + window->TitleBarHeight * 0.5f
		);
		frame(close, false);
		frame(close, true);
		frame(close, false);
		CHECK(studio::ToolsProbe::ScriptCount(editor) == 0);
		editor.Universe->Enter(world, [&](const Store &store) {
			std::string text;
			std::string readError;
			REQUIRE(engine::script::ReadSource(store, Name("Scripts/runtime-only.luau"), text, readError));
			CHECK(text == "external draft");
		});
	}
}

TEST_CASE(
	"saving a script tab never overwrites a source it did not read", "[studio][tools][scripts][script_save]"
) {
	SECTION("saving a pathless tab after a language switch preserves both bodies") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world, false);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		const Name jsPath("Scripts/switched.js");
		editor.Universe->Enter(world, [&](Store &store) {
			engine::script::SetSourcePath(store, script, jsPath);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(jsPath, "javascript source");
		});
		REQUIRE(studio::ToolsProbe::SaveFirstScript(editor));
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(engine::script::ActiveLanguageOf(store, script) == engine::script::Language::JavaScript);
			const auto *lua = store.Get<engine::script::LuaSourceContainer>(script);
			REQUIRE(lua != nullptr);
			CHECK(lua->Path.IsValid());
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
			CHECK(text == "unsaved source");
			REQUIRE(engine::script::ReadSource(store, jsPath, text, error));
			CHECK(text == "javascript source");
		});
	}

	SECTION("saving a tab with a shared path preserves the other language") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		const Name path("Scripts/shared.js");
		Entity script;
		editor.Universe->Enter(world, [&](Store &store) {
			script = store.CreateInstance(engine::script::ScriptClass(), "SharedScript");
			engine::script::SetSourcePath(store, script, path);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(path, "original source");
		});
		studio::ToolsProbe::OpenMoveScript(editor, world, script);
		editor.Universe->Enter(world, [&](Store &store) {
			store.Set(script, engine::script::LuaSourceContainer{.Path = path});
			store.Set(
				script, engine::script::CodeSourceContainerSelector{.Active = engine::script::Language::Luau}
			);
		});
		REQUIRE(studio::ToolsProbe::SaveFirstScript(editor));
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(engine::script::ActiveLanguageOf(store, script) == engine::script::Language::Luau);
			const auto *lua = store.Get<engine::script::LuaSourceContainer>(script);
			const auto *js = store.Get<engine::script::JavaScriptSourceContainer>(script);
			REQUIRE(lua != nullptr);
			REQUIRE(js != nullptr);
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, lua->Path, text, error));
			CHECK(text == "original source");
			REQUIRE(engine::script::ReadSource(store, js->Path, text, error));
			CHECK(text == "edited javascript");
		});
	}

	SECTION("saving a stale source tab preserves a newly assigned program") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		const Name newPath("Scripts/reassigned.luau");
		editor.Universe->Enter(world, [&](Store &store) {
			engine::script::SetSourcePath(store, script, newPath);
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(newPath, "reassigned source");
		});
		CHECK_FALSE(studio::ToolsProbe::SaveFirstScript(editor));
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
		editor.Universe->Enter(world, [&](Store &store) {
			CHECK(engine::script::ActiveSourceOf(store, script) == newPath);
			std::string text;
			std::string error;
			REQUIRE(engine::script::ReadSource(store, newPath, text, error));
			CHECK(text == "reassigned source");
		});
	}

	SECTION("source changed while a dirty tab is open is not overwritten") {
		const auto exercise = [](bool shader) {
			Context context;
			TemporaryConfig config;
			engine::scene::RegisterSceneClasses();
			studio::Editor editor;
			studio::ToolsProbe::PrepareUnsavedGame(editor);
			const auto source = editor.Universe->Worlds().front();
			const auto target = editor.Universe->Create({.Name = Name("changed-source-target")});
			const Name path("Scripts/changed.js");
			Entity script;
			editor.Universe->Enter(source, [&](Store &store) {
				script = store.CreateInstance(
					shader ? engine::scene::ShaderScriptClass() : engine::script::ScriptClass(),
					"EditedSource"
				);
				if (shader)
					REQUIRE(engine::scene::SetShaderSource(store, script, "original source"));
				else {
					engine::script::SetSourcePath(store, script, path);
					if (store.Resource<engine::script::SourceCache>() == nullptr)
						store.SetResource(engine::script::SourceCache{});
					store.ResourceMutable<engine::script::SourceCache>()->Set(path, "original source");
				}
			});
			studio::ToolsProbe::OpenMoveScript(editor, source, script);
			editor.Universe->Enter(source, [&](Store &store) {
				if (shader)
					REQUIRE(engine::scene::SetShaderSource(store, script, "new source"));
				else
					store.ResourceMutable<engine::script::SourceCache>()->Set(path, "new source");
			});
			SECTION("save") {
				CHECK_FALSE(studio::ToolsProbe::SaveFirstScript(editor));
			}
			SECTION("move") {
				CHECK_FALSE(studio::ToolsProbe::MoveScriptParent(editor, source, script, target));
				editor.Universe->Enter(target, [&](Store &store) {
					CHECK(store.FindFirstRoot("EditedSource") == NULL_ENTITY);
				});
			}
			CHECK(studio::ToolsProbe::MoveScriptEditIntact(editor));
			editor.Universe->Enter(source, [&](Store &store) {
				CHECK(store.Alive(script));
				if (shader) {
					const auto *sourceRow = store.Get<engine::scene::ShaderSource>(script);
					REQUIRE(sourceRow != nullptr);
					CHECK(sourceRow->Code == "new source");
				} else {
					std::string text;
					std::string error;
					REQUIRE(engine::script::ReadSource(store, path, text, error));
					CHECK(text == "new source");
				}
			});
		};
		SECTION("program") {
			exercise(false);
		}
		SECTION("shader") {
			exercise(true);
		}
	}

	SECTION("an unreadable source cannot be overwritten by save or move") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto source = editor.Universe->Worlds().front();
		const auto target = editor.Universe->Create({.Name = Name("unreadable-target")});
		const Name path("Scripts/nonexistent-baseline-source-9a8.luau");
		Entity script;
		editor.Universe->Enter(source, [&](Store &store) {
			script = store.CreateInstance(engine::script::ScriptClass(), "Unreadable");
			engine::script::SetSourcePath(store, script, path);
			std::string text;
			std::string error;
			REQUIRE_FALSE(engine::script::ReadSource(store, path, text, error));
		});
		studio::ToolsProbe::OpenMoveScript(editor, source, script);
		SECTION("save") {
			CHECK_FALSE(studio::ToolsProbe::SaveFirstScript(editor));
		}
		SECTION("move") {
			CHECK_FALSE(studio::ToolsProbe::MoveScriptParent(editor, source, script, target));
		}
		CHECK(studio::ToolsProbe::MoveScriptEditIntact(editor));
		editor.Universe->Enter(source, [&](Store &store) {
			CHECK(store.Alive(script));
			const auto *cache = store.Resource<engine::script::SourceCache>();
			CHECK((cache == nullptr || cache->Find(path) == nullptr));
		});
	}

	SECTION("failed script flush refuses game save and tab close") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareDeletedScript(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		const auto path = config.Root / "existing.agame";
		std::ofstream(path) << "unchanged";
		CHECK_FALSE(studio::ToolsProbe::SaveGame(editor, path));
		std::ifstream saved(path);
		std::string contents;
		saved >> contents;
		CHECK(contents == "unchanged");
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
		CHECK_FALSE(studio::ToolsProbe::ExportWorld(editor, config.Root / "export.aworld"));
		CHECK_FALSE(std::filesystem::exists(config.Root / "export.aworld"));
		CHECK_FALSE(studio::ToolsProbe::BeginServer(editor));
		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(600, 300), ImGuiCond_Once);
			studio::ToolsProbe::DrawScripts(editor);
			ImGui::Render();
		};
		frame(ImVec2(-1, -1), false);
		frame(ImVec2(-1, -1), false);
		ImGuiWindow *window = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (std::string_view(candidate->Name).starts_with("(deleted)") &&
				(candidate->Flags & ImGuiWindowFlags_ChildWindow) == 0)
				window = candidate;
		}
		REQUIRE(window != nullptr);
		const ImVec2 close(
			window->Pos.x + window->Size.x - ImGui::GetStyle().FramePadding.x - ImGui::GetFontSize() * 0.5f,
			window->Pos.y + window->TitleBarHeight * 0.5f
		);
		frame(close, false);
		frame(close, true);
		frame(close, false);
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
		const ImVec2 discard(
			window->DC.CursorStartPos.x + 80.0f,
			window->DC.CursorStartPos.y + ImGui::GetTextLineHeightWithSpacing() + 160.0f +
				ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeight() * 0.5f
		);
		frame(discard, false);
		frame(discard, true);
		frame(discard, false);
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScript(editor));
	}

	SECTION("a live unwritable script offers an explicit discard") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareLiveUnwritableScript(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		REQUIRE_FALSE(studio::ToolsProbe::SaveGame(editor, config.Root / "game.agame"));
		ImGui::NewFrame();
		ImGui::SetNextWindowSize(ImVec2(600, 300), ImGuiCond_Once);
		ImGui::LogToBuffer();
		studio::ToolsProbe::DrawScripts(editor);
		const std::string output = GImGui->LogBuffer.c_str();
		ImGui::LogFinish();
		ImGui::Render();
		CHECK(output.find("Discard unsaved text and close") != std::string::npos);
		CHECK(studio::ToolsProbe::HasUnsavedScript(editor));
		ImGuiWindow *window = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (std::string_view(candidate->Name).starts_with("Shader *") &&
				(candidate->Flags & ImGuiWindowFlags_ChildWindow) == 0)
				window = candidate;
		}
		REQUIRE(window != nullptr);
		const ImVec2 discard(
			window->DC.CursorStartPos.x + 80.0f, window->DC.CursorStartPos.y + ImGui::GetFrameHeight() * 0.5f
		);
		const auto frame = [&](bool down) {
			ImGui::GetIO().AddMousePosEvent(discard.x, discard.y);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawScripts(editor);
			ImGui::Render();
		};
		frame(false);
		frame(true);
		frame(false);
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScript(editor));
	}
}

TEST_CASE("quitting asks before discarding work and waits for open dialogs", "[studio][tools][unsaved]") {
	SECTION("window quit asks before discarding work") {
		Context context;
		TemporaryConfig config;
		REQUIRE(SDL_Init(SDL_INIT_EVENTS));
		struct EventsLifetime {
			~EventsLifetime() {
				SDL_QuitSubSystem(SDL_INIT_EVENTS);
			}
		} events;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::SetRunning(editor, true);
		SDL_Event event{};
		event.type = SDL_EVENT_QUIT;
		REQUIRE(SDL_PushEvent(&event));
		studio::ToolsProbe::PumpInput(editor);
		ImGui::NewFrame();
		studio::ToolsProbe::DrawDialogs(editor);
		ImGui::Render();
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		CHECK(studio::ToolsProbe::IsRunning(editor));
		studio::ToolsProbe::SetRunning(editor, false);
	}

	SECTION("a termination signal quits without asking") {
		Context context;
		TemporaryConfig config;
		REQUIRE(SDL_Init(SDL_INIT_EVENTS));
		// Whatever the test runner had on the two signals comes back after.
		struct SignalsLifetime {
			void (*Interrupt)(int) = std::signal(SIGINT, SIG_DFL);
			void (*Terminate)(int) = std::signal(SIGTERM, SIG_DFL);
			~SignalsLifetime() {
				SDL_QuitSubSystem(SDL_INIT_EVENTS);
				std::signal(SIGINT, Interrupt);
				std::signal(SIGTERM, Terminate);
			}
		} signals;
		studio::InstallTerminationHandlers();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::SetRunning(editor, true);
		REQUIRE(std::raise(SIGTERM) == 0);
		studio::ToolsProbe::PumpInput(editor);
		ImGui::NewFrame();
		studio::ToolsProbe::DrawDialogs(editor);
		ImGui::Render();
		CHECK_FALSE(studio::ToolsProbe::PendingDiscard(editor));
		CHECK_FALSE(studio::ToolsProbe::IsRunning(editor));
		CHECK(studio::PendingTerminationSignal() == 0);
	}

	SECTION("main window close asks before discarding work") {
		Context context;
		TemporaryConfig config;
		struct DummyVideo {
			std::string Previous;
			bool HadPrevious = false;
			DummyVideo() {
				if (const char *previous = SDL_GetHint(SDL_HINT_VIDEO_DRIVER)) {
					Previous = previous;
					HadPrevious = true;
				}
				SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
			}
			~DummyVideo() {
				if (HadPrevious)
					SDL_SetHint(SDL_HINT_VIDEO_DRIVER, Previous.c_str());
				else
					SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
			}
		} video;
		REQUIRE(SDL_Init(SDL_INIT_VIDEO));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::SetRunning(editor, true);
		SDL_Window *window = SDL_CreateWindow("Studio close test", 100, 100, SDL_WINDOW_HIDDEN);
		REQUIRE(window != nullptr);
		studio::ToolsProbe::SetWindow(editor, window);
		SDL_Event event{};
		event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
		event.window.windowID = SDL_GetWindowID(window);
		REQUIRE(SDL_PushEvent(&event));
		studio::ToolsProbe::PumpInput(editor);
		ImGui::NewFrame();
		studio::ToolsProbe::DrawDialogs(editor);
		ImGui::Render();
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		CHECK(studio::ToolsProbe::IsRunning(editor));
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
		studio::ToolsProbe::SetRunning(editor, false);
	}

	SECTION("quit confirmation remains available over universe permissions") {
		Context context;
		TemporaryConfig config;
		const auto path = config.Root / "target.auniverse";
		engine::world::Universe source;
		source.Create({.Name = Name("target-scene")});
		std::string error;
		REQUIRE(engine::game::SaveUniverse(source, Name("Target"), {}, path, {}, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::SetModified(editor, false);
		studio::ToolsProbe::RequestOpen(editor, path);
		const auto frame = [&] {
			ImGui::NewFrame();
			studio::ToolsProbe::DrawDialogs(editor);
			ImGui::Render();
		};
		frame();
		REQUIRE(studio::ToolsProbe::UniversePermissionPending(editor));
		studio::ToolsProbe::SetModified(editor, true);
		studio::ToolsProbe::RequestExit(editor);
		frame();
		REQUIRE_FALSE(GImGui->OpenPopupStack.empty());
		REQUIRE(GImGui->OpenPopupStack[0].Window != nullptr);
		CHECK(std::string(GImGui->OpenPopupStack[0].Window->Name) == "Load Universe");
		CHECK(studio::ToolsProbe::UniversePermissionPending(editor));
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
		frame();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
		frame();
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		CHECK_FALSE(studio::ToolsProbe::UniversePermissionPending(editor));
		REQUIRE_FALSE(GImGui->OpenPopupStack.empty());
		REQUIRE(GImGui->OpenPopupStack[0].Window != nullptr);
		CHECK(std::string(GImGui->OpenPopupStack[0].Window->Name) == "Unsaved Changes");
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
		frame();
		CHECK_FALSE(studio::ToolsProbe::PendingDiscard(editor));
		CHECK(studio::ToolsProbe::HasUnsavedScene(editor));
	}

	SECTION("cancelled quit preserves the save dialog selection") {
		Context context;
		TemporaryConfig config;
		const auto target = config.Root / "selected.agame";
		std::ofstream(target).put('\n');
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::StartSaveAs(editor, config.Root / "original.agame");
		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawDialogs(editor);
			ImGui::Render();
		};
		frame(ImVec2(-1, -1), false);
		frame(ImVec2(-1, -1), false);
		frame(ImVec2(-1, -1), false);
		ImGuiWindow *popup = ImGui::FindWindowByName("Save Game As");
		REQUIRE(popup != nullptr);
		ImGuiWindow *rows = nullptr;
		for (ImGuiWindow *window : GImGui->Windows) {
			if (window->ParentWindow == popup && (window->Flags & ImGuiWindowFlags_ChildWindow))
				rows = window;
		}
		REQUIRE(rows != nullptr);
		const float row = ImGui::GetTextLineHeightWithSpacing();
		const ImVec2 selected(rows->DC.CursorStartPos.x + 30.0f, rows->DC.CursorStartPos.y + row * 1.5f);
		frame(selected, false);
		frame(selected, true);
		frame(selected, false);
		studio::ToolsProbe::SetRunning(editor, true);
		studio::ToolsProbe::RequestExit(editor);
		studio::ToolsProbe::RequestExit(editor);
		frame(selected, false);
		CHECK(studio::ToolsProbe::QuitRequested(editor));
		CHECK_FALSE(studio::ToolsProbe::PendingDiscard(editor));
		popup = ImGui::FindWindowByName("Save Game As");
		REQUIRE(popup != nullptr);
		const ImVec2 save(
			popup->DC.CursorStartPos.x + 60.0f,
			popup->Pos.y + popup->Size.y - ImGui::GetStyle().WindowPadding.y - ImGui::GetFrameHeight() * 0.5f
		);
		frame(save, false);
		frame(save, true);
		frame(save, false);

		// The chosen file already exists, so the save waits for Replace.
		CHECK(studio::ToolsProbe::GamePath(editor).empty());
		frame(ImVec2(-1, -1), false);
		const ImGuiWindow *replace = ImGui::FindWindowByName("Replace File");
		REQUIRE(replace != nullptr);
		const ImVec2 confirm(
			replace->DC.CursorStartPos.x + 25.0f,
			replace->DC.CursorStartPos.y + ImGui::GetTextLineHeightWithSpacing() * 2.0f +
				ImGui::GetFrameHeight() * 0.5f
		);
		frame(confirm, false);
		frame(confirm, true);
		frame(confirm, false);
		CHECK(studio::ToolsProbe::GamePath(editor) == target);
		CHECK_FALSE(studio::ToolsProbe::IsRunning(editor));
	}

	SECTION("quit waits for a panel file picker") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawUiAuthoring(editor);
			studio::ToolsProbe::DrawDialogs(editor);
			ImGui::Render();
		};
		frame(ImVec2(-1, -1), false);
		frame(ImVec2(-1, -1), false);
		const ImGuiWindow *panel = ImGui::FindWindowByName("UI Authoring");
		REQUIRE(panel != nullptr);
		const ImVec2 button(
			panel->DC.CursorStartPos.x + 40, panel->DC.CursorStartPos.y + ImGui::GetFrameHeight() * 0.5f
		);
		frame(button, false);
		frame(button, true);
		frame(button, false);
		// Import opens a menu of file kinds; its first row is the UI document.
		REQUIRE_FALSE(GImGui->OpenPopupStack.empty());
		const ImGuiWindow *menu = GImGui->OpenPopupStack[0].Window;
		REQUIRE(menu != nullptr);
		const ImVec2 item(
			menu->DC.CursorStartPos.x + 10, menu->DC.CursorStartPos.y + ImGui::GetTextLineHeight() * 0.5f
		);
		frame(item, false);
		frame(item, true);
		frame(item, false);
		REQUIRE_FALSE(GImGui->OpenPopupStack.empty());
		REQUIRE(GImGui->OpenPopupStack[0].Window != nullptr);
		CHECK(std::string(GImGui->OpenPopupStack[0].Window->Name) == "Import UI Document");
		studio::ToolsProbe::RequestExit(editor);
		frame(button, false);
		REQUIRE_FALSE(GImGui->OpenPopupStack.empty());
		REQUIRE(GImGui->OpenPopupStack[0].Window != nullptr);
		CHECK(std::string(GImGui->OpenPopupStack[0].Window->Name) == "Import UI Document");
		studio::ToolsProbe::RequestExit(editor);
		frame(button, false);
		CHECK(studio::ToolsProbe::QuitRequested(editor));
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
		frame(button, false);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
		frame(button, false);
		CHECK(studio::ToolsProbe::PendingDiscard(editor));
		frame(button, false);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
		frame(button, false);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
		frame(button, false);
		CHECK_FALSE(studio::ToolsProbe::PendingDiscard(editor));
		CHECK_FALSE(studio::ToolsProbe::QuitRequested(editor));
	}

	SECTION("queued quit lets the open dialog finish its replacement") {
		Context context;
		TemporaryConfig config;
		const auto target = config.Root / "target.agame";
		engine::world::Universe source;
		source.Create({.Name = Name("target-scene")});
		std::string error;
		REQUIRE(engine::game::SaveGame(source, Name("Target"), target, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::SetRunning(editor, true);
		studio::ToolsProbe::StartOpen(editor, target);
		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawDialogs(editor);
			ImGui::Render();
		};
		frame(ImVec2(-1, -1), false);
		frame(ImVec2(-1, -1), false);
		frame(ImVec2(-1, -1), false);
		studio::ToolsProbe::RequestExit(editor);
		frame(ImVec2(-1, -1), false);
		REQUIRE(studio::ToolsProbe::QuitRequested(editor));
		const ImGuiWindow *popup = ImGui::FindWindowByName("Open Game");
		REQUIRE(popup != nullptr);
		const ImVec2 open(
			popup->DC.CursorStartPos.x + 60.0f,
			popup->Pos.y + popup->Size.y - ImGui::GetStyle().WindowPadding.y - ImGui::GetFrameHeight() * 0.5f
		);
		frame(open, false);
		frame(open, true);
		frame(open, false);
		REQUIRE(studio::ToolsProbe::PendingDiscard(editor));
		CHECK(studio::ToolsProbe::PendingPath(editor) == target);
		CHECK(studio::ToolsProbe::QuitRequested(editor));
		studio::ToolsProbe::SetRunning(editor, false);
		studio::ToolsProbe::Discard(editor);
		CHECK(studio::ToolsProbe::GamePath(editor) == target);
		studio::ToolsProbe::SetRunning(editor, true);
		frame(ImVec2(-1, -1), false);
		CHECK_FALSE(studio::ToolsProbe::IsRunning(editor));
		CHECK_FALSE(studio::ToolsProbe::QuitRequested(editor));
	}
}

TEST_CASE(
	"the recent games menu tells entries apart and drops a missing one", "[studio][tools][recent_menu]"
) {
	SECTION("missing recent game can be removed by right click") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::ToolsProbe::PrepareRecentMenu(editor, config.Root / "missing.age");
		const auto frame = [&](ImVec2 mouse, bool left, bool right) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, left);
			io.AddMouseButtonEvent(ImGuiMouseButton_Right, right);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawMenuBar(editor);
			ImGui::Render();
		};
		const ImVec2 file(15.0f, 10.0f);
		frame(file, false, false);
		frame(file, true, false);
		frame(file, false, false);
		ImGuiWindow *fileMenu = ImGui::FindWindowByName("File###Menu_00");
		REQUIRE(fileMenu != nullptr);
		const float row = ImGui::GetTextLineHeightWithSpacing();
		const ImVec2 recent(
			fileMenu->Pos.x + 30.0f, fileMenu->Pos.y + ImGui::GetStyle().WindowPadding.y + row * 2.5f
		);
		frame(recent, false, false);
		frame(recent, false, false);
		ImGuiWindow *recentMenu = ImGui::FindWindowByName("Open Recent###Menu_01");
		REQUIRE(recentMenu != nullptr);
		const ImVec2 missing(
			recentMenu->Pos.x + 30.0f, recentMenu->Pos.y + ImGui::GetStyle().WindowPadding.y + row * 0.5f
		);
		frame(missing, false, false);
		frame(missing, false, true);
		CHECK(studio::ToolsProbe::RecentEmpty(editor));
	}

	SECTION("recent games with the same filename have separate menu identities") {
		Context context;
		TemporaryConfig config;
		const auto first = config.Root / "first" / "game.agame";
		const auto second = config.Root / "second" / "game.agame";
		std::filesystem::create_directories(first.parent_path());
		std::filesystem::create_directories(second.parent_path());
		engine::world::Universe source;
		source.Create({.Name = Name("recent-test")});
		std::string error;
		REQUIRE(engine::game::SaveGame(source, Name("First"), first, error));
		REQUIRE(engine::game::SaveGame(source, Name("Second"), second, error));
		studio::Editor editor;
		studio::ToolsProbe::PrepareRecentMenu(editor, first);
		studio::ToolsProbe::AddRecent(editor, second);
		const auto frame = [&](ImVec2 mouse, bool left) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, left);
			ImGui::NewFrame();
			studio::ToolsProbe::DrawMenuBar(editor);
			ImGui::Render();
		};
		const auto selectSecond = [&] {
			const ImVec2 file(15.0f, 10.0f);
			frame(file, false);
			frame(file, true);
			frame(file, false);
			ImGuiWindow *fileMenu = ImGui::FindWindowByName("File###Menu_00");
			REQUIRE(fileMenu != nullptr);
			const float row = ImGui::GetTextLineHeightWithSpacing();
			const ImVec2 recent(
				fileMenu->Pos.x + 30.0f, fileMenu->Pos.y + ImGui::GetStyle().WindowPadding.y + row * 2.5f
			);
			frame(recent, false);
			frame(recent, false);
			ImGuiWindow *recentMenu = ImGui::FindWindowByName("Open Recent###Menu_01");
			REQUIRE(recentMenu != nullptr);
			const ImVec2 item(
				recentMenu->Pos.x + 30.0f, recentMenu->Pos.y + ImGui::GetStyle().WindowPadding.y + row * 1.5f
			);
			frame(item, false);
			frame(item, false);
			CHECK(GImGui->HoveredIdPreviousFrameItemCount == 1);
			frame(item, true);
			frame(item, false);
		};
		selectSecond();
		CHECK(studio::ToolsProbe::GamePath(editor) == second);
		selectSecond();
		CHECK(studio::ToolsProbe::GamePath(editor) == first);
	}
}

TEST_CASE("the demos menu lists the games last", "[studio][tools][demos_menu]") {
	TemporaryConfig config;
	struct RestoreAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		~RestoreAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	} restoreAssets;
	engine::core::Paths::SetAssetsOverride(config.Root);
	const auto stage = [&](const std::filesystem::path &name) {
		const std::filesystem::path demo = config.Root / "examples" / name.stem();
		std::filesystem::create_directories(demo);
		std::ofstream(demo / name) << "\n";
	};
	studio::Editor editor;
	studio::ToolsProbe::PrepareRecentMenu(editor, config.Root / "missing.age");

	// The dropdown's text, a line a row. ImGui does not clip what it logs, so
	// this also reads rows below the end of the scrolled list.
	const auto rows = [&] {
		const panelpicture::Context context;
		std::string text;
		panelpicture::Frame([&] {
			ImGui::Begin("Demos test");
			ImGui::LogToBuffer();
			studio::ToolsProbe::DrawDemosMenu(editor);
			text = GImGui->LogBuffer.c_str();
			ImGui::LogFinish();
			ImGui::End();
		});
		return text;
	};

	stage("Rings.luau");
	CHECK(rows() == "--- Script demos\nRings.luau");

	stage("Arena.aworld");
	stage("Island.luau");
	stage("Rally.luau");
	stage("Zeta.luau");
	CHECK(
		rows() == "--- Authored worlds\nArena.aworld\n--- Script demos\nRings.luau\nZeta.luau\n"
				  "--- Games\nIsland.luau\nRally.luau"
	);

	// The same list, opened from the menu bar.
	const panelpicture::Context context;
	const auto bar = [&] { studio::ToolsProbe::DrawMenuBar(editor); };
	panelpicture::Frame([&] {
		if (ImGui::BeginMainMenuBar()) {
			ImGui::OpenPopup("Demos");
			ImGui::EndMainMenuBar();
		}
		bar();
	});
	for (int frame = 0; frame < 3; frame++)
		panelpicture::Frame(bar);
	const ImGuiWindow *menu = ImGui::FindWindowByName("Demos###Menu_00");
	REQUIRE(menu != nullptr);
	CHECK(menu->Active);
	panelpicture::SavePanelPicture("demos-menu");
}

TEST_CASE("active toolbar tools can leave the viewport to the running game", "[studio][tools][viewport]") {
	Context context;
	studio::Editor editor;

	// The first Select press removes Studio's selection and drag mode while the
	// viewport surface stays active for subsequent game UI presses.
	// The selection goes with it, since no click could clear it any more.
	REQUIRE(studio::ToolsProbe::IsSelect(editor));
	studio::ToolsProbe::SetSelected(editor, engine::ecs::Entity{7});
	ClickTool(editor, studio::BuiltinStudioTool::SelectMode);
	CHECK(studio::ToolsProbe::IsInactive(editor));
	CHECK_FALSE(studio::ToolsProbe::HasSelection(editor));

	// Selecting it again restores direct Studio selection. Any active gizmo
	// also toggles off from its own button, so one click always provides the
	// way to return a Play viewport to its game UI.
	ClickTool(editor, studio::BuiltinStudioTool::SelectMode);
	CHECK(studio::ToolsProbe::IsSelect(editor));
	studio::ToolsProbe::SetSelected(editor, engine::ecs::Entity{7});
	ClickTool(editor, studio::BuiltinStudioTool::MoveMode);
	CHECK(studio::ToolsProbe::HasSelection(editor));
	ClickTool(editor, studio::BuiltinStudioTool::MoveMode);
	CHECK(studio::ToolsProbe::IsInactive(editor));
	CHECK_FALSE(studio::ToolsProbe::HasSelection(editor));
}

TEST_CASE("transport controls read a run changed between controls", "[studio][tools][transport]") {
	Context context;
	studio::Editor editor;
	studio::ToolsProbe::PrepareTransport(editor);
	ImGui::NewFrame();
	ImGui::Begin("Transport test");

	studio::ToolsProbe::DrawTransport(editor, studio::BuiltinStudioTool::Stop);
	CHECK((ImGui::GetCurrentContext()->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0);

	studio::ToolsProbe::SetTransportRunning(editor, true);
	studio::ToolsProbe::DrawTransport(editor, studio::BuiltinStudioTool::Stop);
	CHECK((ImGui::GetCurrentContext()->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) == 0);

	studio::ToolsProbe::DrawTransport(editor, studio::BuiltinStudioTool::Pause);
	CHECK(ImGui::GetCurrentContext()->LastItemData.ID == ImGui::GetID("Resume"));
	studio::ToolsProbe::SetTransportRunning(editor, false);
	studio::ToolsProbe::DrawTransport(editor, studio::BuiltinStudioTool::Pause);
	CHECK(ImGui::GetCurrentContext()->LastItemData.ID == ImGui::GetID("Pause"));

	studio::ToolsProbe::FinishTransport(editor);
	studio::ToolsProbe::DrawTransport(editor, studio::BuiltinStudioTool::Stop);
	CHECK((ImGui::GetCurrentContext()->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0);
	ImGui::End();
	ImGui::Render();
}

TEST_CASE(
	"a Play client and a restored world read sources from the project folder", "[studio][tools][rojo]"
) {
	Context context;
	TemporaryConfig config;
	engine::scene::RegisterSceneClasses();
	engine::script::RegisterScriptComponents();
	const std::filesystem::path project =
		std::filesystem::temp_directory_path() / "studio-source-root" / "game";
	std::filesystem::create_directories(project / "src");
	std::ofstream(project / "src" / "Hud.client.luau") << "return 'from the project'\n";

	studio::Editor editor;
	studio::ToolsProbe::PrepareUnsavedGame(editor);
	const auto world = editor.Universe->Worlds().front();
	const Name name = editor.Universe->NameOf(world);
	editor.Universe->Enter(world, [&](Store &store) {
		engine::scene::InstallServices(store);
		store.SetResource(engine::script::SourceRoot{project.generic_string()});
	});
	const auto reads = [&](engine::world::WorldId id) {
		std::string text;
		std::string error;
		editor.Universe->Enter(id, [&](Store &store) {
			(void)engine::script::ReadSource(store, Name("src/Hud.client.luau"), text, error);
		});
		INFO(error);
		return text == "return 'from the project'\n";
	};

	REQUIRE(studio::ToolsProbe::BeginServer(editor));
	REQUIRE(studio::ToolsProbe::SpawnPlayer(editor, world));
	const auto replicas = studio::ToolsProbe::ReplicaWorlds(editor, world);
	REQUIRE(replicas.size() == 1);
	CHECK(reads(replicas.front()));

	studio::ToolsProbe::StopWorld(editor, world);
	const auto restored = editor.Universe->Find(name);
	REQUIRE(restored.IsValid());
	CHECK(reads(restored));
	std::filesystem::remove_all(project.parent_path());
}

TEST_CASE(
	"the script editor keeps undo, dirt, shortcuts and window identity", "[studio][tools][scripts][input]"
) {
	SECTION("replacing script text keeps undo and dirty state accurate") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		studio::ToolsProbe::ShowScriptTabs(editor);
		studio::ToolsProbe::PrepareScriptTabs(editor, 1, 0);
		bool undoReplacement = false;
		bool rebind = false;
		bool preFocus = true;
		std::string original = "alpha beta alpha";
		SECTION("identical replacement keeps a clean buffer") {
			studio::ToolsProbe::PrepareReplace(editor, original, "alpha", "alpha");
		}
		SECTION("a real replacement can be undone") {
			studio::ToolsProbe::PrepareReplace(editor, original, "alpha", "omega");
			undoReplacement = true;
		}
		SECTION("a replacement can be undone without prior field focus") {
			studio::ToolsProbe::PrepareReplace(editor, original, "alpha", "omega");
			undoReplacement = true;
			preFocus = false;
		}
		SECTION("a long replacement can be undone") {
			original = "alpha" + std::string(2000, '.') + "alpha";
			studio::ToolsProbe::PrepareReplace(editor, original, "alpha", "omega");
			undoReplacement = true;
		}
		SECTION("rebinding identical text does not retain another entity's history") {
			studio::ToolsProbe::PrepareReplace(editor, original, "alpha", "omega");
			undoReplacement = true;
			rebind = true;
		}
		const auto frame = [&] {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(800, 500), ImGuiCond_Always);
			studio::ToolsProbe::DrawScripts(editor);
			ImGui::Render();
		};
		frame();
		frame();
		ImGuiWindow *window = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (candidate->Active && std::string_view(candidate->Name).starts_with("RuntimeOnly") &&
				(candidate->Flags & ImGuiWindowFlags_ChildWindow) == 0)
				window = candidate;
		}
		REQUIRE(window != nullptr);
		const ImGuiID field = window->GetID("##text");
		if (preFocus) {
			ImGui::ActivateItemByID(field);
			frame();
			REQUIRE(GImGui->ActiveId == field);
		}
		const ImGuiID button = window->GetID("Replace All");
		ImGui::ActivateItemByID(button);
		frame();
		if (!undoReplacement) {
			CHECK_FALSE(studio::ToolsProbe::ScriptModified(editor));
		} else {
			frame();
			std::string replaced = original;
			for (size_t at = replaced.find("alpha"); at != std::string::npos;
				 at = replaced.find("alpha", at + 5))
				replaced.replace(at, 5, "omega");
			REQUIRE(studio::ToolsProbe::ActiveScriptText(editor) == replaced);
			if (rebind) {
				studio::ToolsProbe::RebindScriptToNewEntity(editor);
				frame();
			}
			ImGui::ActivateItemByID(field);
			frame();
			ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Z, true);
			frame();
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Z, false);
			ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
			frame();
			if (rebind) {
				CHECK(studio::ToolsProbe::ActiveScriptText(editor) == replaced);
				return;
			}
			CHECK(studio::ToolsProbe::ActiveScriptText(editor) == original);
			CHECK_FALSE(studio::ToolsProbe::ScriptModified(editor));
			ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
			ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, true);
			frame();
			CHECK(studio::ToolsProbe::ActiveScriptText(editor) == replaced);
			CHECK(studio::ToolsProbe::ScriptModified(editor));
		}
	}

	SECTION("the script editor uses the configured save shortcut") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		studio::ToolsProbe::ShowScriptTabs(editor);
		REQUIRE(studio::ToolsProbe::HasUnsavedScript(editor));
		const auto original = studio::Keybinds::Of(studio::Action::Save);
		studio::Keybinds::Set(studio::Action::Save, studio::Chord{ImGuiKey_F24});
		const auto draw = [&]() {
			ImGui::NewFrame();
			ImGui::SetNextWindowFocus();
			studio::ToolsProbe::DrawScripts(editor);
			studio::ToolsProbe::DrawShortcuts(editor);
			ImGui::Render();
		};
		draw();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F24, true);
		draw();
		studio::Keybinds::Set(studio::Action::Save, original);
		CHECK_FALSE(studio::ToolsProbe::HasUnsavedScript(editor));
		CHECK_FALSE(studio::ToolsProbe::AskingSaveAs(editor));
	}

	SECTION("restoring a script keeps its editor window identity") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::OpenRuntimeOnlyScript(editor, world);
		studio::ToolsProbe::ShowScriptTabs(editor);
		const Entity script = studio::ToolsProbe::FirstScriptInstance(editor);
		const auto draw = [&]() {
			ImGui::NewFrame();
			ImGui::SetNextWindowFocus();
			studio::ToolsProbe::DrawScripts(editor);
			studio::ToolsProbe::ResolveFocusedViewport(editor);
			const bool scriptScope = studio::Keybinds::CurrentScope() == studio::Scope::Script;
			studio::Keybinds::SetScope(studio::Scope::Viewport);
			ImGuiID id = 0;
			for (const ImGuiWindow *window : GImGui->Windows) {
				if (window->Active && std::string_view(window->Name).starts_with("RuntimeOnly") &&
					(window->Flags & ImGuiWindowFlags_ChildWindow) == 0)
					id = window->ID;
			}
			ImGui::Render();
			CHECK(scriptScope);
			return id;
		};
		const ImGuiID original = draw();
		REQUIRE(original != 0);
		studio::ToolsProbe::CloseScriptTab(editor, 0);
		studio::ToolsProbe::ReopenScript(editor, world, script);
		CHECK(draw() == original);
		studio::ToolsProbe::DeleteSelection(editor, world, script);
		studio::ToolsProbe::UndoEdit(editor);
		const Entity restored = studio::ToolsProbe::FirstScriptInstance(editor);
		REQUIRE(restored != script);
		CHECK(draw() == original);
	}

	SECTION("a script tab follows a Source a plugin sets") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		Entity clean;
		Entity edited;
		editor.Universe->Enter(world, [&](Store &store) {
			engine::scene::InstallServices(store);
			store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(Name("a.luau"), "-- a\n");
			store.ResourceMutable<engine::script::SourceCache>()->Set(Name("b.luau"), "-- b\n");
			clean = engine::script::MakeScript(store, "a.luau", "Clean", true);
			edited = engine::script::MakeScript(store, "b.luau", "Edited", true);
		});
		studio::ToolsProbe::OpenScriptTab(editor, world, clean);
		studio::ToolsProbe::OpenScriptTab(editor, world, edited);
		REQUIRE(studio::ToolsProbe::ScriptTab(editor, 0).Text == "-- a\n");
		studio::ToolsProbe::ScriptTab(editor, 1).Text = "-- mine\n";
		studio::ToolsProbe::ScriptTab(editor, 1).Modified = true;
		studio::ToolsProbe::FollowScriptSources(editor);
		CHECK_FALSE(studio::ToolsProbe::ScriptTab(editor, 1).ChangedOutside);

		// What a plugin's `script.Source = ...` does.
		editor.Universe->Enter(world, [&](Store &store) {
			std::string error;
			REQUIRE(engine::script::WriteScriptSourceText(store, clean, "-- new a\n", error));
			REQUIRE(engine::script::WriteScriptSourceText(store, edited, "-- new b\n", error));
		});
		studio::ToolsProbe::FollowScriptSources(editor);

		const auto &cleanTab = studio::ToolsProbe::ScriptTab(editor, 0);
		CHECK(cleanTab.Text == "-- new a\n");
		CHECK_FALSE(cleanTab.Modified);
		CHECK_FALSE(cleanTab.ChangedOutside);

		const auto &editedTab = studio::ToolsProbe::ScriptTab(editor, 1);
		CHECK(editedTab.Text == "-- mine\n");
		CHECK(editedTab.Modified);
		CHECK(editedTab.ChangedOutside);
		CHECK(editedTab.OutsideText == "-- new b\n");
	}
}

TEST_CASE(
	"plugin toolbar callbacks and transport requests wait for a safe point", "[studio][tools][plugins]"
) {
	SECTION("a toolbar callback may unload its plugin after drawing") {
		Context context;
		studio::Editor editor;
		studio::LoadedCppPlugin plugin;
		plugin.Manifest.Id = "toolbar-unload-test";
		plugin.Manifest.Name = "Toolbar unload test";
		plugin.Native = true;
		plugin.Running = true;

		studio::PluginToolbar toolbar;
		toolbar.Name = "Actions";
		toolbar.Id = "actions";
		toolbar.Placement = studio::PluginToolbarPlacement::Pinned;
		toolbar.Rows.push_back(studio::PluginToolbarTrack{"row-1"});
		toolbar.Columns.push_back(studio::PluginToolbarTrack{"action"});

		studio::PluginButton button;
		button.Name = "Unload";
		button.Id = "unload";
		button.Kind = studio::PluginControlKind::Button;
		button.Tooltip = "unloads after the toolbar frame";
		button.Width = 360.0f;
		button.Row = "row-1";
		button.Column = "action";
		int callbacks = 0;
		button.NativeOnClick = [&](engine::script::HostArguments) {
			callbacks++;
			editor.Plugins.clear();
			plugin.Toolbars.clear();
		};
		toolbar.Buttons.push_back(std::move(button));
		plugin.Toolbars.push_back(std::move(toolbar));
		studio::ToolsProbe::AddPlugin(editor, plugin);

		DrawPluginToolbar(editor, ImVec2(-1.0f, -1.0f), false);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), false);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), true);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), false);

		CHECK(callbacks == 1);
		CHECK(editor.Plugins.empty());
		CHECK(plugin.Toolbars.empty());
	}

	SECTION("a new client's view is first drawn the frame after its world is made") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));

		REQUIRE(studio::ToolsProbe::SpawnPlayer(editor, world));
		const auto first = studio::ToolsProbe::ReplicaWorlds(editor, world).front();
		CHECK_FALSE(studio::ToolsProbe::NextFrameMayDraw(editor, first));
		CHECK(studio::ToolsProbe::NextFrameMayDraw(editor, first));

		// A second client waits alone: the view already drawn keeps its turns.
		REQUIRE(studio::ToolsProbe::SpawnPlayer(editor, world));
		const auto second = studio::ToolsProbe::ReplicaWorlds(editor, world).back();
		REQUIRE(second != first);
		CHECK_FALSE(studio::ToolsProbe::NextFrameMayDraw(editor, second));
		CHECK(studio::ToolsProbe::NextFrameMayDraw(editor, first));
		CHECK(studio::ToolsProbe::NextFrameMayDraw(editor, second));
	}

	SECTION("a client viewport follows its player after teleport") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		const auto destination = editor.Universe->Create({.Name = Name("destination")});
		editor.Universe->Enter(destination, [](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		REQUIRE(studio::ToolsProbe::SpawnPlayer(editor, world));
		const auto oldReplicas = studio::ToolsProbe::ReplicaWorlds(editor, world);
		REQUIRE(oldReplicas.size() == 1);
		const auto oldReplica = oldReplicas.front();
		REQUIRE(studio::ToolsProbe::HasOpenViewport(editor, oldReplica));
		const Entity player = studio::ToolsProbe::ClientPlayer(editor, world);
		editor.Universe->Enter(world, [&](Store &store) { store.DestroyInstance(player); });
		editor.Universe->Enter(destination, [&](Store &store) {
			REQUIRE(engine::scene::AddPlayer(store, "client 1") != NULL_ENTITY);
		});
		studio::ToolsProbe::FollowTeleports(editor);
		const auto newReplicas = studio::ToolsProbe::ReplicaWorlds(editor, world);
		REQUIRE(newReplicas.size() == 1);
		CHECK(newReplicas.front() != oldReplica);
		CHECK(studio::ToolsProbe::HasOpenViewport(editor, newReplicas.front()));
		CHECK_FALSE(studio::ToolsProbe::HasOpenViewport(editor, oldReplica));
	}

	SECTION("a remove request during teleport follows the client") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		const auto destination = editor.Universe->Create({.Name = Name("destination")});
		editor.Universe->Enter(destination, [](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		bool requested = false;
		bool accepted = false;
		studio::CppPluginDefinition definition;
		definition.Manifest.Id = "test.teleport-close-removal";
		definition.Manifest.Name = "Teleport close removal";
		definition.Manifest.Runs = studio::PluginTarget(studio::PluginRunTarget::PlaytestClient);
		definition.Open = [](studio::CppPluginContext &, std::string &) { return true; };
		definition.Close = [&](studio::CppPluginContext &client) {
			if (!requested) {
				requested = true;
				accepted = studio::ToolsProbe::RemovePlayer(*client.Owner, client.World);
			}
		};
		std::string error;
		auto registration = studio::RegisterCppPlugin(definition, error);
		INFO(error);
		REQUIRE(registration.IsOpen());
		editor.LoadPlugins();
		REQUIRE(studio::ToolsProbe::SpawnPlayer(editor, world));
		const auto oldReplicas = studio::ToolsProbe::ReplicaWorlds(editor, world);
		REQUIRE(oldReplicas.size() == 1);
		const auto oldReplica = oldReplicas.front();
		REQUIRE(studio::ToolsProbe::HasOpenViewport(editor, oldReplica));
		const Entity player = studio::ToolsProbe::ClientPlayer(editor, world);
		editor.Universe->Enter(world, [&](Store &store) { store.DestroyInstance(player); });
		editor.Universe->Enter(destination, [&](Store &store) {
			REQUIRE(engine::scene::AddPlayer(store, "client 1") != NULL_ENTITY);
		});
		studio::ToolsProbe::FollowTeleports(editor);
		REQUIRE(requested);
		REQUIRE(accepted);
		const auto moved = studio::ToolsProbe::ReplicaWorlds(editor, world);
		REQUIRE(moved.size() == 1);
		REQUIRE(studio::ToolsProbe::HasOpenViewport(editor, moved.front()));
		studio::ToolsProbe::ApplyWorldActions(editor);
		CHECK(studio::ToolsProbe::ReplicaWorlds(editor, world).empty());
		CHECK_FALSE(studio::ToolsProbe::HasOpenViewport(editor, moved.front()));
	}

	SECTION("toolbar remove player waits for a safe point and removes the selected replica") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		REQUIRE(studio::ToolsProbe::SpawnPlayer(editor, world));
		REQUIRE(studio::ToolsProbe::SpawnPlayer(editor, world));
		const auto original = studio::ToolsProbe::ReplicaWorlds(editor, world);
		const auto originalIdentities = studio::ToolsProbe::ReplicaIdentities(editor, world);
		REQUIRE(original.size() == 2);
		const auto selected = original.front();
		const auto kept = original.back();
		REQUIRE(studio::ToolsProbe::HasOpenViewport(editor, selected));
		bool removeBoth = false;
		bool removeOtherBeforeDrain = false;
		bool restartBeforeRemove = false;
		bool stopSelectedFirst = false;
		bool stopSelectedBeforeDrain = false;
		SECTION("selected replica") {}
		SECTION("two sequential scene requests") {
			removeBoth = true;
		}
		SECTION("selected replica remains fixed after links change") {
			removeOtherBeforeDrain = true;
		}
		SECTION("a restarted run does not remove its new replica") {
			restartBeforeRemove = true;
		}
		SECTION("stopping then removing the same replica erases the link") {
			stopSelectedFirst = true;
		}
		SECTION("removing a replica stopped before the drain erases the link") {
			stopSelectedBeforeDrain = true;
		}

		studio::LoadedCppPlugin plugin;
		plugin.Manifest.Id = "toolbar-remove-player-test";
		plugin.Manifest.Name = "Toolbar remove player test";
		plugin.Native = true;
		plugin.Running = true;
		studio::PluginToolbar toolbar;
		toolbar.Name = "Actions";
		toolbar.Id = "actions";
		toolbar.Placement = studio::PluginToolbarPlacement::Pinned;
		toolbar.Rows.push_back(studio::PluginToolbarTrack{"row-1"});
		toolbar.Columns.push_back(studio::PluginToolbarTrack{"action"});
		studio::PluginButton button;
		button.Name = "Remove";
		button.Id = "remove";
		button.Kind = studio::PluginControlKind::Button;
		button.Width = 360.0f;
		button.Row = "row-1";
		button.Column = "action";
		int callbacks = 0;
		bool accepted = false;
		bool unchangedDuringCallback = false;
		button.NativeOnClick = [&](engine::script::HostArguments) {
			++callbacks;
			if (restartBeforeRemove) {
				editor.EndAllRuns();
				editor.SetRunMode(world, studio::RunMode::Play);
			}
			if (stopSelectedFirst) studio::ToolsProbe::StopReplica(editor, world, selected);
			accepted = studio::ToolsProbe::RemovePlayer(editor, removeBoth ? world : selected);
			if (removeBoth) accepted = studio::ToolsProbe::RemovePlayer(editor, world) && accepted;
			unchangedDuringCallback = studio::ToolsProbe::ReplicaWorlds(editor, world) == original;
		};
		toolbar.Buttons.push_back(std::move(button));
		plugin.Toolbars.push_back(std::move(toolbar));
		studio::ToolsProbe::AddPlugin(editor, plugin);
		DrawPluginToolbar(editor, ImVec2(-1.0f, -1.0f), false);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), false);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), true);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), false);
		CHECK(callbacks == 1);
		CHECK(accepted);
		CHECK(unchangedDuringCallback);
		if (removeOtherBeforeDrain) {
			REQUIRE(studio::ToolsProbe::RemovePlayer(editor, kept));
			CHECK(studio::ToolsProbe::ReplicaWorlds(editor, world) == std::vector<studio::WorldId>{selected});
		}
		if (stopSelectedBeforeDrain) studio::ToolsProbe::StopReplica(editor, world, selected);
		studio::ToolsProbe::ApplyWorldActions(editor);
		if (restartBeforeRemove) {
			const auto restarted = studio::ToolsProbe::ReplicaWorlds(editor, world);
			const auto restartedIdentities = studio::ToolsProbe::ReplicaIdentities(editor, world);
			REQUIRE(restarted.size() == 1);
			REQUIRE(restartedIdentities.size() == 1);
			CHECK(restartedIdentities.front() != originalIdentities.front());
			CHECK(restartedIdentities.front() != originalIdentities.back());
		} else if (removeBoth || removeOtherBeforeDrain) {
			CHECK(studio::ToolsProbe::ReplicaWorlds(editor, world).empty());
		} else {
			CHECK(studio::ToolsProbe::ReplicaWorlds(editor, world) == std::vector<studio::WorldId>{kept});
		}
		if (!restartBeforeRemove) {
			CHECK_FALSE(editor.Universe->NameOf(selected).IsValid());
			CHECK_FALSE(studio::ToolsProbe::HasOpenViewport(editor, selected));
			CHECK(editor.Universe->NameOf(kept).IsValid() == !(removeBoth || removeOtherBeforeDrain));
		}
		editor.Plugins.clear();
	}

	SECTION("client close reserves a different pending removal") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		bool requestedFromClose = false;
		bool acceptedFromClose = false;
		studio::CppPluginDefinition definition;
		definition.Manifest.Id = "test.client-close-removal";
		definition.Manifest.Name = "Client close removal";
		definition.Manifest.Runs = studio::PluginTarget(studio::PluginRunTarget::PlaytestClient);
		definition.Open = [](studio::CppPluginContext &, std::string &) { return true; };
		definition.Close = [&](studio::CppPluginContext &context) {
			if (!requestedFromClose) {
				requestedFromClose = true;
				acceptedFromClose = studio::ToolsProbe::RemovePlayer(*context.Owner, world);
			}
		};
		std::string error;
		auto registration = studio::RegisterCppPlugin(definition, error);
		INFO(error);
		REQUIRE(registration.IsOpen());
		editor.LoadPlugins();
		for (int i = 0; i < 3; ++i)
			REQUIRE(studio::ToolsProbe::SpawnPlayer(editor, world));
		const auto original = studio::ToolsProbe::ReplicaWorlds(editor, world);
		REQUIRE(original.size() == 3);
		// Keep the test control at the same coordinates as the other toolbar fixtures.
		editor.Plugins.clear();

		studio::LoadedCppPlugin plugin;
		plugin.Manifest.Id = "toolbar-multi-remove-test";
		plugin.Manifest.Name = "Toolbar multi remove test";
		plugin.Native = true;
		plugin.Running = true;
		studio::PluginToolbar toolbar;
		toolbar.Name = "Actions";
		toolbar.Id = "actions";
		toolbar.Placement = studio::PluginToolbarPlacement::Pinned;
		toolbar.Rows.push_back(studio::PluginToolbarTrack{"row-1"});
		toolbar.Columns.push_back(studio::PluginToolbarTrack{"action"});
		studio::PluginButton button;
		button.Name = "Remove";
		button.Id = "remove";
		button.Kind = studio::PluginControlKind::Button;
		button.Width = 360.0f;
		button.Row = "row-1";
		button.Column = "action";
		bool accepted = false;
		button.NativeOnClick = [&](engine::script::HostArguments) {
			accepted = studio::ToolsProbe::RemovePlayer(editor, world);
			accepted = studio::ToolsProbe::RemovePlayer(editor, world) && accepted;
		};
		toolbar.Buttons.push_back(std::move(button));
		plugin.Toolbars.push_back(std::move(toolbar));
		studio::ToolsProbe::AddPlugin(editor, plugin);
		DrawPluginToolbar(editor, ImVec2(-1.0f, -1.0f), false);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), false);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), true);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), false);
		REQUIRE(accepted);
		CHECK(studio::ToolsProbe::ReplicaWorlds(editor, world) == original);
		studio::ToolsProbe::ApplyWorldActions(editor);
		CHECK(requestedFromClose);
		CHECK(acceptedFromClose);
		studio::ToolsProbe::ApplyWorldActions(editor);
		CHECK(studio::ToolsProbe::ReplicaWorlds(editor, world).empty());
		for (const auto replica : original)
			CHECK_FALSE(editor.Universe->NameOf(replica).IsValid());
		editor.Plugins.clear();
	}

	SECTION("toolbar callback can change a running world's mode") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		REQUIRE(editor.IsRunning(world));
		studio::RunMode requested = studio::RunMode::Edit;
		engine::world::WorldId second;
		bool stopFirst = false;
		bool stopAllFirst = false;
		const auto startSecond = [&] {
			second = editor.Universe->Create({.Name = Name("other")});
			editor.Universe->Enter(second, [](Store &store) { engine::scene::InstallServices(store); });
			REQUIRE(editor.BeginRun(second, studio::RunMode::Server));
		};
		SECTION("stop") {
			requested = studio::RunMode::Edit;
		}
		SECTION("switch to play") {
			requested = studio::RunMode::Play;
		}
		SECTION("stop two worlds") {
			startSecond();
		}
		SECTION("stop then play the same world") {
			stopFirst = true;
			requested = studio::RunMode::Play;
		}
		SECTION("stop all then play one world") {
			startSecond();
			stopAllFirst = true;
			requested = studio::RunMode::Play;
		}
		studio::LoadedCppPlugin plugin;
		plugin.Manifest.Id = "toolbar-stop-test";
		plugin.Manifest.Name = "Toolbar stop test";
		plugin.Native = true;
		plugin.Running = true;
		studio::PluginToolbar toolbar;
		toolbar.Name = "Actions";
		toolbar.Id = "actions";
		toolbar.Placement = studio::PluginToolbarPlacement::Pinned;
		toolbar.Rows.push_back(studio::PluginToolbarTrack{"row-1"});
		toolbar.Columns.push_back(studio::PluginToolbarTrack{"action"});
		studio::PluginButton button;
		button.Name = "Stop";
		button.Id = "stop";
		button.Kind = studio::PluginControlKind::Button;
		button.Width = 360.0f;
		button.Row = "row-1";
		button.Column = "action";
		int callbacks = 0;
		button.NativeOnClick = [&](engine::script::HostArguments) {
			++callbacks;
			if (stopAllFirst) editor.EndAllRuns();
			if (stopFirst) editor.SetRunMode(world, studio::RunMode::Edit);
			editor.SetRunMode(world, requested);
			if (second.IsValid() && !stopAllFirst) editor.SetRunMode(second, studio::RunMode::Edit);
		};
		toolbar.Buttons.push_back(std::move(button));
		plugin.Toolbars.push_back(std::move(toolbar));
		studio::ToolsProbe::AddPlugin(editor, plugin);
		DrawPluginToolbar(editor, ImVec2(-1.0f, -1.0f), false);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), false);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), true);
		DrawPluginToolbar(editor, ImVec2(100.0f, 60.0f), false);
		CHECK(callbacks == 1);
		CHECK(editor.IsRunning(world));
		studio::ToolsProbe::ApplyWorldActions(editor);
		CHECK(editor.ModeOf(world) == requested);
		if (second.IsValid()) CHECK_FALSE(editor.IsRunning(second));
		editor.Plugins.clear();
	}

	SECTION("a plugin heartbeat transport request drains without a rendered frame") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		studio::ToolsProbe::SetActiveWorld(editor, world);
		editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		bool requested = false;
		studio::CppPluginDefinition definition;
		definition.Manifest.Id = "test.heartbeat-transport";
		definition.Manifest.Name = "Heartbeat transport";
		definition.Open = [](studio::CppPluginContext &, std::string &) { return true; };
		definition.Heartbeat = [&](studio::CppPluginContext &context, float, std::string &) {
			if (!requested) {
				requested = true;
				context.Owner->SetRunMode(world, studio::RunMode::Edit);
			}
			return true;
		};
		std::string error;
		auto registration = studio::RegisterCppPlugin(definition, error);
		INFO(error);
		REQUIRE(registration.IsOpen());
		editor.LoadPlugins();
		editor.PumpPlugins(0.0f);
		REQUIRE(requested);
		editor.PumpPlugins(0.0f);
		CHECK_FALSE(editor.IsRunning(world));
	}
}

TEST_CASE("locking, anchoring and pivots are part properties with distinct effects", "[studio][tools]") {
	SECTION("a locked part lets the ray through to what is behind it") {
		engine::scene::EnsureClassTree();
		Store store("tools");

		const Entity front = Place(store, "Wall", 0.0f);
		const Entity behind = Place(store, "Switch", -8.0f);

		// Down the negative Z axis, through both.
		const Ray ray{Vector3{0.0f, 0.0f, 10.0f}, Vector3{0.0f, 0.0f, -1.0f}};

		CHECK(PickThrough(store, ray) == front);

		bool locked = true;
		REQUIRE(store.SetProperty(front, Name("Locked"), &locked, sizeof(locked)));

		// **This is the assertion the whole design turns on.** Filtering the *hit*
		// would answer `NULL_ENTITY` here - the locked wall would still swallow the
		// ray and make the thing behind it unclickable, which is the opposite of
		// what locking a wall is for.
		CHECK(PickThrough(store, ray) == behind);

		locked = false;
		REQUIRE(store.SetProperty(front, Name("Locked"), &locked, sizeof(locked)));
		CHECK(PickThrough(store, ray) == front);
	}

	SECTION("a pivot offset is written and reset through its property") {
		engine::scene::EnsureClassTree();
		Store store("tools");

		const Entity part = Place(store, "Door", 0.0f);

		engine::core::CFrame offset;
		REQUIRE(store.GetProperty(part, Name("PivotOffset"), &offset, sizeof(offset)));
		CHECK(offset.Position == Vector3::Zero);

		// A hinge on the edge of a one-stud door.
		offset.Position = Vector3{-0.5f, 0.0f, 0.0f};
		REQUIRE(store.SetProperty(part, Name("PivotOffset"), &offset, sizeof(offset)));

		// **`GetPivot` composes the placement with the offset**, which is what makes
		// a pivot edit visible without the part moving - and is the arithmetic the
		// gizmo has to undo to turn a world drag into a local offset.
		CHECK(engine::scene::PivotOf(store, part).Position.X == -0.5f);

		const auto *transform = store.Get<Transform>(part);
		REQUIRE(transform != nullptr);
		CHECK(transform->Frame.Position == Vector3::Zero);

		// Reset, which is the button.
		const engine::core::CFrame identity;
		REQUIRE(store.SetProperty(part, Name("PivotOffset"), &identity, sizeof(identity)));
		CHECK(engine::scene::PivotOf(store, part).Position == Vector3::Zero);
	}

	SECTION("anchoring is a structural change and locking is not") {
		engine::scene::EnsureClassTree();
		Store store("tools");

		const Entity part = Place(store, "Crate", 0.0f);

		// The two toolbar toggles look alike and are not: anchored decides whether
		// the physics moves it - which is `scene::Simulated` coming off the row -
		// and locked decides whether a person can grab it, which is a byte.
		bool anchored = false;
		REQUIRE(store.GetProperty(part, Name("Anchored"), &anchored, sizeof(anchored)));

		anchored = true;
		REQUIRE(store.SetProperty(part, Name("Anchored"), &anchored, sizeof(anchored)));
		CHECK_FALSE(store.Has<engine::scene::Simulated>(part));

		bool locked = true;
		REQUIRE(store.SetProperty(part, Name("Locked"), &locked, sizeof(locked)));

		// Still anchored, and still there. A structural write and a field write on
		// one entity in one frame is the ordinary case for these two buttons.
		REQUIRE(store.GetProperty(part, Name("Anchored"), &anchored, sizeof(anchored)));
		CHECK(anchored);
		CHECK(store.Get<Visual>(part)->Locked);
	}
}

TEST_CASE("Studio control input arrives once across frame boundaries", "[studio][control][automation]") {
	SECTION("Studio control text and wheel input arrive once across frame boundaries") {
		Context context;
		REQUIRE(SDL_Init(SDL_INIT_EVENTS));
		struct ControlEventsLifetime {
			~ControlEventsLifetime() {
				SDL_QuitSubSystem(SDL_INIT_EVENTS);
			}
		} eventsLifetime;
		studio::Editor editor;
		studio::ToolsProbe::PrepareTransport(editor);
		engine::ui::InterfaceSettings settings;
		settings.DisplayWidth = 640;
		settings.DisplayHeight = 480;
		REQUIRE(editor.Interface.Initialise(editor.Renderer, nullptr, settings));
		editor.EnableControlFeatures();

		const auto call = [&](std::string_view name, nlohmann::json arguments) {
			const nlohmann::json request{
				{"jsonrpc", "2.0"},
				{"id", 1},
				{"method", "tools/call"},
				{"params", {{"name", name}, {"arguments", std::move(arguments)}}},
			};
			const auto response = nlohmann::json::parse(editor.ControlSurface.Answer(request.dump()));
			REQUIRE(response.contains("result"));
			const auto &result = response.at("result");
			INFO(result.dump());
			REQUIRE_FALSE(result.value("isError", false));
			const auto payload =
				nlohmann::json::parse(result.at("content").at(0).at("text").get<std::string>());
			REQUIRE(payload.at("queued").get<bool>());
		};
		const auto observe = [&](std::string_view expectedText, float expectedWheel) {
			editor.Interface.Begin(1.0f / 60.0f);
			const auto &io = ImGui::GetIO();
			CHECK(io.InputQueueCharacters.Size == static_cast<int>(expectedText.size()));
			for (int index = 0;
				 index < io.InputQueueCharacters.Size && index < static_cast<int>(expectedText.size());
				 ++index)
				CHECK(
					io.InputQueueCharacters[index] ==
					static_cast<ImWchar>(expectedText[static_cast<size_t>(index)])
				);
			CHECK(io.MouseWheel == expectedWheel);
			CHECK(io.MouseWheelH == 0.0f);
			CHECK(io.MousePos.x == 320.0f);
			CHECK(io.MousePos.y == 240.0f);
			editor.Interface.End();
			studio::ToolsProbe::FinishInputFrame(editor);
		};

		// Match the host: RPC admission follows this frame's SDL pump. The queued
		// text must remain owned until the following pump consumes it.
		studio::ToolsProbe::PumpInput(editor);
		call("emulate_mouse_move", {{"x", 320.0f}, {"y", 240.0f}});
		const std::string expected = "verification/v0261-far.aproc";
		std::string submitted = expected;
		call("emulate_text", {{"text", submitted}});
		submitted.assign(128, 'x');
		call("emulate_mouse_wheel", {{"notches", 2.0f}});
		call("emulate_mouse_wheel", {{"notches", 3.0f}});
		observe({}, 0.0f);
		studio::ToolsProbe::PumpInput(editor);
		observe(expected, 5.0f);

		// Consumption releases the retained text request. A second request and
		// oppositely signed wheel events must neither replay nor erase the first.
		call("emulate_text", {{"text", "!"}});
		call("emulate_mouse_wheel", {{"notches", -1.25f}});
		call("emulate_mouse_wheel", {{"notches", 0.25f}});
		observe({}, 0.0f);
		studio::ToolsProbe::PumpInput(editor);
		observe("!", -1.0f);
		studio::ToolsProbe::PumpInput(editor);
		observe({}, 0.0f);
	}

	SECTION("Studio omitted-down clicks wait for a presented hover and release once") {
		Context context;
		REQUIRE(SDL_Init(SDL_INIT_EVENTS));
		struct ControlEventsLifetime {
			~ControlEventsLifetime() {
				SDL_QuitSubSystem(SDL_INIT_EVENTS);
			}
		} eventsLifetime;
		studio::Editor editor;
		studio::ToolsProbe::PrepareTransport(editor);
		engine::ui::InterfaceSettings settings;
		settings.DisplayWidth = 1024;
		settings.DisplayHeight = 720;
		REQUIRE(editor.Interface.Initialise(editor.Renderer, nullptr, settings));
		editor.EnableControlFeatures();

		const auto call = [&](uint32_t id, std::string_view tool, nlohmann::json arguments) {
			const nlohmann::json request{
				{"jsonrpc", "2.0"},
				{"id", id},
				{"method", "tools/call"},
				{"params", {{"name", tool}, {"arguments", std::move(arguments)}}},
			};
			const auto response = nlohmann::json::parse(editor.ControlSurface.Answer(request.dump()));
			REQUIRE(response.contains("result"));
			const auto &result = response.at("result");
			INFO(result.dump());
			REQUIRE_FALSE(result.value("isError", false));
			const auto payload =
				nlohmann::json::parse(result.at("content").at(0).at("text").get<std::string>());
			REQUIRE(payload.at("queued").get<bool>());
		};
		struct PresentedFrame {
			ImVec2 AssetsCenter{};
			ImVec2 ButtonCenter{};
			bool WorldsSelected = false;
			bool AssetsSelected = false;
			bool AssetsHovered = false;
			bool ButtonHovered = false;
			bool ButtonActivated = false;
			bool LeftDown = false;
			bool LeftClicked = false;
			bool LeftReleased = false;
		};
		const auto drawFrame = [&] {
			PresentedFrame result;
			editor.Interface.Begin(1.0f / 60.0f);
			ImGui::SetNextWindowPos(ImVec2(60.0f, 60.0f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(360.0f, 220.0f), ImGuiCond_Always);
			ImGui::Begin(
				"Control click tabs",
				nullptr,
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings
			);
			if (ImGui::BeginTabBar("##control-click-tabs")) {
				result.WorldsSelected = ImGui::BeginTabItem("Worlds");
				if (result.WorldsSelected) {
					ImGui::TextUnformatted("World contents");
					ImGui::EndTabItem();
				}
				result.AssetsSelected = ImGui::BeginTabItem("Assets");
				result.AssetsHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
				const ImVec2 selectedAssetsMin = ImGui::GetItemRectMin();
				const ImVec2 selectedAssetsMax = ImGui::GetItemRectMax();
				result.AssetsCenter = ImVec2(
					(selectedAssetsMin.x + selectedAssetsMax.x) * 0.5f,
					(selectedAssetsMin.y + selectedAssetsMax.y) * 0.5f
				);
				if (result.AssetsSelected) {
					ImGui::TextUnformatted("Asset contents");
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
			ImGui::End();

			ImGui::SetNextWindowPos(ImVec2(570.0f, 60.0f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(340.0f, 220.0f), ImGuiCond_Always);
			ImGui::Begin(
				"Control click button",
				nullptr,
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings
			);
			result.ButtonActivated = ImGui::Button("Invoke once");
			result.ButtonHovered = ImGui::IsItemHovered();
			const ImVec2 buttonMin = ImGui::GetItemRectMin();
			const ImVec2 buttonMax = ImGui::GetItemRectMax();
			result.ButtonCenter =
				ImVec2((buttonMin.x + buttonMax.x) * 0.5f, (buttonMin.y + buttonMax.y) * 0.5f);
			ImGui::End();

			const ImGuiIO &io = ImGui::GetIO();
			result.LeftDown = io.MouseDown[ImGuiMouseButton_Left];
			result.LeftClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
			result.LeftReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
			editor.Interface.End();
			studio::ToolsProbe::FinishInputFrame(editor);
			return result;
		};
		const auto advance = [&] {
			studio::ToolsProbe::PumpInput(editor);
			return drawFrame();
		};

		PresentedFrame initial;
		for (uint32_t frame = 0; frame < 3; ++frame)
			initial = advance();
		CHECK(initial.WorldsSelected);
		CHECK_FALSE(initial.AssetsSelected);

		studio::ToolsProbe::PumpInput(editor);
		call(1, "emulate_mouse_move", {{"x", initial.ButtonCenter.x}, {"y", initial.ButtonCenter.y}});
		const PresentedFrame pointerInOtherWindow = drawFrame();
		CHECK(pointerInOtherWindow.ButtonHovered);
		CHECK_FALSE(pointerInOtherWindow.AssetsHovered);

		studio::ToolsProbe::PumpInput(editor);
		call(
			2,
			"emulate_click",
			{{"x", initial.AssetsCenter.x}, {"y", initial.AssetsCenter.y}, {"button", "left"}}
		);
		CHECK(studio::ToolsProbe::HasPendingControlClick(editor));
		// Polling the motion cannot advance the click phase without a presented ImGui frame.
		studio::ToolsProbe::PumpInput(editor);
		CHECK(studio::ToolsProbe::HasPendingControlClick(editor));

		const PresentedFrame hoverBeforePress = drawFrame();
		CHECK(hoverBeforePress.AssetsHovered);
		CHECK_FALSE(hoverBeforePress.LeftDown);
		CHECK(studio::ToolsProbe::HasPendingControlClick(editor));

		uint32_t tabDownFrames = 0;
		uint32_t tabClickEdges = 0;
		uint32_t tabReleaseEdges = 0;
		bool assetsSelected = false;
		for (uint32_t attempt = 0; attempt < 8 && studio::ToolsProbe::HasPendingControlClick(editor);
			 ++attempt) {
			const PresentedFrame frame = advance();
			if (frame.LeftDown) ++tabDownFrames;
			if (frame.LeftClicked) ++tabClickEdges;
			if (frame.LeftReleased) ++tabReleaseEdges;
			assetsSelected = assetsSelected || frame.AssetsSelected;
		}
		CHECK_FALSE(studio::ToolsProbe::HasPendingControlClick(editor));
		CHECK(assetsSelected);
		CHECK(tabDownFrames == 1);
		CHECK(tabClickEdges == 1);
		CHECK(tabReleaseEdges == 1);

		for (uint32_t frame = 0; frame < 3; ++frame) {
			const PresentedFrame idle = advance();
			CHECK_FALSE(idle.LeftDown);
			CHECK_FALSE(idle.LeftClicked);
			CHECK_FALSE(idle.ButtonActivated);
			CHECK(idle.AssetsSelected);
		}

		studio::ToolsProbe::PumpInput(editor);
		call(
			3,
			"emulate_click",
			{{"x", initial.ButtonCenter.x}, {"y", initial.ButtonCenter.y}, {"button", "left"}}
		);
		const PresentedFrame buttonHover = drawFrame();
		CHECK(buttonHover.ButtonHovered);
		CHECK_FALSE(buttonHover.LeftDown);

		uint32_t buttonDownFrames = 0;
		uint32_t buttonClickEdges = 0;
		uint32_t buttonReleaseEdges = 0;
		uint32_t buttonActivations = 0;
		for (uint32_t attempt = 0; attempt < 8 && studio::ToolsProbe::HasPendingControlClick(editor);
			 ++attempt) {
			const PresentedFrame frame = advance();
			if (frame.LeftDown) ++buttonDownFrames;
			if (frame.LeftClicked) ++buttonClickEdges;
			if (frame.LeftReleased) ++buttonReleaseEdges;
			if (frame.ButtonActivated) ++buttonActivations;
		}
		CHECK_FALSE(studio::ToolsProbe::HasPendingControlClick(editor));
		CHECK(buttonDownFrames == 1);
		CHECK(buttonClickEdges == 1);
		CHECK(buttonReleaseEdges == 1);
		CHECK(buttonActivations == 1);
		for (uint32_t frame = 0; frame < 3; ++frame) {
			const PresentedFrame idle = advance();
			CHECK_FALSE(idle.LeftDown);
			CHECK_FALSE(idle.LeftClicked);
			CHECK_FALSE(idle.ButtonActivated);
		}
	}
}

TEST_CASE(
	"breakpoints and the call stack act on the right script and frame", "[studio][tools][debugger][input]"
) {
	SECTION("clicking a shader gutter does not create a breakpoint") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::OpenScript tab;
		tab.Path = Name("gutter-shader.glsl");
		tab.Shader = true;
		tab.Text = "void main() {}";
		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(300, 200), ImGuiCond_Always);
			ImGui::Begin(
				"shader gutter test", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings
			);
			studio::ToolsProbe::DrawGutter(editor, tab);
			ImGui::End();
			ImGui::Render();
		};
		frame(ImVec2(-1, -1), false);
		ImGuiWindow *gutter = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (std::string_view(candidate->Name).find("##gutter") != std::string_view::npos)
				gutter = candidate;
		}
		REQUIRE(gutter != nullptr);
		const ImVec2 point(
			gutter->DC.CursorStartPos.x + 4.0f,
			gutter->DC.CursorStartPos.y + ImGui::GetTextLineHeight() * 0.5f
		);
		frame(point, false);
		frame(point, true);
		frame(point, false);
		CHECK(studio::ToolsProbe::BreakpointCount(editor) == 0);
	}

	SECTION("shader gutters do not display a shared script breakpoint") {
		Context context;
		TemporaryConfig config;
		studio::Editor editor;
		studio::OpenScript tab;
		tab.Path = Name("shared-gutter.luau");
		tab.Shader = true;
		tab.Text = "first";
		const auto frame = [&](ImVec2 mouse, bool down) {
			ImGui::GetIO().AddMousePosEvent(mouse.x, mouse.y);
			ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(300, 200), ImGuiCond_Always);
			ImGui::Begin(
				"shared gutter test", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings
			);
			studio::ToolsProbe::DrawGutter(editor, tab);
			ImGui::End();
			ImGui::Render();
			return ImGui::GetDrawData()->TotalVtxCount;
		};
		const ImVec2 away(-1, -1);
		frame(away, false);
		const int withoutBreakpoint = frame(away, false);
		studio::ToolsProbe::ToggleBreakpoint(editor, tab.Path, 1);
		REQUIRE(studio::ToolsProbe::BreakpointCount(editor) == 1);
		CHECK(frame(away, false) == withoutBreakpoint);
		ImGuiWindow *gutter = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (std::string_view(candidate->Name).find("##gutter") != std::string_view::npos)
				gutter = candidate;
		}
		REQUIRE(gutter != nullptr);
		const ImVec2 point(
			gutter->DC.CursorStartPos.x + 4.0f,
			gutter->DC.CursorStartPos.y + ImGui::GetTextLineHeight() * 0.5f
		);
		frame(point, false);
		frame(point, true);
		frame(point, false);
		CHECK(studio::ToolsProbe::BreakpointCount(editor) == 1);
		tab.Shader = false;
		CHECK(frame(away, false) > withoutBreakpoint);
	}

	SECTION("removing a gutter breakpoint updates its marker immediately") {
		Context context;
		studio::Editor editor;
		studio::OpenScript tab;
		tab.Path = Name("gutter-test.luau");
		tab.Text = "first\nsecond";
		studio::ToolsProbe::ToggleBreakpoint(editor, tab.Path, 1);
		studio::ToolsProbe::ToggleBreakpoint(editor, tab.Path, 2);
		REQUIRE(studio::ToolsProbe::BreakpointCount(editor) == 2);

		const auto frame = [&](ImVec2 mouse, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(300, 200), ImGuiCond_Always);
			ImGui::Begin(
				"gutter test", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings
			);
			studio::ToolsProbe::DrawGutter(editor, tab);
			ImGui::End();
			ImGui::Render();
			return ImGui::GetDrawData()->TotalVtxCount;
		};
		frame(ImVec2(-1, -1), false);
		ImGuiWindow *gutter = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (std::string_view(candidate->Name).find("##gutter") != std::string_view::npos)
				gutter = candidate;
		}
		REQUIRE(gutter != nullptr);
		const ImVec2 point(
			gutter->DC.CursorStartPos.x + 4.0f,
			gutter->DC.CursorStartPos.y + ImGui::GetTextLineHeight() * 0.5f
		);
		frame(point, false);
		frame(point, true);
		const int clickedVertices = frame(point, false);
		REQUIRE(studio::ToolsProbe::BreakpointCount(editor) == 1);
		const int nextVertices = frame(point, false);
		CHECK(clickedVertices == nextVertices);
	}

	SECTION("breakpoints remain editable before a world is running") {
		Context context;
		studio::Editor editor;
		studio::ToolsProbe::ToggleBreakpoint(editor, Name("probe.luau"), 12);
		REQUIRE(studio::ToolsProbe::BreakpointCount(editor) == 1);
		const auto frame = [&] {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(800, 500), ImGuiCond_Always);
			studio::ToolsProbe::DrawDebugger(editor);
			ImGui::Render();
		};
		frame();
		frame();
		const ImGuiWindow *window = ImGui::FindWindowByName("Debugger");
		REQUIRE(window != nullptr);
		const auto *point =
			reinterpret_cast<const void *>(static_cast<uintptr_t>(studio::ToolsProbe::BreakpointId(editor)));
		const ImGuiID pointId = ImHashData(&point, sizeof(point), window->ID);
		ImGui::ActivateItemByID(ImHashStr("##on", 0, pointId));
		frame();
		CHECK_FALSE(studio::ToolsProbe::BreakpointEnabled(editor));
		ImGui::ActivateItemByID(ImHashStr("x", 0, pointId));
		frame();
		CHECK(studio::ToolsProbe::BreakpointCount(editor) == 0);
	}

	SECTION("debugger capture selection follows the hit as the log rolls") {
		Context context;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Enter(world, [&](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		for (int line = 0; line < 64; ++line)
			studio::ToolsProbe::RecordDebuggerHit(editor, world, line);
		const auto frame = [&] {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(800, 650), ImGuiCond_Always);
			studio::ToolsProbe::DrawDebugger(editor);
			studio::ToolsProbe::DrawCallStack(editor);
			ImGui::Render();
		};
		frame();
		frame();
		const ImGuiWindow *window = ImGui::FindWindowByName("Debugger");
		REQUIRE(window != nullptr);
		ImGuiWindow *child = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			if (std::string_view(candidate->Name).find("##hits") != std::string_view::npos) child = candidate;
		}
		REQUIRE(child != nullptr);
		const std::string hitLabel =
			"###hit" + std::to_string(studio::ToolsProbe::DebuggerHitId(editor, world, 62));
		ImGui::ActivateItemByID(child->GetID(hitLabel.c_str()));
		frame();
		REQUIRE(studio::ToolsProbe::SelectedDebuggerLine(editor, world) == 62);
		SECTION("a retained capture stays selected") {
			studio::ToolsProbe::RecordDebuggerHit(editor, world, 64);
			frame();
			CHECK(studio::ToolsProbe::SelectedDebuggerLine(editor, world) == 62);
		}
		SECTION("an evicted capture clears its selection") {
			const int last = 62 + static_cast<int>(engine::script::Debugger::MAXIMUM_CAPTURES);
			for (int line = 64; line <= last; ++line)
				studio::ToolsProbe::RecordDebuggerHit(editor, world, line);
			frame();
			CHECK(studio::ToolsProbe::SelectedDebuggerLine(editor, world) == -1);
		}
		SECTION("clearing and recording again cannot select a new capture") {
			studio::ToolsProbe::ClearDebuggerHits(editor, world);
			studio::ToolsProbe::RecordDebuggerHit(editor, world, 62);
			frame();
			CHECK(studio::ToolsProbe::SelectedDebuggerLine(editor, world) == -1);
		}
		SECTION("restarting a runtime cannot select a new capture") {
			studio::ToolsProbe::StopWorld(editor, world);
			REQUIRE(studio::ToolsProbe::BeginServer(editor));
			studio::ToolsProbe::RecordDebuggerHit(editor, world, 62);
			frame();
			CHECK(studio::ToolsProbe::SelectedDebuggerLine(editor, world) == -1);
		}
		SECTION("clearing another world's captures preserves the selection") {
			const auto other = editor.Universe->Create({.Name = Name("other")});
			editor.Universe->Enter(other, [&](Store &store) { engine::scene::InstallServices(store); });
			REQUIRE(studio::ToolsProbe::StartServer(editor, other));
			studio::ToolsProbe::RecordDebuggerHit(editor, other, 20);
			frame();
			const auto *identity = reinterpret_cast<const void *>(
				static_cast<uintptr_t>(studio::ToolsProbe::RuntimeId(editor, other))
			);
			const ImGuiID otherId = ImHashData(&identity, sizeof(identity), window->ID);
			ImGui::ActivateItemByID(ImHashStr("Clear caught", 0, otherId));
			frame();
			CHECK(studio::ToolsProbe::DebuggerHitCount(editor, other) == 0);
			CHECK(studio::ToolsProbe::SelectedDebuggerLine(editor, world) == 62);
		}
	}

	SECTION("the breakpoint history panel shows a run, compares two hits and outlives Stop") {
		using engine::script::BreakAction;
		Context context;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Enter(world, [&](Store &store) { engine::scene::InstallServices(store); });
		const auto frame = [&] {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(1000, 800), ImGuiCond_Always);
			studio::ToolsProbe::DrawHistory(editor);
			ImGui::Render();
		};
		// A closed panel makes no window, and an open one with no run says so.
		frame();
		CHECK(ImGui::FindWindowByName("Breakpoint History") == nullptr);
		studio::ToolsProbe::ShowHistory(editor, "probe.luau", 4);
		frame();
		REQUIRE(ImGui::FindWindowByName("Breakpoint History") != nullptr);

		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		engine::script::Breakpoint point;
		point.Source = "probe.luau";
		point.Line = 4;
		point.Action = BreakAction::Capture | BreakAction::Profile;
		studio::ToolsProbe::RunProbe(
			editor,
			world,
			point,
			"local total = 0\nlocal kept = {}\nfor i = 1, 8 do\n\ttotal += i\n\tkept[i] = { total }\nend\n"
		);
		studio::BreakpointHistoryView &view = studio::ToolsProbe::HistoryView(editor);
		frame();
		frame();
		REQUIRE(view.Table.Rows.size() == 8);
		CHECK(std::ranges::any_of(view.Table.Columns, [](const auto &column) {
			return column.Name == "total" && column.Numeric;
		}));

		// Two rows picked, and then the other tab.
		view.Picked = view.Table.Rows[1]->CaptureId;
		frame();
		view.Compared = view.Table.Rows[5]->CaptureId;
		frame();
		ImGuiWindow *detail = nullptr;
		for (ImGuiWindow *candidate : GImGui->Windows) {
			// The table inside it is a window too, and has this one's name in its own.
			const std::string_view name(candidate->Name);
			if (name.find("##detail") == std::string_view::npos) continue;
			if (detail == nullptr || name.size() < std::string_view(detail->Name).size()) detail = candidate;
		}
		REQUIRE(detail != nullptr);
		const ImGuiID tabs = detail->GetID("##views");
		const ImGuiTabBar *bar = GImGui->TabBars.GetByKey(tabs);
		REQUIRE(bar != nullptr);
		const ImGuiID profile = ImHashStr("Profile", 0, tabs);
		ImGui::ActivateItemByID(profile);
		frame();
		frame();
		CHECK(bar->SelectedTabId == profile);
		view.Iteration = 3;
		view.Value = studio::FlameValue::Allocated;
		frame();

		// The runtime is gone after Stop, and what it saw is not.
		studio::ToolsProbe::StopWorld(editor, world);
		const auto runs = studio::ToolsProbe::DebugRuns(editor);
		REQUIRE(runs.size() == 1);
		CHECK(runs.front().Ended);
		CHECK(runs.front().Debug->Latest().size() == 8);
		frame();
		CHECK(view.Run == runs.front().Identity);
		ImGui::ActivateItemByID(ImHashStr("History", 0, tabs));
		frame();
		frame();
		CHECK(view.Table.Rows.size() == 8);
		CHECK(view.Table.Rows.front()->HitIndex == 1);
	}

	SECTION("call stack keyboard activation distinguishes recursive frames") {
		Context context;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		const auto world = editor.Universe->Worlds().front();
		editor.Universe->Enter(world, [&](Store &store) { engine::scene::InstallServices(store); });
		REQUIRE(studio::ToolsProbe::BeginServer(editor));
		studio::ToolsProbe::PrepareRecursiveCapture(editor, world);
		const auto frame = [&] {
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(800, 500), ImGuiCond_Always);
			studio::ToolsProbe::DrawCallStack(editor);
			ImGui::Render();
		};
		frame();
		frame();
		ImGuiWindow *window = ImGui::FindWindowByName("Call Stack");
		REQUIRE(window != nullptr);
		ImGuiTable *table = ImGui::TableFindByID(window->GetID("##callstack"));
		REQUIRE(table != nullptr);
		const float rowHeight = table->RowPosY2 - table->RowPosY1;
		REQUIRE(rowHeight > 0);
		ImGui::GetIO().AddMousePosEvent(
			table->Columns[1].WorkMinX + 5.0f, table->RowPosY1 - rowHeight * 0.5f
		);
		frame();
		const ImGuiID firstRow = ImGui::GetHoveredID();
		REQUIRE(firstRow != 0);
		ImGui::ActivateItemByID(firstRow);
		frame();
		CHECK(studio::ToolsProbe::SelectedDebuggerFrame(editor) == 0);
		ImGui::GetIO().AddMousePosEvent(
			table->Columns[1].WorkMinX + 5.0f, table->RowPosY1 + rowHeight * 0.5f
		);
		frame();
		const ImGuiID secondRow = ImGui::GetHoveredID();
		REQUIRE(secondRow != 0);
		CHECK(secondRow != firstRow);
		ImGui::ActivateItemByID(secondRow);
		frame();
		CHECK(studio::ToolsProbe::SelectedDebuggerFrame(editor) == 1);
	}
}

TEST_CASE("command bar walks multiple history entries", "[studio][command][input]") {
	Context context;
	studio::Editor editor;
	std::string first = "first()";
	std::string second = "second()";
	bool keyword = false;
	SECTION("commands ending with a call") {}
	SECTION("commands ending with a completion keyword") {
		first = "return true";
		second = "return false";
		keyword = true;
	}
	studio::ToolsProbe::PrepareCommandHistory(editor, first, second);
	const auto frame = [&] {
		ImGui::NewFrame();
		ImGui::SetNextWindowSize(ImVec2(700, 300), ImGuiCond_Always);
		studio::ToolsProbe::DrawCommandBar(editor);
		ImGui::Render();
	};
	for (int attempt = 0; attempt < 8 && !studio::ToolsProbe::CommandActive(editor); ++attempt)
		frame();
	REQUIRE(studio::ToolsProbe::CommandActive(editor));
	auto &io = ImGui::GetIO();
	const auto press = [&](ImGuiKey key) {
		io.AddKeyEvent(key, true);
		frame();
		io.AddKeyEvent(key, false);
		frame();
	};
	press(ImGuiKey_UpArrow);
	REQUIRE(studio::ToolsProbe::CommandText(editor) == second);
	CHECK_FALSE(studio::ToolsProbe::CommandPopupOpen(editor));
	frame();
	CHECK_FALSE(studio::ToolsProbe::CommandPopupOpen(editor));
	if (keyword) {
		io.AddKeyEvent(ImGuiMod_Ctrl, true);
		io.AddKeyEvent(ImGuiKey_Space, true);
		frame();
		io.AddKeyEvent(ImGuiKey_Space, false);
		io.AddKeyEvent(ImGuiMod_Ctrl, false);
		frame();
		REQUIRE(studio::ToolsProbe::CommandPopupOpen(editor));
		press(ImGuiKey_Escape);
		CHECK_FALSE(studio::ToolsProbe::CommandPopupOpen(editor));
	}
	press(ImGuiKey_UpArrow);
	CHECK(studio::ToolsProbe::CommandText(editor) == first);
	press(ImGuiKey_DownArrow);
	CHECK(studio::ToolsProbe::CommandText(editor) == second);
	press(ImGuiKey_DownArrow);
	CHECK(studio::ToolsProbe::CommandText(editor).empty());
	press(ImGuiKey_UpArrow);
	press(ImGuiKey_UpArrow);
	io.AddInputCharacter('!');
	frame();
	CHECK(studio::ToolsProbe::CommandText(editor) == first + "!");
	press(ImGuiKey_UpArrow);
	CHECK(studio::ToolsProbe::CommandText(editor) == second);
	io.AddKeyEvent(ImGuiMod_Ctrl, true);
	io.AddKeyEvent(ImGuiKey_A, true);
	frame();
	io.AddKeyEvent(ImGuiKey_A, false);
	io.AddKeyEvent(ImGuiMod_Ctrl, false);
	frame();
	io.AddInputCharactersUTF8("loc");
	frame();
	CHECK(studio::ToolsProbe::CommandPopupOpen(editor));
}

TEST_CASE("new worlds get editable names and never replace an existing one", "[studio][worlds][input]") {
	SECTION("new world names remain editable when they collide") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareWorldNameCollision(editor);
		const auto frame = [&] {
			ImGui::NewFrame();
			ImGui::SetNextWindowSize(ImVec2(700, 400), ImGuiCond_Always);
			studio::ToolsProbe::DrawWorlds(editor);
			studio::ToolsProbe::DrawDialogs(editor);
			ImGui::Render();
		};
		frame();
		frame();
		ImGuiWindow *worlds = ImGui::FindWindowByName("Worlds");
		REQUIRE(worlds != nullptr);
		ImGui::ActivateItemByID(worlds->GetID("New"));
		frame();
		frame();
		ImGuiWindow *popup = ImGui::FindWindowByName("New World");
		REQUIRE(popup != nullptr);
		REQUIRE(studio::ToolsProbe::AskingNewWorld(editor));
		const auto replaceName = [&](const char *text) {
			ImGui::ActivateItemByID(popup->GetID("##value"));
			frame();
			auto &io = ImGui::GetIO();
			io.AddKeyEvent(ImGuiMod_Ctrl, true);
			io.AddKeyEvent(ImGuiKey_A, true);
			frame();
			io.AddKeyEvent(ImGuiKey_A, false);
			io.AddKeyEvent(ImGuiMod_Ctrl, false);
			frame();
			io.AddInputCharactersUTF8(text);
			frame();
		};
		SECTION("the suggested name is available") {
			CHECK(studio::ToolsProbe::WorldNameBuffer(editor) != "World 2");
			ImGui::ActivateItemByID(popup->GetID("Create"));
			frame();
			CHECK(editor.Universe->Count() == 2);
		}
		SECTION("empty names are rejected and cancel closes the dialog") {
			ImGui::ActivateItemByID(popup->GetID("##value"));
			frame();
			auto &io = ImGui::GetIO();
			io.AddKeyEvent(ImGuiMod_Ctrl, true);
			io.AddKeyEvent(ImGuiKey_A, true);
			frame();
			io.AddKeyEvent(ImGuiKey_A, false);
			io.AddKeyEvent(ImGuiMod_Ctrl, false);
			io.AddKeyEvent(ImGuiKey_Backspace, true);
			frame();
			io.AddKeyEvent(ImGuiKey_Backspace, false);
			frame();
			REQUIRE(studio::ToolsProbe::WorldNameBuffer(editor).empty());
			io.AddKeyEvent(ImGuiKey_Enter, true);
			frame();
			io.AddKeyEvent(ImGuiKey_Enter, false);
			frame();
			CHECK(studio::ToolsProbe::AskingNewWorld(editor));
			CHECK(editor.Universe->Count() == 1);
			ImGui::ActivateItemByID(popup->GetID("Cancel"));
			frame();
			CHECK_FALSE(studio::ToolsProbe::AskingNewWorld(editor));
		}
		SECTION("an explicit duplicate can be corrected") {
			replaceName("World 2");
			REQUIRE(studio::ToolsProbe::WorldNameBuffer(editor) == "World 2");
			ImGui::ActivateItemByID(popup->GetID("Create"));
			frame();
			CHECK(editor.Universe->Count() == 1);
			REQUIRE(studio::ToolsProbe::AskingNewWorld(editor));
			replaceName("World 3");
			ImGui::ActivateItemByID(popup->GetID("Create"));
			frame();
			CHECK(editor.Universe->Count() == 2);
		}
	}

	SECTION("duplicate world creation leaves the existing world unchanged") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareWorldNameCollision(editor);
		studio::ToolsProbe::SetModified(editor, false);
		const auto existing = editor.Universe->Find(Name("World 2"));
		uint64_t identity = 0;
		editor.Universe->Enter(existing, [&](Store &store) { identity = store.Identity(); });
		CHECK_FALSE(studio::ToolsProbe::AddWorld(editor, Name("World 2")).IsValid());
		CHECK(editor.Universe->Count() == 1);
		CHECK_FALSE(studio::ToolsProbe::GameModified(editor));
		editor.Universe->Enter(existing, [&](Store &store) { CHECK(store.Identity() == identity); });
	}

	SECTION("new world creation during a tick does not enqueue a failed request") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareWorldNameCollision(editor);
		const auto world = editor.Universe->Worlds().front();
		bool called = false;
		REQUIRE(editor.Universe->OnState([&](auto, Store &, auto) {
			called = true;
			CHECK(editor.Universe->TickInFlight());
			CHECK_FALSE(studio::ToolsProbe::AddWorld(editor, Name("Queued world")).IsValid());
		}));
		REQUIRE(
			editor.Universe->SetState(world, engine::world::WorldState::Suspended) ==
			engine::world::WorldStatus::Ok
		);
		REQUIRE(called);
		editor.Universe->Tick(0.0f);
		CHECK_FALSE(editor.Universe->Find(Name("Queued world")).IsValid());
		CHECK(editor.Universe->Count() == 1);
	}
}

TEST_CASE("saved history selects records with matching timestamps independently", "[studio][diff][input]") {
	Context context;
	studio::Editor editor;
	studio::ToolsProbe::PrepareSavedChangeCollision(editor);
	const auto frame = [&] {
		ImGui::NewFrame();
		ImGui::SetNextWindowSize(ImVec2(800, 600), ImGuiCond_Always);
		studio::ToolsProbe::DrawDiff(editor);
		ImGui::Render();
	};
	frame();
	frame();
	ImGuiWindow *window = ImGui::FindWindowByName("Changes");
	REQUIRE(window != nullptr);
	ImGuiTabBar *tabs = ImGui::TabBarFindByID(window->GetID("##change-tabs"));
	REQUIRE(tabs != nullptr);
	const ImGuiID tabId = ImHashStr("Saved History", 0, tabs->ID);
	tabs->NextSelectedTabId = tabId;
	frame();
	frame();
	const ImGuiID comboId = ImHashStr("Record", 0, tabId);
	ImGui::ActivateItemByID(comboId);
	frame();
	frame();
	ImGuiWindow *popup = ImGui::FindWindowByName("##Combo_00");
	REQUIRE(popup != nullptr);
	auto &io = ImGui::GetIO();
	io.AddMousePosEvent(
		popup->DC.CursorStartPos.x + 10.0f,
		popup->DC.CursorStartPos.y + ImGui::GetTextLineHeightWithSpacing() * 1.5f
	);
	frame();
	io.AddMouseButtonEvent(0, true);
	frame();
	io.AddMouseButtonEvent(0, false);
	frame();
	CHECK(studio::ToolsProbe::SavedChangeSelection(editor) == 1);
}

TEST_CASE("play and run from a client view act on the scene it shows", "[studio][tools]") {
	Context context;
	TemporaryConfig config;
	engine::scene::RegisterSceneClasses();
	studio::Editor editor;
	studio::ToolsProbe::PrepareUnsavedGame(editor);
	const auto world = editor.Universe->Worlds().front();
	editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
	editor.SetRunMode(world, studio::RunMode::Play);
	REQUIRE(editor.ModeOf(world) == studio::RunMode::Play);
	const auto replicas = studio::ToolsProbe::ReplicaWorlds(editor, world);
	REQUIRE(replicas.size() == 1);
	const auto replica = replicas.front();

	CHECK_FALSE(studio::ToolsProbe::BeginRun(editor, replica, studio::RunMode::Server));
	editor.SetRunMode(replica, studio::RunMode::Server);
	CHECK(editor.ModeOf(world) == studio::RunMode::Play);
	CHECK(editor.ModeOf(replica) == studio::RunMode::Edit);

	REQUIRE(studio::ToolsProbe::FocusViewportOn(editor, replica) == replica);
	CHECK(studio::ToolsProbe::Ready(editor, studio::Action::ClientSettings));
	SECTION("Run switches the shown scene from Play to Run") {
		studio::ToolsProbe::RunOperator(editor, studio::Action::RunServer);
		CHECK(editor.ModeOf(world) == studio::RunMode::Server);
		CHECK(studio::ToolsProbe::ReplicaWorlds(editor, world).empty());
	}
	SECTION("Play stops the shown scene") {
		studio::ToolsProbe::RunOperator(editor, studio::Action::Play);
		CHECK(editor.ModeOf(world) == studio::RunMode::Edit);
	}
	SECTION("Client Settings open and close") {
		studio::ToolsProbe::RunOperator(editor, studio::Action::ClientSettings);
		CHECK(studio::ToolsProbe::ClientSettingsStayOpen(editor));
		const ImGuiWindow *window = ImGui::FindWindowByName("Client Settings");
		REQUIRE(window != nullptr);
		CHECK(window->Active);
		studio::ToolsProbe::RunOperator(editor, studio::Action::ClientSettings);
		CHECK_FALSE(studio::ToolsProbe::ClientSettingsStayOpen(editor));
	}
	editor.EndAllRuns();
}

TEST_CASE("starting and stopping a run opens no tool panel", "[studio][tools][panels]") {
	using Probe = studio::ToolsProbe;
	Context context;
	TemporaryConfig config;
	engine::scene::RegisterSceneClasses();
	studio::Editor editor;
	Probe::PrepareUnsavedGame(editor);
	auto world = editor.Universe->Worlds().front();
	const Name name = editor.Universe->NameOf(world);
	editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });

	const bool open = GENERATE(false, true);
	const auto mode = GENERATE(studio::RunMode::Play, studio::RunMode::Server);
	CAPTURE(open, mode == studio::RunMode::Play);
	Probe::SetToolPanels(editor, open);
	const std::vector<int> before = Probe::PanelState(editor);

	editor.SetRunMode(world, mode);
	REQUIRE(editor.ModeOf(world) == mode);
	CHECK(Probe::PanelState(editor) == before);
	REQUIRE(Probe::SpawnPlayer(editor, world));
	REQUIRE(Probe::SpawnPlayer(editor, world));
	CHECK(Probe::PanelState(editor) == before);

	// The first client splits the panel it was started from, and the others are tabs
	// of the first.
	const auto replicas = Probe::ReplicaWorlds(editor, world);
	REQUIRE(replicas.size() >= 2);
	const auto first = Probe::PanelOf(editor, replicas.front());
	CHECK(first.Open);
	CHECK(first.SplitBeside != 0);
	CHECK(first.TabBeside == 0);
	for (size_t index = 1; index < replicas.size(); index++) {
		const auto other = Probe::PanelOf(editor, replicas[index]);
		CHECK(other.Open);
		CHECK(other.Index != first.Index);
		CHECK(other.SplitBeside == 0);
		CHECK(other.TabBeside == first.Index + 1);
	}

	editor.SetRunMode(world, studio::RunMode::Edit);
	CHECK(Probe::PanelState(editor) == before);
	CHECK_FALSE(Probe::AnyPanelAwaitsDock(editor));
	world = editor.Universe->Find(name);
	REQUIRE(world.IsValid());
	CHECK(editor.ModeOf(world) == studio::RunMode::Edit);
}

TEST_CASE("panels come back as they were left, without what a flag opened", "[studio][tools][panels]") {
	using Probe = studio::ToolsProbe;
	Context context;
	TemporaryConfig config;
	std::vector<int> left;
	{
		studio::Editor editor;
		Probe::SetToolPanels(editor, true);
		Probe::FrameGraphOpen(editor) = false;
		left = Probe::PanelState(editor);
		Probe::SaveOpenPanels(editor);
	}
	{
		studio::Editor editor;
		Probe::AskForFrameGraph(editor);
		Probe::RestoreOpenPanels(editor);
		CHECK(Probe::FrameGraphOpen(editor));
		Probe::SaveOpenPanels(editor);
	}
	studio::Editor editor;
	Probe::RestoreOpenPanels(editor);
	CHECK(Probe::PanelState(editor) == left);
}

TEST_CASE("plugins read and edit rendering profiles as undoable steps", "[studio][tools][plugins]") {
	SECTION("plugins read rendering profiles through RenderPipelineService") {
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);

		engine::graph::PipelineDocument document;
		engine::graph::Edit move;
		move.Kind = engine::graph::EditKind::Move;
		move.Name = engine::core::Name("Lighting");
		move.X = 12.0f;
		move.Y = -4.0f;
		document.Record(move);
		editor.RenderingProfiles.Set(engine::core::Name("Moved"), document);
		const engine::core::Name shared("engine.post");
		editor.RenderingProfiles.Set(shared, *engine::graph::BuiltinSubgraph(shared));
		editor.RenderingProfiles.Set(engine::core::Name("Frame"), engine::graph::DefaultPbrDocument());

		const auto world = editor.Universe->Worlds().front();
		studio::LoadedPlugin plugin;
		editor.Universe->Enter(world, [&](Store &store) {
			const auto surface = studio::MakePluginSurface(editor, plugin, store);
			engine::script::HostValue result;
			std::string failure;

			REQUIRE(surface->Call("RenderPipelineService.GetProfiles", {}, result, failure));
			const bool listed = std::any_of(result.Items.begin(), result.Items.end(), [](const auto &item) {
				return item.AsText() == "Moved";
			});
			CHECK(listed);
			// The engine's own frames are in the list, and each name draws what it says.
			size_t traced = 0;
			for (const auto &item : result.Items) {
				const engine::core::Name name(item.AsText());
				INFO(name.Text());
				// `DefaultPBR` is what nobody picked: the game's first frame, if it has any.
				const bool unpicked = name == engine::core::Name("DefaultPBR");
				CHECK(
					engine::render::InstallWorldPipeline(
						editor.RenderingProfiles, editor.Renderer, 41, name
					) == engine::render::WorldPipelineKey(unpicked ? engine::core::Name("Frame") : name, 41)
				);
				if (engine::graph::BuiltinFrame(name) == nullptr) continue;
				engine::script::HostValue nodes;
				const auto asked = engine::script::HostValue::Of(item.AsText());
				REQUIRE(
					surface->Call("RenderPipelineService.GetNodes", std::span(&asked, 1), nodes, failure)
				);
				const auto has = [&](std::string_view kind) {
					return std::ranges::any_of(nodes.Items, [&](const engine::script::HostValue &node) {
						return std::ranges::any_of(node.Entries, [&](const auto &entry) {
							return entry.first == "Kind" && entry.second.AsText() == kind;
						});
					});
				};
				CHECK(has("path-trace") == (item.AsText() == "PathTraced"));
				CHECK(has("ray-trace") == item.AsText().starts_with("RayTraced"));
				traced += has("path-trace") || has("ray-trace") ? 1 : 0;
			}
			CHECK(traced == 3);
			// A subgraph is a part of a frame, so no world can select it.
			CHECK(std::none_of(result.Items.begin(), result.Items.end(), [](const auto &item) {
				return item.AsText() == "engine.post";
			}));

			const auto frame = engine::script::HostValue::Of(std::string_view("Frame"));
			result = {};
			REQUIRE(surface->Call("RenderPipelineService.GetNodes", std::span(&frame, 1), result, failure));
			const auto field = [](const engine::script::HostValue &record, std::string_view key) {
				for (const auto &[name, value] : record.Entries)
					if (name == key) return std::string(value.AsText());
				return std::string();
			};
			const auto bloom = std::find_if(result.Items.begin(), result.Items.end(), [&](const auto &item) {
				return field(item, "Name") == "bloom";
			});
			REQUIRE(bloom != result.Items.end());
			CHECK(field(*bloom, "Composite") == "post");

			const auto profile = engine::script::HostValue::Of(std::string_view("Moved"));
			REQUIRE(surface->Call(
				"RenderPipelineService.GetNodePositions", std::span(&profile, 1), result, failure
			));
			REQUIRE(result.Entries.size() == 1);
			CHECK(result.Entries[0].first == "Lighting");
			CHECK(result.Entries[0].second.Entries[0].second.AsNumber() == 12.0);
			CHECK(result.Entries[0].second.Entries[1].second.AsNumber() == -4.0);

			const auto missing = engine::script::HostValue::Of(std::string_view("Missing"));
			result = {};
			REQUIRE(surface->Call(
				"RenderPipelineService.GetNodePositions", std::span(&missing, 1), result, failure
			));
			CHECK(result.Tag == engine::script::HostTag::Nil);

			const std::array formats{
				engine::script::HostValue::Of(std::string_view("RGBA16F")),
				engine::script::HostValue::Of(std::string_view("RGBA8")),
			};
			result = {};
			REQUIRE(surface->Call("RenderPipelineService.WhatIsLost", formats, result, failure));
			CHECK_FALSE(result.AsText().empty());

			const std::array same{formats[1], formats[1]};
			result = {};
			REQUIRE(surface->Call("RenderPipelineService.WhatIsLost", same, result, failure));
			CHECK(result.Tag == engine::script::HostTag::Nil);

			const std::array bad{formats[0], engine::script::HostValue::Of(std::string_view("NOPE"))};
			CHECK_FALSE(surface->Call("RenderPipelineService.WhatIsLost", bad, result, failure));
			CHECK(failure.find("NOPE") != std::string::npos);
		});
	}

	SECTION("plugins edit rendering profiles as undoable steps") {
		using engine::graph::NodeCatalogue;
		using engine::graph::NodeKindSpec;
		using engine::graph::ResourceKind;
		using engine::script::HostTag;
		using engine::script::HostValue;
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		engine::graph::RegisterRenderNodeKinds();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		editor.RenderingProfiles.Set(engine::core::Name("Plugin"), engine::graph::PipelineDocument{});

		// Two repeatable kinds that can be wired colour to colour.
		const auto colour = [](const std::vector<engine::graph::PortSpec> &ports) {
			return std::find_if(ports.begin(), ports.end(), [](const auto &port) {
				return port.Kind == ResourceKind::Colour;
			});
		};
		const NodeKindSpec *producer = nullptr;
		const NodeKindSpec *consumer = nullptr;
		for (const NodeKindSpec &spec : NodeCatalogue::All()) {
			if (!spec.Repeatable) continue;
			if (producer == nullptr && colour(spec.Outputs) != spec.Outputs.end()) producer = &spec;
			if (consumer == nullptr && colour(spec.Inputs) != spec.Inputs.end()) consumer = &spec;
		}
		REQUIRE(producer != nullptr);
		REQUIRE(consumer != nullptr);
		const std::string producerKind(producer->Kind.Text());
		const std::string consumerKind(consumer->Kind.Text());
		const std::string output(colour(producer->Outputs)->Name.Text());
		const std::string input(colour(consumer->Inputs)->Name.Text());

		const auto world = editor.Universe->Worlds().front();
		studio::LoadedPlugin plugin;
		editor.Universe->Enter(world, [&](Store &store) {
			const auto surface = studio::MakePluginSurface(editor, plugin, store);
			std::string failure;
			const auto call =
				[&](std::string_view method, std::vector<HostValue> arguments, HostValue &result) {
					result = {};
					failure.clear();
					return surface->Call(
						"RenderPipelineService." + std::string(method), arguments, result, failure
					);
				};
			const auto text = [](std::string_view value) { return HostValue::Of(value); };
			HostValue result;

			REQUIRE(call("GetNodeKinds", {}, result));
			CHECK(
				result.Items.size() == NodeCatalogue::All().size() + engine::graph::BuiltinSubgraphs().size()
			);

			const bool added = call(
				"AddNode", {text("Plugin"), text("Source"), text(producerKind), HostValue::Of(10.0)}, result
			);
			INFO(failure);
			REQUIRE(added);
			REQUIRE(call("AddNode", {text("Plugin"), text("Sink"), text(consumerKind)}, result));
			REQUIRE(call(
				"ConnectPorts",
				{text("Plugin"), text("Source"), text(output), text("Sink"), text(input)},
				result
			));
			const std::string resource(result.AsText());
			CHECK(resource == "Source." + output);
			REQUIRE(call(
				"MoveNode", {text("Plugin"), text("Sink"), HostValue::Of(40.0), HostValue::Of(8.0)}, result
			));
			REQUIRE(call("SetNodeEnabled", {text("Plugin"), text("Sink"), HostValue::Of(false)}, result));

			REQUIRE(call("GetNodes", {text("Plugin")}, result));
			REQUIRE(result.Items.size() == 2);
			const HostValue &sink = result.Items[1];
			const auto field = [](const HostValue &record, std::string_view key) -> const HostValue & {
				static const HostValue nil;
				for (const auto &[name, value] : record.Entries)
					if (name == key) return value;
				return nil;
			};
			CHECK(field(sink, "Name").AsText() == "Sink");
			CHECK(field(sink, "X").AsNumber() == 40.0);
			CHECK_FALSE(field(sink, "Enabled").AsBoolean());
			const bool wired = std::any_of(
				field(sink, "Reads").Items.begin(),
				field(sink, "Reads").Items.end(),
				[&](const HostValue &row) {
					return field(row, "Port").AsText() == input &&
						   field(row, "Resource").AsText() == resource;
				}
			);
			CHECK(wired);

			// Refusals name what is wrong and change nothing.
			const std::string before =
				engine::graph::Write(*editor.RenderingProfiles.Find(engine::core::Name("Plugin")));
			CHECK_FALSE(call("AddNode", {text("Plugin"), text("Sink"), text(consumerKind)}, result));
			CHECK(failure.find("already exists") != std::string::npos);
			CHECK_FALSE(call("AddNode", {text("Plugin"), text("Other"), text("no-such-kind")}, result));
			CHECK_FALSE(call(
				"ConnectPorts",
				{text("Plugin"), text("Source"), text("nope"), text("Sink"), text(input)},
				result
			));
			CHECK_FALSE(call(
				"MoveNode", {text("Missing"), text("Sink"), HostValue::Of(0.0), HostValue::Of(0.0)}, result
			));
			CHECK(
				engine::graph::Write(*editor.RenderingProfiles.Find(engine::core::Name("Plugin"))) == before
			);

			REQUIRE(call("DisconnectPort", {text("Plugin"), text("Sink"), text(input)}, result));
			const auto cut = studio::render_pipeline::AuthoredNodes(
				*editor.RenderingProfiles.Find(engine::core::Name("Plugin"))
			);
			for (const auto &read : cut[1].Reads)
				CHECK((read.Port != input || !read.Resource.IsValid()));
		});

		// Each edit is its own step: undo walks them back, redo replays one.
		const auto nodes = [&] {
			return studio::render_pipeline::AuthoredNodes(
				*editor.RenderingProfiles.Find(engine::core::Name("Plugin"))
			);
		};
		studio::ToolsProbe::UndoEdit(editor); // disconnect
		studio::ToolsProbe::UndoEdit(editor); // disable
		CHECK(nodes()[1].Enabled);
		studio::ToolsProbe::UndoEdit(editor); // move
		studio::ToolsProbe::UndoEdit(editor); // connect
		studio::ToolsProbe::UndoEdit(editor); // second add
		CHECK(nodes().size() == 1);
		studio::ToolsProbe::RedoEdit(editor);
		CHECK(nodes().size() == 2);
	}

	SECTION("plugins place, wire and tune composites") {
		using engine::script::HostValue;
		Context context;
		TemporaryConfig config;
		engine::scene::RegisterSceneClasses();
		engine::graph::RegisterRenderNodeKinds();
		studio::Editor editor;
		studio::ToolsProbe::PrepareUnsavedGame(editor);
		studio::ToolsProbe::PrepareCommands(editor);
		const engine::core::Name frame("DefaultPBR");
		editor.RenderingProfiles.Set(frame, engine::graph::DefaultPbrDocument());
		const auto world = editor.Universe->Worlds().front();
		studio::LoadedPlugin plugin;
		editor.Universe->Enter(world, [&](Store &store) {
			const auto surface = studio::MakePluginSurface(editor, plugin, store);
			std::string failure;
			HostValue result;
			const auto call = [&](std::string_view method, std::vector<std::string_view> words) {
				std::vector<HostValue> arguments{HostValue::Of(frame.Text())};
				for (const std::string_view word : words)
					arguments.push_back(word.empty() ? HostValue{} : HostValue::Of(word));
				result = {};
				failure.clear();
				return surface->Call(
					"RenderPipelineService." + std::string(method), arguments, result, failure
				);
			};
			const auto done = [&](std::string_view method, std::vector<std::string_view> words) {
				const bool ok = call(method, std::move(words));
				INFO(failure);
				REQUIRE(ok);
			};
			const auto text = [&] { return engine::graph::Write(*editor.RenderingProfiles.Find(frame)); };
			const std::string before = text();

			// A composite is added by its subgraph's name and waits for its wires.
			done("AddNode", {"second", "engine.lighting"});
			done("GetNodes", {});
			for (const char *port : {"albedo", "normal", "material", "emissive", "linear-depth"})
				done("ConnectPorts", {"geometry", port, "second", port});
			CHECK(text().find("reads \"linear-depth\" \"linear-depth\"") != std::string::npos);
			done("GetNodes", {});
			const auto field = [](const HostValue &record, std::string_view key) -> const HostValue & {
				static const HostValue nil;
				for (const auto &[name, value] : record.Entries)
					if (name == key) return value;
				return nil;
			};
			const auto named = [&](std::string_view wanted) {
				HostValue found;
				for (const HostValue &node : result.Items)
					if (field(node, "Name").AsText() == wanted) found = node;
				return found;
			};
			CHECK(field(named("second/ssao"), "Composite").AsText() == "second");

			// A node inside a composite takes a parameter by the name it runs as.
			done("SetNodeParameter", {"ssao", "precision", "unorm16"});
			done("GetNodes", {});
			CHECK(field(field(named("ssao"), "Parameters"), "precision").AsText() == "unorm16");
			CHECK(field(field(named("second/ssao"), "Parameters"), "precision").AsText().empty());
			CHECK_FALSE(call("SetNodeParameter", {"ssao", "precision", "depth16"}));
			CHECK(failure.find("depth16") != std::string::npos);
			CHECK_FALSE(call("SetNodeParameter", {"ssao", "no-such-parameter", "1"}));
			CHECK_FALSE(call("SetNodeParameter", {"lighting", "precision", "unorm16"}));
			done("SetNodeParameter", {"ssao", "precision", ""});
			CHECK(text().find("precision") == std::string::npos);

			// A subgraph's own parameter is set on the composite.
			const engine::core::Name glow("my.glow");
			engine::graph::PipelineDocument document;
			engine::graph::PipelineDocumentError refused;
			REQUIRE(
				engine::graph::Read(
					"renderpipeline 4\nversion 2\nresource \"in\" colour RGBA16F\ninput \"in\"\n"
					"output \"out\"\nnode \"soften\" \"blur\" view\nreads \"in\" \"source\"\n"
					"writes \"out\" \"colour\"\nparameter \"spread\" \"soften\" \"radius\"\n",
					document,
					refused
				) == engine::graph::PipelineDocumentStatus::Ok
			);
			editor.RenderingProfiles.Set(glow, document);
			done("AddNode", {"glow", "my.glow"});
			done("SetNodeParameter", {"glow", "spread", "9"});
			CHECK(text().find("set \"spread\" \"9\"") != std::string::npos);
			CHECK_FALSE(call("SetNodeParameter", {"glow", "radius", "9"}));
			CHECK(failure.find("my.glow") != std::string::npos);

			const auto of = [&](std::string_view method, engine::core::Name graph) {
				const std::vector<HostValue> arguments{HostValue::Of(graph.Text())};
				result = {};
				failure.clear();
				return surface->Call(
					"RenderPipelineService." + std::string(method), arguments, result, failure
				);
			};
			REQUIRE(of("GetInstances", glow));
			REQUIRE(result.Items.size() == 1);
			CHECK(field(result.Items[0], "Path").AsText() == "glow");
			CHECK(field(result.Items[0], "Profile").AsText() == frame.Text());
			REQUIRE(of("PublishSubgraph", glow));
			CHECK(result.AsText() == "my.glow@2");
			REQUIRE(editor.RenderingProfiles.Find(engine::core::Name("my.glow@2")) != nullptr);
			const std::vector<HostValue> move{
				HostValue::Of(std::string_view("my.glow@2")),
				HostValue::Of(std::string_view("soften")),
				HostValue::Of(4.0),
				HostValue::Of(4.0)
			};
			CHECK_FALSE(surface->Call("RenderPipelineService.MoveNode", move, result, failure));
			CHECK(failure.find("never changes") != std::string::npos);
			CHECK_FALSE(of("PublishSubgraph", frame));
			REQUIRE(of("GetNodeKinds", glow));
			for (const HostValue &kind : result.Items) {
				if (field(kind, "Kind").AsText() != "my.glow") continue;
				CHECK(field(kind, "Version").AsNumber() == 2.0);
				CHECK(field(kind, "Revision").AsText().size() == 16);
				REQUIRE(field(kind, "Parameters").Items.size() == 1);
				CHECK(field(field(kind, "Parameters").Items[0], "Name").AsText() == "spread");
			}

			// Layers: read in order, hidden, moved where legal, and given an effect. An
			// unwired node may wait for its wire, so nothing after it would be checked.
			done("ConnectPorts", {"translucency", "result", "glow", "in"});
			const auto layers = [&] {
				done("GetLayers", {});
				std::string names;
				for (const HostValue &layer : result.Items)
					names += std::string(field(layer, "Name").AsText()) + " ";
				return names;
			};
			CHECK(
				layers() == "prepare world-opaque background world-transparent post world-overlay interface "
			);
			done("AddLayer", {"mood", "post"});
			done("AddEffect", {"tint", "my.glow", "mood"});
			CHECK(layers().find("world-transparent mood post") != std::string::npos);
			REQUIRE(field(result.Items[4], "Effects").Items.size() == 1);
			CHECK(field(field(result.Items[4], "Effects").Items[0], "Node").AsText() == "tint");
			CHECK(field(field(result.Items[4], "Effects").Items[0], "Point").AsText() == "end");
			done("MoveEffect", {"tint", "post", "before", "tonemap"});
			CHECK(text().find("at \"post\" before \"tonemap\"") != std::string::npos);
			CHECK_FALSE(call("MoveEffect", {"tint", "post", "above", "tonemap"}));
			CHECK(failure.find("above") != std::string::npos);
			CHECK_FALSE(call("MoveEffect", {"tint", "post", "before"}));
			CHECK_FALSE(call("MoveEffect", {"tint", "post", "before", "fog"}));
			CHECK(failure.find("fog") != std::string::npos);
			CHECK_FALSE(call("MoveLayer", {"world-opaque", "interface"}));
			CHECK_FALSE(call("MoveLayer", {"mood", "nowhere"}));
			CHECK_FALSE(call("RemoveLayer", {"post"}));
			done("MoveLayer", {"mood"});
			CHECK(layers().ends_with("interface mood "));
			done("RemoveLayer", {"mood"});
			const std::vector<HostValue> hide{
				HostValue::Of(frame.Text()),
				HostValue::Of(std::string_view("background")),
				HostValue::Of(true)
			};
			REQUIRE(surface->Call("RenderPipelineService.SetLayerHidden", hide, result, failure));
			layers();
			CHECK(field(result.Items[2], "Hidden").AsBoolean());

			while (editor.Commands->CanUndo())
				studio::ToolsProbe::UndoEdit(editor);
			CHECK(text() == before);
			CHECK(editor.RenderingProfiles.Find(engine::core::Name("my.glow@2")) == nullptr);
		});
	}
}

TEST_CASE(
	"Stop gives a scene back with its own handles, no player and no plugin tree", "[studio][tools][run]"
) {
	Context context;
	TemporaryConfig config;
	engine::scene::RegisterSceneClasses();
	studio::Editor editor;
	studio::ToolsProbe::PrepareUnsavedGame(editor);
	const auto world = editor.Universe->Worlds().front();
	const Name name = editor.Universe->NameOf(world);
	Entity lighting = NULL_ENTITY;
	Entity lost = NULL_ENTITY;
	std::vector<Entity> issued;
	editor.Universe->Enter(world, [&](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);
		lighting = store.FindFirstRoot("Lighting");
		lost = store.CreateInstance(engine::scene::PartClass(), "Lost");
		REQUIRE(store.SetParent(lost, workspace));
		// A plugin's tree, as a running plugin keeps in the world it edits.
		const Entity service = studio::EnsurePluginGuiService(store);
		const Entity plugin = store.CreateInstance(engine::ecs::Classes::Find(Name("Plugin")), "Probe");
		REQUIRE(store.SetParent(plugin, service));
		issued.push_back(service);
		issued.push_back(plugin);
	});
	REQUIRE(lighting != NULL_ENTITY);

	editor.SetRunMode(world, studio::RunMode::Play);
	REQUIRE(editor.ModeOf(world) == studio::RunMode::Play);
	CHECK(studio::ToolsProbe::PlayerWorld(editor) == world);
	editor.Universe->Enter(world, [&](Store &store) {
		store.DestroyInstance(lost);
		for (int index = 0; index < 4; ++index) {
			const Entity minted = store.CreateInstance(engine::scene::PartClass(), "Minted");
			REQUIRE(store.SetParent(minted, engine::scene::WorkspaceOf(store)));
			issued.push_back(minted);
		}
	});
	issued.push_back(lost);

	editor.SetRunMode(world, studio::RunMode::Edit);
	REQUIRE(editor.ModeOf(world) == studio::RunMode::Edit);
	// Nobody is playing a stopped scene, so the Worlds panel has no "(player)".
	CHECK_FALSE(studio::ToolsProbe::PlayerWorld(editor).IsValid());

	const auto restored = editor.Universe->Find(name);
	REQUIRE(restored.IsValid());
	editor.Universe->Enter(restored, [&](Store &store) {
		// A handle held from before Play names the same instance after Stop.
		CHECK(store.ClassOf(lighting) == engine::ecs::Classes::Find(Name("Lighting")));
		// The plugin tree was never in the snapshot; reloaded plugins rebuild it.
		CHECK(store.FindFirstRoot("PluginGuiService") == NULL_ENTITY);
		CHECK(store.FindFirstChild(engine::scene::WorkspaceOf(store), "Lost") != NULL_ENTITY);
		CHECK(store.FindFirstChild(engine::scene::WorkspaceOf(store), "Minted") == NULL_ENTITY);
		// Nothing the run or the plugin held can name anything here.
		for (const Entity old : issued)
			CHECK_FALSE(store.Alive(old));
		for (int index = 0; index < 8; ++index) {
			const Entity fresh = store.CreateInstance(engine::scene::PartClass(), "Fresh");
			CHECK(std::find(issued.begin(), issued.end(), fresh) == issued.end());
		}
	});
	editor.EndAllRuns();
}

TEST_CASE(
	"a scene's object count leaves out the plugin tree across a scene switch and Play and Stop",
	"[studio][tools][run][plugins]"
) {
	Context context;
	TemporaryConfig config;
	engine::scene::RegisterSceneClasses();
	const std::filesystem::path plugin = config.Root / "plugins" / "count-probe";
	std::filesystem::create_directories(plugin);
	std::ofstream(plugin / "plugin.json") << R"({"name":"Count Probe"})";
	std::ofstream(plugin / "main.luau") << "local widget = plugin.CreateWidget('Count', true)\n"
										   "Instance.new('Frame').Parent = plugin.GetWidgetGui(widget)\n";

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	// Furnished the way Studio furnishes a world, so Play adds no services.
	const engine::world::WorldId start = studio::ToolsProbe::AddWorld(editor, Name("count-start"));
	const engine::world::WorldId other = studio::ToolsProbe::AddWorld(editor, Name("count-other"));
	REQUIRE(start.IsValid());
	REQUIRE(other.IsValid());
	for (const engine::world::WorldId world : {start, other}) {
		editor.Universe->Enter(world, [](Store &store) {
			const Entity part = store.CreateInstance(engine::scene::PartClass(), "Block");
			REQUIRE(store.SetParent(part, engine::scene::WorkspaceOf(store)));
		});
	}
	const size_t startCount = studio::ToolsProbe::FreshInstanceCount(editor, start);
	const size_t otherCount = studio::ToolsProbe::FreshInstanceCount(editor, other);

	// Plugins build their tree in the active world, and every switch of the
	// active world reloads them there.
	const auto activate = [&](engine::world::WorldId world) {
		studio::ToolsProbe::SetActiveWorld(editor, world);
		editor.LoadPlugins();
		REQUIRE(editor.ScriptPlugins.size() == 1);
		INFO(editor.ScriptPlugins.front().Error);
		REQUIRE(editor.ScriptPlugins.front().Running);
		REQUIRE(editor.ScriptPlugins.front().Widgets.size() == 1);
	};
	const auto pluginInstances = [&](engine::world::WorldId world) {
		size_t held = 0;
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity service = store.FindFirstRoot("PluginGuiService");
			if (service != NULL_ENTITY) store.EachDescendant(service, [&](Entity) { ++held; });
		});
		return held;
	};
	const auto counts = [&] {
		CHECK(studio::ToolsProbe::FreshInstanceCount(editor, start) == startCount);
		CHECK(studio::ToolsProbe::FreshInstanceCount(editor, other) == otherCount);
	};

	activate(start);
	REQUIRE(pluginInstances(start) >= 3);
	counts();

	activate(other);
	CHECK(pluginInstances(start) == 0);
	REQUIRE(pluginInstances(other) >= 3);
	counts();

	activate(start);
	counts();

	// Play and Stop of the world the plugins left, then of the one they are in.
	for (const char *name : {"count-other", "count-start"}) {
		const engine::world::WorldId world = editor.Universe->Find(Name(name));
		REQUIRE(world.IsValid());
		editor.SetRunMode(world, studio::RunMode::Play);
		REQUIRE(editor.ModeOf(world) == studio::RunMode::Play);
		editor.SetRunMode(world, studio::RunMode::Edit);
		REQUIRE(editor.ModeOf(world) == studio::RunMode::Edit);
	}
	const engine::world::WorldId stoppedStart = editor.Universe->Find(Name("count-start"));
	const engine::world::WorldId stoppedOther = editor.Universe->Find(Name("count-other"));
	REQUIRE(stoppedStart.IsValid());
	REQUIRE(stoppedOther.IsValid());
	CHECK(studio::ToolsProbe::FreshInstanceCount(editor, stoppedStart) == startCount);
	CHECK(studio::ToolsProbe::FreshInstanceCount(editor, stoppedOther) == otherCount);
	editor.EndAllRuns();
}

TEST_CASE("a scene that its own fog hides opens where a player starts", "[studio][tools]") {
	engine::scene::RegisterSceneClasses();
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	const engine::world::WorldId world = studio::ToolsProbe::AddWorld(editor, Name("fogged"));
	REQUIRE(world.IsValid());
	Entity fog, pad;
	editor.Universe->Enter(world, [&](Store &store) {
		const Entity workspace = engine::scene::WorkspaceOf(store);
		engine::scene::PartDesc ground;
		ground.Size = {400.0f, 2.0f, 400.0f};
		REQUIRE(store.SetParent(engine::scene::MakePart(store, ground), workspace));
		pad = store.CreateInstance(engine::scene::SpawnLocationClass(), "Glade");
		const engine::core::CFrame turned = engine::core::CFrame(engine::core::Vector3{30.0f, 1.0f, 46.0f}) *
											engine::core::CFrame::Angles(0.0f, 1.5707964f, 0.0f);
		store.Set(pad, engine::scene::Transform{turned});
		REQUIRE(store.SetParent(pad, workspace));
		fog = store.CreateInstance(engine::ecs::Classes::Find(Name("FogEffect")), "Mist");
		store.Set(fog, engine::scene::FogEffect{{}, 40.0f, 340.0f});
		REQUIRE(store.SetParent(
			fog, engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("Lighting")))
		));
	});

	// From the pad, at the height of eyes, the way the pad faces.
	const auto atPad = [](const engine::core::CFrame &eye) {
		const engine::core::Vector3 ahead = eye.VectorToWorldSpace({0.0f, 0.0f, -1.0f});
		CHECK((eye.Position - engine::core::Vector3{30.0f, eye.Position.Y, 46.0f}).Magnitude() < 0.01f);
		CHECK(eye.Position.Y > 5.0f);
		CHECK(eye.Position.Y < 8.0f);
		CHECK((ahead - engine::core::Vector3{-1.0f, 0.0f, 0.0f}).Magnitude() < 0.001f);
	};
	atPad(studio::ToolsProbe::Framed(editor, world));

	// Clear air shows the whole of it, from outside.
	const auto set = [&](const engine::scene::FogEffect &value) {
		editor.Universe->Enter(world, [&](Store &store) { store.Set(fog, value); });
	};
	set({{}, 40.0f, 100000.0f});
	CHECK(studio::ToolsProbe::Framed(editor, world).Position.Magnitude() > 300.0f);
	// Haze hides as well as a line does.
	set({{}, 0.0f, 100000.0f, 200.0f});
	atPad(studio::ToolsProbe::Framed(editor, world));
	// A pad nobody may start on is no place to look from.
	editor.Universe->Enter(world, [&](Store &store) {
		store.GetMutable<engine::scene::SpawnLocation>(pad)->Enabled = false;
	});
	CHECK(studio::ToolsProbe::Framed(editor, world).Position.Magnitude() > 300.0f);
}
