// Which panel a "View" press lands in.
//
// **The bug this exists for is the one you cannot see: a view with no way
// back.** A viewport pinned to a client and then closed was recoverable only
// because the replica had a row among the scenes, and the *server's* view - the
// scene itself, drawn by the main panel - had no row anywhere. Live Instances is
// the list, and this is the decision behind its buttons.
//
// Its three failure modes all look like something other than a fault: a second
// panel on one world halves the refresh rate of both and reads as the editor
// being slow; a panel taken from another scene reads as that scene closing; and
// a panel minted while a free one sat there is a `SceneTarget` and a turn in the
// rotation nobody asked to pay.

#include "DataFactoryHost.hpp"
#include "EditorState.hpp"
#include "ProceduralPanel.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/control/Surface.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/render/portal/PortalImageDemand.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/ViewEye.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/ProceduralJobs.hpp>
#include <engine/script/ProceduralScene.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <numbers>
#include <random>
#include <stdexcept>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/Keybinds.hpp>
#include <studio/PlayLink.hpp>
#include <studio/ProceduralEditor.hpp>
#include <studio/Projection.hpp>
#include <studio/ViewportDiagnostics.hpp>
#include <studio/Viewports.hpp>
#include <thread>
#include <tuple>
#include <utility>

namespace studio {
	struct ViewportCameraProbe {
		static void SortAssets(
			Editor &editor, std::vector<const CatalogueEntry *> &entries, const ImGuiTableSortSpecs *specs
		) {
			editor.SortCatalogue(entries, specs, false);
		}
		static void SortRaw(
			Editor &editor,
			std::vector<const engine::assets::RawEntry *> &entries,
			const ImGuiTableSortSpecs *specs
		) {
			editor.SortRaw(entries, specs);
		}
		static void
		UseRememberedCamera(Editor &editor, size_t index, WorldId world, ViewportCameraPose &pose) {
			if (index > editor.Extras.size()) editor.ResizeViewports(index);
			if (index == 0)
				editor.CameraMemory.Use(world, pose);
			else
				editor.Extras.at(index - 1).CameraMemory.Use(world, pose);
		}
		static void RemoveWorld(Editor &editor, WorldId world) {
			editor.RemoveWorld(world);
		}
		static void PrepareSurfaceDrag(Editor &editor, WorldId world, Entity part) {
			editor.Active = world;
			editor.SelectionWorld = world;
			editor.Selection = {part};
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.SurfaceDragging.Active = true;
			editor.SurfaceDragging.World = world;
			editor.Universe->Enter(world, [&](const engine::ecs::Store &store) {
				editor.SurfaceDragging.StoreIdentity = store.Identity();
			});
			editor.SurfaceDragging.Selection = {part};
			editor.SurfaceDragging.Primary = part;
			editor.SurfaceDragging.Instances = {part};
			editor.SurfaceDragging.Before = {engine::core::CFrame{}};
			editor.SurfaceDragging.Moved = true;
			editor.SurfaceGesture.Active = true;
			editor.SurfaceGesture.World = world;
		}

		static void PrepareGuiDrag(Editor &editor, WorldId world, Entity frame, bool resize) {
			editor.Active = world;
			editor.SelectionWorld = world;
			editor.Selection = {frame};
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.GuiDragging.World = world;
			editor.Universe->Enter(world, [&](const engine::ecs::Store &store) {
				editor.GuiDragging.StoreIdentity = store.Identity();
				const auto &element = *store.Get<engine::gui::Element>(frame);
				editor.GuiDragging.Position = element.Position;
				editor.GuiDragging.Size = element.Size;
				editor.GuiDragging.BeforePosition = element.Position;
				editor.GuiDragging.BeforePosition.X.Offset = 0.0f;
				editor.GuiDragging.BeforeSize = element.Size;
				editor.GuiDragging.BeforeSize.X.Offset = 0.0f;
			});
			editor.GuiDragging.Instance = frame;
			editor.GuiDragging.Resize = resize;
			editor.GuiDragging.Moved = true;
		}

		static bool GuiDragActive(const Editor &editor) {
			return editor.GuiDragging.Instance != engine::ecs::NULL_ENTITY;
		}

		static void KeepGuiViewportOpen(Editor &editor) {
			editor.Overlays[0].Drawn = true;
		}

		static void QueueGuiFinal(Editor &editor) {
			const auto drag = editor.GuiDragging;
			editor.PendingGuiEdit = {
				.World = drag.World,
				.StoreIdentity = drag.StoreIdentity,
				.Instance = drag.Instance,
				.Position = drag.Position,
				.Size = drag.Size,
				.BeforePosition = drag.BeforePosition,
				.BeforeSize = drag.BeforeSize,
				.Resize = drag.Resize,
				.Commit = true,
				.Wanted = true,
			};
			editor.GuiDragging = {};
		}

		static void ApplyGuiPending(Editor &editor) {
			editor.ApplyPendingActions();
		}

		static bool SurfaceDragActive(const Editor &editor) {
			return editor.SurfaceDragging.Active;
		}

		static void UpdateSurfaceDrag(Editor &editor, const PanelProjection &panel = {}) {
			(void)editor.DragOnSurface(0, panel);
		}

		static void BeginSurfaceGesture(Editor &editor, WorldId world, Entity part, glm::vec2 cursor) {
			editor.Active = world;
			editor.SelectionWorld = world;
			editor.Selection = {part};
			editor.CurrentTool = Editor::ToolMode::Select;
			editor.ViewportHovered = true;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.SurfaceGesture.Active = true;
			editor.SurfaceGesture.World = world;
			editor.SurfaceGesture.Start = cursor;
			editor.SurfaceGesture.StartedAt = -1.0;
		}

		static void PrepareGizmo(Editor &editor, WorldId world, Entity part, int mode) {
			editor.Active = world;
			editor.SelectionWorld = world;
			editor.Selection = {part};
			editor.CurrentTool = mode == 0 || mode == 3	  ? Editor::ToolMode::Move
								 : mode == 1 || mode == 5 ? Editor::ToolMode::Scale
														  : Editor::ToolMode::Rotate;
			editor.PivotEditing = mode == 3 || mode == 4;
			editor.ScaleSides = mode == 5 ? ScaleSide::BothHalf : ScaleSide::Side;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.Modified = false;
		}

		static void DrawGizmo(Editor &editor, const PanelProjection &panel) {
			editor.Overlays[0].List = ImGui::GetWindowDrawList();
			(void)editor.DrawGizmo(0, panel);
		}

		static bool GizmoActive(const Editor &editor) {
			return editor.Dragging.Axis >= 0;
		}

		static void SelectGizmoWorld(Editor &editor, WorldId world, Entity part) {
			editor.RetargetEditingViewport(0, world);
			editor.Select(world, part, false);
		}

		static void ClearGizmoSelection(Editor &editor) {
			editor.ClearSelection();
		}

		static void CloseGizmoViewport(Editor &editor) {
			editor.ShowViewport = false;
			editor.Overlays[0].Drawn = false;
			editor.DrawViewportOverlays();
		}

		static void ReleaseGizmoWorld(Editor &editor, WorldId world) {
			editor.ReleaseWorldResidency(world);
		}

		static bool
		PrepareGizmoCandidate(Editor &editor, engine::world::Universe &candidate, std::string &detail) {
			return editor.PrepareGizmoCandidate(candidate, detail);
		}

		static bool StartFactory(Editor &editor) {
			return editor.StartDataFactoryHost();
		}

		static engine::world::DataFactorySession &FactorySession(Editor &editor) {
			return *editor.FactoryHost->Session();
		}

		static void SeedComposerAndProcedural(Editor &editor, WorldId world, Entity graph) {
			editor.ImageGraphInputEdits.push_back({world, graph, {"width", 2.0}, false});
			editor.ComposerApply.World = world;
			editor.ComposerApply.Assignments.push_back({.Graph = engine::core::Name("queued.aimagegraph")});
			editor.ProceduralWorld = world;
			editor.ProceduralPanel = std::make_unique<ProceduralPanelState>();
			REQUIRE(editor.ProceduralPanel->Queue({ProceduralActionKind::Initialize}));
		}

		static bool ComposerPending(const Editor &editor) {
			return !editor.ImageGraphInputEdits.empty() || !editor.ComposerApply.Assignments.empty();
		}

		static bool ComposerInputPendingFor(const Editor &editor, WorldId world) {
			return std::any_of(
				editor.ImageGraphInputEdits.begin(),
				editor.ImageGraphInputEdits.end(),
				[world](const auto &edit) { return edit.World == world; }
			);
		}

		static bool ComposerApplyPendingFor(const Editor &editor, WorldId world) {
			return editor.ComposerApply.World == world && !editor.ComposerApply.Assignments.empty();
		}

		static bool ProceduralPending(const Editor &editor) {
			return editor.ProceduralWorld.IsValid() && editor.ProceduralPanel &&
				   !editor.ProceduralPanel->Pending.empty();
		}

		static void BlockProceduralRetirement(Editor &editor) {
			editor.ProceduralPreviewTexture = engine::core::Name("procedural-current");
			editor.ProceduralPreviewHandle = &editor;
			editor.RetiredProceduralPreviewTextures = {
				engine::core::Name("procedural-retired-a"), engine::core::Name("procedural-retired-b")
			};
		}

		static bool ProceduralReleaseWaiting(const Editor &editor) {
			return editor.ProceduralReleasePending && !editor.ProceduralWorld.IsValid() &&
				   editor.ProceduralPanel && editor.ProceduralPanel->Pending.empty();
		}

		static void TryDrawProcedural(Editor &editor, WorldId world) {
			editor.ShowProcedural = true;
			editor.Active = world;
			editor.SelectionWorld = {};
			editor.DrawProceduralGeneration();
		}

		static void RetireOneProceduralTexture(Editor &editor) {
			editor.ReleaseRetiredProceduralPreviewTexture(engine::core::Name("procedural-retired-a"));
		}

		static bool ProceduralReleased(const Editor &editor) {
			return !editor.ProceduralReleasePending && !editor.ProceduralWorld.IsValid() &&
				   !editor.ProceduralPanel && !editor.ProceduralPreviewTexture.IsValid();
		}

		static void SeedRenames(Editor &editor, WorldId world, Entity instance) {
			editor.BeginRename(world, instance);
			editor.PendingRenameInstance = {.World = world, .Instance = instance, .To = "wrong instance"};
			editor.RenamingWorld = world;
			editor.AskingRenameWorld = true;
			editor.PendingRenameWorld = world;
			editor.PendingRenameTo = "wrong world";
		}

		static bool RenamesActive(const Editor &editor) {
			return editor.Renaming != engine::ecs::NULL_ENTITY ||
				   editor.PendingRenameInstance.World.IsValid() || editor.RenamingWorld.IsValid() ||
				   editor.PendingRenameWorld.IsValid() || editor.AskingRenameWorld;
		}

		static void OpenWorldRename(Editor &editor, WorldId world) {
			editor.RenamingWorld = world;
			editor.AskingRenameWorld = true;
			editor.NameBuffer = "draft";
		}

		static void DrawDialogs(Editor &editor) {
			editor.DrawDialogs();
		}

		static void ApplyRenames(Editor &editor) {
			editor.ApplyPendingActions();
			editor.ApplyPendingWorldActions();
		}

		static void SeedDelete(Editor &editor, WorldId world, Entity instance) {
			editor.PendingDelete.World = world;
			editor.PendingDelete.Instances = {instance};
		}

		static bool DeletePending(const Editor &editor) {
			return editor.PendingDelete.World.IsValid();
		}

		static void InstallFactoryTools(Editor &editor, engine::control::Surface &surface) {
			editor.FactoryHost->InstallTools({.Surface = surface});
		}

		static bool GizmoCanUndo(const Editor &editor) {
			return editor.Commands->CanUndo();
		}

		static void PrepareTypingCamera(Editor &editor, WorldId world, Entity selected) {
			editor.SelectionWorld = world;
			editor.Selection = {selected};
			editor.CameraFrame = engine::core::CFrame(engine::core::Vector3{0.0f, 30.0f, 30.0f});
			editor.CameraYaw = 0.0f;
			editor.CameraPitch = 0.0f;
		}

		static void Drive(Editor &editor) {
			editor.DriveCamera();
		}

		static engine::core::CFrame Camera(const Editor &editor) {
			return editor.CameraFrame;
		}

		static bool TextInputCaptured(const Editor &editor) {
			return editor.GuiTextInputFrame == ImGui::GetFrameCount();
		}

		static void SelectInExtraViewport(Editor &editor, WorldId main, WorldId extra, Entity parent) {
			editor.Active = main;
			editor.ResizeViewports(1);
			editor.RetargetEditingViewport(1, extra);
			editor.Select(extra, parent, false);
		}

		static void SelectWorldRow(Editor &editor, WorldId main, WorldId selected) {
			editor.Active = main;
			editor.FocusedViewport = 0;
			editor.ClearSelection();
			editor.SelectionWorld = {};
			editor.SelectedWorldRow = selected;
		}

		static void DrawScriptTool(Editor &editor) {
			editor.DrawBuiltinStudioTool(BuiltinStudioTool::CreateScript);
		}

		static void DrawInsertTool(Editor &editor) {
			editor.DrawBuiltinStudioTool(BuiltinStudioTool::InsertObject);
		}

		static void DrawMenuBar(Editor &editor) {
			editor.DrawMenuBar();
		}

		static void ApplyPending(Editor &editor) {
			editor.ApplyPendingActions();
		}

		static const char *Window(Editor &editor) {
			return editor.ViewportIdentity(0);
		}

		static void ResolveFocus(Editor &editor) {
			editor.ResolveFocusedViewport();
		}

		static bool HasViewportFocus(const Editor &editor) {
			return editor.FocusedIsViewport;
		}

		static void AddScriptWindow(Editor &editor) {
			auto &script = editor.Scripts.emplace_back();
			script.WindowWorld = WorldId{7};
			script.WindowInstance = Entity{42};
		}

		static void PrepareFullFrame(Editor &editor) {
			editor.Universe = std::make_unique<engine::world::Universe>();
			editor.Active = editor.Universe->Create({.Name = engine::core::Name("focus-test")});
			editor.ShowExplorer = false;
			editor.ShowWorlds = false;
			editor.ShowProperties = false;
			editor.ShowComponents = false;
			editor.ShowOutput = false;
			editor.ShowLiveInstances = false;
			AddScriptWindow(editor);
			editor.ShowScripts = true;
			editor.ActiveScript = 0;
			editor.FocusScripts = 1;
		}

		static void DrawInterface(Editor &editor) {
			editor.DrawInterface();
		}

		struct SideBySide {
			WorldId First;
			WorldId Second;
			Entity Part;
		};

		// The main panel on one world and a second panel split beside it on
		// another, with no other panel open to overlap them, and a part in the
		// first world to select.
		static SideBySide PrepareSideBySide(Editor &editor) {
			editor.Universe = std::make_unique<engine::world::Universe>();
			const WorldId first = editor.Universe->Create({.Name = engine::core::Name("first")});
			const WorldId second = editor.Universe->Create({.Name = engine::core::Name("second")});
			Entity part;
			editor.Universe->Enter(first, [&](engine::ecs::Store &store) {
				part = store.CreateInstance(engine::scene::PartClass(), "Part");
			});
			editor.Active = first;
			editor.ShowExplorer = false;
			editor.ShowWorlds = false;
			editor.ShowProperties = false;
			editor.ShowComponents = false;
			editor.ShowOutput = false;
			editor.ShowLiveInstances = false;
			editor.ResizeViewports(1);
			editor.Extras[0].World = second;
			editor.Extras[0].Open = true;
			editor.Extras[0].SplitBeside = 1;
			return {first, second, part};
		}

		// Two worlds in Play from the start: the second panel is a client, then come the
		// other world's server and its client, which splits the main panel as well.
		static void PlayAnother(Editor &editor, WorldId world) {
			editor.ResizeViewports(3);
			for (const size_t index : {size_t{1}, size_t{2}}) {
				editor.Extras[index].World = world;
				editor.Extras[index].Open = true;
			}
			editor.Extras[2].SplitBeside = 1;
		}

		// Two more clients, each asking for a tab beside the second panel's.
		static void JoinSecondPanel(Editor &editor, WorldId world) {
			editor.ResizeViewports(3);
			for (const size_t index : {size_t{1}, size_t{2}}) {
				editor.Extras[index].World = world;
				editor.Extras[index].Open = true;
				editor.Extras[index].TabBeside = 2;
			}
		}

		// Two scenes that can play, the first one active, with the main panel, the
		// frame graph and no other panel open.
		static std::array<WorldId, 2> PrepareTwoScenes(Editor &editor) {
			editor.Universe = std::make_unique<engine::world::Universe>();
			std::array<WorldId, 2> scenes;
			for (size_t index = 0; index < scenes.size(); index++) {
				scenes[index] =
					editor.Universe->Create({.Name = engine::core::Name(index == 0 ? "Magic" : "Rally")});
				editor.Universe->Enter(scenes[index], [](engine::ecs::Store &store) {
					engine::scene::InstallServices(store);
				});
			}
			editor.Active = scenes[0];
			for (const auto &panel : editor.PanelToggles())
				*panel.Open = panel.Open == &editor.ShowViewport || panel.Open == &editor.ShowFrameGraph;
			return scenes;
		}

		// Shows a scene as a click on its row of the Worlds panel does.
		static void Activate(Editor &editor, WorldId world) {
			editor.PendingActivate = world;
		}

		static bool &MainViewportOpen(Editor &editor) {
			return editor.ShowViewport;
		}

		static bool &FrameGraphOpen(Editor &editor) {
			return editor.ShowFrameGraph;
		}

		static std::vector<std::string> OpenPanels(Editor &editor) {
			std::vector<std::string> open;
			for (const auto &panel : editor.PanelToggles())
				if (*panel.Open) open.emplace_back(panel.Id);
			return open;
		}

		static void OpenLeftTools(Editor &editor) {
			editor.ShowWorlds = true;
			editor.ShowLiveInstances = true;
		}

		static size_t Focused(const Editor &editor) {
			return editor.FocusedViewport;
		}

		static WorldId SelectionWorld(const Editor &editor) {
			return editor.SelectionWorld;
		}

		static const std::vector<Entity> &Selection(const Editor &editor) {
			return editor.Selection;
		}

		static void Select(Editor &editor, WorldId world, Entity instance) {
			editor.Select(world, instance, false);
		}

		static float SecondYaw(const Editor &editor) {
			return editor.Extras[0].Yaw;
		}

		static void AwaitPlayed(Editor &editor, WorldId world) {
			editor.State->PlayedWorldToFocus = world;
		}

		static bool AwaitsPlayed(const Editor &editor) {
			return editor.State->PlayedWorldToFocus.IsValid();
		}

		static const char *Identity(Editor &editor, size_t index) {
			return editor.ViewportIdentity(index);
		}

		static void ShowScriptOnNextFrame(Editor &editor, bool show) {
			editor.ShowScripts = show;
			editor.FocusScripts = show ? 1 : 0;
		}

		static Entity AddFocusedTextBox(Editor &editor) {
			Entity box;
			editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
				engine::scene::InstallServices(store);
				engine::gui::InstallGuiServices(store);
				const auto screen = store.CreateInstance(engine::gui::GuiClass("ScreenGui"), "Screen");
				REQUIRE(store.SetParent(screen, store.FindFirstRoot("StarterGui")));
				box = store.CreateInstance(engine::gui::GuiClass("TextBox"), "Entry");
				REQUIRE(store.SetParent(box, screen));
				store.GetMutable<engine::gui::Label>(box)->Text.clear();
				REQUIRE(engine::gui::Focus(store, box));
			});
			return box;
		}

		static bool ViewportCompiled(Editor &editor, Entity entity) {
			const auto &commands = editor.GuiLists[0].Commands().Commands;
			return std::any_of(commands.begin(), commands.end(), [&](const auto &command) {
				return command.Source == entity;
			});
		}

		static std::string TextBoxText(Editor &editor, Entity box) {
			std::string text;
			editor.Universe->Enter(editor.Active, [&](const engine::ecs::Store &store) {
				text = store.Get<engine::gui::Label>(box)->Text;
			});
			return text;
		}

		static void PrepareCommand(Editor &editor, WorldId world) {
			editor.Active = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.Modified = false;
		}

		static bool Command(Editor &editor, const std::string &source) {
			return editor.RunCommand(source);
		}

		static bool Modified(const Editor &editor) {
			return editor.Modified;
		}

		static void ClearModified(Editor &editor) {
			editor.Modified = false;
		}

		static void MarkModified(Editor &editor) {
			editor.Modified = true;
		}

		static void PrepareDiff(Editor &editor) {
			editor.ShowDiff = true;
			editor.DiffLoaded = true;
		}

		static bool DiffLoaded(const Editor &editor) {
			return editor.DiffLoaded;
		}

		static void RecordPart(Editor &editor, WorldId world) {
			editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
				const Entity part = store.CreateInstance(engine::scene::PartClass(), "Undoable");
				store.SetParent(part, engine::scene::WorkspaceOf(store));
				editor.Commands->RecordCreate(store, world, part, "Insert");
			});
		}

		static void PrepareShortcuts(Editor &editor) {
			editor.RegisterOperators();
			Keybinds::SetScope(Scope::Viewport);
		}

		static void DrawShortcuts(Editor &editor) {
			editor.DrawShortcuts(false);
		}

		static bool Undo(Editor &editor) {
			return editor.Commands->Undo();
		}

		static bool CanRedo(const Editor &editor) {
			return editor.Commands->CanRedo();
		}

		static void CloseWorldPanels(Editor &editor) {
			editor.ShowWorlds = false;
			editor.FocusWorlds = 0;
			editor.ShowLiveInstances = false;
		}

		static bool WorldPanelsClosed(const Editor &editor) {
			return !editor.ShowWorlds && editor.FocusWorlds == 0 && !editor.ShowLiveInstances;
		}

		static void OpenWorlds(Editor &editor) {
			editor.ShowWorlds = true;
		}

		static bool WorldsOpen(const Editor &editor) {
			return editor.ShowWorlds;
		}

		static bool WorldsFocusedForEditing(const Editor &editor) {
			return editor.ShowWorlds && editor.FocusWorlds > 0;
		}

		static void Stop(Editor &editor) {
			editor.SetRunMode(editor.Active, RunMode::Edit);
		}

		static Entity Insert(Editor &editor, WorldId world, engine::ecs::ClassId klass, Entity parent) {
			return editor.InsertInstance(world, klass, parent);
		}

		static bool Initialise(Editor &editor, size_t viewports) {
			Options options;
			options.Headless = true;
			options.StartViewports = viewports;
			return editor.Initialise(options);
		}

		static void Present(Editor &editor, size_t viewport) {
			editor.PresentViewport(viewport, 1.0f / 60.0f);
		}

		static void RetainCacheImages(Editor &editor) {
			editor.Settings.Headless = false;
			editor.LastGraphViewport = 0;
			editor.LastGraphRenderGeneration = editor.Renderer.RenderGeneration();
			editor.Overlay.MarkUploaded();
			editor.ShowFrameGraph = false;
		}

		// Draws `world` as an editor with a window does, or as one that draws for a picture.
		static void PresentWindowed(Editor &editor, WorldId world, bool windowed) {
			editor.Settings.Headless = !windowed;
			editor.WorldTarget = {96, 96};
			Show(editor, world);
			Present(editor, 0);
			editor.Settings.Headless = true;
		}

		// The program `world` draws shader `name` with, empty for none.
		static std::vector<uint32_t> DrawnShader(Editor &editor, WorldId world, engine::core::Name name) {
			const auto *module = editor.Shaders.Find(name, editor.Universe->NameOf(world));
			return module != nullptr ? module->SpirV : std::vector<uint32_t>{};
		}

		static engine::render::PresentationCacheProfile CacheProfile(const Editor &editor) {
			return editor.ViewportPresentations[0].CacheProfile();
		}

		// Moves on with every picture the renderer draws, whichever panel's it is.
		static uint64_t PicturesDrawn(const Editor &editor) {
			return editor.Renderer.RenderGeneration();
		}

		static void CachePage(Editor &editor, bool visible) {
			editor.ShowFrameGraph = visible;
			editor.FrameGraphState.ShowCascadedCaches = visible;
		}

		static void SetMainTarget(Editor &editor, uint32_t width, uint32_t height) {
			editor.WorldTarget = {width, height};
		}

		static engine::render::SceneExtent Drawn(Editor &editor, size_t slot) {
			return engine::render::SceneTextureExtent(editor.Renderer, slot);
		}

		static engine::render::VisibilitySnapshot BodyVisibility(Editor &editor) {
			editor.WorldTarget = {96, 96};
			Present(editor, 0);
			return editor.Renderer.Visibility();
		}

		// A part in the main panel's world, in front of a camera at the origin.
		static Entity StandPart(Editor &editor) {
			Entity part;
			editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
				part = store.CreateInstance(engine::scene::PartClass(), "Still");
				store.SetParent(part, engine::scene::WorkspaceOf(store));
			});
			PlacePart(editor, part, {0.0f, 0.0f, -10.0f});
			return part;
		}

		static void PlacePart(Editor &editor, Entity part, engine::core::Vector3 at) {
			editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
				store.GetMutable<engine::scene::Transform>(part)->Frame = engine::core::CFrame(at);
			});
		}

		static void SetFieldOfView(Editor &editor, size_t viewport, float fieldOfView) {
			const auto &viewer = editor.Viewers[viewport];
			bool updated = false;
			editor.Universe->Enter(viewer.World, [&](engine::ecs::Store &store) {
				if (auto *camera = store.GetMutable<engine::scene::Camera>(viewer.Instance)) {
					camera->FieldOfViewRadians = fieldOfView;
					updated = true;
				}
			});
			REQUIRE(updated);
		}

		static void SetInspectionFrame(Editor &editor, engine::core::CFrame frame) {
			const engine::core::Vector3 angles = frame.ToAngles();
			editor.CameraFrame = frame;
			editor.CameraYaw = angles.Y;
			editor.CameraPitch = angles.X;
		}

		static engine::core::CFrame PresentedFrame(const Editor &editor, size_t viewport) {
			return editor.Overlays[viewport].PresentedFrame;
		}

		static engine::core::CFrame ViewerFrame(Editor &editor, size_t viewport) {
			const Editor::ViewerCamera &viewer = editor.Viewers[viewport];
			engine::core::CFrame frame;
			bool found = false;
			editor.Universe->Enter(viewer.World, [&](const engine::ecs::Store &store) {
				if (const auto *view = store.Resource<engine::scene::ViewEye>()) {
					CHECK(view->Camera == engine::ecs::NULL_ENTITY);
					frame = view->Frame;
					found = true;
				}
			});
			REQUIRE(found);
			return frame;
		}

		static engine::core::CFrame AuthoredCameraFrame(Editor &editor, size_t viewport) {
			const Editor::ViewerCamera &viewer = editor.Viewers[viewport];
			engine::core::CFrame frame;
			editor.Universe->Enter(viewer.World, [&](const engine::ecs::Store &store) {
				const auto *transform = store.Get<engine::scene::Transform>(viewer.Instance);
				REQUIRE(transform != nullptr);
				frame = transform->Frame;
			});
			return frame;
		}

		// Edits the LOD distance preferences the way the Settings page does.
		static void SetLodDistances(Editor &editor, std::array<float, 3> distances) {
			editor.Prefs.LOD1Distance = distances[0];
			editor.Prefs.LOD2Distance = distances[1];
			editor.Prefs.LOD3Distance = distances[2];
			ApplyLodPreferences(editor.Prefs, editor.Renderer);
		}

		static uint64_t PresentedTriangles(const Editor &editor) {
			return editor.LastFrame.Triangles;
		}

		static engine::world::WorldId ViewerWorld(const Editor &editor, size_t viewport) {
			return editor.Viewers[viewport].World;
		}

		// Points the second panel at a world of its own; a new place opens one.
		static void ShowSecondWorld(Editor &editor) {
			editor.Extras[0].World = editor.AddWorld(engine::core::Name("second"));
		}

		static float PresentedFieldOfView(const Editor &editor, size_t viewport) {
			return editor.Overlays[viewport].PresentedLens.FieldOfViewRadians;
		}

		static engine::world::WorldId PresentedWorld(const Editor &editor, size_t viewport) {
			return editor.Overlays[viewport].PresentedWorld;
		}

		static PanelProjection Projection(Editor &editor, size_t viewport) {
			return editor.ProjectionFor(viewport);
		}

		static void ResetPresentedOverlay(Editor &editor, WorldId world, const engine::core::CFrame &frame) {
			editor.Active = world;
			auto &slot = editor.Overlays[0];
			slot.Presented = true;
			slot.PresentedWorld = world;
			slot.PresentedFrame = frame;
			slot.PresentedLens.FieldOfViewRadians = 0.5f;
			slot.Drawn = true;
			slot.ClearFrame();
			CHECK_FALSE(slot.Drawn);
			CHECK(slot.List == nullptr);
		}

		static void SetOverlayRectangle(
			Editor &editor,
			size_t viewport,
			float x,
			float y,
			float width,
			float height,
			uint32_t renderWidth,
			uint32_t renderHeight
		) {
			auto &slot = editor.Overlays[viewport];
			slot.X = x;
			slot.Y = y;
			slot.Width = width;
			slot.Height = height;
			slot.RenderWidth = renderWidth;
			slot.RenderHeight = renderHeight;
			slot.Drawn = true;
		}

		static void SetPresentedPair(
			Editor &editor,
			WorldId world,
			const engine::core::CFrame &first,
			const engine::core::CFrame &second
		) {
			editor.ResizeViewports(1);
			editor.Active = world;
			editor.Extras[0].World = world;
			for (size_t index = 0; index < 2; ++index) {
				auto &slot = editor.Overlays[index];
				slot.X = 20;
				slot.Y = 20;
				slot.Width = 300;
				slot.Height = 220;
				slot.RenderWidth = 600;
				slot.RenderHeight = 440;
				slot.Drawn = true;
				slot.Presented = true;
				slot.PresentedWorld = world;
				slot.PresentedFrame = index == 0 ? first : second;
				slot.PresentedLens.FieldOfViewRadians = index == 0 ? 0.7f : 1.1f;
				slot.PresentedLens.NearPlane = index == 0 ? 0.25f : 0.5f;
				slot.PresentedLens.FarPlane = index == 0 ? 200.0f : 400.0f;
			}
		}

		static void
		SetViewerCamera(Editor &editor, size_t viewport, engine::core::CFrame frame, float fieldOfView) {
			const auto &viewer = editor.Viewers[viewport];
			bool updated = false;
			editor.Universe->Enter(viewer.World, [&](engine::ecs::Store &store) {
				auto *transform = store.GetMutable<engine::scene::Transform>(viewer.Instance);
				auto *camera = store.GetMutable<engine::scene::Camera>(viewer.Instance);
				if (transform == nullptr || camera == nullptr) {
					return;
				}
				transform->Frame = frame;
				camera->FieldOfViewRadians = fieldOfView;
				updated = true;
			});
			REQUIRE(updated);
		}

		static engine::world::WorldId StartPlay(Editor &editor) {
			REQUIRE(editor.BeginRun(editor.Active, RunMode::Play));
			REQUIRE_FALSE(editor.Runs.empty());
			REQUIRE_FALSE(editor.Runs.back().Links.empty());
			REQUIRE(editor.Runs.back().Links.front() != nullptr);
			return editor.Runs.back().Links.front()->ReplicaWorld();
		}

		static engine::render::Renderer &Render(Editor &editor) {
			return editor.Renderer;
		}

		static void SetRunMode(Editor &editor, engine::world::WorldId world, RunMode mode) {
			editor.SetRunMode(world, mode);
		}

		static RunMode ModeOf(const Editor &editor, engine::world::WorldId world) {
			return editor.ModeOf(world);
		}

		static bool AddDemo(Editor &editor, const engine::examples::DemoEntry &demo) {
			return editor.AddExampleWorld(demo);
		}

		static bool StartServer(Editor &editor) {
			return editor.BeginRun(editor.Active, RunMode::Server);
		}

		static engine::core::Name CaptureProceduralPreview(Editor &editor) {
			editor.ShowProcedural = true;
			editor.ProceduralWorld = editor.Active;
			editor.ProceduralPanel = std::make_unique<ProceduralPanelState>();
			editor.ProceduralPreview =
				std::make_unique<ProceduralEditor>(engine::parallel::JobContext::Serial);
			editor.ProceduralPreviewOwner = engine::core::Name(
				"studio.procedural/" + std::to_string(editor.ProceduralPreview->PreviewStore().Identity())
			);
			editor.ProceduralPreviewTexture =
				engine::core::Name(std::string(editor.ProceduralPreviewOwner.Text()) + "/image");
			REQUIRE(editor.ProceduralPanel->Queue({ProceduralActionKind::Initialize}));
			REQUIRE(editor.ProceduralPanel->Queue({ProceduralActionKind::Preview}));
			editor.ApplyProceduralPending();
			editor.ApplyProceduralPending();
			REQUIRE(editor.ProceduralPanel->Queue({ProceduralActionKind::Activate}));
			editor.ApplyProceduralPending();
			REQUIRE(editor.RenderProceduralPreviewSlot());
			REQUIRE(editor.ProceduralPreviewHandle != nullptr);
			return editor.ProceduralPreviewTexture;
		}

		static void DrawProceduralPreview(Editor &editor) {
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(900, 1000), ImGuiCond_Always);
			editor.DrawProceduralGeneration();
		}

		static bool Save(Editor &editor, const std::filesystem::path &path) {
			return editor.SaveGame(path);
		}

		static bool Open(Editor &editor, const std::filesystem::path &path) {
			return editor.OpenGame(path);
		}

		static bool RetiredProceduralTexture(const Editor &editor, engine::core::Name texture) {
			return std::find(
					   editor.RetiredProceduralPreviewTextures.begin(),
					   editor.RetiredProceduralPreviewTextures.end(),
					   texture
				   ) != editor.RetiredProceduralPreviewTextures.end();
		}

		static bool TryRefreshProceduralPreview(Editor &editor) {
			editor.ProceduralPanel->Orbit += 0.25f;
			editor.ProceduralPreviewWanted = true;
			return editor.RenderProceduralPreviewSlot();
		}

		static auto ProceduralImageState(const Editor &editor) {
			return std::tuple{
				editor.ProceduralPreviewTexture,
				editor.ProceduralPreviewHandle,
				editor.ProceduralRenderedMesh,
				editor.ProceduralRenderedRevision,
				editor.ProceduralRenderedOrbit
			};
		}

		static engine::core::Name RefreshProceduralPreview(Editor &editor) {
			REQUIRE(TryRefreshProceduralPreview(editor));
			return editor.ProceduralPreviewTexture;
		}

		static void PresentFrame(Editor &editor) {
			editor.Present(1.0f / 60.0f);
		}

		static void TickPlay(Editor &editor) {
			for (size_t tick = 0; tick < 24; ++tick) {
				for (auto &run : editor.Runs)
					for (auto &link : run.Links)
						link->Step(*editor.Universe);
				editor.Universe->Tick(1.0f / 60.0f);
			}
		}

		static engine::scene::FlipbookFacts Flipbook(Editor &editor, engine::world::WorldId world) {
			engine::scene::FlipbookFacts facts;
			editor.Universe->Enter(world, [&](const engine::ecs::Store &store) {
				facts = engine::scene::FlipbookOf(store, engine::core::Name(SHIPPED_FLIPBOOK));
			});
			return facts;
		}

		static constexpr std::string_view SHIPPED_FLIPBOOK = "demoassets/Particles/image/fox_backflip.atex";
		// The frames that sheet's `.flipbook` file states.
		static constexpr uint32_t SHIPPED_FLIPBOOK_FRAMES = 48;

		// Names the shipped flipbook in the active world, and answers whether it
		// arrived with no content source.
		static bool LoadShippedFlipbook(Editor &editor) {
			const engine::core::Name texture(SHIPPED_FLIPBOOK);
			editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
				const Entity emitter = store.CreateInstance(
					engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")), "Foxes"
				);
				REQUIRE(store.SetProperty(emitter, engine::core::Name("Texture"), &texture, sizeof(texture)));
			});
			// A worker decodes it, so it lands after some time and not after some number of frames.
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (editor.Renderer.TextureHandle(texture) == nullptr &&
				   std::chrono::steady_clock::now() < deadline) {
				editor.PumpContent(1.0 / 60.0);
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return editor.Renderer.TextureHandle(texture) != nullptr;
		}

		static void Show(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
		}

		static void SetReplicaFieldOfView(Editor &editor, engine::world::WorldId world, float fieldOfView) {
			bool updated = false;
			editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
				const engine::ecs::Entity camera = RuntimeCameraOf(store);
				if (auto *lens = store.GetMutable<engine::scene::Camera>(camera)) {
					lens->FieldOfViewRadians = fieldOfView;
					updated = true;
				}
			});
			REQUIRE(updated);
		}

		static void SetReplicaCamera(
			Editor &editor, engine::world::WorldId world, engine::core::CFrame frame, float fieldOfView
		) {
			bool updated = false;
			editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
				const engine::ecs::Entity camera = RuntimeCameraOf(store);
				auto *transform = store.GetMutable<engine::scene::Transform>(camera);
				auto *lens = store.GetMutable<engine::scene::Camera>(camera);
				if (transform == nullptr || lens == nullptr) {
					return;
				}
				transform->Frame = frame;
				lens->FieldOfViewRadians = fieldOfView;
				updated = true;
			});
			REQUIRE(updated);
		}

		static std::array<engine::ecs::Entity, 2> CreateTwo(Editor &editor, engine::world::WorldId world) {
			editor.Viewers.resize(2);
			const ViewportCameraPose pose = DefaultViewportCamera();
			editor.EnsureViewerCamera(0, world, pose.Frame, {}, engine::ecs::NULL_ENTITY);
			editor.EnsureViewerCamera(1, world, pose.Frame, {}, engine::ecs::NULL_ENTITY);
			return {editor.Viewers[0].Instance, editor.Viewers[1].Instance};
		}

		static void Release(Editor &editor, size_t viewport) {
			editor.ReleaseViewerCamera(viewport);
		}

		static Entity Borrow(Editor &editor, WorldId world, const engine::scene::Camera &lens) {
			const ViewportCameraPose pose = DefaultViewportCamera();
			editor.EnsureViewerCamera(0, world, pose.Frame, lens, engine::ecs::NULL_ENTITY, true);
			return editor.Viewers[0].Instance;
		}

		static void SetFollows(Editor &editor, engine::ecs::Entity main, engine::ecs::Entity extra) {
			editor.Extras.resize(1);
			editor.FollowCamera = main;
			editor.Extras[0].Follow = extra;
		}

		static void SetPose(Editor &editor, const engine::core::CFrame &pose) {
			editor.CameraFrame = pose;
		}
		static const engine::core::CFrame &Pose(const Editor &editor) {
			return editor.CameraFrame;
		}
		static void SetFlat(Editor &editor, bool flat) {
			editor.SetViewportFlat(0, flat);
		}
		static void Face(Editor &editor, ViewportSide side) {
			editor.FaceViewport(0, side);
		}
		enum class ViewButton { Wireframe, Flat };
		static ViewportDirectionControls ViewControls(const Editor &editor, size_t viewport) {
			const auto &slot = editor.Overlays[viewport];
			return ResolveViewportDirectionControls(slot.X, slot.Y, slot.Width, editor.Settings.Scale);
		}
		static ImVec2 MiddleOf(const Editor &editor, ViewButton button, size_t viewport) {
			const ViewportDirectionControls controls = ViewControls(editor, viewport);
			const float top = button == ViewButton::Flat ? controls.FlatTop : controls.WireframeTop;
			return ImVec2(
				(controls.WireframeLeft + controls.WireframeRight) * 0.5f,
				top + (controls.WireframeBottom - controls.WireframeTop) * 0.5f
			);
		}
		// Presses a button of a panel as a pointer over it does, without drawing the panel.
		static void ClickViewButton(Editor &editor, ViewButton button, size_t viewport = 0) {
			const ImVec2 at = MiddleOf(editor, button, viewport);
			(viewport == 0 ? editor.ViewportHovered : editor.Extras[viewport - 1].Hovered) = true;
			for (const bool down : {false, true, false}) {
				ImGuiIO &io = ImGui::GetIO();
				io.AddMousePosEvent(at.x, at.y);
				io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
				editor.Interface.Begin(1.0f / 60.0f);
				ImGui::GetIO().IniFilename = nullptr;
				editor.Overlays[viewport].Drawn = true;
				editor.Overlays[viewport].List = ImGui::GetForegroundDrawList();
				editor.DrawViewportOverlays();
				editor.Overlays[viewport].List = nullptr;
				editor.Interface.End();
			}
		}
		static ViewportFlatness &Flatness(Editor &editor, size_t viewport = 0) {
			return editor.FlatnessOf(viewport);
		}
		static const engine::scene::Camera &PresentedLens(const Editor &editor, size_t viewport = 0) {
			return editor.Overlays[viewport].PresentedLens;
		}
		static engine::core::CFrame PoseOf(Editor &editor, size_t viewport) {
			const auto *extra = editor.ExtraAt(viewport);
			return extra != nullptr ? extra->Frame : editor.CameraFrame;
		}
		// The open panel that shows a world, or `NO_VIEWPORT`.
		static size_t PanelOf(Editor &editor, WorldId world) {
			for (size_t index = 0; index <= editor.Extras.size(); index++)
				if (editor.ViewportOpen(index) && editor.ViewportWorld(index) == world) return index;
			return NO_VIEWPORT;
		}
		static WorldId FirstClient(const Editor &editor) {
			REQUIRE_FALSE(editor.Runs.empty());
			REQUIRE_FALSE(editor.Runs.front().Links.empty());
			return editor.Runs.front().Links.front()->ReplicaWorld();
		}

		static std::array<engine::ecs::Entity, 2> Follows(const Editor &editor) {
			return {editor.FollowCamera, editor.Extras[0].Follow};
		}
	};

	struct GuiQueueTestRuntime final : engine::script::Runtime {
		explicit GuiQueueTestRuntime(engine::ecs::Store &store) : Runtime(store, {}) {}
		bool Run(std::string_view, std::string_view) override {
			return true;
		}
		bool RunInstance(engine::ecs::Entity) override {
			return true;
		}
		bool Heartbeat(float) override {
			return true;
		}
		engine::script::Language Which() const override {
			return engine::script::Language::Luau;
		}
		const std::vector<engine::gui::GuiEvent> &Events() const {
			return PendingGuiEvents;
		}
	};

	struct ViewportGuiControlsProbe {
		static void
		PrepareAuthoring(Editor &editor, engine::world::WorldId world, engine::ecs::Entity frame) {
			editor.Active = world;
			editor.SelectionWorld = world;
			editor.Selection = {frame};
			editor.FocusedIsViewport = true;
			editor.FocusedViewport = 0;
			editor.CurrentTool = Editor::ToolMode::Select;
		}

		static void DrawAuthoring(Editor &editor, engine::world::WorldId world) {
			editor.ViewportActive = ImGui::IsItemActive();
			auto &slot = editor.Overlays[0];
			slot.List = ImGui::GetWindowDrawList();
			slot.X = slot.Y = 20;
			slot.Width = 300;
			slot.Height = 220;
			slot.Drawn = true;
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
				const ImVec2 mouse = ImGui::GetIO().MousePos;
				editor.SurfaceGesture = {
					.Active = true,
					.Viewport = 0,
					.World = world,
					.Start = {mouse.x, mouse.y},
					.StartedAt = ImGui::GetTime()
				};
			}
			editor.DrawViewportGui(0, {});
		}

		static bool Resizing(const Editor &editor) {
			return editor.GuiDragging.Instance != engine::ecs::NULL_ENTITY && editor.GuiDragging.Resize;
		}
		static bool Dragging(const Editor &editor) {
			return editor.GuiDragging.Instance != engine::ecs::NULL_ENTITY;
		}
		static bool SurfaceGestureActive(const Editor &editor) {
			return editor.SurfaceGesture.Active;
		}
		static bool Selected(const Editor &editor, engine::ecs::Entity frame) {
			return editor.Selection.size() == 1 && editor.Selection.front() == frame;
		}
		static void SetDevice(Editor &editor, std::string_view id) {
			editor.MainGuiPreview.Device.Select(*FindDevicePreset(id));
		}
		static void Pick(Editor &editor, float x, float y) {
			PanelProjection panel;
			panel.ImageMin = {20, 20};
			panel.ImageSize = {300, 220};
			editor.ClearSelection();
			editor.PickInViewport(0, x, y, false, panel);
		}
		static void Apply(Editor &editor) {
			editor.ApplyPendingActions();
		}

		static void
		DrawInput(Editor &editor, engine::world::WorldId world, bool focused = true, bool validPanel = true) {
			editor.Active = world;
			editor.FocusedIsViewport = focused;
			editor.FocusedViewport = 0;
			editor.CurrentTool = Editor::ToolMode::None;
			editor.ViewportActive = ImGui::IsItemActive();
			auto &slot = editor.Overlays[0];
			slot.List = ImGui::GetWindowDrawList();
			slot.X = slot.Y = 20;
			slot.Width = 300;
			slot.Height = 220;
			slot.Drawn = true;
			PanelProjection panel;
			if (!validPanel) panel.ImageSize = {0, 0};
			editor.DrawViewportGui(0, panel);
			editor.RouteViewportGuiKeyboard();
		}

		static engine::ecs::Entity Hovered(const Editor &editor) {
			return editor.GuiRouters[0].Hovered();
		}

		// Opens a second panel, which follows the active world.
		static void OpenSecondPanel(Editor &editor) {
			editor.ResizeViewports(1);
			editor.Extras[0].Open = true;
		}

		// Draws panel `index` as an imgui window whose world image covers the
		// rectangle, the way `DrawViewport` hands it to the GUI pass.
		static void DrawPanel(
			Editor &editor,
			size_t index,
			const char *name,
			ImVec2 corner,
			ImVec2 size,
			const engine::core::CFrame &eye
		) {
			ImGui::SetNextWindowPos(corner, ImGuiCond_Always);
			ImGui::SetNextWindowSize(size, ImGuiCond_Always);
			ImGui::Begin(name, nullptr, ImGuiWindowFlags_NoDecoration);
			ImGui::SetCursorScreenPos(corner);
			ImGui::InvisibleButton("##surface", size);
			auto &slot = editor.Overlays[index];
			slot.List = ImGui::GetWindowDrawList();
			slot.X = corner.x;
			slot.Y = corner.y;
			slot.Width = size.x;
			slot.Height = size.y;
			slot.Drawn = true;
			PanelProjection panel;
			panel.CameraFrame = eye;
			panel.Lens.FieldOfViewRadians = 1.2f;
			panel.ImageMin = {corner.x, corner.y};
			panel.ImageSize = {size.x, size.y};
			panel.RenderSize = {size.x, size.y};
			editor.DrawViewportGui(index, panel);
			ImGui::End();
		}

		static void FeedPluginPointers(Editor &editor) {
			editor.FeedPluginPointers();
		}

		// Whether panel `index`'s compiled screen interface draws `instance`,
		// and the canvas it was compiled for.
		//@{
		static bool Draws(const Editor &editor, size_t index, engine::ecs::Entity instance) {
			const auto &commands = editor.GuiLists[index].Commands().Commands;
			return std::any_of(
				commands.begin(), commands.end(), [&](const engine::gui::DrawCommand &command) {
					return command.Source == instance && !command.Spatial;
				}
			);
		}
		static engine::core::Vector2 Canvas(const Editor &editor, size_t index) {
			return editor.GuiLists[index].Commands().CanvasSize;
		}
		//@}
	};
}

