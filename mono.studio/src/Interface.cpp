#include "DockLayout.hpp"
#include "InsertTarget.hpp"
#include "PlayedInput.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/SemanticSnapshotCodec.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/scene/Components.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/ui/Fonts.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Prompts.hpp>
#include <engine/ui/Theme.hpp>

#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <client/Screenshot.hpp>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <imgui.h>
#include <imgui_internal.h>
#include <span>
#include <string_view>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/Keybinds.hpp>
#include <studio/PlayLink.hpp>
#include <studio/Presentation.hpp>
#include <studio/Widgets.hpp>
#include <vector>

namespace studio {

	using engine::core::CFrame;
	using engine::core::LogLevel;
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;

	namespace {
		// **The dockspace's id carries a version, and bumping it is how a new
		// panel gets a home.**
		//
		// imgui writes the layout to an ini and owns it from then on, which is
		// right - an editor that threw away wherever somebody dragged a panel to
		// would be unusable. But it also means a panel added in a later build is
		// a window the saved layout has never heard of, so it opens floating in
		// the corner. That is exactly what `Viewport` and `Worlds` did.
		//
		// A version in the id makes the old node unfindable, so the default
		// layout is rebuilt once and then owned by the ini again. **Bump this
		// when a panel is added or the arrangement changes**, and not otherwise
		// - every bump costs everybody their layout.
		constexpr const char *DOCKSPACE = "StudioDockSpace.v22";

		constexpr const char *VIEWPORT = "Viewport 1";
		constexpr const char *VIEWPORT2 = "Viewport 2";
		constexpr const char *EXPLORER = "Explorer";
		constexpr const char *PROPERTIES = "Properties";
		constexpr const char *UI_AUTHORING = "UI Authoring";
		constexpr const char *COMPONENTS = "Components";
		constexpr const char *WORLDS = "Worlds";
		constexpr const char *INSTANCES = "Live Instances";
		constexpr const char *OUTPUT = "Output";
		// **The title reads "Preferences" and the id stays "Studio Settings".**
		// imgui derives a window's id from its label, and the saved layout keys
		// on that id - so renaming the panel outright would leave the ini's
		// entry orphaned and the panel would come back floating in a corner for
		// everybody who had docked it. `###` pins the id to the old name while
		// the visible title changes, which is the same trick the script tabs use
		// to survive a rename. See `mono.studio/AGENTS.md`.
		constexpr const char *SETTINGS = "Preferences###Studio Settings";
		constexpr const char *STATISTICS = "Statistics";
		constexpr const char *FRAMEGRAPH = "CPU FrameGraph###Frame Graph";
		constexpr const char *GPU_FRAMEGRAPH = "GPU FrameGraph";
		constexpr const char *HEAP = "CPU Heap###Heap";
		constexpr const char *GPU_HEAP = "GPU Heap";
		constexpr const char *ROJO_SYNC = "Sync Rojo";
		constexpr const char *TOOLBAR_EDITOR = "Toolbar Editor";
		constexpr const char *DOCK_WIDGET_EDITOR = "Dock Widgets";

		struct NativePanelDock {
			const char *Label = nullptr;
			PluginDock Dock = PluginDock::Floating;
		};

		// One declaration gives every native panel both its settings entry and its
		// first-run home. Adding it to only one side is how panels became floaters.
		constexpr NativePanelDock NATIVE_PANEL_DOCKS[]{
			{EXPLORER, PluginDock::Left},
			{WORLDS, PluginDock::Left},
			{INSTANCES, PluginDock::Left},
			{PROPERTIES, PluginDock::Right},
			{UI_AUTHORING, PluginDock::Right},
			{COMPONENTS, PluginDock::Right},
			{OUTPUT, PluginDock::Bottom},
			{"Command Bar", PluginDock::Bottom},
			{SETTINGS, PluginDock::Right},
			{STATISTICS, PluginDock::Right},
			{FRAMEGRAPH, PluginDock::Bottom},
			{GPU_FRAMEGRAPH, PluginDock::Bottom},
			{HEAP, PluginDock::Bottom},
			{GPU_HEAP, PluginDock::Bottom},
			{ROJO_SYNC, PluginDock::Right},
			{"History", PluginDock::Left},
			{"Assets", PluginDock::Left},
			{"Asset Profiler", PluginDock::Bottom},
			{"Physics Profiler", PluginDock::Bottom},
			{"Scripting", PluginDock::Bottom},
			{"Render Pipeline", PluginDock::Bottom},
			{"Image Composer", PluginDock::Bottom},
			{"Procedural Generation", PluginDock::Bottom},
			{"Pipeline Profile", PluginDock::Bottom},
			{"Network", PluginDock::Right},
			{"Team Create", PluginDock::Right},
			{"Team Chat", PluginDock::Right},
			{"Control (MCP)", PluginDock::Bottom},
			{"Plugins", PluginDock::Right},
			{TOOLBAR_EDITOR, PluginDock::Bottom},
			{DOCK_WIDGET_EDITOR, PluginDock::Right},
			{"Dataset Editor", PluginDock::Bottom},
			{"DataStores", PluginDock::Right},
			{"CDN", PluginDock::Right},
			{"Roblox Import", PluginDock::Bottom},
			{"Bus", PluginDock::Bottom},
			{"Script Profiler", PluginDock::Bottom},
			{"Changes", PluginDock::Bottom},
			{"Debugger", PluginDock::Bottom},
			{"Call Stack", PluginDock::Bottom},
			{"Breakpoints", PluginDock::Bottom},
		};

		constexpr auto SKINNABLE = [] {
			std::array<const char *, std::size(NATIVE_PANEL_DOCKS) + 2> panels{};
			panels[0] = VIEWPORT;
			panels[1] = VIEWPORT2;
			for (size_t index = 0; index < std::size(NATIVE_PANEL_DOCKS); index++) {
				panels[index + 2] = NATIVE_PANEL_DOCKS[index].Label;
			}
			return panels;
		}();

		struct PluginDockRequest {
			std::string Label;
			PluginDock Dock = PluginDock::Floating;
		};

		// The first-run layout, built once and then owned by the ini file.
		//
		// **Only when imgui has no layout of its own.** Rebuilding every run
		// would throw away wherever somebody dragged a panel to, which is the
		// single most annoying thing an editor can do.
		// @param dockspace     The dockspace node to fill.
		// @param extraTitles   The extra viewport panels, in index order. Passed in
		//                      rather than spelled here because the editor owns
		//                      both how many there are and what they are called -
		//                      see `Editor::ResizeViewports`.
		// @param splitViewports Whether an open viewport needs a default split.
		// @param pluginWindows  The dynamic plugin windows and their requested homes.
		void BuildDefaultLayout(
			ImGuiID dockspace,
			std::span<const char *const> extraTitles,
			bool splitViewports,
			std::span<const PluginDockRequest> pluginWindows
		) {
			ImGui::DockBuilderRemoveNode(dockspace);
			ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
			ImGui::DockBuilderSetNodePos(dockspace, ImGui::GetMainViewport()->WorkPos);
			ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);

