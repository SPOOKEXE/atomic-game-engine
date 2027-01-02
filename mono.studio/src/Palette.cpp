// The operator table's contents, the command list built over it and the
// panels, and the palette that walks that list.
//
// **The registrations are here rather than beside the things they call**, which
// is the one arrangement that makes the table readable as a list of what the
// editor does. Scattered across `Interface.cpp`, `Explorer.cpp` and `Editor.cpp`
// it would be a registry nobody could read in one go - and the reason for having
// it at all is that there is one place to look.

#include "PlayedInput.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <functional>
#include <imgui.h>
#include <string>
#include <string_view>
#include <studio/CommandList.hpp>
#include <studio/Editor.hpp>
#include <studio/Keybinds.hpp>
#include <studio/Widgets.hpp>

namespace studio {

	namespace {
		// The reason a command that edits the selection gives when there is
		// none. Written once because it is the same sentence four times, and
		// four hand-written versions of it is how a program ends up telling
		// somebody "no selection" in one place and "nothing selected" in
		// another.
		Availability NeedsSelection(bool have) {
			return have ? Availability::Yes() : Availability::No("nothing is selected");
		}
	}

	void Editor::RegisterOperators() {
		const auto always = [] { return Availability::Yes(); };

		// --- the file -------------------------------------------------------

		Operators.Add({Action::NewGame, "New Game", "Start an empty universe", always, [this] {
						   RequestDestructiveAction(DestructiveAction::NewGame);
					   }});

		Operators.Add({Action::OpenGame, "Open Game", "Open a game or universe file", always, [this] {
						   AskingOpen = true;
						   PathBuffer = GamePath.string();
					   }});

		// **Refused while a scene runs.** Play runs on the authored world, so
		// saving then would write the play state to disk; Stop puts the
		// authored scene back and the file would disagree with it.
		const auto saveable = [this] {
			return AnyRunning() ? Availability::No("stop the running scenes before saving")
								: Availability::Yes();
		};

		// Always available otherwise, even unchanged: a save is also how
		// somebody makes sure the file on disk is this one.
		Operators.Add({Action::Save, "Save", "Write the game to its file", saveable, [this] {
						   if (GamePath.empty()) {
							   BeginSaveAs();
						   } else {
							   SaveGame(GamePath);
						   }
					   }});

		Operators.Add({Action::SaveAs, "Save As", "Write the game somewhere new", saveable, [this] {
						   BeginSaveAs();
					   }});

		Operators.Add({Action::NewWorld, "New World", "Add an empty scene to the universe", always, [this] {
						   RequestNewWorld();
					   }});

		// --- running --------------------------------------------------------

		// **Scoped to the focused viewport's world, not "the" world**, for the
		// reason the toolbar gives at length: with runs per world, a transport
		// that always described the active world was describing the wrong one
		// half the time.
		Operators.Add(
			{Action::Play,
			 "Play",
			 "Run the server and a client in this process",
			 [this] {
				 return ViewportWorld(FocusedViewport).IsValid()
							? Availability::Yes()
							: Availability::No("this viewport has no scene");
			 },
			 [this] {
				 // A Play client view toggles the run it shows, never a run inside the replica.
				 const engine::world::WorldId scope = RunScope();
				 SetRunMode(scope, ModeOf(scope) == RunMode::Play ? RunMode::Edit : RunMode::Play);
			 }}
		);

		Operators.Add(
			{Action::RunServer,
			 "Run",
			 "Run the server's scripts only",
			 [this] {
				 return ViewportWorld(FocusedViewport).IsValid()
							? Availability::Yes()
							: Availability::No("this viewport has no scene");
			 },
			 [this] {
				 const engine::world::WorldId scope = RunScope();
				 SetRunMode(scope, ModeOf(scope) == RunMode::Server ? RunMode::Edit : RunMode::Server);
			 }}
		);

		Operators.Add(
			{Action::Stop,
			 "Stop",
			 "Stop and restore the scene as it was",
			 [this] {
				 return ModeOf(RunScope()) != RunMode::Edit ? Availability::Yes()
															: Availability::No("this scene is not running");
			 },
			 [this] { SetRunMode(RunScope(), RunMode::Edit); }}
		);

		Operators.Add(
			{Action::StopAll,
			 "Stop All",
			 "Stop every running scene",
			 [this] { return AnyRunning() ? Availability::Yes() : Availability::No("nothing is running"); },
			 [this] {
				 EndAllRuns();
				 // A run that cannot stop this frame is queued, so only an
				 // empty list is a stop that happened.
				 Say(AnyRunning() ? "stopping every scene" : "stopped every scene");
			 }}
		);

		Operators.Add(
			{Action::ClientSettings,
			 "Client Settings",
			 "Open the in-game settings for this viewport",
			 [this] {
				 // The client view a Play run shows is where these settings belong.
				 return ModeOf(RunScope()) == RunMode::Play
							? Availability::Yes()
							: Availability::No("this viewport is not playing");
			 },
			 [this] { ShowClientSettings = !ShowClientSettings; }}
		);

		// --- editing --------------------------------------------------------

		Operators.Add(
			{Action::Undo,
			 "Undo",
			 "Reverse the last edit",
			 [this] {
				 return Commands != nullptr && Commands->CanUndo()
							? Availability::Yes()
							: Availability::No("there is nothing to undo");
			 },
			 [this] { UndoEdit(); }}
		);

		Operators.Add(
			{Action::Redo,
			 "Redo",
			 "Reapply the last undone edit",
			 [this] {
				 return Commands != nullptr && Commands->CanRedo()
							? Availability::Yes()
							: Availability::No("there is nothing to redo");
			 },
			 [this] { RedoEdit(); }}
		);

		Operators.Add(
			{Action::Duplicate,
			 "Duplicate",
			 "Copy the selection beside itself",
			 [this] { return NeedsSelection(!Selection.empty()); },
			 [this] { DuplicateSelection(); }}
		);

		Operators.Add(
			{Action::Delete,
			 "Delete",
			 "Delete the selection",
			 [this] { return NeedsSelection(!Selection.empty()); },
			 [this] { DeleteSelection(); }}
		);

		Operators.Add(
			{Action::SelectNone,
			 "Select None",
			 "Clear the selection",
			 [this] {
				 return NeedsSelection(!Selection.empty() || SelectedWorldRow.IsValid() || UniverseSelected);
			 },
			 [this] { ClearSelection(); }}
		);

		Operators.Add(
			{Action::Rename,
			 "Rename",
			 "Rename the selected instance",
			 [this] { return NeedsSelection(!Selection.empty()); },
			 [this] { BeginRename(SelectionWorld, Selection.empty() ? Entity{} : Selection.front()); }}
		);

		// --- the manipulators -----------------------------------------------
		//
		// **Registered rather than switched on directly by the key**, like
		// everything else here: the ribbon's buttons, the palette and the
		// binding all end up in one place, so a fifth way to change tool cannot
		// disagree with the other four about what "Scale" means.
		//
		// Always available. A tool with nothing selected draws no handles and
		// costs nothing, and greying the buttons would make picking a tool
		// something you can only do *after* choosing what to point it at -
		// which is the wrong way round for a person who selects with the tool
		// already in hand.
		const auto tool = [this, always](Action id, const char *name, const char *what, ToolMode mode) {
			Operators.Add({id, name, what, always, [this, mode] { CurrentTool = mode; }});
		};

		tool(Action::ToolSelect, "Select Tool", "Click to select, with no handles", ToolMode::Select);
		tool(Action::ToolMove, "Move Tool", "Drag an axis to move the selection", ToolMode::Move);
		tool(Action::ToolRotate, "Rotate Tool", "Drag a ring to turn the selection", ToolMode::Rotate);
		tool(Action::ToolScale, "Scale Tool", "Drag an axis to resize the selection", ToolMode::Scale);
		// The brush is nothing without its panel, which says what it paints.
		Operators.Add(
			{Action::ToolPaintMask,
			 "Paint Mask Tool",
			 "Drag over a surface to paint a named mask",
			 always,
			 [this] {
				 CurrentTool = ToolMode::PaintMask;
				 ShowSurfaceMasks = true;
			 }}
		);

		// --- the panels -----------------------------------------------------

		// Toggles, like the Profilers menu's rows for the same panels, so the key
		// that opens one also closes it.
		Operators.Add(
			{Action::ShowStatistics, "Statistics", "Show or hide the frame rate panel", always, [this] {
				 ShowStatistics = !ShowStatistics;
			 }}
		);

		Operators.Add(
			{Action::ShowFrameGraph,
			 "CPU FrameGraph",
			 "Show or hide where the frame's CPU time went",
			 always,
			 [this] { ShowFrameGraph = !ShowFrameGraph; }}
		);
		Operators.Add(
			{Action::ShowGpuFrameGraph,
			 "GPU FrameGraph",
			 "Show or hide where the frame's GPU time went",
			 always,
			 [this] { ShowGpuFrameGraph = !ShowGpuFrameGraph; }}
		);
		Operators.Add({Action::ShowHeap, "CPU Heap", "Show or hide where the memory went", always, [this] {
						   ShowHeap = !ShowHeap;
					   }});
		Operators.Add(
			{Action::ShowGpuHeap, "GPU Heap", "Show or hide where the GPU memory went", always, [this] {
				 ShowGpuHeap = !ShowGpuHeap;
			 }}
		);
		Operators.Add(
			{Action::ShowPreferences, "Preferences", "Show or hide Studio preferences", always, [this] {
				 ShowSettings = !ShowSettings;
				 if (ShowSettings) {
					 FocusSettings = true;
				 }
			 }}
		);

		Operators.Add({Action::CommandPalette, "Command Palette", "Find and run any command", always, [this] {
						   ShowPalette = !ShowPalette;
					   }});

		Operators.Add(
			{Action::TakeScreenshot,
			 "Screenshot",
			 "Save a 1920x1080 image of the selected viewport",
			 [this] {
				 if (ScreenshotToken != 0 || ScreenshotViewport.has_value())
					 return Availability::No("a screenshot is already being taken");
				 const ViewportState *extra = ExtraAt(FocusedViewport);
				 const bool open = extra != nullptr ? extra->Open : ShowViewport;
				 return open ? Availability::Yes() : Availability::No("no viewport is open");
			 },
			 [this] { ScreenshotViewport = FocusedViewport; }}
		);

		Operators.Add(
			{Action::ToggleScriptInput,
			 "Script Input",
			 "Stop scripts from controlling the played world's input, or allow them again",
			 always,
			 [this] { PlayedInput->ScriptNotice.Toggle(engine::core::Clock::Seconds()); }}
		);

		Operators.Add(
			{Action::SearchAllReplaceAll,
			 "Search-All-Replace-All",
			 "Open script search and replace across the active script",
			 [this] { return Scripts.empty() ? Availability::No("no script is open") : Availability::Yes(); },
			 [this] {
				 ShowScripts = true;
				 ShowFind = true;
				 FocusFind = true;
			 }}
		);

		// **The join, checked where it is made.** `tests/Operators.cpp` proves
		// the property is satisfiable; this proves these registrations satisfy
		// it. Without it, an `Action` added to `Keybinds.cpp` and forgotten here
		// is a command with a binding and no behaviour - the key does nothing,
		// the palette does not list it, and neither says why.
		//
		// A warning rather than an abort: a missing operator makes one command
		// unreachable and an editor that refused to start over it would make
		// every command unreachable.
		for (const Keybind &binding : Keybinds::All()) {
			if (binding.Bound != Action::Count && Operators.Find(binding.Bound) == nullptr) {
				ENGINE_WARN("command '{}' has a binding and no operator", binding.Id);
			}
		}
	}