TEST_SUITE_ID("studio.viewports")
TEST_DEPENDS("engine.game.worldscripts")
TEST_DEPENDS("studio.proceduralpaneladapter")

using engine::world::WorldId;
using studio::CameraRelativeMovement;
using studio::CanvasForViewport;
using studio::ChooseViewportFor;
using studio::CreateRuntimeCamera;
using studio::DefaultViewportCamera;
using studio::NO_VIEWPORT;
using studio::PanelView;
using studio::ResolveViewportDirectionControls;
using studio::ResolveViewportTargetSize;
using studio::RuntimeCameraOf;
using studio::SnapViewportCameraDirection;
using studio::ViewportCameraMemory;
using studio::ViewportCameraPose;
using studio::ViewportGuiSource;
using studio::ViewportGuiSourceFor;

namespace {
	struct SavedGameScratch {
		std::filesystem::path Root;

		SavedGameScratch() {
			std::random_device random;
			for (int attempt = 0; attempt < 16; ++attempt) {
				const std::filesystem::path candidate = std::filesystem::temp_directory_path() /
														("atomic-studio-reopen-" + std::to_string(random()));
				if (std::filesystem::create_directory(candidate)) {
					Root = candidate;
					return;
				}
			}
			throw std::runtime_error("could not create Studio reopen test directory");
		}

