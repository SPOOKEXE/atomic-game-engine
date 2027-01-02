// The top menu bar, as data.
//
// Every first-order row of every dropdown is a `TopbarItem` listed by
// `Editor::TopbarItems`, in the order the bar draws them. `DrawTopbarMenu`
// draws one dropdown from that list, so a row added here is drawn and is
// enumerable from the same line. Rows that are a list or a submenu (recent
// games, the demos, the device presets) carry a `Draw` instead and are not
// bindable.

#include "EditorState.hpp"
#include "InsertTarget.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Controls.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <string>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/Keybinds.hpp>
#include <studio/Plugins.hpp>
#include <vector>

namespace studio {

	using engine::core::Name;
	using engine::world::WorldId;

	std::vector<TopbarItem> Editor::TopbarItems(std::string_view menu) {
		std::vector<TopbarItem> rows;
		// Rows for other dropdowns are dropped, and the ones that cost a lookup
		// are not computed, so drawing one open dropdown keeps only its own.
		// Safe before `Initialise`, with no universe yet, so the rows can be
		// enumerated at start-up.
		const auto wanted = [&](const char *name) { return menu.empty() || menu == name; };
		const auto toggle = [&](const char *name, const char *section, const char *label, bool *flag) {
			if (wanted(name))
				rows.push_back({.Menu = name, .Label = label, .Section = section, .Toggle = flag});
		};
		const auto command = [&](const char *name,
								 const char *section,
								 std::string label,
								 Action id,
								 bool checked = false,
								 bool divider = false) {
			if (wanted(name))
				rows.push_back(
					{.Menu = name,
					 .Label = std::move(label),
					 .Section = section,
					 .Divider = divider,
					 .Command = id,
					 .Checked = checked}
				);
		};
		const auto run = [&](TopbarItem row) {
			if (wanted(row.Menu)) rows.push_back(std::move(row));
		};

		// --- File -----------------------------------------------------------
		command("File", "", "New Game", Action::NewGame);
		command("File", "", "Open Game...", Action::OpenGame);
		run({.Menu = "File", .Label = "Open Recent", .Draw = [this] { DrawRecentMenu(); }});
		command("File", "", "Save", Action::Save, false, true);
		command("File", "", "Save As...", Action::SaveAs);
		run({.Menu = "File", .Label = "Import World...", .Divider = true, .Run = [this] {
				 AskingImport = true;
				 // Converted example worlds live with Studio's other durable
				 // files, outside whichever build or checkout launched the editor.
				 PathBuffer = ConfigPath("worlds").string();
			 }});
		// Import rather than Open, and they are different operations. Open
		// replaces this universe with the file's; this adds the file's worlds to
		// what is already here, renaming any whose name is taken. See
		// `game::ImportUniverse`.
		run({.Menu = "File", .Label = "Import Universe...", .Run = [this] {
				 AskingImportUniverse = true;
				 PathBuffer.clear();
			 }});
		run({.Menu = "File", .Label = "Import Roblox Place...", .Run = [this] { ShowRobloxImport = true; }});
		run(
			{.Menu = "File",
			 .Label = "Export...",
			 .Run =
				 [this] {
					 AskingExport = true;
					 ExportChoices = ExportOptions{};
					 ExportChoices.Product = Active.IsValid() ? engine::game::ExportProduct::WorldFile
															  : engine::game::ExportProduct::UniverseFolder;
					 const bool world = ExportChoices.Product == engine::game::ExportProduct::WorldFile;
					 PathBuffer =
						 std::string(
							 world ? Label(Universe->NameOf(Active), "World") : Label(GameName, "Game")
						 ) +
						 std::string(engine::game::ExtensionOf(ExportChoices.Product));
				 },
			 .Enabled = Universe != nullptr && Universe->Count() > 0 && !ExportInProgress()}
		);
		run({.Menu = "File", .Label = "Exit", .Divider = true, .Shortcut = "Alt+F4", .Run = [this] {
				 QuitRequested = true;
			 }});

		// --- Edit -----------------------------------------------------------
		if (wanted("Edit")) {
			// Named after what they would reverse, not "Undo". "Undo Delete Wall"
			// is the difference between reversing an edit and finding out what
			// you reversed afterwards.
			const bool canUndo = Commands != nullptr && Commands->CanUndo();
			const bool canRedo = Commands != nullptr && Commands->CanRedo();
			command("Edit", "", canUndo ? "Undo " + std::string(Commands->NextUndo()) : "Undo", Action::Undo);
			command("Edit", "", canRedo ? "Redo " + std::string(Commands->NextRedo()) : "Redo", Action::Redo);
		}
		command("Edit", "", "Duplicate", Action::Duplicate, false, true);
		command("Edit", "", "Delete", Action::Delete);
		command("Edit", "", "Select None", Action::SelectNone, false, true);
		command("Edit", "", "Command Palette...", Action::CommandPalette, false, true);
		// Preferences is the last item in Edit on Windows and Linux, which is
		// where somebody looks first. It is in Window as well, with the panels.
		command("Edit", "", "Preferences...", Action::ShowPreferences, ShowSettings, true);

		// --- Insert ---------------------------------------------------------
		run({.Menu = "Insert", .Label = "Class", .Draw = [this] {
				 const WorldId world = InsertTargetWorld(
					 ViewportWorld(FocusedViewport), SelectedWorldRow, SelectionWorld, !Selection.empty()
				 );
				 ImGui::TextDisabled("into %s", Selection.empty() ? "the world" : "the selection");
				 ImGui::Separator();
				 if (const engine::ecs::ClassId chosen = DrawClassPicker("insert-menu"); chosen.IsValid()) {
					 InsertInstance(
						 world, chosen, Selection.empty() ? engine::ecs::NULL_ENTITY : Selection.front()
					 );
					 ImGui::CloseCurrentPopup();
				 }
			 }});

		// Joins the two selected parts; see `ConnectSelection`.
		run({.Menu = "Insert", .Label = "Constraint", .Draw = [this] { DrawConnectMenu(); }});

		// --- World ----------------------------------------------------------
		command("World", "", "New World...", Action::NewWorld);
		run({.Menu = "World", .Label = "Scenes", .Divider = true, .Draw = [this] {
				 ImGui::TextDisabled("scenes");
				 for (const WorldId id : Universe->Worlds()) {
					 const Name name = Universe->NameOf(id);
					 if (ImGui::MenuItem(name.IsValid() ? Label(name) : "?", nullptr, id == Active)) {
						 // Queued like the Worlds panel's own switch, so both
						 // change the scene at the same point in the frame.
						 PendingActivate = id;
					 }
				 }
			 }});

		// --- View: the viewports and what is drawn over them ------------------
		toggle("View", "General", "Viewport", &ShowViewport);
		// A new panel splits off beside the focused one, as a Play client does.
		// With no dock to go to it would open as imgui's tiny default window over
		// the viewport tab strip. A reopened panel keeps the dock it closed from.
		run({.Menu = "View", .Label = "New Viewport", .Section = "General", .Run = [this] {
				 const size_t from = FocusedViewport;
				 if (ViewportState *view = ExtraAt(AddViewport()); view != nullptr && view->DockInto == 0) {
					 view->SplitBeside = from + 1;
				 }
			 }});

		toggle("View", "General", "View Hidden Components", &ShowHiddenComponents);
		toggle("View", "General", "View Hidden Services", &ShowHiddenServices);

		// What only a panel's own camera shows is greyed while a player's view is in front.
		const char *turn = TurnRefusal(FocusedViewport);
		run(
			{.Menu = "View",
			 .Label = "Ground Grid",
			 .Section = "Debug & Visual",
			 .Hint = turn != nullptr ? GRID_REFUSAL : "",
			 .Toggle = &ShowGrid,
			 .Enabled = turn == nullptr}
		);
		toggle("View", "Debug & Visual", "Direction Gizmo", &ShowDirectionGizmo);
		toggle("View", "Debug & Visual", "3D Cursor", &ShowCursor);
		run(
			{.Menu = "View",
			 .Label = "Orbit Around Cursor",
			 .Section = "Debug & Visual",
			 .Hint = turn != nullptr ? turn : (ShowCursor ? "" : ORBIT_REFUSAL),
			 .Toggle = &OrbitCamera,
			 .Enabled = turn == nullptr && ShowCursor}
		);
		run(
			{.Menu = "View",
			 .Label = "Lock Camera Direction",
			 .Section = "Debug & Visual",
			 .Hint = turn != nullptr ? turn : "",
			 .Toggle = &DirectionLocked,
			 .Enabled = turn == nullptr}
		);
		toggle("View", "Debug & Visual", "Particle Emitters", &ShowParticleEmitters);

		// How the focused viewport looks at the world, for its own camera.
		if (wanted("View")) {
			run(
				{.Menu = "View",
				 .Label = "Orthographic View",
				 .Section = "Viewport Camera",
				 .Hint = "Draws the focused viewport without perspective, so things keep their size at any "
						 "distance. The wheel zooms. The world camera's own lens is not changed.",
				 .Run = [this] { SetViewportFlat(FocusedViewport, !FlatnessOf(FocusedViewport).Flat); },
				 .Checked = FlatnessOf(FocusedViewport).Flat}
			);
			constexpr std::array<std::pair<const char *, ViewportSide>, 7> SIDES{
				{{"Top View", ViewportSide::Top},
				 {"Bottom View", ViewportSide::Bottom},
				 {"Front View", ViewportSide::Front},
				 {"Back View", ViewportSide::Back},
				 {"Left View", ViewportSide::Left},
				 {"Right View", ViewportSide::Right},
				 {"Isometric View", ViewportSide::Isometric}}
			};
			for (const auto &[label, side] : SIDES) {
				run(
					{.Menu = "View",
					 .Label = label,
					 .Section = "Viewport Camera",
					 .Hint = turn != nullptr ? turn : "",
					 .Run = [this, side = side] { FaceViewport(FocusedViewport, side); },
					 .Enabled = turn == nullptr}
				);
			}
		}

		// The focused viewport's diagnostics, read when the row runs rather than
		// held, because the viewport can close between listing and running.
		if (wanted("View")) {
			const ViewportDiagnostics &diagnostics = FocusedDiagnostics();
			run(
				{.Menu = "View",
				 .Label = "Light Influence Probes",
				 .Section = "Viewport Diagnostics",
				 .Hint = "Blue traces open local-light influence, red marks a stop, and orange marks "
						 "pass-through or one surface-camera reflection.",
				 .Run =
					 [this] {
						 FocusedDiagnostics().ShowLightInfluence = !FocusedDiagnostics().ShowLightInfluence;
					 },
				 .Checked = diagnostics.ShowLightInfluence}
			);
			run(
				{.Menu = "View",
				 .Label = "Lock Virtual Camera",
				 .Section = "Viewport Diagnostics",
				 .Hint = "Freezes a virtual camera where the view is now, position and direction, for base "
						 "draw culling, LOD, local lights, particles, spatial GUI layout, and local surface "
						 "aiming. The marker shows it in place; the displayed camera remains free for "
						 "inspection.",
				 .Run =
					 [this] {
						 if (FocusedDiagnostics().FrustumLocked) {
							 FocusedDiagnostics().FrustumLocked = false;
						 } else {
							 LockFocusedVirtualCamera();
						 }
					 },
				 .Checked = diagnostics.FrustumLocked}
			);
			if (diagnostics.FrustumLocked) {
				run(
					{.Menu = "View",
					 .Label = "Recapture Virtual Camera",
					 .Section = "Viewport Diagnostics",
					 .Run = [this] { LockFocusedVirtualCamera(); }}
				);
			}
		}
		// Off by default, see `ShowColliders`.
		toggle("View", "Viewport Diagnostics", "Collider Outlines", &ShowColliders);
		// Off by default, see `ShowProbes`.
		toggle("View", "Viewport Diagnostics", "Baked Probes", &ShowProbes);
		// Off by default, see `ShowPhysicsContacts`.
		toggle("View", "Viewport Diagnostics", "Contact Points", &ShowPhysicsContacts);
		toggle("View", "Viewport Diagnostics", "Contact Impulses", &ShowPhysicsImpulses);
		toggle("View", "Viewport Diagnostics", "Joints and Limits", &ShowPhysicsJoints);
		toggle("View", "Viewport Diagnostics", "Centres of Mass", &ShowPhysicsMass);
		toggle("View", "Viewport Diagnostics", "Sleep and Islands", &ShowPhysicsSleep);
		toggle("View", "Viewport Diagnostics", "Wheels", &ShowPhysicsVehicles);
		toggle("View", "Viewport Diagnostics", "Ragdoll Limbs", &ShowPhysicsRagdolls);
		toggle("View", "Viewport Diagnostics", "Inertia", &ShowPhysicsInertia);
		toggle("View", "Viewport Diagnostics", "Assembly Roots", &ShowPhysicsAssemblies);
		toggle("View", "Viewport Diagnostics", "Continuous Collision", &ShowPhysicsContinuous);
		toggle("View", "Viewport Diagnostics", "Triggers", &ShowPhysicsTriggers);
		toggle("View", "Viewport Diagnostics", "Network Owners", &ShowPhysicsOwners);
		run({.Menu = "View", .Label = "Collider Shape", .Section = "Viewport Diagnostics", .Draw = [this] {
				 DrawColliderShapeMenu();
			 }});
		toggle("View", "Viewport Diagnostics", "Show Active LOD", &ShowActiveLod);
		toggle("View", "Viewport Diagnostics", "Tint Impostors", &TintImpostors);
		toggle("View", "Viewport Diagnostics", "Draw All As Impostors", &ForceImpostors);
		run(
			{.Menu = "View",
			 .Label = "Character Tiers",
			 .Section = "Viewport Diagnostics",
			 .Hint = "Labels each character with its simulation tier, reason and step interval.",
			 .Toggle = &ShowCharacterTiers}
		);
		toggle("View", "Viewport Diagnostics", "LOD Debug Radii", &ShowLodDebugRadii);

		run({.Menu = "View", .Label = "Show Every Panel", .Divider = true, .Run = [this] {
				 SetEveryPanel(true);
			 }});
		run({.Menu = "View", .Label = "Hide Every Panel", .Run = [this] { SetEveryPanel(false); }});
		run({.Menu = "View", .Label = "Reset Layout", .Run = [this] {
				 // Rebuilt on the next frame rather than here, because the
				 // dockspace is mid-frame and rearranging its nodes from inside
				 // a menu is rearranging the tree that is being walked. The
				 // panels a fresh start opens, so a reset looks like one.
				 ResetLayout = true;
				 ShowViewport = ShowExplorer = ShowWorlds = ShowLiveInstances = true;
				 ShowProperties = ShowComponents = ShowOutput = true;
			 }});

		// --- Window: every panel that is not a viewport or a profiler ---------
		// Explorer/Properties lists these from its widgets. Without it they are
		// still drawn, so they keep a row here.
		if (!HostsBuiltinPanel(Plugins, BuiltinStudioPanel::Explorer))
			toggle("Windows", "General", "Explorer", &ShowExplorer);
		toggle("Windows", "General", "Worlds", &ShowWorlds);
		toggle("Windows", "General", "Live Instances", &ShowLiveInstances);
		if (!HostsBuiltinPanel(Plugins, BuiltinStudioPanel::Properties))
			toggle("Windows", "General", "Properties", &ShowProperties);
		toggle("Windows", "General", "UI Authoring", &ShowUiAuthoring);
		toggle("Windows", "General", "Components", &ShowComponents);
		toggle("Windows", "General", "Output", &ShowOutput);
		command("Windows", "General", "Preferences", Action::ShowPreferences, ShowSettings);
		toggle("Windows", "General", "History", &ShowHistory);
		toggle("Windows", "General", "Assets", &ShowAssets);
		toggle("Windows", "General", "CDN", &ShowCdn);
		toggle("Windows", "General", "Plugins", &ShowPlugins);

		// Greyed with no tab open: the panel is its tabs, and `DrawScripts`
		// closes it again the frame it finds none.
		run(
			{.Menu = "Windows",
			 .Label = "Scripts",
			 .Section = "Script",
			 .Hint = Scripts.empty() ? "open a script from the Explorer first" : "",
			 .Toggle = &ShowScripts,
			 .Enabled = !Scripts.empty()}
		);
		toggle("Windows", "Script", "Command Bar", &ShowCommandBar);
		toggle("Windows", "Script", "Scripting", &ShowScripting);
		toggle("Windows", "Script", "Call Stack", &ShowCallStack);
		toggle("Windows", "Script", "Breakpoints", &ShowBreakpointsWatch);
		toggle("Windows", "Script", "Breakpoint History", &ShowBreakpointHistory);
		toggle("Windows", "Script", "Debugger", &ShowDebugger);

		toggle("Windows", "Render", "Render Pipeline", &ShowRenderPipeline);
		toggle("Windows", "Render", "Image Composer", &ShowImageComposer);
		toggle("Windows", "Render", "Asset Pipeline", &ShowAssetPipeline);
		toggle("Windows", "Render", "Procedural Generation", &ShowProcedural);
		toggle("Windows", "Render", "Material Preview", &ShowMaterialPreview);
		toggle("Windows", "Render", "Material Graph", &ShowMaterialGraph);
		toggle("Windows", "Render", "Strand Editor", &ShowStrandEditor);
		toggle("Windows", "Render", "Biome Editor", &ShowBiomeEditor);
		toggle("Windows", "Render", "Effect Timeline", &ShowEffectTimeline);

		toggle("Windows", "Engine", "DataStore Config", &ShowDataStores);
		toggle("Windows", "Engine", "DataStore Editor", &ShowDatasets);
		toggle("Windows", "Engine", "Localization", &ShowLocalization);
		toggle("Windows", "Engine", "Input Actions", &ShowInputActions);
		toggle("Windows", "Engine", "World Streaming", &ShowWorldStreaming);
		toggle("Windows", "Engine", "Foliage", &ShowFoliage);
		toggle("Windows", "Engine", "Terrain", &ShowTerrain);
		toggle("Windows", "Engine", "Planet", &ShowPlanet);
		toggle("Windows", "Engine", "Virtual Devices", &ShowVirtualDevices);
		toggle("Windows", "Engine", "Vegetation", &ShowVegetation);
		toggle("Windows", "Engine", "Physics Settings", &ShowPhysicsSettings);
		toggle("Windows", "Engine", "Surface Masks", &ShowSurfaceMasks);
		toggle("Windows", "Engine", "Network", &ShowNetwork);
		toggle("Windows", "Engine", "Team Create", &ShowTeamCreate);
		toggle("Windows", "Engine", "Team Chat", &ShowTeamChat);
		toggle("Windows", "Engine", "Control (MCP)", &ShowControl);
		toggle("Windows", "Engine", "Web Dashboard", &State->ShowWeb);
		toggle("Windows", "Engine", "Bus", &ShowBus);
		toggle("Windows", "Engine", "Changes", &ShowDiff);

		// Plugin widgets with a `WindowsMenuSection`, at the end of that section
		// or in a section of their own after Studio's. Drawn rows, so a plugin
		// widget never takes a binding name.
		if (wanted("Windows")) {
			for (PluginPresentation *plugin : Plugins) {
				if (plugin == nullptr || !plugin->Running) continue;
				for (PluginWidget &widget : plugin->Widgets) {
					if (widget.WindowsMenuSection.empty()) continue;
					const std::string id = PluginIdentity(*plugin) + "." + widget.Id;
					TopbarItem row{
						.Menu = "Windows",
						.Label = widget.Title,
						.Section = widget.WindowsMenuSection.c_str(),
						.Draw = [&widget, id] {
							ImGui::PushID(id.c_str());
							ImGui::MenuItem(widget.Title.c_str(), nullptr, &widget.Open);
							ImGui::PopID();
						},
					};
					auto at = rows.end();
					for (auto scan = rows.begin(); scan != rows.end(); ++scan) {
						if (std::string_view(scan->Menu) == "Windows" &&
							std::string_view(scan->Section) == widget.WindowsMenuSection)
							at = std::next(scan);
					}
					rows.insert(at, std::move(row));
				}
			}
		}

		// --- Profilers ------------------------------------------------------
		command("Profilers", "Frame Graphs", "CPU FrameGraph", Action::ShowFrameGraph, ShowFrameGraph);
		command("Profilers", "Frame Graphs", "GPU FrameGraph", Action::ShowGpuFrameGraph, ShowGpuFrameGraph);
		toggle("Profilers", "Frame Graphs", "CPU Memory Graph", &State->Memory.ShowCpu);
		toggle("Profilers", "Frame Graphs", "GPU Memory Graph", &State->Memory.ShowGpu);
		toggle("Profilers", "Frame Graphs", "GPU Traffic", &ShowGpuTraffic);
		toggle("Profilers", "Frame Graphs", "Updates", &State->Updates.Show);

		command("Profilers", "Heaps", "CPU Heap", Action::ShowHeap, ShowHeap);
		command("Profilers", "Heaps", "GPU Heap", Action::ShowGpuHeap, ShowGpuHeap);

		command("Profilers", "Profilers", "Statistics", Action::ShowStatistics, ShowStatistics);
		toggle("Profilers", "Profilers", "Script Profiler", &ShowScriptProfile);
		toggle("Profilers", "Profilers", "Pipeline Profile", &ShowPipelineProfile);
		toggle("Profilers", "Profilers", "Physics Profiler", &ShowPhysicsSolver);
		toggle("Profilers", "Profilers", "Asset Profiler", &ShowAssetProfiler);
		toggle("Profilers", "Profilers", "Content Processing", &ShowContentProcessing);

		// --- UI -------------------------------------------------------------
		toggle("UI", "", "Toolbar Editor", &ShowToolbarEditor);
		toggle("UI", "", "Dock Widgets", &ShowDockWidgetEditor);
		run({.Menu = "UI", .Label = "Preview", .Section = "Preview", .Draw = [this] {
				 DrawGuiPreviewItems();
			 }});

		// --- Plugins --------------------------------------------------------
		run({.Menu = "Plugins", .Label = "Installed", .Section = "Installed", .Draw = [this] {
				 DrawPluginMenu();
			 }});
		run({.Menu = "Plugins", .Label = "Plugin Widgets", .Divider = true, .Draw = [this] {
				 // Greyed when no running plugin has a widget, so the
				 // submenu never opens onto nothing.
				 const bool anyWidget =
					 std::any_of(Plugins.begin(), Plugins.end(), [](const PluginPresentation *plugin) {
						 return plugin != nullptr && plugin->Running && !plugin->Widgets.empty();
					 });
				 if (!ImGui::BeginMenu("Plugin Widgets", anyWidget)) {
					 return;
				 }
				 // Headed by plugin, like the actions in `DrawPluginMenu`.
				 for (PluginPresentation *plugin : Plugins) {
					 if (plugin == nullptr || !plugin->Running || plugin->Widgets.empty()) {
						 continue;
					 }
					 ImGui::SeparatorText(plugin->Manifest.Name.c_str());
					 for (PluginWidget &widget : plugin->Widgets) {
						 ImGui::PushID(PluginIdentity(*plugin).c_str());
						 ImGui::PushID(widget.Id.c_str());
						 ImGui::MenuItem(widget.Title.c_str(), nullptr, &widget.Open);
						 ImGui::PopID();
						 ImGui::PopID();
					 }
				 }
				 ImGui::EndMenu();
			 }});

		// --- Emulation and Demos ----------------------------------------------
		run({.Menu = "Emulation", .Label = "Device", .Draw = [this] { DrawEmulationMenu(); }});
		// Enabled while a scene runs. Stop restores one world from its own
		// document and cannot reach a scene created after the run began.
		run({.Menu = "Demos", .Label = "Demo List", .Draw = [this] { DrawExampleSceneItems(); }});

		// --- Run ------------------------------------------------------------
		if (wanted("Run")) {
			// The scene in the viewport being worked in, exactly as the
			// toolbar's buttons: a Play client view means the scene it belongs to.
			const RunMode mode = ModeOf(RunScope());
			command("Run", "", "Play (server + client)", Action::Play, mode == RunMode::Play);
			command("Run", "", "Run (server only)", Action::RunServer, mode == RunMode::Server);
		}
		run({.Menu = "Run", .Label = "Clients", .Divider = true, .Draw = [this] {
				 // Disabled while something runs, because the links are made
				 // at `BeginRun` and a number changed under a live run would
				 // describe something that is not there.
				 ImGui::BeginDisabled(AnyRunning());
				 if (ImGui::BeginMenu("Clients")) {
					 for (int count = 1; count <= MAXIMUM_PLAY_CLIENTS; count++) {
						 char label[32];
						 std::snprintf(label, sizeof(label), "%d client%s", count, count == 1 ? "" : "s");
						 if (ImGui::MenuItem(label, nullptr, PlayClients == count)) {
							 PlayClients = count;
						 }
					 }
					 ImGui::EndMenu();
				 }
				 ImGui::EndDisabled();
				 if (PlayClients > 1) {
					 ImGui::TextDisabled("  Play opens %d clients", PlayClients);
				 }
			 }});
		command("Run", "", "Stop", Action::Stop);
		command("Run", "", "Stop All", Action::StopAll);

		// --- Sync -----------------------------------------------------------
		// The panel with its path filled in, not a sync: a sync replaces world
		// content. A typed path is kept; only an empty field is filled, beside
		// the open game or the working directory.
		const auto suggest = [this](char *field, size_t size, const char *file) {
			ShowRojoSync = true;
			if (field[0] != '\0') {
				return;
			}
			std::error_code ignored;
			const std::filesystem::path folder =
				GamePath.empty() ? std::filesystem::current_path(ignored) : GamePath.parent_path();
			std::snprintf(field, size, "%s", (folder / file).string().c_str());
		};
		toggle("Sync", "", "Sync Rojo", &ShowRojoSync);
		run({.Menu = "Sync", .Label = "Sync Rojo Project...", .Divider = true, .Run = [this, suggest] {
				 suggest(RojoProjectPath, sizeof(RojoProjectPath), "default.project.json");
			 }});
		run({.Menu = "Sync", .Label = "Sync Rojo Universe...", .Run = [this, suggest] {
				 suggest(RojoUniversePath, sizeof(RojoUniversePath), "main.universe.json");
			 }});

		// --- Team Create ----------------------------------------------------
		run({.Menu = "Team Create", .Label = "Session", .Draw = [this] { DrawTeamCreateMenu(); }});

		return rows;
	}