	std::vector<EditorCommand> Editor::ToggleCommands() {
		std::vector<EditorCommand> commands;

		// Every panel. The id is the panel's `panels.json` id in lower case,
		// which is also the id of the six panels that have an `Action`, so
		// those merge into their action rather than listing twice.
		for (const PanelToggle &panel : PanelToggles()) {
			std::string id = std::string("panel.") + panel.Id;
			std::transform(id.begin(), id.end(), id.begin(), [](unsigned char c) {
				return static_cast<char>(std::tolower(c));
			});
			AddCommand(
				commands,
				FlagCommand(
					std::move(id),
					"Panel",
					std::string("Toggle ") + panel.Label,
					std::string("Show or hide the ") + panel.Label + " panel",
					panel.Open
				)
			);
		}

		// Every running plugin's dock widget. One that hosts a built-in panel
		// shares that panel's open flag and is already listed above.
		for (PluginPresentation *plugin : Plugins) {
			if (plugin == nullptr || !plugin->Running) {
				continue;
			}
			for (PluginWidget &widget : plugin->Widgets) {
				if (widget.BuiltinPanel != BuiltinStudioPanel::None) {
					continue;
				}
				AddCommand(
					commands,
					FlagCommand(
						"plugin." + CommandId(PluginIdentity(*plugin), widget.Id),
						"Plugin",
						"Toggle " + widget.Title,
						"Show or hide the " + widget.Title + " widget of " + plugin->Manifest.Name,
						&widget.Open
					)
				);
			}
		}

		// What is drawn over the viewports. Ids are `CommandId("View", label)`,
		// the id a View menu row with the same label generates, so the topbar
		// rows below merge with these by id and by flag and keep these
		// descriptions.
		const auto view = [&](const char *label, const char *description, bool *flag) {
			AddCommand(commands, FlagCommand(CommandId("View", label), "View", label, description, flag));
		};
		view("Ground Grid", "Draw the ground grid and origin axes", &ShowGrid);
		view("Direction Gizmo", "Draw the axis widget in the viewport corner", &ShowDirectionGizmo);
		view("3D Cursor", "Draw the 3D cursor", &ShowCursor);
		view("Orbit Around Cursor", "Orbit the camera around the 3D cursor", &OrbitCamera);
		view("Lock Camera Direction", "Keep the camera facing one way while it moves", &DirectionLocked);
		view("Particle Emitters", "Draw particle emitters in edit mode", &ShowParticleEmitters);
		view("Collider Outlines", "Outline the shapes parts collide as", &ShowColliders);
		view("Baked Probes", "Show the light every light and reflection probe holds, as balls", &ShowProbes);
		view("Contact Points", "Show where bodies touch and which way they push", &ShowPhysicsContacts);
		view(
			"Contact Impulses",
			"Show how hard each contact pushes and between which materials",
			&ShowPhysicsImpulses
		);
		view(
			"Joints and Limits",
			"Show joints, their axes and limits, and drag a selected one's limits",
			&ShowPhysicsJoints
		);
		view("Centres of Mass", "Mark where each body turns about", &ShowPhysicsMass);
		view(
			"Sleep and Islands",
			"Outline bodies green while awake and by sleeping set while asleep",
			&ShowPhysicsSleep
		);
		view("Wheels", "Show where each wheel touches the ground", &ShowPhysicsVehicles);
		view(
			"Ragdoll Limbs",
			"Show the limbs a character would go limp into and their joint limits",
			&ShowPhysicsRagdolls
		);
		view(
			"Inertia",
			"Show how far each body's mass sits from its centre about each axis",
			&ShowPhysicsInertia
		);
		view("Assembly Roots", "Link each welded part to the root of its assembly", &ShowPhysicsAssemblies);
		view(
			"Continuous Collision", "Outline bodies that continuous collision sweeps", &ShowPhysicsContinuous
		);
		view("Triggers", "Outline trigger colliders", &ShowPhysicsTriggers);
		view("Network Owners", "Outline simulated parts by the player that owns them", &ShowPhysicsOwners);
		view("Show Active LOD", "Label each mesh with the level of detail it draws", &ShowActiveLod);
		view("Tint Impostors", "Colour every mesh and plant that is drawn as an impostor", &TintImpostors);
		view(
			"Draw All As Impostors", "Draw every mesh and plant that has an impostor as it", &ForceImpostors
		);
		view("Character Tiers", "Label each character with its simulation tier", &ShowCharacterTiers);
		view("LOD Debug Radii", "Draw the distances levels of detail switch at", &ShowLodDebugRadii);

		// The renderer keeps this one, so it has no flag to point at.
		EditorCommand wireframe;
		wireframe.Id = CommandId("View", "Wireframe");
		wireframe.Category = "View";
		wireframe.Name = "Wireframe";
		wireframe.Description = "Draw the world as triangle edges";
		wireframe.Checked = [this] { return Renderer.Wireframe(); };
		wireframe.Run = [this] { Renderer.SetWireframe(!Renderer.Wireframe()); };
		AddCommand(commands, std::move(wireframe));

		// Every first-order topbar dropdown row that is a toggle or a call, so
		// each one has a keybind row and a palette entry. Operator rows are
		// already listed through their `Action`, and rows that draw a list or a
		// submenu are not one command. A row whose flag a panel or view toggle
		// above already holds merges into it, and a greyed row refuses there
		// too, with its hint as the reason, so the menu and the palette agree.
		for (TopbarItem &row : TopbarItems()) {
			if (row.Command || row.Draw) {
				continue;
			}
			EditorCommand command;
			if (row.Toggle != nullptr) {
				command =
					FlagCommand(CommandId(row.Menu, row.Label), row.Menu, row.Label, row.Hint, row.Toggle);
			} else if (row.Run) {
				command.Id = CommandId(row.Menu, row.Label);
				command.Category = row.Menu;
				command.Name = row.Label;
				command.Description = row.Hint;
				command.Run = std::move(row.Run);
			} else {
				continue;
			}
			if (!row.Enabled) {
				std::string reason = row.Hint[0] != '\0' ? row.Hint : "not available right now";
				command.Poll = [reason = std::move(reason)] { return Availability::No(reason); };
			}
			AddCommand(commands, std::move(command));
		}

		return commands;
	}