		~SavedGameScratch() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}
	};

	// Three scenes and a client view, as an editor mid-play holds them.
	constexpr WorldId SCENE{0};
	constexpr WorldId OTHER{1};
	constexpr WorldId CLIENT{2};

	class GuiContext {
	  public:
		GuiContext() {
			IMGUI_CHECKVERSION();
			Handle = ImGui::CreateContext();
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2(640.0f, 480.0f);
			io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}

		~GuiContext() {
			ImGui::DestroyContext(Handle);
		}

		GuiContext(const GuiContext &) = delete;
		GuiContext &operator=(const GuiContext &) = delete;

	  private:
		ImGuiContext *Handle = nullptr;
	};

	TEST_CASE("GUI drag is isolated from world replacements", "[studio][viewports][gui-lifetime]") {
		using namespace engine;
		GuiContext context;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		const bool resize = GENERATE(false, true);
		const core::Name property(resize ? "Size" : "Position");
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		REQUIRE(studio::ViewportCameraProbe::StartFactory(editor));
		auto &session = studio::ViewportCameraProbe::FactorySession(editor);
		world::DataFactoryWorldRequest create{
			.InstanceId = "gui-factory", .Seed = 41, .TickRate = 60.0, .OperationId = "create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == world::DataFactoryStatus::Ok);
		const auto hole = editor.Universe->Create({.Name = core::Name("gui-hole")});
		const auto world = editor.Universe->Create({.Name = core::Name("gui-world")});
		ecs::Entity frame;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			frame = store.CreateInstance(gui::GuiClass("Frame"), "Frame");
			core::UDim2 preview{};
			preview.X.Offset = 2.0f;
			REQUIRE(store.SetPropertyAuthored(frame, property, &preview, sizeof(preview)));
		});
		studio::ViewportCameraProbe::PrepareGuiDrag(editor, world, frame, resize);
		SECTION("reused world and entity are not overwritten") {
			REQUIRE(editor.Universe->Destroy(world) == world::WorldStatus::Ok);
			const auto replacement = editor.Universe->Create({.Name = core::Name("replacement")});
			REQUIRE(replacement == world);
			editor.Universe->Enter(replacement, [&](ecs::Store &store) {
				REQUIRE(store.CreateInstance(gui::GuiClass("Frame"), "Replacement") == frame);
				core::UDim2 position{};
				position.X.Offset = 5.0f;
				REQUIRE(store.SetPropertyAuthored(frame, property, &position, sizeof(position)));
			});
			studio::ViewportCameraProbe::ApplyGuiPending(editor);
			editor.Universe->Enter(replacement, [&](const ecs::Store &store) {
				CHECK(
					(resize ? store.Get<gui::Element>(frame)->Size : store.Get<gui::Element>(frame)->Position)
						.X.Offset == Catch::Approx(5.0f)
				);
			});
		}
		SECTION("reused world cancels even if viewport and selection still match") {
			studio::ViewportCameraProbe::KeepGuiViewportOpen(editor);
			REQUIRE(editor.Universe->Destroy(world) == world::WorldStatus::Ok);
			const auto replacement = editor.Universe->Create({.Name = core::Name("replacement")});
			REQUIRE(replacement == world);
			editor.Universe->Enter(replacement, [&](ecs::Store &store) {
				REQUIRE(store.CreateInstance(gui::GuiClass("Frame"), "Replacement") == frame);
			});
			studio::ViewportCameraProbe::ApplyGuiPending(editor);
			CHECK_FALSE(studio::ViewportCameraProbe::GuiDragActive(editor));
		}
		SECTION("pending final edit is not applied to a replacement") {
			studio::ViewportCameraProbe::QueueGuiFinal(editor);
			REQUIRE(editor.Universe->Destroy(world) == world::WorldStatus::Ok);
			const auto replacement = editor.Universe->Create({.Name = core::Name("replacement")});
			REQUIRE(replacement == world);
			editor.Universe->Enter(replacement, [&](ecs::Store &store) {
				REQUIRE(store.CreateInstance(gui::GuiClass("Frame"), "Replacement") == frame);
				core::UDim2 position{};
				position.X.Offset = 5.0f;
				REQUIRE(store.SetPropertyAuthored(frame, property, &position, sizeof(position)));
			});
			studio::ViewportCameraProbe::ApplyGuiPending(editor);
			editor.Universe->Enter(replacement, [&](const ecs::Store &store) {
				CHECK(
					(resize ? store.Get<gui::Element>(frame)->Size : store.Get<gui::Element>(frame)->Position)
						.X.Offset == Catch::Approx(5.0f)
				);
			});
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
		}
		SECTION("candidate excludes an uncommitted preview") {
			uint64_t version = 0;
			editor.Universe->Enter(world, [&](const ecs::Store &store) { version = store.ChangeVersion(); });
			core::ByteWriter bytes;
			REQUIRE(editor.Universe->Save(bytes));
			world::Universe candidate;
			core::ByteReader reader(bytes.Bytes());
			REQUIRE(candidate.Load(reader));
			std::string detail;
			REQUIRE(
				studio::ViewportCameraProbe::FactorySession(editor).PrepareReplacementCandidate(
					candidate, detail
				)
			);
			candidate.Enter(candidate.Find(core::Name("gui-world")), [&](const ecs::Store &store) {
				CHECK(
					(resize ? store.Get<gui::Element>(frame)->Size : store.Get<gui::Element>(frame)->Position)
						.X.Offset == Catch::Approx(0.0f)
				);
			});
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				CHECK(
					(resize ? store.Get<gui::Element>(frame)->Size : store.Get<gui::Element>(frame)->Position)
						.X.Offset == Catch::Approx(2.0f)
				);
				CHECK(store.ChangeVersion() == version);
			});
		}
		SECTION("pending final preview is excluded from the candidate") {
			studio::ViewportCameraProbe::QueueGuiFinal(editor);
			core::ByteWriter bytes;
			REQUIRE(editor.Universe->Save(bytes));
			world::Universe candidate;
			core::ByteReader reader(bytes.Bytes());
			REQUIRE(candidate.Load(reader));
			std::string detail;
			REQUIRE(session.PrepareReplacementCandidate(candidate, detail));
			candidate.Enter(candidate.Find(core::Name("gui-world")), [&](const ecs::Store &store) {
				CHECK(
					(resize ? store.Get<gui::Element>(frame)->Size : store.Get<gui::Element>(frame)->Position)
						.X.Offset == Catch::Approx(0.0f)
				);
			});
		}
		SECTION("a rejected reset preserves the preview and store version") {
			uint64_t version = 0;
			editor.Universe->Enter(world, [&](const ecs::Store &store) { version = store.ChangeVersion(); });
			auto reset = create;
			reset.OperationId = "rejected-reset";
			reset.ExpectedWorldEpoch = created.WorldEpoch + 1;
			reset.ExpectedWorldVersion = created.WorldVersion;
			reset.ExpectedTick = created.Clock.Tick;
			CHECK(session.ResetWorld(reset).Status != world::DataFactoryStatus::Ok);
			CHECK(studio::ViewportCameraProbe::GuiDragActive(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				const auto *element = store.Get<gui::Element>(frame);
				CHECK((resize ? element->Size : element->Position).X.Offset == Catch::Approx(2.0f));
				CHECK(store.ChangeVersion() == version);
			});
		}
		SECTION("resetting another world retains the GUI preview across a world ID hole") {
			REQUIRE(editor.Universe->Destroy(hole) == world::WorldStatus::Ok);
			uint64_t identity = 0;
			editor.Universe->Enter(world, [&](const ecs::Store &store) { identity = store.Identity(); });
			auto reset = create;
			reset.OperationId = "reset";
			reset.ExpectedWorldEpoch = created.WorldEpoch;
			reset.ExpectedWorldVersion = created.WorldVersion;
			reset.ExpectedTick = created.Clock.Tick;
			REQUIRE(session.ResetWorld(reset).Status == world::DataFactoryStatus::Ok);
			const auto restored = editor.Universe->Find(core::Name("gui-world"));
			REQUIRE(restored.IsValid());
			CHECK(restored == world);
			editor.Universe->Enter(restored, [&](const ecs::Store &store) {
				CHECK(store.Identity() == identity);
				const auto restoredFrame = store.FindFirstRoot("Frame");
				REQUIRE(store.Alive(restoredFrame));
				CHECK(
					(resize ? store.Get<gui::Element>(restoredFrame)->Size
							: store.Get<gui::Element>(restoredFrame)->Position)
						.X.Offset == Catch::Approx(2.0f)
				);
			});
			CHECK(studio::ViewportCameraProbe::GuiDragActive(editor));
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
		}
		SECTION("a completed GUI drag remains undoable") {
			studio::ViewportCameraProbe::QueueGuiFinal(editor);
			studio::ViewportCameraProbe::ApplyGuiPending(editor);
			REQUIRE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
			REQUIRE(studio::ViewportCameraProbe::Undo(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				const auto *element = store.Get<gui::Element>(frame);
				CHECK((resize ? element->Size : element->Position).X.Offset == Catch::Approx(0.0f));
			});
		}
		SECTION("retiring another world preserves the GUI drag") {
			auto retire = create;
			retire.OperationId = "retire";
			retire.ExpectedWorldEpoch = created.WorldEpoch;
			retire.ExpectedWorldVersion = created.WorldVersion;
			retire.ExpectedTick = created.Clock.Tick;
			REQUIRE(session.RetireWorld(retire).Status == world::DataFactoryStatus::Ok);
			CHECK(studio::ViewportCameraProbe::GuiDragActive(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				CHECK(
					(resize ? store.Get<gui::Element>(frame)->Size : store.Get<gui::Element>(frame)->Position)
						.X.Offset == Catch::Approx(2.0f)
				);
			});
		}
		SECTION("releasing world residency restores the original") {
			studio::ViewportCameraProbe::ReleaseGizmoWorld(editor, world);
			CHECK_FALSE(studio::ViewportCameraProbe::GuiDragActive(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				CHECK(
					(resize ? store.Get<gui::Element>(frame)->Size : store.Get<gui::Element>(frame)->Position)
						.X.Offset == Catch::Approx(0.0f)
				);
			});
		}
	}

	TEST_CASE("surface drag is isolated from world replacements", "[studio][viewports][surface-lifetime]") {
		using namespace engine;
		GuiContext context;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		REQUIRE(studio::ViewportCameraProbe::StartFactory(editor));
		auto &session = studio::ViewportCameraProbe::FactorySession(editor);
		world::DataFactoryWorldRequest create{
			.InstanceId = "factory", .Seed = 41, .TickRate = 60.0, .OperationId = "create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == world::DataFactoryStatus::Ok);
		const auto hole = editor.Universe->Create({.Name = core::Name("surface-hole")});
		const auto world = editor.Universe->Create({.Name = core::Name("surface-world")});
		ecs::Entity part;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			part = store.CreateInstance(scene::PartClass(), "Part");
			scene::Transform preview = *store.Get<scene::Transform>(part);
			preview.Frame.Position.X = 2.0f;
			store.Set(part, preview);
		});
		studio::ViewportCameraProbe::PrepareSurfaceDrag(editor, world, part);

		SECTION("retiring another factory world preserves the surface drag") {
			auto retire = create;
			retire.OperationId = "retire";
			retire.ExpectedWorldEpoch = created.WorldEpoch;
			retire.ExpectedWorldVersion = created.WorldVersion;
			retire.ExpectedTick = created.Clock.Tick;
			REQUIRE(session.RetireWorld(retire).Status == world::DataFactoryStatus::Ok);
			CHECK(studio::ViewportCameraProbe::SurfaceDragActive(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X == Catch::Approx(2.0f));
			});
		}
		SECTION("closing after replacement does not change the replacement") {
			REQUIRE(editor.Universe->Destroy(world) == world::WorldStatus::Ok);
			const auto replacement = editor.Universe->Create({.Name = core::Name("replacement")});
			REQUIRE(replacement == world);
			editor.Universe->Enter(replacement, [&](ecs::Store &store) {
				const auto replacementPart = store.CreateInstance(scene::PartClass(), "Replacement");
				REQUIRE(replacementPart == part);
				scene::Transform transform = *store.Get<scene::Transform>(part);
				transform.Frame.Position.X = 5.0f;
				store.Set(part, transform);
			});
			ImGui::NewFrame();
			ImGui::Begin("Surface viewport");
			studio::ViewportCameraProbe::CloseGizmoViewport(editor);
			ImGui::End();
			ImGui::Render();
			CHECK_FALSE(studio::ViewportCameraProbe::SurfaceDragActive(editor));
			editor.Universe->Enter(replacement, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X == Catch::Approx(5.0f));
			});
		}
		SECTION("candidate preparation excludes an uncommitted preview") {
			uint64_t version = 0;
			editor.Universe->Enter(world, [&](const ecs::Store &store) { version = store.ChangeVersion(); });
			core::ByteWriter bytes;
			REQUIRE(editor.Universe->Save(bytes));
			world::Universe candidate;
			core::ByteReader reader(bytes.Bytes());
			REQUIRE(candidate.Load(reader));
			std::string detail;
			REQUIRE(
				studio::ViewportCameraProbe::FactorySession(editor).PrepareReplacementCandidate(
					candidate, detail
				)
			);
			candidate.Enter(candidate.Find(core::Name("surface-world")), [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X == Catch::Approx(0.0f));
			});
			CHECK(studio::ViewportCameraProbe::SurfaceDragActive(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X == Catch::Approx(2.0f));
				CHECK(store.ChangeVersion() == version);
			});
		}
		SECTION("resetting another world retains the surface preview") {
			REQUIRE(editor.Universe->Destroy(hole) == world::WorldStatus::Ok);
			uint64_t identity = 0;
			editor.Universe->Enter(world, [&](const ecs::Store &store) { identity = store.Identity(); });
			auto reset = create;
			reset.OperationId = "reset";
			reset.ExpectedWorldEpoch = created.WorldEpoch;
			reset.ExpectedWorldVersion = created.WorldVersion;
			reset.ExpectedTick = created.Clock.Tick;
			REQUIRE(session.ResetWorld(reset).Status == world::DataFactoryStatus::Ok);
			const auto restored = editor.Universe->Find(core::Name("surface-world"));
			REQUIRE(restored.IsValid());
			CHECK(restored == world);
			editor.Universe->Enter(restored, [&](const ecs::Store &store) {
				CHECK(store.Identity() == identity);
				const auto restoredPart = store.FindFirstRoot("Part");
				REQUIRE(store.Alive(restoredPart));
				CHECK(store.Get<scene::Transform>(restoredPart)->Frame.Position.X == Catch::Approx(2.0f));
			});
			CHECK(studio::ViewportCameraProbe::SurfaceDragActive(editor));
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
		}
		SECTION("changing selection cancels and restores the original") {
			studio::ViewportCameraProbe::ClearGizmoSelection(editor);
			studio::ViewportCameraProbe::UpdateSurfaceDrag(editor);
			CHECK_FALSE(studio::ViewportCameraProbe::SurfaceDragActive(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X == Catch::Approx(0.0f));
			});
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
		}
		SECTION("releasing world residency cancels and restores the original") {
			studio::ViewportCameraProbe::ReleaseGizmoWorld(editor, world);
			CHECK_FALSE(studio::ViewportCameraProbe::SurfaceDragActive(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X == Catch::Approx(0.0f));
			});
		}
		SECTION("a completed drag remains undoable") {
			ImGui::NewFrame();
			ImGui::Begin("Surface viewport");
			studio::ViewportCameraProbe::UpdateSurfaceDrag(editor);
			ImGui::End();
			ImGui::Render();
			CHECK_FALSE(studio::ViewportCameraProbe::SurfaceDragActive(editor));
			REQUIRE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
			REQUIRE(studio::ViewportCameraProbe::Undo(editor));
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X == Catch::Approx(0.0f));
			});
		}
	}

	TEST_CASE("surface gesture captures its store and selection", "[studio][viewports][surface-lifetime]") {
		using namespace engine;
		GuiContext context;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("surface-gesture")});
		ecs::Entity part;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			part = store.CreateInstance(scene::PartClass(), "Part");
			const auto ground = store.CreateInstance(scene::PartClass(), "Ground");
			const core::CFrame position(core::Vector3{0.0f, 0.0f, -5.0f});
			const core::Vector3 size{30.0f, 30.0f, 1.0f};
			REQUIRE(store.SetPropertyAuthored(ground, core::Name("CFrame"), &position, sizeof(position)));
			REQUIRE(store.SetPropertyAuthored(ground, core::Name("Size"), &size, sizeof(size)));
		});
		studio::PanelProjection panel;
		panel.Eye = {0.0f, 0.0f, 10.0f};
		panel.ImageSize = {640.0f, 480.0f};
		panel.Matrix =
			glm::perspective(glm::radians(60.0f), 640.0f / 480.0f, 0.1f, 100.0f) *
			glm::lookAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		glm::vec2 centre;
		REQUIRE(panel.WorldToPanel({0.0f, 0.0f, 0.0f}, centre));
		studio::ViewportCameraProbe::BeginSurfaceGesture(editor, world, part, centre);
		const auto frame = [&](glm::vec2 mouse) {
			ImGuiIO &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			ImGui::NewFrame();
			ImGui::Begin("Surface gesture");
			studio::ViewportCameraProbe::UpdateSurfaceDrag(editor, panel);
			ImGui::End();
			ImGui::Render();
		};
		frame({centre.x + 50.0f, centre.y});
		REQUIRE(studio::ViewportCameraProbe::SurfaceDragActive(editor));
		frame({centre.x + 60.0f, centre.y});
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			REQUIRE(store.Get<scene::Transform>(part)->Frame.Position.X > 0.1f);
		});
		studio::ViewportCameraProbe::ClearGizmoSelection(editor);
		frame({centre.x + 60.0f, centre.y});
		CHECK_FALSE(studio::ViewportCameraProbe::SurfaceDragActive(editor));
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			CHECK(store.Get<scene::Transform>(part)->Frame.Position.X == Catch::Approx(0.0f));
		});
	}

	TEST_CASE(
		"gizmo drag cancels when its viewport changes or closes", "[studio][viewports][gizmo][gizmo-lifetime]"
	) {
		using namespace engine;
		const int mode = GENERATE(0, 1, 3);
		GuiContext context;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto first = editor.Universe->Create({.Name = core::Name("gizmo-first")});
		const auto second = editor.Universe->Create({.Name = core::Name("gizmo-second")});
		ecs::Entity firstPart;
		ecs::Entity secondPart;
		float initialHalfSize = 0.0f;
		editor.Universe->Enter(first, [&](ecs::Store &store) {
			firstPart = store.CreateInstance(scene::PartClass(), "Part");
			const core::CFrame pivot;
			REQUIRE(store.SetPropertyAuthored(firstPart, core::Name("PivotOffset"), &pivot, sizeof(pivot)));
			initialHalfSize = store.Get<scene::Bounds>(firstPart)->HalfExtent.X;
		});
		editor.Universe->Enter(second, [&](ecs::Store &store) {
			secondPart = store.CreateInstance(scene::PartClass(), "Part");
		});
		REQUIRE(firstPart == secondPart);
		studio::ViewportCameraProbe::PrepareGizmo(editor, first, firstPart, mode);

		studio::PanelProjection panel;
		panel.Eye = {0.0f, 0.0f, 10.0f};
		panel.ImageSize = {640.0f, 480.0f};
		panel.Matrix =
			glm::perspective(glm::radians(60.0f), 640.0f / 480.0f, 0.1f, 100.0f) *
			glm::lookAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		glm::vec2 handle;
		REQUIRE(panel.WorldToPanel({0.8f, 0.0f, 0.0f}, handle));
		const auto frame = [&](glm::vec2 point, bool down, bool close) {
			ImGuiIO &io = ImGui::GetIO();
			io.AddMousePosEvent(point.x, point.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({0.0f, 0.0f});
			ImGui::SetNextWindowSize({640.0f, 480.0f});
			ImGui::Begin("Gizmo viewport", nullptr, ImGuiWindowFlags_NoDecoration);
			if (close) {
				studio::ViewportCameraProbe::CloseGizmoViewport(editor);
			} else {
				studio::ViewportCameraProbe::DrawGizmo(editor, panel);
			}
			ImGui::End();
			ImGui::Render();
		};
		frame(handle, false, false);
		frame(handle, true, false);
		REQUIRE(studio::ViewportCameraProbe::GizmoActive(editor));
		frame({handle.x + 50.0f, handle.y}, true, false);
		editor.Universe->Enter(first, [&](const ecs::Store &store) {
			if (mode == 0) REQUIRE(store.Get<scene::Transform>(firstPart)->Frame.Position.X > 0.1f);
			if (mode == 1) REQUIRE(store.Get<scene::Bounds>(firstPart)->HalfExtent.X > initialHalfSize);
			if (mode == 3) REQUIRE(store.Get<scene::Pivot>(firstPart)->Offset.Position.X > 0.1f);
		});

		SECTION("retargeting does not move an equal handle in another world") {
			studio::ViewportCameraProbe::SelectGizmoWorld(editor, second, secondPart);
			frame({handle.x + 80.0f, handle.y}, true, false);
			editor.Universe->Enter(second, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(secondPart)->Frame.Position.X == Catch::Approx(0.0f));
			});
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoActive(editor));
		}
		SECTION("closing the viewport releases the drag") {
			frame({handle.x + 50.0f, handle.y}, false, true);
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoActive(editor));
		}
		SECTION("clearing selection cancels the drag") {
			studio::ViewportCameraProbe::ClearGizmoSelection(editor);
			frame({handle.x + 50.0f, handle.y}, true, false);
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoActive(editor));
		}
		SECTION("a completed drag remains undoable") {
			frame({handle.x + 50.0f, handle.y}, false, false);
			REQUIRE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
			REQUIRE(studio::ViewportCameraProbe::Undo(editor));
		}
		SECTION("candidate preparation leaves the live preview and change version untouched") {
			uint64_t beforeVersion = 0;
			editor.Universe->Enter(first, [&](const ecs::Store &store) {
				beforeVersion = store.ChangeVersion();
			});
			core::ByteWriter bytes;
			REQUIRE(editor.Universe->Save(bytes));
			world::Universe candidate;
			core::ByteReader reader(bytes.Bytes());
			REQUIRE(candidate.Load(reader));
			std::string detail;
			REQUIRE(studio::ViewportCameraProbe::PrepareGizmoCandidate(editor, candidate, detail));
			candidate.Enter(candidate.Find(core::Name("gizmo-first")), [&](const ecs::Store &store) {
				REQUIRE(store.Alive(firstPart));
				CHECK(store.Get<scene::Transform>(firstPart)->Frame.Position.X == Catch::Approx(0.0f));
				CHECK(store.Get<scene::Bounds>(firstPart)->HalfExtent.X == Catch::Approx(initialHalfSize));
				CHECK(store.Get<scene::Pivot>(firstPart)->Offset.Position.X == Catch::Approx(0.0f));
			});
			CHECK(studio::ViewportCameraProbe::GizmoActive(editor));
			editor.Universe->Enter(first, [&](const ecs::Store &store) {
				CHECK(store.ChangeVersion() == beforeVersion);
				if (mode == 0) CHECK(store.Get<scene::Transform>(firstPart)->Frame.Position.X > 0.1f);
				if (mode == 1) CHECK(store.Get<scene::Bounds>(firstPart)->HalfExtent.X > initialHalfSize);
				if (mode == 3) CHECK(store.Get<scene::Pivot>(firstPart)->Offset.Position.X > 0.1f);
			});
			return;
		}
		SECTION("replacing a world cannot restore a drag into its replacement") {
			const bool release = GENERATE(true, false);
			if (release) {
				studio::ViewportCameraProbe::ReleaseGizmoWorld(editor, first);
				CHECK_FALSE(studio::ViewportCameraProbe::GizmoActive(editor));
			}
			REQUIRE(editor.Universe->Destroy(first) == world::WorldStatus::Ok);
			const auto replacement = editor.Universe->Create({.Name = core::Name("gizmo-replacement")});
			REQUIRE(replacement == first);
			ecs::Entity replacementPart;
			editor.Universe->Enter(replacement, [&](ecs::Store &store) {
				replacementPart = store.CreateInstance(scene::PartClass(), "Replacement");
				const core::CFrame position(core::Vector3{5.0f, 0.0f, 0.0f});
				const core::CFrame pivot(core::Vector3{3.0f, 0.0f, 0.0f});
				const core::Vector3 size{8.0f, 2.0f, 2.0f};
				REQUIRE(store.SetPropertyAuthored(
					replacementPart, core::Name("CFrame"), &position, sizeof(position)
				));
				REQUIRE(store.SetPropertyAuthored(
					replacementPart, core::Name("PivotOffset"), &pivot, sizeof(pivot)
				));
				REQUIRE(store.SetPropertyAuthored(replacementPart, core::Name("Size"), &size, sizeof(size)));
			});
			REQUIRE(replacementPart == firstPart);
			if (!release) frame({handle.x + 80.0f, handle.y}, true, false);
			frame({handle.x + 50.0f, handle.y}, false, true);
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoActive(editor));
			editor.Universe->Enter(replacement, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(replacementPart)->Frame.Position.X == Catch::Approx(5.0f));
				CHECK(store.Get<scene::Bounds>(replacementPart)->HalfExtent.X == Catch::Approx(4.0f));
				CHECK(store.Get<scene::Pivot>(replacementPart)->Offset.Position.X == Catch::Approx(3.0f));
			});
			return;
		}
		editor.Universe->Enter(first, [&](const ecs::Store &store) {
			CHECK(
				store.Get<scene::Transform>(firstPart)->Frame.Position.X ==
				Catch::Approx(0.0f).margin(0.0001f)
			);
			CHECK(
				store.Get<scene::Bounds>(firstPart)->HalfExtent.X ==
				Catch::Approx(initialHalfSize).margin(0.0001f)
			);
			CHECK(
				store.Get<scene::Pivot>(firstPart)->Offset.Position.X == Catch::Approx(0.0f).margin(0.0001f)
			);
		});
		CHECK_FALSE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
	}

	TEST_CASE(
		"factory swaps isolate composer and procedural actions", "[studio][viewports][factory-composer]"
	) {
		using namespace engine;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		REQUIRE(studio::ViewportCameraProbe::StartFactory(editor));
		auto &session = studio::ViewportCameraProbe::FactorySession(editor);
		world::DataFactoryWorldRequest create{
			.InstanceId = "composer-factory", .Seed = 41, .TickRate = 60.0, .OperationId = "create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == world::DataFactoryStatus::Ok);
		const auto hole = editor.Universe->Create({.Name = core::Name("composer-hole")});
		const auto original = editor.Universe->Create({.Name = core::Name("composer-original")});
		const auto other = editor.Universe->Create({.Name = core::Name("composer-other")});
		REQUIRE(editor.Universe->Destroy(hole) == world::WorldStatus::Ok);
		ecs::Entity first;
		ecs::Entity second;
		editor.Universe->Enter(original, [&](ecs::Store &store) {
			first = store.CreateInstance(scene::ImageGraphClass(), "original graph");
		});
		editor.Universe->Enter(other, [&](ecs::Store &store) {
			second = store.CreateInstance(scene::ImageGraphClass(), "other graph");
		});
		REQUIRE(first == second);
		studio::ViewportCameraProbe::SeedComposerAndProcedural(editor, original, first);
		auto reset = create;
		reset.OperationId = "reset";
		reset.ExpectedWorldEpoch = created.WorldEpoch;
		reset.ExpectedWorldVersion = created.WorldVersion;
		reset.ExpectedTick = created.Clock.Tick;
		SECTION("rejected replacement retains pending actions") {
			studio::ViewportCameraProbe::BlockProceduralRetirement(editor);
			reset.ExpectedWorldVersion++;
			CHECK(session.ResetWorld(reset).Status != world::DataFactoryStatus::Ok);
			CHECK(studio::ViewportCameraProbe::ComposerPending(editor));
			CHECK(studio::ViewportCameraProbe::ProceduralPending(editor));
		}
		SECTION("unrelated retirement retains pending actions") {
			reset.OperationId = "retire";
			REQUIRE(session.RetireWorld(reset).Status == world::DataFactoryStatus::Ok);
			CHECK(studio::ViewportCameraProbe::ComposerPending(editor));
			CHECK(studio::ViewportCameraProbe::ProceduralPending(editor));
		}
		SECTION("replacement preserves unrelated actions") {
			REQUIRE(session.ResetWorld(reset).Status == world::DataFactoryStatus::Ok);
			REQUIRE(editor.Universe->Find(core::Name("composer-original")) == original);
			REQUIRE(editor.Universe->Find(core::Name("composer-other")) == other);
			CHECK(studio::ViewportCameraProbe::ComposerPending(editor));
			CHECK(studio::ViewportCameraProbe::ProceduralPending(editor));
			studio::ViewportCameraProbe::ApplyGuiPending(editor);
			editor.Universe->Enter(other, [&](const ecs::Store &store) {
				REQUIRE(store.Alive(second));
				CHECK(store.Get<scene::ImageGraph>(second)->Inputs.empty());
				CHECK(store.Resource<script::ProceduralAuthority>() == nullptr);
			});
		}
		SECTION("replacement cancels actions for its old target") {
			const auto factory = editor.Universe->Find(core::Name("composer-factory"));
			REQUIRE(factory.IsValid());
			ecs::Entity graph;
			editor.Universe->Enter(factory, [&](ecs::Store &store) {
				graph = store.CreateInstance(scene::ImageGraphClass(), "factory graph");
			});
			studio::ViewportCameraProbe::SeedComposerAndProcedural(editor, factory, graph);
			REQUIRE(session.ResetWorld(reset).Status == world::DataFactoryStatus::Ok);
			CHECK_FALSE(studio::ViewportCameraProbe::ComposerInputPendingFor(editor, factory));
			CHECK_FALSE(studio::ViewportCameraProbe::ComposerApplyPendingFor(editor, factory));
			CHECK(studio::ViewportCameraProbe::ComposerInputPendingFor(editor, original));
			CHECK_FALSE(studio::ViewportCameraProbe::ProceduralPending(editor));
		}
		SECTION("retiring the target cancels pending actions") {
			const auto factory = editor.Universe->Find(core::Name("composer-factory"));
			REQUIRE(factory.IsValid());
			ecs::Entity graph;
			editor.Universe->Enter(factory, [&](ecs::Store &store) {
				graph = store.CreateInstance(scene::ImageGraphClass(), "factory graph");
			});
			studio::ViewportCameraProbe::SeedComposerAndProcedural(editor, factory, graph);
			reset.OperationId = "retire";
			REQUIRE(session.RetireWorld(reset).Status == world::DataFactoryStatus::Ok);
			CHECK_FALSE(studio::ViewportCameraProbe::ComposerInputPendingFor(editor, factory));
			CHECK_FALSE(studio::ViewportCameraProbe::ComposerApplyPendingFor(editor, factory));
			CHECK(studio::ViewportCameraProbe::ComposerInputPendingFor(editor, original));
			CHECK_FALSE(studio::ViewportCameraProbe::ProceduralPending(editor));
		}
	}

	TEST_CASE(
		"hidden procedural previews finish deferred retirement", "[studio][viewports][procedural-lifetime]"
	) {
		using namespace engine;
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("procedural-retire")});
		studio::ViewportCameraProbe::SeedComposerAndProcedural(editor, world, ecs::NULL_ENTITY);
		studio::ViewportCameraProbe::BlockProceduralRetirement(editor);
		studio::ViewportCameraProbe::ReleaseGizmoWorld(editor, world);
		REQUIRE(studio::ViewportCameraProbe::ProceduralReleaseWaiting(editor));
		studio::ViewportCameraProbe::TryDrawProcedural(editor, world);
		CHECK(studio::ViewportCameraProbe::ProceduralReleaseWaiting(editor));
		studio::ViewportCameraProbe::RetireOneProceduralTexture(editor);
		CHECK(studio::ViewportCameraProbe::ProceduralReleased(editor));
	}

	TEST_CASE("factory swaps cancel stale rename actions", "[studio][viewports][factory-rename]") {
		using namespace engine;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		REQUIRE(studio::ViewportCameraProbe::StartFactory(editor));
		auto &session = studio::ViewportCameraProbe::FactorySession(editor);
		world::DataFactoryWorldRequest create{
			.InstanceId = "factory", .Seed = 41, .TickRate = 60.0, .OperationId = "create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == world::DataFactoryStatus::Ok);
		const auto hole = editor.Universe->Create({.Name = core::Name("rename-hole")});
		const auto original = editor.Universe->Create({.Name = core::Name("rename-original")});
		const auto other = editor.Universe->Create({.Name = core::Name("rename-other")});
		REQUIRE(editor.Universe->Destroy(hole) == world::WorldStatus::Ok);
		ecs::Entity first;
		ecs::Entity second;
		editor.Universe->Enter(original, [&](ecs::Store &store) {
			first = store.CreateInstance(scene::PartClass(), "original part");
		});
		editor.Universe->Enter(other, [&](ecs::Store &store) {
			second = store.CreateInstance(scene::PartClass(), "other part");
		});
		REQUIRE(first == second);
		studio::ViewportCameraProbe::SeedRenames(editor, original, first);
		studio::ViewportCameraProbe::SeedDelete(editor, original, first);
		REQUIRE(studio::ViewportCameraProbe::RenamesActive(editor));
		auto reset = create;
		reset.OperationId = "reset";
		reset.ExpectedWorldEpoch = created.WorldEpoch;
		reset.ExpectedWorldVersion = created.WorldVersion;
		reset.ExpectedTick = created.Clock.Tick;
		SECTION("failed replacement retains pending edits") {
			reset.ExpectedWorldVersion++;
			CHECK(session.ResetWorld(reset).Status != world::DataFactoryStatus::Ok);
			CHECK(studio::ViewportCameraProbe::RenamesActive(editor));
			CHECK(studio::ViewportCameraProbe::DeletePending(editor));
		}
		SECTION("retiring an unrelated world retains pending edits") {
			reset.OperationId = "retire";
			REQUIRE(session.RetireWorld(reset).Status == world::DataFactoryStatus::Ok);
			CHECK(studio::ViewportCameraProbe::RenamesActive(editor));
			CHECK(studio::ViewportCameraProbe::DeletePending(editor));
		}
		SECTION("retiring the renamed world cancels its pending edits") {
			const auto factory = editor.Universe->Find(core::Name("factory"));
			REQUIRE(factory.IsValid());
			ecs::Entity factoryPart;
			editor.Universe->Enter(factory, [&](ecs::Store &store) {
				factoryPart = store.CreateInstance(scene::PartClass(), "factory part");
			});
			studio::ViewportCameraProbe::SeedRenames(editor, factory, factoryPart);
			reset.OperationId = "retire";
			REQUIRE(session.RetireWorld(reset).Status == world::DataFactoryStatus::Ok);
			CHECK_FALSE(studio::ViewportCameraProbe::RenamesActive(editor));
			CHECK(studio::ViewportCameraProbe::DeletePending(editor));
		}
		SECTION("successful replacement retains unrelated pending edits") {
			REQUIRE(session.ResetWorld(reset).Status == world::DataFactoryStatus::Ok);
			REQUIRE(editor.Universe->Find(core::Name("rename-original")) == original);
			REQUIRE(editor.Universe->Find(core::Name("rename-other")) == other);
			CHECK(studio::ViewportCameraProbe::RenamesActive(editor));
			CHECK(studio::ViewportCameraProbe::DeletePending(editor));
			editor.Universe->Enter(other, [&](const ecs::Store &store) {
				CHECK(store.InstanceNameOf(second) == core::Name("other part"));
			});
		}
		SECTION("resetting the edited world cancels its pending edits") {
			const auto factory = editor.Universe->Find(core::Name("factory"));
			REQUIRE(factory.IsValid());
			ecs::Entity factoryPart;
			editor.Universe->Enter(factory, [&](ecs::Store &store) {
				factoryPart = store.CreateInstance(scene::PartClass(), "factory part");
			});
			studio::ViewportCameraProbe::SeedRenames(editor, factory, factoryPart);
			studio::ViewportCameraProbe::SeedDelete(editor, factory, factoryPart);
			REQUIRE(session.ResetWorld(reset).Status == world::DataFactoryStatus::Ok);
			CHECK_FALSE(studio::ViewportCameraProbe::RenamesActive(editor));
			CHECK_FALSE(studio::ViewportCameraProbe::DeletePending(editor));
		}
	}

	TEST_CASE(
		"factory replacement closes only canceled world rename modal", "[studio][viewports][factory-rename]"
	) {
		using namespace engine;
		GuiContext context;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		REQUIRE(studio::ViewportCameraProbe::StartFactory(editor));
		auto &session = studio::ViewportCameraProbe::FactorySession(editor);
		world::DataFactoryWorldRequest create{
			.InstanceId = "factory-modal", .Seed = 41, .TickRate = 60.0, .OperationId = "create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == world::DataFactoryStatus::Ok);
		studio::ViewportCameraProbe::OpenWorldRename(
			editor, editor.Universe->Find(core::Name("factory-modal"))
		);
		const auto draw = [&] {
			ImGui::NewFrame();
			studio::ViewportCameraProbe::DrawDialogs(editor);
			const bool open = ImGui::IsPopupOpen("Rename Scene");
			ImGui::Render();
			return open;
		};
		REQUIRE(draw());
		auto reset = create;
		reset.OperationId = "reset";
		reset.ExpectedWorldEpoch = created.WorldEpoch;
		reset.ExpectedWorldVersion = created.WorldVersion;
		reset.ExpectedTick = created.Clock.Tick;
		SECTION("rejected reset keeps the modal open") {
			reset.ExpectedWorldVersion++;
			REQUIRE(session.ResetWorld(reset).Status != world::DataFactoryStatus::Ok);
			CHECK(draw());
		}
		SECTION("successful reset closes the modal") {
			REQUIRE(session.ResetWorld(reset).Status == world::DataFactoryStatus::Ok);
			CHECK_FALSE(draw());
			studio::ViewportCameraProbe::OpenWorldRename(
				editor, editor.Universe->Find(core::Name("factory-modal"))
			);
			CHECK(draw());
		}
	}

	TEST_CASE(
		"factory requests preserve gizmo previews correctly", "[studio][viewports][gizmo][gizmo-factory]"
	) {
		using namespace engine;
		GuiContext context;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		REQUIRE(studio::ViewportCameraProbe::StartFactory(editor));
		auto &session = studio::ViewportCameraProbe::FactorySession(editor);
		world::DataFactoryWorldRequest create{
			.InstanceId = "factory", .Seed = 41, .TickRate = 60.0, .OperationId = "create"
		};
		const auto created = session.CreateWorld(create);
		REQUIRE(created.Status == world::DataFactoryStatus::Ok);
		const auto removed = editor.Universe->Create({.Name = core::Name("gizmo-hole")});
		const auto other = editor.Universe->Create({.Name = core::Name("gizmo-other")});
		REQUIRE(editor.Universe->Destroy(removed) == world::WorldStatus::Ok);
		ecs::Entity part;
		editor.Universe->Enter(other, [&](ecs::Store &store) {
			part = store.CreateInstance(scene::PartClass(), "GizmoPart");
		});
		studio::ViewportCameraProbe::PrepareGizmo(editor, other, part, 0);

		studio::PanelProjection panel;
		panel.Eye = {0.0f, 0.0f, 10.0f};
		panel.ImageSize = {640.0f, 480.0f};
		panel.Matrix =
			glm::perspective(glm::radians(60.0f), 640.0f / 480.0f, 0.1f, 100.0f) *
			glm::lookAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		glm::vec2 handle;
		REQUIRE(panel.WorldToPanel({0.8f, 0.0f, 0.0f}, handle));
		const auto frame = [&](glm::vec2 point, bool down) {
			ImGuiIO &io = ImGui::GetIO();
			io.AddMousePosEvent(point.x, point.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({0.0f, 0.0f});
			ImGui::SetNextWindowSize({640.0f, 480.0f});
			ImGui::Begin("Factory gizmo", nullptr, ImGuiWindowFlags_NoDecoration);
			studio::ViewportCameraProbe::DrawGizmo(editor, panel);
			ImGui::End();
			ImGui::Render();
		};
		frame(handle, false);
		frame(handle, true);
		frame({handle.x + 50.0f, handle.y}, true);
		REQUIRE(studio::ViewportCameraProbe::GizmoActive(editor));
		uint64_t otherIdentity = 0;
		editor.Universe->Enter(other, [&](const ecs::Store &store) {
			otherIdentity = store.Identity();
			REQUIRE(store.Get<scene::Transform>(part)->Frame.Position.X > 0.1f);
		});

		SECTION("resetting a different world retains the gizmo preview") {
			auto reset = create;
			reset.OperationId = "reset";
			reset.ExpectedWorldEpoch = created.WorldEpoch;
			reset.ExpectedWorldVersion = created.WorldVersion;
			reset.ExpectedTick = created.Clock.Tick;
			REQUIRE(session.ResetWorld(reset).Status == world::DataFactoryStatus::Ok);
			const auto restored = editor.Universe->Find(core::Name("gizmo-other"));
			REQUIRE(restored.IsValid());
			CHECK(restored == other);
			editor.Universe->Enter(restored, [&](const ecs::Store &store) {
				CHECK(store.Identity() == otherIdentity);
				const auto restoredPart = store.FindFirstRoot("GizmoPart");
				REQUIRE(store.Alive(restoredPart));
				CHECK(store.Get<scene::Transform>(restoredPart)->Frame.Position.X > 0.1f);
			});
			CHECK(studio::ViewportCameraProbe::GizmoActive(editor));
			CHECK_FALSE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
		}
		SECTION("package transactions preserve gizmo state across success and failure") {
			const int scenario = GENERATE(0, 1, 2, 3, 4);
			const bool stale = scenario == 0;
			const bool runtimeFailure = scenario == 1;
			if (scenario == 2 || scenario == 3) {
				session.SetCandidatePrepare([scenario](world::Universe &, std::string &detail) {
					if (scenario == 3) throw std::runtime_error("candidate refused");
					detail = "candidate refused";
					return false;
				});
			}
			uint64_t changeVersion = 0;
			uint64_t transformVersion = 0;
			editor.Universe->Enter(other, [&](const ecs::Store &store) {
				changeVersion = store.ChangeVersion();
				transformVersion = store.ComponentChangeVersion<scene::Transform>();
			});
			engine::control::Surface surface("studio-test", "test");
			studio::ViewportCameraProbe::InstallFactoryTools(editor, surface);
			const auto tool =
				std::find_if(surface.Registered().begin(), surface.Registered().end(), [](const auto &entry) {
					return entry.Name == "run_script_package";
				});
			REQUIRE(tool != surface.Registered().end());
			const std::string source = runtimeFailure ? "error('x')" : "return";
			const std::string hash =
				assets::Hasher::Of(std::as_bytes(std::span(source.data(), source.size()))).ToHex();
			const std::string manifest =
				"{\"format\":\"atomic.data-script.v1\",\"entry\":\"package.luau\",\"source_hash\":\"" + hash +
				"\",\"assets\":[],\"parameters\":[],\"capabilities\":[],\"budget\":{\"source_bytes\":1024,"
				"\"asset_bytes\":0,\"assets\":0,\"parameters\":0},\"seed\":0}";
			const nlohmann::json request = {
				{"instance_id", "factory"},
				{"expected_tick", created.Clock.Tick},
				{"expected_world_epoch", created.WorldEpoch},
				{"expected_world_version", created.WorldVersion + (stale ? 1 : 0)},
				{"operation_id", "rejected"},
				{"language", "luau"},
				{"manifest", manifest},
				{"source_base64", runtimeFailure ? "ZXJyb3IoJ3gnKQ==" : "cmV0dXJu"},
				{"assets", nlohmann::json::array()}
			};
			std::string failure;
			const auto reply = tool->Call(request, failure);
			REQUIRE(failure.empty());
			if (scenario == 4) {
				REQUIRE(reply["terminal"] == "completed");
				const auto restored = editor.Universe->Find(core::Name("gizmo-other"));
				REQUIRE(restored.IsValid());
				CHECK(restored == other);
				editor.Universe->Enter(restored, [&](const ecs::Store &store) {
					CHECK(store.Identity() == otherIdentity);
					const auto restoredPart = store.FindFirstRoot("GizmoPart");
					REQUIRE(store.Alive(restoredPart));
					CHECK(store.Get<scene::Transform>(restoredPart)->Frame.Position.X > 0.1f);
				});
				CHECK(studio::ViewportCameraProbe::GizmoActive(editor));
				CHECK_FALSE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
				return;
			}
			REQUIRE(reply["terminal"] == "failed");
			if (scenario == 2) CHECK(reply["error"] == "candidate refused");
			if (scenario == 3) CHECK(reply["error"] == "candidate preparation threw");
			CHECK(studio::ViewportCameraProbe::GizmoActive(editor));
			editor.Universe->Enter(other, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X > 0.1f);
				CHECK(store.ChangeVersion() == changeVersion);
				CHECK(store.ComponentChangeVersion<scene::Transform>() == transformVersion);
			});
		}
		SECTION("candidate preparation failure leaves the live drag unchanged") {
			const bool throws = GENERATE(true, false);
			uint64_t version = 0;
			editor.Universe->Enter(other, [&](const ecs::Store &store) { version = store.ChangeVersion(); });
			session.SetCandidatePrepare([throws](world::Universe &, std::string &detail) {
				if (throws) throw std::runtime_error("candidate refused");
				detail = "candidate refused";
				return false;
			});
			auto reset = create;
			reset.OperationId = "failed-reset";
			reset.ExpectedWorldEpoch = created.WorldEpoch;
			reset.ExpectedWorldVersion = created.WorldVersion;
			reset.ExpectedTick = created.Clock.Tick;
			CHECK(session.ResetWorld(reset).Status == world::DataFactoryStatus::RestoreIncomplete);
			CHECK(studio::ViewportCameraProbe::GizmoActive(editor));
			editor.Universe->Enter(other, [&](const ecs::Store &store) {
				CHECK(store.Get<scene::Transform>(part)->Frame.Position.X > 0.1f);
				CHECK(store.ChangeVersion() == version);
			});
		}
	}

	TEST_CASE("returning a gizmo to its grab point restores the part", "[studio][viewports][gizmo]") {
		using namespace engine;
		const int mode = GENERATE(0, 1, 2, 3, 4, 5);
		GuiContext context;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("gizmo-return")});
		ecs::Entity part;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			part = store.CreateInstance(scene::PartClass(), "Part");
			const core::CFrame pivot;
			REQUIRE(store.SetPropertyAuthored(part, core::Name("PivotOffset"), &pivot, sizeof(pivot)));
		});
		studio::ViewportCameraProbe::PrepareGizmo(editor, world, part, mode);

		studio::PanelProjection panel;
		panel.Eye = {0.0f, 0.0f, 10.0f};
		panel.ImageSize = {640.0f, 480.0f};
		panel.Matrix =
			glm::perspective(glm::radians(60.0f), 640.0f / 480.0f, 0.1f, 100.0f) *
			glm::lookAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		glm::vec2 handle;
		const bool rotate = mode == 2 || mode == 4;
		const bool scale = mode == 1 || mode == 5;
		const bool pivot = mode == 3 || mode == 4;
		REQUIRE(panel.WorldToPanel({rotate ? 1.2f : 0.8f, 0.0f, 0.0f}, handle));
		glm::vec2 turn;
		REQUIRE(panel.WorldToPanel({0.0f, 1.2f, 0.0f}, turn));
		const auto frame = [&](glm::vec2 point, bool down, const studio::PanelProjection &projection) {
			ImGuiIO &io = ImGui::GetIO();
			io.AddMousePosEvent(point.x, point.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({0.0f, 0.0f});
			ImGui::SetNextWindowSize({640.0f, 480.0f});
			ImGui::Begin("Gizmo viewport", nullptr, ImGuiWindowFlags_NoDecoration);
			studio::ViewportCameraProbe::DrawGizmo(editor, projection);
			ImGui::End();
			ImGui::Render();
		};
		const auto position = [&] {
			float x = 0.0f;
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				x = store.Get<scene::Transform>(part)->Frame.Position.X;
			});
			return x;
		};
		const auto halfSize = [&] {
			float x = 0.0f;
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				x = store.Get<scene::Bounds>(part)->HalfExtent.X;
			});
			return x;
		};
		const float beforeHalfSize = halfSize();
		const auto rotationZ = [&] {
			float z = 0.0f;
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				z = store.Get<scene::Transform>(part)->Frame.QuaternionZ;
			});
			return z;
		};
		const auto pivotFrame = [&] {
			core::CFrame value;
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				value = store.Get<scene::Pivot>(part)->Offset;
			});
			return value;
		};

		frame(handle, false, panel);
		frame(handle, true, panel);
		REQUIRE(studio::ViewportCameraProbe::GizmoActive(editor));
		frame(rotate ? turn : glm::vec2(handle.x + 50.0f, handle.y), true, panel);
		if (scale) {
			REQUIRE(halfSize() > beforeHalfSize);
		} else if (mode == 0) {
			REQUIRE(position() > 0.1f);
		} else if (mode == 2) {
			REQUIRE(std::abs(rotationZ()) > 0.1f);
		} else if (mode == 3) {
			REQUIRE(pivotFrame().Position.X > 0.1f);
		} else {
			REQUIRE(std::abs(pivotFrame().QuaternionZ) > 0.1f);
		}
		const float movedPosition = position();
		const float movedHalfSize = halfSize();
		const float movedRotation = rotationZ();
		const core::CFrame movedPivot = pivotFrame();
		studio::PanelProjection unresolved = panel;
		unresolved.Eye = {10.0f, 0.0f, 0.0f};
		unresolved.Matrix =
			glm::perspective(glm::radians(60.0f), 640.0f / 480.0f, 0.1f, 100.0f) *
			glm::lookAt(glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		frame({320.0f, 240.0f}, true, unresolved);
		CHECK(position() == Catch::Approx(movedPosition));
		CHECK(halfSize() == Catch::Approx(movedHalfSize));
		CHECK(rotationZ() == Catch::Approx(movedRotation));
		CHECK(pivotFrame().Position.X == Catch::Approx(movedPivot.Position.X));
		CHECK(pivotFrame().QuaternionZ == Catch::Approx(movedPivot.QuaternionZ));
		frame(handle, true, panel);
		CHECK(position() == Catch::Approx(0.0f).margin(0.0001f));
		CHECK(halfSize() == Catch::Approx(beforeHalfSize).margin(0.0001f));
		CHECK(rotationZ() == Catch::Approx(0.0f).margin(0.0001f));
		if (pivot) {
			CHECK(pivotFrame().Position.X == Catch::Approx(0.0f).margin(0.0001f));
			CHECK(pivotFrame().QuaternionZ == Catch::Approx(0.0f).margin(0.0001f));
		}
		frame(handle, false, panel);
		CHECK_FALSE(studio::ViewportCameraProbe::GizmoCanUndo(editor));
		CHECK_FALSE(studio::ViewportCameraProbe::Modified(editor));
	}

	TEST_CASE("losing window focus releases viewport keyboard ownership", "[studio][viewports][input]") {
		GuiContext context;
		studio::Editor editor;
		ImGui::NewFrame();
		ImGui::SetNextWindowFocus();
		ImGui::Begin(studio::ViewportCameraProbe::Window(editor));
		ImGui::End();
		studio::ViewportCameraProbe::ResolveFocus(editor);
		REQUIRE(studio::ViewportCameraProbe::HasViewportFocus(editor));

		ImGui::SetWindowFocus(nullptr);
		studio::ViewportCameraProbe::ResolveFocus(editor);
		CHECK_FALSE(studio::ViewportCameraProbe::HasViewportFocus(editor));
		CHECK(studio::Keybinds::CurrentScope() == studio::Scope::Global);
		ImGui::Render();
	}

	TEST_CASE("non viewport panels do not own viewport shortcuts", "[studio][viewports][input]") {
		GuiContext context;
		studio::Editor editor;
		const auto previousScope = studio::Keybinds::CurrentScope();
		std::vector<studio::Chord> previousBindings;
		for (const auto &binding : studio::Keybinds::All())
			previousBindings.push_back(binding.Keys);
		studio::Keybinds::Set(studio::Action::ShowHeap, studio::Chord{ImGuiKey_F21});
		studio::Keybinds::Set(studio::Action::Undo, studio::Chord{ImGuiKey_F22});
		studio::Keybinds::Set(studio::Action::ToolMove, studio::Chord{ImGuiKey_F23});
		studio::ViewportCameraProbe::AddScriptWindow(editor);

		const auto focus = [&](const char *title) {
			ImGui::SetNextWindowFocus();
			ImGui::Begin(title);
			ImGui::End();
			studio::ViewportCameraProbe::ResolveFocus(editor);
		};
		ImGuiIO &io = ImGui::GetIO();
		io.ConfigInputTrickleEventQueue = false;
		io.AddKeyEvent(ImGuiKey_F21, true);
		io.AddKeyEvent(ImGuiKey_F22, true);
		io.AddKeyEvent(ImGuiKey_F23, true);
		ImGui::NewFrame();
		focus(studio::ViewportCameraProbe::Window(editor));
		CHECK(studio::ViewportCameraProbe::HasViewportFocus(editor));
		CHECK(studio::Keybinds::CurrentScope() == studio::Scope::Viewport);
		CHECK(studio::Keybinds::Fired(studio::Action::ShowHeap));
		CHECK(studio::Keybinds::Fired(studio::Action::Undo));
		CHECK(studio::Keybinds::Fired(studio::Action::ToolMove));

		focus("Properties");
		CHECK_FALSE(studio::ViewportCameraProbe::HasViewportFocus(editor));
		CHECK(studio::Keybinds::CurrentScope() == studio::Scope::Editor);
		CHECK(studio::Keybinds::Fired(studio::Action::ShowHeap));
		CHECK(studio::Keybinds::Fired(studio::Action::Undo));
		CHECK_FALSE(studio::Keybinds::Fired(studio::Action::ToolMove));

		focus("Script###7-42");
		CHECK_FALSE(studio::ViewportCameraProbe::HasViewportFocus(editor));
		CHECK(studio::Keybinds::CurrentScope() == studio::Scope::Script);
		CHECK(studio::Keybinds::Fired(studio::Action::ShowHeap));
		CHECK_FALSE(studio::Keybinds::Fired(studio::Action::Undo));
		CHECK_FALSE(studio::Keybinds::Fired(studio::Action::ToolMove));
		ImGui::Render();
		auto bindings = studio::Keybinds::All();
		for (size_t i = 0; i < bindings.size(); ++i)
			bindings[i].Keys = previousBindings[i];
		studio::Keybinds::SetScope(previousScope);
	}

	TEST_CASE(
		"script focus during a frame releases viewport shortcut ownership", "[studio][viewports][input]"
	) {
		GuiContext context;
		ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		studio::Editor editor;
		const auto previousScope = studio::Keybinds::CurrentScope();
		studio::ViewportCameraProbe::PrepareFullFrame(editor);

		ImGui::NewFrame();
		ImGui::SetNextWindowFocus();
		ImGui::Begin(studio::ViewportCameraProbe::Window(editor));
		ImGui::End();
		studio::ViewportCameraProbe::ResolveFocus(editor);
		REQUIRE(studio::ViewportCameraProbe::HasViewportFocus(editor));
		REQUIRE(studio::Keybinds::CurrentScope() == studio::Scope::Viewport);
		studio::ViewportCameraProbe::DrawInterface(editor);
		CHECK(ImGui::FindWindowByName("###7-42") == ImGui::GetCurrentContext()->NavWindow);
		CHECK_FALSE(studio::ViewportCameraProbe::HasViewportFocus(editor));
		CHECK(studio::Keybinds::CurrentScope() == studio::Scope::Script);
		ImGui::Render();
		studio::Keybinds::SetScope(previousScope);
	}

	TEST_CASE(
		"script focus prevents viewport textbox input in the same frame", "[studio][viewports][input]"
	) {
		GuiContext context;
		ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		engine::scene::RegisterSceneClasses();
		engine::gui::RegisterGuiClasses();
		studio::Editor editor;
		const auto previousScope = studio::Keybinds::CurrentScope();
		studio::ViewportCameraProbe::PrepareFullFrame(editor);
		const auto box = studio::ViewportCameraProbe::AddFocusedTextBox(editor);
		studio::ViewportCameraProbe::ShowScriptOnNextFrame(editor, false);
		for (int frame = 0; frame < 3; ++frame) {
			ImGui::NewFrame();
			studio::ViewportCameraProbe::DrawInterface(editor);
			ImGui::Render();
		}
		REQUIRE(studio::ViewportCameraProbe::ViewportCompiled(editor, box));
		studio::ViewportCameraProbe::ShowScriptOnNextFrame(editor, true);

		ImGui::GetIO().AddInputCharactersUTF8("x");
		ImGui::NewFrame();
		ImGui::SetWindowFocus(studio::ViewportCameraProbe::Window(editor));
		studio::ViewportCameraProbe::ResolveFocus(editor);
		REQUIRE(studio::ViewportCameraProbe::HasViewportFocus(editor));
		studio::ViewportCameraProbe::DrawInterface(editor);
		REQUIRE(studio::ViewportCameraProbe::ViewportCompiled(editor, box));
		REQUIRE(ImGui::FindWindowByName("###7-42") == ImGui::GetCurrentContext()->NavWindow);
		CHECK(studio::ViewportCameraProbe::TextBoxText(editor, box).empty());
		ImGui::Render();
		studio::Keybinds::SetScope(previousScope);
	}

	TEST_CASE(
		"a panel stays as it was left through other scenes, Play and Stop", "[studio][viewports][layout]"
	) {
		using Probe = studio::ViewportCameraProbe;
		using Panels = std::vector<std::string>;
		GuiContext context;
		ImGuiIO &io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.DisplaySize = ImVec2(1280.0f, 720.0f);
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		auto scenes = Probe::PrepareTwoScenes(editor);
		const auto settle = [&] {
			for (int count = 0; count < 6; ++count) {
				ImGui::NewFrame();
				Probe::DrawInterface(editor);
				ImGui::Render();
			}
		};
		const auto play = [&](size_t scene) {
			Probe::SetRunMode(editor, scenes[scene], studio::RunMode::Play);
			REQUIRE(Probe::ModeOf(editor, scenes[scene]) == studio::RunMode::Play);
			settle();
		};
		const auto stop = [&](size_t scene) {
			const auto name = editor.Universe->NameOf(scenes[scene]);
			Probe::SetRunMode(editor, scenes[scene], studio::RunMode::Edit);
			scenes[scene] = editor.Universe->Find(name);
			settle();
		};
		const auto show = [&](size_t scene) {
			Probe::Activate(editor, scenes[scene]);
			settle();
			REQUIRE(editor.Active == scenes[scene]);
		};
		settle();
		REQUIRE(Probe::OpenPanels(editor) == Panels{"viewport", "frameGraph"});

		// Closed while the second scene plays, it is closed in the first one too.
		show(1);
		play(1);
		Probe::FrameGraphOpen(editor) = false;
		settle();
		show(0);
		CHECK(Probe::OpenPanels(editor) == Panels{"viewport"});
		stop(1);
		CHECK(Probe::OpenPanels(editor) == Panels{"viewport"});
		show(1);
		CHECK(Probe::OpenPanels(editor) == Panels{"viewport"});

		// Stop takes the client's panel away. With the main one closed that was the
		// only view, and a tool would grow over the whole window.
		Probe::FrameGraphOpen(editor) = true;
		play(1);
		Probe::MainViewportOpen(editor) = false;
		settle();
		CHECK(Probe::OpenPanels(editor) == Panels{"frameGraph"});
		stop(1);
		CHECK(Probe::OpenPanels(editor) == Panels{"viewport", "frameGraph"});
	}

	// `--demo` with `--run play` starts here, before there is a layout.
	TEST_CASE("clients of a first layout share the centre with the server", "[studio][viewports][layout]") {
		using Probe = studio::ViewportCameraProbe;
		GuiContext context;
		ImGuiIO &io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.DisplaySize = ImVec2(1280.0f, 720.0f);
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		const Probe::SideBySide worlds = Probe::PrepareSideBySide(editor);
		Probe::PlayAnother(editor, worlds.First);
		for (int settle = 0; settle < 8; ++settle) {
			ImGui::NewFrame();
			Probe::DrawInterface(editor);
			ImGui::Render();
		}

		const auto width = [&editor](size_t index) {
			const ImGuiWindow *window = ImGui::FindWindowByName(Probe::Identity(editor, index));
			REQUIRE(window != nullptr);
			return window->Size.x;
		};
		// The servers are tabs of one panel.
		const float all = width(0) + width(1) + width(3);
		CAPTURE(width(0), width(1), width(2), width(3));
		CHECK(width(1) == Catch::Approx(all / 2.0f).margin(4.0f));
		CHECK(width(0) == Catch::Approx(all / 4.0f).margin(4.0f));
		CHECK(width(3) == Catch::Approx(all / 4.0f).margin(4.0f));
	}

	TEST_CASE("more clients are tabs of the first one's panel", "[studio][viewports][layout]") {
		using Probe = studio::ViewportCameraProbe;
		GuiContext context;
		ImGuiIO &io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.DisplaySize = ImVec2(1280.0f, 720.0f);
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		const auto previousScope = studio::Keybinds::CurrentScope();
		const Probe::SideBySide worlds = Probe::PrepareSideBySide(editor);
		Probe::OpenLeftTools(editor);
		const auto settle = [&] {
			for (int count = 0; count < 10; ++count) {
				ImGui::NewFrame();
				Probe::DrawInterface(editor);
				ImGui::Render();
			}
		};
		const auto window = [](const char *name) {
			const ImGuiWindow *found = ImGui::FindWindowByName(name);
			REQUIRE(found != nullptr);
			return found;
		};
		const auto width = [&](size_t index) {
			const ImGuiDockNode *node =
				ImGui::DockBuilderGetNode(window(Probe::Identity(editor, index))->DockId);
			REQUIRE(node != nullptr);
			return node->Size.x;
		};
		settle();

		// The tool a person reads is in front of one that shares its dock.
		REQUIRE(window("Worlds")->DockId == window("Live Instances")->DockId);
		ImGui::SetWindowFocus("Worlds");
		settle();
		REQUIRE(window("Worlds")->DockTabIsVisible);
		REQUIRE_FALSE(window("Live Instances")->DockTabIsVisible);
		const float client = width(1);
		REQUIRE(client == Catch::Approx(width(0)).margin(4.0f));

		Probe::JoinSecondPanel(editor, worlds.Second);
		// One of them was last left in the tools' dock.
		ImGui::DockBuilderDockWindow(Probe::Identity(editor, 2), window("Worlds")->DockId);
		Probe::AwaitPlayed(editor, worlds.Second);
		settle();
		const ImGuiID shared = window(Probe::Identity(editor, 1))->DockId;
		CHECK(window(Probe::Identity(editor, 2))->DockId == shared);
		CHECK(window(Probe::Identity(editor, 3))->DockId == shared);
		CHECK(width(1) == client);
		CHECK(width(0) == Catch::Approx(client).margin(4.0f));

		// The first client is the one played, and the tool is still in front.
		CHECK_FALSE(Probe::AwaitsPlayed(editor));
		CHECK(window(Probe::Identity(editor, 1))->DockTabIsVisible);
		CHECK(Probe::Focused(editor) == 1);
		CHECK(window("Worlds")->DockTabIsVisible);
		CHECK_FALSE(window("Live Instances")->DockTabIsVisible);
		studio::Keybinds::SetScope(previousScope);
	}

	TEST_CASE(
		"a camera drag in another viewport does not move the inspectors", "[studio][viewports][input]"
	) {
		using Probe = studio::ViewportCameraProbe;
		GuiContext context;
		ImGuiIO &io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.ConfigInputTrickleEventQueue = false;
		io.DisplaySize = ImVec2(1280.0f, 720.0f);
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		const auto previousScope = studio::Keybinds::CurrentScope();
		const Probe::SideBySide worlds = Probe::PrepareSideBySide(editor);

		// Another panel, when a case wants one.
		std::function<void()> beside;
		const auto frame = [&] {
			ImGui::NewFrame();
			Probe::DrawInterface(editor);
			if (beside) beside();
			ImGui::Render();
		};
		// How far each panel's camera goes while W is held.
		const auto fly = [&] {
			const std::array before{Probe::PoseOf(editor, 0).Position, Probe::PoseOf(editor, 1).Position};
			io.AddKeyEvent(ImGuiKey_W, true);
			for (int held = 0; held < 4; ++held)
				frame();
			io.AddKeyEvent(ImGuiKey_W, false);
			frame();
			return std::array{
				(Probe::PoseOf(editor, 0).Position - before[0]).Magnitude(),
				(Probe::PoseOf(editor, 1).Position - before[1]).Magnitude()
			};
		};
		const auto press = [&](ImGuiMouseButton button, ImVec2 at) {
			io.AddMousePosEvent(at.x, at.y);
			frame();
			io.AddMouseButtonEvent(button, true);
			frame();
			io.AddMouseButtonEvent(button, false);
			frame();
		};
		for (int settle = 0; settle < 4; ++settle)
			frame();

		const auto centre = [&](size_t index) {
			const ImGuiWindow *window = ImGui::FindWindowByName(Probe::Identity(editor, index));
			REQUIRE(window != nullptr);
			return window->InnerRect.GetCenter();
		};
		const ImVec2 first = centre(0);
		const ImVec2 second = centre(1);
		REQUIRE(std::abs(first.x - second.x) > 100.0f);

		// A left click puts the inspectors on the first panel and a part in it
		// is selected there.
		io.AddMousePosEvent(first.x, first.y);
		frame();
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
		frame();
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
		frame();
		REQUIRE(Probe::Focused(editor) == 0);
		Probe::Select(editor, worlds.First, worlds.Part);
		REQUIRE(Probe::SelectionWorld(editor) == worlds.First);

		// Hover, then a right-drag and a middle-drag over the second panel.
		const float yaw = Probe::SecondYaw(editor);
		for (const ImGuiMouseButton button : {ImGuiMouseButton_Right, ImGuiMouseButton_Middle}) {
			for (int step = 0; step <= 8; ++step) {
				io.AddMousePosEvent(
					first.x + (second.x - first.x) * static_cast<float>(step) / 8.0f, first.y
				);
				frame();
			}
			io.AddMouseButtonEvent(button, true);
			frame();
			io.AddMousePosEvent(second.x + 40.0f, second.y + 10.0f);
			frame();
			io.AddMouseButtonEvent(button, false);
			frame();
			io.AddMousePosEvent(second.x, second.y);
			frame();

			// Let go, the keys fly the panel that was pressed, wherever the pointer is.
			INFO("button " << button);
			io.AddMousePosEvent(first.x, first.y);
			frame();
			const auto [stood, flew] = fly();
			CHECK(stood == 0.0f);
			CHECK(flew > 0.1f);
			CHECK(studio::Keybinds::CurrentScope() == studio::Scope::Viewport);
		}

		// The drag turned the second panel's camera and left the inspectors,
		// their world and the selection on the first.
		CHECK(Probe::SecondYaw(editor) != yaw);
		CHECK(Probe::Focused(editor) == 0);
		CHECK(Probe::SelectionWorld(editor) == worlds.First);
		CHECK(Probe::Selection(editor) == std::vector<engine::ecs::Entity>{worlds.Part});

		// The keys leave with the keyboard, and a press brings them out of a text field to
		// either panel, whose inspectors stay on the first.
		std::array<char, 16> text{};
		bool takeFocus = true;
		beside = [&] {
			ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
			ImGui::SetNextWindowSize(ImVec2(80.0f, 40.0f));
			ImGui::Begin("Beside", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking);
			if (std::exchange(takeFocus, false)) ImGui::SetKeyboardFocusHere();
			ImGui::InputText("##text", text.data(), text.size());
			ImGui::End();
		};
		for (const size_t panel : {size_t{1}, size_t{0}}) {
			INFO("panel " << panel);
			takeFocus = true;
			for (int settle = 0; settle < 4; ++settle)
				frame();
			REQUIRE(io.WantTextInput);
			REQUIRE_FALSE(Probe::HasViewportFocus(editor));
			CHECK(fly() == std::array{0.0f, 0.0f});
			press(ImGuiMouseButton_Right, panel == 0 ? first : second);
			const std::array flown = fly();
			CHECK(flown[panel] > 0.1f);
			CHECK(flown[1 - panel] == 0.0f);
			CHECK(Probe::Focused(editor) == 0);
			CHECK(Probe::HasViewportFocus(editor) == (panel == 0));
			CHECK(Probe::Selection(editor) == std::vector<engine::ecs::Entity>{worlds.Part});
		}
		beside = {};
		frame();

		// A click on the tab of the panel that is flown chooses it.
		press(ImGuiMouseButton_Right, second);
		REQUIRE(Probe::Focused(editor) == 0);
		press(
			ImGuiMouseButton_Left,
			ImGui::FindWindowByName(Probe::Identity(editor, 1))->DC.DockTabItemRect.GetCenter()
		);
		CHECK(Probe::Focused(editor) == 1);
		press(ImGuiMouseButton_Left, first);
		REQUIRE(Probe::Focused(editor) == 0);
		press(ImGuiMouseButton_Right, second);

		// A left click is still how the second panel is chosen.
		press(ImGuiMouseButton_Left, second);
		CHECK(Probe::Focused(editor) == 1);
		CHECK(Probe::SelectionWorld(editor) == worlds.Second);

		// Play gives the keyboard to the panel of the client it started, once, and
		// a person may take it elsewhere after that.
		Probe::AwaitPlayed(editor, worlds.First);
		for (int settle = 0; settle < 3; ++settle)
			frame();
		CHECK(Probe::Focused(editor) == 0);
		CHECK(Probe::HasViewportFocus(editor));
		CHECK_FALSE(Probe::AwaitsPlayed(editor));

		// A hilly ground whose box holds the eye and the air in front of it: a floor and
		// one far peak. What is clicked is what is seen, and at the sky that is nothing.
		engine::ecs::Entity ground;
		editor.Universe->Enter(worlds.First, [&](engine::ecs::Store &store) {
			using namespace engine;
			const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
			scene::EditableMeshGeometry geometry;
			geometry.Positions = {
				{-100.0f, 0.0f, -100.0f},
				{-100.0f, 0.0f, 100.0f},
				{100.0f, 0.0f, 100.0f},
				{100.0f, 0.0f, -100.0f},
				{100.0f, 60.0f, 100.0f},
			};
			geometry.Normals.assign(5, core::Vector3::YAxis);
			geometry.UVs.assign(5, core::Vector2{});
			geometry.Colours.assign(5, core::Color3(1, 1, 1));
			geometry.Alphas.assign(5, 0.0f);
			geometry.Indices = {0, 1, 2, 0, 2, 3, 1, 4, 2};
			REQUIRE(scene::ReplaceEditableMesh(store, mesh, geometry) == scene::EditableMeshCommit::Applied);
			ground = store.CreateInstance(scene::PartClass(), "Ground");
			store.Set(ground, scene::Transform{core::CFrame(core::Vector3{0.0f, 30.0f, 0.0f})});
			store.Set(ground, scene::Bounds{{100.0f, 30.0f, 100.0f}});
			store.GetMutable<scene::Visual>(ground)->Mesh = scene::EditableMeshContentName(store, mesh);
			store.Set(worlds.Part, scene::Transform{core::CFrame(core::Vector3{0.0f, 30.0f, 0.0f})});
			store.Set(worlds.Part, scene::Bounds{{3.0f, 3.0f, 3.0f}});
		});
		Probe::PrepareTypingCamera(editor, worlds.First, worlds.Part);
		frame();
		const studio::PanelProjection seen = Probe::Projection(editor, 0);
		const auto along = [&](float down) {
			return ImVec2(
				seen.ImageMin.x + seen.ImageSize.x * 0.5f, seen.ImageMin.y + seen.ImageSize.y * down
			);
		};
		const auto selected = [&] { return Probe::Selection(editor); };
		using Chosen = std::vector<engine::ecs::Entity>;
		press(ImGuiMouseButton_Left, along(0.1f));
		CHECK(selected() == Chosen{});
		press(ImGuiMouseButton_Left, along(0.5f));
		CHECK(selected() == Chosen{worlds.Part});
		press(ImGuiMouseButton_Left, along(0.9f));
		CHECK(selected() == Chosen{ground});
		press(ImGuiMouseButton_Left, along(0.1f));
		CHECK(selected() == Chosen{});
		studio::Keybinds::SetScope(previousScope);
	}

	// Real clicks through whole interface frames, in each kind of view a panel can show.
	TEST_CASE(
		"a panel's view buttons act in every view, and a greyed one says why", "[studio][viewports][input]"
	) {
		using namespace engine;
		using Probe = studio::ViewportCameraProbe;
		using Button = Probe::ViewButton;
		GuiContext context;
		ImGuiIO &io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.ConfigInputTrickleEventQueue = false;
		io.DisplaySize = ImVec2(1600.0f, 900.0f);
		scene::RegisterSceneClasses();
		studio::Editor editor;
		const auto previousScope = studio::Keybinds::CurrentScope();
		Probe::SideBySide worlds = Probe::PrepareSideBySide(editor);
		for (const WorldId world : {worlds.First, worlds.Second})
			editor.Universe->Enter(world, [](ecs::Store &store) { scene::InstallServices(store); });

		// What covers the picture while a frame is drawn, when a case wants something there.
		std::function<void()> front;
		const auto frame = [&] {
			ImGui::NewFrame();
			Probe::DrawInterface(editor);
			if (front) front();
			ImGui::Render();
		};
		const auto settle = [&] {
			for (int count = 0; count < 8; ++count)
				frame();
		};
		const auto click = [&](ImVec2 at) {
			io.AddMousePosEvent(at.x, at.y);
			frame();
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			frame();
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			frame();
		};
		const auto lens = [&](size_t panel) { return Probe::Projection(editor, panel).Lens; };
		const auto pictureOf = [&](size_t panel) {
			const studio::PanelProjection seen = Probe::Projection(editor, panel);
			return ImVec2(
				seen.ImageMin.x + seen.ImageSize.x * 0.3f, seen.ImageMin.y + seen.ImageSize.y * 0.7f
			);
		};
		const auto middle = [&](size_t panel) {
			const studio::PanelProjection seen = Probe::Projection(editor, panel);
			return seen.ImageMin + seen.ImageSize * 0.5f;
		};
		// Whether two corners of the picture look the same way.
		const auto parallel = [&](size_t panel) {
			const studio::PanelProjection seen = Probe::Projection(editor, panel);
			const core::Ray left = seen.PanelToRay(seen.ImageMin + seen.ImageSize * 0.1f);
			const core::Ray right = seen.PanelToRay(seen.ImageMin + seen.ImageSize * 0.9f);
			return left.Direction.Dot(right.Direction) > 0.99999f;
		};

		const auto checkButtons = [&](size_t panel) {
			REQUIRE(lens(panel).Projection == scene::CameraProjection::Perspective);
			CHECK_FALSE(parallel(panel));
			click(Probe::MiddleOf(editor, Button::Flat, panel));
			CHECK(lens(panel).Projection == scene::CameraProjection::Orthographic);
			CHECK(parallel(panel));
			for (size_t other = 0; other <= editor.Extras.size(); other++)
				if (other != panel) CHECK_FALSE(Probe::Flatness(editor, other).Flat);

			// The wheel zooms it, and the middle of the picture stays where it was.
			const float before = lens(panel).OrthographicSize;
			const core::Ray aim = Probe::Projection(editor, panel).PanelToRay(middle(panel));
			const ImVec2 over = pictureOf(panel);
			io.AddMousePosEvent(over.x, over.y);
			frame();
			io.AddMouseWheelEvent(0.0f, 2.0f);
			frame();
			CHECK(lens(panel).OrthographicSize == Catch::Approx(before * 0.88f * 0.88f).epsilon(1e-3));
			const core::Ray after = Probe::Projection(editor, panel).PanelToRay(middle(panel));
			CHECK((after.Origin - aim.Origin).Magnitude() < 0.05f);

			click(Probe::MiddleOf(editor, Button::Flat, panel));
			CHECK(lens(panel).Projection == scene::CameraProjection::Perspective);

			click(Probe::MiddleOf(editor, Button::Wireframe, panel));
			CHECK(Probe::Render(editor).Wireframe());
			click(Probe::MiddleOf(editor, Button::Wireframe, panel));
			CHECK_FALSE(Probe::Render(editor).Wireframe());
		};
		// The side of the gizmo the Y axis is on for a level or a tilted camera.
		const auto upAxis = [&](size_t panel) {
			const studio::ViewportDirectionControls controls = Probe::ViewControls(editor, panel);
			return ImVec2(controls.CentreX, controls.CentreY - controls.Radius);
		};
		const auto rows = [&](std::string_view label) {
			for (const studio::TopbarItem &row : editor.TopbarItems("View"))
				if (row.Label == label) return std::pair{row.Enabled, std::string(row.Hint)};
			FAIL("no such row");
			return std::pair{false, std::string{}};
		};
		const std::array turning{"Top View", "Isometric View", "Lock Camera Direction"};

		settle();
		{
			INFO("an edited scene, and another one in a second panel");
			click(pictureOf(0));
			Probe::Select(editor, worlds.First, worlds.Part);
			checkButtons(0);
			// None of those clicks was one on the world.
			CHECK(Probe::Selection(editor) == std::vector<ecs::Entity>{worlds.Part});
			checkButtons(1);
			for (const char *label : turning)
				CHECK(rows(label).first);
			CHECK(rows("Ground Grid").first);

			for (const size_t panel : {size_t{0}, size_t{1}}) {
				click(upAxis(panel));
				CHECK(std::abs(Probe::PoseOf(editor, panel).LookVector().Y) > 0.99f);
				Probe::Projection(editor, panel);
			}
		}
		{
			INFO("a window in front of the buttons takes the click");
			const ImVec2 at = Probe::MiddleOf(editor, Button::Flat, 0);
			front = [&] {
				ImGui::SetNextWindowPos(ImVec2(at.x - 60.0f, at.y - 60.0f));
				ImGui::SetNextWindowSize(ImVec2(120.0f, 120.0f));
				ImGui::Begin(
					"In front", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking
				);
				ImGui::End();
			};
			settle();
			click(at);
			CHECK_FALSE(Probe::Flatness(editor).Flat);
			front = {};
			settle();
		}
		{
			INFO("a scene that runs");
			Probe::SetRunMode(editor, worlds.First, studio::RunMode::Server);
			REQUIRE(Probe::ModeOf(editor, worlds.First) == studio::RunMode::Server);
			settle();
			checkButtons(0);
			click(pictureOf(0));
			CHECK(rows("Top View").first);
			Probe::SetRunMode(editor, worlds.First, studio::RunMode::Edit);
			settle();
			worlds.First = editor.Universe->Find(core::Name("first"));
		}

		Probe::SetRunMode(editor, worlds.First, studio::RunMode::Play);
		REQUIRE(Probe::ModeOf(editor, worlds.First) == studio::RunMode::Play);
		settle();
		{
			INFO("the server's view of a played scene");
			const size_t server = Probe::PanelOf(editor, worlds.First);
			REQUIRE(server <= editor.Extras.size());
			checkButtons(server);
			click(pictureOf(server));
			CHECK(rows("Top View").first);
		}
		{
			INFO("the player's view");
			const WorldId replica = Probe::FirstClient(editor);
			const size_t client = Probe::PanelOf(editor, replica);
			REQUIRE(client <= editor.Extras.size());
			checkButtons(client);

			// The game turns this camera, so what would turn it is greyed with the reason.
			click(pictureOf(client));
			for (const char *label : turning) {
				INFO(label);
				CHECK_FALSE(rows(label).first);
				CHECK_FALSE(rows(label).second.empty());
			}
			CHECK_FALSE(rows("Ground Grid").first);
			CHECK_FALSE(rows("Ground Grid").second.empty());
			CHECK(rows("Orthographic View").first);
			const core::Vector3 look = Probe::PoseOf(editor, client).LookVector();
			click(upAxis(client));
			CHECK(Probe::PoseOf(editor, client).LookVector() == look);

			// A press on a button of the panel is not one in the game, whose player has to have
			// come before it hears any.
			Probe::TickPlay(editor);
			settle();
			const auto pressed = [&](ImVec2 at) {
				io.AddMousePosEvent(at.x, at.y);
				frame();
				io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
				frame();
				uint8_t buttons = 0;
				bool played = false;
				editor.Universe->Enter(replica, [&](const ecs::Store &store) {
					const auto *input = store.Resource<scene::InputState>();
					played = input != nullptr && input->Focused;
					if (input != nullptr) buttons = input->Buttons;
				});
				io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
				frame();
				CHECK(played);
				return buttons != 0;
			};
			CHECK(pressed(pictureOf(client)));
			CHECK_FALSE(pressed(Probe::MiddleOf(editor, Button::Wireframe, client)));
			CHECK_FALSE(pressed(Probe::MiddleOf(editor, Button::Wireframe, client)));
			CHECK(pressed(pictureOf(client)));

			// Looking round with the right button leaves the keyboard with the game, during the
			// drag and after it, whether this panel or another one had it before.
			const auto plays = [&] {
				bool focused = false;
				editor.Universe->Enter(replica, [&](const ecs::Store &store) {
					const auto *input = store.Resource<scene::InputState>();
					focused = input != nullptr && input->Focused;
				});
				return focused;
			};
			const auto lookRound = [&](ImGuiMouseButton button) {
				// Dear ImGui keeps the pointer on whole pixels.
				const ImVec2 middle = pictureOf(client);
				const ImVec2 at{std::floor(middle.x), std::floor(middle.y)};
				io.AddMousePosEvent(at.x, at.y);
				frame();
				io.AddMouseButtonEvent(button, true);
				for (int step = 0; step < 4; ++step) {
					frame();
					INFO("held for " << step << " frames");
					CHECK(plays());
					io.AddMousePosEvent(at.x + 12.0f * static_cast<float>(step), at.y);
				}
				io.AddMouseButtonEvent(button, false);
				for (int step = 0; step < 4; ++step) {
					frame();
					INFO("let go for " << step << " frames");
					CHECK(plays());
				}
				CHECK(Probe::Focused(editor) == client);
				CHECK(Probe::HasViewportFocus(editor));
				// The pointer is back where it was pressed, so a long turn never leaves it on
				// the panel beside this one.
				CHECK(io.MousePos.x == at.x);
				CHECK(io.MousePos.y == at.y);
			};
			const size_t server = Probe::PanelOf(editor, worlds.First);
			for (const ImGuiMouseButton button : {ImGuiMouseButton_Right, ImGuiMouseButton_Middle}) {
				INFO("button " << button);
				{
					INFO("the game had the keyboard");
					click(pictureOf(client));
					REQUIRE(plays());
					lookRound(button);
				}
				{
					INFO("another view had it");
					click(pictureOf(server));
					REQUIRE_FALSE(plays());
					lookRound(button);
				}
				{
					INFO("a panel had it");
					front = [] {
						ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
						ImGui::SetNextWindowSize(ImVec2(40.0f, 40.0f));
						ImGui::Begin(
							"Beside", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking
						);
						ImGui::End();
					};
					frame();
					ImGui::NewFrame();
					ImGui::SetWindowFocus("Beside");
					Probe::DrawInterface(editor);
					front();
					ImGui::Render();
					settle();
					REQUIRE_FALSE(plays());
					lookRound(button);
					front = {};
					settle();
				}
				{
					INFO("from the game to the server's view");
					click(pictureOf(client));
					REQUIRE(plays());
					const ImVec2 at = pictureOf(server);
					io.AddMousePosEvent(at.x, at.y);
					frame();
					io.AddMouseButtonEvent(button, true);
					frame();
					io.AddMouseButtonEvent(button, false);
					settle();
					const core::Vector3 before = Probe::PoseOf(editor, server).Position;
					io.AddKeyEvent(ImGuiKey_W, true);
					for (int step = 0; step < 4; ++step) {
						frame();
						CHECK_FALSE(plays());
						editor.Universe->Enter(replica, [&](const ecs::Store &store) {
							const auto *input = store.Resource<scene::InputState>();
							CHECK((input == nullptr || !input->IsKeyDown(scene::KeyCode::W)));
						});
					}
					io.AddKeyEvent(ImGuiKey_W, false);
					frame();
					CHECK((Probe::PoseOf(editor, server).Position - before).Magnitude() > 0.1f);
					// The inspectors stay on the client.
					CHECK(Probe::Focused(editor) == client);
				}
			}
		}
		studio::Keybinds::SetScope(previousScope);
	}
}