	void Editor::DrawTopbarMenu(std::string_view menu) {
		// A click acts from in here, so what it starts is under the menu's name.
		ENGINE_PROFILE_DYNAMIC("menu", menu, engine::core::ProfileCategory::Render);
		std::string_view section;
		for (const TopbarItem &row : TopbarItems(menu)) {
			if (row.Divider) {
				ImGui::Separator();
			}
			if (section != row.Section) {
				section = row.Section;
				if (!section.empty()) {
					ImGui::SeparatorText(row.Section);
				}
			}

			if (row.Draw) {
				row.Draw();
				continue;
			}

			// Every operator row asks the operator table whether it may run and
			// runs through it, so the menu, the key and the palette agree. A
			// greyed row says why on hover.
			if (row.Command) {
				const Action id = *row.Command;
				const Availability state = Operators.Available(id);
				if (ImGui::MenuItem(
						row.Label.c_str(), Keybinds::Of(id).Text().c_str(), row.Checked, state.Ready
					)) {
					Operators.Run(id);
				}
				if (!state.Ready && !state.Reason.empty() &&
					ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("%s", state.Reason.c_str());
				}
				continue;
			}

			if (row.Toggle != nullptr) {
				ImGui::MenuItem(row.Label.c_str(), row.Shortcut, row.Toggle, row.Enabled);
			} else if (ImGui::MenuItem(row.Label.c_str(), row.Shortcut, row.Checked, row.Enabled) &&
					   row.Run) {
				row.Run();
			}
			if (row.Hint[0] != '\0' && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("%s", row.Hint);
			}
		}
	}