	std::vector<EditorCommand> Editor::PaletteCommands() {
		std::vector<EditorCommand> commands;
		for (const Operator &op : Operators.All()) {
			EditorCommand command;
			for (const Keybind &binding : Keybinds::All()) {
				if (binding.Bound == op.Id) {
					command.Id = binding.Id;
					break;
				}
			}
			command.Category = CommandCategory(command.Id);
			command.Name = op.Name;
			command.Description = op.Description;
			command.Bound = op.Id;
			AddCommand(commands, std::move(command));
		}

		// Another source is a loop like this one, appending through
		// `AddCommand` so a command two sources name is listed once.
		for (EditorCommand &command : ToggleCommands()) {
			AddCommand(commands, std::move(command));
		}
		return commands;
	}

	uint64_t Editor::ToggleCommandShape() {
		size_t shape = FocusedDiagnostics().FrustumLocked ? 1 : 0;
		const auto mix = [&shape](std::string_view text) {
			shape = shape * 31 + std::hash<std::string_view>{}(text);
		};
		for (const PluginPresentation *plugin : Plugins) {
			if (plugin == nullptr || !plugin->Running) {
				continue;
			}
			mix(PluginIdentity(*plugin));
			for (const PluginWidget &widget : plugin->Widgets) {
				if (widget.BuiltinPanel == BuiltinStudioPanel::None) {
					mix(widget.Id);
				}
			}
		}
		return shape;
	}