TEST_CASE("descending asset sorts preserve equal-key order", "[studio][assets][sort]") {
	studio::Editor editor;
	const std::array<studio::CatalogueEntry, 3> entries{{
		{.Name = "alpha", .Kind = engine::assets::AssetKind::Texture, .Root = {}, .Source = {}},
		{.Name = "bravo", .Kind = engine::assets::AssetKind::Texture, .Root = {}, .Source = {}},
		{.Name = "charlie", .Kind = engine::assets::AssetKind::Texture, .Root = {}, .Source = {}},
	}};
	std::vector<const studio::CatalogueEntry *> catalogue{&entries[0], &entries[1], &entries[2]};
	ImGuiTableColumnSortSpecs column;
	column.ColumnIndex = 2;
	column.SortDirection = ImGuiSortDirection_Descending;
	ImGuiTableSortSpecs specs;
	specs.Specs = &column;
	specs.SpecsCount = 1;
	studio::ViewportCameraProbe::SortAssets(editor, catalogue, &specs);
	CHECK(catalogue == std::vector<const studio::CatalogueEntry *>{&entries[0], &entries[1], &entries[2]});

	const std::array<engine::assets::RawEntry, 3> files{{
		{.Path = "a.png", .Original = "alpha", .Bytes = 100},
		{.Path = "b.png", .Original = "bravo", .Bytes = 100},
		{.Path = "c.png", .Original = "charlie", .Bytes = 100},
	}};
	std::vector<const engine::assets::RawEntry *> raw{&files[0], &files[1], &files[2]};
	studio::ViewportCameraProbe::SortRaw(editor, raw, &specs);
	CHECK(raw == std::vector<const engine::assets::RawEntry *>{&files[0], &files[1], &files[2]});

	const std::array<engine::assets::RawEntry, 4> mixed{{
		{.Path = "d", .Original = "delta", .Bytes = 300},
		{.Path = "b", .Original = "bravo", .Bytes = 100},
		{.Path = "c", .Original = "charlie", .Bytes = 300},
		{.Path = "a", .Original = "alpha", .Bytes = 100},
	}};
	std::vector<const engine::assets::RawEntry *> multi{&mixed[0], &mixed[1], &mixed[2], &mixed[3]};
	std::array<ImGuiTableColumnSortSpecs, 2> columns{};
	columns[0].ColumnIndex = 2;
	columns[0].SortDirection = ImGuiSortDirection_Descending;
	columns[1].ColumnIndex = 1;
	columns[1].SortDirection = ImGuiSortDirection_Ascending;
	specs.Specs = columns.data();
	specs.SpecsCount = 2;
	studio::ViewportCameraProbe::SortRaw(editor, multi, &specs);
	CHECK(multi == std::vector<const engine::assets::RawEntry *>{&mixed[2], &mixed[0], &mixed[3], &mixed[1]});
}

TEST_CASE("toolbar insertion targets the selected world", "[studio][viewports][toolbar]") {
	SECTION("script toolbar inserts into the selected world") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto main = editor.Universe->Create({.Name = core::Name("toolbar.main")});
		const auto extra = editor.Universe->Create({.Name = core::Name("toolbar.extra")});
		scene::RegisterSceneClasses();
		script::ScriptClass();
		ecs::Entity parent;
		editor.Universe->Enter(main, [&](ecs::Store &store) { scene::InstallServices(store); });
		editor.Universe->Enter(extra, [&](ecs::Store &store) {
			scene::InstallServices(store);
			parent = store.CreateInstance(scene::PartClass(), "SelectedParent");
			store.SetParent(parent, scene::WorkspaceOf(store));
		});
		SECTION("an instance in an extra viewport is selected") {
			studio::ViewportCameraProbe::SelectInExtraViewport(editor, main, extra, parent);
		}
		SECTION("a world row is selected") {
			studio::ViewportCameraProbe::SelectWorldRow(editor, main, extra);
			editor.Universe->Enter(extra, [&](const ecs::Store &store) {
				parent = scene::WorkspaceOf(store);
			});
		}
		const auto draw = [&](ImVec2 mouse, bool down) {
			ImGuiIO &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(300, 120), ImGuiCond_Always);
			ImGui::Begin("Script toolbar test");
			studio::ViewportCameraProbe::DrawScriptTool(editor);
			const ImVec2 lo = ImGui::GetItemRectMin();
			const ImVec2 hi = ImGui::GetItemRectMax();
			ImGui::End();
			ImGui::Render();
			return ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
		};
		const ImVec2 point = draw(ImVec2(-1, -1), false);
		draw(point, false);
		draw(point, true);
		draw(point, false);
		studio::ViewportCameraProbe::ApplyPending(editor);
		editor.Universe->Enter(extra, [&](const ecs::Store &store) {
			const auto created = store.FindFirstChild(parent, "Script");
			REQUIRE(created != ecs::NULL_ENTITY);
			CHECK(store.IsA(created, script::ScriptClass()));
		});
	}

	SECTION("object insertion targets the selected world") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto main = editor.Universe->Create({.Name = core::Name("object.main")});
		const auto extra = editor.Universe->Create({.Name = core::Name("object.extra")});
		scene::RegisterSceneClasses();
		ecs::Entity parent;
		editor.Universe->Enter(main, [&](ecs::Store &store) { scene::InstallServices(store); });
		editor.Universe->Enter(extra, [&](ecs::Store &store) {
			scene::InstallServices(store);
			parent = store.CreateInstance(scene::PartClass(), "SelectedParent");
			store.SetParent(parent, scene::WorkspaceOf(store));
		});
		const bool selectedRow = GENERATE(false, true);
		const bool menu = GENERATE(false, true);
		if (!selectedRow) {
			studio::ViewportCameraProbe::SelectInExtraViewport(editor, main, extra, parent);
		} else {
			studio::ViewportCameraProbe::SelectWorldRow(editor, main, extra);
			editor.Universe->Enter(extra, [&](const ecs::Store &store) {
				parent = scene::WorkspaceOf(store);
			});
		}
		const auto frame = [&](bool open, bool type, ImVec2 mouse, bool down) {
			ImGuiIO &io = ImGui::GetIO();
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			if (type) io.AddInputCharactersUTF8("Part");
			ImGui::NewFrame();
			if (menu) {
				if (open && ImGui::BeginMainMenuBar()) {
					ImGui::OpenPopup("Insert");
					ImGui::EndMainMenuBar();
				}
				studio::ViewportCameraProbe::DrawMenuBar(editor);
			} else {
				ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
				ImGui::SetNextWindowSize(ImVec2(300, 120), ImGuiCond_Always);
				ImGui::Begin("Insert toolbar test");
				if (open) ImGui::OpenPopup("insert-object");
				studio::ViewportCameraProbe::DrawInsertTool(editor);
				ImGui::End();
			}
			ImVec2 item(-1, -1);
			for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
				if (window->Active &&
					std::string_view(window->Name).find("##class-list") != std::string_view::npos) {
					item = ImVec2(
						window->DC.CursorStartPos.x + 10.0f,
						window->DC.CursorStartPos.y + ImGui::GetTextLineHeight() * 0.5f
					);
				}
			}
			ImGui::Render();
			return item;
		};
		frame(true, false, ImVec2(-1, -1), false);
		frame(false, false, ImVec2(-1, -1), false);
		frame(false, true, ImVec2(-1, -1), false);
		REQUIRE(std::string_view(ImGui::GetCurrentContext()->InputTextState.GetText()) == "Part");
		const ImVec2 item = frame(false, false, ImVec2(-1, -1), false);
		REQUIRE(item.x >= 0.0f);
		frame(false, false, item, false);
		frame(false, false, item, true);
		frame(false, false, item, false);
		studio::ViewportCameraProbe::ApplyPending(editor);
		editor.Universe->Enter(main, [&](const ecs::Store &store) {
			CHECK(store.FindFirstChild(scene::WorkspaceOf(store), "Part") == ecs::NULL_ENTITY);
		});
		editor.Universe->Enter(extra, [&](const ecs::Store &store) {
			CHECK(store.FindFirstChild(parent, "Part") != ecs::NULL_ENTITY);
		});
	}
}