	void Editor::DrawMenuBar() {
		if (!ImGui::BeginMainMenuBar()) {
			return;
		}

		const auto menu = [this](const char *name) {
			if (ImGui::BeginMenu(name)) {
				DrawTopbarMenu(name);
				ImGui::EndMenu();
			}
		};

		for (const char *name : TOPBAR_MENUS) {
			if (std::string_view(name) != "Insert") {
				menu(name);
				continue;
			}
			// Greyed, with the reason on hover, when there is nowhere to insert.
			const WorldId editingWorld = InsertTargetWorld(
				ViewportWorld(FocusedViewport), SelectedWorldRow, SelectionWorld, !Selection.empty()
			);
			if (ImGui::BeginMenu(name, editingWorld.IsValid())) {
				DrawTopbarMenu(name);
				ImGui::EndMenu();
			}
			if (!editingWorld.IsValid() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("there is no scene to insert into");
			}
		}

		// The title, right-aligned. A window title bar is the platform's and
		// says "atomic studio"; what is open belongs where the eye already is.
		{
			const std::string title = TitleText();
			const float width = ImGui::CalcTextSize(title.c_str()).x;
			ImGui::SameLine(ImGui::GetWindowWidth() - width - ImGui::GetStyle().ItemSpacing.x * 3.0f);
			ImGui::TextUnformatted(title.c_str());
		}

		ImGui::EndMainMenuBar();
	}