	void Editor::RunToggleShortcuts() {
		// The whole list is a few hundred strings and closures, so it is built
		// only when it can hold a new row or when a key it answers was pressed.
		const uint64_t shape = ToggleCommandShape();
		const bool changed = RegisteredToggleShape != shape;
		if (!changed && !Keybinds::FiredRegistered()) {
			return;
		}
		RegisteredToggleShape = shape;

		for (const EditorCommand &command : ToggleCommands()) {
			const Keybind &row =
				Keybinds::Register(command.Id, command.Name, command.Description, Scope::Global);

			// A row that is an `Action` fires through the operator loop in
			// `DrawShortcuts`; firing it here too would toggle it twice.
			if (row.Bound == Action::Count && Keybinds::Fired(command.Id)) {
				studio::RunCommand(command, Operators);
			}
		}
	}

	namespace {
		// Paints a palette label, the matched characters in the accent colour.
		// Runs of one colour are drawn as one string, so a multi-byte
		// character is never split unless the query itself matched inside it.
		void PaintMatchedLabel(
			ImDrawList *draw,
			ImVec2 at,
			const std::string &label,
			const std::vector<size_t> &highlight,
			ImU32 colour
		) {
			const ImU32 accent = engine::ui::AccentColour();
			size_t start = 0;
			while (start < label.size()) {
				const bool lit = std::binary_search(highlight.begin(), highlight.end(), start);
				size_t end = start + 1;
				while (end < label.size() &&
					   std::binary_search(highlight.begin(), highlight.end(), end) == lit) {
					end++;
				}
				const char *begin = label.data() + start;
				const char *finish = label.data() + end;
				draw->AddText(at, lit ? accent : colour, begin, finish);
				at.x += ImGui::CalcTextSize(begin, finish).x;
				start = end;
			}
		}
	}