TEST_CASE("the command bar keeps dirt, redo and comparisons honest", "[studio][command]") {
	SECTION("command bar marks saved content dirty even when scripts fail") {
		using namespace engine;
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("command.dirty");
		const auto world = editor.Universe->Create(settings);
		editor.Universe->Enter(world, [&](ecs::Store &store) { scene::InstallServices(store); });
		studio::ViewportCameraProbe::PrepareCommand(editor, world);

		CHECK(studio::ViewportCameraProbe::Command(editor, "print(workspace.Name)"));
		CHECK_FALSE(studio::ViewportCameraProbe::Modified(editor));
		CHECK(
			studio::ViewportCameraProbe::Command(
				editor, "local p = Instance.new('Part'); p.Name = 'Created'; p.Parent = workspace"
			)
		);
		CHECK(studio::ViewportCameraProbe::Modified(editor));

		studio::ViewportCameraProbe::ClearModified(editor);
		CHECK_FALSE(
			studio::ViewportCameraProbe::Command(editor, "workspace.Created.Name = 'Renamed'; error('stop')")
		);
		CHECK(studio::ViewportCameraProbe::Modified(editor));
	}

	SECTION("command queries preserve redo while edits discard it") {
		using namespace engine;
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("command.redo");
		const auto world = editor.Universe->Create(settings);
		editor.Universe->Enter(world, [&](ecs::Store &store) { scene::InstallServices(store); });
		studio::ViewportCameraProbe::PrepareCommand(editor, world);
		studio::ViewportCameraProbe::RecordPart(editor, world);
		REQUIRE(studio::ViewportCameraProbe::Undo(editor));
		REQUIRE(studio::ViewportCameraProbe::CanRedo(editor));
		studio::ViewportCameraProbe::MarkModified(editor);

		CHECK(studio::ViewportCameraProbe::Command(editor, "print(workspace.Name)"));
		CHECK(studio::ViewportCameraProbe::CanRedo(editor));
		CHECK(
			studio::ViewportCameraProbe::Command(
				editor, "local p = Instance.new('Part'); p.Parent = workspace"
			)
		);
		CHECK_FALSE(studio::ViewportCameraProbe::CanRedo(editor));
	}

	SECTION("command edits invalidate an open comparison even when already modified") {
		using namespace engine;
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("command.diff");
		const auto world = editor.Universe->Create(settings);
		editor.Universe->Enter(world, [&](ecs::Store &store) { scene::InstallServices(store); });
		studio::ViewportCameraProbe::PrepareCommand(editor, world);
		studio::ViewportCameraProbe::MarkModified(editor);
		studio::ViewportCameraProbe::PrepareDiff(editor);
		CHECK(studio::ViewportCameraProbe::Command(editor, "print(workspace.Name)"));
		CHECK(studio::ViewportCameraProbe::DiffLoaded(editor));
		CHECK(
			studio::ViewportCameraProbe::Command(
				editor, "local p = Instance.new('Part'); p.Parent = workspace"
			)
		);
		CHECK_FALSE(studio::ViewportCameraProbe::DiffLoaded(editor));
	}
}

TEST_CASE(
	"an unpresented viewport projects through the camera of its displayed image",
	"[studio][viewports][camera]"
) {
	SECTION("overlay frame reset retains the camera of the displayed image") {
		using namespace engine;
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("overlay.camera")});
		const core::CFrame recorded(core::Vector3{2.0f, 3.0f, 4.0f});
		studio::ViewportCameraProbe::ResetPresentedOverlay(editor, world, recorded);
		studio::ViewportCameraProbe::SetOverlayRectangle(editor, 0, 0.0f, 0.0f, 800.0f, 400.0f, 800, 400);
		const auto projection = studio::ViewportCameraProbe::Projection(editor, 0);
		CHECK(projection.Eye == recorded.Position);
		scene::Camera lens;
		lens.FieldOfViewRadians = 0.5f;
		const auto expected = scene::ResolveCamera(recorded, lens, 2.0f);
		CHECK(projection.Matrix[0][0] == expected.ViewProjection[0][0]);
	}

	SECTION("an unpresented viewport projects through its world camera lens") {
		using namespace engine;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("overlay.world.camera")});
		editor.Active = world;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			auto *lens = store.GetMutable<scene::Camera>(scene::WorldCameraOf(store));
			REQUIRE(lens != nullptr);
			lens->FieldOfViewRadians = 0.73f;
			lens->NearPlane = 0.3f;
			lens->FarPlane = 450.0f;
		});
		studio::ViewportCameraProbe::SetOverlayRectangle(editor, 0, 0, 0, 800, 400, 800, 400);
		const auto projection = studio::ViewportCameraProbe::Projection(editor, 0);
		CHECK(projection.Lens.FieldOfViewRadians == 0.73f);
		CHECK(projection.Lens.NearPlane == 0.3f);
		CHECK(projection.Lens.FarPlane == 450.0f);
		const auto other = editor.Universe->Create({.Name = core::Name("overlay.other.camera")});
		editor.Universe->Enter(other, [&](ecs::Store &store) {
			scene::InstallServices(store);
			auto *lens = store.GetMutable<scene::Camera>(scene::WorldCameraOf(store));
			REQUIRE(lens != nullptr);
			lens->FieldOfViewRadians = 0.91f;
		});
		editor.Active = other;
		const auto unset = studio::ViewportCameraProbe::Projection(editor, 0);
		CHECK(unset.Lens.FieldOfViewRadians == 0.91f);
		// Nobody set how far this one sees, so the editor's own view distance holds,
		// and ground that is drawn farther than that is not cut off.
		CHECK(unset.Lens.FarPlane == studio::Preferences::DEFAULT_VIEW_DISTANCE);
		editor.Universe->Enter(other, [&](ecs::Store &store) {
			const ecs::Entity terrain = scene::TerrainInstanceOf(store);
			REQUIRE(terrain != ecs::NULL_ENTITY);
			scene::SmoothTerrain ground;
			ground.Smooth = true;
			ground.Horizon = 160'000.0f;
			store.Set(terrain, ground);
		});
		CHECK(studio::ViewportCameraProbe::Projection(editor, 0).Lens.FarPlane == 160'000.0f);
		// A planet is lit from space too, 3,000 km off.
		editor.Universe->Enter(other, [&](ecs::Store &store) {
			const ecs::Entity planet =
				store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Far");
			REQUIRE(store.SetParent(planet, scene::TerrainInstanceOf(store)));
		});
		CHECK(studio::ViewportCameraProbe::Projection(editor, 0).Lens.FarPlane > 3.0e6f);
	}

	SECTION("an unpresented viewport projects from its followed camera") {
		using namespace engine;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("overlay.follow.camera")});
		editor.Active = world;
		const core::CFrame followed(core::Vector3{13.0f, 7.0f, -5.0f});
		ecs::Entity camera;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			camera = scene::WorldCameraOf(store);
			REQUIRE(camera != ecs::NULL_ENTITY);
			store.GetMutable<scene::Transform>(camera)->Frame = followed;
			store.GetMutable<scene::Camera>(camera)->FieldOfViewRadians = 0.83f;
		});
		studio::ViewportCameraProbe::SetFollows(editor, camera, ecs::NULL_ENTITY);
		studio::ViewportCameraProbe::SetOverlayRectangle(editor, 0, 0, 0, 800, 400, 800, 400);
		const auto projection = studio::ViewportCameraProbe::Projection(editor, 0);
		CHECK(projection.CameraFrame.Position == followed.Position);
		CHECK(projection.Lens.FieldOfViewRadians == 0.83f);

		// Flat, it looks the same way at the same middle, and the camera itself is not
		// moved.
		studio::ViewportCameraProbe::SetFlat(editor, true);
		const auto flat = studio::ViewportCameraProbe::Projection(editor, 0);
		CHECK(flat.Lens.Projection == scene::CameraProjection::Orthographic);
		glm::vec2 ahead{};
		REQUIRE(flat.WorldToPanel(followed.Position + followed.LookVector() * 10.0f, ahead));
		CHECK(ahead.x == Catch::Approx(400.0f).margin(0.5));
		CHECK(ahead.y == Catch::Approx(200.0f).margin(0.5));
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			CHECK(store.Get<scene::Transform>(camera)->Frame.Position == followed.Position);
			CHECK(store.Get<scene::Camera>(camera)->Projection == scene::CameraProjection::Perspective);
		});
		studio::ViewportCameraProbe::SetFlat(editor, false);
		const auto back = studio::ViewportCameraProbe::Projection(editor, 0);
		CHECK(back.CameraFrame.Position == followed.Position);
		CHECK(back.Lens.Projection == scene::CameraProjection::Perspective);
	}

	SECTION("an unpresented runtime viewport ignores an old follow lens") {
		using namespace engine;
		scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("overlay.runtime.camera")});
		editor.Active = world;
		editor.Runs.emplace_back().World = world;
		ecs::Entity camera;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			camera = store.CreateInstance(scene::CameraClass(), "Follow");
			REQUIRE(camera != ecs::NULL_ENTITY);
			auto *lens = store.GetMutable<scene::Camera>(camera);
			REQUIRE(lens != nullptr);
			lens->FieldOfViewRadians = 0.83f;
			CHECK(scene::WorldCameraOf(store) == ecs::NULL_ENTITY);
		});
		studio::ViewportCameraProbe::SetFollows(editor, camera, ecs::NULL_ENTITY);
		studio::ViewportCameraProbe::SetOverlayRectangle(editor, 0, 0, 0, 800, 400, 800, 400);
		const auto projection = studio::ViewportCameraProbe::Projection(editor, 0);
		CHECK(projection.Lens.FieldOfViewRadians == scene::Camera{}.FieldOfViewRadians);
	}
}

TEST_CASE(
	"Studio viewport clicks reach only its displayed client GUI across restart",
	"[studio][viewports][gui][input]"
) {
	using namespace engine;
	const SavedGameScratch scratch;
	struct ConfigRestore {
		std::filesystem::path Previous = studio::ConfigRoot();
		~ConfigRestore() {
			studio::SetConfigRoot(Previous);
		}
	} restore;
	studio::SetConfigRoot(scratch.Root);
	GuiContext context;
	studio::Editor editor;
	parallel::Jobs::Start(1);
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	(void)script::ScriptClass();
	editor.Universe = std::make_unique<world::Universe>();
	world::WorldSettings settings;
	settings.Name = core::Name("viewport.gui.input");
	const auto authority = editor.Universe->Create(settings);
	editor.Universe->Enter(authority, [](ecs::Store &store) {
		scene::InstallServices(store);
		const auto service = gui::InstallGuiServices(store);
		REQUIRE(service != ecs::NULL_ENTITY);
		const auto child = store.CreateInstance(ecs::Classes::Find(core::Name("Folder")), "Private");
		REQUIRE(store.SetParent(child, service));
		(void)scene::SyncReplicate(store);
		CHECK(scene::VisibleToClients(store, service));
		CHECK_FALSE(scene::VisibleToClients(store, child));
		const std::array instances{service, child};
		std::array<uint8_t, 2> accepted{};
		scene::SelectVisibleToPlayer(store, ecs::NULL_ENTITY, instances, accepted);
		CHECK(accepted[0] == 1);
		CHECK(accepted[1] == 0);
		std::vector<scene::ClientVisibilityException> exceptions;
		scene::CollectClientVisibilityExceptions(store, exceptions);
		CHECK(std::none_of(exceptions.begin(), exceptions.end(), [&](const auto &row) {
			return row.EntityId == service.Id;
		}));
		CHECK(std::any_of(exceptions.begin(), exceptions.end(), [&](const auto &row) {
			return row.EntityId == child.Id && row.Kind == scene::ClientVisibilityExceptionKind::Hidden;
		}));
		store.DestroyInstance(child);
		const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "ClickHud");
		store.SetParent(screen, store.FindFirstRoot("StarterGui"));
		const auto boot = script::MakeScript(store, "viewport-input.luau", "Bootstrap", true);
		store.SetParent(boot, screen);
		store.Set(boot, script::Program{core::Name("viewport-input.luau"), R"(
local button = Instance.new('TextButton')
button.Name = 'Count'
button.Position = UDim2.new(0, 20, 0, 20)
button.Size = UDim2.new(0, 100, 0, 50)
button.Text = '0'
button.Selectable = true
button.Parent = script.Parent
local trace = Instance.new('TextLabel')
trace.Name = 'Trace'
trace.Text = ''
trace.Visible = false
trace.Parent = script.Parent
button.MouseButton1Up:Connect(function()
    trace.Text = trace.Text .. 'U'
end)
local count = 0
button.Activated:Connect(function()
    count += 1
    button.Text = tostring(count)
    trace.Text = trace.Text .. 'A'
end)
local entry = Instance.new('TextBox')
entry.Name = 'Entry'
entry.Position = UDim2.new(0, 150, 0, 20)
entry.Size = UDim2.new(0, 100, 0, 50)
entry.Parent = script.Parent
)"});
	});
	auto &run = editor.Runs.emplace_back();
	run.World = authority;
	run.Mode = studio::RunMode::Play;
	for (const auto name : {"Ada", "Grace"}) {
		auto link = std::make_unique<studio::PlayLink>();
		std::string error;
		REQUIRE(link->Start(*editor.Universe, authority, 60, error, name));
		run.Links.push_back(std::move(link));
	}
	const auto step = [&](int ticks) {
		std::array links{run.Links[0].get(), run.Links[1].get()};
		for (int tick = 0; tick < ticks; ++tick) {
			studio::PlayLink::StepMany(*editor.Universe, links);
			editor.Universe->Tick(1.0f / 60.0f);
		}
	};
	const auto textAt = [&](size_t client, const char *name) {
		std::string result;
		editor.Universe->Enter(run.Links[client]->ReplicaWorld(), [&](const ecs::Store &store) {
			const auto playerGui = store.FindFirstChild(run.Links[client]->Player(), "PlayerGui");
			ecs::Entity screen;
			store.EachChild(playerGui, [&](ecs::Entity child) {
				if (store.InstanceNameOf(child) == core::Name("ClickHud") &&
					!gui::IsPlayerGuiSource(store, child))
					screen = child;
			});
			REQUIRE(screen != ecs::NULL_ENTITY);
			const auto *label = store.Get<gui::Label>(store.FindFirstChild(screen, name));
			REQUIRE(label != nullptr);
			result = label->Text;
		});
		return result;
	};
	const auto counter = [&](size_t client) { return textAt(client, "Count"); };
	const auto frame = [&](size_t client,
						   bool down,
						   float x = 60.0f,
						   const char *text = "",
						   bool shortcuts = false,
						   bool focused = true) {
		auto &io = ImGui::GetIO();
		io.AddMousePosEvent(x, 60);
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
		io.AddInputCharactersUTF8(text);
		ImGui::NewFrame();
		ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
		ImGui::Begin("client input");
		ImGui::SetCursorScreenPos(ImVec2(20, 20));
		ImGui::InvisibleButton("##surface", ImVec2(300, 220));
		studio::ViewportGuiControlsProbe::DrawInput(editor, run.Links[client]->ReplicaWorld(), focused);
		ImGui::End();
		if (shortcuts) studio::ViewportCameraProbe::DrawShortcuts(editor);
		ImGui::Render();
	};
	const auto click = [&](size_t client) {
		for (int idle = 0; idle < 3; ++idle)
			frame(client, false);
		frame(client, true);
		frame(client, false);
		step(2);
	};
	step(32);
	CHECK(counter(0) == "0");
	CHECK(counter(1) == "0");
	const auto selected = [&]() {
		ecs::Entity result;
		editor.Universe->Enter(run.Links[0]->ReplicaWorld(), [&](const ecs::Store &store) {
			const auto *state = store.Get<gui::GuiServiceState>(gui::GuiServiceOf(store));
			REQUIRE(state != nullptr);
			result = state->SelectedObject;
		});
		return result;
	};
	auto &keyboard = ImGui::GetIO();
	keyboard.AddKeyEvent(ImGuiKey_DownArrow, true);
	frame(0, false, 60, "", false, false);
	CHECK(selected() == ecs::NULL_ENTITY);
	keyboard.AddKeyEvent(ImGuiKey_DownArrow, false);
	frame(0, false);
	keyboard.AddKeyEvent(ImGuiKey_DownArrow, true);
	frame(0, false);
	CHECK(selected() != ecs::NULL_ENTITY);
	keyboard.AddKeyEvent(ImGuiKey_DownArrow, false);
	frame(0, false);
	keyboard.AddKeyEvent(ImGuiKey_Enter, true);
	frame(0, false);
	keyboard.AddKeyEvent(ImGuiKey_Enter, false);
	frame(0, false);
	step(2);
	CHECK(counter(0) == "1");
	CHECK(counter(1) == "0");
	editor.Universe->Enter(run.Links[0]->ReplicaWorld(), [](ecs::Store &store) {
		(void)gui::Select(store, ecs::NULL_ENTITY);
	});
	keyboard.BackendFlags |= ImGuiBackendFlags_HasGamepad;
	keyboard.AddKeyEvent(ImGuiKey_GamepadDpadDown, true);
	frame(0, false, 60, "", false, false);
	CHECK(selected() == ecs::NULL_ENTITY);
	keyboard.AddKeyEvent(ImGuiKey_GamepadDpadDown, false);
	frame(0, false);
	keyboard.AddKeyEvent(ImGuiKey_GamepadDpadDown, true);
	frame(0, false);
	CHECK(selected() != ecs::NULL_ENTITY);
	keyboard.AddKeyEvent(ImGuiKey_GamepadDpadDown, false);
	frame(0, false);
	keyboard.AddKeyEvent(ImGuiKey_GamepadFaceDown, true);
	frame(0, false);
	keyboard.AddKeyEvent(ImGuiKey_GamepadFaceDown, false);
	frame(0, false);
	step(2);
	CHECK(counter(0) == "2");
	CHECK(counter(1) == "0");
	click(0);
	CHECK(counter(0) == "3");
	CHECK(counter(1) == "0");
	click(1);
	CHECK(counter(0) == "3");
	CHECK(counter(1) == "1");
	const auto combinedActivation = [&](size_t client) {
		for (int idle = 0; idle < 3; ++idle)
			frame(client, false);
		editor.Universe->Enter(run.Links[client]->ReplicaWorld(), [&](ecs::Store &store) {
			const auto playerGui = store.FindFirstChild(run.Links[client]->Player(), "PlayerGui");
			ecs::Entity screen;
			store.EachChild(playerGui, [&](ecs::Entity child) {
				if (store.InstanceNameOf(child) == core::Name("ClickHud") &&
					!gui::IsPlayerGuiSource(store, child))
					screen = child;
			});
			REQUIRE(screen != ecs::NULL_ENTITY);
			const auto button = store.FindFirstChild(screen, "Count");
			REQUIRE(button != ecs::NULL_ENTITY);
			(void)gui::Select(store, button);
			const auto *state = store.Get<gui::GuiServiceState>(gui::GuiServiceOf(store));
			REQUIRE(state != nullptr);
			REQUIRE(state->SelectedObject == button);
		});
		const std::string previousTrace = textAt(client, "Trace");
		frame(client, true);
		keyboard.AddKeyEvent(ImGuiKey_Enter, true);
		frame(client, false);
		keyboard.AddKeyEvent(ImGuiKey_Enter, false);
		frame(client, false);
		step(2);
		CHECK(textAt(client, "Trace") == previousTrace + "UAA");
	};
	const bool previousTrickle = keyboard.ConfigInputTrickleEventQueue;
	keyboard.ConfigInputTrickleEventQueue = false;
	combinedActivation(0);
	CHECK(counter(0) == "5");
	CHECK(counter(1) == "1");
	combinedActivation(1);
	CHECK(counter(0) == "5");
	CHECK(counter(1) == "3");
	keyboard.ConfigInputTrickleEventQueue = previousTrickle;
	for (int idle = 0; idle < 3; ++idle)
		frame(0, false, 190);
	frame(0, true, 190);
	frame(0, false, 190);
	frame(0, false, 190, "hello");
	frame(0, false, 190, " caf\xC3\xA9 \xF0\x9F\x98\x80");
	editor.Universe->Enter(run.Links[0]->ReplicaWorld(), [](ecs::Store &store) {
		(void)gui::Select(store, ecs::NULL_ENTITY);
	});
	keyboard.AddKeyEvent(ImGuiKey_DownArrow, true);
	frame(0, false, 190);
	CHECK(selected() == ecs::NULL_ENTITY);
	keyboard.AddKeyEvent(ImGuiKey_DownArrow, false);
	frame(0, false, 190);
	step(2);
	for (size_t client = 0; client < 2; ++client) {
		editor.Universe->Enter(run.Links[client]->ReplicaWorld(), [&](const ecs::Store &store) {
			const auto playerGui = store.FindFirstChild(run.Links[client]->Player(), "PlayerGui");
			ecs::Entity screen;
			store.EachChild(playerGui, [&](ecs::Entity child) {
				if (store.InstanceNameOf(child) == core::Name("ClickHud") &&
					!gui::IsPlayerGuiSource(store, child))
					screen = child;
			});
			REQUIRE(screen != ecs::NULL_ENTITY);
			const auto entry = store.FindFirstChild(screen, "Entry");
			const auto *label = store.Get<gui::Label>(entry);
			REQUIRE(label != nullptr);
			CHECK(label->Text == (client == 0 ? "hello caf\xC3\xA9 \xF0\x9F\x98\x80" : ""));
			CHECK(gui::FocusedTextBox(store) == (client == 0 ? entry : ecs::NULL_ENTITY));
		});
	}
	studio::ViewportCameraProbe::PrepareCommand(editor, authority);
	studio::ViewportCameraProbe::RecordPart(editor, authority);
	const auto priorScope = studio::Keybinds::CurrentScope();
	const auto priorUndo = studio::Keybinds::Of(studio::Action::Undo);
	studio::Keybinds::Set(studio::Action::Undo, studio::Chord{ImGuiKey_Z, true, false, false});
	studio::ViewportCameraProbe::PrepareShortcuts(editor);
	frame(0, false, 190);
	auto &io = ImGui::GetIO();
	io.AddKeyEvent(ImGuiMod_Ctrl, true);
	io.AddKeyEvent(ImGuiKey_Z, true);
	frame(0, false, 190, "", true);
	io.AddKeyEvent(ImGuiKey_Z, false);
	io.AddKeyEvent(ImGuiMod_Ctrl, false);
	CHECK_FALSE(studio::ViewportCameraProbe::CanRedo(editor));
	editor.Universe->Enter(authority, [](const ecs::Store &store) {
		CHECK(store.FindFirstChild(scene::WorkspaceOf(store), "Undoable") != ecs::NULL_ENTITY);
	});
	ImGui::NewFrame();
	ImGui::Render();
	ecs::Entity hiddenBox;
	editor.Universe->Enter(run.Links[0]->ReplicaWorld(), [&](ecs::Store &store) {
		hiddenBox = gui::FocusedTextBox(store);
		REQUIRE(hiddenBox != ecs::NULL_ENTITY);
		auto *element = store.GetMutable<gui::Element>(hiddenBox);
		REQUIRE(element != nullptr);
		element->Visible = false;
	});
	io.AddKeyEvent(ImGuiKey_Escape, true);
	frame(0, false, 190);
	io.AddKeyEvent(ImGuiKey_Escape, false);
	frame(0, false, 190);
	editor.Universe->Enter(run.Links[0]->ReplicaWorld(), [&](const ecs::Store &store) {
		CHECK(gui::FocusedTextBox(store) == hiddenBox);
	});
	io.AddKeyEvent(ImGuiMod_Ctrl, true);
	io.AddKeyEvent(ImGuiKey_Z, true);
	frame(0, false, 190, "x", true);
	io.AddKeyEvent(ImGuiKey_Z, false);
	io.AddKeyEvent(ImGuiMod_Ctrl, false);
	CHECK(studio::ViewportCameraProbe::CanRedo(editor));
	editor.Universe->Enter(run.Links[0]->ReplicaWorld(), [&](const ecs::Store &store) {
		const auto *label = store.Get<gui::Label>(hiddenBox);
		REQUIRE(label != nullptr);
		CHECK(label->Text == "hello caf\xC3\xA9 \xF0\x9F\x98\x80");
	});
	studio::Keybinds::Set(studio::Action::Undo, priorUndo);
	studio::Keybinds::SetScope(priorScope);
	editor.Universe->Enter(authority, [](const ecs::Store &store) {
		const auto source = store.FindFirstChild(store.FindFirstRoot("StarterGui"), "ClickHud");
		CHECK(store.FindFirstChild(source, "Count") == ecs::NULL_ENTITY);
	});
	run.Links[0]->Stop(*editor.Universe);
	CHECK_FALSE(run.Links[0]->DeliverGuiEvents({}));
	std::string error;
	REQUIRE(run.Links[0]->Start(*editor.Universe, authority, 60, error, "Ada"));
	step(32);
	CHECK(counter(0) == "0");
	click(0);
	CHECK(counter(0) == "1");
	CHECK(counter(1) == "3");
	for (auto &link : run.Links) {
		link->Stop(*editor.Universe);
		CHECK_FALSE(link->DeliverGuiEvents({}));
	}
	editor.Active = authority;
	editor.Runs.clear();
}