	void Editor::DrawRecentMenu() {
		// The last five, most recent first, kept in
		// `~/Documents/atomic-game-engine/studio/recent.json` with the rest of
		// the configuration. See `studio/Config.hpp`.
		if (!ImGui::BeginMenu("Open Recent", !Recent.Paths.empty())) {
			return;
		}
		// A copy, because opening a game calls `Recent.Remember` and reorders
		// the very list this loop is walking.
		const std::vector<std::filesystem::path> listed = Recent.Paths;

		std::filesystem::path chosen;
		std::filesystem::path forget;

		for (const std::filesystem::path &path : listed) {
			std::error_code missing;
			const bool there = std::filesystem::is_regular_file(path, missing);
			ImGui::PushID(path.string().c_str());

			// A file that is not there is shown and disabled, not hidden: a
			// project on a drive that is not plugged in is still one somebody
			// wants to see.
			ImGui::BeginDisabled(!there);
			if (ImGui::MenuItem(path.filename().string().c_str())) {
				chosen = path;
			}
			ImGui::EndDisabled();

			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("%s%s", path.string().c_str(), there ? "" : "\n(not found)");
			}

			// The one thing a missing row is still good for.
			if (!there && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
				ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
				forget = path;
			}
			ImGui::PopID();
		}

		ImGui::Separator();
		if (ImGui::MenuItem("Clear List")) {
			Recent.Paths.clear();
			Recent.Save();
		}