	void Editor::DrawPalette() {
		if (ShowPalette) {
			ImGui::OpenPopup("##palette");
		}

		// Positioned near the top rather than centred: the list grows downwards
		// as you type, and a centred palette moves its own first row every
		// keystroke.
		const ImGuiViewport *viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(
			ImVec2(viewport->GetCenter().x, viewport->WorkPos.y + viewport->WorkSize.y * 0.18f),
			ImGuiCond_Always,
			ImVec2(0.5f, 0.0f)
		);
		ImGui::SetNextWindowSize(ImVec2(640.0f * Settings.Scale, 0.0f), ImGuiCond_Always);

		if (!ImGui::BeginPopup("##palette")) {
			ShowPalette = false;
			return;
		}
		if (!ShowPalette) {
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			return;
		}

		// Focused on the frame it opens, so the first keystroke is part of the
		// query rather than being swallowed. The same trick `PathPrompt` uses.
		const bool appearing = ImGui::IsWindowAppearing();
		if (appearing) {
			ImGui::SetKeyboardFocusHere();
			PaletteQuery.clear();
			PaletteCursor = 0;
		}

		ImGui::SetNextItemWidth(-1.0f);
		bool moved = appearing;
		if (TextField("##palette-query", PaletteQuery, "type a command")) {
			// The row that was second for one query is not the second for the
			// next, so the cursor cannot survive a change to the filter.
			PaletteCursor = 0;
			moved = true;
		}
		if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
			ShowPalette = false;
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			return;
		}