// One editor with two panels, taken through every way a panel presents its
// camera. The stereo device comes last, because it stays selected.
TEST_CASE(
	"each viewport renders its own lens, inspection eye, level of detail and headset",
	"[studio][viewports][camera][device][lod][render][gpu]"
) {
	using namespace engine;
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 2));

	{
		INFO("authored field of view reaches each viewport render projection");
		studio::ViewportCameraProbe::ShowSecondWorld(editor);

		// The panels show different worlds, so each projects its own world camera.
		studio::ViewportCameraProbe::Present(editor, 0);
		studio::ViewportCameraProbe::Present(editor, 1);
		studio::ViewportCameraProbe::SetFieldOfView(editor, 0, 0.61f);
		studio::ViewportCameraProbe::SetFieldOfView(editor, 1, 1.19f);

		studio::ViewportCameraProbe::Present(editor, 0);
		studio::ViewportCameraProbe::Present(editor, 1);

		REQUIRE(
			studio::ViewportCameraProbe::ViewerWorld(editor, 0) !=
			studio::ViewportCameraProbe::ViewerWorld(editor, 1)
		);
		CHECK(studio::ViewportCameraProbe::PresentedFieldOfView(editor, 0) == 0.61f);
		CHECK(studio::ViewportCameraProbe::PresentedFieldOfView(editor, 1) == 1.19f);
	}

	{
		INFO("a flat viewport draws orthographically and leaves the world camera's lens alone");
		using Probe = studio::ViewportCameraProbe;
		Probe::SetPose(editor, core::CFrame::LookAt(core::Vector3{0, 10, 10}, core::Vector3::Zero));
		Probe::SetFlat(editor, true);
		CHECK(Probe::Pose(editor).Position.Magnitude() < 1e-3f);
		Probe::Face(editor, studio::ViewportSide::Top);
		Probe::Present(editor, 0);
		CHECK(Probe::PresentedLens(editor).Projection == scene::CameraProjection::Orthographic);
		CHECK(Probe::PresentedLens(editor).FieldOfViewRadians == 0.61f);
		editor.Universe->Enter(Probe::ViewerWorld(editor, 0), [](ecs::Store &store) {
			const auto *authored = store.Get<scene::Camera>(scene::WorldCameraOf(store));
			REQUIRE(authored != nullptr);
			CHECK(authored->Projection == scene::CameraProjection::Perspective);
		});

		Probe::SetOverlayRectangle(editor, 0, 0.0f, 0.0f, 800.0f, 400.0f, 800, 400);
		Probe::Flatness(editor).Height = 40.0f;
		Probe::Present(editor, 0);
		{
			// What the panel is aimed at has the air before it that a lens of the default angle
			// has, not that of the kilometres the flat camera stands back.
			scene::WorldLighting authored;
			editor.Universe->Enter(Probe::ViewerWorld(editor, 0), [&](ecs::Store &store) {
				authored = scene::LightingOf(store);
			});
			const float back =
				(Probe::PresentedFrame(editor, 0).Position - Probe::Pose(editor).Position).Magnitude();
			const float stand = 20.0f / std::tan(scene::Camera{}.FieldOfViewRadians * 0.5f);
			scene::WorldLighting seen;
			seen.FogStart = 10.0f;
			seen.FogEnd = 500.0f;
			Probe::Flatness(editor).ClearFog(seen, back);
			CHECK(back - seen.FogStart == Catch::Approx(stand - 10.0f).margin(0.01));
			CHECK(seen.FogEnd - seen.FogStart == Catch::Approx(490.0f).margin(0.01));
			CHECK(Probe::Render(editor).CurrentLighting().FogStart == authored.FogStart + back - stand);
		}
		const studio::PanelProjection flat = Probe::Projection(editor, 0);
		// Ten pixels a metre at any height, with X to the right and -Z up.
		glm::vec2 low{}, high{};
		REQUIRE(flat.WorldToPanel({5, 0, -3}, low));
		REQUIRE(flat.WorldToPanel({5, 30, -3}, high));
		CHECK(low.x == Catch::Approx(450.0f).margin(0.05));
		CHECK(low.y == Catch::Approx(170.0f).margin(0.05));
		CHECK(glm::length(low - high) < 0.05f);
		// A click means the column under it, and nothing behind the camera is drawn.
		const core::Ray ray = flat.PanelToRay(low);
		CHECK(ray.Origin.X == Catch::Approx(5.0f).margin(0.01));
		CHECK(ray.Origin.Z == Catch::Approx(-3.0f).margin(0.01));
		CHECK(ray.Direction.Y == Catch::Approx(-1.0f));
		CHECK_FALSE(flat.WorldToPanel({5, 100000, -3}, high));
		CHECK(flat.DistanceTo({0, 0, 0}) == Catch::Approx(flat.DistanceTo({15, 25, 5})).epsilon(1e-2));
		CHECK((flat.Around() - Probe::Pose(editor).Position).Magnitude() < 0.1f);

		Probe::SetFlat(editor, false);
		Probe::Present(editor, 0);
		CHECK(Probe::PresentedLens(editor).Projection == scene::CameraProjection::Perspective);
	}

	{
		INFO("the button of a second panel changes that panel's picture alone");
		using Probe = studio::ViewportCameraProbe;
		Probe::SetOverlayRectangle(editor, 1, 0.0f, 0.0f, 800.0f, 400.0f, 800, 400);
		Probe::ClickViewButton(editor, Probe::ViewButton::Flat, 1);
		Probe::Present(editor, 0);
		Probe::Present(editor, 1);
		CHECK(Probe::PresentedLens(editor, 0).Projection == scene::CameraProjection::Perspective);
		CHECK(Probe::PresentedLens(editor, 1).Projection == scene::CameraProjection::Orthographic);
		CHECK(Probe::PresentedLens(editor, 1).OrthographicSize == Probe::Flatness(editor, 1).Height);
		Probe::ClickViewButton(editor, Probe::ViewButton::Flat, 1);
		Probe::Present(editor, 1);
		CHECK(Probe::PresentedLens(editor, 1).Projection == scene::CameraProjection::Perspective);
	}

	{
		INFO("overlay projection stays with the camera that made its texture");
		studio::ViewportCameraProbe::Present(editor, 0);
		studio::ViewportCameraProbe::SetOverlayRectangle(editor, 0, 100.0f, 50.0f, 800.0f, 400.0f, 1600, 800);

		const studio::PanelProjection recorded = studio::ViewportCameraProbe::Projection(editor, 0);
		glm::vec2 recordedPoint{};
		REQUIRE(recorded.WorldToPanel({1.0f, 0.0f, -10.0f}, recordedPoint));
		CHECK(recorded.ImageMin.x == 100.0f);
		CHECK(recorded.ImageMin.y == 50.0f);
		CHECK(recorded.ImageSize.x == 800.0f);
		CHECK(recorded.ImageSize.y == 400.0f);
		CHECK(recorded.RenderSize.x == 1600.0f);
		CHECK(recorded.RenderSize.y == 800.0f);

		studio::ViewportCameraProbe::SetViewerCamera(
			editor, 0, engine::core::CFrame(engine::core::Vector3{4.0f, 0.0f, 0.0f}), 0.61f
		);
		const studio::PanelProjection overlay = studio::ViewportCameraProbe::Projection(editor, 0);
		glm::vec2 overlayPoint{};
		REQUIRE(overlay.WorldToPanel({1.0f, 0.0f, -10.0f}, overlayPoint));

		CHECK(overlay.Eye == recorded.Eye);
		CHECK(overlayPoint.x == recordedPoint.x);
		CHECK(overlayPoint.y == recordedPoint.y);
	}

	{
		INFO("frustum lock freezes camera behavior while preserving free inspection projection");
		studio::ViewportCameraProbe::Present(editor, 0);
		const auto authored = studio::ViewportCameraProbe::AuthoredCameraFrame(editor, 0);

		const engine::core::CFrame locked(
			engine::core::Vector3{2.0f, 3.0f, 4.0f}, engine::core::CFrame::Angles(0.2f, 0.4f, 0.1f).Rotation()
		);
		const engine::core::CFrame inspection(
			engine::core::Vector3{9.0f, 8.0f, 7.0f},
			engine::core::CFrame::Angles(-0.3f, 1.1f, 0.0f).Rotation()
		);
		studio::ViewportCameraProbe::SetInspectionFrame(editor, inspection);
		editor.MainViewportDiagnostics.LockFrustum(locked);
		studio::ViewportCameraProbe::Present(editor, 0);

		const engine::core::CFrame rendered = studio::ViewportCameraProbe::PresentedFrame(editor, 0);
		CHECK(rendered.Position == inspection.Position);
		CHECK(rendered.LookVector() == inspection.LookVector());
		const engine::core::CFrame behaviour = studio::ViewportCameraProbe::ViewerFrame(editor, 0);
		CHECK(behaviour.Position == locked.Position);
		CHECK(behaviour.LookVector() == locked.LookVector());
		CHECK(studio::ViewportCameraProbe::AuthoredCameraFrame(editor, 0).Position == authored.Position);

		studio::ViewportCameraProbe::SetOverlayRectangle(editor, 0, 40.0f, 20.0f, 800.0f, 400.0f, 1600, 800);
		const studio::PanelProjection projection = studio::ViewportCameraProbe::Projection(editor, 0);
		CHECK(projection.Eye == inspection.Position);

		const engine::core::CFrame unlocked(
			engine::core::Vector3{-5.0f, 1.0f, 12.0f},
			engine::core::CFrame::Angles(0.1f, -0.7f, 0.0f).Rotation()
		);
		studio::ViewportCameraProbe::SetInspectionFrame(editor, unlocked);
		editor.MainViewportDiagnostics.FrustumLocked = false;
		studio::ViewportCameraProbe::Present(editor, 0);
		CHECK(studio::ViewportCameraProbe::PresentedFrame(editor, 0).Position == unlocked.Position);
		CHECK(studio::ViewportCameraProbe::ViewerFrame(editor, 0).Position == unlocked.Position);
		CHECK(studio::ViewportCameraProbe::AuthoredCameraFrame(editor, 0).Position == authored.Position);
	}

	{
		INFO("changing the LOD distance preferences reaches the next viewport frame");
		editor.WorldTarget = {96, 96};

		// Level zero is a two-triangle quad and every coarser level one triangle,
		// so the frame's triangle count names the level drawn.
		const auto mesh = [](bool quad) {
			assets::MeshData data;
			data.Vertices = {
				{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
				{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
				{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
				{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}},
			};
			data.Indices = quad ? std::vector<uint32_t>{0, 1, 2, 0, 2, 3} : std::vector<uint32_t>{0, 1, 3};
			data.ComputeBounds();
			return data;
		};
		const std::array names = {
			core::Name("studio.lod-prefs.quad"),
			core::Name("studio.lod-prefs.1"),
			core::Name("studio.lod-prefs.2"),
			core::Name("studio.lod-prefs.3"),
		};
		REQUIRE(editor.Renderer.AddMesh(names[0], mesh(true)));
		for (size_t level = 1; level < names.size(); ++level)
			REQUIRE(editor.Renderer.AddMesh(names[level], mesh(false)));

		editor.Universe->Enter(editor.Active, [&](ecs::Store &store) {
			const ecs::Entity part = store.CreateInstance(scene::PartClass(), "LodPart");
			store.SetParent(part, scene::WorkspaceOf(store));
			store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(core::Vector3{0.0f, 0.0f, -4.0f});
			store.GetMutable<scene::Bounds>(part)->HalfExtent = {1.0f, 1.0f, 0.01f};
			store.GetMutable<scene::Visual>(part)->Mesh = names[0];
			scene::LODCustom custom;
			for (size_t level = 1; level < names.size(); ++level)
				custom.Meshes[level - 1] = names[level];
			custom.TargetQuadArea = 1.0f;
			store.Set(part, custom);
		});
		studio::ViewportCameraProbe::SetInspectionFrame(editor, core::CFrame{});

		studio::ViewportCameraProbe::SetLodDistances(editor, {30.0f, 60.0f, 120.0f});
		studio::ViewportCameraProbe::Present(editor, 0);
		studio::ViewportCameraProbe::Present(editor, 0);
		const uint64_t nearby = studio::ViewportCameraProbe::PresentedTriangles(editor);

		studio::ViewportCameraProbe::SetLodDistances(editor, {1.0f, 2.0f, 3.0f});
		studio::ViewportCameraProbe::Present(editor, 0);
		const uint64_t distant = studio::ViewportCameraProbe::PresentedTriangles(editor);
		INFO("nearby " << nearby << " distant " << distant);
		CHECK(distant + 1 == nearby);

		studio::ViewportCameraProbe::SetLodDistances(editor, {30.0f, 60.0f, 120.0f});
		studio::ViewportCameraProbe::Present(editor, 0);
		CHECK(studio::ViewportCameraProbe::PresentedTriangles(editor) == nearby);
	}

	{
		INFO("a stereo headset panel renders both eyes in one submission");
		studio::DeviceEmulation &device = editor.PanelPreview(0).Device;
		device.Select(*studio::FindDevicePreset("vr-pc"));
		REQUIRE(device.StereoActive());

		// What the panel draw sizes each frame: one eye's picture, twice.
		studio::ViewportCameraProbe::SetMainTarget(editor, 90, 100);
		device.RightEye = {90, 100};
		for (int frame = 0; frame < 4; frame++)
			studio::ViewportCameraProbe::Present(editor, 0);

		const engine::render::SceneExtent left = studio::ViewportCameraProbe::Drawn(editor, 0);
		const engine::render::SceneExtent right =
			studio::ViewportCameraProbe::Drawn(editor, studio::RightEyeSlot(0));
		CHECK(left.DrawnWidth == 90);
		CHECK(left.DrawnHeight == 100);
		CHECK(right.DrawnWidth == 90);
		CHECK(right.DrawnHeight == 100);
	}
}

TEST_CASE(
	"routed virtual camera position drives remote eye demand while inspection stays free",
	"[studio][viewports][camera][portal-demand]"
) {
	using namespace engine;
	studio::ViewportDiagnostics diagnostics;
	const core::CFrame locked(
		core::Vector3{2.0f, 3.0f, 4.0f}, core::CFrame::Angles(.2f, .4f, .1f).Rotation()
	);
	const core::CFrame inspection(
		core::Vector3{90.0f, -12.0f, 45.0f}, core::CFrame::Angles(-.3f, 1.1f, -.2f).Rotation()
	);
	diagnostics.LockFrustum(locked);

	scene::PortalTransform route;
	route.Frame = core::CFrame(core::Vector3{40.0f, 5.0f, -7.0f}) * core::CFrame::Angles(.1f, .8f, .2f);
	const core::CFrame behaviour = diagnostics.ResolveBehaviourFrame(inspection, [&](core::CFrame &frame) {
		frame = route.Place(frame);
	});
	CHECK((inspection.Position == core::Vector3{90.0f, -12.0f, 45.0f}));
	CHECK(behaviour.Position == route.Point(locked.Position));
	CHECK(behaviour.LookVector().Dot(route.Rotate(locked.LookVector())) > .99999f);

	render::View remote;
	diagnostics.ApplyCameraFrames(remote, inspection, behaviour);
	CHECK(remote.VisibilityFrame.has_value());
	CHECK(remote.VisibilityCameraFrame().Position == behaviour.Position);
	CHECK(remote.VisibilityCameraFrame().QuaternionX == behaviour.QuaternionX);
	CHECK(remote.VisibilityCameraFrame().QuaternionY == behaviour.QuaternionY);
	CHECK(remote.VisibilityCameraFrame().QuaternionZ == behaviour.QuaternionZ);
	CHECK(remote.VisibilityCameraFrame().QuaternionW == behaviour.QuaternionW);
	render::PortalImageDemand demand;
	REQUIRE(
		render::BuildPortalEyeDemand(
			core::Name("viewport-eye"), remote, {.Width = 64, .Height = 64}, demand
		) == render::PortalDemandStatus::Ready
	);
	CHECK(demand.Request.Position[0] == behaviour.Position.X);
	CHECK(demand.Request.Position[1] == behaviour.Position.Y);
	CHECK(demand.Request.Position[2] == behaviour.Position.Z);
	CHECK(remote.CameraFrame.Position == inspection.Position);
	CHECK(remote.CameraFrame.LookVector() == inspection.LookVector());
	CHECK(demand.Request.Orientation[0] == behaviour.Rotation().x);
	CHECK(demand.Request.Orientation[1] == behaviour.Rotation().y);
	CHECK(demand.Request.Orientation[2] == behaviour.Rotation().z);
	CHECK(demand.Request.Orientation[3] == behaviour.Rotation().w);

	const core::CFrame unlocked(
		core::Vector3{-5.0f, 1.0f, 12.0f}, core::CFrame::Angles(.1f, -.7f, 0.0f).Rotation()
	);
	diagnostics.FrustumLocked = false;
	const core::CFrame liveBehaviour =
		diagnostics.ResolveBehaviourFrame(unlocked, [&](core::CFrame &frame) { frame = route.Place(frame); });
	CHECK(liveBehaviour.Position == route.Point(unlocked.Position));
	render::View liveRemote;
	diagnostics.ApplyCameraFrames(liveRemote, unlocked, liveBehaviour);
	CHECK(liveRemote.VisibilityFrame.has_value());
	CHECK(liveRemote.VisibilityCameraFrame().Position == liveBehaviour.Position);
	CHECK(liveRemote.VisibilityCameraFrame().QuaternionX == liveBehaviour.QuaternionX);
	CHECK(liveRemote.VisibilityCameraFrame().QuaternionY == liveBehaviour.QuaternionY);
	CHECK(liveRemote.VisibilityCameraFrame().QuaternionZ == liveBehaviour.QuaternionZ);
	CHECK(liveRemote.VisibilityCameraFrame().QuaternionW == liveBehaviour.QuaternionW);
	render::PortalImageDemand liveDemand;
	REQUIRE(
		render::BuildPortalEyeDemand(
			core::Name("viewport-eye"), liveRemote, {.Width = 64, .Height = 64}, liveDemand
		) == render::PortalDemandStatus::Ready
	);
	CHECK(liveDemand.Request.Position[0] == liveBehaviour.Position.X);
	CHECK(liveDemand.Request.Position[1] == liveBehaviour.Position.Y);
	CHECK(liveDemand.Request.Position[2] == liveBehaviour.Position.Z);
	CHECK(liveRemote.CameraFrame.Position == unlocked.Position);
	CHECK(liveRemote.CameraFrame.LookVector() == unlocked.LookVector());

	render::View ordinary;
	diagnostics.ApplyCameraFrames(ordinary, unlocked, unlocked);
	CHECK_FALSE(ordinary.VisibilityFrame.has_value());
	CHECK(ordinary.VisibilityCameraFrame().Position == unlocked.Position);
	CHECK(ordinary.CameraFrame.QuaternionX == unlocked.QuaternionX);
	CHECK(ordinary.CameraFrame.QuaternionY == unlocked.QuaternionY);
	CHECK(ordinary.CameraFrame.QuaternionZ == unlocked.QuaternionZ);
	CHECK(ordinary.CameraFrame.QuaternionW == unlocked.QuaternionW);
}

// One editor taken through Play, Stop, a reopened game, and a second Play with
// two characters. It reads the editor's state and which rows it submitted, never
// a picture, so it needs no `[gpu]` and runs with every suite.
TEST_CASE(
	"Play shows the client's content, camera and bodies, and leaving it refocuses Worlds",
	"[studio][viewports][content][camera][first-person-body][worlds][render]"
) {
	using namespace engine;
	const SavedGameScratch scratch;
	struct ConfigRestore {
		std::filesystem::path Previous = studio::ConfigRoot();
		~ConfigRestore() {
			studio::SetConfigRoot(Previous);
		}
	} restore;
	studio::SetConfigRoot(scratch.Root);
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));
	REQUIRE(studio::ViewportCameraProbe::LoadShippedFlipbook(editor));

	const engine::scene::FlipbookFacts author = studio::ViewportCameraProbe::Flipbook(editor, editor.Active);
	CHECK(author.Side == 8);
	CHECK(author.Frames == studio::ViewportCameraProbe::SHIPPED_FLIPBOOK_FRAMES);
	CHECK(author.FrameRate > 23.0f);
	CHECK(author.FrameRate < 25.0f);

	const WorldId authored = editor.Active;
	const WorldId replica = studio::ViewportCameraProbe::StartPlay(editor);
	const engine::scene::FlipbookFacts client = studio::ViewportCameraProbe::Flipbook(editor, replica);
	CHECK(client.Side == 8);
	CHECK(client.Frames == studio::ViewportCameraProbe::SHIPPED_FLIPBOOK_FRAMES);
	CHECK(client.FrameRate > 23.0f);
	CHECK(client.FrameRate < 25.0f);

	{
		INFO("a replica viewport retains its local camera field of view");
		studio::ViewportCameraProbe::Show(editor, replica);

		// Presenting a client view creates an authority viewer for its surface
		// cameras. Its lens must not replace the replica's runtime camera lens when
		// the authority is the visual world.
		studio::ViewportCameraProbe::Present(editor, 0);
		studio::ViewportCameraProbe::SetReplicaFieldOfView(editor, replica, 0.61f);
		studio::ViewportCameraProbe::SetFieldOfView(editor, 0, 1.19f);

		studio::ViewportCameraProbe::Present(editor, 0);

		CHECK(studio::ViewportCameraProbe::PresentedFieldOfView(editor, 0) == 0.61f);
		CHECK(studio::ViewportCameraProbe::PresentedWorld(editor, 0) == replica);

		// The client image remains on screen until its next round-robin turn. Its
		// overlay must keep the replica camera that produced that image, even after
		// the live replica camera has moved and changed its lens.
		studio::ViewportCameraProbe::SetOverlayRectangle(editor, 0, 40.0f, 20.0f, 800.0f, 400.0f, 1600, 800);
		const studio::PanelProjection recorded = studio::ViewportCameraProbe::Projection(editor, 0);
		glm::vec2 recordedPoint{};
		REQUIRE(recorded.WorldToPanel({1.0f, 0.0f, -10.0f}, recordedPoint));

		studio::ViewportCameraProbe::SetReplicaCamera(
			editor, replica, engine::core::CFrame(engine::core::Vector3{4.0f, 0.0f, 0.0f}), 1.19f
		);
		const studio::PanelProjection overlay = studio::ViewportCameraProbe::Projection(editor, 0);
		glm::vec2 overlayPoint{};
		REQUIRE(overlay.WorldToPanel({1.0f, 0.0f, -10.0f}, overlayPoint));
		CHECK(overlay.Eye == recorded.Eye);
		CHECK(overlayPoint.x == recordedPoint.x);
		CHECK(overlayPoint.y == recordedPoint.y);
	}

	{
		INFO("the viewport's buttons change the picture of a playing client");
		using Probe = studio::ViewportCameraProbe;
		const auto lensOfClient = [&] {
			scene::Camera lens;
			editor.Universe->Enter(replica, [&](const ecs::Store &store) {
				const auto *found = store.Get<scene::Camera>(studio::RuntimeCameraOf(store));
				REQUIRE(found != nullptr);
				lens = *found;
			});
			return lens;
		};
		REQUIRE(Probe::PresentedLens(editor).Projection == scene::CameraProjection::Perspective);
		Probe::ClickViewButton(editor, Probe::ViewButton::Flat);
		CHECK(Probe::Flatness(editor).Flat);
		Probe::Present(editor, 0);
		CHECK(Probe::PresentedWorld(editor, 0) == replica);
		CHECK(Probe::PresentedLens(editor).Projection == scene::CameraProjection::Orthographic);
		CHECK(Probe::PresentedLens(editor).OrthographicSize > 0.0f);
		// The game's own camera is not told.
		CHECK(lensOfClient().Projection == scene::CameraProjection::Perspective);

		// Things behind each other stay behind each other, wherever they are in view.
		const studio::PanelProjection flat = Probe::Projection(editor, 0);
		const core::Vector3 near = flat.Around() + flat.CameraFrame.RightVector();
		glm::vec2 nearPoint{}, farPoint{};
		REQUIRE(flat.WorldToPanel(near, nearPoint));
		REQUIRE(flat.WorldToPanel(near + flat.CameraFrame.LookVector() * 50.0f, farPoint));
		CHECK(glm::length(nearPoint - farPoint) < 0.5f);

		Probe::ClickViewButton(editor, Probe::ViewButton::Flat);
		CHECK_FALSE(Probe::Flatness(editor).Flat);
		Probe::Present(editor, 0);
		CHECK(Probe::PresentedLens(editor).Projection == scene::CameraProjection::Perspective);

		REQUIRE_FALSE(Probe::Render(editor).Wireframe());
		Probe::ClickViewButton(editor, Probe::ViewButton::Wireframe);
		CHECK(Probe::Render(editor).Wireframe());
		CHECK_FALSE(Probe::Flatness(editor).Flat);
		Probe::ClickViewButton(editor, Probe::ViewButton::Wireframe);
		CHECK_FALSE(Probe::Render(editor).Wireframe());
	}

	{
		INFO("stopping the last Play run opens no panel");
		studio::ViewportCameraProbe::Show(editor, authored);
		studio::ViewportCameraProbe::CloseWorldPanels(editor);
		studio::ViewportCameraProbe::Stop(editor);
		CHECK(studio::ViewportCameraProbe::WorldPanelsClosed(editor));
		studio::ViewportCameraProbe::Stop(editor);
		CHECK(studio::ViewportCameraProbe::WorldPanelsClosed(editor));
	}

	{
		INFO("opening a saved game brings Worlds forward, and does not open it");
		const std::filesystem::path game = scratch.Root / "worlds.agame";
		REQUIRE(editor.SaveGame(game));

		studio::ViewportCameraProbe::CloseWorldPanels(editor);
		REQUIRE(editor.OpenGame(game));
		CHECK_FALSE(studio::ViewportCameraProbe::WorldsOpen(editor));
		studio::ViewportCameraProbe::OpenWorlds(editor);
		REQUIRE(editor.OpenGame(game));
		CHECK(studio::ViewportCameraProbe::WorldsFocusedForEditing(editor));
	}

	{
		INFO("Studio first person hides only the displayed player's body");
		const auto authority = editor.Universe->Create({.Name = core::Name("FirstPersonBody")});
		editor.PrepareWorldIn(authority);
		editor.Universe->Enter(authority, [&](ecs::Store &store) {
			const auto observer = scene::AddPlayer(store, "observer", false, 91);
			REQUIRE(observer != ecs::NULL_ENTITY);
			const auto model = scene::LoadCharacter(store, observer);
			const auto *character = store.Get<scene::Character>(model);
			REQUIRE(character != nullptr);
			store.Set(character->Root, scene::Transform{core::CFrame(core::Vector3{0, 0, -3})});
		});
		studio::ViewportCameraProbe::Show(editor, authority);
		const WorldId replica = studio::ViewportCameraProbe::StartPlay(editor);
		studio::ViewportCameraProbe::TickPlay(editor);
		studio::ViewportCameraProbe::Show(editor, replica);
		std::vector<uint64_t> body;
		std::vector<uint64_t> otherBody;
		// Places the eye where the default camera script would: on the drawn head in
		// first person (zero), `distance` behind it otherwise, looking down a little.
		const auto setDistance = [&](float distance) {
			editor.Universe->Enter(replica, [&](ecs::Store &store) {
				const auto *local = store.Resource<scene::LocalPlayer>();
				REQUIRE(local != nullptr);
				const auto *character =
					store.Get<scene::Character>(scene::CharacterOf(store, local->Instance));
				REQUIRE(character != nullptr);
				const auto *active = store.Resource<scene::ActiveCamera>();
				REQUIRE(active != nullptr);
				store.GetMutable<scene::CameraSubject>(active->Entity)->Target = character->Humanoid;
				// Scriptable, so a running camera script leaves this placement alone.
				store.GetMutable<scene::Camera>(active->Entity)->Type = scene::CameraType::Scriptable;
				REQUIRE(scene::CameraSubjectRoot(store, active->Entity) == character->Root);
				core::CFrame root;
				REQUIRE(scene::RenderFrameOf(store, character->Root, root));
				const core::CFrame orientation = core::CFrame::Angles(-.8f, 0, 0);
				const core::Vector3 head = root.Position + root.UpVector() * 1.5f;
				store.Set(
					active->Entity,
					scene::Transform{
						core::CFrame(head - orientation.LookVector() * distance, orientation.Rotation())
					}
				);
			});
		};
		setDistance(5);
		const auto classic = studio::ViewportCameraProbe::BodyVisibility(editor);
		REQUIRE(classic.Valid);
		editor.Universe->Enter(replica, [&](const ecs::Store &store) {
			const auto *active = store.Resource<scene::ActiveCamera>();
			REQUIRE(active != nullptr);
			const auto root = scene::CameraSubjectRoot(store, active->Entity);
			REQUIRE(root != ecs::NULL_ENTITY);
			const auto *drawn = store.Resource<render::DrawList>();
			REQUIRE(drawn != nullptr);
			const auto observer = store.FindFirstChild(scene::PlayersOf(store), "observer");
			const auto *other = store.Get<scene::Character>(scene::CharacterOf(store, observer));
			REQUIRE(other != nullptr);
			for (const auto &row : drawn->Instances) {
				if (row.Variant != 0) continue;
				if (row.Rig == root.Id || row.Source == root.Id) body.push_back(row.Source);
				if (row.Rig == other->Root.Id || row.Source == other->Root.Id)
					otherBody.push_back(row.Source);
			}
		});
		REQUIRE_FALSE(body.empty());
		REQUIRE_FALSE(otherBody.empty());
		const auto submittedBody = [&](const render::VisibilitySnapshot &snapshot,
									   const std::vector<uint64_t> &entities) {
			size_t count = 0;
			for (const auto &row : snapshot.Observations) {
				if (std::find(entities.begin(), entities.end(), row.Entity) == entities.end()) continue;
				if (row.State == render::VisibilityState::SubmittedOpaqueOrMasked ||
					row.State == render::VisibilityState::SubmittedBlended ||
					row.State == render::VisibilityState::GpuIndirectCandidate)
					++count;
			}
			return count;
		};
		CHECK(submittedBody(classic, body) > 0);
		setDistance(0);
		const auto first = studio::ViewportCameraProbe::BodyVisibility(editor);
		REQUIRE(first.Valid);
		CHECK(submittedBody(first, body) == 0);
		CHECK(submittedBody(first, otherBody) > 0);
		setDistance(5);
		const auto restored = studio::ViewportCameraProbe::BodyVisibility(editor);
		REQUIRE(restored.Valid);
		CHECK(submittedBody(restored, body) > 0);
	}
}

TEST_CASE(
	"viewport render targets keep the panel aspect within their ceilings",
	"[studio][viewports][render][overlay]"
) {
	SECTION("viewport target ceilings preserve the panel aspect") {
		const studio::ViewportTargetSize wide = ResolveViewportTargetSize(3200, 1200, 0, 0, 1920, 1080);
		CHECK(wide.Width == 1920);
		CHECK(wide.Height == 720);

		const studio::ViewportTargetSize tall = ResolveViewportTargetSize(900, 2400, 0, 0, 1920, 1080);
		CHECK(tall.Width == 405);
		CHECK(tall.Height == 1080);

		const studio::ViewportTargetSize unbounded =
			ResolveViewportTargetSize(UINT32_MAX, UINT32_MAX, 0, 0, 0, 0);
		CHECK(unbounded.Width == UINT32_MAX);
		CHECK(unbounded.Height == UINT32_MAX);
	}

	SECTION("crossing either viewport ceiling scales both axes together") {
		const studio::ViewportTargetSize horizontal = ResolveViewportTargetSize(2400, 720, 0, 0, 1920, 1080);
		CHECK(horizontal.Width == 1920);
		CHECK(horizontal.Height == 576);

		const studio::ViewportTargetSize vertical = ResolveViewportTargetSize(720, 1350, 0, 0, 1920, 1080);
		CHECK(vertical.Width == 576);
		CHECK(vertical.Height == 1080);
	}

	SECTION("explicit camera image sizes remain one bounded pair") {
		const studio::ViewportTargetSize capture =
			ResolveViewportTargetSize(800, 600, 4000, 1000, 1920, 1080);
		CHECK(capture.Width == 1920);
		CHECK(capture.Height == 480);

		// An incomplete override is ignored as a pair, matching Camera's contract.
		const studio::ViewportTargetSize incomplete =
			ResolveViewportTargetSize(800, 600, 4000, 0, 1920, 1080);
		CHECK(incomplete.Width == 800);
		CHECK(incomplete.Height == 600);
	}

	SECTION("each viewport resolves its own target extent") {
		const studio::ViewportTargetSize left = ResolveViewportTargetSize(1050, 507, 0, 0, 1920, 1080);
		const studio::ViewportTargetSize right = ResolveViewportTargetSize(729, 674, 0, 0, 1920, 1080);

		CHECK(left.Width == 1050);
		CHECK(left.Height == 507);
		CHECK(right.Width == 729);
		CHECK(right.Height == 674);
	}

	SECTION("wireframe toggle sits below the viewport direction gizmo") {
		const studio::ViewportDirectionControls controls =
			ResolveViewportDirectionControls(100.0f, 50.0f, 800.0f, 1.0f);

		CHECK(controls.CentreX == 852.0f);
		CHECK(controls.CentreY == 98.0f);
		CHECK(controls.WireframeTop > controls.CentreY + controls.Radius);
		CHECK((controls.WireframeLeft + controls.WireframeRight) * 0.5f == controls.CentreX);
		CHECK(controls.WireframeRight - controls.WireframeLeft == 88.0f);
		CHECK(controls.WireframeBottom - controls.WireframeTop == 24.0f);
		CHECK(controls.WireframeContains(controls.CentreX, controls.WireframeTop));
		CHECK_FALSE(controls.WireframeContains(controls.WireframeRight + 1.0f, controls.WireframeTop));
	}

	SECTION("the flat view toggle sits below the wireframe one") {
		const studio::ViewportDirectionControls controls =
			ResolveViewportDirectionControls(100.0f, 50.0f, 800.0f, 1.0f);
		CHECK(controls.FlatTop > controls.WireframeBottom);
		CHECK(controls.FlatContains(controls.CentreX, controls.FlatTop + 24.0f));
		CHECK_FALSE(controls.FlatContains(controls.CentreX, controls.FlatTop + 25.0f));
		CHECK_FALSE(controls.FlatContains(controls.CentreX, controls.WireframeBottom));
	}

	SECTION("a flat view keeps what it looks at, from every side and back") {
		using namespace engine;
		using studio::ViewportSide;
		constexpr float FOV = 1.0f;
		const core::CFrame start(core::Vector3{3, 4, 5}, core::CFrame::Angles(-0.4f, 0.7f, 0).Rotation());
		const core::Vector3 aimed = start.Position + start.LookVector() * 12.0f;
		studio::ViewportFlatness flatness;
		scene::Camera lens;
		lens.FieldOfViewRadians = FOV;
		core::CFrame pose = start;

		// A view that is not flat changes nothing.
		flatness.Apply(lens, 200.0f);
		CHECK(lens.Projection == scene::CameraProjection::Perspective);
		CHECK(flatness.Eye(pose, 200.0f).Position == pose.Position);
		flatness.Leave(pose, FOV);
		CHECK(pose.Position == start.Position);

		const auto across = [&](const core::CFrame &eye, const scene::Camera &through) {
			const glm::mat4 matrix = scene::ResolveCamera(eye, through, 1.5f).ViewProjection;
			const core::Vector3 side = aimed + eye.RightVector() * 2.0f;
			const glm::vec4 clip = matrix * glm::vec4(side.X, side.Y, side.Z, 1);
			return glm::vec3(clip) / clip.w;
		};
		const glm::vec3 before = across(pose, lens);
		flatness.Enter(pose, 12.0f, FOV);
		CHECK((pose.Position - aimed).Magnitude() < 1e-4f);
		flatness.Apply(lens, 200.0f);
		CHECK(lens.Projection == scene::CameraProjection::Orthographic);
		CHECK(scene::ValidLens(lens));
		const glm::vec3 after = across(flatness.Eye(pose, 200.0f), lens);
		CHECK(after.x == Catch::Approx(before.x).epsilon(1e-3));
		CHECK(after.y == Catch::Approx(before.y).margin(1e-3));
		// As much is drawn behind the point as in front of it.
		CHECK(after.z == Catch::Approx(0.5f).margin(1e-2));

		struct Side {
			ViewportSide From;
			core::Vector3 Look, Up;
		};
		const std::array SIDES{
			Side{ViewportSide::Top, {0, -1, 0}, {0, 0, -1}},
			Side{ViewportSide::Bottom, {0, 1, 0}, {0, 0, 1}},
			Side{ViewportSide::Front, {0, 0, 1}, {0, 1, 0}},
			Side{ViewportSide::Back, {0, 0, -1}, {0, 1, 0}},
			Side{ViewportSide::Left, {1, 0, 0}, {0, 1, 0}},
			Side{ViewportSide::Right, {-1, 0, 0}, {0, 1, 0}},
			Side{ViewportSide::Isometric, core::Vector3{-1, -1, -1}.Unit(), core::Vector3{-1, 2, -1}.Unit()},
		};
		for (const Side &side : SIDES) {
			CAPTURE(static_cast<int>(side.From));
			const studio::ViewportCameraPose faced = studio::FaceSide(aimed, side.From);
			CHECK((faced.Frame.LookVector() - side.Look).Magnitude() < 1e-4f);
			CHECK((faced.Frame.UpVector() - side.Up).Magnitude() < 1e-4f);
			CHECK((faced.Frame.Position - aimed).Magnitude() < 1e-4f);
		}

		const float height = flatness.Height;
		flatness.Zoom(1.0f);
		CHECK(flatness.Height < height);
		flatness.Zoom(-1.0f);
		CHECK(flatness.Height == Catch::Approx(height));
		flatness.Leave(pose, FOV);
		CHECK((pose.Position - start.Position).Magnitude() < 1e-3f);
	}

	SECTION("wireframe toggle follows Studio interface scale") {
		const studio::ViewportDirectionControls controls =
			ResolveViewportDirectionControls(0.0f, 0.0f, 1000.0f, 2.0f);

		CHECK(controls.Radius == 56.0f);
		CHECK(controls.WireframeRight - controls.WireframeLeft == 176.0f);
		CHECK(controls.WireframeBottom - controls.WireframeTop == 48.0f);
	}
}

TEST_CASE("a world on screen is found again and a pinned panel is never taken", "[studio][viewports]") {
	SECTION("a world already on screen is found rather than opened twice") {
		const std::array<PanelView, 2> panels{PanelView{CLIENT, true}, PanelView{OTHER, true}};

		// The extra that is pinned to it. Index 1 here is panel 2, which is the
		// numbering `Editor::ExtraAt` uses and the one an off-by-one would swap.
		CHECK(ChooseViewportFor(CLIENT, SCENE, true, panels) == 1);
		CHECK(ChooseViewportFor(OTHER, SCENE, true, panels) == 2);

		// The main panel, which is not pinned to anything - it draws the active
		// scene, so "showing SCENE" is a fact about `mainWorld` rather than about
		// the panel.
		CHECK(ChooseViewportFor(SCENE, SCENE, true, panels) == 0);

		// **Closed and it is still the panel this world belongs in.** A server view
		// shut from its title bar comes back as the main panel rather than as an
		// extra pinned over the top of it, which is the whole reason the closed case
		// is separate from the free-panel search below.
		CHECK(ChooseViewportFor(SCENE, SCENE, false, panels) == 0);

		// And nothing has a panel for a world that is not one.
		CHECK(ChooseViewportFor(WorldId{}, SCENE, true, panels) == NO_VIEWPORT);
	}

	SECTION("a panel somebody pinned is never taken") {
		// One free panel: closed. A closed panel is free whatever it is pinned to -
		// nobody is looking at it.
		const std::array<PanelView, 3> panels{
			PanelView{OTHER, true}, PanelView{CLIENT, false}, PanelView{SCENE, true}
		};

		// **Not panel 1 and not panel 3**, which are showing scenes of their own,
		// and not the main panel, which is showing a third.
		CHECK(ChooseViewportFor(WorldId{7}, SCENE, true, panels) == 2);

		// An open panel following the active scene rather than pinned to one is
		// free too: nobody has said it must show anything in particular.
		const std::array<PanelView, 2> loose{PanelView{OTHER, true}, PanelView{WorldId{}, true}};
		CHECK(ChooseViewportFor(CLIENT, SCENE, true, loose) == 2);

		// With every panel spoken for the honest answer is "make one" rather than
		// evicting somebody - `Editor::ShowWorldInViewport` is what mints it.
		const std::array<PanelView, 2> full{PanelView{OTHER, true}, PanelView{CLIENT, true}};
		CHECK(ChooseViewportFor(WorldId{7}, SCENE, true, full) == NO_VIEWPORT);

		// Including when there are no extras at all, which is what a fresh editor
		// with one panel open looks like.
		CHECK(ChooseViewportFor(CLIENT, SCENE, true, std::span<const PanelView>{}) == NO_VIEWPORT);
	}
}

TEST_CASE(
	"each viewport owns its game UI at its logical size and preview profile", "[studio][viewports][gui]"
) {
	SECTION("game UI uses each panel's logical size instead of its GPU allocation") {
		const studio::ViewportCanvas left = CanvasForViewport(12.0f, 30.0f, 841.0f, 674.0f, 432.0f, 367.0f);
		CHECK(left.Width == 841.0f);
		CHECK(left.Height == 674.0f);
		CHECK(left.PointerX == 420.0f);
		CHECK(left.PointerY == 337.0f);

		const studio::ViewportCanvas right =
			CanvasForViewport(853.0f, 30.0f, 729.0f, 674.0f, 1217.5f, 367.0f);
		CHECK(right.Width == 729.0f);
		CHECK(right.Height == 674.0f);
		CHECK(right.PointerX == 364.5f);
		CHECK(right.PointerY == 337.0f);
	}

	SECTION("each viewport has an explicit game UI owner") {
		// Two edit viewports may both author the template. A client viewport owns
		// its PlayerGui, while the running server view has neither UI nor input.
		CHECK(ViewportGuiSourceFor(false, false) == ViewportGuiSource::StarterGui);
		CHECK(ViewportGuiSourceFor(false, true) == ViewportGuiSource::PlayerGui);
		CHECK(ViewportGuiSourceFor(true, false) == ViewportGuiSource::None);
		CHECK(ViewportGuiSourceFor(true, true) == ViewportGuiSource::PlayerGui);
	}

	SECTION("GUI preview profiles resolve viewer-local screen metrics") {
		studio::GuiPreviewSettings phone;
		phone.Device.Select(*studio::FindDevicePreset("phone-notch"));
		phone.InterfaceScale = 1.5f;
		phone.TextScale = 1.25f;
		const engine::gui::Screen screen = studio::ResolveGuiPreviewScreen(phone, 800.0f, 600.0f);
		CHECK(screen.Width == 390.0f);
		CHECK(screen.Height == 844.0f);
		CHECK(screen.SafeArea.Top == 47.0f);
		CHECK(screen.InterfaceScale == 1.5f);
		CHECK(screen.TextScale == 1.25f);
		CHECK(phone.State == studio::GuiPreviewState::None);
		studio::GuiPreviewSettings secondViewport;
		secondViewport.State = studio::GuiPreviewState::Pressed;
		CHECK(phone.State == studio::GuiPreviewState::None);
		CHECK(secondViewport.State == studio::GuiPreviewState::Pressed);
	}
}