		ImGui::EndMenu();

		// After `EndMenu`, because opening a game tears down every world, and
		// doing that while ImGui is inside the menu it is drawing is rearranging
		// the tree being walked.
		if (!forget.empty()) {
			Recent.Forget(forget);
			Recent.Save();
		}
		if (!chosen.empty()) {
			RequestDestructiveAction(DestructiveAction::OpenGame, chosen);
		}
	}

	ViewportDiagnostics &Editor::FocusedDiagnostics() {
		ViewportState *viewport = ExtraAt(FocusedViewport);
		return viewport != nullptr ? viewport->Diagnostics : MainViewportDiagnostics;
	}

	void Editor::LockFocusedVirtualCamera() {
		// The pose last presented, when it is of the world the viewport shows,
		// so the lock freezes what is on screen rather than a camera that has
		// moved since.
		ViewportState *viewport = ExtraAt(FocusedViewport);
		engine::core::CFrame frame = viewport != nullptr ? viewport->Frame : CameraFrame;
		std::optional<engine::scene::Camera> lens;
		float aspect = 0.0f;
		if (FocusedViewport < Overlays.size() && Overlays[FocusedViewport].Presented &&
			Overlays[FocusedViewport].PresentedWorld == ViewportWorld(FocusedViewport)) {
			const OverlaySlot &presented = Overlays[FocusedViewport];
			frame = presented.PresentedFrame;
			lens = presented.PresentedLens;
			if (presented.RenderHeight > 0) {
				aspect = float(presented.RenderWidth) / float(presented.RenderHeight);
			}
		}
		FocusedDiagnostics().LockFrustum(frame, lens, aspect);
	}

	ViewportFlatness &Editor::FlatnessOf(size_t viewport) {
		ViewportState *panel = ExtraAt(viewport);
		return panel != nullptr ? panel->Flatness : MainViewportFlatness;
	}

	void Editor::SetViewportFlat(size_t viewport, bool flat) {
		ViewportFlatness &flatness = FlatnessOf(viewport);
		if (flatness.Flat == flat) return;
		ViewportState *panel = ExtraAt(viewport);
		// A borrowed camera is not moved, and neither is the pose under it: turning on
		// and off again leaves it where it was.
		engine::core::CFrame &frame = panel != nullptr ? panel->Frame : CameraFrame;
		// The lens on the other side of the change, which a flat one still carries.
		const float fieldOfView = viewport < Overlays.size()
									  ? Overlays[viewport].PresentedLens.FieldOfViewRadians
									  : engine::scene::Camera{}.FieldOfViewRadians;
		if (!flat) {
			flatness.Leave(frame, fieldOfView);
			return;
		}
		// What the panel is aimed at: the selection when it is ahead, else the ground,
		// else a point a room's length away.
		const engine::world::WorldId shown = ViewportWorld(viewport);
		engine::core::CFrame seen = frame;
		if (BorrowsCamera(viewport) && viewport < Overlays.size() && Overlays[viewport].Presented &&
			Overlays[viewport].PresentedWorld == shown)
			seen = Overlays[viewport].PresentedFrame;
		const engine::core::Vector3 look = seen.LookVector();
		float distance = 0.0f;
		engine::core::Vector3 centre;
		if (shown == SelectionWorld && SelectionCentre(shown, centre))
			distance = (centre - seen.Position).Dot(look);
		if (!(distance > 1.0f) && std::abs(look.Y) > 0.05f) distance = -seen.Position.Y / look.Y;
		if (!(distance > 1.0f) || distance > Prefs.ViewDistance) distance = 20.0f;
		flatness.Enter(frame, distance, fieldOfView);
	}

	bool Editor::BorrowsCamera(size_t viewport) {
		const WorldId shown = ViewportWorld(viewport);
		if (!shown.IsValid()) return false;
		if (IsReplicaWorld(shown)) return true;
		const ViewportState *panel = ExtraAt(viewport);
		return (panel != nullptr ? panel->Follow : FollowCamera) != engine::ecs::NULL_ENTITY &&
			   !IsRunning(shown);
	}

	const char *Editor::TurnRefusal(size_t viewport) {
		const WorldId shown = ViewportWorld(viewport);
		return shown.IsValid() && IsReplicaWorld(shown) ? "The game turns this player's camera. Look around "
														  "freely in Edit or in the server's view."
														: nullptr;
	}

	bool Editor::OverViewControls(size_t viewport) {
		if (!ShowDirectionGizmo || viewport >= Overlays.size() || !Overlays[viewport].Drawn) return false;
		const OverlaySlot &slot = Overlays[viewport];
		const ViewportDirectionControls controls =
			ResolveViewportDirectionControls(slot.X, slot.Y, slot.Width, Settings.Scale);
		const ImVec2 at = ImGui::GetIO().MousePos;
		return controls.GimbalContains(at.x, at.y) || controls.WireframeContains(at.x, at.y) ||
			   controls.FlatContains(at.x, at.y);
	}

	float Editor::DistanceToSubject(WorldId world, const engine::core::CFrame &eye) const {
		if (Universe == nullptr || !IsReplicaWorld(world)) return 0.0f;
		float distance = 0.0f;
		Universe->Enter(world, [&](const engine::ecs::Store &store) {
			const engine::ecs::Entity camera = RuntimeCameraOf(store);
			if (camera == engine::ecs::NULL_ENTITY) return;
			const engine::ecs::Entity root = engine::scene::CameraSubjectRoot(store, camera);
			if (const auto *body = store.Get<engine::scene::Transform>(root))
				distance = (body->Frame.Position - eye.Position).Dot(eye.LookVector());
		});
		return distance;
	}

	void Editor::FlattenView(size_t viewport, engine::core::CFrame &eye, engine::scene::Camera &lens) {
		ViewportFlatness &flatness = FlatnessOf(viewport);
		if (!flatness.Flat) return;
		// In first person there is no distance to the body, so the last size stays.
		const float distance = DistanceToSubject(ViewportWorld(viewport), eye);
		flatness.SizedByPlayer = distance > 1.0f;
		if (flatness.SizedByPlayer)
			flatness.Height = 2.0f * distance * std::tan(lens.FieldOfViewRadians * 0.5f);
		eye = flatness.Eye(eye, Prefs.ViewDistance);
		flatness.Apply(lens, Prefs.ViewDistance);
	}

	void Editor::FaceViewport(size_t viewport, ViewportSide side) {
		// Off a followed camera first, so what the panel's own one is aimed at stays in place.
		ViewportState *panel = ExtraAt(viewport);
		(panel != nullptr ? panel->Follow : FollowCamera) = engine::ecs::NULL_ENTITY;
		SetViewportFlat(viewport, true);
		engine::core::CFrame &frame = panel != nullptr ? panel->Frame : CameraFrame;
		const ViewportCameraPose pose = FaceSide(frame.Position, side);
		frame = pose.Frame;
		(panel != nullptr ? panel->Yaw : CameraYaw) = pose.Yaw;
		(panel != nullptr ? panel->Pitch : CameraPitch) = pose.Pitch;
	}

	void Editor::DrawColliderShapeMenu() {
		// The three shapes a part has, as one radio rather than three toggles,
		// because a face is drawn as one of them. Greyed with the view off.
		ImGui::BeginDisabled(!ShowColliders);
		if (ImGui::BeginMenu("Collider Shape")) {
			const auto option = [this](const char *label, ColliderShapeView which, const char *hint) {
				if (ImGui::MenuItem(label, nullptr, ColliderShapes == which)) {
					ColliderShapes = which;
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("%s", hint);
				}
			};

			option(
				"As chosen",
				ColliderShapeView::Chosen,
				"What Collider.CollisionShape selects, which is what actually collides."
			);
			option(
				"Precise", ColliderShapeView::Precise, "The baked triangle soup, for anything that has one."
			);
			option("Hull", ColliderShapeView::Hull, "The baked convex hull, for anything that has one.");
			option(
				"Bounds",
				ColliderShapeView::Bounds,
				"The part's own box - what a shape falls back to when its name does not resolve."
			);

			ImGui::Separator();
			ImGui::MenuItem("Fill faces", nullptr, &ColliderFill);
			ImGui::MenuItem("Hide textures", nullptr, &ColliderHideTextures);
			ImGui::EndMenu();
		}
		ImGui::EndDisabled();
	}
}