		// Built while the palette is open only, so panels and plugin widgets
		// that appeared since it last opened are in it.
		const std::vector<EditorCommand> commands = PaletteCommands();
		const std::vector<CommandMatch> found = RankCommands(commands, PaletteQuery, PaletteRecent);

		if (found.empty()) {
			ImGui::Separator();
			ImGui::TextDisabled("no command matches");
			ImGui::EndPopup();
			return;
		}

		const int last = static_cast<int>(found.size()) - 1;
		if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
			PaletteCursor = PaletteCursor >= last ? 0 : PaletteCursor + 1;
			moved = true;
		}
		if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
			PaletteCursor = PaletteCursor <= 0 ? last : PaletteCursor - 1;
			moved = true;
		}
		PaletteCursor = std::clamp(PaletteCursor, 0, last);

		ImGui::Separator();

		// **Chosen outside the loop and run after `EndPopup`.** Running a
		// command from inside the row that drew it would let one that closes
		// the palette - or opens a modal - do so while imgui is still inside
		// the popup it belongs to.
		int chosen = -1;

		const float lineHeight = ImGui::GetTextLineHeight();
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float box = lineHeight * 0.7f;

		if (ImGui::BeginChild("##palette-rows", ImVec2(0.0f, 360.0f * Settings.Scale))) {
			ImDrawList *draw = ImGui::GetWindowDrawList();
			const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
			const ImU32 muted = engine::ui::MutedColour();

			for (int index = 0; index <= last; index++) {
				const CommandMatch &match = found[static_cast<size_t>(index)];
				const EditorCommand &command = commands[match.Index];
				const Availability state = CommandAvailability(command, Operators);

				// The id is pinned to the command rather than to the label, so
				// a row keeps its identity as the filter reorders the list.
				ImGui::PushID(command.Id.c_str());
				if (ImGui::Selectable(
						"##command", index == PaletteCursor, ImGuiSelectableFlags_AllowDoubleClick
					)) {
					chosen = index;
				}
				const ImVec2 rowMin = ImGui::GetItemRectMin();
				const ImVec2 rowMax = ImGui::GetItemRectMax();
				if (ImGui::IsItemHovered() && !command.Description.empty()) {
					ImGui::SetTooltip("%s", command.Description.c_str());
				}

				// A box for every toggle, filled when it is on. Every row keeps
				// the column, so labels line up whether or not they toggle.
				const ImVec2 boxMin(rowMin.x, rowMin.y + (lineHeight - box) * 0.5f);
				const ImVec2 boxMax(boxMin.x + box, boxMin.y + box);
				if (IsChecked(command)) {
					draw->AddRectFilled(boxMin, boxMax, engine::ui::AccentColour());
				} else if (IsToggle(command)) {
					draw->AddRect(boxMin, boxMax, muted);
				}

				PaintMatchedLabel(
					draw,
					ImVec2(boxMax.x + spacing, rowMin.y),
					CommandLabel(command),
					match.Highlight,
					state.Ready ? text : muted
				);

				// **The reason, where a shortcut would go when there is one.**
				// A greyed row that does not say why is a row somebody clicks
				// twice before giving up. See `Operators.hpp`.
				const Keybind *binding = Keybinds::Find(command.Id);
				const std::string keys = binding != nullptr ? binding->Keys.Text() : std::string();
				const std::string right = state.Ready ? keys : state.Reason;
				if (!right.empty()) {
					const float width = ImGui::CalcTextSize(right.c_str()).x;
					draw->AddText(ImVec2(rowMax.x - width, rowMin.y), muted, right.c_str());
				}

				if (index == PaletteCursor && moved) {
					ImGui::SetScrollHereY();
				}
				ImGui::PopID();
			}
		}
		ImGui::EndChild();

		if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
			chosen = PaletteCursor;
		}

		if (chosen >= 0) {
			ShowPalette = false;
			ImGui::CloseCurrentPopup();
		}

		ImGui::EndPopup();

		// Outside the popup, per the note above. An unavailable command is a
		// no-op rather than a refusal with a message: the reason is already on
		// the row that was chosen.
		if (chosen >= 0) {
			const EditorCommand &command = commands[found[static_cast<size_t>(chosen)].Index];
			if (studio::RunCommand(command, Operators)) {
				RememberCommand(PaletteRecent, command.Id);
			}
		}
	}
}