TEST_CASE(
	"Studio demo import mounts a portable client camera companion", "[studio][viewports][demo-camera][gpu]"
) {
	using namespace engine;
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));
	const auto demo = examples::DemosLoader().Find(examples::DemoKind::Script, "Materials.luau");
	REQUIRE(demo.has_value());
	REQUIRE(studio::ViewportCameraProbe::AddDemo(editor, *demo));
	editor.Universe->Enter(editor.Active, [&](const ecs::Store &store) {
		const auto starter = store.FindFirstRoot("StarterPlayer");
		const auto templates = store.FindFirstChild(starter, "StarterPlayerScripts");
		const auto companion = store.FindFirstChild(templates, "DemoCamera");
		REQUIRE(companion != ecs::NULL_ENTITY);
		CHECK(store.ClassOf(companion) == script::LocalScriptClass());
		CHECK_FALSE(ecs::Store::IsPredicted(companion));
		const core::Name source("examples/Materials/Materials.client.luau");
		CHECK(script::ActiveSourceOf(store, companion) == source);
		const auto *cache = store.Resource<script::SourceCache>();
		REQUIRE(cache != nullptr);
		const auto *text = cache->Find(source);
		REQUIRE(text != nullptr);
		CHECK(text->find("PublishedCamera") != std::string::npos);
	});
	const WorldId replica = studio::ViewportCameraProbe::StartPlay(editor);
	// The hall's procedural maps take a few frames of link budget to reach the
	// replica. The companion copy arrives with them and publishes its camera on
	// a later tick, so play runs until that camera is current.
	for (int round = 0; round < 12; ++round) {
		studio::ViewportCameraProbe::TickPlay(editor);
		bool published = false;
		editor.Universe->Enter(replica, [&](const ecs::Store &store) {
			const auto camera = studio::RuntimeCameraOf(store);
			published =
				camera != ecs::NULL_ENTITY && store.InstanceNameOf(camera) == core::Name("MaterialsCamera");
		});
		if (published) break;
	}
	const auto &link = *editor.Runs.back().Links.front();
	editor.Universe->Enter(link.AuthorityWorld(), [&](const ecs::Store &store) {
		const auto starter = store.FindFirstRoot("StarterPlayer");
		const auto templates = store.FindFirstChild(starter, "StarterPlayerScripts");
		const auto source = store.FindFirstChild(templates, "DemoCamera");
		const auto scripts = store.FindFirstChild(link.Player(), "PlayerScripts");
		const auto copy = store.FindFirstChild(scripts, "DemoCamera");
		for (const auto companion : {source, copy}) {
			REQUIRE(companion != ecs::NULL_ENTITY);
			ecs::AttributeValue name;
			REQUIRE(ecs::GetAttribute(store, companion, core::Name("Name"), name));
			CHECK(name.Type == ecs::PropertyType::String);
			CHECK(name.String == "MaterialsCamera");
			ecs::AttributeValue pose;
			REQUIRE(ecs::GetAttribute(store, companion, core::Name("CFrame"), pose));
			CHECK(pose.Type == ecs::PropertyType::CFrame);
		}
	});
	editor.Universe->Enter(replica, [&](const ecs::Store &store) {
		const auto *local = store.Resource<scene::LocalPlayer>();
		REQUIRE(local != nullptr);
		const auto scripts = store.FindFirstChild(local->Instance, "PlayerScripts");
		const auto companion = store.FindFirstChild(scripts, "DemoCamera");
		REQUIRE(companion != ecs::NULL_ENTITY);
		ecs::AttributeValue name;
		REQUIRE(ecs::GetAttribute(store, companion, core::Name("Name"), name));
		CHECK(name.Type == ecs::PropertyType::String);
		CHECK(name.String == "MaterialsCamera");
		ecs::AttributeValue pose;
		REQUIRE(ecs::GetAttribute(store, companion, core::Name("CFrame"), pose));
		CHECK(pose.Type == ecs::PropertyType::CFrame);
		const auto camera = studio::RuntimeCameraOf(store);
		REQUIRE(camera != ecs::NULL_ENTITY);
		CHECK(store.InstanceNameOf(camera) == core::Name("MaterialsCamera"));
		CHECK(ecs::Store::IsPredicted(camera));
		CHECK(ecs::IsClientLocalInstance(store, camera));
		CHECK(store.ParentOf(camera) == scene::WorkspaceOf(store));
	});
	studio::ViewportCameraProbe::Stop(editor);
	editor.Shutdown();
}

TEST_CASE("a demo of several worlds comes, plays and stops whole", "[studio][viewports][demo-worlds][gpu]") {
	using namespace engine;
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));
	const auto demo = examples::DemosLoader().Find(examples::DemoKind::Script, "WormholeLoop.luau");
	REQUIRE(demo.has_value());
	REQUIRE(studio::ViewportCameraProbe::AddDemo(editor, *demo));
	const WorldId one = editor.Universe->Find(core::Name("loop.one"));
	const WorldId two = editor.Universe->Find(core::Name("loop.two"));
	REQUIRE(one.IsValid());
	REQUIRE(two.IsValid());
	CHECK(editor.Active == one);
	// A second copy under other names would have doorways that lead nowhere.
	CHECK_FALSE(studio::ViewportCameraProbe::AddDemo(editor, *demo));

	const auto mouths = [&editor](WorldId world) {
		size_t found = 0;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			store.Each<const scene::Wormhole>([&](ecs::Entity, const scene::Wormhole &) { found++; });
		});
		return found;
	};
	studio::ViewportCameraProbe::SetRunMode(editor, one, studio::RunMode::Play);
	studio::ViewportCameraProbe::TickPlay(editor);
	CHECK(studio::ViewportCameraProbe::ModeOf(editor, one) == studio::RunMode::Play);
	CHECK(studio::ViewportCameraProbe::ModeOf(editor, two) == studio::RunMode::Server);
	CHECK(mouths(one) > 0);
	CHECK(mouths(two) > 0);

	studio::ViewportCameraProbe::SetRunMode(editor, one, studio::RunMode::Edit);
	CHECK(studio::ViewportCameraProbe::ModeOf(editor, one) == studio::RunMode::Edit);
	CHECK(studio::ViewportCameraProbe::ModeOf(editor, two) == studio::RunMode::Edit);
	editor.Shutdown();
}

TEST_CASE(
	"Insert Object under the server's panel in Play shows on the client",
	"[studio][viewports][playergui][gpu]"
) {
	using namespace engine;
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));
	editor.Universe->Enter(editor.Active, [&](ecs::Store &store) {
		const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Server Controls");
		REQUIRE(store.SetParent(screen, store.FindFirstRoot("StarterGui")));
		const auto panel = store.CreateInstance(gui::GuiClass("Frame"), "Server Panel");
		REQUIRE(store.SetParent(panel, screen));
	});
	const WorldId replica = studio::ViewportCameraProbe::StartPlay(editor);
	studio::ViewportCameraProbe::TickPlay(editor);
	// The explorer lists the server's panel beside the client's copy; the
	// author selects the server's Frame, as a person reproducing the bug did.
	ecs::Entity sourceFrame;
	editor.Universe->Enter(replica, [&](const ecs::Store &store) {
		const auto *local = store.Resource<scene::LocalPlayer>();
		REQUIRE(local != nullptr);
		const auto playerGui = store.FindFirstChild(local->Instance, "PlayerGui");
		store.EachChild(playerGui, [&](ecs::Entity child) {
			if (!ecs::IsClientLocalInstance(store, child) &&
				store.InstanceNameOf(child) == core::Name("Server Controls"))
				sourceFrame = store.FindFirstChild(child, "Server Panel");
		});
	});
	REQUIRE(sourceFrame != ecs::NULL_ENTITY);
	const auto button =
		studio::ViewportCameraProbe::Insert(editor, replica, gui::GuiClass("ImageButton"), sourceFrame);
	REQUIRE(button != ecs::NULL_ENTITY);
	studio::ViewportCameraProbe::TickPlay(editor);
	editor.Universe->Enter(replica, [&](ecs::Store &store) {
		REQUIRE(store.Alive(button));
		CHECK(store.ParentOf(button) == gui::FindPlayerGuiCopy(store, sourceFrame));
		gui::CompileRequest request;
		request.Display.Width = 1280.0f;
		request.Display.Height = 720.0f;
		gui::Compiled compiled;
		REQUIRE(compiled.Rebuild(store, request));
		CHECK(std::ranges::any_of(compiled.Commands().Commands, [&](const gui::DrawCommand &command) {
			return command.Source == button;
		}));
	});
	studio::ViewportCameraProbe::Stop(editor);
	editor.Shutdown();
}

// A Play client's world has a new name on every Play, so what the renderer files under it
// is unreachable after Stop and only takes the card's memory.
TEST_CASE("Stop gives back what the renderer held for the run's worlds", "[studio][viewports][worlds][gpu]") {
	using namespace engine;
	using Probe = studio::ViewportCameraProbe;
	studio::Editor editor;
	REQUIRE(Probe::Initialise(editor, 1));
	const core::Name mesh("run.mesh"), picture("run.picture");
	const core::Name authored = editor.Universe->NameOf(editor.Active);
	for (int cycle = 0; cycle < 2; ++cycle) {
		INFO("Play/Stop cycle " << cycle);
		const auto replica = Probe::StartPlay(editor);
		REQUIRE(replica.IsValid());
		const core::Name played = editor.Universe->NameOf(replica);
		REQUIRE(played != authored);
		for (const core::Name owner : {authored, played, core::Name()}) {
			REQUIRE(
				Probe::Render(editor).AddMesh(mesh, assets::MakeBuiltin(assets::BuiltinMesh::Cube), owner)
			);
			REQUIRE(
				Probe::Render(editor).AddTexture(
					picture, assets::MakeBuiltin(assets::BuiltinTexture::Checker), owner
				)
			);
		}
		Probe::Stop(editor);
		for (const core::Name owner : {authored, played}) {
			INFO("world " << owner.Text());
			CHECK(Probe::Render(editor).MeshRevision(mesh, owner) == 0);
			CHECK(Probe::Render(editor).TextureHandle(picture, owner) == nullptr);
		}
		// Shared content belongs to no world and stays.
		CHECK(Probe::Render(editor).MeshRevision(mesh) != 0);
		CHECK(Probe::Render(editor).TextureHandle(picture) != nullptr);
	}
	editor.Shutdown();
}

TEST_CASE(
	"repeated Play restores authored content after viewport camera handles remint",
	"[studio][viewports][camera][worlds][gpu]"
) {
	using namespace engine;
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));
	const core::Name worldName = editor.Universe->NameOf(editor.Active);
	studio::ViewportCameraProbe::CreateTwo(editor, editor.Active);

	// Authored children and the world camera survive Stop's store rebuild.
	editor.Universe->Enter(editor.Active, [&](ecs::Store &store) {
		for (int index = 0; index < 24; ++index) {
			const auto part = store.CreateInstance(scene::PartClass(), "Authored" + std::to_string(index));
			REQUIRE(part != ecs::NULL_ENTITY);
			REQUIRE(store.SetParent(part, scene::WorkspaceOf(store)));
		}
	});

	for (int cycle = 0; cycle < 3; ++cycle) {
		INFO("Play/Stop cycle " << cycle);
		REQUIRE(studio::ViewportCameraProbe::StartPlay(editor).IsValid());
		editor.Universe->Enter(editor.Active, [&](ecs::Store &store) {
			size_t cameras = 0;
			store.Each<const scene::Camera>([&](ecs::Entity entity, const scene::Camera &) {
				if (store.ClassOf(entity) != scene::WorldCameraClass()) return;
				++cameras;
				CHECK(store.ParentOf(entity) == scene::WorkspaceOf(store));
			});
			CHECK(cameras == 1);
		});
		studio::ViewportCameraProbe::Stop(editor);
		const WorldId restored = editor.Universe->Find(worldName);
		REQUIRE(restored.IsValid());
		studio::ViewportCameraProbe::Show(editor, restored);
		const auto cameras = studio::ViewportCameraProbe::CreateTwo(editor, restored);
		editor.Universe->Enter(restored, [&](const ecs::Store &store) {
			for (const auto camera : cameras) {
				REQUIRE(store.Get<scene::Camera>(camera) != nullptr);
				CHECK_FALSE(store.Has<scene::TransientComponent>(camera));
				CHECK(store.ParentOf(camera) == scene::WorkspaceOf(store));
			}
			CHECK(RuntimeCameraOf(store) == cameras[1]);
			for (int index = 0; index < 24; ++index) {
				const auto part =
					store.FindFirstChild(scene::WorkspaceOf(store), "Authored" + std::to_string(index));
				REQUIRE(part != ecs::NULL_ENTITY);
				CHECK(store.Get<scene::Camera>(part) == nullptr);
			}
		});
	}
	editor.Shutdown();
}

TEST_CASE(
	"retained viewport opportunities collect cache hits with diagnostics hidden",
	"[studio][viewports][cache][gpu]"
) {
	SavedGameScratch scratch;
	const auto previous = studio::ConfigRoot();
	struct Restore {
		std::filesystem::path Previous;
		~Restore() {
			studio::SetConfigRoot(Previous);
		}
	} restore{previous};
	studio::SetConfigRoot(scratch.Root);
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));
	// The first picture is new whatever its rows are, so they are signed from the second on.
	for (int frame = 0; frame < 2; ++frame)
		(void)studio::ViewportCameraProbe::BodyVisibility(editor);
	studio::ViewportCameraProbe::RetainCacheImages(editor);
	const auto before = studio::ViewportCameraProbe::CacheProfile(editor);
	for (size_t opportunity = 0; opportunity < 4; opportunity++)
		studio::ViewportCameraProbe::Present(editor, 0);
	const auto hidden = studio::ViewportCameraProbe::CacheProfile(editor);
	CHECK_FALSE(hidden.LastDamage().Any());
	for (size_t index = 0; index < hidden.Activities().size(); index++) {
		if (hidden.Activities()[index].Last != engine::render::PresentationCacheActivity::Decision::Hit)
			continue;
		CHECK(hidden.Activities()[index].Hits == before.Activities()[index].Hits + 4);
		CHECK(hidden.Activities()[index].Writes == before.Activities()[index].Writes);
	}
	studio::ViewportCameraProbe::CachePage(editor, true);
	studio::ViewportCameraProbe::Present(editor, 0);
	const auto visible = studio::ViewportCameraProbe::CacheProfile(editor);
	const size_t scene = static_cast<size_t>(engine::render::PresentationCacheLayer::SceneImage);
	CHECK(visible.Activities()[scene].Hits == hidden.Activities()[scene].Hits + 1);
	CHECK(visible.Activities()[scene].Writes == hidden.Activities()[scene].Writes);
}

// The rows are read only where nothing else of a panel's picture moved, so what else moves is
// kept for each panel by itself.
TEST_CASE("a still panel is drawn again when nothing but a part moves", "[studio][viewports][cache][gpu]") {
	using Probe = studio::ViewportCameraProbe;
	SavedGameScratch scratch;
	const auto previous = studio::ConfigRoot();
	struct Restore {
		std::filesystem::path Previous;
		~Restore() {
			studio::SetConfigRoot(Previous);
		}
	} restore{previous};
	studio::SetConfigRoot(scratch.Root);
	studio::Editor editor;
	REQUIRE(Probe::Initialise(editor, 2));
	Probe::ShowSecondWorld(editor);
	const engine::ecs::Entity part = Probe::StandPart(editor);
	Probe::SetMainTarget(editor, 96, 96);
	// Drawn for a picture, so every frame is finished and counts, and says honestly whether
	// its objects moved.
	const auto redrawn = [&] {
		Probe::Present(editor, 0);
		return Probe::CacheProfile(editor).LastDamage().Objects;
	};
	const auto place = [&](float x) { Probe::PlacePart(editor, part, {x, 0.0f, -10.0f}); };
	for (int frame = 0; frame < 4; ++frame) {
		(void)redrawn();
		Probe::Present(editor, 1);
	}
	CHECK_FALSE(redrawn());

	place(0.5f);
	CHECK(redrawn());
	CHECK_FALSE(redrawn());

	// Another panel whose camera moves takes nothing from it.
	for (int frame = 0; frame < 3; ++frame) {
		Probe::SetFieldOfView(editor, 1, 0.7f + 0.1f * static_cast<float>(frame));
		Probe::Present(editor, 1);
		CHECK_FALSE(redrawn());
	}
	place(1.0f);
	CHECK(redrawn());
	(void)redrawn();
	Probe::Present(editor, 1);

	// With a window, two still panels of two worlds leave each other's picture alone.
	Probe::RetainCacheImages(editor);
	const uint64_t drawn = Probe::PicturesDrawn(editor);
	for (int frame = 0; frame < 3; ++frame)
		for (const size_t viewport : {0, 1})
			Probe::Present(editor, viewport);
	CHECK(Probe::PicturesDrawn(editor) == drawn);
	CHECK_FALSE(Probe::CacheProfile(editor).LastDamage().Any());
}

// Whoever types a shader in Studio goes on typing while it compiles. It reads the programs the
// editor drew with, never a picture, so it needs no `[gpu]`.
TEST_CASE(
	"Studio draws the last shader while the edited one compiles, and waits for it in a picture",
	"[studio][viewports][shaders]"
) {
	using namespace engine;
	using Probe = studio::ViewportCameraProbe;
	const SavedGameScratch scratch;
	struct ConfigRestore {
		std::filesystem::path Previous = studio::ConfigRoot();
		~ConfigRestore() {
			studio::SetConfigRoot(Previous);
		}
	} restore;
	studio::SetConfigRoot(scratch.Root);
	studio::Editor editor;
	REQUIRE(Probe::Initialise(editor, 1));
	const WorldId world = editor.Active;
	const core::Name name("Typed");
	ecs::Entity shader;
	const auto type = [&](const std::string &colour) {
		const std::string text = "void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
								 "	DefaultSurface(i, o);\n"
								 "	o.Albedo = " +
								 colour + ";\n}\n";
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			REQUIRE(scene::SetShaderSource(store, shader, text));
		});
	};
	editor.Universe->Enter(world, [&](ecs::Store &store) {
		shader = store.CreateInstance(scene::ShaderScriptClass(), "Typed");
		store.SetParent(shader, scene::WorkspaceOf(store));
		const auto part = store.CreateInstance(scene::PartClass(), "Wall");
		store.SetParent(part, scene::WorkspaceOf(store));
		const auto material = store.CreateInstance(scene::MaterialClass(), "Paint");
		store.GetMutable<scene::MaterialRef>(material)->Shader = name;
		store.SetParent(material, part);
	});
	const auto until = [] { return std::chrono::steady_clock::now() + std::chrono::seconds(20); };
	type("vec3(1, 0, 0)");
	// A window does not wait for a first text either: the engine's own surface stands in for it.
	Probe::PresentWindowed(editor, world, true);
	CHECK(Probe::DrawnShader(editor, world, name).empty());
	for (const auto end = until();
		 Probe::DrawnShader(editor, world, name).empty() && std::chrono::steady_clock::now() < end;)
		Probe::PresentWindowed(editor, world, true);
	const auto red = Probe::DrawnShader(editor, world, name);
	REQUIRE_FALSE(red.empty());

	// The frame that finds the edit draws the last one, and a later frame the new one.
	type("vec3(0, 1, 0)");
	Probe::PresentWindowed(editor, world, true);
	CHECK(Probe::DrawnShader(editor, world, name) == red);
	for (const auto end = until();
		 Probe::DrawnShader(editor, world, name) == red && std::chrono::steady_clock::now() < end;)
		Probe::PresentWindowed(editor, world, true);
	const auto green = Probe::DrawnShader(editor, world, name);
	CHECK(green != red);
	CHECK_FALSE(green.empty());

	// A picture shows the shader as it is written.
	type("vec3(1, 0, 0)");
	Probe::PresentWindowed(editor, world, false);
	CHECK(Probe::DrawnShader(editor, world, name) == red);
	editor.Shutdown();
}

TEST_CASE(
	"Studio runs imported demos in their authored VM and refuses a mixed script world",
	"[studio][scripts][language][gpu]"
) {
	using namespace engine;
	const SavedGameScratch scratch;
	struct ConfigRestore {
		std::filesystem::path Previous = studio::ConfigRoot();
		~ConfigRestore() {
			studio::SetConfigRoot(Previous);
		}
	} restore;
	studio::SetConfigRoot(scratch.Root);
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));
	for (const std::string_view file : {"ForestVillage.luau", "ForestVillage.js"}) {
		INFO(file);
		const auto demo = examples::DemosLoader().Find(examples::DemoKind::Script, file);
		REQUIRE(demo.has_value());
		REQUIRE(studio::ViewportCameraProbe::AddDemo(editor, *demo));
		const auto language = script::LanguageOf(file);
		editor.Universe->Enter(editor.Active, [&](const ecs::Store &store) {
			const auto service = store.FindFirstRoot("ServerScriptService");
			const auto instance = store.FindFirstChild(service, "ForestVillageScene");
			REQUIRE(instance != ecs::NULL_ENTITY);
			CHECK(script::ActiveLanguageOf(store, instance) == language);
			CHECK(
				script::ActiveSourceOf(store, instance) ==
				core::Name(std::string("examples/ForestVillage/") + std::string(file))
			);
		});
		for (size_t run = 0; run < 2; ++run) {
			REQUIRE(studio::ViewportCameraProbe::StartServer(editor));
			REQUIRE(editor.Runs.size() == 1);
			REQUIRE(editor.Runs.front().Runtime != nullptr);
			CHECK(editor.Runs.front().Runtime->Which() == language);
			CHECK(editor.Runs.front().Runtime->LastError().empty());
			editor.Universe->Enter(editor.Active, [&](ecs::Store &store) {
				const auto *published = store.Resource<script::ProceduralPublished>();
				REQUIRE(published != nullptr);
				CHECK(published->Regions.size() == 2);
				CHECK(store.CountMatching<script::ProceduralSceneRegion>() == 2);
			});
			studio::ViewportCameraProbe::Stop(editor);
			CHECK(editor.Runs.empty());
			editor.Universe->Enter(editor.Active, [&](ecs::Store &store) {
				CHECK(store.CountMatching<script::ProceduralSceneRegion>() == 0);
			});
		}
	}

	// The JavaScript demo world is still active. A Luau script in it makes it mixed.
	size_t cameras = 0;
	editor.Universe->Enter(editor.Active, [&](ecs::Store &store) {
		const auto extra = script::MakeScript(store, "mixed-extra.luau", "MixedExtra");
		REQUIRE(extra != ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(extra, store.FindFirstRoot("ServerScriptService")));
		auto cache = *store.Resource<script::SourceCache>();
		cache.Set(core::Name("mixed-extra.luau"), "error('must not execute')");
		store.SetResource(cache);
		store.RemoveResource<scene::ActiveCamera>();
		cameras = store.CountMatching<scene::Camera>();
	});
	CHECK_FALSE(studio::ViewportCameraProbe::StartServer(editor));
	CHECK(editor.Runs.empty());
	editor.Universe->Enter(editor.Active, [&](ecs::Store &store) {
		CHECK(store.Resource<scene::ActiveCamera>() == nullptr);
		CHECK(store.CountMatching<scene::Camera>() == cameras);
		CHECK(store.CountMatching<script::ProceduralSceneRegion>() == 0);
		const auto *published = store.Resource<script::ProceduralPublished>();
		CHECK((published == nullptr || published->Regions.empty()));
	});
}

TEST_CASE(
	"reopening and refreshing retain each procedural image until its interface frame is replaced",
	"[studio][procedural][preview-lifetime][gpu]"
) {
	using namespace engine;
	const SavedGameScratch scratch;
	struct ConfigRestore {
		std::filesystem::path Previous = studio::ConfigRoot();
		~ConfigRestore() {
			studio::SetConfigRoot(Previous);
		}
	} restore;
	studio::SetConfigRoot(scratch.Root);
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));

	{
		INFO("Studio reopening a game retains the procedural image through its referencing interface frame");
		const auto image = studio::ViewportCameraProbe::CaptureProceduralPreview(editor);
		void *const handle = editor.Renderer.TextureHandle(image);
		REQUIRE(handle != nullptr);
		const auto path = scratch.Root / "procedural-preview.agame";
		REQUIRE(studio::ViewportCameraProbe::Save(editor, path));

		editor.Interface.Begin(1.0f / 60.0f);
		studio::ViewportCameraProbe::DrawProceduralPreview(editor);
		// The modal opens after panels have emitted images, before this frame records.
		REQUIRE(studio::ViewportCameraProbe::Open(editor, path));
		CHECK(editor.Renderer.TextureHandle(image) == handle);
		CHECK(studio::ViewportCameraProbe::RetiredProceduralTexture(editor, image));
		REQUIRE(studio::ViewportCameraProbe::Open(editor, path));
		CHECK(editor.Renderer.TextureHandle(image) == handle);
		CHECK(studio::ViewportCameraProbe::RetiredProceduralTexture(editor, image));
		editor.Interface.End();
		const auto referencesImage = [texture = ImTextureRef(handle)._TexID] {
			const auto *draw = ImGui::GetDrawData();
			if (!draw) return false;
			for (int index = 0; index < draw->CmdListsCount; ++index)
				for (const auto &command : draw->CmdLists[index]->CmdBuffer)
					if (command.ElemCount && command.TexRef._TexData == nullptr &&
						command.TexRef._TexID == texture)
						return true;
			return false;
		};
		REQUIRE(referencesImage());
		studio::ViewportCameraProbe::Present(editor, 0);
		CHECK(editor.Renderer.TextureHandle(image) == handle);

		// A full replacement frame retires the old image after every interface consumer.
		studio::ViewportCameraProbe::PresentFrame(editor);
		CHECK_FALSE(referencesImage());
		CHECK(editor.Renderer.TextureHandle(image) == nullptr);
		CHECK_FALSE(studio::ViewportCameraProbe::RetiredProceduralTexture(editor, image));
	}

	{
		INFO(
			"Studio refresh and reopen retain both procedural images until replacement interface presentation"
		);
		const auto first = studio::ViewportCameraProbe::CaptureProceduralPreview(editor);
		void *const firstHandle = editor.Renderer.TextureHandle(first);
		REQUIRE(firstHandle != nullptr);
		const auto path = scratch.Root / "procedural-refresh.agame";
		REQUIRE(studio::ViewportCameraProbe::Save(editor, path));

		editor.Interface.Begin(1.0f / 60.0f);
		studio::ViewportCameraProbe::DrawProceduralPreview(editor);
		editor.Interface.End();
		const auto second = studio::ViewportCameraProbe::RefreshProceduralPreview(editor);
		CHECK(second != first);
		void *const secondHandle = editor.Renderer.TextureHandle(second);
		REQUIRE(secondHandle != nullptr);
		CHECK(secondHandle != firstHandle);
		CHECK(editor.Renderer.TextureHandle(first) == firstHandle);
		CHECK(studio::ViewportCameraProbe::RetiredProceduralTexture(editor, first));
		const auto lastGood = studio::ViewportCameraProbe::ProceduralImageState(editor);
		CHECK_FALSE(studio::ViewportCameraProbe::TryRefreshProceduralPreview(editor));
		CHECK(studio::ViewportCameraProbe::ProceduralImageState(editor) == lastGood);
		CHECK(editor.Renderer.TextureHandle(first) == firstHandle);
		CHECK(editor.Renderer.TextureHandle(second) == secondHandle);
		bool referencesFirst = false;
		const auto *draw = ImGui::GetDrawData();
		REQUIRE(draw != nullptr);
		for (int index = 0; index < draw->CmdListsCount; ++index)
			for (const auto &command : draw->CmdLists[index]->CmdBuffer)
				if (command.ElemCount && command.TexRef._TexData == nullptr &&
					command.TexRef._TexID == ImTextureRef(firstHandle)._TexID)
					referencesFirst = true;
		REQUIRE(referencesFirst);

		// Platform windows still consume the earlier frame after the preview capture.
		CHECK(studio::ViewportCameraProbe::Open(editor, path));
		CHECK(studio::ViewportCameraProbe::RetiredProceduralTexture(editor, first));
		CHECK(studio::ViewportCameraProbe::RetiredProceduralTexture(editor, second));
		CHECK(editor.Renderer.TextureHandle(first) == firstHandle);
		CHECK(editor.Renderer.TextureHandle(second) == secondHandle);
		CHECK(studio::ViewportCameraProbe::Open(editor, path));
		CHECK(editor.Renderer.TextureHandle(first) == firstHandle);
		CHECK(editor.Renderer.TextureHandle(second) == secondHandle);

		studio::ViewportCameraProbe::PresentFrame(editor);
		CHECK(editor.Renderer.TextureHandle(first) == nullptr);
		CHECK(editor.Renderer.TextureHandle(second) == nullptr);
		CHECK_FALSE(studio::ViewportCameraProbe::RetiredProceduralTexture(editor, first));
		CHECK_FALSE(studio::ViewportCameraProbe::RetiredProceduralTexture(editor, second));
	}
}