			// Studio's arrangement, and it is Studio's for a reason worth
			// stating: the tree and the properties are one conversation - you
			// click a thing on the left and edit it below - so they share an
			// edge. Splitting them across the window makes every edit a
			// diagonal mouse journey.
			ImGuiID centre = dockspace;
			const ImGuiID right =
				ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, 0.24f, nullptr, &centre);
			const ImGuiID bottom =
				ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.28f, nullptr, &centre);

			ImGuiID rightLower = right;
			const ImGuiID rightUpper =
				ImGui::DockBuilderSplitNode(rightLower, ImGuiDir_Up, 0.45f, nullptr, &rightLower);

			if (splitViewports) {
				// **A split, not the same node, when another viewport is open.**
				// Docking both into `centre` makes them tabs, which is one picture
				// somebody has to click between rather than two views at once.
				ImGuiID rightHalf = centre;
				const ImGuiID leftHalf =
					ImGui::DockBuilderSplitNode(rightHalf, ImGuiDir_Left, 0.5f, nullptr, &rightHalf);

				ImGui::DockBuilderDockWindow(VIEWPORT, leftHalf);

				// Everything past the second shares the two halves rather than
				// splitting further: four quarters of a centre pane are four
				// pictures too small to judge anything by. Closed reusable panels
				// are included so reopening one inherits a dock instead of floating.
				for (size_t index = 0; index < extraTitles.size(); index++) {
					ImGui::DockBuilderDockWindow(extraTitles[index], index % 2 == 0 ? rightHalf : leftHalf);
				}
			} else {
				// One open viewport owns the whole centre. Closed reusable panels
				// wait in the same node, so they cost no space and still have a dock
				// when somebody opens one from the View menu.
				ImGui::DockBuilderDockWindow(VIEWPORT, centre);
				for (const char *title : extraTitles) {
					ImGui::DockBuilderDockWindow(title, centre);
				}
			}
			const auto dockNodeFor = [&](PluginDock dock) {
				switch (dock) {
				case PluginDock::Centre:
					return centre;
				case PluginDock::Left:
					return rightUpper;
				case PluginDock::Right:
					return rightLower;
				case PluginDock::Bottom:
					return bottom;
				case PluginDock::Floating:
					return ImGuiID{0};
				}
				return ImGuiID{0};
			};

			// Closed panels still get a home. Otherwise the first time somebody
			// opens one it appears as a loose window unrelated to the dockspace.
			for (const NativePanelDock &panel : NATIVE_PANEL_DOCKS) {
				ImGui::DockBuilderDockWindow(panel.Label, dockNodeFor(panel.Dock));
			}

			// A dockspace version changes every node id. Plugin windows are dynamic,
			// so omitting them here strands their saved old id and makes them float.
			for (const PluginDockRequest &window : pluginWindows) {
				const ImGuiID target = dockNodeFor(window.Dock);
				if (target != 0) {
					ImGui::DockBuilderDockWindow(window.Label.c_str(), target);
				}
			}

			ImGui::DockBuilderFinish(dockspace);
		}
	} // namespace

	std::span<const char *const> SkinnablePanels() {
		return std::span<const char *const>(SKINNABLE.data(), SKINNABLE.size());
	}

	const engine::ui::ThemeColours &Editor::PanelColoursFor(const char *panel) const {
		// **One empty set, handed out to every panel that has none.** The common
		// case by a mile - most panels are never recoloured - and it has to cost
		// a pointer rather than a construction, because this runs once per panel
		// per frame.
		static const engine::ui::ThemeColours NONE;

		if (panel == nullptr) {
			return NONE;
		}

		// `string_view` rather than the pointer, which is what reaches the
		// transparent comparator instead of constructing a key. See
		// `Preferences::PanelColours`.
		const auto found = Prefs.PanelColours.find(std::string_view(panel));
		return found == Prefs.PanelColours.end() ? NONE : found->second;
	}

	bool Editor::TakePanelClose(const char *name) {
		const auto found = std::find(PanelCloses.begin(), PanelCloses.end(), ImHashStr(name));
		if (found == PanelCloses.end()) return false;
		PanelCloses.erase(found);
		return true;
	}

	bool Editor::BeginPanel(const char *name, bool *open, int flags) {
		if (open != nullptr && TakePanelClose(name)) *open = false;
		return ImGui::Begin(name, open, flags);
	}

	void Editor::DrawDockTabMenu() {
		ImGuiContext &g = *GImGui;
		const ImGuiID popup = ImHashStr("##studio-dock-tab-menu");

		// A close asked of a window that did not draw this frame has no one to take it.
		std::erase_if(PanelCloses, [&](ImGuiID id) {
			const ImGuiWindow *window = ImGui::FindWindowByID(id);
			return window == nullptr || window->LastFrameActive != g.FrameCount;
		});

		if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && g.HoveredWindow != nullptr) {
			for (ImGuiWindow *window : g.Windows) {
				const ImGuiDockNode *node = window->DockNode;
				if (!window->DockIsActive || node == nullptr || node->TabBar == nullptr ||
					node->IsHiddenTabBar() || node->IsNoTabBar() || window->LastFrameActive != g.FrameCount ||
					g.HoveredWindow->RootWindowDockTree != window->RootWindowDockTree ||
					!window->DC.DockTabItemRect.Contains(g.IO.MousePos)) {
					continue;
				}
				DockMenuNode = node->ID;
				DockMenuWindow = window->ID;
				ImGui::OpenPopupEx(popup);
				break;
			}
		}

		if (!ImGui::BeginPopupEx(
				popup,
				ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
					ImGuiWindowFlags_NoSavedSettings
			)) {
			return;
		}

		// Tabs in strip order; only those with a close button can be closed.
		std::vector<ImGuiWindow *> tabs;
		size_t clicked = SIZE_MAX;
		if (const ImGuiDockNode *node = ImGui::DockContextFindNodeByID(&g, DockMenuNode);
			node != nullptr && node->TabBar != nullptr) {
			for (const ImGuiTabItem &tab : node->TabBar->Tabs) {
				if (tab.Window == nullptr) continue;
				if (tab.Window->ID == DockMenuWindow) clicked = tabs.size();
				tabs.push_back(tab.Window);
			}
		}
		if (clicked == SIZE_MAX) {
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			return;
		}

		const auto isScript = [this](const ImGuiWindow *window) {
			return std::find(ScriptWindows.begin(), ScriptWindows.end(), window->ID) != ScriptWindows.end();
		};
		const auto closable = [&](size_t from, size_t to, bool scriptsOnly) {
			std::vector<ImGuiID> ids;
			for (size_t index = from; index < to; index++) {
				if (tabs[index]->HasCloseButton && (!scriptsOnly || isScript(tabs[index])))
					ids.push_back(tabs[index]->ID);
			}
			return ids;
		};
		const auto item = [&](const char *label, std::vector<ImGuiID> ids) {
			if (ImGui::MenuItem(label, nullptr, false, !ids.empty())) {
				for (ImGuiID id : ids) {
					if (std::find(PanelCloses.begin(), PanelCloses.end(), id) == PanelCloses.end())
						PanelCloses.push_back(id);
				}
			}
		};
		item("Close All Left Tabs", closable(0, clicked, false));
		item("Close All Right Tabs", closable(clicked + 1, tabs.size(), false));
		item("Close All Tabs", closable(0, tabs.size(), false));
		item("Close All Scripts", closable(0, tabs.size(), true));
		ImGui::EndPopup();
	}

	void Editor::DrawInterface() {
		const bool modalAtFrameStart = ImGui::GetTopMostPopupModal() != nullptr;
		const ImGuiViewport *viewport = ImGui::GetMainViewport();

		// **No `PassthruCentralNode`, and that flag is why the viewport used to
		// be a hole.** It punches a transparent rectangle through the dockspace
		// so the swapchain shows through - but `imgui.cpp`'s `central_node_hole`
		// requires the central node to be *empty*, so docking a panel into it
		// fills the whole dockspace with `ImGuiCol_WindowBg` instead. The world
		// vanished the moment the viewport was docked, which is exactly what it
		// looked like.
		//
		// The world goes into a texture now and the viewport is an ordinary
		// panel showing it, so there is nothing to see through and no hole to
		// punch. See `render::SceneTarget`.
		// **Every bar before the dockspace, and that ordering was the bug.**
		// `DockSpaceOverViewport` fills the viewport's *work area*, and
		// `BeginMainMenuBar` and `BeginViewportSideBar` are what shrink that
		// area. Drawing the toolbar afterwards put it underneath a dockspace
		// covering the same rectangle - the strip was submitted every frame,
		// with working buttons, and could not be seen or clicked.
		//
		// **The status bar had the same bug and kept it a version longer**,
		// because it is a readout rather than a control: an unclickable toolbar
		// is noticed the first time somebody reaches for Play, and an invisible
		// readout is indistinguishable from one nobody looked at. It moved up
		// here with the other two and became a side bar in the same change.
		{
			ENGINE_PROFILE_CAT("bars", engine::core::ProfileCategory::Render);
			{
				ENGINE_PROFILE_CAT("menu bar", engine::core::ProfileCategory::Render);
				DrawMenuBar();
			}
			{
				ENGINE_PROFILE_CAT("toolbar", engine::core::ProfileCategory::Render);
				DrawToolbar();
			}
			{
				ENGINE_PROFILE_CAT("status bar", engine::core::ProfileCategory::Render);
				DrawStatusBar();
			}
		}

		const ImGuiID dockspace = ImGui::GetID(DOCKSPACE);
		const bool hasSavedDockspace = ImGui::DockBuilderGetNode(dockspace) != nullptr;

		// The panels the layout has to place, gathered once for either branch
		// below. `ViewportState::Title` owns the strings; this is a view of
		// them, and it lives no longer than the two calls under it.
		const bool repairLayout = !DockLayoutInitialized;
		bool buildLayout = ResetLayout;
		ResetLayout = false;
		if (!DockLayoutInitialized) {
			DockLayoutInitialized = true;
			if (!hasSavedDockspace) {
				buildLayout = true;
			}
		}
		std::vector<const char *> extraTitles;
		if (buildLayout || repairLayout) {
			extraTitles.reserve(Extras.size());
			for (const ViewportState &view : Extras)
				extraTitles.push_back(view.Title.c_str());
		}

		if (buildLayout) {
			std::vector<PluginDockRequest> pluginWindows;
			for (const PluginPresentation *plugin : Plugins) {
				if (plugin == nullptr || !plugin->Running) {
					continue;
				}
				for (const PluginWidget &widget : plugin->Widgets) {
					if (widget.BuiltinPanel == BuiltinStudioPanel::None) {
						pluginWindows.push_back(
							PluginDockRequest{PluginWidgetLabel(*plugin, widget), widget.Dock}
						);
					}
				}
			}
			// Play clients split their source dock when drawn, so do not split them
			// twice.
			const bool splitViewports =
				std::any_of(Extras.begin(), Extras.end(), [](const ViewportState &view) {
					return view.Open && view.SplitBeside == 0;
				});
			BuildDefaultLayout(dockspace, extraTitles, splitViewports, pluginWindows);
		}

		if (repairLayout && !buildLayout) {
			// Resolve homes before repairing anything so a missing peer cannot bias
			// the remaining panels toward the central fallback.
			std::array<ImGuiID, 5> homes{};
			for (size_t ordinal = 0; ordinal < homes.size(); ordinal++) {
				const auto dock = static_cast<PluginDock>(ordinal);
				std::vector<const char *> peers;
				if (dock == PluginDock::Centre) peers.push_back(VIEWPORT);
				for (const NativePanelDock &panel : NATIVE_PANEL_DOCKS)
					if (panel.Dock == dock) peers.push_back(panel.Label);
				homes[ordinal] = detail::PanelDockHome(dockspace, peers);
			}
			const auto homeFor = [&](PluginDock dock) { return homes[static_cast<size_t>(dock)]; };
			detail::RepairPanelDock(VIEWPORT, homeFor(PluginDock::Centre));
			for (const char *title : extraTitles)
				detail::RepairPanelDock(title, homeFor(PluginDock::Centre));
			for (const NativePanelDock &panel : NATIVE_PANEL_DOCKS)
				detail::RepairPanelDock(panel.Label, homeFor(panel.Dock));
			for (const PluginPresentation *plugin : Plugins) {
				if (plugin == nullptr || !plugin->Running) continue;
				for (const PluginWidget &widget : plugin->Widgets)
					if (widget.BuiltinPanel == BuiltinStudioPanel::None &&
						widget.Dock != PluginDock::Floating)
						detail::RepairPanelDock(
							PluginWidgetLabel(*plugin, widget).c_str(), homeFor(widget.Dock)
						);
			}
		}

		// Build and repair before submission, so the host sizes the final tree
		// against its current work area on the very first frame too.
		{
			ENGINE_PROFILE_CAT("dockspace", engine::core::ProfileCategory::Render);
			detail::SubmitStudioDockSpace(dockspace, viewport);
		}

		// Reset before any panel draws: the claim is a within-frame fact, not
		// state that carries. See `ViewportClaimed`.
		ViewportClaimed = false;

		// Draw lists and rectangles belong to this frame. The rendered camera
		// belongs to the retained texture and must survive until its next render.
		for (OverlaySlot &slot : Overlays) {
			slot.ClearFrame();
		}

		// **One span per panel, so the interface bar has something under it.**
		// Without these the whole build is a single wide block and the only
		// question it can answer is "is the interface slow" - which is the one
		// question you already know the answer to by the time you have opened
		// the graph. A closed panel returns immediately and costs a span of
		// almost nothing, which is the correct reading rather than an absence.
		// The `+` on a tab strip is added by whichever panel draws first in each
		// node - see `DrawViewport` - so the record of which nodes have one is a
		// within-frame fact, like `ViewportClaimed` above it.
		TabbedNodes.clear();

		{
			ENGINE_PROFILE_CAT("viewports", engine::core::ProfileCategory::Render);

			// **Every extra panel skins as `VIEWPORT2`, whatever it is called.**
			// The settings page offers a colour per entry in `SkinnablePanels`,
			// and one entry per viewport would be a list that grows as panels
			// are added - so "the main viewport" and "an extra viewport" are the
			// two things somebody can colour, which is the distinction that was
			// there when there were exactly two.
			for (size_t index = 0; index < 1 + Extras.size(); index++) {
				Skinned(index == 0 ? VIEWPORT : VIEWPORT2, [&] { DrawViewport(index); });
			}
		}

		// **After every viewport, never inside one.** See the note in
		// `DrawViewport` for why asking per panel could not work.
		ResolveFocusedViewport();

		// The `+` somebody pressed on a tab strip, applied out here for the
		// reason the button records rather than acts.
		if (PendingViewport > 0) {
			const size_t from = PendingViewport - 1;
			PendingViewport = 0;

			const size_t made = AddViewportBeside(from);
			if (ViewportState *view = ExtraAt(made); view != nullptr) {
				view->DockInto = PendingViewportDock;
			}
			PendingViewportDock = 0;
		}

		{
			ENGINE_PROFILE_CAT("worlds", engine::core::ProfileCategory::Render);
			Skinned(WORLDS, [&] { DrawWorlds(); });
			Skinned(INSTANCES, [&] { DrawLiveInstances(); });
		}
		{
			ENGINE_PROFILE_CAT("ui authoring", engine::core::ProfileCategory::Render);
			Skinned(UI_AUTHORING, [&] { DrawUiAuthoring(); });
		}
		{
			ENGINE_PROFILE_CAT("output", engine::core::ProfileCategory::Render);
			Skinned(OUTPUT, [&] { DrawOutput(); });
			Skinned("Command Bar", [&] { DrawCommandBar(); });
		}
		{
			ENGINE_PROFILE_CAT("settings", engine::core::ProfileCategory::Render);
			Skinned(SETTINGS, [&] { DrawSettings(); });
		}
		{
			ENGINE_PROFILE_CAT("statistics", engine::core::ProfileCategory::Render);
			Skinned(STATISTICS, [&] { DrawStatistics(); });
		}
		// **The panel that reports the frame, inside the frame it reports.** It
		// draws a row per span and a bar per span, so it scales with exactly the
		// thing it is used to measure - and it was the largest of the panels with
		// no span of its own, which made it the one thing the graph could not
		// account for while being read.
		{
			ENGINE_PROFILE_CAT("frame graph", engine::core::ProfileCategory::Render);
			Skinned(FRAMEGRAPH, [&] { DrawFrameGraph(); });
			Skinned(GPU_FRAMEGRAPH, [&] { DrawGpuFrameGraph(); });
		}

		// Beside it, and the same argument: a panel that walks the tag tree and
		// draws a row per tag scales with what it is measuring.
		{
			ENGINE_PROFILE_CAT("heap panel", engine::core::ProfileCategory::Render);
			Skinned(HEAP, [&] { DrawHeap(); });
			Skinned(GPU_HEAP, [&] { DrawGpuHeap(); });
		}

		// v0.10's panels. Each returns immediately when closed, which is what
		// makes a long list of them cost nothing to leave wired in.
		//
		// One span over the group rather than six. A closed panel is an early
		// return, and six spans of almost nothing crowd the graph without ever
		// distinguishing themselves; if this bar is ever wide, splitting it is
		// the next step rather than the current one.
		{
			ENGINE_PROFILE_CAT("tools", engine::core::ProfileCategory::Render);
			Skinned("History", [&] { DrawHistory(); });
			Skinned("Assets", [&] { DrawAssets(); });
			Skinned("Asset Profiler", [&] { DrawAssetProfiler(); });
			Skinned("Physics Profiler", [&] { DrawPhysicsSolver(); });
			Skinned("DataStores", [&] { DrawDataStores(); });
			Skinned("CDN", [&] { DrawCdn(); });
			Skinned(ROJO_SYNC, [&] { DrawRojoSync(); });
			Skinned("Render Pipeline", [&] { DrawRenderPipeline(); });
			Skinned("Image Composer", [&] { DrawImageComposer(); });
			Skinned("Procedural Generation", [&] { DrawProceduralGeneration(); });
			Skinned("Material Preview", [&] { DrawMaterialPreview(); });
			Skinned("Pipeline Profile", [&] { DrawPipelineProfile(); });
			Skinned("Asset Pipeline", [&] { DrawAssetPipeline(); });
			Skinned("Network", [&] { DrawNetwork(); });
			Skinned("Team Create", [&] { DrawTeamCreate(); });
			Skinned("Team Chat", [&] { DrawTeamChat(); });
			Skinned("Control (MCP)", [&] { DrawControl(); });
			Skinned("Plugins", [&] { DrawPlugins(); });
			Skinned(TOOLBAR_EDITOR, [&] { DrawToolbarEditor(); });
			Skinned(DOCK_WIDGET_EDITOR, [&] { DrawDockWidgetEditor(); });

			// Default Studio contributes native panels through this same plugin
			// path. Installed widgets retain their per-widget script colours.
			DrawPluginWidgets();
			DrawPluginMenuPopups();

			// **Drawn here when no running plugin hosts them**, which is what a
			// disabled Default Studio leaves. The View and File menus still
			// toggle these, and a toggle that opened nothing would be a dead
			// row with no reason given.
			const auto hosted = [this](BuiltinStudioPanel panel) {
				for (const PluginPresentation *plugin : Plugins) {
					if (plugin == nullptr || !plugin->Running) {
						continue;
					}
					for (const PluginWidget &widget : plugin->Widgets) {
						if (widget.BuiltinPanel == panel) {
							return true;
						}
					}
				}
				return false;
			};
			if (!hosted(BuiltinStudioPanel::Explorer)) {
				Skinned("Explorer", [&] { DrawExplorer(); });
			}
			if (!hosted(BuiltinStudioPanel::Properties)) {
				Skinned("Properties", [&] { DrawProperties(); });
			}
			if (!hosted(BuiltinStudioPanel::ComponentInspector)) {
				Skinned("Components", [&] { DrawComponents(); });
			}
			if (!hosted(BuiltinStudioPanel::DatasetEditor)) {
				Skinned("Dataset Editor", [&] { DrawDatasets(); });
			}
			if (!hosted(BuiltinStudioPanel::RobloxImport)) {
				Skinned("Roblox Import", [&] { DrawRobloxImport(); });
			}
			// Script documents are independent windows rather than one registered
			// panel, so they draw outside the plugin panel registry.
			Skinned("Scripts", [&] { DrawScripts(); });

			Skinned("Bus", [&] { DrawBus(); });
			Skinned("Script Profiler", [&] { DrawScriptProfile(); });
			Skinned("Scripting", [&] { DrawScripting(); });
			Skinned("Changes", [&] { DrawDiff(); });
			Skinned("Debugger", [&] { DrawDebugger(); });
			Skinned("Call Stack", [&] { DrawCallStack(); });
			Skinned("Breakpoints", [&] { DrawBreakpointsWatch(); });
		}

		// After every panel, so each tab rect and script window is current.
		DrawDockTabMenu();

		// **After every panel, because any of them may be the one under the
		// cursor.** `EndHoverPreview` settles the delay for the whole frame and
		// `DrawHoverPreview` puts the panel on top of everything - which is why
		// neither belongs inside a list's own loop.
		EndHoverPreview(static_cast<double>(ImGui::GetIO().DeltaTime));

		// **Before the hover panel, so hover wins.** This asks for a picture
		// of whichever rendered row still has none; `DrawHoverPreview`
		// overwrites the request with the row under the cursor, which is the
		// one somebody is actually looking at.
		PumpRenderedPreviews();
		DrawHoverPreview();

		{
			ENGINE_PROFILE_CAT("dialogs", engine::core::ProfileCategory::Render);
			DrawDialogs();
			DrawPalette();
			DrawClientSettings();
		}

		// A later panel can take focus while it draws, such as a newly opened
		// script tab. Resolve again before the camera and shortcuts consume it.
		ResolveFocusedViewport();
		RouteViewportGuiKeyboard();

		{
			ENGINE_PROFILE_CAT("camera", engine::core::ProfileCategory::Render);
			if (ShowClientSettings) {
				ReleaseViewportInput();
			} else {
				DriveCamera();
			}
			// The frame's ordered key presses have been copied into the played
			// world; drop them so the next frame starts empty.
			PlayedInput->Translator.ConsumePresentation();
		}

		// **Immediately after the camera moves and before the frame ends.** See
		// `Editor::OverlaySlot`: this is what makes the grid sit still on the
		// ground instead of swimming across it.
		{
			ENGINE_PROFILE_CAT("overlays", engine::core::ProfileCategory::Render);
			DrawViewportOverlays();
		}

		{
			ENGINE_PROFILE_CAT("shortcuts", engine::core::ProfileCategory::Render);
			FinishKeybindCapture(modalAtFrameStart);
			DrawShortcuts(modalAtFrameStart);
		}

		// **Once, here, after every panel and whether or not any of them
		// drew.** Panels are closable and every one of them returns early when
		// closed, so an action queued from a menu in one panel and applied at
		// the end of another is an action that silently does nothing the moment
		// somebody closes the wrong window.
		{
			ENGINE_PROFILE_CAT("actions", engine::core::ProfileCategory::Render);
			ApplyPendingActions();
			FollowScriptSources();
			// Every tab, not just the one in front, so a file saved in the
			// external editor reaches a hidden tab too.
			for (OpenScript &tab : Scripts)
				RefreshExternalScript(tab);
			TrackScenePanels();
		}
	}

	void Editor::FocusSelection(Vector3 &position, float yaw, float pitch) {
		if (Selection.empty() || !SelectionWorld.IsValid()) {
			return;
		}

		// The selection's centre and how far it reaches, from the transforms
		// themselves. Bounds would be better and `scene::Bounds` is on
		// `BasePart` rather than on `Instance` - so a folder of parts would
		// frame from nothing, and a position is the fact every instance has.
		Vector3 centre;
		size_t counted = 0;

		const std::vector<Entity> selected = Selection;
		Universe->Enter(SelectionWorld, [&](Store &store) {
			for (const Entity instance : selected) {
				if (!store.Alive(instance)) {
					continue;
				}
				if (const auto *transform = store.Get<engine::scene::Transform>(instance)) {
					centre = centre + transform->Frame.Position;
					counted++;
				}
			}
		});

		if (counted == 0) {
			// Selected, but nothing in it has a place in the world - a script,
			// a service. Silent rather than a message: F over a folder is a
			// keypress somebody makes by accident.
			return;
		}

		centre = centre * (1.0f / static_cast<float>(counted));

		// Backed off along the way the camera is already pointing. The distance
		// is a constant rather than a function of the selection's size for the
		// same reason the centre is a mean of positions: without bounds there
		// is nothing to measure, and a fixed step is honest about that.
		const CFrame rotation = CFrame::Angles(pitch, yaw, 0.0f);
		position = centre - rotation.LookVector() * 18.0f;
	}

	void Editor::DriveCamera() {
		// **Selection owns a viewport's input.** Pointer movement may continue a
		// drag that started in the selected panel, but hovering another panel must
		// never redirect keyboard, controller, mouse or wheel input into it.
		constexpr size_t NONE = ~size_t{0};
		size_t target = NONE;
		if (FocusedIsViewport) {
			ViewportState *focused = ExtraAt(FocusedViewport);
			if (focused == nullptr || focused->Open) {
				target = FocusedViewport;
			}
		}

		// **A viewport showing a client with a body in it is played, not
		// flown.** Both readings of WASD are legitimate and only one can have
		// the frame; the presence of a character settles it, which is
		// discoverable without a menu - you press Play, you walk. A client view
		// that has not received its character yet still flies, so the panel is
		// usable in the gap.
		//
		// The free camera is skipped entirely rather than driven as well: two
		// things moving on one key is the state where neither works.
		//
		// Every client world is visited once per frame. Worlds outside an open
		// viewport are released below, so a held key cannot outlive closing its
		// panel or moving focus elsewhere.
		const WorldId driven = target == NONE ? WorldId{} : ViewportWorld(target);

		size_t played = NONE;
		for (size_t index = 0; index <= Extras.size(); index++) {
			const ViewportState *panel = ExtraAt(index);
			if (panel == nullptr ? !ShowViewport : !panel->Open) {
				continue;
			}

			// **Two panels showing one world is one world, and the one being
			// driven wins.** A second view of the same client - which the `+` on
			// a tab strip makes in one click, and which the main panel becomes
			// for free whenever the active scene *is* a client - would otherwise
			// arrive here as "not the target" and clear the very keys the target
			// had just been given. `scene::InputState` is per world and not per
			// panel; releasing it has to be a statement about the world.
			const WorldId world = ViewportWorld(index);
			const bool mine = index == target;
			if (!mine && world == driven) {
				continue;
			}
			bool alreadyOpen = false;
			for (size_t earlier = 0; earlier < index; earlier++) {
				const ViewportState *previous = ExtraAt(earlier);
				if ((previous == nullptr ? ShowViewport : previous->Open) &&
					ViewportWorld(earlier) == world) {
					alreadyOpen = true;
					break;
				}
			}
			if (!mine && alreadyOpen) {
				continue;
			}
			const bool pointer =
				panel != nullptr ? panel->Hovered || panel->Panning : ViewportHovered || ViewportPanning;

			EmulateTouch(index, mine && (pointer || (panel != nullptr ? panel->Active : ViewportActive)));
			if (DrivePlayer(
					world,
					mine && pointer,
					mine && (panel != nullptr ? panel->Active : ViewportActive),
					mine,
					&PanelPreview(index).Device
				)) {
				played = index;
			}
		}

		// A client can outlive the panel that was showing it. Closed viewports do
		// not enter the loop above, but their worlds still need a release so a
		// held key or controller button cannot survive closing the panel.
		const auto hasOpenViewport = [&](WorldId world) {
			for (size_t index = 0; index <= Extras.size(); index++) {
				const ViewportState *panel = ExtraAt(index);
				if ((panel == nullptr ? ShowViewport : panel->Open) && ViewportWorld(index) == world) {
					return true;
				}
			}
			return false;
		};
		for (WorldRun &run : Runs) {
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link != nullptr && !hasOpenViewport(link->ReplicaWorld())) {
					(void)DrivePlayer(link->ReplicaWorld(), false, false, false);
				}
			}
		}

		if (target == NONE) {
			return;
		}

		// `ExtraAt` returns null for index 0, which is the main viewport's own
		// fields - the one place the extras array does not hold the state.
		ViewportState *view = ExtraAt(target);
		const bool focused = FocusedIsViewport && FocusedViewport == target;

		if (played == target) {
			return;
		}

		if (view == nullptr) {
			DriveCameraFor(
				CameraFrame,
				CameraYaw,
				CameraPitch,
				CameraSpeed,
				FollowCamera,
				ViewportHovered,
				ViewportActive,
				ViewportPanning,
				focused
			);
			return;
		}

		DriveCameraFor(
			view->Frame,
			view->Yaw,
			view->Pitch,
			view->Speed,
			view->Follow,
			view->Hovered,
			view->Active,
			view->Panning,
			focused
		);
	}

	void Editor::DriveCameraFor(
		CFrame &frame,
		float &yaw,
		float &pitch,
		float &speed,
		Entity &follow,
		bool hovered,
		bool active,
		bool &panning,
		bool focused
	) {
		ImGuiIO &io = ImGui::GetIO();

		// **Right button held, and only over the viewport panel.** A camera that
		// moved on a left click would fight every selection, and one that moved
		// whenever the mouse was not over a panel would spin the view while
		// somebody dragged a splitter.
		//
		// `ViewportActive` rather than `ViewportHovered` is what keeps a look
		// going once it has started: a drag that leaves the panel is still that
		// drag, and a camera that stopped at the edge of the rectangle would be
		// unusable at exactly the moment somebody is turning quickly.
		// **`hovered` alone, not `hovered && !io.WantCaptureMouse`.** The
		// viewport is an imgui window, so hovering it sets `WantCaptureMouse` -
		// the second half was therefore false exactly when the first was true,
		// and the two together could never be satisfied. `IsItemHovered`
		// already refuses when a popup or another window is over the panel,
		// which is the case that test was reaching for.
		const bool looking = (active || hovered) && ImGui::IsMouseDown(ImGuiMouseButton_Right);

		// **Flying detaches from a followed camera.** Otherwise a right-drag
		// would turn a camera nobody asked it to turn - or worse, appear to do
		// nothing because the scene's camera keeps overriding the eye every
		// frame. Discoverable without a menu: you fly, you are flying.
		if (looking && follow != engine::ecs::NULL_ENTITY) {
			follow = engine::ecs::NULL_ENTITY;
			Say("back to the editor camera");
		}

		if (looking && !DirectionLocked) {
			const float sensitivity = 0.0035f;
			yaw -= io.MouseDelta.x * sensitivity;
			pitch -= io.MouseDelta.y * sensitivity;

			// Clamped short of straight up and straight down. At exactly
			// vertical the yaw axis and the view direction are parallel and the
			// frame flips, which reads as the camera snapping.
			constexpr float LIMIT = 1.5533f;
			pitch = std::clamp(pitch, -LIMIT, LIMIT);
		}

		// The scroll wheel changes how fast, not how far. A wheel that dollied
		// the camera would make the speed control something you cannot find.
		if (looking && io.MouseWheel != 0.0f) {
			speed = std::clamp(speed * (io.MouseWheel > 0.0f ? 1.25f : 0.8f), 1.0f, 4096.0f);
		}

		const CFrame rotation = CFrame::Angles(pitch, yaw, 0.0f);
		const Vector3 forward = rotation.LookVector();
		const Vector3 right = rotation.RightVector();

		Vector3 position = frame.Position;
		float forwardInput = 0.0f;
		float rightInput = 0.0f;
		float upInput = 0.0f;

		// **WASD without holding a mouse button, which is what an author
		// expects.** Flying used to require the right button down - the
		// aim-while-you-move arrangement Unreal and Roblox use - so tapping W
		// over the picture did nothing at all and read as a broken camera.
		// Turning still needs the right button, because a viewport that swung
		// whenever the pointer crossed it would be unusable; only the
		// translation is freed here.
		//
		// **`WantTextInput`, not `WantCaptureKeyboard` - and that swap is the
		// bug, not a tidy-up.** The claim above it was that imgui raises
		// `WantCaptureKeyboard` "while any text field has focus". It does not.
		// `imgui.cpp` raises it while *navigation* is active:
		//
		//     else if (io.NavActive && (ConfigFlags & NavEnableKeyboard) &&
		//              io.ConfigNavCaptureKeyboard)
		//         io.WantCaptureKeyboard = true;
		//
		// `ui::Interface` sets `NavEnableKeyboard` and `ConfigNavCaptureKeyboard`
		// defaults to true, so **clicking a viewport to focus it set the very
		// flag that switched its camera off**. WASD worked until you clicked on
		// the picture, which is the first thing anybody does.
		//
		// **This is the keyboard twin of the bug fixed twelve lines above**, and
		// it survived that fix: `hovered && !io.WantCaptureMouse` could never be
		// satisfied because hovering an imgui window is what raises
		// `WantCaptureMouse`. Same mistake, same file, other device - a
		// "does imgui want this" flag used to answer "is a widget eating this".
		//
		// `WantTextInput` protects ImGui fields. Game and plugin TextBoxes
		// record their own ownership while drawing, before the camera runs.
		const bool keyboardAvailable = !io.WantTextInput && GuiTextInputFrame != ImGui::GetFrameCount();
		const bool driving = (active || hovered || focused) && keyboardAvailable;

		if (driving) {
			if (ImGui::IsKeyDown(ImGuiKey_W)) {
				forwardInput += 1.0f;
			}
			if (ImGui::IsKeyDown(ImGuiKey_S)) {
				forwardInput -= 1.0f;
			}
			if (ImGui::IsKeyDown(ImGuiKey_D)) {
				rightInput += 1.0f;
			}
			if (ImGui::IsKeyDown(ImGuiKey_A)) {
				rightInput -= 1.0f;
			}
			if (ImGui::IsKeyDown(ImGuiKey_E)) {
				upInput += 1.0f;
			}
			if (ImGui::IsKeyDown(ImGuiKey_Q)) {
				upInput -= 1.0f;
			}
		}
		const Vector3 move = CameraRelativeMovement(rotation, forwardInput, rightInput, upInput);

		// --- pan, dolly and focus -------------------------------------------
		//
		// **The three ways of getting somewhere that are not flying.** The
		// right-drag flythrough above is how you *look*; it is a poor way to
		// approach a specific part, which is what an editor is mostly for.
		// These are Studio's, and they work whether or not the right button is
		// down.

		const bool overViewport = hovered || active;
		const bool orbiting =
			OrbitCamera && ShowCursor && overViewport && ImGui::IsMouseDown(ImGuiMouseButton_Middle);
		if (orbiting) {
			const float sensitivity = 0.0035f;
			yaw -= io.MouseDelta.x * sensitivity;
			pitch -= io.MouseDelta.y * sensitivity;
			constexpr float LIMIT = 1.5533f;
			pitch = std::clamp(pitch, -LIMIT, LIMIT);
			const CFrame orbitRotation = CFrame::Angles(pitch, yaw, 0.0f);
			const float distance = std::max((position - CursorPosition).Magnitude(), 1.0f);
			position = CursorPosition - orbitRotation.LookVector() * distance;
		}

		// Middle-drag slides the camera across its own plane, so the thing
		// under the pointer stays roughly under the pointer.
		if (!orbiting && (overViewport || panning) && ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
			panning = true;

			// Scaled by distance-independent speed rather than by depth: there
			// is no picked point to measure against, and a pan that changed
			// pace with whatever happened to be in front of it is worse than
			// one that is merely constant.
			const float pace = speed * 0.0016f;
			position = position - right * (io.MouseDelta.x * pace);
			position = position + rotation.UpVector() * (io.MouseDelta.y * pace);
		} else if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
			panning = false;
		}

		// **The wheel dollies when not looking and changes speed when it is.**
		// Both are what somebody means by the wheel at those two moments, and
		// the `looking` branch above already claimed the second - so this is
		// the other half rather than a conflict.
		if (overViewport && !looking && io.MouseWheel != 0.0f) {
			position = position + forward * (io.MouseWheel * speed * 0.12f);
		}

		// F frames the selection, which is the one navigation command that
		// needs no aim at all - so it follows the keyboard rather than the
		// pointer, and respects the same text input ownership as `driving`.
		// It had the identical `WantCaptureKeyboard` guard and was dead in
		// exactly the same circumstances.
		if ((overViewport || focused) && keyboardAvailable && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
			FocusSelection(position, yaw, pitch);
		}

		const float length = std::sqrt(move.X * move.X + move.Y * move.Y + move.Z * move.Z);
		if (length > 0.0001f) {
			// **Wall time, and this is the one place in the program where that
			// is right.** An editor camera is not simulation: it must move at
			// the same rate whether or not the game is running, and tying it to
			// a fixed tick would freeze it in Edit mode where nothing ticks at
			// all.
			const float step = speed * io.DeltaTime / length;
			position = position + move * step;
		}

		frame = CFrame(position, rotation.Rotation());
	}

	void Editor::DrawViewport(size_t index) {
		ViewportState *extra = ExtraAt(index);
		const bool second = extra != nullptr;
		ViewportCameraPose cameraPose{
			second ? extra->Frame : CameraFrame,
			second ? extra->Yaw : CameraYaw,
			second ? extra->Pitch : CameraPitch,
		};
		ViewportCameraMemory &cameraMemory = second ? extra->CameraMemory : CameraMemory;
		cameraMemory.Use(ViewportWorld(index), cameraPose);
		if (second) {
			extra->Frame = cameraPose.Frame;
			extra->Yaw = cameraPose.Yaw;
			extra->Pitch = cameraPose.Pitch;
		} else {
			CameraFrame = cameraPose.Frame;
			CameraYaw = cameraPose.Yaw;
			CameraPitch = cameraPose.Pitch;
		}

		bool *open = second ? &extra->Open : &ShowViewport;
		engine::render::SceneTarget &target = second ? extra->Target : WorldTarget;

		if (!*open) {
			// Nothing asks for a texture, so the renderer releases the one it
			// had. A closed panel should not go on costing its pixels.
			target = engine::render::SceneTarget{};

			// **And the empty half of the split goes with it.** imgui deletes a
			// dock node whose windows have gone, but the guard it uses is
			// `window->DockId != node->ID` - and when a docked window stops
			// being submitted imgui stores that same node id on the window as
			// `save_dock_id`, so the two match and the auto-delete declines.
			// The leaf survives with nothing in it and keeps its half of the
			// split, which is the hole a closed side-by-side leaves.
			//
			// Undocking the window is what lets `DockContextRemoveNode` fold the
			// sibling up into the parent. The node it was in is remembered in
			// `DockInto` first, so reopening this panel lands back beside the
			// one it used to share a split with rather than floating.
			//
			// Once, on the frame it closes: `DockBuilderDockWindow` every frame
			// would fight a person trying to drag the closed panel's tab back in
			// from the layout.
			if (extra != nullptr && !extra->Undocked) {
				if (const ImGuiWindow *window = ImGui::FindWindowByName(ViewportIdentity(index));
					window != nullptr && window->DockId != 0) {
					extra->DockInto = window->DockId;
					ImGui::DockBuilderDockWindow(ViewportIdentity(index), 0);
				}
				extra->Undocked = true;
			}
			return;
		}

		// The visible world name may change; the ### suffix keeps the saved
		// window identity stable. Closed panels need neither label string.
		const std::string label = ViewportLabel(index);
		const char *title = label.c_str();

		// Reopened, so the next close undocks again.
		if (extra != nullptr) {
			extra->Undocked = false;
		}

		// A Play client owns one split. New source panels need a completed frame
		// before their dock sizes reflect the host's available space.
		if (extra != nullptr && extra->SplitBeside != 0) {
			const size_t sourceIndex = extra->SplitBeside - 1;
			if (const ImGuiWindow *source = ImGui::FindWindowByName(ViewportIdentity(sourceIndex));
				source != nullptr && source->WasActive && source->DockId != 0) {
				const ImGuiID clientDock =
					ImGui::DockBuilderSplitNode(source->DockId, ImGuiDir_Right, 0.5f, nullptr, nullptr);
				ImGui::SetNextWindowDockID(clientDock, ImGuiCond_Always);
				extra->SplitBeside = 0;
			}
		}

		// A panel opened from another's tab strip joins that strip, once. See
		// `ViewportState::DockInto`.
		if (extra != nullptr && extra->DockInto != 0) {
			ImGui::SetNextWindowDockID(extra->DockInto, ImGuiCond_Always);
			extra->DockInto = 0;
		}

		bool shown = false;
		{
			ENGINE_PROFILE_CAT("viewport window and tabs", engine::core::ProfileCategory::Render);
			// No padding, so the image is the panel rather than a picture inside it.
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
			shown =
				BeginPanel(title, open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
			ImGui::PopStyleVar();

			// **A `+` at the end of the tabs this panel is docked in.** Another view
			// of what you are looking at is the commonest thing to want and was two
			// clicks through a menu; here it is one, in the place a browser has put
			// it for twenty years.
			//
			// `DockNodeBeginAmendTabBar` is imgui's own supported way to put an item
			// on a dock node's tab bar - the alternative is a strip of our own above
			// the image, which would sit *under* the tabs and read as belonging to
			// the wrong thing.
			//
			// **Once per node per frame.** Every viewport sharing a node would
			// otherwise each add one, and the strip would grow a `+` per tab.
			if (shown) {
				if (ImGuiDockNode *node = ImGui::GetWindowDockNode(); node != nullptr) {
					const bool first =
						std::find(TabbedNodes.begin(), TabbedNodes.end(), node->ID) == TabbedNodes.end();

					if (first && ImGui::DockNodeBeginAmendTabBar(node)) {
						TabbedNodes.push_back(node->ID);

						if (ImGui::TabItemButton(
								"+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip
							)) {
							// **Recorded, not done here.** This is inside an amended
							// tab bar and inside this panel's `Begin`; opening a
							// window from in here would nest one window inside
							// another. `ApplyPendingActions`' rule, applied to
							// imgui's stack rather than to the store's.
							PendingViewport = index + 1;
							PendingViewportDock = node->ID;
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Another view of this scene");
						}

						ImGui::DockNodeEndAmendTabBar();
					}
				}
			}
		}

		if (!shown) {
			// Collapsed or behind another tab. The target is dropped rather than
			// left at its last size - rendering a texture nobody shows is a
			// frame's work thrown away every frame.
			target = engine::render::SceneTarget{};
			ImGui::End();
			return;
		}

		// **What the toolbar reports on, claimed here rather than from a click
		// on the image.** Focus is true for the panel a person is working in
		// whether they got there by clicking the picture, the tab or the title
		// bar - a click on the image alone would leave the transport describing
		// a panel nobody is in, which is the whole failure this is fixing. See
		// `FocusedViewport`.
		//
		// **`ChildWindows` and emphatically not `RootAndChildWindows`.** A
		// docked window's *root* is the dockspace host, which every docked
		// panel shares - so the root-walking flag is true for all four
		// viewports at once and the last one drawn wins. It was written that
		// way first and the toolbar reported "Viewport 2" no matter which panel
		// was clicked. This flag stays inside the panel and its own children.
		// **Focus is not decided here, and two attempts to decide it here is why
		// it is not.** Every panel asking "am I focused?" as it draws is a race:
		// `SetWindowFocus` applies at the *end* of a frame, so a click on
		// Viewport 1 leaves Viewport 2 still reporting focus when it draws
		// moments later, and whichever panel drew last won. Guarding the query
		// with a click flag just moved which panel got stuck.
		//
		// `ResolveFocusedViewport` settles it once, after every panel has
		// drawn, from the single window imgui actually considers focused. The
		// only thing claimed here is the click, below - because a click has to
		// take effect on the frame it happened rather than the frame after.

		// **The size in pixels, which is not the size in imgui's points.** The
		// texture is real pixels and a high-DPI display makes those different
		// numbers - a target sized in points on a 2x display is a quarter-scale
		// image stretched back up, which reads as a blurry renderer.
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 size = ImGui::GetContentRegionAvail();

		// Pixel density is scalar because display pixels are square. The imgui
		// backend derives X and Y independently from two window-size queries;
		// during a compositor resize those queries can briefly describe different
		// window generations. Feeding that mismatched pair into the camera target
		// changes its aspect while the panel's aspect has not changed, stretching
		// both the world and game UI along one axis.
		const float reportedDensity = Window != nullptr ? SDL_GetWindowPixelDensity(Window) : 1.0f;
		const float density = reportedDensity > 0.0f ? reportedDensity : 1.0f;

		// **Rounded rather than truncated.** The image is drawn at the panel's
		// float size and the target is an integer count of pixels, so truncating
		// throws away up to a pixel on each axis independently - which is a
		// slightly different aspect in the camera than in the rectangle the
		// picture lands in, and therefore a slight stretch and a gizmo that does
		// not sit on the thing it is drawn for. Rounding halves that error and
		// costs nothing.
		target.Width = static_cast<uint32_t>(std::lround(std::max(size.x, 1.0f) * density));
		target.Height = static_cast<uint32_t>(std::lround(std::max(size.y, 1.0f) * density));

		// An emulated device asks for its own shape: its aspect at this panel's
		// density, or its physical pixels. The picture is then fitted inside the
		// panel like any other, which is what letterboxes a phone.
		DeviceEmulation &panelDevice = PanelPreview(index).Device;
		if (panelDevice.Active()) {
			const EmulatedDisplay display = ResolveEmulatedDisplay(
				panelDevice, static_cast<float>(target.Width), static_cast<float>(target.Height)
			);
			target.Width = display.PixelWidth;
			target.Height = display.PixelHeight;
		}
		// A stereo headset's right eye is a second target the same size, drawn in
		// the same submission as the left; a panel without one releases it.
		const bool stereo = panelDevice.StereoActive();
		panelDevice.RightEye = stereo ? target : engine::render::SceneTarget{};

		// **The texture the renderer holds now, and it is usually this frame's
		// picture rather than the last one's.** imgui records its draw lists
		// before the renderer runs, so what is bound here is whatever texture
		// exists at this moment - but the world pass and the interface pass go
		// into the same command buffer with the world first, so a texture that
		// keeps its identity across the frame is written before it is sampled.
		// Targets are allocated in blocks precisely so that identity survives a
		// resize; see `render::SceneExtent`.
		//
		// **Sampled to its extent rather than whole.** The texture is rounded up
		// to a block and the world fills the corner, so drawing all of it would
		// show the unwritten border down two edges.
		const engine::render::SceneExtent extent = engine::render::SceneTextureExtent(Renderer, index);
		void *texture = Renderer.SceneTexture(index);
		if (ViewportResults.size() <= index) {
			ViewportResults.resize(index + 1);
		}
		// The completed retained frame is intentionally older than the result of
		// the redraw Studio just submitted. Keep the live scene tally beside its
		// viewport rather than rolling it back while that image waits on its fence.
		const uint64_t triangles = ViewportResults[index].Triangles;
		ViewportResults[index] = Renderer.SceneFrameResult(index);
		ViewportResults[index].Triangles = triangles;
		ViewportImageRect imageRect{glm::vec2(0.0f), glm::vec2(size.x, size.y)};
		if (texture != nullptr && extent.DrawnWidth > 0 && extent.DrawnHeight > 0) {
			ENGINE_PROFILE_CAT("viewport retained image", engine::core::ProfileCategory::Render);
			// Keep the last complete frame visible while the new target is being
			// allocated. It is fitted uniformly inside the panel, so a resize can
			// letterbox for one frame but cannot stretch either the world or its UI.
			//
			// A stereo headset shows its eyes side by side, each fitted into its
			// half: the left eye is this panel's own picture and what the
			// interface, picking and guides use; the right is the second target.
			const glm::vec2 eyePanel{stereo ? size.x * 0.5f : size.x, size.y};
			imageRect = FitViewportImage(eyePanel, extent.DrawnWidth, extent.DrawnHeight);
			const ImVec2 minimum{origin.x + imageRect.Min.x, origin.y + imageRect.Min.y};
			const ImVec2 maximum{minimum.x + imageRect.Size.x, minimum.y + imageRect.Size.y};
			ImGui::GetWindowDrawList()->AddImage(
				reinterpret_cast<ImTextureID>(texture),
				minimum,
				maximum,
				ImVec2(0.0f, 0.0f),
				ImVec2(extent.U, extent.V)
			);
			if (stereo) {
				const size_t rightSlot = RightEyeSlot(index);
				const engine::render::SceneExtent rightExtent =
					engine::render::SceneTextureExtent(Renderer, rightSlot);
				void *rightTexture = Renderer.SceneTexture(rightSlot);
				if (rightTexture != nullptr && rightExtent.DrawnWidth > 0 && rightExtent.DrawnHeight > 0) {
					const ViewportImageRect right =
						FitViewportImage(eyePanel, rightExtent.DrawnWidth, rightExtent.DrawnHeight);
					const ImVec2 rightMinimum{origin.x + eyePanel.x + right.Min.x, origin.y + right.Min.y};
					ImGui::GetWindowDrawList()->AddImage(
						reinterpret_cast<ImTextureID>(rightTexture),
						rightMinimum,
						ImVec2(rightMinimum.x + right.Size.x, rightMinimum.y + right.Size.y),
						ImVec2(0.0f, 0.0f),
						ImVec2(rightExtent.U, rightExtent.V)
					);
				}
			}
			ImGui::Dummy(size);
			DrawDeviceGuides(
				index, glm::vec2{minimum.x, minimum.y}, glm::vec2{imageRect.Size.x, imageRect.Size.y}
			);
		} else {
			// Only the first frame has no complete image to retain.
			ImGui::Dummy(size);
		}

		// Panel chrome over the image, never in the scene texture the
		// screenshot reads, so a visible toast is not in the next screenshot.
		if (index == ScreenshotToastViewport && ImGui::GetTime() < ScreenshotToastUntil) {
			const char *text = client::SCREENSHOT_TOAST_TEXT.data();
			const char *end = text + client::SCREENSHOT_TOAST_TEXT.size();
			const ImVec2 textSize = ImGui::CalcTextSize(text, end);
			const float pad = 6.0f;
			const ImVec2 maximum{origin.x + size.x - pad, origin.y + size.y - pad};
			const ImVec2 minimum{maximum.x - textSize.x - pad * 2.0f, maximum.y - textSize.y - pad * 2.0f};
			ImDrawList *draw = ImGui::GetWindowDrawList();
			draw->AddRectFilled(minimum, maximum, IM_COL32(0, 0, 0, 255));
			draw->AddText(ImVec2(minimum.x + pad, minimum.y + pad), IM_COL32(255, 255, 255, 255), text, end);
		}

		{
			ENGINE_PROFILE_CAT("viewport input", engine::core::ProfileCategory::Render);
			// **The thing the camera is actually driven from, and its absence was
			// why the camera could not be driven at all.** `ImGui::Image` is not an
			// interactive item: it has no id, it is never hovered *as an item* in a
			// way that survives, and `IsItemActive` is false for it forever. So the
			// look condition - "the viewport is active, or hovered and imgui does
			// not want the mouse" - could only ever be satisfied by the fallback
			// path that ran on the first frame after a resize.
			//
			// A button laid over the image gives the panel an id, so a right-drag
			// *captures*: `IsItemActive` stays true while the button is held even
			// when the pointer leaves the panel, which is what makes a fast turn
			// keep turning instead of stopping at the edge.
			//
			// Right and middle only. Left is deliberately not claimed - it belongs
			// to selecting things in the world, and a button that swallowed it
			// would be in the way of the first feature added here.
			// What the overlay pass needs, kept rather than drawn now. See
			// `Editor::OverlaySlot`: the camera has not been driven yet, so
			// anything projected here would be a frame behind the pixels under it.
			if (index < Overlays.size()) {
				OverlaySlot &slot = Overlays[index];
				slot.List = ImGui::GetWindowDrawList();
				slot.X = origin.x + imageRect.Min.x;
				slot.Y = origin.y + imageRect.Min.y;
				slot.Width = imageRect.Size.x;
				slot.Height = imageRect.Size.y;
				slot.RenderWidth = extent.DrawnWidth > 0 ? extent.DrawnWidth : target.Width;
				slot.RenderHeight = extent.DrawnHeight > 0 ? extent.DrawnHeight : target.Height;
				slot.Drawn = true;
			}

			// The full-image surface is a button so it can capture camera drags and
			// picks. Submit the controls first so that button cannot claim their
			// press before ImGui reaches them.
			const bool previewControlsCapture = DrawViewportGuiControls(
				index,
				GuiPreviewControlsPosition(glm::vec2{origin.x + imageRect.Min.x, origin.y + imageRect.Min.y})
			);

			ImGui::SetCursorScreenPos(origin);

			// **Left is claimed now, and the comment below used to say it was
			// deliberately not.** It was reserved for "selecting things in the
			// world", which is this. Right and middle still drive the camera; a
			// left click picks, and ctrl-click adds - the modifier the explorer
			// already uses, because two ways to extend one selection is two things
			// to learn.
			ImGui::InvisibleButton(
				"##surface",
				size,
				ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
					ImGuiButtonFlags_MouseButtonMiddle
			);

			// Recorded rather than acted on: picking enters the store, and a panel
			// acts from outside `Universe::Enter` - the rule at the top of
			// `Editor.hpp`. `DrawViewportOverlays` runs it after the camera moves,
			// which is also when the projection it needs is correct.
			if (CurrentTool != ToolMode::None && ImGui::IsItemDeactivated() &&
				ImGui::IsMouseReleased(ImGuiMouseButton_Left) && SurfaceGesture.Active &&
				SurfaceGesture.Viewport == index && SurfaceGesture.World == ViewportWorld(index) &&
				!SurfaceGesture.Dragging) {
				const ImVec2 at = ImGui::GetIO().MousePos;
				if (ImGui::GetIO().KeyAlt) {
					PendingCursor.Viewport = index;
					PendingCursor.X = at.x;
					PendingCursor.Y = at.y;
					PendingCursor.Wanted = true;
				} else {
					PendingPick.Viewport = index;
					PendingPick.X = at.x;
					PendingPick.Y = at.y;
					PendingPick.Add = ImGui::GetIO().KeyCtrl;
					PendingPick.Wanted = true;
				}
			}

			if (second) {
				extra->Hovered = !previewControlsCapture && ImGui::IsItemHovered();
				extra->Active = ImGui::IsItemActive();
			} else {
				ViewportHovered = !previewControlsCapture && ImGui::IsItemHovered();
				ViewportActive = ImGui::IsItemActive();
			}

			// **This panel's hover, not the first panel's.** Reading
			// `ViewportHovered` here made an extra viewport's claim below depend on
			// whether the *main* one was hovered, so a right-drag over Viewport 2
			// was handed to whatever sat behind it and the camera did not turn.
			const bool hovered = second ? extra->Hovered : ViewportHovered;

			// **The image is not a button, so a click over it has to be claimed
			// explicitly** or the panel behind would get it. Right was always
			// claimed, because a right-drag is how the camera is aimed. Left is
			// claimed for one more reason: clicking a picture is how a person says
			// "this is the viewport I am working in", and imgui does not focus a
			// window from a click on a non-interactive item - so without this the
			// toolbar went on describing whichever panel imgui happened to focus
			// last, which is exactly what it did. See `FocusedViewport`.
			if (hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
							ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
				ImGui::SetWindowFocus();
				EditThroughViewport(index);
				FocusedIsViewport = true;

				if (CurrentTool != ToolMode::None && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
					const ImVec2 at = ImGui::GetIO().MousePos;
					SurfaceGesture = ViewportGesture{
						.Active = true,
						.Viewport = index,
						.World = ViewportWorld(index),
						.Start = glm::vec2(at.x, at.y),
						.StartedAt = ImGui::GetTime(),
						.Add = ImGui::GetIO().KeyCtrl,
					};
				}

				// Held for the rest of the frame so a later panel's stale
				// `IsWindowFocused` cannot take it back. See the note above.
				ViewportClaimed = true;
			}
		}

		// **An extra viewport used to stop here, behind a scene dropdown drawn
		// over its own picture, and both halves of that were wrong.** The
		// dropdown duplicated the toolbar's scene selector - which now retargets
		// whichever viewport you are in, so one control does the job from a
		// place that is not covering the image. And returning early meant an
		// extra panel never reached the readout below: no scene name, no draw
		// count, no triangle count, no warning that a run is in progress. The
		// panel you opened to compare two worlds was the one that could not tell
		// you anything about either.
		//
		// Both panels fall through to the same readout now. See `DrawToolbar`.

		// The readout, drawn back over the top-left of the image.
		const float previewControlsOffset =
			ShowGuiPreviewControls ? ImGui::GetFrameHeightWithSpacing() * 2.0f : 0.0f;
		ImGui::SetCursorScreenPos(ImVec2(origin.x + 10.0f, origin.y + 8.0f + previewControlsOffset));

		// **Scoped to the readout and not to the function.** A pushed font that
		// is still pushed when `ImGui::End` runs is imgui's "Missing PopFont()"
		// assertion - which fires at the *end of the frame*, naming neither the
		// window nor the font, and was exactly what this cost once.
		ImGui::BeginGroup();
		{
			const engine::ui::ScopedFont small(engine::ui::Typeface::Interface, engine::ui::TextSize::Small);
			ENGINE_PROFILE_CAT("viewport readout", engine::core::ProfileCategory::Render);
			const engine::render::FrameResult frame =
				index < ViewportResults.size() ? ViewportResults[index] : engine::render::FrameResult{};
			if (ViewportStatistics.size() <= index) {
				ViewportStatistics.resize(index + 1);
			}
			StatusBarSnapshot &statistics = ViewportStatistics[index];
			statistics.Refresh(ImGui::GetTime(), index, 0, frame.DrawCalls, frame.Triangles, frame.Culled);

			const WorldId shownWorld = second ? (extra->World.IsValid() ? extra->World : Active) : Active;
			const engine::core::Name scene = Universe->NameOf(shownWorld);
			const bool simulating = shownWorld.IsValid() && ModeOf(shownWorld) != RunMode::Edit;
			if (shownWorld.IsValid())
				statistics.Simulation.Sample(
					ImGui::GetTime(), Universe->StatisticsOf(shownWorld).Ticks, shownWorld.Index
				);
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			ImGui::Text(
				"%s   %u x %u   %u draw   %llu tris   %u culled",
				scene.IsValid() ? Label(scene) : "(no scene)",
				target.Width,
				target.Height,
				statistics.DrawCalls,
				static_cast<unsigned long long>(statistics.Triangles),
				statistics.Culled
			);
			if (simulating && statistics.Simulation.Valid) {
				ImGui::SameLine();
				ImGui::Text("  sim %.0f tps", static_cast<double>(statistics.Simulation.Rate));
			}
			// The emulated device, so a letterboxed picture says why it is one.
			if (const DeviceEmulation &device = PanelPreview(index).Device; device.Active()) {
				const DevicePreset &preset = device.Selected();
				const float width = device.Rotated ? preset.Height : preset.Width;
				const float height = device.Rotated ? preset.Width : preset.Height;
				ImGui::Text(
					"%.*s   %.0f x %.0f @%gx",
					static_cast<int>(preset.Name.size()),
					preset.Name.data(),
					static_cast<double>(width),
					static_cast<double>(height),
					static_cast<double>(preset.PixelRatio)
				);
			}
			ImGui::PopStyleColor();

			// **This panel's world, not "the" mode.** With scenes running
			// independently, a viewport showing an edited world must not warn that
			// Stop will throw the edits away - and one showing a running world must,
			// whatever the other panels are doing. An author who has forgotten which
			// of two scenes is live is exactly who this line is for.
			if (const RunMode panelMode = ModeOf(ViewportWorld(index)); panelMode != RunMode::Edit) {
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::Text("%s - Stop restores this scene", Describe(panelMode));
				ImGui::PopStyleColor();
			}

			if (ViewportActive) {
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
				ImGui::Text("WASD / QE   %.0f u/s   wheel to change", static_cast<double>(CameraSpeed));
				ImGui::PopStyleColor();
			}
		}

		ImGui::EndGroup();

		// GUI-preview controls are widgets, so they must be submitted while this
		// viewport owns the current ImGui window. Drawing them after `End` makes
		// ImGui create its fallback Debug window and detaches them from the image.
		{
			ENGINE_PROFILE_CAT("viewport interface", engine::core::ProfileCategory::Render);
			DrawViewportGui(index, ProjectionFor(index));
		}
		ImGui::End();
	}

	std::vector<std::pair<const char *, bool *>> Editor::PanelToggles() {
		return {
			{"viewport", &ShowViewport},
			{"explorer", &ShowExplorer},
			{"worlds", &ShowWorlds},
			{"liveInstances", &ShowLiveInstances},
			{"properties", &ShowProperties},
			{"uiAuthoring", &ShowUiAuthoring},
			{"components", &ShowComponents},
			{"scripts", &ShowScripts},
			{"datasets", &ShowDatasets},
			{"dataStores", &ShowDataStores},
			{"cdn", &ShowCdn},
			{"output", &ShowOutput},
			{"preferences", &ShowSettings},
			{"history", &ShowHistory},
			{"assets", &ShowAssets},
			{"assetProfiler", &ShowAssetProfiler},
			{"physicsProfiler", &ShowPhysicsSolver},
			{"renderPipeline", &ShowRenderPipeline},
			{"pipelineProfile", &ShowPipelineProfile},
			{"imageComposer", &ShowImageComposer},
			{"assetPipeline", &ShowAssetPipeline},
			{"procedural", &ShowProcedural},
			{"materialPreview", &ShowMaterialPreview},
			{"network", &ShowNetwork},
			{"control", &ShowControl},
			{"teamCreate", &ShowTeamCreate},
			{"teamChat", &ShowTeamChat},
			{"commandBar", &ShowCommandBar},
			{"plugins", &ShowPlugins},
			{"toolbarEditor", &ShowToolbarEditor},
			{"dockWidgets", &ShowDockWidgetEditor},
			{"robloxImport", &ShowRobloxImport},
			{"bus", &ShowBus},
			{"scriptProfiler", &ShowScriptProfile},
			{"scripting", &ShowScripting},
			{"changes", &ShowDiff},
			{"debugger", &ShowDebugger},
			{"statistics", &ShowStatistics},
			{"frameGraph", &ShowFrameGraph},
			{"gpuFrameGraph", &ShowGpuFrameGraph},
			{"heap", &ShowHeap},
			{"gpuHeap", &ShowGpuHeap},
			{"guiPreviewControls", &ShowGuiPreviewControls},
			{"callStack", &ShowCallStack},
			{"breakpoints", &ShowBreakpointsWatch},
			{"rojoSync", &ShowRojoSync},
		};
	}

	void Editor::RememberScenePanels() {
		if (PanelSceneKey.empty() || Universe == nullptr) {
			return;
		}
		ScenePanels::Layout &layout = ScenePanelMemory.Scenes[PanelSceneKey];
		layout.Open.clear();
		for (const auto &[id, flag] : PanelToggles()) {
			layout.Open[id] = *flag;
		}

		// Only the extra viewports pinned to this scene. One pinned elsewhere
		// is another scene's, and one following the active scene is not tied
		// to any.
		layout.Viewports = 0;
		for (const ViewportState &viewport : Extras) {
			if (viewport.Open && viewport.World.IsValid() && viewport.World == PanelSceneWorld) {
				layout.Viewports++;
			}
		}
	}

	void Editor::TrackScenePanels() {
		if (Universe == nullptr || !Active.IsValid()) {
			return;
		}
		const std::string key = ScenePanels::Key(GamePath, Label(Universe->NameOf(Active), ""));
		if (key == PanelSceneKey) {
			return;
		}

		const bool first = PanelSceneKey.empty();
		RememberScenePanels();
		PanelSceneKey = key;
		PanelSceneWorld = Active;

		const auto found = ScenePanelMemory.Scenes.find(key);
		if (found != ScenePanelMemory.Scenes.end()) {
			const ScenePanels::Layout &layout = found->second;
			for (const auto &[id, flag] : PanelToggles()) {
				if (const auto open = layout.Open.find(id); open != layout.Open.end()) {
					*flag = open->second;
				}
			}

			// Match the count of viewports pinned to this scene, opening or
			// closing only those. Viewports on other scenes are left alone.
			size_t pinned = 0;
			for (ViewportState &viewport : Extras) {
				if (viewport.Open && viewport.World == Active) {
					if (pinned < layout.Viewports) {
						pinned++;
					} else {
						viewport.Open = false;
					}
				}
			}
			for (; pinned < layout.Viewports; pinned++) {
				const size_t index = AddExtraViewport();
				if (ViewportState *opened = ExtraAt(index)) {
					opened->World = Active;
				}
			}
		}

		// The command line's panels win on the first scene of a run: a
		// `--stats` asked for this run, over what the scene remembered.
		if (first) {
			ShowStatistics = ShowStatistics || Settings.ShowStatistics;
			ShowFrameGraph = ShowFrameGraph || Settings.ShowFrameGraph;
			ShowAssets = ShowAssets || Settings.ShowAssetsPanel;
			if (Settings.ShowEveryPanel) SetEveryPanel(true);
		}
		ScenePanelMemory.Save();
	}

	void Editor::SetEveryPanel(bool open) {
		for (const auto &[id, flag] : PanelToggles()) {
			*flag = open;
		}
		for (ViewportState &viewport : Extras) {
			if (open) {
				viewport.Open = viewport.Open || viewport.HiddenByViewMenu;
				viewport.HiddenByViewMenu = false;
			} else {
				viewport.HiddenByViewMenu = viewport.HiddenByViewMenu || viewport.Open;
				viewport.Open = false;
			}
		}
		for (PluginPresentation *plugin : Plugins) {
			if (plugin == nullptr || !plugin->Running) {
				continue;
			}
			for (PluginWidget &widget : plugin->Widgets) {
				widget.Open = open;
			}
		}
	}

	void Editor::DrawViewMenu() {
		ImGui::SeparatorText("General");
		ImGui::MenuItem("Viewport", nullptr, &ShowViewport);
		if (ImGui::MenuItem("New Viewport")) {
			AddViewport();
		}
		ImGui::MenuItem("Explorer", nullptr, &ShowExplorer);
		ImGui::MenuItem("Worlds", nullptr, &ShowWorlds);
		ImGui::MenuItem("Live Instances", nullptr, &ShowLiveInstances);
		ImGui::MenuItem("Properties", nullptr, &ShowProperties);
		ImGui::MenuItem("UI Authoring", nullptr, &ShowUiAuthoring);
		ImGui::MenuItem("Components", nullptr, &ShowComponents);
		ImGui::MenuItem("Output", nullptr, &ShowOutput);
		ImGui::MenuItem("Preferences", nullptr, &ShowSettings);
		ImGui::MenuItem("History", nullptr, &ShowHistory);
		ImGui::MenuItem("Assets", nullptr, &ShowAssets);
		ImGui::MenuItem("Asset Profiler", nullptr, &ShowAssetProfiler);
		ImGui::MenuItem("CDN", nullptr, &ShowCdn);
		ImGui::MenuItem("Plugins", nullptr, &ShowPlugins);

		ImGui::SeparatorText("Script");
		// Greyed with no tab open: the panel is its tabs, and `DrawScripts`
		// closes it again the frame it finds none.
		ImGui::MenuItem("Scripts", nullptr, &ShowScripts, !Scripts.empty());
		if (Scripts.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("open a script from the Explorer first");
		}
		ImGui::MenuItem("Command Bar", nullptr, &ShowCommandBar);
		ImGui::MenuItem("Script Profiler", nullptr, &ShowScriptProfile);
		ImGui::MenuItem("Scripting", nullptr, &ShowScripting);
		ImGui::MenuItem("Call Stack", nullptr, &ShowCallStack);
		ImGui::MenuItem("Breakpoints", nullptr, &ShowBreakpointsWatch);
		ImGui::MenuItem("Debugger", nullptr, &ShowDebugger);

		ImGui::SeparatorText("Render");
		ImGui::MenuItem("Render Pipeline", nullptr, &ShowRenderPipeline);
		ImGui::MenuItem("Image Composer", nullptr, &ShowImageComposer);
		ImGui::MenuItem("Asset Pipeline", nullptr, &ShowAssetPipeline);
		ImGui::MenuItem("Procedural Generation", nullptr, &ShowProcedural);
		ImGui::MenuItem("Material Preview", nullptr, &ShowMaterialPreview);
		ImGui::MenuItem("Pipeline Profile", nullptr, &ShowPipelineProfile);
		ImGui::MenuItem("Physics Profiler", nullptr, &ShowPhysicsSolver);

		ImGui::SeparatorText("Engine");
		ImGui::MenuItem("DataStore Config", nullptr, &ShowDataStores);
		ImGui::MenuItem("DataStore Editor", nullptr, &ShowDatasets);
		ImGui::MenuItem("Network", nullptr, &ShowNetwork);
		ImGui::MenuItem("Team Create", nullptr, &ShowTeamCreate);
		ImGui::MenuItem("Team Chat", nullptr, &ShowTeamChat);
		ImGui::MenuItem("Control (MCP)", nullptr, &ShowControl);
		ImGui::MenuItem("Bus", nullptr, &ShowBus);
		ImGui::MenuItem("Changes", nullptr, &ShowDiff);

		ImGui::SeparatorText("Debug & Visual");
		ImGui::MenuItem("Statistics", nullptr, &ShowStatistics);
		ImGui::MenuItem("CPU FrameGraph", nullptr, &ShowFrameGraph);
		ImGui::MenuItem("GPU FrameGraph", nullptr, &ShowGpuFrameGraph);
		ImGui::MenuItem("CPU Heap", nullptr, &ShowHeap);
		ImGui::MenuItem("GPU Heap", nullptr, &ShowGpuHeap);
		ImGui::MenuItem("GUI Preview Controls", nullptr, &ShowGuiPreviewControls);
		DrawDeviceMenu();
		ImGui::MenuItem("Ground Grid", nullptr, &ShowGrid);
		ImGui::MenuItem("Direction Gizmo", nullptr, &ShowDirectionGizmo);
		ImGui::MenuItem("3D Cursor", nullptr, &ShowCursor);
		ImGui::MenuItem("Orbit Around Cursor", nullptr, &OrbitCamera);
		ImGui::MenuItem("Lock Camera Direction", nullptr, &DirectionLocked);
		ImGui::MenuItem("Particle Emitters", nullptr, &ShowParticleEmitters);

		ImGui::SeparatorText("Viewport Diagnostics");
		ViewportState *diagnosticViewport = ExtraAt(FocusedViewport);
		ViewportDiagnostics &diagnostics =
			diagnosticViewport != nullptr ? diagnosticViewport->Diagnostics : MainViewportDiagnostics;
		engine::core::CFrame inspectionFrame =
			diagnosticViewport != nullptr ? diagnosticViewport->Frame : CameraFrame;
		float inspectionFieldOfView = 0.0f;
		float inspectionAspect = 0.0f;
		if (FocusedViewport < Overlays.size() && Overlays[FocusedViewport].Presented &&
			Overlays[FocusedViewport].PresentedWorld == ViewportWorld(FocusedViewport)) {
			const OverlaySlot &presented = Overlays[FocusedViewport];
			inspectionFrame = presented.PresentedFrame;
			inspectionFieldOfView = presented.PresentedFieldOfView;
			if (presented.RenderHeight > 0)
				inspectionAspect = float(presented.RenderWidth) / float(presented.RenderHeight);
		}
		ImGui::MenuItem("Light Influence Probes", nullptr, &diagnostics.ShowLightInfluence);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Blue traces open local-light influence, red marks a "
				"stop, and orange marks "
				"pass-through or one surface-camera reflection."
			);
		}
		if (ImGui::MenuItem("Lock Virtual Camera", nullptr, diagnostics.FrustumLocked)) {
			if (diagnostics.FrustumLocked) {
				diagnostics.FrustumLocked = false;
			} else {
				diagnostics.LockFrustum(inspectionFrame, inspectionFieldOfView, inspectionAspect);
			}
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Freezes a virtual camera where the view is now, position "
				"and direction, for base draw culling, LOD, local lights, "
				"particles, spatial GUI layout, and local surface aiming. "
				"The marker shows it in place; the displayed camera "
				"remains free for inspection."
			);
		}
		if (diagnostics.FrustumLocked && ImGui::MenuItem("Recapture Virtual Camera")) {
			diagnostics.LockFrustum(inspectionFrame, inspectionFieldOfView, inspectionAspect);
		}

		// **Beside the grid, because it is the same kind of thing**: furniture
		// that says something about the world rather than part of it. Off by
		// default - see `ShowColliders`.
		ImGui::MenuItem("Collider Outlines", nullptr, &ShowColliders);

		// **The three shapes a part has, as one menu rather than three
		// toggles.** They are alternatives - a face is drawn as one of them -
		// so a radio is what the choice actually is. Greyed with the view off,
		// because a submenu that does nothing is a submenu somebody clicks
		// twice.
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
				"What Collider.CollisionShape selects, which is what actually "
				"collides."
			);
			option(
				"Precise", ColliderShapeView::Precise, "The baked triangle soup, for anything that has one."
			);
			option("Hull", ColliderShapeView::Hull, "The baked convex hull, for anything that has one.");
			option(
				"Bounds",
				ColliderShapeView::Bounds,
				"The part's own box - what a shape falls back to when its name does "
				"not resolve."
			);

			ImGui::Separator();
			ImGui::MenuItem("Fill faces", nullptr, &ColliderFill);
			ImGui::MenuItem("Hide textures", nullptr, &ColliderHideTextures);
			ImGui::EndMenu();
		}
		ImGui::EndDisabled();

		ImGui::MenuItem("Show Active LOD", nullptr, &ShowActiveLod);
		ImGui::MenuItem("Character Tiers", nullptr, &ShowCharacterTiers);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Labels each character with its simulation tier, reason and step interval.");
		ImGui::MenuItem("LOD Debug Radii", nullptr, &ShowLodDebugRadii);

		ImGui::Separator();

		if (ImGui::MenuItem("Show Every Panel")) {
			SetEveryPanel(true);
		}
		if (ImGui::MenuItem("Hide Every Panel")) {
			SetEveryPanel(false);
		}

		if (ImGui::MenuItem("Reset Layout")) {
			// **Rebuilt on the next frame rather than here**, because the
			// dockspace is mid-frame and rearranging its nodes from inside a
			// menu is rearranging the tree that is being walked.
			// The panels a fresh start opens, so a reset looks like one.
			ResetLayout = true;
			ShowViewport = ShowExplorer = ShowWorlds = ShowLiveInstances = true;
			ShowProperties = ShowComponents = ShowOutput = true;
		}
	}

	void Editor::DrawMenuBar() {
		if (!ImGui::BeginMainMenuBar()) {
			return;
		}

		// **Every item with an `Action` asks the operator table whether it may
		// run, and runs through it.** The conditions used to be written here
		// and again in `DrawShortcuts` and the palette, which is three copies
		// of one rule with nothing comparing them. See `Operators.hpp`.
		const auto item = [this](Action id, const char *label, bool checked = false) {
			const Availability state = Operators.Available(id);
			if (ImGui::MenuItem(label, Keybinds::Of(id).Text().c_str(), checked, state.Ready)) {
				Operators.Run(id);
			}

			// The reason, on hover, for a greyed row. A menu item that is
			// disabled and silent is one somebody clicks twice.
			if (!state.Ready && !state.Reason.empty() &&
				ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("%s", state.Reason.c_str());
			}
		};

		if (ImGui::BeginMenu("File")) {
			item(Action::NewGame, "New Game");
			item(Action::OpenGame, "Open Game...");

			// **The last five, most recent first**, which is the shape a menu
			// wants: a list somebody scans rather than searches. Kept in
			// `~/Documents/atomic-game-engine/studio/recent.json` with the rest
			// of the configuration - see `studio/Config.hpp`.
			if (ImGui::BeginMenu("Open Recent", !Recent.Paths.empty())) {
				// A copy, because opening a game calls `Recent.Remember` and
				// reorders the very list this loop is walking.
				const std::vector<std::filesystem::path> listed = Recent.Paths;

				std::filesystem::path chosen;
				std::filesystem::path forget;

				for (const std::filesystem::path &path : listed) {
					std::error_code missing;
					const bool there = std::filesystem::is_regular_file(path, missing);
					ImGui::PushID(path.string().c_str());

					// **A file that is not there is shown and disabled, not
					// hidden.** A project on a drive that is not plugged in
					// right now is still a project somebody wants to see, and a
					// menu that silently forgot it would be worse than a row
					// that says why it cannot be opened.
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

				// **After `EndMenu`, because opening a game tears down every
				// world** - and doing that while ImGui is inside the menu it is
				// drawing is rearranging the tree being walked.
				if (!forget.empty()) {
					Recent.Forget(forget);
					Recent.Save();
				}
				if (!chosen.empty()) {
					RequestDestructiveAction(DestructiveAction::OpenGame, chosen);
				}
			}

			ImGui::Separator();

			item(Action::Save, "Save");
			item(Action::SaveAs, "Save As...");

			ImGui::Separator();

			if (ImGui::MenuItem("Import World...", nullptr, false, true)) {
				AskingImport = true;
				// Converted example worlds live with Studio's other durable files,
				// outside whichever build or checkout launched the editor.
				PathBuffer = ConfigPath("worlds").string();
			}

			// **Import rather than Open, and they are different operations.**
			// Open replaces this universe with the file's; this adds the
			// file's worlds to what is already here, renaming any whose name
			// is taken. See `game::ImportUniverse`.
			if (ImGui::MenuItem("Import Universe...", nullptr, false, true)) {
				AskingImportUniverse = true;
				PathBuffer.clear();
			}
			if (ImGui::MenuItem("Import Roblox Place...", nullptr, false, true)) {
				ShowRobloxImport = true;
			}
			if (ImGui::MenuItem("Export...", nullptr, false, Universe->Count() > 0 && !ExportInProgress())) {
				AskingExport = true;
				ExportChoices = ExportOptions{};
				ExportChoices.Product = Active.IsValid() ? engine::game::ExportProduct::WorldFile
														 : engine::game::ExportProduct::UniverseFolder;
				PathBuffer = ExportChoices.Product == engine::game::ExportProduct::WorldFile
								 ? std::string(Label(Universe->NameOf(Active), "World")) +
									   std::string(engine::game::ExtensionOf(ExportChoices.Product))
								 : std::string(Label(GameName, "Game")) +
									   std::string(engine::game::ExtensionOf(ExportChoices.Product));
			}

			ImGui::Separator();

			if (ImGui::MenuItem("Exit", "Alt+F4")) {
				QuitRequested = true;
			}
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("Edit")) {
			// **Named after what they would reverse, not "Undo".** A stack whose
			// top is invisible is one somebody presses hopefully; "Undo Delete
			// Wall" is the difference between reversing an edit and finding out
			// what you reversed afterwards. `CommandLog::NextUndo` carries the
			// description the recording site wrote for exactly this.
			const bool canUndo = Commands != nullptr && Commands->CanUndo();
			const bool canRedo = Commands != nullptr && Commands->CanRedo();

			const std::string undoLabel =
				canUndo ? "Undo " + std::string(Commands->NextUndo()) : std::string("Undo");
			const std::string redoLabel =
				canRedo ? "Redo " + std::string(Commands->NextRedo()) : std::string("Redo");

			item(Action::Undo, undoLabel.c_str());
			item(Action::Redo, redoLabel.c_str());
			ImGui::Separator();
			item(Action::Duplicate, "Duplicate");
			item(Action::Delete, "Delete");
			ImGui::Separator();
			item(Action::SelectNone, "Select None");
			ImGui::Separator();
			item(Action::CommandPalette, "Command Palette...");

			ImGui::Separator();

			// **Where every other editor puts it.** Preferences is the last
			// item in Edit on Windows and Linux, and somebody looking for the
			// theme or the frame cap looks there before they look in View -
			// which is where the panel was, filed with the panels because it is
			// one. It is still in View as well, because it is still a panel and
			// `DrawViewMenu` is the guaranteed way back to any of them.
			item(Action::ShowPreferences, "Preferences...", ShowSettings);

			ImGui::EndMenu();
		}

		const WorldId editingWorld = InsertTargetWorld(
			ViewportWorld(FocusedViewport), SelectedWorldRow, SelectionWorld, !Selection.empty()
		);
		if (ImGui::BeginMenu("Insert", editingWorld.IsValid())) {
			ImGui::TextDisabled("into %s", Selection.empty() ? "the world" : "the selection");
			ImGui::Separator();

			if (const engine::ecs::ClassId chosen = DrawClassPicker("insert-menu"); chosen.IsValid()) {
				InsertInstance(
					editingWorld, chosen, Selection.empty() ? engine::ecs::NULL_ENTITY : Selection.front()
				);
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndMenu();
		}
		if (!editingWorld.IsValid() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("there is no scene to insert into");
		}

		if (ImGui::BeginMenu("World")) {
			item(Action::NewWorld, "New World...");

			ImGui::Separator();
			ImGui::TextDisabled("scenes");

			for (const WorldId id : Universe->Worlds()) {
				const Name name = Universe->NameOf(id);
				const bool selected = id == Active;
				if (ImGui::MenuItem(name.IsValid() ? Label(name) : "?", nullptr, selected)) {
					// Queued like the Worlds panel's own switch, so both
					// change the scene at the same point in the frame.
					PendingActivate = id;
				}
			}
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("View")) {
			DrawViewMenu();
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("UI")) {
			ImGui::MenuItem("Toolbar Editor", nullptr, &ShowToolbarEditor);
			ImGui::MenuItem("Dock Widgets", nullptr, &ShowDockWidgetEditor);
			// Greyed when no running plugin has a widget, so the submenu
			// never opens onto nothing.
			const bool anyWidget =
				std::any_of(Plugins.begin(), Plugins.end(), [](const PluginPresentation *plugin) {
					return plugin != nullptr && plugin->Running && !plugin->Widgets.empty();
				});
			if (ImGui::BeginMenu("Plugin Widgets", anyWidget)) {
				for (PluginPresentation *pluginPointer : Plugins) {
					PluginPresentation &plugin = *pluginPointer;
					if (!plugin.Running) {
						continue;
					}
					for (PluginWidget &widget : plugin.Widgets) {
						ImGui::PushID(PluginIdentity(plugin).c_str());
						ImGui::PushID(widget.Id.c_str());
						ImGui::MenuItem(widget.Title.c_str(), nullptr, &widget.Open);
						ImGui::PopID();
						ImGui::PopID();
					}
				}
				ImGui::EndMenu();
			}
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("Plugins")) {
			DrawPluginMenu();
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("Demo")) {
			DrawExampleSceneMenu();
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("Run")) {
			// The scene in the viewport being worked in, exactly as the
			// toolbar's buttons: a Play client view means the scene it belongs
			// to. A menu that ran something else would be a second answer to
			// "which scene does Play mean".
			const RunMode mode = ModeOf(RunScope());

			item(Action::Play, "Play (server + client)", mode == RunMode::Play);
			item(Action::RunServer, "Run (server only)", mode == RunMode::Server);

			// **How many clients the next Play admits.** Disabled while
			// something is running, because the links are made at `BeginRun` and
			// a number that changed underneath a live run would describe
			// something that is not there. Stop, change it, Play again - which
			// is also how Roblox's own player count works.
			ImGui::Separator();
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
			item(Action::Stop, "Stop");
			item(Action::StopAll, "Stop All");
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("Sync")) {
			ImGui::MenuItem(ROJO_SYNC, nullptr, &ShowRojoSync);
			ImGui::Separator();
			// **The panel with its path filled in, not a sync.** "..." is the
			// usual promise that a dialog comes first, and a sync replaces
			// world content. A path already typed is kept; only an empty field
			// is filled, beside the open game or the working directory, shown
			// absolute so it is plain which file will be read.
			const auto suggest = [this](char *field, size_t size, const char *file) {
				if (field[0] != '\0') {
					return;
				}
				std::error_code ignored;
				const std::filesystem::path folder =
					GamePath.empty() ? std::filesystem::current_path(ignored) : GamePath.parent_path();
				std::snprintf(field, size, "%s", (folder / file).string().c_str());
			};
			if (ImGui::MenuItem("Sync Rojo Project...")) {
				ShowRojoSync = true;
				suggest(RojoProjectPath, sizeof(RojoProjectPath), "default.project.json");
			}
			if (ImGui::MenuItem("Sync Rojo Universe...")) {
				ShowRojoSync = true;
				suggest(RojoUniversePath, sizeof(RojoUniversePath), "main.universe.json");
			}
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("Team Create")) {
			DrawTeamCreateMenu();
			ImGui::EndMenu();
		}

		// The title, right-aligned. A window title bar is the platform's and
		// says "atomic studio"; what is *open* belongs where the eye already is.
		{
			const std::string title = TitleText();
			const float width = ImGui::CalcTextSize(title.c_str()).x;
			ImGui::SameLine(ImGui::GetWindowWidth() - width - ImGui::GetStyle().ItemSpacing.x * 3.0f);
			ImGui::TextUnformatted(title.c_str());
		}

		ImGui::EndMainMenuBar();
	}

	void Editor::DrawShortcuts(bool modalAtFrameStart) {
		if (modalAtFrameStart || ImGui::GetTopMostPopupModal() != nullptr) {
			return;
		}
		if (GuiTextInputFrame == ImGui::GetFrameCount()) {
			return;
		}
		if (Keybinds::Fired(Action::SearchAllReplaceAll)) {
			Operators.Run(Action::SearchAllReplaceAll);
		}

		// **At the end of the frame, and that is the whole reason this is its own
		// function.** `io.WantTextInput` is cleared by `NewFrame` and set by
		// whatever field turns out to be active *during* the frame - so reading
		// from the menu bar, which draws first, always saw false. The symptom was
		// Ctrl+S inside the script editor saving the script *and* opening the Save
		// Game As dialog at the same time.
		if (ImGui::GetIO().WantTextInput) {
			return;
		}

		// **Every key comes from `Keybinds`, and none is spelled out here.**
		// That table is what the Keybinds page edits, so a binding changed
		// there changes what this does on the next frame - and the menus print
		// their shortcut labels from the same rows. Three copies of "F5" was
		// what this looked like before, and two of them were comments.

		// Save is the one key with a condition of its own: the script editor
		// takes Ctrl+S for the script on the frame it saved one.
		if (ScriptSaveFrame != ImGui::GetFrameCount() && Keybinds::Fired(Action::Save)) {
			Operators.Run(Action::Save);
		}

		// **Every other key runs through the operator table**, so the key, the
		// menu, the ribbon and the palette are one answer to "may this run
		// now" rather than four. A key that called the method directly would
		// skip the poll the menu greys its row with.
		//
		// **Stop is listed before Play**, because their defaults share a key:
		// F5 plays and Shift+F5 stops, which is Studio's arrangement. `Fired`
		// matches modifiers exactly, so the two cannot both fire - but the
		// order says which is meant to win if somebody binds them to the same
		// chord anyway.
		for (const Action id : {
				 Action::SaveAs,		 Action::NewGame,			Action::OpenGame,
				 Action::NewWorld,		 Action::CommandPalette,	Action::Undo,
				 Action::Redo,			 Action::Duplicate,			Action::Delete,
				 Action::Rename,		 Action::SelectNone,		Action::ToolSelect,
				 Action::ToolMove,		 Action::ToolRotate,		Action::ToolScale,
				 Action::ClientSettings, Action::StopAll,			Action::ShowStatistics,
				 Action::ShowFrameGraph, Action::ShowGpuFrameGraph, Action::ShowHeap,
				 Action::ShowGpuHeap,	 Action::ShowPreferences,	Action::TakeScreenshot,
			 }) {
			if (Keybinds::Fired(id)) {
				Operators.Run(id);
			}
		}

		if (Keybinds::Fired(Action::Stop)) {
			Operators.Run(Action::Stop);
		} else if (Keybinds::Fired(Action::Play)) {
			Operators.Run(Action::Play);
		}
		if (Keybinds::Fired(Action::RunServer)) {
			Operators.Run(Action::RunServer);
		}
	}

	void Editor::ResolveFocusedViewport() {
		// **Read from imgui's own idea of the focused window, once.** This is
		// the fact every per-panel `IsWindowFocused` call was trying and failing
		// to reconstruct: there is exactly one focused window, it is known here,
		// and reading it after all the panels have drawn means no panel can
		// overwrite another's answer.
		//
		// A click inside a viewport has already set `FocusedViewport` directly,
		// because `SetWindowFocus` does not land until the end of the frame and
		// the transport should not lag a click by one. From the next frame on,
		// this agrees with it.
		const ImGuiContext *context = ImGui::GetCurrentContext();
		if (context == nullptr || context->NavWindow == nullptr) {
			// Keep the last viewport for reporting, but release its input.
			FocusedIsViewport = false;
			Keybinds::SetScope(Scope::Global);
			return;
		}

		// The panel that owns the focused window, which is the window itself
		// unless focus landed on a child of it - a combo or a popup inside the
		// viewport is still the viewport for this purpose.
		const ImGuiWindow *focused =
			context->NavWindow->RootWindow != nullptr ? context->NavWindow->RootWindow : context->NavWindow;

		// **Which panel the keyboard is in, decided in the same place and from
		// the same window.** A binding scoped to the tree must not fire while
		// the pointer is in a viewport, and this is the one function that knows
		// which panel is in front. See `Keybinds::Scope`.
		const auto isWindow = [&](const char *title) {
			const ImGuiWindow *window = ImGui::FindWindowByName(title);
			return window != nullptr && (window == focused || window == context->NavWindow);
		};
		const auto isScriptWindow = [&] {
			for (const OpenScript &tab : Scripts) {
				const std::string id = "###" + std::to_string(tab.WindowWorld.Index) + "-" +
									   std::to_string(tab.WindowInstance.Id);
				if (isWindow(id.c_str())) {
					return true;
				}
			}
			return false;
		};

		if (isWindow(EXPLORER) || isWindow(WORLDS)) {
			Keybinds::SetScope(Scope::Tree);
		} else if (isScriptWindow()) {
			Keybinds::SetScope(Scope::Script);
		} else {
			Keybinds::SetScope(Scope::Editor);
		}

		for (size_t index = 0; index < 1 + Extras.size(); index++) {
			const ImGuiWindow *window = ImGui::FindWindowByName(ViewportIdentity(index));
			if (window == nullptr) {
				continue;
			}

			if (window == focused || window == context->NavWindow) {
				EditThroughViewport(index);
				FocusedIsViewport = true;
				Keybinds::SetScope(Scope::Viewport);
				return;
			}
		}

		// **Focus somewhere else leaves the last viewport standing**, and that
		// is deliberate: clicking the explorer or a property field should not
		// blank the transport's readout. It keeps describing the viewport you
		// were last in, which is the one you are still looking at.
		//
		// **The camera must not read it that way, which is why there are two
		// facts here rather than one.** "Which viewport is being reported on"
		// survives a click into the properties panel; "is the keyboard in a
		// viewport" does not, and a camera driven by the first would fly while
		// somebody typed a number into a field. See `FocusedIsViewport`.
		FocusedIsViewport = false;
	}

	void Editor::DrawTransportTools() {
		if (DrawingBuiltinTool == BuiltinStudioTool::ViewportName ||
			DrawingBuiltinTool == BuiltinStudioTool::SceneSelector ||
			DrawingBuiltinTool == BuiltinStudioTool::WorldState) {
			const size_t reporting = FocusedViewport;
			const WorldId shown = ViewportWorld(reporting);
			if (DrawingBuiltinTool == BuiltinStudioTool::ViewportName) {
				ImGui::TextDisabled("Viewport %zu", reporting + 1);
				return;
			}
			if (DrawingBuiltinTool == BuiltinStudioTool::SceneSelector) {
				ImGui::SetNextItemWidth(180.0f * Settings.Scale);
				const Name shownName = Universe->NameOf(shown);
				const auto selectorLabel = [&](WorldId world, const Name &name) {
					return WorldSelectorLabel(
						name.IsValid() ? Label(name) : std::string_view{},
						world.IsValid() && IsActivelyRunning(world)
					);
				};
				const bool shownActive = shown.IsValid() && IsActivelyRunning(shown);
				const std::string activeShownLabel =
					shownActive ? WorldSelectorLabel(Label(shownName, "?"), true) : std::string{};
				const char *shownLabel = !shown.IsValid() ? "(no scene)"
										 : shownActive	  ? activeShownLabel.c_str()
														  : Label(shownName, "?");
				if (ImGui::BeginCombo("##scene", shownLabel)) {
					for (const WorldId id : Universe->Worlds()) {
						const Name name = Universe->NameOf(id);
						const std::string itemLabel = selectorLabel(id, name);
						if (ImGui::Selectable(itemLabel.c_str(), id == shown)) {
							RetargetEditingViewport(reporting, id);
						}
					}
					ImGui::EndCombo();
				}
				return;
			}
			if (DrawingBuiltinTool == BuiltinStudioTool::WorldState) {
				if (shown.IsValid()) {
					const engine::world::WorldState state = Universe->StateOf(shown);
					const bool healthy = state == engine::world::WorldState::Active;
					ImGui::PushStyleColor(
						ImGuiCol_Text, healthy ? engine::ui::MutedColour() : engine::ui::WarningColour()
					);
					ImGui::TextUnformatted(engine::world::Describe(state));
					ImGui::PopStyleColor();
				} else {
					ImGui::TextDisabled("no scene");
				}
			}
			return;
		}

		const WorldId focused = ViewportWorld(FocusedViewport);
		// Resolve again per control: an earlier toolbar action can start or stop a
		// run.
		const WorldRun *owner = RunOwning(focused);
		const bool client = owner != nullptr && owner->World != focused;
		const WorldId scope = client && owner != nullptr ? owner->World : focused;
		const RunMode mode = owner != nullptr ? owner->Mode : RunMode::Edit;
		const bool running = mode != RunMode::Edit;
		const bool paused = owner != nullptr && owner->Paused;
		const size_t players = owner == nullptr ? 0 : owner->Links.size();

		if (DrawingBuiltinTool == BuiltinStudioTool::Play) {
			ImGui::BeginDisabled(running);
			if (RunButton("Play", false, engine::ui::AccentColour())) {
				SetRunMode(scope, RunMode::Play);
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("Starts the scene with a server and client");
			}
			ImGui::EndDisabled();
			return;
		}
		if (DrawingBuiltinTool == BuiltinStudioTool::PlayHere) {
			ImGui::BeginDisabled(running);
			if (ImGui::Button("Play Here")) {
				PlayFromCamera(scope);
			}
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Play, with the character spawned where this viewport is looking");
			}
			return;
		}
		if (DrawingBuiltinTool == BuiltinStudioTool::Run) {
			if (RunButton("Run", mode == RunMode::Server, engine::ui::AccentColour())) {
				SetRunMode(scope, mode == RunMode::Server ? RunMode::Edit : RunMode::Server);
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Starts or stops the scene server without a client");
			}
			return;
		}
		if (DrawingBuiltinTool == BuiltinStudioTool::Pause) {
			ImGui::BeginDisabled(!running);
			if (RunButton(paused ? "Resume" : "Pause", paused, engine::ui::WarningColour())) {
				if (WorldRun *record = RunOf(scope); record != nullptr) {
					record->Paused = !record->Paused;
					Say(record->Paused ? "paused - the clock is stopped, the run is not" : "resumed");
				}
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("Pauses or resumes the active run");
			}
			ImGui::EndDisabled();
			return;
		}
		if (DrawingBuiltinTool == BuiltinStudioTool::Stop) {
			ImGui::BeginDisabled(!running);
			if (ImGui::Button(client ? "Stop Client" : "Stop")) {
				if (client) {
					(void)RemovePlayer(focused);
				} else {
					SetRunMode(scope, RunMode::Edit);
				}
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip(
					client ? "Removes this client and its player\nStop the scene from "
							 "the server's view"
						   : "Stops the active run and restores the edited scene"
				);
			}
			ImGui::EndDisabled();
			return;
		}
		if (DrawingBuiltinTool == BuiltinStudioTool::SpawnPlayer) {
			ImGui::BeginDisabled(!running);
			if (ImGui::Button("Spawn Player")) {
				(void)SpawnPlayer(focused);
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("Adds a player and client to the active run");
			}
			ImGui::EndDisabled();
			return;
		}
		if (DrawingBuiltinTool == BuiltinStudioTool::RemovePlayer) {
			ImGui::BeginDisabled(!running || players == 0);
			if (ImGui::Button("Remove Player")) {
				(void)RemovePlayer(focused);
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("Removes one player and its client from the active run");
			}
			ImGui::EndDisabled();
			return;
		}
		if (DrawingBuiltinTool == BuiltinStudioTool::PlayerCount) {
			ImGui::TextDisabled("%zu player%s", players, players == 1 ? "" : "s");
			return;
		}
	}

	void Editor::DrawToolbar() {
		ImGuiViewport *viewport = ImGui::GetMainViewport();

		// **A side bar, not a window placed where a side bar would go.**
		// `BeginViewportSideBar` reserves the strip out of the viewport's work
		// area, which is the only thing that stops the dockspace from being
		// laid over the top of it - the previous version positioned an
		// ordinary window at `WorkPos` and was invisible for exactly that
		// reason.
		//
		// Pinned rather than dockable, because a toolbar you can accidentally
		// drag into a corner is a toolbar somebody loses.
		//
		// **The height follows the composed plugin grid.** Pinned rows and the
		// selected tab's rows all reserve space here, so a plugin can add a row
		// without drawing over the dockspace. Default Studio declares transport as
		// pinned and the editing tools as tabs, but both use the same layout path.
		//
		// The tab strip is a row of its own and costs one frame height like a
		// control row; `VisualRows` counts it. When the selected tab's controls
		// overflow sideways, the scrollbar's height is added too, so the
		// scrollbar sits below the last row instead of over it.
		if (ToolbarLayoutDirty) {
			ENGINE_PROFILE_CAT("toolbar compose layout", engine::core::ProfileCategory::Render);
			ToolbarLayout = ComposeToolbar(Plugins, ToolbarPrefs);
			ToolbarLayoutDirty = false;
		}
		const ImGuiStyle &style = ImGui::GetStyle();
		const float height = ImGui::GetFrameHeight() * static_cast<float>(ToolbarLayout.VisualRows) +
							 style.ItemSpacing.y * static_cast<float>(ToolbarLayout.VisualRows) +
							 style.WindowPadding.y * 2.0f + (ToolbarRowsScroll ? style.ScrollbarSize : 0.0f);

		constexpr ImGuiWindowFlags FLAGS = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
										   ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
										   ImGuiWindowFlags_NoScrollbar;

		if (!ImGui::BeginViewportSideBar("##toolbar", viewport, ImGuiDir_Up, height, FLAGS)) {
			ImGui::End();
			return;
		}

		DrawPluginToolbar();

		ImGui::End();
	}

	namespace {
		// What a zoom may be, and how far one press moves it.
		//
		// **Stated once because two panels zoom.** The script editor and the
		// output panel both scale their text, and two copies of these numbers
		// would be two panels that disagree about what a zoom level is the
		// first time either is tuned.
		//
		// The floor is where the vendored faces stop being readable and the
		// ceiling is where one line of code is wide enough that reading it
		// becomes scrolling. Both ends stay sharp: a zoom is a font pushed at a
		// size, which imgui rasterises at that size, rather than a stretch of
		// glyphs baked at another one.
		constexpr float ZOOM_MINIMUM = 0.6f;
		constexpr float ZOOM_MAXIMUM = 3.0f;
		constexpr float ZOOM_STEP = 0.1f;
	} // namespace

	void Editor::ApplyZoomWheel(float &zoom) {
		// **Anywhere in the panel, not only over the text.** This asked
		// `IsItemHovered` - the rectangle of the widget submitted last - which
		// in the output panel is the whole list and in the script editor is the
		// code field *only*. So Ctrl+wheel did nothing over the breakpoint
		// gutter beside the code, over the scrollbar, over the tab bar or over
		// the toolbar row, which between them are most of the panel and much of
		// where a pointer actually sits while reading code.
		//
		// **Still hover-guarded**, unlike the keyboard half in
		// `DrawZoomControl`: a wheel belongs to whatever is under the pointer,
		// so scrolling one panel must never resize another. `ChildWindows`
		// because both panels put their content in one.
		if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) || !ImGui::GetIO().KeyCtrl) {
			return;
		}

		// **Nothing has to suppress the scroll that would otherwise go with
		// it.** imgui's `UpdateMouseWheel` returns early while Ctrl is held, so
		// the wheel reaches this and moves no scrollbar - which is why the text
		// zooms in place rather than zooming and running away up the file.
		if (const float wheel = ImGui::GetIO().MouseWheel; wheel != 0.0f) {
			zoom = std::clamp(zoom + wheel * ZOOM_STEP, ZOOM_MINIMUM, ZOOM_MAXIMUM);
		}
	}

	void Editor::DrawZoomControl(float &zoom, const char *what) {
		// The zoom, beside the thing it applies to. A control nobody can find
		// is a control that only exists for people who already knew the wheel
		// did something.
		ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
		ImGui::Text("%.0f%%", static_cast<double>(zoom * 100.0f));
		ImGui::PopStyleColor();

		ImGui::SameLine();
		if (ImGui::SmallButton("-")) {
			zoom = std::clamp(zoom - ZOOM_STEP, ZOOM_MINIMUM, ZOOM_MAXIMUM);
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("+")) {
			zoom = std::clamp(zoom + ZOOM_STEP, ZOOM_MINIMUM, ZOOM_MAXIMUM);
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Reset")) {
			zoom = 1.0f;
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Ctrl+wheel over the %s, Ctrl+ and Ctrl-, Ctrl+0 to reset", what);
		}

		// **Focused rather than hovered, unlike the wheel.** A person reaching
		// for Ctrl+= has their hand on the keyboard and their pointer wherever
		// they left it; requiring them to hover the text as well would make the
		// shortcut work only by accident.
		if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) {
			return;
		}

		// **Three chords for "zoom in", and the shifted one is the one that was
		// missing.** On most layouts `+` *is* Shift and the equals key, so
		// pressing what everybody calls Ctrl-plus reports `Ctrl+Shift+Equal` -
		// and `IsKeyChordPressed` matches modifiers exactly, so a rule listing
		// only `Ctrl+Equal` answers no to the very press it was written for. The
		// keypad has a `+` of its own that needs no shift, which is why it is
		// spelled separately rather than folded in.
		//
		// The old comment here claimed the shift was already handled. It was
		// not: it said requiring the shift would break the obvious press, and
		// then required its absence instead.
		if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Equal) ||
			ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Equal) ||
			ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_KeypadAdd)) {
			zoom = std::clamp(zoom + ZOOM_STEP, ZOOM_MINIMUM, ZOOM_MAXIMUM);
		}

		// The same courtesy for the other direction. `_` is Shift and the minus
		// key, and somebody who has just pressed Ctrl-plus with a finger on
		// shift will press Ctrl-minus with it still there.
		if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Minus) ||
			ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Minus) ||
			ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_KeypadSubtract)) {
			zoom = std::clamp(zoom - ZOOM_STEP, ZOOM_MINIMUM, ZOOM_MAXIMUM);
		}
		if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_0)) {
			zoom = 1.0f;
		}
	}

	bool Editor::OutputSelected(uint64_t serial) const {
		if (OutputAnchor == 0 || OutputHead == 0) {
			return false;
		}
		const uint64_t first = std::min(OutputAnchor, OutputHead);
		const uint64_t last = std::max(OutputAnchor, OutputHead);
		return serial >= first && serial <= last;
	}

	size_t Editor::CopyOutputSelection() {
		std::string text;
		size_t copied = 0;

		for (const Message &message : Output) {
			if (!OutputSelected(message.Serial)) {
				continue;
			}

			// **Only what the filter is showing.** A copy that included hidden
			// lines would hand somebody text they cannot see on screen, and the
			// reason they filtered was to be rid of it.
			const bool isError = message.Level == LogLevel::Error;
			const bool isWarning = message.Level == LogLevel::Warning;
			if (isError ? !ShowErrors : isWarning ? !ShowWarnings : !ShowInfo) {
				continue;
			}
			if (!OutputFilter.empty()) {
				int score = 0;
				if (!FuzzyMatch(OutputFilter, message.Text, score)) {
					continue;
				}
			}

			if (copied != 0) {
				text.push_back('\n');
			}
			text += message.Text;
			copied++;
		}

		if (copied > 0) {
			ImGui::SetClipboardText(text.c_str());
		}
		return copied;
	}

	void Editor::DrawOutput() {
		if (!ShowOutput) {
			return;
		}
		if (FocusOutput > 0) {
			--FocusOutput;
			ImGui::SetNextWindowFocus();
		}

		if (!BeginPanel(OUTPUT, &ShowOutput)) {
			ImGui::End();
			return;
		}

		if (ImGui::SmallButton("Clear")) {
			Output.clear();
			OutputAnchor = 0;
			OutputHead = 0;
		}

		// **Beside Clear, because a control nobody can find is one that only
		// exists for people who already knew the shortcut.** Disabled with
		// nothing picked rather than hidden, so its absence is never the reason
		// somebody thinks the panel cannot copy.
		ImGui::SameLine();
		ImGui::BeginDisabled(OutputAnchor == 0);
		if (ImGui::SmallButton("Copy")) {
			CopyOutputSelection();
		}
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Drag to select lines · Ctrl+C copies · Ctrl+A selects all");
		}

		// **Level toggles rather than a minimum level.** A minimum is the
		// obvious control and it is the wrong one: the thing somebody actually
		// wants is "errors and warnings, without the progress chatter", which a
		// threshold gives, and also "just the warnings", which it cannot.
		ImGui::SameLine();
		ImGui::TextDisabled("|");
		ImGui::SameLine();
		ImGui::Checkbox("info", &ShowInfo);
		ImGui::SameLine();
		ImGui::Checkbox("warnings", &ShowWarnings);
		ImGui::SameLine();
		ImGui::Checkbox("errors", &ShowErrors);

		ImGui::SameLine();
		ImGui::TextDisabled("|");
		ImGui::SameLine();
		DrawZoomControl(OutputZoom, "output");

		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);

		// The same `FuzzyMatch` the explorer, the properties panel and the
		// palette filter with. Three notions of "matches what I typed" in one
		// program is three things to learn.
		TextField("##output-filter", OutputFilter, "filter output");
		const bool filterActive = ImGui::IsItemActive();

		ImGui::Separator();

		if (ImGui::BeginChild("##lines", ImVec2(0, 0), ImGuiChildFlags_None)) {
			// **Monospace, because this is a log.** A stack trace, a table of
			// numbers and a printed table all line up in one and none of them do
			// in a proportional face.
			//
			// **The zoom is the size it is pushed at, and it scales the font
			// rather than the interface.** `Options::Scale` rebuilds every
			// metric in the editor and needs a restart to rasterise the faces at
			// the new size; this is one panel's text, and wanting a bigger stack
			// trace is not wanting a bigger properties panel. The same call the
			// script editor makes, for the reason given on `ScopedFont`.
			const engine::ui::ScopedFont code(
				engine::ui::Typeface::Monospace, engine::ui::TextSize::Small, OutputZoom
			);

			auto &display = OutputRows;
			const uint64_t firstSerial = Output.empty() ? 0 : Output.front().Serial;
			const uint64_t lastSerial = Output.empty() ? 0 : Output.back().Serial;
			const uint8_t levels =
				static_cast<uint8_t>((ShowInfo ? 1 : 0) | (ShowWarnings ? 2 : 0) | (ShowErrors ? 4 : 0));
			const float spacing = ImGui::GetStyle().ItemSpacing.y;
			const auto *font = ImGui::GetFont();
			const float fontSize = ImGui::GetFontSize();
			const uint32_t fontBake = ImGui::GetFontBaked()->BakedId;
			if (!display.Ready || display.First != firstSerial || display.Last != lastSerial ||
				display.Count != Output.size() || display.Filter != OutputFilter ||
				display.Levels != levels || display.Font != font || display.FontSize != fontSize ||
				display.Spacing != spacing || display.FontBake != fontBake) {
				ENGINE_PROFILE("output display index");
				display.Rows.clear();
				display.TotalHeight = 0;
				display.MaximumWidth = 0;
				for (size_t index = 0; index < Output.size(); ++index) {
					const Message &message = Output[index];
					const bool isError = message.Level == LogLevel::Error;
					const bool isWarning = message.Level == LogLevel::Warning;

					if (isError ? !ShowErrors : isWarning ? !ShowWarnings : !ShowInfo) {
						continue;
					}

					if (!OutputFilter.empty()) {
						int score = 0;
						if (!FuzzyMatch(OutputFilter, message.Text, score)) {
							continue;
						}
					}

					const ImVec2 extent = ImGui::CalcTextSize(message.Text.c_str(), nullptr, false);
					display.Rows.push_back({index, 0, extent.y});
					display.MaximumWidth = std::max(display.MaximumWidth, extent.x);
				}
				display.First = firstSerial;
				display.Last = lastSerial;
				display.Count = Output.size();
				display.Filter = OutputFilter;
				display.Levels = levels;
				display.Font = font;
				display.FontBake = fontBake;
				display.FontSize = fontSize;
				display.Spacing = spacing;
				display.Ready = true;
				display.LayoutReady = false;
			}
			const size_t shown = display.Rows.size();
			ImGuiWindow *window = ImGui::GetCurrentWindow();
			const float originY = ImGui::GetCursorScreenPos().y;
			const float originLocalY = ImGui::GetCursorPosY();
			if (!display.LayoutReady || display.LayoutOrigin != originY) {
				// Match ItemSize's screen-coordinate rounding, including fractional
				// spacing and rows above the viewport after scrolling.
				float cursor = originY;
				for (auto &row : display.Rows) {
					row.Offset = cursor - originY;
					cursor = std::trunc(cursor + row.Height + spacing);
				}
				display.TotalHeight = cursor - originY;
				display.LayoutOrigin = originY;
				display.LayoutReady = true;
			}
			const float clipFirst = window->ClipRect.Min.y - originY - spacing;
			const float clipEnd = window->ClipRect.Max.y - originY + spacing;
			auto begin = std::lower_bound(
				display.Rows.begin(),
				display.Rows.end(),
				clipFirst,
				[spacing](const auto &row, float position) {
					return row.Offset + row.Height + spacing < position;
				}
			);
			auto end =
				std::upper_bound(begin, display.Rows.end(), clipEnd, [](float position, const auto &row) {
					return position < row.Offset;
				});
			const auto &context = *GImGui;
			const bool navigation = context.NavWindow != nullptr &&
									context.NavWindow->RootWindowForNav == window->RootWindowForNav &&
									(context.NavMoveScoringItems || context.NavInitRequest);
			if (navigation) {
				// ItemAdd scores navigation before clipping. Rare keyboard moves
				// need offscreen candidates, including variable-height successors.
				begin = display.Rows.begin();
				end = display.Rows.end();
			}
			auto focused = display.Rows.end();
			if (!navigation && context.NavId != 0 && window->NavLastIds[0] == context.NavId) {
				// Keep the focused item alive after scrolling it out of view, as
				// ImGuiListClipper does, without submitting the intervening rows.
				const float focusY = window->Pos.y + window->NavRectRel[0].GetCenter().y - originY;
				focused = std::lower_bound(
					display.Rows.begin(),
					display.Rows.end(),
					focusY,
					[spacing](const auto &row, float position) {
						return row.Offset + row.Height + spacing < position;
					}
				);
			}
			const auto submit = [&](const auto &row) {
				const Message &message = Output[row.MessageIndex];
				ImGui::SetCursorPosY(originLocalY + row.Offset);
				const bool isError = message.Level == LogLevel::Error;
				const bool isWarning = message.Level == LogLevel::Warning;

				const unsigned int colour = isError		? engine::ui::ErrorColour()
											: isWarning ? engine::ui::WarningColour()
														: 0u;

				if (colour != 0u) {
					ImGui::PushStyleColor(ImGuiCol_Text, colour);
				}

				// **A `Selectable` rather than text, so a line can be picked.**
				// It spans the width of the panel, which is what a log wants
				// anyway: clicking anywhere on the row selects it rather than
				// only where the glyphs happen to reach.
				//
				// `AllowOverlap` so the drag below sees the row under the
				// pointer rather than only the one the press started on.
				ImGui::PushID(static_cast<int>(message.Serial));
				const ImVec2 textPosition = ImGui::GetCursorScreenPos();
				ImGui::Selectable(
					"##line",
					OutputSelected(message.Serial),
					ImGuiSelectableFlags_AllowOverlap,
					ImVec2(0, row.Height)
				);
				if (ImGui::IsItemVisible()) {
					// Log text is data, so ImGui's ## label syntax must not hide it.
					ImGui::GetWindowDrawList()->AddText(
						textPosition,
						ImGui::GetColorU32(ImGuiCol_Text),
						message.Text.data(),
						message.Text.data() + message.Text.size()
					);
				}

				if (ImGui::IsItemClicked()) {
					// Shift extends from wherever the last press was, which is
					// what every list in every program does.
					OutputHead = message.Serial;
					if (!ImGui::GetIO().KeyShift) {
						OutputAnchor = message.Serial;
					}
				}
				if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
					OutputAnchor != 0) {
					// The drag. Moving the head rather than the anchor is what
					// lets a selection run upwards as readily as down.
					OutputHead = message.Serial;
				}
				ImGui::PopID();

				if (colour != 0u) {
					ImGui::PopStyleColor();
				}
			};
			if (focused < begin) submit(*focused);
			for (auto row = begin; row != end; ++row)
				submit(*row);
			if (focused != display.Rows.end() && focused >= end) submit(*focused);
			if (!display.Rows.empty()) {
				// Submit the skipped extent too. This preserves scroll ranges, the
				// following filter footer and the last-row tail target.
				ImGui::SetCursorPosY(originLocalY + display.TotalHeight - spacing);
				ImGui::Dummy(ImVec2(display.MaximumWidth, 0));
				// SetScrollHereY uses the last item's original end, not its rounded
				// next cursor. Restore it as ImGui's list clipper does after seeking.
				const auto &last = display.Rows.back();
				window->DC.CursorPosPrevLine.y = originY + last.Offset;
				window->DC.PrevLineSize.y = last.Height;
			}

			// **Says what is hidden, not just what is shown.** A filtered log
			// that reports only its visible count looks like a log that lost
			// the line somebody is hunting for.
			if (shown != Output.size()) {
				ImGui::TextDisabled(
					"- %zu of %zu lines, %zu hidden by the filter",
					shown,
					Output.size(),
					Output.size() - shown
				);
			}

			// Pinned to the bottom while the view is already there, and left
			// alone when it is not. Scrolling up to read an error and being
			// yanked back down by the next line is the thing that makes an
			// output panel useless.
			//
			// **Read before the wheel is consumed below.** Ctrl+wheel must not
			// also scroll the log, and imgui has already applied it to this
			// child by the time the panel sees it - so a zoom that left the
			// view where it was is one the person has to scroll back from.
			const bool pinned = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
			if (pinned) {
				ImGui::SetScrollHereY(1.0f);
			}
		}
		ImGui::EndChild();

		// The wheel belongs over the lines rather than over the toolbar, so it
		// is read against the child that holds them.
		ApplyZoomWheel(OutputZoom);

		// Ctrl+C and Ctrl+A, while the panel has focus.
		//
		// **Not guarded on hovering**, unlike the wheel: somebody who has just
		// dragged a selection has their hand on the keyboard and their pointer
		// wherever the drag ended, which may be outside the panel entirely.
		if (!filterActive && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) {
			if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) {
				CopyOutputSelection();
			}
			if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A) && !Output.empty()) {
				OutputAnchor = Output.front().Serial;
				OutputHead = Output.back().Serial;
			}
		}

		ImGui::End();
	}

	void Editor::DrawStatusBar() {
		ImGuiViewport *viewport = ImGui::GetMainViewport();

		// **A side bar, for `DrawToolbar`'s reason and after the same bug.**
		// Positioning an ordinary window at the bottom of the work area puts it
		// under a dockspace covering that same rectangle, and
		// `NoBringToFrontOnFocus` then guarantees a docked panel wins. The strip
		// was submitted every frame, with correct numbers in it, and could not
		// be seen. `BeginViewportSideBar` reserves the row instead, so the
		// dockspace is laid out around it rather than over it.
		const float height = ImGui::GetFrameHeight();

		constexpr ImGuiWindowFlags FLAGS = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
										   ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
										   ImGuiWindowFlags_NoScrollbar;

		if (!ImGui::BeginViewportSideBar("##status", viewport, ImGuiDir_Down, height, FLAGS)) {
			ImGui::End();
			return;
		}

		// **How many scenes are live, not "the" mode.** With runs per world the
		// status bar cannot name one, and naming the focused viewport's would
		// hide a scene running behind you. A count is the honest summary; the
		// toolbar and the Worlds panel say which.
		const size_t live = Runs.size();
		const std::string state = live == 0	  ? std::string("Edit")
								  : live == 1 ? std::string(Describe(Runs.front().Mode)) + " (1 scene)"
											  : std::to_string(live) + " scenes running";

		const engine::render::FrameResult current = FocusedViewport < ViewportResults.size()
														? ViewportResults[FocusedViewport]
														: engine::render::FrameResult{};
		StatusBar.Refresh(
			ImGui::GetTime(),
			FocusedViewport,
			static_cast<uint32_t>(std::max(std::lround(ImGui::GetIO().Framerate), 0l)),
			current.DrawCalls,
			current.Triangles,
			current.Culled
		);
		// Render rate is Studio's own loop; the simulation rate belongs to the
		// focused viewport's world and only exists while that world runs.
		const WorldId focusedWorld = ViewportWorld(FocusedViewport);
		if (focusedWorld.IsValid())
			StatusBar.Simulation.Sample(
				ImGui::GetTime(), Universe->StatisticsOf(focusedWorld).Ticks, focusedWorld.Index
			);
		char simulation[32] = "sim stopped";
		if (focusedWorld.IsValid() && ModeOf(focusedWorld) != RunMode::Edit) {
			if (StatusBar.Simulation.Valid)
				std::snprintf(
					simulation,
					sizeof(simulation),
					"sim %.0f tps",
					static_cast<double>(StatusBar.Simulation.Rate)
				);
			else
				std::snprintf(simulation, sizeof(simulation), "sim measuring");
		}
		// Decoupled, the loop runs faster than frames are presented, so the
		// line shows the same three rates as Settings > Decoupled Display:
		// presented frames, loop iterations and world ticks.
		if (DecoupledDisplay && !Settings.Headless)
			ImGui::Text(
				"%s  |  render %.0f fps | decoupled %.0f fps | sim %.0f Hz  |  %u draw calls, %llu "
				"triangles, "
				"%u culled",
				state.c_str(),
				Rates.PresentHz,
				Rates.LoopHz,
				Rates.SimulationHz,
				StatusBar.DrawCalls,
				static_cast<unsigned long long>(StatusBar.Triangles),
				StatusBar.Culled
			);
		else
			ImGui::Text(
				"%s  |  render %u fps  |  %s  |  %u draw calls, %llu triangles, %u culled",
				state.c_str(),
				StatusBar.FramesPerSecond,
				simulation,
				StatusBar.DrawCalls,
				static_cast<unsigned long long>(StatusBar.Triangles),
				StatusBar.Culled
			);

		// **What is selected, which the explorer cannot say while you are
		// looking at the viewport.** It is the one fact about the current state
		// that has no other home once the eye is in the centre panel - the
		// explorer has it, and the explorer is the panel you are not reading.
		//
		// Drawn from the store every frame rather than from a cached name,
		// because a cached one is wrong for a frame after a rename and one
		// frame is enough to see.
		ImGui::SameLine();
		ImGui::TextDisabled("|");
		ImGui::SameLine();

		if (Selection.empty()) {
			ImGui::TextDisabled("nothing selected");
		} else if (Selection.size() > 1) {
			ImGui::Text("%zu selected", Selection.size());
		} else {
			const Entity only = Selection.front();
			Universe->Enter(SelectionWorld, [&](Store &store) {
				if (!store.Alive(only)) {
					ImGui::TextDisabled("selection is gone");
					return;
				}

				const engine::ecs::ClassId klass = store.ClassOf(only);
				const Name named = store.InstanceNameOf(only);
				if (klass.IsValid()) {
					ImGui::Text(
						"%s (%s)",
						named.IsValid() ? Label(named) : "?",
						Label(engine::ecs::Classes::Describe(klass).Name)
					);
				} else {
					ImGui::TextUnformatted(named.IsValid() ? Label(named) : "?");
				}
			});
		}

		ImGui::End();
	}

	namespace {
		// What each dialog lists. **From `game`'s own constants rather than
		// written out**, because the reader refuses a `<World>` where a `<Game>`
		// belongs and a browser offering the wrong one would be offering a file
		// that cannot load.
		const std::vector<std::string> GAME_FILES{
			std::string(engine::game::GAME_EXTENSION), std::string(engine::game::UNIVERSE_EXTENSION)
		};
		const std::vector<std::string> WORLD_FILES{std::string(engine::game::WORLD_EXTENSION)};
		const std::vector<std::string> UNIVERSE_FILES{std::string(engine::game::UNIVERSE_EXTENSION)};
		const std::vector<std::string> ZIP_FILES{".zip"};

	} // namespace

	void Editor::DrawRojoSync() {
		if (!ShowRojoSync) {
			return;
		}
		if (!BeginPanel(ROJO_SYNC, &ShowRojoSync)) {
			ImGui::End();
			return;
		}

		ImGui::TextWrapped(
			"Sync a Rojo project into the active world, or sync a "
			"universe containing multiple worlds."
		);
		ImGui::SeparatorText("Project");
		ImGui::InputTextWithHint(
			"##rojo-project", "path to default.project.json", RojoProjectPath, sizeof(RojoProjectPath)
		);
		ImGui::Checkbox("Roblox", &RojoThroughRoblox);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Run through the Roblox translator: import a place first, lint every script");
		}
		if (RojoThroughRoblox) {
			ImGui::InputTextWithHint(
				"##rojo-base-place",
				"optional .rbxl place imported first",
				RojoBasePlace,
				sizeof(RojoBasePlace)
			);
		}
		if (ImGui::Button("Sync Project")) {
			const std::filesystem::path path(RojoProjectPath);
			std::error_code error;
			if (!std::filesystem::is_regular_file(path, error)) {
				Say("Rojo project does not exist: " + path.string(), LogLevel::Warning);
			} else if (RojoThroughRoblox) {
				SyncRojoThroughRoblox(path);
			} else {
				SyncRojo(path);
			}
		}

		ImGui::SeparatorText("Universe");
		ImGui::InputTextWithHint(
			"##rojo-universe", "path to main.universe.json", RojoUniversePath, sizeof(RojoUniversePath)
		);
		if (ImGui::Button("Sync Universe")) {
			const std::filesystem::path path(RojoUniversePath);
			std::error_code error;
			if (!std::filesystem::is_regular_file(path, error)) {
				Say("Rojo universe does not exist: " + path.string(), LogLevel::Warning);
			} else {
				SyncRojoWorlds(path);
			}
		}

		ImGui::End();
	}

	void Editor::DrawClientSettings() {
		if (!ShowClientSettings) {
			return;
		}

		const WorldId playing = ViewportWorld(FocusedViewport);
		if (ModeOf(playing) != RunMode::Play) {
			ShowClientSettings = false;
			return;
		}

		const ImGuiViewport *viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2{0.5f, 0.5f});
		ImGui::SetNextWindowSize(ImVec2{390.0f, 0.0f}, ImGuiCond_Always);
		if (!BeginPanel(
				"Client Settings",
				&ShowClientSettings,
				ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
					ImGuiWindowFlags_AlwaysAutoResize
			)) {
			ImGui::End();
			return;
		}

		ImGui::TextUnformatted("These presentation changes apply to Play immediately.");
		ImGui::Separator();
		ImGui::Checkbox("EditableMesh updates", &ClientSettings.EnableEditableMeshes);
		ImGui::Checkbox("EditableImage updates", &ClientSettings.EnableEditableImages);
		ImGui::Checkbox("Particles", &ClientSettings.EnableParticles);
		ImGui::Checkbox("Post-processing", &ClientSettings.EnablePostProcessing);

		WorldRun *run = RunOwning(playing);
		std::vector<engine::gui::SettingsMenuAction> scriptActions;
		if (run != nullptr) {
			Universe->Enter(run->World, [&](Store &store) {
				const auto actions = engine::gui::SettingsMenuActionsOf(store);
				scriptActions.assign(actions.begin(), actions.end());
			});
		}
		if (!scriptActions.empty()) {
			ImGui::SeparatorText("Game");
			for (const engine::gui::SettingsMenuAction &action : scriptActions) {
				ImGui::PushID(action.Id.Text().data());
				if (ImGui::Button(action.Label.c_str(), ImVec2{-1.0f, 0.0f}) && run->Runtime != nullptr) {
					run->Runtime->DeliverSettingsMenuAction(action.Id);
				}
				ImGui::PopID();
			}
		}
		ImGui::Separator();

		if (ImGui::Button("Resume", ImVec2{120.0f, 0.0f})) {
			ShowClientSettings = false;
		}
		ImGui::SameLine();
		if (ImGui::Button("Stop Play", ImVec2{120.0f, 0.0f})) {
			ShowClientSettings = false;
			SetRunMode(playing, RunMode::Edit);
		}

		ImGui::End();
	}

	void Editor::DrawDialogs() {
		PumpWorldImport();
		if (PendingDestructiveAction != DestructiveAction::None) {
			ImGui::OpenPopup("Unsaved Changes");
			if (ImGui::BeginPopupModal("Unsaved Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
				const char *what =
					PendingDestructiveAction == DestructiveAction::NewGame	  ? "starting a new game"
					: PendingDestructiveAction == DestructiveAction::OpenGame ? "opening another game"
																			  : "exiting";
				ImGui::Text("Save changes before %s?", what);
				const Availability saveable = Operators.Available(Action::Save);
				ImGui::BeginDisabled(!saveable.Ready);
				if (ImGui::Button("Save")) {
					ImGui::CloseCurrentPopup();
					SaveThenExecuteDestructiveAction();
				}
				ImGui::EndDisabled();
				if (!saveable.Ready && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("%s", saveable.Reason.c_str());
				}
				ImGui::SameLine();
				if (ImGui::Button("Discard")) {
					ImGui::CloseCurrentPopup();
					ExecuteDestructiveAction();
				}
				ImGui::SameLine();
				if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
					PendingDestructiveAction = DestructiveAction::None;
					PendingDestructivePath.clear();
					ImGui::CloseCurrentPopup();
				}
				ImGui::EndPopup();
			}
			// Resume any interrupted dialog on the next frame.
			return;
		}
		bool exportDestinationRequested = false;
		// **One modal shape for five questions, because they are one question.**
		// Every dialog here asks for a path or a name and then does something
		// with it; five hand-written popups would be five places for the Enter
		// key to behave differently.
		if (AskingSaveAs && ConfirmOverwritePath.empty()) {
			ImGui::OpenPopup("Save Game As");
		}
		if (AskingOpen) {
			ImGui::OpenPopup("Open Game");
		}
		if (AskingUniverseLoadPermissions) {
			ImGui::OpenPopup("Load Universe");
		}
		if (AskingExport) {
			ImGui::OpenPopup("Export");
		}
		if (AskingExportDestination) {
			ImGui::OpenPopup("Export Destination");
		}
		if (AskingExportPreflight) {
			ImGui::OpenPopup("Export Preflight");
		}
		if (ExportInProgress()) {
			ImGui::OpenPopup("Export Progress");
		}
		if (WorldImportInProgress()) {
			ImGui::OpenPopup("Import World Progress");
		}
		if (AskingImport) {
			ImGui::OpenPopup("Import World");
		}
		if (AskingImportUniverse) {
			ImGui::OpenPopup("Import Universe");
		}
		if (AskingNewWorld) {
			ImGui::OpenPopup("New World");
		}
		if (AskingRenameWorld) {
			ImGui::OpenPopup("Rename Scene");
		}

		if (engine::ui::FilePrompt("Save Game As", PathBuffer, "Save", GAME_FILES, false)) {
			// A bare name gets the game extension, or Open's filter would
			// never show the file it just wrote.
			std::filesystem::path path(PathBuffer);
			if (path.extension().empty()) {
				path += std::string(engine::game::GAME_EXTENSION);
			}
			std::error_code ignored;
			const bool replaces = path != GamePath && std::filesystem::exists(path, ignored);
			if (replaces) {
				ConfirmOverwritePath = path;
			} else if (SaveGame(path)) {
				AskingSaveAs = false;
				ResumeAfterSave();
			}
			// A failed save keeps the prompt up, with the reason in Output,
			// so the path can be corrected instead of typed again.
		} else if (AskingSaveAs && !ImGui::IsPopupOpen("Save Game As") && ConfirmOverwritePath.empty()) {
			// Closed without saving, so whatever waited on the save is off.
			AskingSaveAs = false;
			AfterSaveAction = DestructiveAction::None;
			AfterSavePath.clear();
		}

		if (!ConfirmOverwritePath.empty()) {
			ImGui::OpenPopup("Replace File");
		}
		if (ImGui::BeginPopupModal("Replace File", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
			ImGui::Text("%s already exists. Replace it?", ConfirmOverwritePath.filename().string().c_str());
			ImGui::TextDisabled("%s", ConfirmOverwritePath.string().c_str());
			if (ImGui::Button("Replace")) {
				const std::filesystem::path path = std::move(ConfirmOverwritePath);
				ConfirmOverwritePath.clear();
				if (SaveGame(path)) {
					AskingSaveAs = false;
					ImGui::CloseCurrentPopup();
					ResumeAfterSave();
				} else {
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
				ConfirmOverwritePath.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		if (engine::ui::FilePrompt("Open Game", PathBuffer, "Open", GAME_FILES, true)) {
			const std::filesystem::path path(PathBuffer);
			RequestDestructiveAction(DestructiveAction::OpenGame, path);
			AskingOpen = false;
		} else if (!ImGui::IsPopupOpen("Open Game")) {
			AskingOpen = false;
		}

		ImGui::SetNextWindowSize(
			ImVec2(engine::ui::Scaled(660.0f), engine::ui::Scaled(460.0f)), ImGuiCond_Appearing
		);
		if (ImGui::BeginPopupModal("Load Universe", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
			const engine::game::GameInfo &info = PendingUniverseOpenInfo;
			const char *scope = UniverseLoadScope == 0
									? "All worlds"
									: Label(info.Worlds[UniverseLoadScope - 1], "Unnamed world");
			ImGui::SetNextItemWidth(engine::ui::Scaled(240.0f));
			if (ImGui::BeginCombo("Scope", scope)) {
				if (ImGui::Selectable("All worlds", UniverseLoadScope == 0)) {
					UniverseLoadScope = 0;
				}
				for (size_t index = 0; index < info.Worlds.size(); index++) {
					const bool selected = UniverseLoadScope == index + 1;
					if (ImGui::Selectable(Label(info.Worlds[index], "Unnamed world"), selected)) {
						UniverseLoadScope = index + 1;
					}
				}
				ImGui::EndCombo();
			}

			if (ImGui::BeginTabBar("##universe-load-tabs")) {
				if (ImGui::BeginTabItem("General")) {
					ImGui::Text("Name: %s", Label(info.Name, "Universe"));
					ImGui::Text("Worlds: %zu", info.Worlds.size());
					ImGui::Text(
						"Discovery: %s", info.RecursiveWorldDiscovery ? "recursive" : "listed files only"
					);
					ImGui::TextDisabled("Recursive discovery does not follow symbolic links.");
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Assets")) {
					if (info.Assets.empty()) {
						ImGui::TextDisabled("No local processed asset store is declared.");
					} else {
						ImGui::TextWrapped("Local processed assets: %s", info.Assets.string().c_str());
					}
					if (UniverseLoadScope != 0) {
						ImGui::TextDisabled("This world inherits the universe asset store.");
					}
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Permissions")) {
					if (info.HttpEnabled) {
						ImGui::Checkbox("Allow HTTP content access", &AllowUniverseHttp);
						ImGui::TextDisabled("Off keeps every declared CDN disconnected.");
					} else {
						ImGui::TextDisabled("This universe requests no HTTP access.");
					}
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("CDN")) {
					if (info.Cdns.empty()) {
						ImGui::TextDisabled("No remote content origins are declared.");
					}
					for (const engine::game::UniverseCdn &cdn : info.Cdns) {
						ImGui::BulletText("%s: %s", cdn.Name.c_str(), cdn.Location.c_str());
					}
					if (UniverseLoadScope != 0 && !info.Cdns.empty()) {
						ImGui::TextDisabled("This world inherits the universe CDN list.");
					}
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Misc")) {
					ImGui::TextWrapped("Manifest: %s", PendingUniverseOpenPath.string().c_str());
					ImGui::TextWrapped(
						"Publisher: %s",
						info.PublisherKey.empty() ? "not declared" : info.PublisherKey.c_str()
					);
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}

			ImGui::Separator();
			if (ImGui::Button("Load")) {
				ImGui::CloseCurrentPopup();
				AcceptUniverseOpen();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
				AskingUniverseLoadPermissions = false;
				PendingUniverseOpenPath.clear();
				PendingUniverseOpenInfo = engine::game::GameInfo{};
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		ImGui::SetNextWindowSize(ImVec2(engine::ui::Scaled(560.0f), 0.0f), ImGuiCond_Appearing);
		if (ImGui::BeginPopupModal(
				"Export", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
			)) {
			const char *selectedProduct =
				ExportChoices.Product == engine::game::ExportProduct::WorldFile ? "World file (.aworld)"
				: ExportChoices.Product == engine::game::ExportProduct::UniverseFolder
					? "Universe folder (.auniverse)"
					: "Project ZIP (.zip)";
			if (ImGui::BeginCombo("Product", selectedProduct)) {
				for (const engine::game::ExportProduct product : {
						 engine::game::ExportProduct::WorldFile,
						 engine::game::ExportProduct::UniverseFolder,
						 engine::game::ExportProduct::ProjectZip,
					 }) {
					const char *label = product == engine::game::ExportProduct::WorldFile
											? "World file (.aworld)"
										: product == engine::game::ExportProduct::UniverseFolder
											? "Universe folder (.auniverse)"
											: "Project ZIP (.zip)";
					const bool selected = ExportChoices.Product == product;
					if (ImGui::Selectable(label, selected)) {
						ExportChoices.Product = product;
						ExportChoices.IncludeProcessedAssets =
							product == engine::game::ExportProduct::ProjectZip;
						ExportChoices.RequireCompleteCatalogue =
							product == engine::game::ExportProduct::ProjectZip;
						ExportChoices.Reproducible = product == engine::game::ExportProduct::ProjectZip;
						ExportChoices.IncludePublicCdns = false;
						ExportChoices.Delivery = engine::game::ProjectDeliveryPreference::Relay;
						PathBuffer = (product == engine::game::ExportProduct::WorldFile
										  ? std::string(Label(Universe->NameOf(Active), "World"))
										  : std::string(Label(GameName, "Game"))) +
									 engine::game::ExtensionOf(product);
					}
				}
				ImGui::EndCombo();
			}
			if (ExportChoices.Product == engine::game::ExportProduct::WorldFile) {
				ImGui::TextWrapped(
					"Active world only. Universe settings, other worlds, "
					"and deployment settings are not "
					"included."
				);
			} else if (ExportChoices.Product == engine::game::ExportProduct::UniverseFolder) {
				ImGui::TextWrapped(
					"Editable manifest with sibling worlds and assets. "
					"Move the files and folders together."
				);
			} else {
				ImGui::TextWrapped(
					"One portable server package with a complete signed "
					"processed catalogue."
				);
			}

			const bool projectZip = ExportChoices.Product == engine::game::ExportProduct::ProjectZip;
			const bool worldFile = ExportChoices.Product == engine::game::ExportProduct::WorldFile;
			ImGui::BeginDisabled(projectZip);
			ImGui::Checkbox("Include processed assets", &ExportChoices.IncludeProcessedAssets);
			ImGui::EndDisabled();
			ImGui::Checkbox("Include raw authoring files", &ExportChoices.IncludeRawAuthoring);
			ImGui::BeginDisabled(worldFile);
			ImGui::Checkbox("Include public CDN configuration", &ExportChoices.IncludePublicCdns);
			ImGui::EndDisabled();
			ImGui::BeginDisabled(!ExportChoices.IncludePublicCdns);
			ImGui::Checkbox("Validate CDN configuration", &ExportChoices.ValidateCdnConfiguration);
			ImGui::Checkbox("Check remote reachability", &ExportChoices.CheckRemoteReachability);
			ImGui::EndDisabled();
			ImGui::BeginDisabled(projectZip);
			ImGui::Checkbox("Require every catalogue asset", &ExportChoices.RequireCompleteCatalogue);
			ImGui::EndDisabled();
			if (projectZip) {
				int delivery =
					ExportChoices.Delivery == engine::game::ProjectDeliveryPreference::Relay ? 0 : 1;
				ImGui::RadioButton("Relay", &delivery, 0);
				ImGui::SameLine();
				ImGui::RadioButton("Redirect", &delivery, 1);
				ExportChoices.Delivery = delivery == 0 ? engine::game::ProjectDeliveryPreference::Relay
													   : engine::game::ProjectDeliveryPreference::Redirect;
				ImGui::BeginDisabled();
				ImGui::Checkbox("Reproducible archive", &ExportChoices.Reproducible);
				ImGui::EndDisabled();
			}
			ImGui::Checkbox("Replace existing output", &ExportChoices.ReplaceExisting);

			ImGui::Separator();
			if (ImGui::Button("Choose Destination...")) {
				AskingExport = false;
				AskingExportDestination = true;
				exportDestinationRequested = true;
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
				AskingExport = false;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		const std::vector<std::string> &exportFiles =
			ExportChoices.Product == engine::game::ExportProduct::WorldFile		   ? WORLD_FILES
			: ExportChoices.Product == engine::game::ExportProduct::UniverseFolder ? UNIVERSE_FILES
																				   : ZIP_FILES;
		if (engine::ui::FilePrompt("Export Destination", PathBuffer, "Preflight", exportFiles, false)) {
			engine::game::ProjectValidationReport requestReport;
			PreparedExportRequest =
				BuildExportRequest(std::filesystem::path(PathBuffer), ExportChoices, requestReport);
			AskingExportDestination = false;
			if (PreparedExportRequest) {
				PreparedExportPreflight =
					PreflightExport(*PreparedExportRequest, *Universe, Content, ContentClient.get(), Active);
				AskingExportPreflight = true;
			} else if (!requestReport.Findings.empty()) {
				Say("export request: " + requestReport.Findings.front().Explanation, LogLevel::Error);
				AskingExport = true;
			}
		} else if (AskingExportDestination && !exportDestinationRequested &&
				   !ImGui::IsPopupOpen("Export Destination")) {
			AskingExportDestination = false;
		}

		ImGui::SetNextWindowSize(
			ImVec2(engine::ui::Scaled(680.0f), engine::ui::Scaled(540.0f)), ImGuiCond_Appearing
		);
		if (ImGui::BeginPopupModal("Export Preflight", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
			const ExportPreflight &preflight = PreparedExportPreflight;
			ImGui::Text("Product: %s", engine::game::ExtensionOf(preflight.Request.Product));
			ImGui::TextWrapped("Destination: %s", preflight.Request.Destination.string().c_str());
			ImGui::Text(
				"Worlds: %llu local, %llu remote",
				static_cast<unsigned long long>(preflight.LocalWorlds),
				static_cast<unsigned long long>(preflight.RemoteWorlds)
			);
			ImGui::Text(
				"Processed assets: %llu, %llu bytes",
				static_cast<unsigned long long>(preflight.ProcessedAssets),
				static_cast<unsigned long long>(preflight.ProcessedBytes)
			);
			ImGui::Text("Publisher key: %s", preflight.PublisherKeyValid ? "valid" : "missing or invalid");
			ImGui::Text("Public HTTP: %s", preflight.PublicHttpIncluded ? "included" : "not included");
			ImGui::SeparatorText("Content source order");
			if (preflight.EffectiveSources.empty()) {
				ImGui::TextDisabled("No content sources included.");
			}
			for (size_t index = 0; index < preflight.EffectiveSources.size(); index++) {
				const engine::delivery::Source &source = preflight.EffectiveSources[index];
				ImGui::Text("%zu. %s: %s", index + 1, source.Name.c_str(), source.Location.c_str());
			}
			ImGui::SeparatorText("Findings");
			if (preflight.Validation.Findings.empty()) {
				ImGui::TextUnformatted("Ready to export.");
			}
			for (const engine::game::ProjectValidationFinding &finding : preflight.Validation.Findings) {
				const char *severity =
					finding.Severity == engine::game::ProjectFindingSeverity::Error		? "error"
					: finding.Severity == engine::game::ProjectFindingSeverity::Warning ? "warning"
																						: "skipped";
				ImGui::TextWrapped("%s [%s] %s", severity, finding.Code.c_str(), finding.Explanation.c_str());
			}

			ImGui::Separator();
			ImGui::BeginDisabled(!preflight.Validation.Passed());
			if (ImGui::Button("Export")) {
				const ExportRequest request = preflight.Request;
				AskingExportPreflight = false;
				PreparedExportRequest.reset();
				ImGui::CloseCurrentPopup();
				BeginExport(request);
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::Button("Back")) {
				AskingExportPreflight = false;
				AskingExport = true;
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
				AskingExportPreflight = false;
				PreparedExportRequest.reset();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		ImGui::SetNextWindowSize(ImVec2(engine::ui::Scaled(460.0f), 0.0f), ImGuiCond_Appearing);
		if (ImGui::BeginPopupModal(
				"Export Progress",
				nullptr,
				ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
			)) {
			if (!ExportInProgress()) {
				ImGui::CloseCurrentPopup();
			} else {
				ImGui::Text("Phase: %s", Describe(CurrentExportPhase()));
				if (ExportAssetGrounding.State == AssetGroundingState::Fetching &&
					!ExportAssetGrounding.Requests.empty()) {
					const float fraction = static_cast<float>(ExportAssetGrounding.Completed) /
										   static_cast<float>(ExportAssetGrounding.Requests.size());
					ImGui::ProgressBar(fraction, ImVec2(-1.0f, 0.0f));
				}
				if (ImGui::Button("Cancel")) {
					CancelExport();
					Say("export cancelled", LogLevel::Warning);
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::EndPopup();
		}

		ImGui::SetNextWindowSize(ImVec2(engine::ui::Scaled(460.0f), 0.0f), ImGuiCond_Appearing);
		if (ImGui::BeginPopupModal(
				"Import World Progress",
				nullptr,
				ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
			)) {
			if (!WorldImportInProgress()) {
				ImGui::CloseCurrentPopup();
			} else {
				const auto phase = ActiveWorldImportPhase.load(std::memory_order_relaxed);
				const char *label = "reading world";
				switch (phase) {
				case engine::game::WorldImportPhase::Read:
					label = "reading world";
					break;
				case engine::game::WorldImportPhase::Decode:
					label = "decoding XML";
					break;
				case engine::game::WorldImportPhase::Build:
					label = "building world";
					break;
				case engine::game::WorldImportPhase::Encode:
					label = "preparing transfer";
					break;
				case engine::game::WorldImportPhase::Commit:
					label = "installing world";
					break;
				}
				ImGui::TextUnformatted(label);
				ImGui::ProgressBar(WorldImportFraction.load(std::memory_order_relaxed), ImVec2(-1.0f, 0.0f));
			}
			ImGui::EndPopup();
		}

		if (engine::ui::FilePrompt("Import Universe", PathBuffer, "Import", GAME_FILES, true)) {
			ImportUniverseFile(std::filesystem::path(PathBuffer));
			AskingImportUniverse = false;
		} else if (!ImGui::IsPopupOpen("Import Universe")) {
			AskingImportUniverse = false;
		}

		if (engine::ui::FilePrompt("Import World", PathBuffer, "Import", WORLD_FILES, true)) {
			ImportWorldFile(std::filesystem::path(PathBuffer));
			AskingImport = false;
		} else if (!ImGui::IsPopupOpen("Import World")) {
			AskingImport = false;
		}

		// Factory replacement can cancel the request outside an ImGui frame.
		if (!AskingRenameWorld && ImGui::BeginPopupModal("Rename Scene")) {
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		if (PathPrompt("Rename Scene", "Name", NameBuffer, "Rename")) {
			PendingRenameWorld = RenamingWorld;
			PendingRenameTo = NameBuffer;
			AskingRenameWorld = false;
		} else if (!ImGui::IsPopupOpen("Rename Scene")) {
			AskingRenameWorld = false;
		}

		if (PathPrompt(
				"New World", "Name", NameBuffer, "Create", &NewWorldError, [this]() -> std::string_view {
					if (NameBuffer.empty()) {
						return "Enter a world name.";
					}
					if (Universe->Find(Name(NameBuffer)).IsValid()) {
						return "A world with this name already exists.";
					}
					const WorldId created = AddWorld(Name(NameBuffer));
					if (!created.IsValid()) {
						return "Could not create the world.";
					}
					Active = created;
					SelectionWorld = created;
					ClearSelection();
					Say("added world '" + NameBuffer + "'");
					return {};
				}
			)) {
			AskingNewWorld = false;
		} else if (!ImGui::IsPopupOpen("New World")) {
			AskingNewWorld = false;
		}

		// Let the current modal finish before asking to discard its work.
		if (QuitRequested && PendingDestructiveAction == DestructiveAction::None &&
			ImGui::GetTopMostPopupModal() == nullptr) {
			QuitRequested = false;
			RequestDestructiveAction(DestructiveAction::Exit);
		}
	}
} // namespace studio