TEST_CASE(
	"viewport cameras are per world, per viewport and start looking at the origin",
	"[studio][viewports][camera]"
) {
	SECTION("runtime worlds keep separate generated cameras") {
		engine::scene::RegisterSceneClasses();
		engine::ecs::Store server("viewport_runtime_server");
		engine::ecs::Store client("viewport_runtime_client");
		engine::scene::InstallServices(server);
		engine::scene::InstallServices(client);

		ViewportCameraPose serverPose = DefaultViewportCamera();
		serverPose.Frame.Position = {10.0f, 20.0f, 30.0f};
		ViewportCameraPose clientPose = DefaultViewportCamera();
		clientPose.Frame.Position = {-10.0f, 4.0f, 8.0f};

		const engine::ecs::Entity serverCamera = CreateRuntimeCamera(server, serverPose);
		const engine::ecs::Entity clientCamera = CreateRuntimeCamera(client, clientPose);
		REQUIRE(serverCamera != engine::ecs::NULL_ENTITY);
		REQUIRE(clientCamera != engine::ecs::NULL_ENTITY);
		CHECK(RuntimeCameraOf(server) == serverCamera);
		CHECK(RuntimeCameraOf(client) == clientCamera);
		CHECK(
			server.Get<engine::scene::Transform>(serverCamera)->Frame.Position == serverPose.Frame.Position
		);
		CHECK(
			client.Get<engine::scene::Transform>(clientCamera)->Frame.Position == clientPose.Frame.Position
		);
		CHECK(server.Get<engine::scene::TransientComponent>(serverCamera) != nullptr);
		CHECK(client.Get<engine::scene::TransientComponent>(clientCamera) != nullptr);
		CHECK(engine::ecs::Store::IsPredicted(serverCamera));
		CHECK(engine::ecs::Store::IsPredicted(clientCamera));
		CHECK(server.InstanceNameOf(serverCamera) == engine::core::Name("Camera"));
		CHECK(client.InstanceNameOf(clientCamera) == engine::core::Name("Camera"));
		CHECK(server.Has<engine::ecs::ClientLocal>(serverCamera));
		CHECK(client.Has<engine::ecs::ClientLocal>(clientCamera));
	}

	SECTION("editor viewports share their world's camera") {
		engine::scene::RegisterSceneClasses();
		studio::Editor editor;
		editor.Universe = std::make_unique<engine::world::Universe>();
		const WorldId world = editor.Universe->Create({.Name = engine::core::Name("ViewportCameraWorld")});
		const engine::core::CFrame authored(engine::core::Vector3{42.0f, 7.0f, -5.0f});
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			engine::scene::InstallServices(store);
			store.GetMutable<engine::scene::Transform>(engine::scene::WorldCameraOf(store))->Frame = authored;
		});

		const auto cameras = studio::ViewportCameraProbe::CreateTwo(editor, world);
		REQUIRE(cameras[0] != engine::ecs::NULL_ENTITY);
		REQUIRE(cameras[1] != engine::ecs::NULL_ENTITY);
		CHECK(cameras[0] == cameras[1]);
		studio::ViewportCameraProbe::SetFieldOfView(editor, 0, 0.7f);
		CHECK(studio::ViewportCameraProbe::CreateTwo(editor, world) == cameras);
		const auto child =
			studio::ViewportCameraProbe::Insert(editor, world, engine::scene::PartClass(), cameras[0]);
		REQUIRE(child != engine::ecs::NULL_ENTITY);
		editor.Universe->Enter(world, [&](const engine::ecs::Store &store) {
			CHECK_FALSE(engine::ecs::Store::IsPredicted(child));
			CHECK_FALSE(store.Has<engine::ecs::ClientLocal>(child));
			CHECK(store.ParentOf(child) == cameras[0]);
			CHECK(store.Get<engine::scene::Camera>(cameras[0])->FieldOfViewRadians == 0.7f);
			CHECK(store.Get<engine::scene::Transform>(cameras[0])->Frame.Position == authored.Position);
			for (const auto camera : cameras) {
				CHECK_FALSE(engine::ecs::Store::IsPredicted(camera));
				CHECK(store.InstanceNameOf(camera) == engine::core::Name("Camera"));
				CHECK_FALSE(store.Has<engine::ecs::ClientLocal>(camera));
				CHECK_FALSE(store.Has<engine::scene::TransientComponent>(camera));
			}
		});
		studio::ViewportCameraProbe::Release(editor, 0);
		studio::ViewportCameraProbe::Release(editor, 1);
		editor.Universe->Enter(world, [&](const engine::ecs::Store &store) {
			CHECK(store.Alive(cameras[0]));
			CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == cameras[0]);
		});
		engine::scene::Camera borrowedLens;
		borrowedLens.FieldOfViewRadians = 1.1f;
		const auto borrowed = studio::ViewportCameraProbe::Borrow(editor, world, borrowedLens);
		REQUIRE(borrowed != engine::ecs::NULL_ENTITY);
		CHECK(borrowed != cameras[0]);
		editor.Universe->Enter(world, [&](const engine::ecs::Store &store) {
			CHECK(store.ParentOf(borrowed) == engine::ecs::NULL_ENTITY);
			CHECK(store.Get<engine::scene::Camera>(borrowed)->FieldOfViewRadians == 1.1f);
			CHECK(store.Get<engine::scene::Camera>(cameras[0])->FieldOfViewRadians == 0.7f);
		});
		studio::ViewportCameraProbe::Release(editor, 0);
		editor.Universe->Enter(world, [&](const engine::ecs::Store &store) {
			CHECK_FALSE(store.Alive(borrowed));
			CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == cameras[0]);
		});

		studio::ViewportCameraProbe::SetFollows(editor, cameras[0], cameras[1]);
		CHECK(studio::ViewportCameraProbe::Follows(editor) == cameras);
	}

	SECTION("new worlds start above the scene looking at the origin") {
		const ViewportCameraPose pose = DefaultViewportCamera();
		CHECK(pose.Frame.Position == engine::core::Vector3{0.0f, 30.0f, 30.0f});
		CHECK(
			pose.Frame.LookVector().Dot((engine::core::Vector3::Zero - pose.Frame.Position).Unit()) > 0.9999f
		);
		const engine::core::CFrame rebuilt = engine::core::CFrame::Angles(pose.Pitch, pose.Yaw, 0.0f);
		CHECK(rebuilt.LookVector().Dot(pose.Frame.LookVector()) > 0.9999f);
	}

	SECTION("fly movement uses the camera's full basis") {
		const engine::core::CFrame rotation = engine::core::CFrame::Angles(0.65f, -0.4f, 0.0f);

		CHECK(CameraRelativeMovement(rotation, 1.0f, 0.0f, 0.0f) == rotation.LookVector());
		CHECK(CameraRelativeMovement(rotation, 0.0f, 1.0f, 0.0f) == rotation.RightVector());
		CHECK(CameraRelativeMovement(rotation, 0.0f, 0.0f, 1.0f) == rotation.UpVector());
		CHECK(CameraRelativeMovement(rotation, 0.0f, 0.0f, -1.0f) == rotation.UpVector() * -1.0f);

		const engine::core::Vector3 combined = CameraRelativeMovement(rotation, 1.0f, -1.0f, 1.0f);
		CHECK(combined == rotation.LookVector() - rotation.RightVector() + rotation.UpVector());
	}

	SECTION("selecting the current direction gizmo axis flips the view") {
		using engine::core::CFrame;
		using engine::core::Vector3;

		const Vector3 position{4.0f, 5.0f, 6.0f};
		const std::array<Vector3, 3> axes{Vector3::XAxis, Vector3::YAxis, Vector3::ZAxis};
		const std::array<Vector3, 3> upDirections{Vector3::YAxis, Vector3::ZAxis, Vector3::YAxis};

		for (size_t index = 0; index < axes.size(); index++) {
			const CFrame positive = CFrame::LookAt(position, position + axes[index], upDirections[index]);
			const CFrame negative = SnapViewportCameraDirection(positive, axes[index]);
			CHECK(negative.Position == position);
			CHECK(negative.LookVector().Dot(-axes[index]) > 0.9999f);
			CHECK(negative.UpVector().Dot(positive.UpVector()) > 0.9999f);

			const CFrame positiveAgain = SnapViewportCameraDirection(negative, axes[index]);
			CHECK(positiveAgain.Position == position);
			CHECK(positiveAgain.LookVector().Dot(axes[index]) > 0.9999f);
			CHECK(positiveAgain.UpVector().Dot(negative.UpVector()) > 0.9999f);
		}
	}

	SECTION("each viewport remembers an independent camera per world") {
		ViewportCameraMemory left;
		ViewportCameraMemory right;
		ViewportCameraPose leftPose = DefaultViewportCamera();
		ViewportCameraPose rightPose = DefaultViewportCamera();
		left.Use(SCENE, leftPose);
		right.Use(SCENE, rightPose);

		leftPose.Frame.Position = {1.0f, 2.0f, 3.0f};
		leftPose.Yaw = 0.25f;
		left.Use(OTHER, leftPose);
		CHECK(leftPose.Frame.Position == engine::core::Vector3{0.0f, 30.0f, 30.0f});

		rightPose.Frame.Position = {40.0f, 50.0f, 60.0f};
		right.Use(OTHER, rightPose);
		left.Use(SCENE, leftPose);
		right.Use(SCENE, rightPose);

		CHECK(leftPose.Frame.Position == engine::core::Vector3{1.0f, 2.0f, 3.0f});
		CHECK(leftPose.Yaw == 0.25f);
		CHECK(rightPose.Frame.Position == engine::core::Vector3{40.0f, 50.0f, 60.0f});

		// Closing a panel has no world to use, but it must retain the pose of the
		// world that was visible. Reopening the same world restores that pose from
		// session memory rather than starting a new camera.
		leftPose.Frame.Position = {7.0f, 8.0f, 9.0f};
		left.Use(WorldId{}, leftPose);
		leftPose = DefaultViewportCamera();
		left.Use(SCENE, leftPose);
		CHECK(leftPose.Frame.Position == engine::core::Vector3{7.0f, 8.0f, 9.0f});
	}

	SECTION("a new world does not inherit a deleted world's viewport camera") {
		using namespace engine;
		studio::Editor editor;
		editor.Universe = std::make_unique<world::Universe>();
		const auto removed = editor.Universe->Create({.Name = core::Name("camera-old-world")});
		const auto other = editor.Universe->Create({.Name = core::Name("camera-surviving-world")});
		editor.Active = other;
		studio::ViewportCameraPose mainPose = studio::DefaultViewportCamera();
		studio::ViewportCameraPose extraPose = studio::DefaultViewportCamera();
		bool switchAway = false;
		SECTION("retired world was still current") {}
		SECTION("retired world was remembered") {
			switchAway = true;
		}
		for (size_t index = 0; index < 2; ++index) {
			auto &pose = index == 0 ? mainPose : extraPose;
			studio::ViewportCameraProbe::UseRememberedCamera(editor, index, removed, pose);
			pose.Frame.Position = {11.0f, 12.0f, 13.0f};
			if (switchAway) {
				studio::ViewportCameraProbe::UseRememberedCamera(editor, index, other, pose);
				pose.Frame.Position = {21.0f, 22.0f, 23.0f};
			}
		}
		studio::ViewportCameraProbe::RemoveWorld(editor, removed);
		const auto replacement = editor.Universe->Create({.Name = core::Name("camera-new-world")});
		REQUIRE(replacement == removed);
		for (size_t index = 0; index < 2; ++index) {
			auto &pose = index == 0 ? mainPose : extraPose;
			studio::ViewportCameraProbe::UseRememberedCamera(editor, index, replacement, pose);
			CHECK(pose.Frame.Position == studio::DefaultViewportCamera().Frame.Position);
			if (switchAway) {
				studio::ViewportCameraProbe::UseRememberedCamera(editor, index, other, pose);
				CHECK(pose.Frame.Position == core::Vector3{21.0f, 22.0f, 23.0f});
			}
		}
	}
}

TEST_CASE(
	"viewport GUI input reaches the displayed GUI and owns its drags", "[studio][viewports][gui][input]"
) {
	SECTION("spatial GUI picking uses each viewport's presented camera") {
		using namespace engine;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("viewport.gui.eyes")});
		const core::CFrame first(core::Vector3{0, 0, 0});
		const core::CFrame second(core::Vector3{4, 0, 0});
		studio::ViewportCameraProbe::SetPresentedPair(editor, world, first, second);
		const auto left = studio::ViewportCameraProbe::Projection(editor, 0);
		const auto right = studio::ViewportCameraProbe::Projection(editor, 1);
		CHECK(left.CameraFrame.Position == first.Position);
		CHECK(right.CameraFrame.Position == second.Position);
		CHECK(left.Lens.FieldOfViewRadians == 0.7f);
		CHECK(right.Lens.FieldOfViewRadians == 1.1f);
		CHECK(left.Lens.NearPlane == 0.25f);
		CHECK(right.Lens.NearPlane == 0.5f);
		CHECK(left.Lens.FarPlane == 200.0f);
		CHECK(right.Lens.FarPlane == 400.0f);

		editor.Universe->Enter(world, [&](ecs::Store &store) {
			const auto workspace = scene::InstallServices(store);
			gui::InstallGuiServices(store);
			const auto surface = store.CreateInstance(gui::GuiClass("SurfaceGui"), "Surface");
			store.SetParent(surface, workspace);
			const auto button = store.CreateInstance(gui::GuiClass("TextButton"), "Button");
			store.SetParent(button, surface);
			gui::SpatialCanvas canvas;
			canvas.Size = {100, 100};
			canvas.Origin = {-1, 1, -5};
			canvas.AxisX = {2, 0, 0};
			canvas.AxisY = {0, -2, 0};
			canvas.Normal = {0, 0, 1};
			canvas.Visible = true;
			canvas.Interactive = true;
			store.Set(surface, canvas);
			gui::Resolved resolved;
			resolved.AbsoluteSize = {100, 100};
			resolved.Clip = core::Rect{0, 0, 100, 100};
			resolved.Rendered = true;
			store.Set(button, resolved);
			gui::DrawList list;
			gui::DrawCommand command;
			command.Source = button;
			command.Collector = surface;
			command.Spatial = true;
			command.Bounds = resolved.Clip;
			command.Clip = resolved.Clip;
			list.Commands.push_back(command);
			gui::Screen screen;
			screen.Width = 390;
			screen.Height = 844;
			gui::Pointer pointer;
			pointer.Position = {195, 422};
			pointer.Down = true;
			pointer.ScreenOnly = true;
			gui::Router router;
			const auto route = [&](const studio::PanelProjection &panel,
								   const core::CFrame *geometry = nullptr) {
				return render::RouteGuiPointer(
					store,
					list,
					screen,
					router,
					pointer,
					&panel.Lens,
					&panel.CameraFrame,
					panel.RenderSize.x / panel.RenderSize.y,
					geometry
				);
			};
			CHECK(route(left).Collector == surface);
			CHECK(route(right).Collector == ecs::NULL_ENTITY);
			canvas.MaxDistance = 10.0f;
			store.Set(surface, canvas);
			studio::ViewportDiagnostics diagnostics;
			diagnostics.LockFrustum(core::CFrame(core::Vector3{100, 0, 0}));
			const core::CFrame behaviourEye = diagnostics.EffectiveFrustum(left.CameraFrame);
			CHECK(route(left).Collector == surface);
			CHECK(route(left, &behaviourEye).Collector == ecs::NULL_ENTITY);
		});
	}

	SECTION("GUI resize owns its drag and preserves selection") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("viewport.gui.resize");
		const auto world = editor.Universe->Create(settings);
		ecs::Entity frame;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
			store.SetParent(screen, store.FindFirstRoot("StarterGui"));
			frame = store.CreateInstance(gui::GuiClass("Frame"), "Frame");
			store.SetParent(frame, screen);
		});
		studio::ViewportGuiControlsProbe::PrepareAuthoring(editor, world, frame);

		const auto draw = [&](float x, float y, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(x, y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
			ImGui::Begin("GUI authoring");
			ImGui::SetCursorScreenPos(ImVec2(20, 20));
			ImGui::InvisibleButton("##surface", ImVec2(300, 220));
			studio::ViewportGuiControlsProbe::DrawAuthoring(editor, world);
			ImGui::End();
			ImGui::Render();
			studio::ViewportGuiControlsProbe::Apply(editor);
		};
		for (int idle = 0; idle < 3; ++idle)
			draw(123, 123, false);
		draw(70, 70, true);
		REQUIRE(studio::ViewportGuiControlsProbe::Dragging(editor));
		CHECK_FALSE(studio::ViewportGuiControlsProbe::Resizing(editor));
		CHECK_FALSE(studio::ViewportGuiControlsProbe::SurfaceGestureActive(editor));
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			const auto *element = store.Get<gui::Element>(frame);
			REQUIRE(element != nullptr);
			CHECK(element->Position.X.Offset == 0.0f);
			CHECK(element->Position.Y.Offset == 0.0f);
		});
		draw(70, 70, false);
		CHECK(studio::ViewportGuiControlsProbe::Selected(editor, frame));
		CHECK_FALSE(studio::ViewportGuiControlsProbe::Dragging(editor));
		draw(123, 123, false);
		draw(123, 123, true);
		REQUIRE(studio::ViewportGuiControlsProbe::Resizing(editor));
		CHECK_FALSE(studio::ViewportGuiControlsProbe::SurfaceGestureActive(editor));
		draw(163, 153, true);
		CHECK_FALSE(studio::ViewportGuiControlsProbe::SurfaceGestureActive(editor));
		draw(163, 153, false);
		CHECK(studio::ViewportGuiControlsProbe::Selected(editor, frame));
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			const auto *element = store.Get<gui::Element>(frame);
			REQUIRE(element != nullptr);
			CHECK(element->Size.X.Offset == 140.0f);
			CHECK(element->Size.Y.Offset == 130.0f);
		});
	}

	// The frame's layout, which is what the renderer draws and what the selection
	// outline reads, must already hold this frame's pointer motion. Nothing else
	// runs between the viewport's layout and the render, so a write applied after
	// it is a frame of lag.
	SECTION("a held GUI drag lays out under the cursor in the same frame") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		editor.Commands = std::make_unique<studio::CommandLog>(*editor.Universe);
		const auto world = editor.Universe->Create({.Name = core::Name("viewport.gui.same-frame")});
		ecs::Entity frame;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
			store.SetParent(screen, store.FindFirstRoot("StarterGui"));
			frame = store.CreateInstance(gui::GuiClass("Frame"), "Frame");
			store.SetParent(frame, screen);
		});
		studio::ViewportGuiControlsProbe::PrepareAuthoring(editor, world, frame);
		const auto draw = [&](float x, float y, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(x, y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
			ImGui::Begin("GUI same-frame drag");
			ImGui::SetCursorScreenPos(ImVec2(20, 20));
			ImGui::InvisibleButton("##surface", ImVec2(300, 220));
			studio::ViewportGuiControlsProbe::DrawAuthoring(editor, world);
			ImGui::End();
			ImGui::Render();
		};
		const auto laidOut = [&] {
			core::Vector2 position;
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				const auto *resolved = store.Get<gui::Resolved>(frame);
				REQUIRE(resolved != nullptr);
				position = resolved->AbsolutePosition;
			});
			return position;
		};
		for (int idle = 0; idle < 3; ++idle) {
			draw(50, 50, false);
			studio::ViewportGuiControlsProbe::Apply(editor);
		}
		draw(50, 50, true);
		studio::ViewportGuiControlsProbe::Apply(editor);
		REQUIRE(studio::ViewportGuiControlsProbe::Dragging(editor));
		const core::Vector2 start = laidOut();

		draw(80, 70, true);
		CHECK(laidOut().X == Catch::Approx(start.X + 30.0f));
		CHECK(laidOut().Y == Catch::Approx(start.Y + 20.0f));
		studio::ViewportGuiControlsProbe::Apply(editor);
		draw(90, 75, true);
		CHECK(laidOut().X == Catch::Approx(start.X + 40.0f));
		CHECK(laidOut().Y == Catch::Approx(start.Y + 25.0f));
		studio::ViewportGuiControlsProbe::Apply(editor);
		CHECK(editor.Commands->Undoable().empty());

		draw(90, 75, false);
		studio::ViewportGuiControlsProbe::Apply(editor);
		CHECK_FALSE(studio::ViewportGuiControlsProbe::Dragging(editor));
		CHECK(editor.Commands->Undoable().size() == 1);
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			const auto *element = store.Get<gui::Element>(frame);
			REQUIRE(element != nullptr);
			CHECK(element->Position.X.Offset == Catch::Approx(40.0f));
			CHECK(element->Position.Y.Offset == Catch::Approx(25.0f));
		});
	}

	SECTION("phone preview selects and resizes GUI in displayed coordinates") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		const auto world = editor.Universe->Create({.Name = core::Name("viewport.gui.phone")});
		ecs::Entity frame;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
			store.SetParent(screen, store.FindFirstRoot("StarterGui"));
			frame = store.CreateInstance(gui::GuiClass("Frame"), "Frame");
			store.SetParent(frame, screen);
			auto element = *store.Get<gui::Element>(frame);
			element.Position = {0.5f, 0.0f, 0.5f, 0.0f};
			store.Set(frame, element);
		});
		studio::ViewportGuiControlsProbe::PrepareAuthoring(editor, world, frame);
		studio::ViewportGuiControlsProbe::SetDevice(editor, "phone-notch");
		const auto draw = [&](float x, float y, bool down) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(x, y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
			ImGui::Begin("Phone authoring");
			ImGui::SetCursorScreenPos(ImVec2(20, 20));
			ImGui::InvisibleButton("##surface", ImVec2(300, 220));
			studio::ViewportGuiControlsProbe::DrawAuthoring(editor, world);
			ImGui::End();
			ImGui::Render();
			studio::ViewportGuiControlsProbe::Apply(editor);
		};
		for (int idle = 0; idle < 3; ++idle)
			draw(20, 20, false);
		gui::Resolved resolved;
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			const auto *found = store.Get<gui::Resolved>(frame);
			REQUIRE(found != nullptr);
			resolved = *found;
		});
		const float scaleX = 300.0f / 390.0f;
		const float scaleY = 220.0f / 844.0f;
		const float centerX = 20.0f + (resolved.AbsolutePosition.X + resolved.AbsoluteSize.X * 0.5f) * scaleX;
		const float centerY = 20.0f + (resolved.AbsolutePosition.Y + resolved.AbsoluteSize.Y * 0.5f) * scaleY;
		studio::ViewportGuiControlsProbe::Pick(editor, centerX, centerY);
		REQUIRE(studio::ViewportGuiControlsProbe::Selected(editor, frame));
		const float handleX = 20.0f + (resolved.AbsolutePosition.X + resolved.AbsoluteSize.X) * scaleX;
		const float handleY = 20.0f + (resolved.AbsolutePosition.Y + resolved.AbsoluteSize.Y) * scaleY;
		draw(handleX, handleY, false);
		draw(handleX, handleY, true);
		REQUIRE(studio::ViewportGuiControlsProbe::Resizing(editor));
		draw(handleX + 10.0f, handleY + 10.0f, true);
		draw(handleX + 10.0f, handleY + 10.0f, false);
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			const auto *element = store.Get<gui::Element>(frame);
			REQUIRE(element != nullptr);
			CHECK(element->Size.X.Offset == Catch::Approx(113.0f));
			CHECK(element->Size.Y.Offset == Catch::Approx(100.0f + 8440.0f / 220.0f));
		});
	}

	SECTION("viewport cancels spatial capture when its surface disappears") {
		using namespace engine;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		ecs::Store store("viewport.gui.capture");
		const auto workspace = scene::InstallServices(store);
		gui::InstallGuiServices(store);
		const auto surface = store.CreateInstance(gui::GuiClass("SurfaceGui"), "Surface");
		store.SetParent(surface, workspace);
		const auto button = store.CreateInstance(gui::GuiClass("TextButton"), "Button");
		store.SetParent(button, surface);
		gui::SpatialCanvas canvas;
		canvas.Size = {100, 100};
		canvas.Origin = {-1, 1, -5};
		canvas.AxisX = {2, 0, 0};
		canvas.AxisY = {0, -2, 0};
		canvas.Normal = {0, 0, 1};
		canvas.Visible = true;
		canvas.Interactive = true;
		store.Set(surface, canvas);
		gui::Resolved resolved;
		resolved.AbsoluteSize = {100, 100};
		resolved.Clip = core::Rect{0, 0, 100, 100};
		resolved.Rendered = true;
		store.Set(button, resolved);
		gui::DrawList list;
		gui::DrawCommand command;
		command.Source = button;
		command.Collector = surface;
		command.Spatial = true;
		command.Bounds = resolved.Clip;
		command.Clip = resolved.Clip;
		list.Commands.push_back(command);
		gui::Router router;
		gui::Pointer pressed;
		pressed.Position = {50, 50};
		pressed.Collector = surface;
		pressed.Down = true;
		(void)router.Update(store, list, pressed);
		REQUIRE(router.CapturedCollector(store) == surface);

		gui::Screen screen;
		screen.Width = 300;
		screen.Height = 220;
		gui::Pointer windowPointer;
		windowPointer.Position = {150, 110};
		windowPointer.ScreenOnly = true;
		windowPointer.Down = true;
		const auto captured = render::RouteGuiPointer(store, list, screen, router, windowPointer);
		CHECK(captured.Collector == surface);
		CHECK_FALSE(captured.Cancelled);

		store.Remove<gui::SpatialCanvas>(surface);
		const auto cancelled = render::RouteGuiPointer(store, list, screen, router, windowPointer);
		CHECK(cancelled.Cancelled);
		CHECK_FALSE(cancelled.Inside);
		const auto produced = router.Update(store, list, cancelled);
		const std::vector<gui::GuiEvent> events(produced.begin(), produced.end());
		CHECK(router.CapturedCollector(store) == ecs::NULL_ENTITY);
		CHECK(std::none_of(events.begin(), events.end(), [](const gui::GuiEvent &event) {
			return event.Kind == gui::EventKind::Activated;
		}));
	}

	SECTION("a plugin overlay follows the pointer between two panels of one world") {
		using namespace engine;
		using Probe = studio::ViewportGuiControlsProbe;
		GuiContext context;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("viewport.plugin-overlay");
		const auto world = editor.Universe->Create(settings);
		editor.Active = world;
		ecs::Entity half;
		ecs::Entity camera;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			(void)gui::InstallGuiServices(store);
			camera = scene::EnsureWorldCamera(store);
			REQUIRE(store.Resource<scene::ActiveCamera>() != nullptr);
			// The root a plugin host makes for its plugins' interface.
			const ecs::Entity plugins = store.CreateInstance(
				ecs::Classes::Find(core::Name("Instance")), std::string(gui::PLUGIN_GUI_SERVICE)
			);
			const auto overlay = store.CreateInstance(gui::GuiClass("ScreenGui"), "Tooltip");
			REQUIRE(store.SetParent(overlay, plugins));
			half = store.CreateInstance(gui::GuiClass("Frame"), "Half");
			REQUIRE(store.SetParent(half, overlay));
			gui::Element element;
			element.Size = core::UDim2{0.5f, 0.0f, 0.5f, 0.0f};
			store.Set(half, element);
		});
		Probe::OpenSecondPanel(editor);

		// Two panels side by side at different sizes, looking different ways.
		const ImVec2 cornerA(10, 10), sizeA(200, 160);
		const ImVec2 cornerB(250, 10), sizeB(120, 80);
		const core::CFrame eyeA(core::Vector3{0, 0, 10});
		const core::CFrame eyeB = core::CFrame::LookAt(core::Vector3{50, 5, 0}, core::Vector3{60, 5, 0});
		const auto frame = [&](ImVec2 mouse) {
			ImGui::GetIO().AddMousePosEvent(mouse.x, mouse.y);
			ImGui::NewFrame();
			Probe::DrawPanel(editor, 0, "panel a", cornerA, sizeA, eyeA);
			Probe::DrawPanel(editor, 1, "panel b", cornerB, sizeB, eyeB);
			Probe::FeedPluginPointers(editor);
			ImGui::Render();
		};
		const auto halfWidth = [&] {
			float width = 0.0f;
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				const auto *resolved = store.Get<gui::Resolved>(half);
				REQUIRE(resolved != nullptr);
				width = resolved->AbsoluteSize.X;
			});
			return width;
		};
		// The pointer and the view a plugin reads, with the ray through the
		// pointer.
		struct Seen {
			scene::InputState Input;
			scene::CameraViewport View;
			core::Ray Ray;
		};
		const auto seen = [&] {
			Seen result;
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				const auto *input = store.Resource<scene::InputState>();
				REQUIRE(input != nullptr);
				result.Input = *input;
				REQUIRE(scene::ResolveCameraViewport(store, camera, result.View));
				result.Ray = scene::ViewportPointToRay(result.View, input->MousePosition);
			});
			return result;
		};

		// Before the pointer has visited a panel the overlay is the first one's.
		for (int idle = 0; idle < 3; ++idle)
			frame(ImVec2(300, 400));
		CHECK(Probe::Draws(editor, 0, half));
		CHECK_FALSE(Probe::Draws(editor, 1, half));

		// Over the middle of the second panel: from the next frame the overlay
		// lays out and draws there alone, and the plugin's pointer, viewport
		// size and ray are that panel's.
		const ImVec2 middleB(cornerB.x + sizeB.x / 2, cornerB.y + sizeB.y / 2);
		frame(middleB);
		frame(middleB);
		frame(middleB);
		CHECK_FALSE(Probe::Draws(editor, 0, half));
		CHECK(Probe::Draws(editor, 1, half));
		const core::Vector2 canvasB = Probe::Canvas(editor, 1);
		CHECK(halfWidth() == Catch::Approx(canvasB.X / 2));
		Seen over = seen();
		CHECK_FALSE(over.Input.PointerElsewhere);
		CHECK(over.Input.MousePosition.X == Catch::Approx(canvasB.X / 2));
		CHECK(over.Input.MousePosition.Y == Catch::Approx(canvasB.Y / 2));
		CHECK(over.View.Size == canvasB);
		CHECK((over.Ray.Origin - eyeB.Position).Magnitude() < 1e-3f);
		CHECK((over.Ray.Direction - eyeB.LookVector()).Magnitude() < 1e-3f);

		// Back over the first panel, the overlay and the view go with it.
		const ImVec2 insideA(cornerA.x + 40, cornerA.y + 30);
		frame(insideA);
		frame(insideA);
		frame(insideA);
		CHECK(Probe::Draws(editor, 0, half));
		CHECK_FALSE(Probe::Draws(editor, 1, half));
		const core::Vector2 canvasA = Probe::Canvas(editor, 0);
		CHECK(halfWidth() == Catch::Approx(canvasA.X / 2));
		over = seen();
		CHECK(over.View.Size == canvasA);
		CHECK((over.Ray.Origin - eyeA.Position).Magnitude() < 1e-3f);
		CHECK(over.Input.MousePosition.X == Catch::Approx(40.0f * canvasA.X / sizeA.x));

		// Over neither, the overlay stays in the panel it was last over and the
		// pointer is elsewhere.
		frame(ImVec2(300, 400));
		frame(ImVec2(300, 400));
		CHECK(Probe::Draws(editor, 0, half));
		CHECK_FALSE(Probe::Draws(editor, 1, half));
		CHECK(seen().Input.PointerElsewhere);
	}

	SECTION("a floating panel blocks viewport GUI wheel input") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("viewport.gui.occlusion");
		const auto world = editor.Universe->Create(settings);
		ecs::Entity frame;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
			REQUIRE(store.SetParent(screen, store.FindFirstRoot("StarterGui")));
			frame = store.CreateInstance(gui::GuiClass("ScrollingFrame"), "Scroll");
			REQUIRE(store.SetParent(frame, screen));
		});

		const auto draw = [&](int cover, bool nested, float wheel) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(60, 60);
			if (wheel != 0.0f) io.AddMouseWheelEvent(0.0f, wheel);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
			ImGui::Begin("viewport");
			ImGui::SetCursorScreenPos(ImVec2(20, 20));
			if (nested) ImGui::BeginChild("viewport child", ImVec2(300, 220));
			ImGui::InvisibleButton("##surface", ImVec2(300, 220));
			studio::ViewportGuiControlsProbe::DrawInput(editor, world);
			if (nested) ImGui::EndChild();
			if (cover == 2) {
				ImGui::SetCursorScreenPos(ImVec2(30, 30));
				ImGui::BeginChild(
					"panel child", ImVec2(160, 160), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse
				);
				ImGui::TextUnformatted("Cover");
				ImGui::EndChild();
			}
			ImGui::End();
			if (cover == 1) {
				ImGui::SetNextWindowPos(ImVec2(30, 30), ImGuiCond_Always);
				ImGui::SetNextWindowSize(ImVec2(160, 160), ImGuiCond_Always);
				ImGui::Begin("floating panel", nullptr, ImGuiWindowFlags_NoScrollWithMouse);
				ImGui::TextUnformatted("Cover");
				ImGui::End();
			}
			ImGui::Render();
		};
		const auto position = [&] {
			float result = 0.0f;
			editor.Universe->Enter(world, [&](const ecs::Store &store) {
				const auto *scroll = store.Get<gui::Scrolling>(frame);
				REQUIRE(scroll != nullptr);
				result = scroll->CanvasPosition.Y;
			});
			return result;
		};
		for (int idle = 0; idle < 3; ++idle)
			draw(0, false, 0.0f);
		draw(0, false, -1.0f);
		REQUIRE(position() > 0.0f);
		const float before = position();
		for (int idle = 0; idle < 3; ++idle)
			draw(1, false, 0.0f);
		draw(1, false, -1.0f);
		CHECK(position() == before);
		for (int idle = 0; idle < 3; ++idle)
			draw(2, false, 0.0f);
		draw(2, false, -1.0f);
		CHECK(position() == before);
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			auto *scroll = store.GetMutable<gui::Scrolling>(frame);
			REQUIRE(scroll != nullptr);
			scroll->CanvasPosition.Y = 0.0f;
		});
		for (int idle = 0; idle < 3; ++idle)
			draw(0, true, 0.0f);
		draw(0, true, -1.0f);
		CHECK(position() > 0.0f);
	}

	SECTION("typing in a viewport text box does not drive or frame the editor camera") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("viewport.typing.camera");
		const auto world = editor.Universe->Create(settings);
		ecs::Entity part;
		ecs::Entity box;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			gui::InstallGuiServices(store);
			part = store.CreateInstance(scene::PartClass(), "Target");
			REQUIRE(store.SetParent(part, scene::WorkspaceOf(store)));
			const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
			REQUIRE(store.SetParent(screen, store.FindFirstRoot("StarterGui")));
			box = store.CreateInstance(gui::GuiClass("TextBox"), "Entry");
			REQUIRE(store.SetParent(box, screen));
			REQUIRE(gui::Focus(store, box));
		});
		studio::ViewportCameraProbe::PrepareTypingCamera(editor, world, part);
		const auto frame = [&](const char *text) {
			ImGui::GetIO().AddMousePosEvent(60, 60);
			ImGui::GetIO().AddInputCharactersUTF8(text);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
			ImGui::Begin("authoring input");
			ImGui::SetCursorScreenPos(ImVec2(20, 20));
			ImGui::InvisibleButton("##surface", ImVec2(300, 220));
			studio::ViewportGuiControlsProbe::DrawInput(editor, world);
			ImGui::End();
			studio::ViewportCameraProbe::Drive(editor);
			const bool captured = studio::ViewportCameraProbe::TextInputCaptured(editor);
			ImGui::Render();
			return captured;
		};
		REQUIRE(frame(""));
		auto &io = ImGui::GetIO();
		const auto beforeW = studio::ViewportCameraProbe::Camera(editor).Position;
		io.AddKeyEvent(ImGuiKey_W, true);
		CHECK(frame("w"));
		CHECK(studio::ViewportCameraProbe::Camera(editor).Position == beforeW);
		io.AddKeyEvent(ImGuiKey_W, false);
		frame("");
		const auto beforeF = studio::ViewportCameraProbe::Camera(editor).Position;
		io.AddKeyEvent(ImGuiKey_F, true);
		CHECK(frame("f"));
		CHECK(studio::ViewportCameraProbe::Camera(editor).Position == beforeF);
		io.AddKeyEvent(ImGuiKey_F, false);
		frame("");
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			const auto *label = store.Get<gui::Label>(box);
			REQUIRE(label != nullptr);
			CHECK(label->Text == "wf");
			REQUIRE(gui::Focus(store, ecs::NULL_ENTITY));
		});
		const auto beforeControl = studio::ViewportCameraProbe::Camera(editor).Position;
		io.AddKeyEvent(ImGuiKey_W, true);
		CHECK_FALSE(frame(""));
		CHECK(studio::ViewportCameraProbe::Camera(editor).Position != beforeControl);
		io.AddKeyEvent(ImGuiKey_W, false);
		frame("");
		const auto beforeFrameControl = studio::ViewportCameraProbe::Camera(editor).Position;
		io.AddKeyEvent(ImGuiKey_F, true);
		CHECK_FALSE(frame(""));
		CHECK(studio::ViewportCameraProbe::Camera(editor).Position != beforeFrameControl);
		io.AddKeyEvent(ImGuiKey_F, false);
		frame("");
	}

	SECTION("viewport clicks and typing reach the GUI on the frame they happen") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("viewport.producer.input");
		const auto world = editor.Universe->Create(settings);
		ecs::Entity entry;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			gui::InstallGuiServices(store);
			const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
			REQUIRE(store.SetParent(screen, store.FindFirstRoot("StarterGui")));
			entry = store.CreateInstance(gui::GuiClass("TextBox"), "Entry");
			REQUIRE(store.SetParent(entry, screen));
			store.GetMutable<gui::Label>(entry)->Text.clear();
		});
		const auto frame = [&](bool down, const char *text = "") {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(60, 60);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
			io.AddInputCharactersUTF8(text);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
			ImGui::Begin("viewport producer");
			ImGui::SetCursorScreenPos(ImVec2(20, 20));
			ImGui::InvisibleButton("surface", ImVec2(300, 220));
			studio::ViewportGuiControlsProbe::DrawInput(editor, world, true, false);
			ImGui::End();
			ImGui::Render();
		};
		for (int i = 0; i < 3; ++i)
			frame(false);
		frame(true);
		frame(false);
		frame(false, "x");
		editor.Universe->Enter(world, [&](const ecs::Store &store) {
			CHECK(gui::FocusedTextBox(store) == entry);
			CHECK(store.Get<gui::Label>(entry)->Text == "x");
		});
	}

	SECTION("an unselected viewport still hovers the GUI under the mouse") {
		using namespace engine;
		GuiContext context;
		studio::Editor editor;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		editor.Universe = std::make_unique<world::Universe>();
		world::WorldSettings settings;
		settings.Name = core::Name("viewport.hover");
		const auto world = editor.Universe->Create(settings);
		ecs::Entity button;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			gui::InstallGuiServices(store);
			const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
			REQUIRE(store.SetParent(screen, store.FindFirstRoot("StarterGui")));
			button = store.CreateInstance(gui::GuiClass("TextButton"), "Button");
			REQUIRE(store.SetParent(button, screen));
		});
		const auto frame = [&](float x) {
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(x, 60);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
			ImGui::Begin("viewport hover");
			ImGui::SetCursorScreenPos(ImVec2(20, 20));
			ImGui::InvisibleButton("surface", ImVec2(300, 220));
			studio::ViewportGuiControlsProbe::DrawInput(editor, world, false);
			ImGui::End();
			ImGui::Render();
		};
		for (int i = 0; i < 3; ++i)
			frame(60);
		CHECK(studio::ViewportGuiControlsProbe::Hovered(editor) == button);
		frame(390);
		CHECK(studio::ViewportGuiControlsProbe::Hovered(editor) == ecs::NULL_ENTITY);
	}
}

TEST_CASE("Weather demo Play keeps retained resident slots valid", "[studio][viewports][render][gpu][slow]") {
	studio::Editor editor;
	REQUIRE(studio::ViewportCameraProbe::Initialise(editor, 1));
	const auto demos = engine::examples::DemosLoader().List();
	const auto weather = std::find_if(demos.begin(), demos.end(), [](const auto &demo) {
		return demo.Path.stem() == "Weather";
	});
	REQUIRE(weather != demos.end());
	REQUIRE(studio::ViewportCameraProbe::AddDemo(editor, *weather));
	studio::ViewportCameraProbe::PresentFrame(editor);
	(void)studio::ViewportCameraProbe::StartPlay(editor);
	// The release lands about 56 frames into Play.
	for (int frame = 0; frame < 64; ++frame) {
		studio::ViewportCameraProbe::TickPlay(editor);
		studio::ViewportCameraProbe::PresentFrame(editor);
	}
}
