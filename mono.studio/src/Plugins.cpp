#include "DataFactoryHost.hpp"
#include "GuiInputText.hpp"
#include "PluginImageGraph.hpp"
#include "PluginSurfaceInternal.hpp"
#include "ScriptEdits.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/assets/TexturePixel.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/Typing.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/interface/ViewportFrames.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/ui/Fonts.hpp>
#include <engine/ui/GuiPainter.hpp>
#include <engine/ui/Metrics.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <span>
#include <sstream>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/Plugins.hpp>
#include <studio/TeamCreate.hpp>
#include <tuple>
#include <unordered_map>

namespace studio {

	using engine::ecs::Entity;
	using engine::ecs::Store;

	// Whether a relative path stays inside the folder it is relative to.
	//
	// **The one piece of path handling here that is a decision.** A manifest
	// is a file somebody downloaded, and a `main` of `../../../../etc/passwd`
	// is that file reading one outside its plugin. Checked on the *lexical*
	// path rather than on the resolved one, so a folder that does not exist
	// yet is still refused rather than passing because nothing resolved.
	bool StaysInside(const std::string &relative) {
		if (relative.empty()) {
			return false;
		}

		const std::filesystem::path path(relative);
		if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) {
			return false;
		}

		int depth = 0;
		for (const std::filesystem::path &part : path) {
			if (part == "..") {
				depth--;
				if (depth < 0) {
					return false;
				}
			} else if (part != "." && !part.empty()) {
				depth++;
			}
		}
		return true;
	}

	namespace {
		using nlohmann::json;

		struct PluginUseScope {
			size_t *Depth;
			explicit PluginUseScope(Editor *editor)
				: Depth(editor == nullptr ? nullptr : &editor->PluginUseDepth) {
				if (Depth != nullptr) (*Depth)++;
			}
			~PluginUseScope() {
				if (Depth != nullptr) (*Depth)--;
			}
		};

		bool ReadWhole(const std::filesystem::path &path, std::string &out) {
			std::ifstream in(path, std::ios::binary);
			if (!in) {
				return false;
			}

			std::ostringstream buffer;
			buffer << in.rdbuf();
			out = buffer.str();
			return true;
		}

		bool WriteWhole(const std::filesystem::path &path, std::string_view text, std::string &error) {
			std::error_code failed;
			if (!path.parent_path().empty()) {
				std::filesystem::create_directories(path.parent_path(), failed);
				if (failed) {
					error = "could not create " + path.parent_path().string();
					return false;
				}
			}

			const std::filesystem::path temporary = path.string() + ".tmp";
			{
				std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
				if (!out) {
					error = "could not write " + temporary.string();
					return false;
				}
				out.write(text.data(), static_cast<std::streamsize>(text.size()));
				if (!out) {
					error = "could not finish " + temporary.string();
					return false;
				}
			}

			std::filesystem::rename(temporary, path, failed);
			if (!failed) {
				return true;
			}

			// Windows does not replace an existing file with `rename`. The old
			// document stays valid until the complete temporary file exists.
			std::filesystem::remove(path, failed);
			failed.clear();
			std::filesystem::rename(temporary, path, failed);
			if (failed) {
				error = "could not replace " + path.string();
				return false;
			}
			return true;
		}

		bool LoadPluginState(
			const std::filesystem::path &path,
			std::map<std::string, bool, std::less<>> &enabled,
			std::string &error
		) {
			std::string text;
			if (!ReadWhole(path, text)) {
				error = "could not read " + path.string();
				return false;
			}

			const json document = json::parse(text, nullptr, false);
			if (document.is_discarded() || !document.is_object()) {
				error = "plugin state is not a JSON object";
				return false;
			}

			enabled.clear();
			for (const auto &[id, value] : document.items()) {
				if (value.is_boolean()) {
					enabled[id] = value.get<bool>();
				}
			}
			error.clear();
			return true;
		}

		bool SavePluginState(
			const std::filesystem::path &path,
			const std::map<std::string, bool, std::less<>> &enabled,
			std::string &error
		) {
			json document = json::object();
			for (const auto &[id, value] : enabled) {
				document[id] = value;
			}
			return WriteWhole(path, document.dump(2) + "\n", error);
		}

		// The language a plugin's entry file is written in.
		//
		// **From the extension, which is the same rule the Rojo sync uses one
		// file over.** A `.js` plugin and a `.luau` one are the same surface in
		// two languages, and the engine already runs both.
		engine::script::Language LanguageOf(const std::filesystem::path &main) {
			const std::string extension = main.extension().string();
			return extension == ".js" || extension == ".mjs" ? engine::script::Language::JavaScript
															 : engine::script::Language::Luau;
		}
	}

	const char *Describe(PluginDock dock) {
		switch (dock) {
		case PluginDock::Floating:
			return "Floating";
		case PluginDock::Centre:
			return "Centre";
		case PluginDock::Left:
			return "Left";
		case PluginDock::Right:
			return "Right";
		case PluginDock::Bottom:
			return "Bottom";
		}
		return "Floating";
	}

	std::optional<PluginDock> ParsePluginDock(std::string_view text) {
		if (text == "Floating" || text == "floating") {
			return PluginDock::Floating;
		}
		if (text == "Centre" || text == "Center" || text == "centre" || text == "center") {
			return PluginDock::Centre;
		}
		if (text == "Left" || text == "left") {
			return PluginDock::Left;
		}
		if (text == "Right" || text == "right") {
			return PluginDock::Right;
		}
		if (text == "Bottom" || text == "bottom") {
			return PluginDock::Bottom;
		}
		return std::nullopt;
	}

	const char *Describe(PluginToolbarPlacement placement) {
		switch (placement) {
		case PluginToolbarPlacement::Tabbed:
			return "Tabbed";
		case PluginToolbarPlacement::Pinned:
			return "Pinned";
		}
		return "Tabbed";
	}

	std::optional<PluginToolbarPlacement> ParsePluginToolbarPlacement(std::string_view text) {
		if (text == "Tabbed" || text == "tabbed") {
			return PluginToolbarPlacement::Tabbed;
		}
		if (text == "Pinned" || text == "pinned") {
			return PluginToolbarPlacement::Pinned;
		}
		return std::nullopt;
	}

	const char *Describe(PluginRunTarget target) {
		switch (target) {
		case PluginRunTarget::Studio:
			return "studio";
		case PluginRunTarget::PlaytestServer:
			return "playtest-server";
		case PluginRunTarget::PlaytestClient:
			return "playtest-client";
		}
		return "studio";
	}

	std::optional<PluginRunTarget> ParsePluginRunTarget(std::string_view text) {
		if (text == "studio") {
			return PluginRunTarget::Studio;
		}
		if (text == "playtest-server" || text == "server") {
			return PluginRunTarget::PlaytestServer;
		}
		if (text == "playtest-client" || text == "client") {
			return PluginRunTarget::PlaytestClient;
		}
		return std::nullopt;
	}

	float ClampPluginToolWidth(float width) {
		if (!std::isfinite(width)) {
			return 92.0f;
		}
		return std::clamp(width, PLUGIN_TOOL_MINIMUM_WIDTH, PLUGIN_TOOL_MAXIMUM_WIDTH);
	}

	std::string PluginIdentity(const PluginPresentation &plugin) {
		if (!plugin.Manifest.Id.empty()) {
			return plugin.Manifest.Id;
		}
		if (!plugin.Root.filename().empty()) {
			return plugin.Root.filename().string();
		}
		return plugin.Manifest.Name;
	}

	std::string PluginWidgetLabel(const PluginPresentation &plugin, const PluginWidget &widget) {
		return widget.Title + "###plugin." + PluginIdentity(plugin) + "." + widget.Id;
	}

	static void BlockCppOwnedPluginIdentities(
		std::vector<LoadedPlugin> &scripts, const std::vector<CppPluginDefinition> &native
	) {
		for (LoadedPlugin &script : scripts) {
			const auto duplicate = std::find_if(native.begin(), native.end(), [&](const auto &definition) {
				return definition.Manifest.Id == PluginIdentity(script);
			});
			if (duplicate == native.end()) {
				continue;
			}
			script.Error = "plugin id is already owned by C++ plugin '" + duplicate->Manifest.Name + "'";
			script.DefinitionValid = false;
		}
	}

	// Length-prefixed so no plugin or toolbar id can forge another pair's key.
	static std::string TabKeyOf(std::string_view pluginId, std::string_view toolbarId) {
		return std::to_string(pluginId.size()) + ":" + std::string(pluginId) +
			   std::to_string(toolbarId.size()) + ":" + std::string(toolbarId);
	}

	std::string
	PluginToolbarKey(const PluginPresentation &plugin, const PluginToolbar &toolbar, size_t index) {
		return TabKeyOf(PluginIdentity(plugin), toolbar.Id.empty() ? std::to_string(index + 1) : toolbar.Id);
	}

	bool HostsBuiltinPanel(const std::vector<PluginPresentation *> &plugins, BuiltinStudioPanel panel) {
		return std::any_of(plugins.begin(), plugins.end(), [panel](const PluginPresentation *plugin) {
			return plugin != nullptr && plugin->Running &&
				   std::any_of(
					   plugin->Widgets.begin(), plugin->Widgets.end(), [panel](const PluginWidget &widget) {
						   return widget.BuiltinPanel == panel;
					   }
				   );
		});
	}

	std::string PluginTabKey(std::string_view target) {
		const size_t slash = target.find('/');
		if (slash == std::string_view::npos || slash == 0 || slash + 1 == target.size()) {
			return {};
		}
		return TabKeyOf(target.substr(0, slash), target.substr(slash + 1));
	}

	std::string PluginToolKey(
		const PluginPresentation &plugin,
		const PluginToolbar &toolbar,
		size_t toolbarIndex,
		const PluginButton &button,
		size_t itemIndex
	) {
		const std::string toolbarKey = PluginToolbarKey(plugin, toolbar, toolbarIndex);
		const std::string itemId = button.Id.empty() ? std::to_string(itemIndex + 1) : button.Id;
		return toolbarKey + std::to_string(itemId.size()) + ":" + itemId;
	}

	static const char *LegacyBuiltinToolId(BuiltinStudioTool tool) {
		switch (tool) {
		case BuiltinStudioTool::SelectMode:
		case BuiltinStudioTool::MoveMode:
		case BuiltinStudioTool::RotateMode:
		case BuiltinStudioTool::ScaleMode:
		case BuiltinStudioTool::PaintMaskMode:
			return "transform";
		case BuiltinStudioTool::SnapToggle:
		case BuiltinStudioTool::SnapDistance:
		case BuiltinStudioTool::SnapDegrees:
		case BuiltinStudioTool::ScaleFaces:
			return "snap";
		case BuiltinStudioTool::Anchor:
		case BuiltinStudioTool::Lock:
		case BuiltinStudioTool::Align:
		case BuiltinStudioTool::Facing:
			return "selection";
		case BuiltinStudioTool::EditPivot:
		case BuiltinStudioTool::ResetPivot:
		case BuiltinStudioTool::PivotNotice:
			return "pivot";
		case BuiltinStudioTool::Duplicate:
		case BuiltinStudioTool::Delete:
		case BuiltinStudioTool::Deselect:
		case BuiltinStudioTool::Undo:
		case BuiltinStudioTool::Redo:
		case BuiltinStudioTool::SelectionCount:
			return "selection";
		case BuiltinStudioTool::CreateScript:
		case BuiltinStudioTool::CreateLocalScript:
		case BuiltinStudioTool::CreateModuleScript:
		case BuiltinStudioTool::ScriptDestination:
			return "create";
		case BuiltinStudioTool::ScriptEditorPanel:
		case BuiltinStudioTool::DebuggerPanel:
		case BuiltinStudioTool::CommandBarPanel:
			return "panels";
		case BuiltinStudioTool::Grid:
		case BuiltinStudioTool::Particles:
			return "viewport";
		case BuiltinStudioTool::OutputPanel:
		case BuiltinStudioTool::AssetsPanel:
		case BuiltinStudioTool::StatisticsPanel:
		case BuiltinStudioTool::DatasetEditorPanel:
			return "panels";
		case BuiltinStudioTool::PluginReload:
		case BuiltinStudioTool::PluginManage:
		case BuiltinStudioTool::ToolbarEditor:
		case BuiltinStudioTool::DockWidgetEditor:
		case BuiltinStudioTool::PluginStatus:
			return "manage";
		default:
			return nullptr;
		}
	}

	static LoadedPlugin *ScriptOwner(PluginPresentation &plugin) {
		return plugin.Native ? nullptr : static_cast<LoadedPlugin *>(&plugin);
	}

	// Column order offset for controls that join another toolbar, so they sort
	// after every column the target declares.
	static constexpr size_t JOINED_COLUMN_ORDER = size_t{1} << 20;

	// The toolbars a `PluginToolbar::Tab` may name: running, and with a tab of
	// their own, keyed by `PluginToolbarKey`.
	static std::unordered_map<std::string, const PluginToolbar *>
	JoinableToolbars(const std::vector<const PluginPresentation *> &plugins) {
		std::unordered_map<std::string, const PluginToolbar *> joinable;
		for (const PluginPresentation *plugin : plugins) {
			if (plugin == nullptr || !plugin->Running) {
				continue;
			}
			for (size_t index = 0; index < plugin->Toolbars.size(); index++) {
				const PluginToolbar &toolbar = plugin->Toolbars[index];
				if (toolbar.Tab.empty()) {
					joinable.emplace(PluginToolbarKey(*plugin, toolbar, index), &toolbar);
				}
			}
		}
		return joinable;
	}

	// The tab key a toolbar's controls go to: its `Tab` target when that is
	// joinable, otherwise its own key.
	static std::string HomeTabOf(
		const PluginPresentation &plugin,
		const PluginToolbar &toolbar,
		size_t index,
		const std::unordered_map<std::string, const PluginToolbar *> &joinable
	) {
		if (!toolbar.Tab.empty()) {
			std::string target = PluginTabKey(toolbar.Tab);
			if (joinable.contains(target)) {
				return target;
			}
		}
		return PluginToolbarKey(plugin, toolbar, index);
	}

	static ToolbarLayoutView ComposeToolbarImpl(
		const std::vector<const PluginPresentation *> &plugins, const ToolbarPreferences &preferences
	) {
		ToolbarLayoutView layout;
		const std::unordered_map<std::string, const PluginToolbar *> joinable = JoinableToolbars(plugins);
		std::vector<bool> tabVisible;
		std::vector<size_t> tabOrder;
		std::unordered_map<std::string, const ToolbarTabPreference *> tabPreferences;
		std::unordered_map<std::string, const ToolbarItemPreference *> itemPreferences;
		std::unordered_map<std::string, size_t> rowOrders;
		std::unordered_map<std::string, size_t> columnOrders;
		std::unordered_map<std::string, PluginToolbarPlacement> placements;
		std::unordered_map<std::string, bool> toolbarVisibility;

		for (const ToolbarTabPreference &preference : preferences.Tabs) {
			if (!preference.Id.empty()) {
				tabPreferences.insert_or_assign(preference.Id, &preference);
				placements.insert_or_assign(preference.Id, preference.Placement);
				toolbarVisibility.insert_or_assign(preference.Id, preference.Visible);
			}
		}
		for (const PluginPresentation *pluginPointer : plugins) {
			const PluginPresentation &plugin = *pluginPointer;
			if (!plugin.Running) {
				continue;
			}
			for (size_t toolbarIndex = 0; toolbarIndex < plugin.Toolbars.size(); toolbarIndex++) {
				const PluginToolbar &toolbar = plugin.Toolbars[toolbarIndex];
				const std::string id = PluginToolbarKey(plugin, toolbar, toolbarIndex);
				if (!placements.contains(id)) {
					placements.emplace(id, toolbar.Placement);
				}
				const auto preference = tabPreferences.find(id);
				const bool visible =
					toolbar.Visible && (preference == tabPreferences.end() || preference->second->Visible);
				toolbarVisibility.insert_or_assign(id, visible);
			}
		}
		for (const ToolbarItemPreference &preference : preferences.Items) {
			if (!preference.Key.empty()) {
				itemPreferences.insert_or_assign(preference.Key, &preference);
			}
		}

		const auto ensureTab = [&](std::string id, std::string name, bool shown, bool userCreated) -> size_t {
			for (size_t index = 0; index < layout.Tabs.size(); index++) {
				if (layout.Tabs[index].Id == id) {
					tabVisible[index] = tabVisible[index] && shown;
					return index;
				}
			}

			size_t order = layout.Tabs.size();
			if (const auto found = tabPreferences.find(id); found != tabPreferences.end()) {
				const ToolbarTabPreference &preference = *found->second;
				if (!preference.Name.empty()) {
					name = preference.Name;
				}
				shown = shown && preference.Visible;
				userCreated = preference.UserCreated;
				order = preference.Order;
			}
			ToolbarTabView tab;
			tab.Id = std::move(id);
			tab.Name = std::move(name);
			tab.UserCreated = userCreated;
			layout.Tabs.push_back(std::move(tab));
			tabVisible.push_back(shown);
			tabOrder.push_back(order);
			return layout.Tabs.size() - 1;
		};

		const auto place = [](std::vector<ToolbarRowView> &rows,
							  std::string rowId,
							  std::string columnId,
							  ToolbarItemLocation location) {
			auto row = std::find_if(rows.begin(), rows.end(), [&](const ToolbarRowView &candidate) {
				return candidate.Id == rowId;
			});
			if (row == rows.end()) {
				rows.push_back(ToolbarRowView{std::move(rowId), {}});
				row = std::prev(rows.end());
			}

			auto cell =
				std::find_if(row->Cells.begin(), row->Cells.end(), [&](const ToolbarCellView &candidate) {
					return candidate.Column == columnId;
				});
			if (cell == row->Cells.end()) {
				row->Cells.push_back(ToolbarCellView{std::move(columnId), {}});
				cell = std::prev(row->Cells.end());
			}
			cell->Items.push_back(std::move(location));
		};

		for (const ToolbarTabPreference &preference : preferences.Tabs) {
			if (preference.UserCreated && !preference.Id.empty() && !preference.Name.empty() &&
				preference.Placement == PluginToolbarPlacement::Tabbed) {
				ensureTab(preference.Id, preference.Name, preference.Visible, true);
			}
		}

		for (size_t pluginIndex = 0; pluginIndex < plugins.size(); pluginIndex++) {
			const PluginPresentation &plugin = *plugins[pluginIndex];
			if (!plugin.Running) {
				continue;
			}

			for (size_t toolbarIndex = 0; toolbarIndex < plugin.Toolbars.size(); toolbarIndex++) {
				const PluginToolbar &toolbar = plugin.Toolbars[toolbarIndex];
				const std::string ownTab = PluginToolbarKey(plugin, toolbar, toolbarIndex);
				// A joined toolbar's rows are the target's rows of the same id,
				// and its columns stay its own so they never share a target cell.
				const std::string defaultTab = HomeTabOf(plugin, toolbar, toolbarIndex, joinable);
				const bool joined = defaultTab != ownTab;
				const PluginToolbar &home = joined ? *joinable.at(defaultTab) : toolbar;
				if (!joined && toolbar.Rows.empty()) {
					rowOrders.insert_or_assign(defaultTab + "/row-1", 0);
				}
				for (size_t row = 0; !joined && row < toolbar.Rows.size(); row++) {
					rowOrders.insert_or_assign(defaultTab + "/" + toolbar.Rows[row].Id, row);
				}
				for (size_t column = 0; column < toolbar.Columns.size(); column++) {
					columnOrders.insert_or_assign(
						ownTab + "/" + toolbar.Columns[column].Id,
						joined ? JOINED_COLUMN_ORDER + column : column
					);
				}
				PluginToolbarPlacement placement = home.Placement;
				if (const auto found = tabPreferences.find(defaultTab); found != tabPreferences.end()) {
					placement = found->second->Placement;
				}
				size_t tabIndex = 0;
				if (placement == PluginToolbarPlacement::Tabbed) {
					tabIndex = ensureTab(defaultTab, home.Name, home.Visible, false);
				}

				for (size_t itemIndex = 0; itemIndex < toolbar.Buttons.size(); itemIndex++) {
					const PluginButton &button = toolbar.Buttons[itemIndex];
					const std::string key = PluginToolKey(plugin, toolbar, toolbarIndex, button, itemIndex);
					const auto foundPreference = itemPreferences.find(key);
					const ToolbarItemPreference *preference =
						foundPreference == itemPreferences.end() ? nullptr : foundPreference->second;
					for (const std::string &former : button.FormerKeys) {
						if (preference != nullptr) {
							break;
						}
						if (const auto found = itemPreferences.find(former); found != itemPreferences.end()) {
							preference = found->second;
						}
					}
					if (preference == nullptr && plugin.Builtin) {
						if (const char *legacyId = LegacyBuiltinToolId(button.Builtin); legacyId != nullptr) {
							PluginButton legacy;
							legacy.Id = legacyId;
							const std::string legacyKey =
								PluginToolKey(plugin, toolbar, toolbarIndex, legacy, itemIndex);
							if (const auto legacyPreference = itemPreferences.find(legacyKey);
								legacyPreference != itemPreferences.end()) {
								preference = legacyPreference->second;
							}
						}
					}

					const bool itemVisible = preference == nullptr ? button.Visible : preference->Visible;
					if (!itemVisible) {
						continue;
					}

					const std::string declaredRow =
						!button.Row.empty() ? button.Row
											: (!toolbar.Rows.empty() ? toolbar.Rows.front().Id : "row-1");
					const std::string declaredColumn =
						!button.Column.empty() ? button.Column
											   : (itemIndex < toolbar.Columns.size()
													  ? toolbar.Columns[itemIndex].Id
													  : "column-" + std::to_string(itemIndex + 1));
					float width = preference == nullptr ? ClampPluginToolWidth(button.Width)
														: ClampPluginToolWidth(preference->Width);
					if (preference == nullptr) {
						const auto declared = std::find_if(
							toolbar.Columns.begin(),
							toolbar.Columns.end(),
							[&](const PluginToolbarTrack &track) { return track.Id == declaredColumn; }
						);
						if (declared != toolbar.Columns.end() && declared->Width > 0.0f) {
							width = ClampPluginToolWidth(declared->Width);
						}
					}
					const std::string row = preference != nullptr && !preference->Row.empty()
												? preference->Row
												: defaultTab + "/" + declaredRow;
					const std::string column = preference != nullptr && !preference->Column.empty()
												   ? preference->Column
												   : ownTab + "/" + declaredColumn;
					const size_t order = preference == nullptr ? itemIndex : preference->Order;
					ToolbarItemLocation location{
						pluginIndex,
						toolbarIndex,
						itemIndex,
						key,
						width,
						order,
						button.Name + "###control",
						button.Tooltip,
					};

					if (preference != nullptr && !preference->Tab.empty() && preference->Tab != defaultTab) {
						const auto target = placements.find(preference->Tab);
						if (target != placements.end() && target->second == PluginToolbarPlacement::Pinned) {
							const auto visible = toolbarVisibility.find(preference->Tab);
							if (visible == toolbarVisibility.end() || visible->second) {
								place(layout.PinnedRows, row, column, std::move(location));
							}
						} else {
							tabIndex = ensureTab(preference->Tab, preference->Tab, true, true);
							place(layout.Tabs[tabIndex].Rows, row, column, std::move(location));
						}
					} else if (placement == PluginToolbarPlacement::Pinned) {
						if (toolbarVisibility.at(defaultTab)) {
							place(layout.PinnedRows, row, column, std::move(location));
						}
					} else {
						place(layout.Tabs[tabIndex].Rows, row, column, std::move(location));
					}
				}
			}
		}

		std::vector<ToolbarTabView> composed;
		std::vector<size_t> composedOrder;
		for (size_t index = 0; index < layout.Tabs.size(); index++) {
			if (tabVisible[index] && (!layout.Tabs[index].Rows.empty() || layout.Tabs[index].UserCreated)) {
				composed.push_back(std::move(layout.Tabs[index]));
				composedOrder.push_back(tabOrder[index]);
			}
		}
		std::vector<size_t> indices(composed.size());
		for (size_t index = 0; index < indices.size(); index++) {
			indices[index] = index;
		}
		std::stable_sort(indices.begin(), indices.end(), [&](size_t left, size_t right) {
			return composedOrder[left] < composedOrder[right];
		});
		layout.Tabs.clear();
		layout.Tabs.reserve(composed.size());
		for (size_t index : indices) {
			layout.Tabs.push_back(std::move(composed[index]));
		}
		const auto sortCells = [&](std::vector<ToolbarRowView> &rows) {
			std::stable_sort(rows.begin(), rows.end(), [&](const auto &left, const auto &right) {
				const auto leftOrder = rowOrders.find(left.Id);
				const auto rightOrder = rowOrders.find(right.Id);
				const size_t leftValue =
					leftOrder == rowOrders.end() ? std::numeric_limits<size_t>::max() : leftOrder->second;
				const size_t rightValue =
					rightOrder == rowOrders.end() ? std::numeric_limits<size_t>::max() : rightOrder->second;
				return leftValue < rightValue;
			});
			for (ToolbarRowView &row : rows) {
				std::stable_sort(
					row.Cells.begin(), row.Cells.end(), [&](const auto &left, const auto &right) {
						const auto leftOrder = columnOrders.find(left.Column);
						const auto rightOrder = columnOrders.find(right.Column);
						const size_t leftValue = leftOrder == columnOrders.end()
													 ? std::numeric_limits<size_t>::max()
													 : leftOrder->second;
						const size_t rightValue = rightOrder == columnOrders.end()
													  ? std::numeric_limits<size_t>::max()
													  : rightOrder->second;
						return leftValue < rightValue;
					}
				);
				for (ToolbarCellView &cell : row.Cells) {
					std::stable_sort(
						cell.Items.begin(), cell.Items.end(), [](const auto &left, const auto &right) {
							return left.Order < right.Order;
						}
					);
				}
			}
		};
		sortCells(layout.PinnedRows);
		for (ToolbarTabView &tab : layout.Tabs) {
			sortCells(tab.Rows);
			tab.Label = tab.Name + "###toolbar." + tab.Id;
			tab.Context = "toolbar-context." + tab.Id;
		}
		size_t tabRows = 0;
		for (const ToolbarTabView &tab : layout.Tabs) {
			tabRows = std::max(tabRows, tab.Rows.size());
		}
		const size_t pinnedRows = layout.PinnedRows.size();
		const size_t tabStrip = layout.Tabs.empty() ? 0 : 1;
		layout.VisualRows = std::max<size_t>(1, pinnedRows + tabStrip + tabRows);
		return layout;
	}

	ToolbarLayoutView
	ComposeToolbar(const std::vector<LoadedPlugin> &plugins, const ToolbarPreferences &preferences) {
		std::vector<const PluginPresentation *> views;
		views.reserve(plugins.size());
		for (const LoadedPlugin &plugin : plugins) {
			views.push_back(&plugin);
		}
		return ComposeToolbarImpl(views, preferences);
	}

	ToolbarLayoutView
	ComposeToolbar(const std::vector<PluginPresentation *> &plugins, const ToolbarPreferences &preferences) {
		std::vector<const PluginPresentation *> views(plugins.begin(), plugins.end());
		return ComposeToolbarImpl(views, preferences);
	}

	bool
	LoadToolbarPreferences(const std::filesystem::path &path, ToolbarPreferences &out, std::string &error) {
		std::string text;
		if (!ReadWhole(path, text)) {
			error = "could not read " + path.string();
			return false;
		}

		const json document = json::parse(text, nullptr, false);
		if (document.is_discarded() || !document.is_object()) {
			error = "toolbar preferences are not a JSON object";
			return false;
		}

		ToolbarPreferences loaded;
		if (const auto found = document.find("tabs"); found != document.end() && found->is_array()) {
			for (const json &entry : *found) {
				if (!entry.is_object()) {
					continue;
				}
				ToolbarTabPreference tab;
				if (const auto value = entry.find("id"); value != entry.end() && value->is_string()) {
					tab.Id = value->get<std::string>();
				}
				if (const auto value = entry.find("name"); value != entry.end() && value->is_string()) {
					tab.Name = value->get<std::string>();
				}
				if (const auto value = entry.find("visible"); value != entry.end() && value->is_boolean()) {
					tab.Visible = value->get<bool>();
				}
				if (const auto value = entry.find("user"); value != entry.end() && value->is_boolean()) {
					tab.UserCreated = value->get<bool>();
				}
				if (const auto value = entry.find("placement"); value != entry.end() && value->is_string()) {
					if (const auto placement = ParsePluginToolbarPlacement(value->get<std::string>());
						placement.has_value()) {
						tab.Placement = *placement;
					}
				}
				if (const auto value = entry.find("order");
					value != entry.end() && value->is_number_unsigned()) {
					tab.Order = value->get<size_t>();
				}
				if (!tab.Id.empty() && !tab.Name.empty()) {
					loaded.Tabs.push_back(std::move(tab));
				}
			}
		}

		if (const auto found = document.find("items"); found != document.end() && found->is_array()) {
			for (const json &entry : *found) {
				if (!entry.is_object()) {
					continue;
				}
				ToolbarItemPreference item;
				if (const auto value = entry.find("key"); value != entry.end() && value->is_string()) {
					item.Key = value->get<std::string>();
				}
				if (const auto value = entry.find("tab"); value != entry.end() && value->is_string()) {
					item.Tab = value->get<std::string>();
				}
				if (const auto value = entry.find("visible"); value != entry.end() && value->is_boolean()) {
					item.Visible = value->get<bool>();
				}
				if (const auto value = entry.find("width"); value != entry.end() && value->is_number()) {
					item.Width = ClampPluginToolWidth(value->get<float>());
				}
				if (const auto value = entry.find("row"); value != entry.end() && value->is_string()) {
					item.Row = value->get<std::string>();
				}
				if (const auto value = entry.find("column"); value != entry.end() && value->is_string()) {
					item.Column = value->get<std::string>();
				}
				if (const auto value = entry.find("order");
					value != entry.end() && value->is_number_unsigned()) {
					item.Order = value->get<size_t>();
				}
				if (!item.Key.empty()) {
					loaded.Items.push_back(std::move(item));
				}
			}
		}

		out = std::move(loaded);
		error.clear();
		return true;
	}

	bool SaveToolbarPreferences(
		const std::filesystem::path &path, const ToolbarPreferences &preferences, std::string &error
	) {
		json document;
		document["tabs"] = json::array();
		for (const ToolbarTabPreference &tab : preferences.Tabs) {
			if (tab.Id.empty() || tab.Name.empty()) {
				continue;
			}
			document["tabs"].push_back({
				{"id", tab.Id},
				{"name", tab.Name},
				{"visible", tab.Visible},
				{"user", tab.UserCreated},
				{"placement", Describe(tab.Placement)},
				{"order", tab.Order},
			});
		}

		document["items"] = json::array();
		for (const ToolbarItemPreference &item : preferences.Items) {
			if (item.Key.empty()) {
				continue;
			}
			document["items"].push_back(
				{{"key", item.Key},
				 {"tab", item.Tab},
				 {"visible", item.Visible},
				 {"width", ClampPluginToolWidth(item.Width)},
				 {"row", item.Row},
				 {"column", item.Column},
				 {"order", item.Order}}
			);
		}

		return WriteWhole(path, document.dump(2) + "\n", error);
	}

	CppPluginDefinition MakeDefaultStudioPlugin() {
		CppPluginDefinition definition;
		definition.Manifest.Name = "Default Studio";
		definition.Manifest.Description = "Default Widgets";
		definition.Manifest.Id = "atomic.default-studio";
		definition.Manifest.Version = "1";
		definition.Manifest.Author = "Atomic Game Engine";
		definition.Manifest.Runs = PluginTarget(PluginRunTarget::Studio);
		definition.Open = [](CppPluginContext &context, std::string &error) {
			if (context.Presentation == nullptr) {
				error = "Default Studio has no presentation";
				return false;
			}
			PluginPresentation &plugin = *context.Presentation;
			plugin.Root = "@builtin/default-studio";
			plugin.Builtin = true;

			const auto addToolbar =
				[&](std::string id, std::string name, PluginToolbarPlacement placement, auto controls) {
					PluginToolbar toolbar;
					toolbar.Name = std::move(name);
					toolbar.Id = std::move(id);
					toolbar.Placement = placement;
					toolbar.Rows.push_back(PluginToolbarTrack{"row-1"});
					for (const auto &[controlId, label, tool] : controls) {
						PluginButton item;
						item.Name = label;
						item.Id = controlId;
						item.Kind = PluginControlKind::Builtin;
						item.Builtin = tool;
						item.Width = PLUGIN_TOOL_MAXIMUM_WIDTH;
						item.Row = "row-1";
						item.Column = controlId;
						toolbar.Columns.push_back(PluginToolbarTrack{controlId});
						toolbar.Buttons.push_back(std::move(item));
					}
					plugin.Toolbars.push_back(std::move(toolbar));
				};

			using Row = std::tuple<const char *, const char *, BuiltinStudioTool>;
			addToolbar(
				"transport",
				"Transport",
				PluginToolbarPlacement::Pinned,
				std::initializer_list<Row>{
					{"play", "Play", BuiltinStudioTool::Play},
					{"play-here", "Play Here", BuiltinStudioTool::PlayHere},
					{"run", "Run", BuiltinStudioTool::Run},
					{"pause", "Pause", BuiltinStudioTool::Pause},
					{"stop", "Stop", BuiltinStudioTool::Stop},
					{"spawn-player", "Spawn Player", BuiltinStudioTool::SpawnPlayer},
					{"remove-player", "Remove Player", BuiltinStudioTool::RemovePlayer},
					{"player-count", "Player Count", BuiltinStudioTool::PlayerCount},
					{"viewport-name", "Viewport Name", BuiltinStudioTool::ViewportName},
					{"scene", "Scene", BuiltinStudioTool::SceneSelector},
					{"world-state", "World State", BuiltinStudioTool::WorldState},
				}
			);
			addToolbar(
				"home",
				"Home",
				PluginToolbarPlacement::Tabbed,
				std::initializer_list<Row>{
					{"select", "Select", BuiltinStudioTool::SelectMode},
					{"move", "Move", BuiltinStudioTool::MoveMode},
					{"rotate", "Rotate", BuiltinStudioTool::RotateMode},
					{"scale", "Scale", BuiltinStudioTool::ScaleMode},
					{"paint-mask", "Paint", BuiltinStudioTool::PaintMaskMode},
					{"snap-toggle", "Snap", BuiltinStudioTool::SnapToggle},
					{"snap-distance", "Stud Amount", BuiltinStudioTool::SnapDistance},
					{"snap-degrees", "Rotate Amount", BuiltinStudioTool::SnapDegrees},
					{"anchor", "Anchor", BuiltinStudioTool::Anchor},
					{"insert", "Insert Object", BuiltinStudioTool::InsertObject},
				}
			);
			addToolbar(
				"model",
				"Model",
				PluginToolbarPlacement::Tabbed,
				std::initializer_list<Row>{
					{"edit-pivot", "Edit Pivot", BuiltinStudioTool::EditPivot},
					{"reset-pivot", "Reset Pivot", BuiltinStudioTool::ResetPivot},
					{"pivot-notice", "Pivot Notice", BuiltinStudioTool::PivotNotice},
					{"duplicate", "Duplicate", BuiltinStudioTool::Duplicate},
					{"delete", "Delete", BuiltinStudioTool::Delete},
					{"deselect", "Deselect", BuiltinStudioTool::Deselect},
					{"undo", "Undo", BuiltinStudioTool::Undo},
					{"redo", "Redo", BuiltinStudioTool::Redo},
					{"selection-count", "Selection Count", BuiltinStudioTool::SelectionCount},
					{"scale-faces", "Faces", BuiltinStudioTool::ScaleFaces},
					{"lock", "Lock", BuiltinStudioTool::Lock},
					{"align", "Align", BuiltinStudioTool::Align},
					{"facing", "View Orientation", BuiltinStudioTool::Facing},
					{"wireframe", "Wireframe", BuiltinStudioTool::Wireframe},
					{"indicator", "Direction Gizmo", BuiltinStudioTool::ViewportIndicator},
				}
			);
			addToolbar(
				"script",
				"Script",
				PluginToolbarPlacement::Tabbed,
				std::initializer_list<Row>{
					{"create-script", "Script", BuiltinStudioTool::CreateScript},
					{"create-local-script", "LocalScript", BuiltinStudioTool::CreateLocalScript},
					{"create-module-script", "ModuleScript", BuiltinStudioTool::CreateModuleScript},
					{"destination", "Script Destination", BuiltinStudioTool::ScriptDestination},
					{"debugger", "Debugger", BuiltinStudioTool::DebuggerPanel},
					{"command-bar", "Command Bar", BuiltinStudioTool::CommandBarPanel},
				}
			);
			addToolbar(
				"view",
				"View",
				PluginToolbarPlacement::Tabbed,
				std::initializer_list<Row>{
					{"grid", "Grid", BuiltinStudioTool::Grid},
					{"particles", "Particles", BuiltinStudioTool::Particles},
					{"indicator", "Direction Gizmo", BuiltinStudioTool::ViewportIndicator},
					{"cursor", "3D Cursor", BuiltinStudioTool::Cursor3D},
					{"orbit", "Orbit Around Cursor", BuiltinStudioTool::OrbitAroundCursor},
					{"direction-lock", "Lock Direction", BuiltinStudioTool::DirectionLock},
					{"output", "Output", BuiltinStudioTool::OutputPanel},
					{"assets", "Assets", BuiltinStudioTool::AssetsPanel},
					{"statistics", "Statistics", BuiltinStudioTool::StatisticsPanel},
					{"datasets", "DataStore", BuiltinStudioTool::DatasetEditorPanel},
					{"camera", "Camera Speed", BuiltinStudioTool::CameraSpeed},
				}
			);
			addToolbar(
				"plugins",
				"Plugins",
				PluginToolbarPlacement::Tabbed,
				std::initializer_list<Row>{
					{"reload", "Reload", BuiltinStudioTool::PluginReload},
					{"plugin-manage", "Manage", BuiltinStudioTool::PluginManage},
					{"toolbar", "Toolbar", BuiltinStudioTool::ToolbarEditor},
					{"dock-widgets", "Dock Widgets", BuiltinStudioTool::DockWidgetEditor},
					{"status", "Plugin Status", BuiltinStudioTool::PluginStatus},
				}
			);
			const auto addPanel = [&](std::string id,
									  std::string title,
									  BuiltinStudioPanel panel,
									  PluginDock dock,
									  bool open = true) {
				PluginWidget widget;
				widget.Id = std::move(id);
				widget.Title = std::move(title);
				widget.Open = open;
				widget.SynchronizedOpen = open;
				widget.BuiltinPanel = panel;
				widget.Dock = dock;
				plugin.Widgets.push_back(std::move(widget));
			};
			addPanel(
				"component-inspector", "Components", BuiltinStudioPanel::ComponentInspector, PluginDock::Right
			);
			addPanel(
				"dataset-editor",
				"Dataset Editor",
				BuiltinStudioPanel::DatasetEditor,
				PluginDock::Bottom,
				false
			);
			addPanel(
				"roblox-import", "Roblox Import", BuiltinStudioPanel::RobloxImport, PluginDock::Bottom, false
			);
			error.clear();
			return true;
		};
		return definition;
	}

	CppPluginDefinition MakeExplorerPropertiesPlugin() {
		CppPluginDefinition definition;
		definition.Manifest.Name = "Explorer/Properties";
		definition.Manifest.Description = "The Explorer and Properties panels";
		definition.Manifest.Id = "atomic.explorer-properties";
		definition.Manifest.Version = "1";
		definition.Manifest.Author = "Atomic Game Engine";
		definition.Manifest.Runs = PluginTarget(PluginRunTarget::Studio);
		definition.Open = [](CppPluginContext &context, std::string &error) {
			if (context.Presentation == nullptr) {
				error = "Explorer/Properties has no presentation";
				return false;
			}
			PluginPresentation &plugin = *context.Presentation;
			plugin.Root = "@builtin/explorer-properties";

			// Default Studio's View tab held these toggles before this plugin
			// did, under its own keys and, before that, the shared "panels" key.
			PluginPresentation defaultStudio;
			defaultStudio.Manifest.Id = "atomic.default-studio";
			PluginToolbar defaultView;
			defaultView.Id = "view";
			const auto formerKey = [&](const char *id) {
				PluginButton former;
				former.Id = id;
				return PluginToolKey(defaultStudio, defaultView, 0, former, 0);
			};

			PluginToolbar toolbar;
			toolbar.Id = "panels";
			toolbar.Name = "Panels";
			toolbar.Tab = "atomic.default-studio/view";
			toolbar.Rows.push_back(PluginToolbarTrack{"row-1"});
			using Panel = std::tuple<const char *, const char *, BuiltinStudioPanel, PluginDock>;
			for (const auto &[id, title, panel, dock] : {
					 Panel{"explorer", "Explorer", BuiltinStudioPanel::Explorer, PluginDock::Left},
					 Panel{"properties", "Properties", BuiltinStudioPanel::Properties, PluginDock::Right},
				 }) {
				PluginWidget widget;
				widget.Id = id;
				widget.Title = title;
				widget.Open = true;
				widget.SynchronizedOpen = true;
				widget.BuiltinPanel = panel;
				widget.Dock = dock;
				widget.WindowsMenuSection = "General";
				plugin.Widgets.push_back(std::move(widget));

				PluginButton toggle;
				toggle.Id = id;
				toggle.Name = title;
				toggle.Kind = PluginControlKind::Toggle;
				toggle.Active = true;
				toggle.Row = "row-1";
				toggle.Column = id;
				toggle.FormerKeys = {formerKey(id), formerKey("panels")};
				PluginPresentation *owner = &plugin;
				const std::string widgetId = id;
				toggle.NativeOnChanged = [owner, widgetId](engine::script::HostArguments arguments) {
					for (PluginWidget &shown : owner->Widgets) {
						if (shown.Id == widgetId && !arguments.empty()) {
							shown.Open = arguments[0].AsBoolean();
						}
					}
				};
				toolbar.Columns.push_back(PluginToolbarTrack{id});
				toolbar.Buttons.push_back(std::move(toggle));
			}
			plugin.Toolbars.push_back(std::move(toolbar));
			error.clear();
			return true;
		};
		// A person closes a panel with its window button too, so each toggle
		// follows its widget's open state rather than holding its own.
		definition.Heartbeat = [](CppPluginContext &context, float, std::string &) {
			if (context.Presentation == nullptr) {
				return true;
			}
			for (PluginToolbar &toolbar : context.Presentation->Toolbars) {
				for (PluginButton &button : toolbar.Buttons) {
					for (const PluginWidget &widget : context.Presentation->Widgets) {
						if (widget.Id == button.Id) {
							button.Active = widget.Open;
						}
					}
				}
			}
			return true;
		};
		return definition;
	}

	// What each component Studio registers is for. Hidden rows are bookkeeping
	// the Components panel leaves out unless asked.
	constexpr engine::ecs::ComponentDoc STUDIO_COMPONENT_DOCS[] = {
		{"studio.Selected",
		 "Tag on every instance selected in Studio, so a plugin reads the selection with a query.",
		 true},
	};

	bool RegisterSelectionComponent() {
		engine::ecs::Components::Document(STUDIO_COMPONENT_DOCS);
		// A tag: no fields, matched by a query and nothing else. Registering it
		// twice agrees rather than conflicting, which is what makes this
		// callable from wherever the editor happens to reach first.
		const engine::ecs::Schemas::Result result = engine::ecs::Schemas::Register(SELECTED_COMPONENT, {});

		if (result.Why != engine::ecs::Schemas::Status::Ok) {
			ENGINE_WARN("plugins: could not register {}", SELECTED_COMPONENT);
			return false;
		}
		return true;
	}

	std::filesystem::path PluginRoot() {
		return ConfigPath("plugins");
	}

	namespace {
		std::filesystem::path &BundledPluginRootOverride() {
			static std::filesystem::path root;
			return root;
		}

		// Plugin folders that hold a manifest, in name order.
		std::vector<std::filesystem::path> PluginFoldersUnder(const std::filesystem::path &root) {
			std::vector<std::filesystem::path> folders;
			std::error_code error;
			for (std::filesystem::directory_iterator entry(root, error), end; !error && entry != end;
				 entry.increment(error)) {
				if (entry->is_directory(error) &&
					std::filesystem::is_regular_file(entry->path() / "plugin.json", error)) {
					folders.push_back(entry->path().lexically_normal());
				}
			}
			std::sort(folders.begin(), folders.end());
			return folders;
		}
	}

	std::filesystem::path BundledPluginRoot() {
		if (!BundledPluginRootOverride().empty()) {
			return BundledPluginRootOverride();
		}
		const std::filesystem::path preferred = engine::core::Paths::Assets() / "plugins";
		std::error_code failure;
		if (std::filesystem::is_directory(preferred, failure)) {
			return preferred;
		}
		const std::filesystem::path sibling =
			engine::core::Paths::Base().parent_path() / "assets" / "plugins";
		failure.clear();
		return std::filesystem::is_directory(sibling, failure) ? sibling : preferred;
	}

	void SetBundledPluginRoot(const std::filesystem::path &root) {
		BundledPluginRootOverride() = root;
	}

	bool ParsePluginManifest(std::string_view json_, PluginManifest &out, std::string &error) {
		const json document = json::parse(json_, nullptr, false);
		if (document.is_discarded() || !document.is_object()) {
			error = "not a JSON object";
			return false;
		}
		out = PluginManifest{};

		const auto name = document.find("name");
		if (name == document.end() || !name->is_string() || name->get<std::string>().empty()) {
			// **A name is required and the rest is not.** Everything else has a
			// sensible default; a plugin with no name is a row in a list nobody
			// can identify, and a list of "(unnamed)" is worse than a refusal.
			error = "no 'name' - this is not a plugin manifest";
			return false;
		}

		out.Name = name->get<std::string>();

		if (const auto found = document.find("description"); found != document.end() && found->is_string()) {
			out.Description = found->get<std::string>();
		}
		if (const auto found = document.find("main"); found != document.end() && found->is_string()) {
			out.Main = found->get<std::string>();
		}
		if (const auto found = document.find("enabled"); found != document.end() && found->is_boolean()) {
			out.Enabled = found->get<bool>();
		}
		if (const auto found = document.find("id"); found != document.end()) {
			if (!found->is_string() || found->get<std::string>().empty()) {
				error = "'id' has to be non-empty text";
				return false;
			}
			out.Id = found->get<std::string>();
		}
		if (const auto found = document.find("version"); found != document.end() && found->is_string()) {
			out.Version = found->get<std::string>();
		}
		if (const auto found = document.find("author"); found != document.end() && found->is_string()) {
			out.Author = found->get<std::string>();
		}
		if (const auto found = document.find("runs"); found != document.end()) {
			PluginRunTargets targets = 0;
			const auto addTarget = [&](const json &value) {
				if (!value.is_string()) {
					error = "'runs' entries have to be text";
					return false;
				}
				const std::string text = value.get<std::string>();
				if (text == "all") {
					targets |= PluginTarget(PluginRunTarget::Studio) |
							   PluginTarget(PluginRunTarget::PlaytestServer) |
							   PluginTarget(PluginRunTarget::PlaytestClient);
					return true;
				}
				const auto target = ParsePluginRunTarget(text);
				if (!target.has_value()) {
					error = "unknown plugin run target '" + text + "'";
					return false;
				}
				targets |= PluginTarget(*target);
				return true;
			};

			if (found->is_string()) {
				if (!addTarget(*found)) {
					return false;
				}
			} else if (found->is_array()) {
				for (const json &value : *found) {
					if (!addTarget(value)) {
						return false;
					}
				}
			} else {
				error = "'runs' has to be text or an array of text";
				return false;
			}
			if (targets == 0) {
				error = "'runs' needs at least one target";
				return false;
			}
			out.Runs = targets;
		}

		if (const auto found = document.find("memoryMegabytes"); found != document.end()) {
			if (!found->is_number_integer() || found->get<int64_t>() < 1 ||
				found->get<int64_t>() > static_cast<int64_t>(PLUGIN_MEMORY_MAX_MEGABYTES)) {
				error = "'memoryMegabytes' has to be a whole number from 1 to " +
						std::to_string(PLUGIN_MEMORY_MAX_MEGABYTES);
				return false;
			}
			out.MemoryMegabytes = static_cast<size_t>(found->get<int64_t>());
		}

		if (!StaysInside(out.Main)) {
			error = "'main' has to name a file inside the plugin's own folder";
			return false;
		}
		return true;
	}

	std::vector<LoadedPlugin> DiscoverPlugins(const std::filesystem::path &root) {
		std::vector<LoadedPlugin> found;

		std::error_code failed;
		if (!std::filesystem::is_directory(root, failed)) {
			// No plugins folder is the ordinary state of a fresh install, not an
			// error to report every time the editor starts.
			return found;
		}

		std::vector<std::filesystem::path> folders;
		for (const auto &entry : std::filesystem::directory_iterator(root, failed)) {
			if (entry.is_directory(failed)) {
				folders.push_back(entry.path());
			}
		}
		if (failed) {
			return found;
		}

		// Sorted, because a directory walk is not ordered and plugins run in
		// this order - one may build on what another left in the world.
		std::sort(folders.begin(), folders.end());

		for (const std::filesystem::path &folder : folders) {
			const std::filesystem::path manifest = folder / "plugin.json";
			if (!std::filesystem::is_regular_file(manifest, failed)) {
				// Somebody's notes, not a broken plugin.
				continue;
			}

			LoadedPlugin plugin;
			plugin.Root = folder;

			std::string text;
			if (!ReadWhole(manifest, text)) {
				plugin.Error = "could not read " + manifest.string();
				plugin.DefinitionValid = false;
				plugin.Manifest.Name = folder.filename().string();
				found.push_back(std::move(plugin));
				continue;
			}

			if (!ParsePluginManifest(text, plugin.Manifest, plugin.Error)) {
				// **Returned rather than skipped.** A folder with no manifest is
				// not a plugin; a folder whose manifest is broken is one, and
				// saying so is the whole point of walking it.
				plugin.DefinitionValid = false;
				plugin.Manifest.Name = folder.filename().string();
				found.push_back(std::move(plugin));
				continue;
			}

			if (plugin.Manifest.Id.empty()) {
				plugin.Manifest.Id = folder.filename().string();
			}

			const auto duplicate = std::find_if(found.begin(), found.end(), [&](const LoadedPlugin &other) {
				return PluginIdentity(other) == plugin.Manifest.Id;
			});
			if (duplicate != found.end()) {
				plugin.Error = "duplicate plugin id '" + plugin.Manifest.Id + "'";
				duplicate->Error = plugin.Error;
				plugin.DefinitionValid = false;
				duplicate->DefinitionValid = false;
			}

			found.push_back(std::move(plugin));
		}

		return found;
	}

	std::vector<LoadedPlugin> DiscoverStudioPlugins() {
		std::vector<LoadedPlugin> found = DiscoverPlugins(BundledPluginRoot());
		for (LoadedPlugin &plugin : found) {
			plugin.Bundled = true;
		}
		for (LoadedPlugin &installed : DiscoverPlugins(PluginRoot())) {
			const auto bundled = std::find_if(found.begin(), found.end(), [&](const LoadedPlugin &other) {
				return other.Bundled && PluginIdentity(other) == PluginIdentity(installed);
			});
			if (bundled != found.end()) {
				installed.Shadows = bundled->Root;
				*bundled = std::move(installed);
			} else {
				found.push_back(std::move(installed));
			}
		}
		return found;
	}

	static void StartPlugin(
		LoadedPlugin &plugin,
		engine::ecs::Store &store,
		const std::function<std::unique_ptr<engine::script::HostSurface>(LoadedPlugin &)> &surface,
		PluginRunTarget target,
		engine::world::WorldId world,
		PluginBindingRegistry *bindings,
		const engine::script::ComputeBridgeFactory &compute
	) {
		if (plugin.Running && plugin.Vm != nullptr && plugin.Tree.Instance() != engine::ecs::NULL_ENTITY &&
			plugin.Language == engine::script::Language::Luau) {
			plugin.Vm->FireHostEvent(plugin.Tree.Instance(), "Unloading", {});
		}
		plugin.Tree.Reset();
		plugin.Files.clear();
		plugin.Actions.clear();
		plugin.Menus.clear();
		plugin.Showing = {};
		plugin.Filing = {};
		plugin.Mouse = engine::ecs::NULL_ENTITY;
		plugin.Activated = false;
		plugin.ExclusiveMouse = false;
		plugin.Vm.reset();
		plugin.Surface.reset();
		plugin.PendingHistory.clear();
		plugin.Running = false;
		plugin.Faults = 0;
		plugin.OnUndo = {};
		plugin.OnRedo = {};
		plugin.OnRecordingStarted = {};
		plugin.OnRecordingFinished = {};
		plugin.OnSelectionChanged = {};
		plugin.Target = target;
		plugin.World = world;
		plugin.Bindings = bindings;

		if (!plugin.DefinitionValid || !plugin.Error.empty()) {
			return;
		}
		if (!plugin.Manifest.Enabled) {
			plugin.Error = "switched off";
			return;
		}
		if (!RunsIn(plugin.Manifest.Runs, target)) {
			plugin.Error = std::string("does not run in ") + Describe(target);
			return;
		}
		plugin.Toolbars.clear();
		plugin.Widgets.clear();

		const std::filesystem::path main = plugin.Root / plugin.Manifest.Main;
		std::error_code missing;
		const bool hasMain = std::filesystem::is_regular_file(main, missing);

		plugin.Language = hasMain ? LanguageOf(main) : engine::script::Language::Luau;

		// The folder becomes the plugin's instance tree before anything runs,
		// so the entry script can reach `script.Parent` and require siblings.
		const std::vector<Entity> scripts = BuildPluginInstances(plugin, store);
		if (scripts.empty()) {
			plugin.Tree.Reset();
			plugin.Files.clear();
			plugin.Error =
				hasMain ? "could not build the plugin's instances" : "no such file: " + plugin.Manifest.Main;
			return;
		}

		engine::script::RuntimeLimits limits;
		limits.Role.Server = target == PluginRunTarget::PlaytestServer;
		limits.Role.Client = target == PluginRunTarget::PlaytestClient;
		limits.Role.Studio = true;
		limits.Origin = engine::script::ScriptOrigin::Plugin;
		limits.MemoryBytes = plugin.Manifest.MemoryMegabytes * 1024u * 1024u;
		limits.Compute = compute;
		limits.BareChunkNames = true;

		// Captured by address for the reason `MakePluginSurface` holds the
		// plugin by reference: a started plugin list does not reallocate.
		LoadedPlugin *self = &plugin;
		limits.Modules.Resolve =
			[self, &store](Entity requirer, std::string_view path, Entity &module, std::string &error) {
				return ResolvePluginRequire(*self, store, requirer, path, module, error);
			};
		limits.Modules.ChunkName = [self](Entity module) {
			const auto found = self->Files.find(module.Id);
			return found != self->Files.end() ? found->second : std::string();
		};

		plugin.Vm = engine::script::MakeRuntime(store, plugin.Language, limits);
		if (plugin.Vm == nullptr) {
			plugin.Tree.Reset();
			plugin.Error = "could not start a runtime";
			return;
		}

		if (surface) {
			plugin.Surface = surface(plugin);
			if (plugin.Surface != nullptr) {
				plugin.Vm->SetHost(plugin.Surface.get());
			}
		}

		// `main` first, then every other `Script` and `LocalScript` in tree
		// order: one runtime, so they share `plugin` and one module cache.
		for (const Entity script : scripts) {
			if (plugin.Vm->RunInstance(script)) continue;
			plugin.Error = plugin.Vm->LastError();
			plugin.Vm.reset();
			plugin.Surface.reset();
			plugin.Tree.Reset();
			return;
		}

		plugin.Running = true;
		plugin.Error.clear();
		// The backend is named so a machine without native code support, where
		// a `--!native` plugin runs several times slower, shows in the log.
		ENGINE_INFO(
			"plugin '{}' started ({})",
			plugin.Manifest.Name,
			plugin.Vm->NativeCode() ? "native" : "interpreted"
		);
	}

	void StartPlugins(
		std::vector<LoadedPlugin> &plugins,
		engine::ecs::Store &store,
		const std::function<std::unique_ptr<engine::script::HostSurface>(LoadedPlugin &)> &surface,
		PluginRunTarget target,
		engine::world::WorldId world,
		PluginBindingRegistry *bindings,
		engine::script::ComputeBridgeFactory compute
	) {
		for (LoadedPlugin &plugin : plugins) {
			StartPlugin(plugin, store, surface, target, world, bindings, compute);
		}
	}
	size_t BeatPlugins(std::vector<LoadedPlugin> &plugins, float delta) {
		size_t beaten = 0;

		for (LoadedPlugin &plugin : plugins) {
			if (!plugin.Running || plugin.Vm == nullptr) {
				continue;
			}

			beaten++;
			ENGINE_PROFILE_DYNAMIC(
				"plugin beat", std::string_view(plugin.Manifest.Name), engine::core::ProfileCategory::Script
			);
			if (plugin.Vm->Heartbeat(delta)) {
				continue;
			}

			plugin.Faults++;
			plugin.Error = plugin.Vm->LastError();

			// **Switched off rather than logged every frame.** A plugin whose
			// heartbeat raises does it again next frame and every frame after,
			// which is a log nobody can read and a profile nobody can use.
			if (plugin.Faults >= PLUGIN_FAULT_LIMIT) {
				plugin.Running = false;
				ENGINE_ERROR(
					"plugin '{}' switched off after {} fault(s): {}",
					plugin.Manifest.Name,
					plugin.Faults,
					plugin.Error
				);
			}
		}

		return beaten;
	}

	void StartCppPlugins(
		std::vector<LoadedCppPlugin> &plugins,
		const std::vector<CppPluginDefinition> &definitions,
		engine::ecs::Store &store,
		PluginBindingRegistry &bindings,
		PluginRunTarget target,
		engine::world::WorldId world,
		Editor *owner
	) {
		PluginUseScope usingPlugins(owner);
		StopCppPlugins(plugins);
		plugins.reserve(definitions.size());

		for (const CppPluginDefinition &definition : definitions) {
			plugins.emplace_back();
			LoadedCppPlugin &plugin = plugins.back();
			plugin.Definition = definition;
			plugin.Manifest = definition.Manifest;
			plugin.Root = "@cpp/" + definition.Manifest.Id;
			plugin.Native = true;
			plugin.Context = CppPluginContext{owner, &store, world, target, &plugin, &plugin.Bindings};

			if (!plugin.Manifest.Enabled) {
				plugin.Error = "switched off";
				continue;
			}
			if (!RunsIn(plugin.Manifest.Runs, target)) {
				plugin.Error = std::string("does not run in ") + Describe(target);
				continue;
			}
			if (!plugin.Definition.Open) {
				plugin.Error = "native plugin has no open function";
				plugin.DefinitionValid = false;
				continue;
			}

			plugin.Bindings = bindings.OpenScope();
			try {
				if (!plugin.Definition.Open(plugin.Context, plugin.Error)) {
					plugin.Bindings.Close();
					continue;
				}
			} catch (const std::exception &failure) {
				plugin.Error = failure.what();
				plugin.Bindings.Close();
				continue;
			} catch (...) {
				plugin.Error = "native plugin raised an unknown exception while opening";
				plugin.Bindings.Close();
				continue;
			}

			plugin.Running = true;
			plugin.Error.clear();
			ENGINE_INFO("C++ plugin '{}' started in {}", plugin.Manifest.Name, Describe(target));
		}
	}

	static void CloseCppPlugin(LoadedCppPlugin &plugin) {
		if (plugin.Running && plugin.Definition.Close) {
			try {
				plugin.Definition.Close(plugin.Context);
			} catch (const std::exception &failure) {
				ENGINE_ERROR("C++ plugin '{}' close failed: {}", plugin.Manifest.Name, failure.what());
			} catch (...) {
				ENGINE_ERROR("C++ plugin '{}' close failed with an unknown exception", plugin.Manifest.Name);
			}
		}
		plugin.Running = false;
		plugin.Bindings.Close();
	}

	size_t BeatCppPlugins(std::vector<LoadedCppPlugin> &plugins, float delta) {
		PluginUseScope usingPlugins(plugins.empty() ? nullptr : plugins.front().Context.Owner);
		size_t beaten = 0;
		for (LoadedCppPlugin &plugin : plugins) {
			if (!plugin.Running || !plugin.Definition.Heartbeat) {
				continue;
			}
			beaten++;
			ENGINE_PROFILE_DYNAMIC(
				"plugin beat", std::string_view(plugin.Manifest.Name), engine::core::ProfileCategory::Script
			);
			bool ok = false;
			try {
				ok = plugin.Definition.Heartbeat(plugin.Context, delta, plugin.Error);
			} catch (const std::exception &failure) {
				plugin.Error = failure.what();
			} catch (...) {
				plugin.Error = "native plugin raised an unknown exception while beating";
			}
			if (ok) {
				continue;
			}
			plugin.Faults++;
			if (plugin.Faults >= PLUGIN_FAULT_LIMIT) {
				ENGINE_ERROR(
					"C++ plugin '{}' switched off after {} fault(s): {}",
					plugin.Manifest.Name,
					plugin.Faults,
					plugin.Error
				);
				CloseCppPlugin(plugin);
			}
		}
		return beaten;
	}

	void StopCppPlugins(std::vector<LoadedCppPlugin> &plugins) {
		PluginUseScope usingPlugins(plugins.empty() ? nullptr : plugins.front().Context.Owner);
		for (auto at = plugins.rbegin(); at != plugins.rend(); ++at) {
			CloseCppPlugin(*at);
		}
		plugins.clear();
	}

	// A playtest world is discarded whole at Stop, so its plugins' instances
	// are let go rather than destroyed one by one.
	static void ForgetPluginTrees(std::vector<LoadedPlugin> &plugins) {
		for (LoadedPlugin &plugin : plugins)
			plugin.Tree.Forget();
	}

	PluginRuntimeSet::~PluginRuntimeSet() {
		Bindings.OnChanged({});
		ForgetPluginTrees(Scripts);
		Scripts.clear();
		StopCppPlugins(Cpp);
	}

	PluginRuntimeSet::PluginRuntimeSet(PluginRunTarget target, WorldId world)
		: World(world), Target(target), Bindings(target) {}

	// --- the editor's half ---------------------------------------------------

	void Editor::StopPlaytestPlugins(WorldId world) {
		PluginUseScope usingPlugins(this);
		for (auto at = PlaytestPluginSets.begin(); at != PlaytestPluginSets.end();) {
			PluginRuntimeSet &set = **at;
			if (set.World != world) {
				at++;
				continue;
			}
			set.Bindings.OnChanged({});
			ForgetPluginTrees(set.Scripts);
			set.Scripts.clear();
			StopCppPlugins(set.Cpp);
			at = PlaytestPluginSets.erase(at);
		}
	}

	void Editor::DetachStudioPlugins(WorldId world) {
		const bool held =
			std::any_of(
				ScriptPlugins.begin(),
				ScriptPlugins.end(),
				[world](const LoadedPlugin &plugin) { return plugin.World == world; }
			) ||
			std::any_of(CppPlugins.begin(), CppPlugins.end(), [world](const LoadedCppPlugin &plugin) {
				return plugin.Context.World == world;
			});
		if (!held) return;
		StudioPluginBindings.OnChanged({});
		Plugins.clear();
		UnloadPlugins(ScriptPlugins);
		StopCppPlugins(CppPlugins);
		if (Active.IsValid() && Active != world) LoadPlugins(true);
	}

	void Editor::StopAllPlaytestPlugins() {
		PluginUseScope usingPlugins(this);
		for (const std::unique_ptr<PluginRuntimeSet> &set : PlaytestPluginSets) {
			set->Bindings.OnChanged({});
			ForgetPluginTrees(set->Scripts);
			set->Scripts.clear();
			StopCppPlugins(set->Cpp);
		}
		PlaytestPluginSets.clear();
	}

	void Editor::StartPlaytestPlugins(WorldId world, PluginRunTarget target) {
		if (Universe == nullptr || !world.IsValid() || target == PluginRunTarget::Studio) {
			return;
		}
		StopPlaytestPlugins(world);

		auto set = std::make_unique<PluginRuntimeSet>(target, world);

		std::vector<CppPluginDefinition> native = RegisteredCppPlugins();
		set->Scripts = DiscoverStudioPlugins();
		BlockCppOwnedPluginIdentities(set->Scripts, native);
		std::erase_if(native, [&](const CppPluginDefinition &definition) {
			return !RunsIn(definition.Manifest.Runs, target);
		});
		for (CppPluginDefinition &definition : native) {
			if (const auto found = PluginEnabled.find(definition.Manifest.Id); found != PluginEnabled.end()) {
				definition.Manifest.Enabled = found->second;
			}
		}

		std::erase_if(set->Scripts, [&](const LoadedPlugin &plugin) {
			return !RunsIn(plugin.Manifest.Runs, target);
		});
		for (LoadedPlugin &plugin : set->Scripts) {
			if (const auto found = PluginEnabled.find(PluginIdentity(plugin)); found != PluginEnabled.end()) {
				plugin.Manifest.Enabled = found->second;
			}
		}

		PluginRuntimeSet *runtimeSet = set.get();
		const auto compute = Renderer.ComputeForWorld(std::string(Universe->NameOf(world).Text()));
		Universe->Enter(world, [this, runtimeSet, &native, world, target, &compute](Store &store) {
			StartCppPlugins(runtimeSet->Cpp, native, store, runtimeSet->Bindings, target, world, this);
			StartPlugins(
				runtimeSet->Scripts,
				store,
				[this, &store](LoadedPlugin &plugin) {
					plugin.Vm->SetBreakpointHost(&BreakpointsHost());
					return MakePluginSurface(*this, plugin, store);
				},
				target,
				world,
				&runtimeSet->Bindings,
				compute
			);
		});

		runtimeSet->Bindings.OnChanged([runtimeSet] {
			for (LoadedPlugin &plugin : runtimeSet->Scripts) {
				if (plugin.Vm != nullptr && plugin.Surface != nullptr) {
					plugin.Vm->SetHost(plugin.Surface.get());
				}
			}
		});
		for (const LoadedCppPlugin &plugin : runtimeSet->Cpp) {
			if (!plugin.Running && !plugin.Error.empty()) {
				Say("C++ plugin '" + plugin.Manifest.Name + "' in " + Describe(target) + ": " + plugin.Error,
					engine::core::LogLevel::Warning);
			}
		}
		for (const LoadedPlugin &plugin : runtimeSet->Scripts) {
			if (!plugin.Running && !plugin.Error.empty()) {
				Say("plugin '" + plugin.Manifest.Name + "' in " + Describe(target) + ": " + plugin.Error,
					engine::core::LogLevel::Warning);
			}
		}
		PlaytestPluginSets.push_back(std::move(set));
	}

	void Editor::LoadPlugins(bool preservePlaytest) {
		LoadPluginsNow(preservePlaytest);
		// A plugin's main chunk may have asked for history while it started.
		RunPendingPluginHistory();
	}

	void Editor::RunPendingPluginHistory() {
		if (Universe == nullptr || WorldLifecycleBlocked()) return;
		// History can reload plugins and so move the vectors below. Each pass
		// takes one call and starts over, and the bound stops a plugin that
		// keeps queueing from holding the frame.
		size_t remaining = 0;
		const auto count = [&](std::vector<LoadedPlugin> &plugins) {
			for (const LoadedPlugin &plugin : plugins)
				remaining += plugin.PendingHistory.size();
		};
		count(ScriptPlugins);
		for (const std::unique_ptr<PluginRuntimeSet> &set : PlaytestPluginSets)
			count(set->Scripts);
		const auto next = [&]() -> LoadedPlugin * {
			for (LoadedPlugin &plugin : ScriptPlugins)
				if (!plugin.PendingHistory.empty()) return &plugin;
			for (const std::unique_ptr<PluginRuntimeSet> &set : PlaytestPluginSets)
				for (LoadedPlugin &plugin : set->Scripts)
					if (!plugin.PendingHistory.empty()) return &plugin;
			return nullptr;
		};
		for (; remaining > 0 && !WorldLifecycleBlocked(); --remaining) {
			LoadedPlugin *plugin = next();
			if (plugin == nullptr) return;
			LoadedPlugin::PendingHistoryCall call = std::move(plugin->PendingHistory.front());
			plugin->PendingHistory.erase(plugin->PendingHistory.begin());
			if (!plugin->Running || plugin->Vm == nullptr || plugin->Surface == nullptr) continue;
			const std::shared_ptr<engine::script::Runtime> vm = plugin->Vm;
			engine::script::HostValue result;
			std::string failure;
			const bool succeeded =
				RunPluginHistoryCall(*plugin, call.Method, call.Arguments, result, failure);
			ScriptEditWindow scripts(*this);
			vm->ResolveHostCall(call.Token, succeeded, std::move(result), std::move(failure));
		}
	}

	void Editor::LoadPluginsNow(bool preservePlaytest) {
		// Reload destroys plugin runtimes and their world references. Wait until
		// plugin callbacks and world operations have returned.
		if (PluginReloadInProgress) {
			return;
		}
		if (WorldLifecycleBlocked()) {
			if (PluginReloadPending)
				PluginReloadPreservesPlaytest &= preservePlaytest;
			else
				PluginReloadPreservesPlaytest = preservePlaytest;
			PluginReloadPending = true;
			return;
		}
		if (PluginReloadPending) preservePlaytest &= PluginReloadPreservesPlaytest;
		PluginReloadPending = false;
		PluginReloadPreservesPlaytest = false;
		struct ReloadScope {
			bool &Active;
			explicit ReloadScope(bool &active) : Active(active) {
				Active = true;
			}
			~ReloadScope() {
				Active = false;
			}
		} reloading(PluginReloadInProgress);
		// The plugins that armed the script edit capture are going. What they
		// wrote since its last comparison is recorded, then it stops watching.
		if (ScriptEdits.Armed() && Universe != nullptr && Commands != nullptr && !Universe->TickInFlight()) {
			(void)Universe->Enter(ScriptEdits.World(), [this](Store &store) {
				ScriptEdits.Flush(store, *Commands);
			});
		}
		ScriptEdits.Release(Universe.get());
		// Every plugin holds a `Store &`. Stopping them before the discovery
		// replaces the list is what stops a runtime outliving the world it was
		// started against.
		std::vector<std::pair<WorldId, PluginRunTarget>> playtestContexts;
		if (!preservePlaytest) {
			playtestContexts.reserve(PlaytestPluginSets.size());
			for (const std::unique_ptr<PluginRuntimeSet> &set : PlaytestPluginSets) {
				playtestContexts.emplace_back(set->World, set->Target);
			}
			StopAllPlaytestPlugins();
		}
		StudioPluginBindings.OnChanged({});
		Plugins.clear();
		UnloadPlugins(ScriptPlugins);
		StopCppPlugins(CppPlugins);
		PublishedSelection.clear();
		InvalidateToolbarLayout();
		PluginReloader.Reset();
		PluginReloadRoots.clear();
		NextPluginRootScanSeconds = 0.0;

		if (!ToolbarPreferencesLoaded) {
			ToolbarPreferencesLoaded = true;
			std::string error;
			const std::filesystem::path path = ConfigPath("toolbar.json");
			if (std::filesystem::exists(path) && !LoadToolbarPreferences(path, ToolbarPrefs, error)) {
				Say(error, engine::core::LogLevel::Warning);
			}
		}
		if (!PluginStateLoaded) {
			PluginStateLoaded = true;
			std::string error;
			const std::filesystem::path path = ConfigPath("plugins.json");
			if (std::filesystem::exists(path) && !LoadPluginState(path, PluginEnabled, error)) {
				Say(error, engine::core::LogLevel::Warning);
			}
		}

		if (Universe == nullptr || !Active.IsValid()) {
			return;
		}

		RegisterSelectionComponent();
		ScriptPlugins = DiscoverStudioPlugins();
		for (LoadedPlugin &plugin : ScriptPlugins) {
			if (PluginIdentity(plugin) == "atomic.default-studio") {
				plugin.Error = "plugin id is reserved by Default Studio";
				plugin.DefinitionValid = false;
			}
			if (const auto found = PluginEnabled.find(PluginIdentity(plugin)); found != PluginEnabled.end()) {
				plugin.Manifest.Enabled = found->second;
			}
			PluginReloadRoots.push_back(
				PluginReloadRoot{plugin.Root.lexically_normal().generic_string(), plugin.Root}
			);
			if (!plugin.Shadows.empty()) {
				PluginReloadRoots.push_back(
					PluginReloadRoot{plugin.Shadows.lexically_normal().generic_string(), plugin.Shadows}
				);
			}
		}

		std::vector<CppPluginDefinition> native;
		native.push_back(MakeDefaultStudioPlugin());
		native.push_back(MakeExplorerPropertiesPlugin());
		const uint64_t registryRevision = CppPluginRegistryRevision();
		std::vector<CppPluginDefinition> registered = RegisteredCppPlugins();
		native.insert(native.end(), registered.begin(), registered.end());
		BlockCppOwnedPluginIdentities(ScriptPlugins, native);
		for (CppPluginDefinition &definition : native) {
			if (const auto found = PluginEnabled.find(definition.Manifest.Id); found != PluginEnabled.end()) {
				definition.Manifest.Enabled = found->second;
			}
		}

		const auto compute = Renderer.ComputeForWorld(std::string(Universe->NameOf(Active).Text()));
		Universe->Enter(Active, [this, &native, &compute](Store &store) {
			StartCppPlugins(
				CppPlugins, native, store, StudioPluginBindings, PluginRunTarget::Studio, Active, this
			);
			StartPlugins(
				ScriptPlugins,
				store,
				[this, &store](LoadedPlugin &plugin) {
					plugin.Vm->SetBreakpointHost(&BreakpointsHost());
					return MakePluginSurface(*this, plugin, store);
				},
				PluginRunTarget::Studio,
				Active,
				&StudioPluginBindings,
				compute
			);
		});

		Plugins.reserve(CppPlugins.size() + ScriptPlugins.size());
		for (LoadedCppPlugin &plugin : CppPlugins) {
			Plugins.push_back(&plugin);
		}
		for (LoadedPlugin &plugin : ScriptPlugins) {
			Plugins.push_back(&plugin);
		}
		StudioPluginBindings.OnChanged([this] {
			for (LoadedPlugin &plugin : ScriptPlugins) {
				if (plugin.Vm != nullptr && plugin.Surface != nullptr) {
					plugin.Vm->SetHost(plugin.Surface.get());
				}
			}
			if (CommandHost.Vm != nullptr && CommandHost.Surface != nullptr) {
				CommandHost.Vm->SetHost(CommandHost.Surface.get());
			}
		});
		SeenCppPluginRegistryRevision = registryRevision;
		for (const auto &[world, target] : playtestContexts) {
			StartPlaytestPlugins(world, target);
		}

		size_t running = 0;
		for (const PluginPresentation *plugin : Plugins) {
			if (plugin->Running) {
				running++;
				continue;
			}
			if (!RunsIn(plugin->Manifest.Runs, PluginRunTarget::Studio)) {
				continue;
			}
			// Named on the way in rather than only in the panel, because the
			// output pane is where somebody is already looking when a plugin
			// they just installed does nothing.
			Say("plugin '" + plugin->Manifest.Name + "': " + plugin->Error, engine::core::LogLevel::Warning);
		}

		Say("plugins: " + std::to_string(running) + " of " + std::to_string(Plugins.size()) + " running");
	}

	std::string Editor::ActiveWorldName() const {
		if (Universe == nullptr || !Active.IsValid()) {
			return {};
		}
		return std::string(Universe->NameOf(Active).Text());
	}

	bool Editor::HasActiveWorld() const {
		return Universe != nullptr && Active.IsValid();
	}

	void Editor::WithSelectionWorld(const std::function<void(engine::ecs::Store &)> &body) {
		if (Universe == nullptr || !SelectionWorld.IsValid()) {
			// **A no-op rather than a refusal**, because "nothing is open" is an
			// ordinary state for a plugin's heartbeat to run in and a plugin
			// should not have to guard every call against it.
			return;
		}
		Universe->Enter(SelectionWorld, body);
	}

	void Editor::PublishSelection() {
		if (Universe == nullptr || !SelectionWorld.IsValid()) {
			return;
		}

		std::vector<Entity> wanted(Selection.begin(), Selection.end());
		std::sort(wanted.begin(), wanted.end(), [](Entity left, Entity right) { return left.Id < right.Id; });

		// **Nothing written when nothing changed**, which is not a
		// micro-optimisation: a tag written every frame moves
		// `Store::ChangeVersion` every frame, and `physics::SyncBroadphase`
		// reads that counter to decide whether static geometry moved. Publishing
		// unconditionally would rebuild the static index every tick, forever -
		// the exact failure `physics/AGENTS.md` names.
		if (wanted == PublishedSelection) {
			return;
		}

		const engine::ecs::ComponentId id =
			engine::ecs::Components::Find(engine::core::Name(std::string(SELECTED_COMPONENT).c_str()));
		if (!id.IsValid()) {
			return;
		}

		Universe->Enter(SelectionWorld, [&](Store &store) {
			for (const Entity entity : PublishedSelection) {
				if (store.Alive(entity)) {
					store.RemoveComponent(entity, id);
				}
			}
			for (const Entity entity : wanted) {
				if (store.Alive(entity)) {
					store.SetComponent(entity, id, nullptr);
				}
			}
		});

		PublishedSelection = std::move(wanted);
		PluginSelectionChanged = true;
	}

	// A script widget's open state has two writers: the host's menus and
	// toolbar, which set `PluginWidget::Open`, and the script, which sets its
	// `DockWidgetPluginGui.Enabled` layer. `SynchronizedOpen` is the value both
	// agreed on last, so whichever side moved away from it wins.
	void Editor::SyncScriptWidgetOpen(PluginPresentation &plugin) {
		LoadedPlugin *script = ScriptOwner(plugin);
		if (script == nullptr || Universe == nullptr || !script->World.IsValid()) {
			return;
		}
		Universe->Enter(script->World, [&](Store &store) {
			for (PluginWidget &widget : plugin.Widgets) {
				const auto *layer = store.Get<engine::gui::Layer>(widget.Gui);
				if (layer == nullptr) continue;
				if (widget.Open != widget.SynchronizedOpen) {
					// Taken as mutable only for a real write. `GetMutable` counts
					// as one, and a world written every frame never lets the
					// static collider index or the interface compile rest.
					store.GetMutable<engine::gui::Layer>(widget.Gui)->Enabled = widget.Open;
				} else {
					widget.Open = layer->Enabled;
				}
				widget.SynchronizedOpen = widget.Open;
			}
		});
	}

	void Editor::PumpPlugins(float delta) {
		ENGINE_PROFILE_CAT("plugins", engine::core::ProfileCategory::Render);
		if (Universe == nullptr || ShutdownPending || WorldLifecycleBlocked()) {
			return;
		}
		ApplyPendingRunActions();
		if (Universe == nullptr || ShutdownPending || WorldLifecycleBlocked()) {
			return;
		}
		if (PluginReloadPending && PluginWidgetDrawDepth == 0 &&
			(Universe == nullptr || !Universe->IsEntering())) {
			LoadPlugins(PluginReloadPreservesPlaytest);
			return;
		}

		if (SeenCppPluginRegistryRevision != CppPluginRegistryRevision()) {
			LoadPlugins();
			return;
		}
		if (Plugins.empty()) {
			return;
		}

		const double nowSeconds = engine::core::Clock::Seconds();
		if (nowSeconds >= NextPluginRootScanSeconds) {
			NextPluginRootScanSeconds = nowSeconds + 0.25;
			std::vector<std::filesystem::path> onDisk = PluginFoldersUnder(BundledPluginRoot());
			for (std::filesystem::path &installed : PluginFoldersUnder(PluginRoot())) {
				onDisk.push_back(std::move(installed));
			}
			std::sort(onDisk.begin(), onDisk.end());
			std::vector<std::filesystem::path> loaded;
			loaded.reserve(PluginReloadRoots.size());
			for (const PluginReloadRoot &root : PluginReloadRoots) {
				loaded.push_back(root.Path.lexically_normal());
			}
			std::sort(loaded.begin(), loaded.end());
			if (onDisk != loaded) {
				PluginReloader.RequestRescan(nowSeconds);
			}
		}

		const PluginReloadBatch reload = PluginReloader.Pump(PluginReloadRoots, nowSeconds);
		for (const PluginReloadIssue &issue : reload.Issues) {
			Say("plugin '" + issue.PluginId + "': hot reload could not inspect " + issue.Root.string() +
					": " + issue.Error.message(),
				engine::core::LogLevel::Warning);
		}
		if (reload.Action != PluginReloadAction::None) {
			// One source definition may have Studio, server, and several client
			// instances. Rebuilding all contexts keeps those instances on the
			// same source revision and closes their old bindings first.
			LoadPlugins();
			return;
		}

		// A menu's open or close reaches `widget.Enabled` before the heartbeat
		// reads it.
		for (PluginPresentation *plugin : Plugins) {
			if (plugin->Running) SyncScriptWidgetOpen(*plugin);
		}

		// **The selection first, so a plugin's heartbeat sees this frame's.** A
		// plugin that read a selection one frame stale would act on what was
		// selected before the click that ran it.
		PublishSelection();
		// Calls queued by last frame's clicks and draws run first, so their
		// callers resume in the beat below.
		RunPendingPluginHistory();
		{
			PluginUseScope usingPlugins(this);
			ScriptEditWindow scripts(*this);

			const size_t runningBefore = static_cast<size_t>(
				std::count_if(Plugins.begin(), Plugins.end(), [](const PluginPresentation *plugin) {
					return plugin->Running;
				})
			);
			// Menus closed last frame answer their `ShowAsync` callers.
			ResolvePluginMenus();
			// Dialogs that closed answer their file calls.
			ResolvePluginFiles(ScriptPlugins);
			if (PluginSelectionChanged) {
				PluginSelectionChanged = false;
				for (LoadedPlugin &plugin : ScriptPlugins)
					InvokePlugin(plugin, plugin.OnSelectionChanged, false, {});
			}
			// The active plugin's mouse events, queued by the overlay last frame.
			std::vector<std::string> mouseEvents;
			mouseEvents.swap(PendingPluginMouseEvents);
			for (LoadedPlugin &plugin : ScriptPlugins) {
				if (!plugin.Activated || plugin.Mouse == engine::ecs::NULL_ENTITY) continue;
				for (const std::string &event : mouseEvents)
					FirePluginEvent(plugin, plugin.Mouse, event);
			}

			// An edit world never ticks, so nothing indexes its colliders for
			// `workspace:Raycast` and the other queries. Index each edit world a
			// plugin runs in before the beat. The static index rebuilds only
			// when the world changed, which is the same cost a ticking world pays.
			std::vector<engine::world::WorldId> indexed;
			for (const LoadedPlugin &plugin : ScriptPlugins) {
				if (!plugin.World.IsValid() || IsRunning(plugin.World) || IsReplicaWorld(plugin.World) ||
					std::find(indexed.begin(), indexed.end(), plugin.World) != indexed.end())
					continue;
				indexed.push_back(plugin.World);
				Universe->Enter(plugin.World, [](Store &store) { engine::physics::SyncBroadphase(store); });
			}

			size_t beaten = BeatPlugins(ScriptPlugins, delta) + BeatCppPlugins(CppPlugins, delta);
			for (const std::unique_ptr<PluginRuntimeSet> &set : PlaytestPluginSets) {
				beaten += BeatPlugins(set->Scripts, delta);
				beaten += BeatCppPlugins(set->Cpp, delta);
			}
			(void)beaten;

			// The overlay accumulates an edit world's pointer motion for its
			// plugins (`FeedEditPointer`); this beat has delivered it.
			for (const LoadedPlugin &plugin : ScriptPlugins) {
				if (!plugin.World.IsValid() || IsRunning(plugin.World) || IsReplicaWorld(plugin.World))
					continue;
				Universe->Enter(plugin.World, [](Store &store) {
					const auto *input = store.Resource<engine::scene::InputState>();
					if (input != nullptr && (input->MouseDelta.X != 0.0f || input->MouseDelta.Y != 0.0f))
						store.ResourceMutable<engine::scene::InputState>()->MouseDelta = {};
				});
			}
			const size_t runningAfter = static_cast<size_t>(
				std::count_if(Plugins.begin(), Plugins.end(), [](const PluginPresentation *plugin) {
					return plugin->Running;
				})
			);
			if (runningAfter != runningBefore) {
				InvalidateToolbarLayout();
			}
		}
		// And the ones this beat queued, so history moves on the frame it was asked.
		RunPendingPluginHistory();
		// A world lifecycle request a plugin made during its beat was held for
		// the same reason; it runs here too.
		if (FactoryHost != nullptr && FactoryHost->Session() != nullptr)
			FactoryHost->Session()->RunDeferredRequests();
	}

	void Editor::FirePluginEvent(
		LoadedPlugin &plugin, Entity subject, std::string_view event, engine::script::HostArguments arguments
	) {
		if (!plugin.Running || plugin.Vm == nullptr || subject == engine::ecs::NULL_ENTITY) {
			return;
		}
		ScriptEditWindow scripts(*this);
		if (plugin.Vm->FireHostEvent(subject, event, arguments)) {
			return;
		}
		plugin.Faults++;
		plugin.Error = plugin.Vm->LastError();
		if (plugin.Faults >= PLUGIN_FAULT_LIMIT) {
			plugin.Running = false;
			InvalidateToolbarLayout();
			Say("plugin '" + plugin.Manifest.Name + "' switched off: " + plugin.Error,
				engine::core::LogLevel::Error);
		}
	}

	void Editor::ActivatePlugin(LoadedPlugin *plugin, bool exclusiveMouse) {
		// One active plugin, as in Roblox: whoever held it hears `Deactivation`
		// before the new one takes over.
		for (LoadedPlugin &other : ScriptPlugins) {
			if (&other == plugin || !other.Activated) continue;
			other.Activated = false;
			other.ExclusiveMouse = false;
			FirePluginEvent(other, other.Tree.Instance(), "Deactivation");
		}
		if (plugin != nullptr) {
			plugin->Activated = true;
			plugin->ExclusiveMouse = exclusiveMouse;
		}
	}

	void Editor::InvokePlugin(
		LoadedPlugin &plugin,
		engine::script::HostCallback callback,
		bool drawing,
		engine::script::HostArguments arguments
	) {
		if (!plugin.Running || plugin.Vm == nullptr || !callback.Valid()) {
			return;
		}

		// **The gate is opened around the call and closed after it**, so
		// "am I drawing" is a fact about where a host call came from rather than
		// a promise the plugin makes. A `plugin.Label` from a heartbeat would
		// otherwise draw into whatever window the editor was building.
		if (plugin.Surface != nullptr && drawing) {
			SetPluginDrawing(*plugin.Surface, true);
		}

		ScriptEditWindow scripts(*this);
		const bool ok = plugin.Vm->Invoke(callback, arguments);

		if (plugin.Surface != nullptr && drawing) {
			SetPluginDrawing(*plugin.Surface, false);
		}

		if (ok) {
			return;
		}

		// **A handler that raised is counted with the heartbeat's faults**, and
		// for the same reason: a render callback that throws does it every frame
		// its window is open, which is a log nobody can read.
		plugin.Faults++;
		plugin.Error = plugin.Vm->LastError();

		if (plugin.Faults >= PLUGIN_FAULT_LIMIT) {
			plugin.Running = false;
			InvalidateToolbarLayout();
			Say("plugin '" + plugin.Manifest.Name + "' switched off: " + plugin.Error,
				engine::core::LogLevel::Error);
		}
	}

	namespace {
		// The ImGui keys a plugin widget's NodeCanvas edits with, under the
		// modifiers held this frame. `client::NodeCanvasActionFor` is the same
		// table for the game's keyboard.
		std::vector<std::pair<ImGuiKey, engine::gui::NodeCanvasAction>>
		PluginNodeCanvasKeys(const ImGuiIO &io) {
			using engine::gui::NodeCanvasAction;
			if (io.KeyCtrl) {
				return {
					{ImGuiKey_D, NodeCanvasAction::Duplicate},
					{ImGuiKey_A, NodeCanvasAction::SelectAll},
					{ImGuiKey_Z, io.KeyShift ? NodeCanvasAction::Redo : NodeCanvasAction::Undo},
					{ImGuiKey_Y, NodeCanvasAction::Redo},
					{ImGuiKey_C, NodeCanvasAction::Copy},
					{ImGuiKey_X, NodeCanvasAction::Cut},
					{ImGuiKey_V, NodeCanvasAction::Paste},
				};
			}
			return {
				{ImGuiKey_Delete, NodeCanvasAction::Delete},
				{ImGuiKey_Backspace, NodeCanvasAction::Delete},
				{ImGuiKey_F, NodeCanvasAction::Frame},
				{ImGuiKey_Escape, NodeCanvasAction::Cancel},
				{ImGuiKey_Tab, NodeCanvasAction::Insert},
			};
		}

		const PluginMenuRecord *MenuOf(const LoadedPlugin &plugin, Entity instance) {
			for (const PluginMenuRecord &menu : plugin.Menus)
				if (menu.Instance == instance) return &menu;
			return nullptr;
		}

		// Draws `menu`'s rows into the open popup or submenu. Submenus nest to a
		// fixed depth, so a menu added to itself draws a bounded tree.
		void
		DrawMenuRows(const LoadedPlugin &plugin, const PluginMenuRecord &menu, int depth, Entity &chosen) {
			constexpr int MAXIMUM_DEPTH = 8;
			for (const PluginMenuRecord::Row &row : menu.Rows) {
				if (row.Target == engine::ecs::NULL_ENTITY) {
					ImGui::Separator();
					continue;
				}
				if (row.Submenu) {
					const PluginMenuRecord *inner = MenuOf(plugin, row.Target);
					if (inner == nullptr || depth >= MAXIMUM_DEPTH) continue;
					const std::string label = inner->Title + "###" + std::to_string(depth) + "." + inner->Id;
					if (ImGui::BeginMenu(label.c_str())) {
						DrawMenuRows(plugin, *inner, depth + 1, chosen);
						ImGui::EndMenu();
					}
					continue;
				}
				for (const PluginActionRecord &action : plugin.Actions) {
					if (action.Instance != row.Target) continue;
					const std::string label =
						(action.Text.empty() ? action.Id : action.Text) + "###" + action.Id;
					if (ImGui::MenuItem(label.c_str())) chosen = action.Instance;
					if (!action.StatusTip.empty() && ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", action.StatusTip.c_str());
					break;
				}
			}
		}
	}

	void Editor::DrawPluginMenuPopups() {
		for (LoadedPlugin &plugin : ScriptPlugins) {
			LoadedPlugin::ShownMenu &shown = plugin.Showing;
			if (shown.Token == 0 || shown.Closed) continue;
			const PluginMenuRecord *menu = MenuOf(plugin, shown.Menu);
			if (menu == nullptr) {
				shown.Closed = true;
				continue;
			}
			const std::string id = "##plugin-menu." + PluginIdentity(plugin);
			if (!shown.Opened) {
				ImGui::OpenPopup(id.c_str());
				shown.Opened = true;
			}
			if (!ImGui::BeginPopup(id.c_str())) {
				// Clicked away or closed: a dismissal answers nil.
				shown.Closed = true;
				continue;
			}
			Entity chosen;
			DrawMenuRows(plugin, *menu, 0, chosen);
			if (chosen != engine::ecs::NULL_ENTITY) {
				shown.Chosen = chosen;
				shown.Closed = true;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	void Editor::ResolvePluginMenus() {
		for (LoadedPlugin &plugin : ScriptPlugins) {
			if (plugin.Showing.Token == 0 || !plugin.Showing.Closed) continue;
			const LoadedPlugin::ShownMenu shown = plugin.Showing;
			plugin.Showing = {};
			if (!plugin.Running || plugin.Vm == nullptr) continue;
			// Roblox answers the chosen action and fires its `Triggered` too.
			engine::script::HostValue answer;
			if (shown.Chosen != engine::ecs::NULL_ENTITY)
				answer = engine::script::HostValue::Of(shown.Chosen);
			plugin.Vm->ResolveHostCall(shown.Token, true, std::move(answer), {});
			if (shown.Chosen != engine::ecs::NULL_ENTITY) FirePluginEvent(plugin, shown.Chosen, "Triggered");
		}
	}

	void Editor::DrawPluginWidgets() {
		struct DrawScope {
			size_t &Depth;
			bool Active = true;
			explicit DrawScope(size_t &depth) : Depth(depth) {
				Depth++;
			}
			void Finish() {
				if (Active) {
					Depth--;
					Active = false;
				}
			}
			~DrawScope() {
				Finish();
			}
		} drawing(PluginWidgetDrawDepth);
		constexpr size_t MAXIMUM_PLUGIN_GROUP_IMAGE_CACHE_BYTES = 64u * 1024u * 1024u;
		const uint64_t resourceRevision = Renderer.ResourceRevision();
		size_t groupImageCacheBytes = 0;
		for (PluginPresentation *plugin : Plugins) {
			for (PluginWidget &widget : plugin->Widgets) {
				widget.GroupImages.BeginRevision(resourceRevision);
				groupImageCacheBytes += widget.GroupImages.Size();
			}
		}

		size_t viewportImageSlot = PreviewSlot() + 1;
		for (PluginPresentation *pluginPointer : Plugins) {
			PluginPresentation &plugin = *pluginPointer;
			if (!plugin.Running) {
				continue;
			}

			const size_t widgetCount = plugin.Widgets.size();
			for (size_t widgetIndex = 0; widgetIndex < widgetCount; widgetIndex++) {
				if (widgetIndex >= plugin.Widgets.size()) break;
				PluginWidget &widget = plugin.Widgets[widgetIndex];
				LoadedPlugin *script = ScriptOwner(plugin);
				SyncScriptWidgetOpen(plugin);
				bool *builtinOpen = nullptr;
				switch (widget.BuiltinPanel) {
				case BuiltinStudioPanel::Explorer:
					builtinOpen = &ShowExplorer;
					break;
				case BuiltinStudioPanel::Properties:
					builtinOpen = &ShowProperties;
					break;
				case BuiltinStudioPanel::ComponentInspector:
					builtinOpen = &ShowComponents;
					break;
				case BuiltinStudioPanel::DatasetEditor:
					builtinOpen = &ShowDatasets;
					break;
				case BuiltinStudioPanel::RobloxImport:
					builtinOpen = &ShowRobloxImport;
					break;
				case BuiltinStudioPanel::None:
					break;
				}

				if (builtinOpen != nullptr) {
					// A changed widget value came from the plugin/menu side. Otherwise
					// native actions such as Open Script and toolbar buttons win.
					if (widget.Open != widget.SynchronizedOpen) {
						*builtinOpen = widget.Open;
					} else {
						widget.Open = *builtinOpen;
					}
					widget.SynchronizedOpen = widget.Open;
				}
				if (!widget.Open) {
					widget.GuiRouter.Forget();
					continue;
				}

				// **The plugin's name in the id and not in the title.** Two
				// plugins may both call a panel "Settings", and ImGui keys a
				// window on its whole label - so the id suffix keeps them apart
				// without putting a prefix in front of what a person reads.
				const std::string label = PluginWidgetLabel(plugin, widget);

				const ImVec2 minimum(
					engine::ui::Scaled(std::max(1.0f, widget.MinimumWidth)),
					engine::ui::Scaled(std::max(1.0f, widget.MinimumHeight))
				);
				const ImVec2 maximum(
					widget.MaximumWidth > 0.0f
						? engine::ui::Scaled(std::max(widget.MaximumWidth, widget.MinimumWidth))
						: FLT_MAX,
					widget.MaximumHeight > 0.0f
						? engine::ui::Scaled(std::max(widget.MaximumHeight, widget.MinimumHeight))
						: FLT_MAX
				);
				ImGui::SetNextWindowSizeConstraints(minimum, maximum);

				const char *dockWindow = nullptr;
				switch (widget.Dock) {
				case PluginDock::Centre:
					dockWindow = "Viewport 1";
					break;
				case PluginDock::Left:
					dockWindow = "Explorer";
					break;
				case PluginDock::Right:
					dockWindow = "Properties";
					break;
				case PluginDock::Bottom:
					dockWindow = "Output";
					break;
				case PluginDock::Floating:
					break;
				}
				if (dockWindow != nullptr) {
					if (const ImGuiWindow *target = ImGui::FindWindowByName(dockWindow);
						target != nullptr && target->DockId != 0) {
						ImGui::SetNextWindowDockID(target->DockId, ImGuiCond_FirstUseEver);
					}
				}

				// **Around `Begin` and `End`, not inside them.** A window's
				// background is read at `Begin`, so colours pushed within the
				// window would tint everything in it except the window itself -
				// which reads as a bug in the theme rather than as a widget that
				// was coloured wrong. Same bracket the editor's own panels get
				// from `Editor::Skinned`.
				if (builtinOpen != nullptr) {
					switch (widget.BuiltinPanel) {
					case BuiltinStudioPanel::Explorer:
						Skinned(widget.Title.c_str(), [&] { DrawExplorer(); });
						break;
					case BuiltinStudioPanel::Properties:
						Skinned(widget.Title.c_str(), [&] { DrawProperties(); });
						break;
					case BuiltinStudioPanel::ComponentInspector:
						Skinned(widget.Title.c_str(), [&] { DrawComponents(); });
						break;
					case BuiltinStudioPanel::DatasetEditor:
						Skinned(widget.Title.c_str(), [&] { DrawDatasets(); });
						break;
					case BuiltinStudioPanel::RobloxImport:
						Skinned(widget.Title.c_str(), [&] { DrawRobloxImport(); });
						break;
					case BuiltinStudioPanel::None:
						break;
					}
					if (widgetIndex < plugin.Widgets.size()) {
						PluginWidget &current = plugin.Widgets[widgetIndex];
						current.Open = *builtinOpen;
						current.SynchronizedOpen = current.Open;
					}
					continue;
				}

				const engine::ui::ScopedColours skin(widget.Colours);
				bool open = widget.Open;
				const bool visible = BeginPanel(label.c_str(), &open);
				if (!open && widget.Open && widget.OnClose.Valid() && script != nullptr &&
					Universe != nullptr && script->World.IsValid()) {
					// `BindToClose`: the plugin decides. It closes the window
					// by setting `Enabled` false, which the layer sync reads.
					const engine::script::HostCallback onClose = widget.OnClose;
					Universe->Enter(script->World, [&](Store &) { InvokePlugin(*script, onClose, false); });
					open = true;
				}
				if (widgetIndex < plugin.Widgets.size()) plugin.Widgets[widgetIndex].Open = open;
				if (visible) {
					if (widget.NativeRender) {
						const auto render = widget.NativeRender;
						render();
					} else if (script != nullptr && Universe != nullptr && script->World.IsValid()) {
						const engine::script::HostCallback render = widget.Render;
						Universe->Enter(script->World, [&](Store &store) {
							InvokePlugin(*script, render, true);
							// A render callback can append widgets and invalidate the prior reference.
							if (widgetIndex >= plugin.Widgets.size()) return;
							// A hosted node editor fills the panel; a handler may add widgets.
							if (const auto editor = plugin.Widgets[widgetIndex].ImageGraph) {
								ImGui::PushID("##plugin-image-graph");
								std::string changed;
								if (DrawPluginImageGraph(*editor, changed)) {
									const engine::script::HostValue document =
										engine::script::HostValue::Of(std::string_view(changed));
									FirePluginEvent(
										*script,
										plugin.Widgets[widgetIndex].Gui,
										"ImageGraphChanged",
										engine::script::HostArguments(&document, 1)
									);
								}
								ImGui::PopID();
								if (widgetIndex >= plugin.Widgets.size()) return;
							}
							PluginWidget &current = plugin.Widgets[widgetIndex];

							if (!store.Alive(current.Gui)) {
								current.GuiRouter.Forget();
								return;
							}

							const ImVec2 origin = ImGui::GetCursorScreenPos();
							const ImVec2 available = ImGui::GetContentRegionAvail();
							const ImVec2 canvas{std::max(available.x, 1.0f), std::max(available.y, 1.0f)};
							ImGui::PushID(static_cast<int>(widgetIndex));
							ImGui::InvisibleButton(
								"##DockWidgetPluginGui", canvas, ImGuiButtonFlags_MouseButtonLeft
							);
							const bool hovered = ImGui::IsItemHovered();
							ImGui::PopID();

							engine::gui::CompileRequest request;
							request.Display.Width = canvas.x;
							request.Display.Height = canvas.y;
							request.Hovered = current.GuiRouter.Hovered();
							request.Pressed = current.GuiRouter.Pressed();
							request.Wire = current.GuiRouter.NodeWire();
							request.Drag = current.GuiRouter.NodeDrag();
							request.Menu = current.GuiRouter.NodeMenu();
							{
								const auto selection = current.GuiRouter.NodeSelection();
								request.NodeSelection.assign(selection.begin(), selection.end());
							}
							request.Seconds = engine::core::Clock::Seconds();
							request.Fonts = &engine::ui::GuiFontPackage();
							RefreshGameImages(script->World, store);
							current.GuiList.RebuildCollector(store, current.Gui, request);

							const size_t renderedViewports = ViewportImages.Render(
								Renderer, store, current.GuiList.Commands(), viewportImageSlot
							);
							viewportImageSlot += renderedViewports;
							const bool groupSampling = std::any_of(
								current.GuiList.Commands().Operations.begin(),
								current.GuiList.Commands().Operations.end(),
								[](const engine::gui::DrawOperation &operation) {
									return operation.Kind == engine::gui::DrawOperationKind::BeginGroup;
								}
							);

							if (!groupSampling) {
								groupImageCacheBytes -= current.GroupImages.Clear();
							}

							engine::ui::ImageSource images;
							images.Fonts = request.Fonts;
							images.CompiledSignature = current.GuiList.Signature();
							images.Revision = resourceRevision;
							for (const engine::gui::DrawCommand &command :
								 current.GuiList.Commands().Commands) {
								if (command.Kind != engine::gui::DrawKind::Image) continue;
								const engine::render::FlipbookCell cell =
									Renderer.TextureCell(command.Image, AnimationSeconds);
								images.Revision ^= static_cast<uint64_t>(std::hash<float>{}(cell.OffsetU));
								images.Revision ^= static_cast<uint64_t>(std::hash<float>{}(cell.OffsetV))
												   << 1u;
								images.Revision ^= static_cast<uint64_t>(std::hash<float>{}(cell.Scale))
												   << 2u;
							}
							PluginGroupImageCache &groupImages = current.GroupImages;
							images.Resolve = [this,
											  groupSampling,
											  resourceRevision,
											  &groupImages,
											  &groupImageCacheBytes](const engine::core::Name &name) {
								engine::ui::ImageSource::Resolved resolved;
								resolved.Texture =
									reinterpret_cast<ImTextureID>(Renderer.TextureHandle(name));
								uint32_t width = 0;
								uint32_t height = 0;
								(void)Renderer.TextureSize(name, width, height);
								resolved.Size = ImVec2(static_cast<float>(width), static_cast<float>(height));
								const engine::render::FlipbookCell cell =
									Renderer.TextureCell(name, AnimationSeconds);
								resolved.CellMin = ImVec2(cell.OffsetU, cell.OffsetV);
								resolved.CellMax =
									ImVec2(cell.OffsetU + cell.Scale, cell.OffsetV + cell.Scale);
								const uintptr_t key = static_cast<uintptr_t>(resolved.Texture);
								if (groupSampling && key != 0 &&
									groupImages.NeedsCopy(resourceRevision, key, name) &&
									groupImageCacheBytes < MAXIMUM_PLUGIN_GROUP_IMAGE_CACHE_BYTES) {
									groupImageCacheBytes -= groupImages.Remove(key);
									engine::assets::TextureData copy;
									const size_t remaining = std::min(
										MAXIMUM_PLUGIN_GROUP_IMAGE_CACHE_BYTES - groupImageCacheBytes,
										PluginGroupImageCache::MAXIMUM_BYTES - groupImages.Size()
									);
									if (Renderer.CopyTexture(name, copy, remaining) ==
											engine::render::TextureCopyStatus::Copied &&
										copy.IsValid()) {
										const size_t copiedBytes = copy.Pixels.size();
										if (groupImages.Store(key, name, std::move(copy), remaining)) {
											groupImageCacheBytes += copiedBytes;
										} else {
											groupImages.MarkUnavailable(key, name);
										}
									} else {
										groupImages.MarkUnavailable(key, name);
									}
								}
								return resolved;
							};
							images.Sample = [&groupImages](
												ImTextureID texture,
												const ImVec2 &uv,
												float &red,
												float &green,
												float &blue,
												float &alpha
											) {
								const engine::assets::TextureData *image =
									groupImages.Find(static_cast<uintptr_t>(texture));
								if (image == nullptr) return false;
								if (!image->IsValid() || image->Width == 0 || image->Height == 0)
									return false;
								const uint32_t x = std::min(
									static_cast<uint32_t>(std::clamp(uv.x, 0.0f, 1.0f) * image->Width),
									image->Width - 1
								);
								const uint32_t y = std::min(
									static_cast<uint32_t>(std::clamp(uv.y, 0.0f, 1.0f) * image->Height),
									image->Height - 1
								);
								const std::byte *pixel =
									image->Pixels.data() + (static_cast<size_t>(y) * image->Width + x) *
															   engine::assets::BytesPerPixel(image->Format);
								std::array<float, 4> sampled{};
								const size_t bytesPerPixel = engine::assets::BytesPerPixel(image->Format);
								if (!engine::assets::LoadTexturePixelForDisplay(
										image->Format,
										std::span<const std::byte>(pixel, bytesPerPixel),
										sampled
									))
									return false;
								red = sampled[0];
								green = sampled[1];
								blue = sampled[2];
								alpha = sampled[3];
								return true;
							};
							images.ResolveViewport = [this](Entity instance) {
								const engine::render::InterfaceImage image = ViewportImages.Resolve(instance);
								engine::ui::ImageSource::Resolved resolved;
								resolved.Texture = reinterpret_cast<ImTextureID>(image.Texture);
								resolved.Size =
									ImVec2(static_cast<float>(image.Width), static_cast<float>(image.Height));
								resolved.CellMax = ImVec2(image.UVMax.X, image.UVMax.Y);
								return resolved;
							};
							(void)engine::ui::PaintGui(
								current.GuiList.Commands(),
								ImGui::GetWindowDrawList(),
								engine::ui::PaintTarget{origin, 1.0f},
								images
							);

							const ImGuiIO &io = ImGui::GetIO();
							engine::gui::Pointer pointer;
							pointer.Position =
								engine::core::Vector2{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
							pointer.Down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
							pointer.SecondaryDown = ImGui::IsMouseDown(ImGuiMouseButton_Right);
							pointer.Shift = io.KeyShift;
							pointer.Control = io.KeyCtrl;
							pointer.Alt = io.KeyAlt;
							pointer.Inside = hovered;
							pointer.Collector = current.Gui;
							pointer.Wheel = hovered ? io.MouseWheel : 0.0f;
							const std::span<const engine::gui::GuiEvent> routed =
								current.GuiRouter.Update(store, current.GuiList.Commands(), pointer);
							std::vector<engine::gui::GuiEvent> events(routed.begin(), routed.end());

							const Entity focused = engine::gui::FocusedTextBox(store);
							// A node graph in the widget takes its editing keys while the
							// widget has focus and no text box is being typed into.
							if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
								!io.WantTextInput && focused == engine::ecs::NULL_ENTITY) {
								for (const auto &[key, action] : PluginNodeCanvasKeys(io)) {
									if (ImGui::IsKeyPressed(key, false)) {
										current.GuiRouter.UpdateNodeCanvas(store, action, events);
									}
								}
							}
							const bool textBoxVisible = focused != engine::ecs::NULL_ENTITY &&
														std::any_of(
															current.GuiList.Commands().Commands.begin(),
															current.GuiList.Commands().Commands.end(),
															[&](const engine::gui::DrawCommand &command) {
																return command.Source == focused;
															}
														);
							if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
								!io.WantTextInput && textBoxVisible) {
								GuiTextInputFrame = ImGui::GetFrameCount();
								engine::gui::Typing typing;
								const std::string entered = GuiInputText(io);
								typing.Text = entered;
								typing.Backspace = ImGui::IsKeyPressed(ImGuiKey_Backspace, true);
								typing.Submit = ImGui::IsKeyPressed(ImGuiKey_Enter, false);
								typing.Extend = io.KeyShift;
								if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) {
									typing.Caret = -1;
								} else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) {
									typing.Caret = 1;
								}
								const engine::gui::TypeResult typed = engine::gui::Type(store, typing);
								if (typed.Released) {
									engine::gui::GuiEvent released;
									released.Kind = engine::gui::EventKind::FocusReleased;
									released.Instance = typed.Instance;
									released.Entered = true;
									events.push_back(released);
								}
							}

							if (!events.empty() && script->Vm != nullptr) {
								ScriptEditWindow scripts(*this);
								script->Vm->DeliverGuiEvents(events);
							}
						});
					}
				}
				ImGui::End();
				if (script != nullptr && Universe != nullptr && script->World.IsValid() &&
					widgetIndex < plugin.Widgets.size()) {
					Universe->Enter(script->World, [&](Store &store) {
						PluginWidget &current = plugin.Widgets[widgetIndex];
						if (const auto *layer = store.Get<engine::gui::Layer>(current.Gui)) {
							if (layer->Enabled != current.Open)
								store.GetMutable<engine::gui::Layer>(current.Gui)->Enabled = current.Open;
							current.SynchronizedOpen = current.Open;
						}
					});
				}
			}
		}
		drawing.Finish();
		if (PluginWidgetDrawDepth == 0 && PluginUseDepth == 0 && PluginReloadPending &&
			(Universe == nullptr || !Universe->IsEntering())) {
			LoadPlugins(PluginReloadPreservesPlaytest);
		}
	}

	void Editor::DrawBuiltinStudioTool(BuiltinStudioTool tool) {
		DrawingBuiltinTool = tool;
		switch (tool) {
		case BuiltinStudioTool::Play:
		case BuiltinStudioTool::PlayHere:
		case BuiltinStudioTool::Run:
		case BuiltinStudioTool::Pause:
		case BuiltinStudioTool::Stop:
		case BuiltinStudioTool::SpawnPlayer:
		case BuiltinStudioTool::RemovePlayer:
		case BuiltinStudioTool::PlayerCount:
		case BuiltinStudioTool::ViewportName:
		case BuiltinStudioTool::SceneSelector:
		case BuiltinStudioTool::WorldState:
			DrawTransportTools();
			break;
		case BuiltinStudioTool::InsertObject:
		case BuiltinStudioTool::SelectMode:
		case BuiltinStudioTool::MoveMode:
		case BuiltinStudioTool::RotateMode:
		case BuiltinStudioTool::ScaleMode:
		case BuiltinStudioTool::PaintMaskMode:
		case BuiltinStudioTool::SnapToggle:
		case BuiltinStudioTool::SnapDistance:
		case BuiltinStudioTool::SnapDegrees:
		case BuiltinStudioTool::ScaleFaces:
		case BuiltinStudioTool::Anchor:
		case BuiltinStudioTool::Lock:
		case BuiltinStudioTool::Align:
		case BuiltinStudioTool::Facing:
			DrawHomeTools();
			break;
		case BuiltinStudioTool::EditPivot:
		case BuiltinStudioTool::ResetPivot:
		case BuiltinStudioTool::PivotNotice:
		case BuiltinStudioTool::Duplicate:
		case BuiltinStudioTool::Delete:
		case BuiltinStudioTool::Deselect:
		case BuiltinStudioTool::Undo:
		case BuiltinStudioTool::Redo:
		case BuiltinStudioTool::SelectionCount:
		case BuiltinStudioTool::Wireframe:
			DrawModelTools();
			break;
		case BuiltinStudioTool::CreateScript:
		case BuiltinStudioTool::CreateLocalScript:
		case BuiltinStudioTool::CreateModuleScript:
		case BuiltinStudioTool::ScriptDestination:
		case BuiltinStudioTool::ScriptEditorPanel:
		case BuiltinStudioTool::DebuggerPanel:
		case BuiltinStudioTool::CommandBarPanel:
			DrawScriptTools();
			break;
		case BuiltinStudioTool::Grid:
		case BuiltinStudioTool::Particles:
		case BuiltinStudioTool::OutputPanel:
		case BuiltinStudioTool::AssetsPanel:
		case BuiltinStudioTool::StatisticsPanel:
		case BuiltinStudioTool::DatasetEditorPanel:
			DrawViewTools();
			break;
		case BuiltinStudioTool::ViewportIndicator:
			DrawViewTools();
			break;
		case BuiltinStudioTool::Cursor3D:
			DrawViewTools();
			break;
		case BuiltinStudioTool::OrbitAroundCursor:
			DrawViewTools();
			break;
		case BuiltinStudioTool::DirectionLock:
			DrawViewTools();
			break;
		case BuiltinStudioTool::CameraSpeed:
			DrawViewTools();
			break;
		case BuiltinStudioTool::PluginReload:
		case BuiltinStudioTool::PluginManage:
		case BuiltinStudioTool::ToolbarEditor:
		case BuiltinStudioTool::DockWidgetEditor:
		case BuiltinStudioTool::PluginStatus:
			DrawPluginTools();
			break;
		case BuiltinStudioTool::None:
			break;
		}
		DrawingBuiltinTool = BuiltinStudioTool::None;
	}

	void Editor::InvalidateToolbarLayout() {
		ToolbarLayoutDirty = true;
	}

	void Editor::DrawPluginToolbar() {
		PluginUseScope usingPlugins(this);
		if (ToolbarLayoutDirty) {
			ENGINE_PROFILE_CAT("toolbar compose layout", engine::core::ProfileCategory::Render);
			ToolbarLayout = ComposeToolbar(Plugins, ToolbarPrefs);
			ToolbarLayoutDirty = false;
		}
		const auto savePreferences = [this]() {
			InvalidateToolbarLayout();
			std::string error;
			if (!SaveToolbarPreferences(ConfigPath("toolbar.json"), ToolbarPrefs, error)) {
				Say(error, engine::core::LogLevel::Warning);
			}
		};
		const auto ensureTabPreference = [&](const ToolbarTabView &tab,
											 size_t order) -> ToolbarTabPreference & {
			const auto found = std::find_if(
				ToolbarPrefs.Tabs.begin(),
				ToolbarPrefs.Tabs.end(),
				[&](const ToolbarTabPreference &candidate) { return candidate.Id == tab.Id; }
			);
			if (found != ToolbarPrefs.Tabs.end()) {
				return *found;
			}
			ToolbarPrefs.Tabs.push_back(
				ToolbarTabPreference{
					tab.Id, tab.Name, true, tab.UserCreated, PluginToolbarPlacement::Tabbed, order
				}
			);
			return ToolbarPrefs.Tabs.back();
		};
		const auto addTab = [&]() {
			size_t serial = 1;
			for (;;) {
				const std::string candidate = "user/" + std::to_string(serial++);
				if (std::any_of(ToolbarPrefs.Tabs.begin(), ToolbarPrefs.Tabs.end(), [&](const auto &tab) {
						return tab.Id == candidate;
					})) {
					continue;
				}
				ToolbarPrefs.Tabs.push_back(
					ToolbarTabPreference{
						candidate,
						"New Tab",
						true,
						true,
						PluginToolbarPlacement::Tabbed,
						ToolbarLayout.Tabs.size(),
					}
				);
				ToolbarRenamingTab = candidate;
				std::snprintf(ToolbarRenameDraft, sizeof(ToolbarRenameDraft), "%s", "New Tab");
				savePreferences();
				break;
			}
		};

		if (ToolbarLayout.PinnedRows.empty() && ToolbarLayout.Tabs.empty()) {
			if (ImGui::Button("Manage Plugins")) {
				ShowPlugins = true;
			}
			ImGui::SameLine();
			if (ImGui::Button("Edit Toolbar")) {
				ShowToolbarEditor = true;
			}
			if (ImGui::BeginPopupContextWindow(
					"empty-toolbar-context",
					ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems
				)) {
				if (ImGui::MenuItem("Add Tab")) {
					addTab();
				}
				ImGui::EndPopup();
			}
			return;
		}

		const auto drawItem = [&](const ToolbarItemLocation &location) {
			if (location.Plugin >= Plugins.size()) {
				return;
			}
			PluginPresentation &plugin = *Plugins[location.Plugin];
			if (location.Toolbar >= plugin.Toolbars.size()) {
				return;
			}
			PluginToolbar &toolbar = plugin.Toolbars[location.Toolbar];
			if (location.Item >= toolbar.Buttons.size()) {
				return;
			}
			PluginButton &button = toolbar.Buttons[location.Item];
			const PluginControlKind kind = button.Kind;
			std::function<void()> callback;

			ImGui::PushID(location.Key.c_str());
			if (kind == PluginControlKind::Builtin) {
				const BuiltinStudioTool builtin = button.Builtin;
				DrawBuiltinStudioTool(builtin);
				if (!location.Tooltip.empty() && ImGui::IsItemHovered()) {
					ImGui::SetTooltip("%s", location.Tooltip.c_str());
				}
				ImGui::PopID();
				return;
			}

			if (kind == PluginControlKind::Button) {
				ImGui::BeginDisabled(!button.Enabled);
				const bool pressed =
					button.Active
						? ImGui::Selectable(
							  location.ControlLabel.c_str(), true, 0, ImVec2(location.Width, 0.0f)
						  )
						: ImGui::Button(location.ControlLabel.c_str(), ImVec2(location.Width, 0.0f));
				ImGui::EndDisabled();
				if (pressed) {
					LoadedPlugin *script = ScriptOwner(plugin);
					if (script != nullptr && button.Instance != engine::ecs::NULL_ENTITY) {
						const Entity subject = button.Instance;
						callback = [this, script, subject] { FirePluginEvent(*script, subject, "Click"); };
					} else if (button.NativeOnClick) {
						const auto native = button.NativeOnClick;
						callback = [native] { native({}); };
					} else if (script != nullptr) {
						const engine::script::HostCallback scripted = button.OnClick;
						callback = [this, script, scripted] { InvokePlugin(*script, scripted, false); };
					}
				}
			} else if (kind == PluginControlKind::Toggle) {
				const bool before = button.Active;
				ImGui::Checkbox(location.ControlLabel.c_str(), &button.Active);
				if (before != button.Active) {
					const bool active = button.Active;
					if (button.NativeOnChanged) {
						const auto native = button.NativeOnChanged;
						callback = [native, active] {
							const engine::script::HostValue value = engine::script::HostValue::Of(active);
							native(engine::script::HostArguments(&value, 1));
						};
					} else if (LoadedPlugin *script = ScriptOwner(plugin); script != nullptr) {
						const engine::script::HostCallback scripted = button.OnChanged;
						callback = [this, script, scripted, active] {
							const engine::script::HostValue value = engine::script::HostValue::Of(active);
							InvokePlugin(*script, scripted, false, engine::script::HostArguments(&value, 1));
						};
					}
				}
			} else if (kind == PluginControlKind::Dropdown) {
				ImGui::SetNextItemWidth(location.Width);
				const char *preview = button.Selected < button.Options.size()
										  ? button.Options[button.Selected].c_str()
										  : "(none)";
				if (ImGui::BeginCombo(location.ControlLabel.c_str(), preview)) {
					for (size_t option = 0; option < button.Options.size(); option++) {
						if (!ImGui::Selectable(button.Options[option].c_str(), option == button.Selected)) {
							continue;
						}
						button.Selected = option;
						const size_t selected = option;
						const std::string selectedName = button.Options[option];
						if (button.NativeOnChanged) {
							const auto native = button.NativeOnChanged;
							callback = [native, selected, selectedName] {
								const engine::script::HostValue arguments[] = {
									engine::script::HostValue::Of(static_cast<double>(selected + 1)),
									engine::script::HostValue::Of(std::string_view(selectedName)),
								};
								native(engine::script::HostArguments(arguments, 2));
							};
						} else if (LoadedPlugin *script = ScriptOwner(plugin); script != nullptr) {
							const engine::script::HostCallback scripted = button.OnChanged;
							callback = [this, script, scripted, selected, selectedName] {
								const engine::script::HostValue arguments[] = {
									engine::script::HostValue::Of(static_cast<double>(selected + 1)),
									engine::script::HostValue::Of(std::string_view(selectedName)),
								};
								InvokePlugin(
									*script, scripted, false, engine::script::HostArguments(arguments, 2)
								);
							};
						}
						break;
					}
					ImGui::EndCombo();
				}
			} else if (kind == PluginControlKind::Label) {
				ImGui::TextUnformatted(button.Name.c_str());
			}

			if (!location.Tooltip.empty() && ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", location.Tooltip.c_str());
			}
			if ((kind == PluginControlKind::Toggle || kind == PluginControlKind::Label) &&
				location.Width > 0.0f) {
				const float renderedWidth = ImGui::GetItemRectSize().x;
				if (location.Width > renderedWidth) {
					ImGui::SameLine(0.0f, 0.0f);
					ImGui::Dummy(ImVec2(location.Width - renderedWidth, ImGui::GetFrameHeight()));
				}
			}
			ImGui::PopID();
			if (callback) {
				callback();
			}
		};

		const auto drawRows = [&](const std::vector<ToolbarRowView> &rows, size_t begin) {
			for (size_t rowIndex = begin; rowIndex < rows.size(); rowIndex++) {
				if (rowIndex > begin) {
					ImGui::NewLine();
				}
				ImGui::PushID(static_cast<int>(rowIndex));
				bool shown = false;
				for (const ToolbarCellView &cell : rows[rowIndex].Cells) {
					for (const ToolbarItemLocation &location : cell.Items) {
						if (shown) {
							ImGui::SameLine();
							ImGui::TextDisabled("|");
							ImGui::SameLine();
						}
						drawItem(location);
						shown = true;
					}
				}
				ImGui::PopID();
			}
		};

		if (!ToolbarLayout.PinnedRows.empty()) {
			ENGINE_PROFILE_CAT("toolbar pinned controls", engine::core::ProfileCategory::Render);
			const ToolbarRowView &first = ToolbarLayout.PinnedRows.front();
			bool shown = false;
			for (const ToolbarCellView &cell : first.Cells) {
				for (const ToolbarItemLocation &location : cell.Items) {
					if (shown) {
						ImGui::SameLine();
						ImGui::TextDisabled("|");
						ImGui::SameLine();
					}
					drawItem(location);
					shown = true;
				}
			}
		}

		// The category names get a row of their own, directly above the controls
		// they switch between. `ToolbarLayoutView::VisualRows` counts this row.
		int selected = -1;
		{
			ENGINE_PROFILE_CAT("toolbar tab strip", engine::core::ProfileCategory::Render);
			if (!ToolbarLayout.Tabs.empty() &&
				ImGui::BeginTabBar("ribbon", ImGuiTabBarFlags_FittingPolicyScroll)) {
				for (size_t index = 0; index < ToolbarLayout.Tabs.size(); index++) {
					const ToolbarTabView &tab = ToolbarLayout.Tabs[index];
					if (ImGui::BeginTabItem(tab.Label.c_str())) {
						selected = static_cast<int>(index);
						ImGui::EndTabItem();
					}
					if (ImGui::BeginPopupContextItem(tab.Context.c_str())) {
						for (size_t order = 0; order < ToolbarLayout.Tabs.size(); order++) {
							ensureTabPreference(ToolbarLayout.Tabs[order], order).Order = order;
						}
						ToolbarTabPreference &preference = ensureTabPreference(tab, index);
						if (ToolbarRenamingTab != tab.Id) {
							ToolbarRenamingTab = tab.Id;
							std::snprintf(
								ToolbarRenameDraft, sizeof(ToolbarRenameDraft), "%s", preference.Name.c_str()
							);
						}
						ImGui::SetNextItemWidth(engine::ui::Scaled(180.0f));
						ImGui::InputText(
							"##rename-toolbar-tab", ToolbarRenameDraft, sizeof(ToolbarRenameDraft)
						);
						if (ImGui::MenuItem("Apply Rename", nullptr, false, ToolbarRenameDraft[0] != '\0')) {
							preference.Name = ToolbarRenameDraft;
							savePreferences();
						}

						if (ImGui::MenuItem("Move Left", nullptr, false, index > 0)) {
							ToolbarTabPreference &left =
								ensureTabPreference(ToolbarLayout.Tabs[index - 1], index - 1);
							std::swap(preference.Order, left.Order);
							savePreferences();
						}
						if (ImGui::MenuItem(
								"Move Right", nullptr, false, index + 1 < ToolbarLayout.Tabs.size()
							)) {
							ToolbarTabPreference &right =
								ensureTabPreference(ToolbarLayout.Tabs[index + 1], index + 1);
							std::swap(preference.Order, right.Order);
							savePreferences();
						}
						ImGui::Separator();
						const char *removeLabel = preference.UserCreated ? "Delete Tab" : "Hide Tab";
						if (ImGui::MenuItem(removeLabel)) {
							for (ToolbarItemPreference &item : ToolbarPrefs.Items) {
								if (item.Tab == tab.Id) {
									item.Tab.clear();
								}
							}
							if (preference.UserCreated) {
								ToolbarPrefs.Tabs.erase(
									std::find_if(
										ToolbarPrefs.Tabs.begin(),
										ToolbarPrefs.Tabs.end(),
										[&](const ToolbarTabPreference &candidate) {
											return candidate.Id == tab.Id;
										}
									)
								);
							} else {
								preference.Visible = false;
							}
							savePreferences();
						}
						ImGui::EndPopup();
					}
				}
				ImGui::EndTabBar();
			}
		}
		if (ImGui::BeginPopupContextWindow(
				"toolbar-strip-context", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems
			)) {
			if (ImGui::MenuItem("Add Tab")) {
				addTab();
			}
			ImGui::EndPopup();
		}

		{
			ENGINE_PROFILE_CAT("toolbar selected controls", engine::core::ProfileCategory::Render);
			const bool visible = ImGui::BeginChild(
				"toolbar-rows", ImVec2(0.0f, 0.0f), false, ImGuiWindowFlags_HorizontalScrollbar
			);
			// The side bar adds the scrollbar's height on the next frame, so an
			// overflowing row scrolls rather than hiding under its own scrollbar.
			ToolbarRowsScroll = ImGui::GetScrollMaxX() > 0.0f;
			if (visible) {
				if (ToolbarLayout.PinnedRows.size() > 1) {
					drawRows(ToolbarLayout.PinnedRows, 1);
				}
				if (selected < 0 && !ToolbarLayout.Tabs.empty()) {
					selected = 0;
				}
				if (selected >= 0) {
					drawRows(ToolbarLayout.Tabs[static_cast<size_t>(selected)].Rows, 0);
				}
			}
			ImGui::EndChild();
		}
	}

	void Editor::DrawPluginTools() {
		const bool all = DrawingBuiltinTool == BuiltinStudioTool::None;
		// **Reload first, and always present.** It is the one control that is
		// useful when *nothing* is running, which is exactly when somebody is on
		// this tab - a plugin they have just written and just fixed.
		if (all || DrawingBuiltinTool == BuiltinStudioTool::PluginReload) {
			if (ImGui::Button("Reload", ImVec2(84.0f, 0.0f))) {
				LoadPlugins();
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Restarts Studio and active playtest plugin instances");
			}
		}

		if (all || DrawingBuiltinTool == BuiltinStudioTool::PluginManage) {
			if (all) {
				ImGui::SameLine();
			}
			if (ImGui::Button("Manage", ImVec2(84.0f, 0.0f))) {
				ImGui::OpenPopup("plugin-manage");
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", PluginRoot().string().c_str());
			}
			if (ImGui::BeginPopup("plugin-manage")) {
				DrawPluginMenu();
				ImGui::EndPopup();
			}
		}

		if (all) {
			ImGui::SameLine();
			ImGui::TextDisabled("|");
			ImGui::SameLine();
		}
		if (all || DrawingBuiltinTool == BuiltinStudioTool::ToolbarEditor) {
			if (ImGui::Button("Toolbar", ImVec2(84.0f, 0.0f))) {
				ShowToolbarEditor = !ShowToolbarEditor;
			}
		}
		if (all || DrawingBuiltinTool == BuiltinStudioTool::DockWidgetEditor) {
			if (all) {
				ImGui::SameLine();
			}
			if (ImGui::Button("Dock Widgets", ImVec2(104.0f, 0.0f))) {
				ShowDockWidgetEditor = !ShowDockWidgetEditor;
			}
		}
		if (all || DrawingBuiltinTool == BuiltinStudioTool::PluginStatus) {
			if (all) {
				ImGui::SameLine();
			}
			const size_t running = static_cast<size_t>(
				std::count_if(Plugins.begin(), Plugins.end(), [](const PluginPresentation *plugin) {
					return plugin->Running;
				})
			);
			ImGui::TextDisabled("%zu of %zu running", running, Plugins.size());
		}
	}

	void Editor::DrawPluginMenu() {
		// One row per installed plugin. Switching one off reloads, which
		// unloads it whole: its toolbars, widgets, actions and every script
		// under its `Plugin` instance go with its runtime.
		std::string toggled;
		bool enable = false;
		for (const PluginPresentation *plugin : Plugins) {
			const std::string label = plugin->Manifest.Name + "###plugin-toggle." + PluginIdentity(*plugin);
			if (ImGui::MenuItem(label.c_str(), nullptr, plugin->Manifest.Enabled)) {
				toggled = PluginIdentity(*plugin);
				enable = !plugin->Manifest.Enabled;
			}
			if (!plugin->Error.empty() && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", plugin->Error.c_str());
		}
		if (Plugins.empty()) ImGui::TextDisabled("nothing installed");

		ImGui::Separator();
		if (ImGui::MenuItem("Manager...")) ShowPlugins = true;
		if (ImGui::MenuItem("Reload")) LoadPlugins();

		// `plugin:CreatePluginAction` rows, which fire `Triggered`, under a
		// heading named after the plugin that made them, as the other menus
		// head their sections.
		LoadedPlugin *triggeredPlugin = nullptr;
		Entity triggered;
		std::string headed;
		for (LoadedPlugin &plugin : ScriptPlugins) {
			if (!plugin.Running) continue;
			for (const PluginActionRecord &action : plugin.Actions) {
				if (!action.Listed) continue;
				if (const std::string identity = PluginIdentity(plugin); identity != headed) {
					ImGui::SeparatorText(
						plugin.Manifest.Name.empty() ? identity.c_str() : plugin.Manifest.Name.c_str()
					);
					headed = identity;
				}
				const std::string label = (action.Text.empty() ? action.Id : action.Text) +
										  "###plugin-action." + PluginIdentity(plugin) + "." + action.Id;
				if (ImGui::MenuItem(label.c_str())) {
					triggeredPlugin = &plugin;
					triggered = action.Instance;
				}
				if (!action.StatusTip.empty() && ImGui::IsItemHovered()) {
					ImGui::SetTooltip("%s", action.StatusTip.c_str());
				}
			}
		}

		if (triggeredPlugin != nullptr) FirePluginEvent(*triggeredPlugin, triggered, "Triggered");
		if (!toggled.empty()) {
			PluginEnabled[toggled] = enable;
			std::string error;
			if (!SavePluginState(ConfigPath("plugins.json"), PluginEnabled, error)) {
				Say(error, engine::core::LogLevel::Warning);
			}
			LoadPlugins();
		}
	}

	void Editor::DrawToolbarEditor() {
		if (!ShowToolbarEditor) {
			return;
		}
		if (!BeginPanel("Toolbar Editor", &ShowToolbarEditor)) {
			ImGui::End();
			return;
		}

		const auto save = [this]() {
			InvalidateToolbarLayout();
			std::string error;
			if (!SaveToolbarPreferences(ConfigPath("toolbar.json"), ToolbarPrefs, error)) {
				Say(error, engine::core::LogLevel::Warning);
			}
		};

		ImGui::SetNextItemWidth(engine::ui::Scaled(220.0f));
		ImGui::InputTextWithHint(
			"##new-toolbar-tab", "New tab name", ToolbarTabDraft, sizeof(ToolbarTabDraft)
		);
		ImGui::SameLine();
		if (ImGui::Button("Add Tab") && ToolbarTabDraft[0] != '\0') {
			size_t serial = 1;
			for (;;) {
				const std::string candidate = "user/" + std::to_string(serial++);
				const bool used = std::any_of(
					ToolbarPrefs.Tabs.begin(), ToolbarPrefs.Tabs.end(), [&](const ToolbarTabPreference &tab) {
						return tab.Id == candidate;
					}
				);
				if (used) {
					continue;
				}
				ToolbarPrefs.Tabs.push_back(ToolbarTabPreference{candidate, ToolbarTabDraft, true, true});
				ToolbarTabDraft[0] = '\0';
				save();
				break;
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Reset")) {
			ToolbarPrefs = ToolbarPreferences{};
			save();
		}

		if (!ToolbarPrefs.Tabs.empty()) {
			ImGui::SeparatorText("Tabs");
			for (size_t index = 0; index < ToolbarPrefs.Tabs.size();) {
				ToolbarTabPreference &tab = ToolbarPrefs.Tabs[index];
				ImGui::PushID(tab.Id.c_str());
				bool changed = ImGui::Checkbox("##visible", &tab.Visible);
				ImGui::SameLine();
				ImGui::TextUnformatted(tab.Name.c_str());
				if (tab.UserCreated) {
					ImGui::SameLine();
				}
				if (tab.UserCreated && ImGui::SmallButton("Remove")) {
					for (ToolbarItemPreference &item : ToolbarPrefs.Items) {
						if (item.Tab == tab.Id) {
							item.Tab.clear();
						}
					}
					ToolbarPrefs.Tabs.erase(ToolbarPrefs.Tabs.begin() + static_cast<std::ptrdiff_t>(index));
					save();
					ImGui::PopID();
					continue;
				}
				if (changed) {
					save();
				}
				ImGui::PopID();
				index++;
			}
		}

		struct TabChoice {
			std::string Id;
			std::string Name;
		};
		std::vector<TabChoice> choices;
		for (const ToolbarTabPreference &tab : ToolbarPrefs.Tabs) {
			choices.push_back(TabChoice{tab.Id, tab.Name});
		}
		const std::unordered_map<std::string, const PluginToolbar *> joinable =
			JoinableToolbars(std::vector<const PluginPresentation *>(Plugins.begin(), Plugins.end()));
		for (const PluginPresentation *pluginPointer : Plugins) {
			const PluginPresentation &plugin = *pluginPointer;
			for (size_t toolbarIndex = 0; toolbarIndex < plugin.Toolbars.size(); toolbarIndex++) {
				const PluginToolbar &toolbar = plugin.Toolbars[toolbarIndex];
				const std::string id = PluginToolbarKey(plugin, toolbar, toolbarIndex);
				if (HomeTabOf(plugin, toolbar, toolbarIndex, joinable) != id) {
					continue;
				}
				if (std::none_of(choices.begin(), choices.end(), [&](const TabChoice &choice) {
						return choice.Id == id;
					})) {
					choices.push_back(TabChoice{id, toolbar.Name});
				}
			}
		}

		ImGui::SeparatorText("Tools");
		if (ImGui::BeginTable(
				"toolbar-items",
				4,
				ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY
			)) {
			ImGui::TableSetupColumn("Visible", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(58.0f));
			ImGui::TableSetupColumn("Tool", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Tab", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(170.0f));
			ImGui::TableSetupColumn("Width", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(130.0f));
			ImGui::TableHeadersRow();

			for (size_t pluginIndex = 0; pluginIndex < Plugins.size(); pluginIndex++) {
				PluginPresentation &plugin = *Plugins[pluginIndex];
				for (size_t toolbarIndex = 0; toolbarIndex < plugin.Toolbars.size(); toolbarIndex++) {
					PluginToolbar &toolbar = plugin.Toolbars[toolbarIndex];
					// Columns are keyed by the toolbar's own tab even when it joins
					// another, as `ComposeToolbar` keys them.
					const std::string ownTab = PluginToolbarKey(plugin, toolbar, toolbarIndex);
					const std::string defaultTab = HomeTabOf(plugin, toolbar, toolbarIndex, joinable);
					for (size_t itemIndex = 0; itemIndex < toolbar.Buttons.size(); itemIndex++) {
						PluginButton &button = toolbar.Buttons[itemIndex];
						const std::string key =
							PluginToolKey(plugin, toolbar, toolbarIndex, button, itemIndex);
						auto found = std::find_if(
							ToolbarPrefs.Items.begin(),
							ToolbarPrefs.Items.end(),
							[&](const ToolbarItemPreference &item) { return item.Key == key; }
						);
						const ToolbarItemPreference *inherited = nullptr;
						for (const std::string &former : button.FormerKeys) {
							if (found != ToolbarPrefs.Items.end() || inherited != nullptr) {
								break;
							}
							const auto formerPreference = std::find_if(
								ToolbarPrefs.Items.begin(),
								ToolbarPrefs.Items.end(),
								[&](const ToolbarItemPreference &item) { return item.Key == former; }
							);
							if (formerPreference != ToolbarPrefs.Items.end()) {
								inherited = &*formerPreference;
							}
						}
						if (found == ToolbarPrefs.Items.end() && inherited == nullptr && plugin.Builtin) {
							if (const char *legacyId = LegacyBuiltinToolId(button.Builtin);
								legacyId != nullptr) {
								PluginButton legacy;
								legacy.Id = legacyId;
								const std::string legacyKey =
									PluginToolKey(plugin, toolbar, toolbarIndex, legacy, itemIndex);
								const auto legacyPreference = std::find_if(
									ToolbarPrefs.Items.begin(),
									ToolbarPrefs.Items.end(),
									[&](const ToolbarItemPreference &item) { return item.Key == legacyKey; }
								);
								if (legacyPreference != ToolbarPrefs.Items.end()) {
									inherited = &*legacyPreference;
								}
							}
						}
						const auto effective = [&]() -> const ToolbarItemPreference * {
							return found == ToolbarPrefs.Items.end() ? inherited : &*found;
						};
						const auto ensure = [&]() -> ToolbarItemPreference & {
							if (found == ToolbarPrefs.Items.end()) {
								ToolbarItemPreference created = inherited == nullptr
									? ToolbarItemPreference{
										  key,
										  defaultTab,
										  button.Visible,
										  ClampPluginToolWidth(button.Width),
										  {},
										  {},
										  itemIndex,
									  }
									: *inherited;
								created.Key = key;
								created.Row =
									button.Row.empty() ? std::string{} : defaultTab + "/" + button.Row;
								created.Column =
									button.Column.empty() ? std::string{} : ownTab + "/" + button.Column;
								created.Order = itemIndex;
								ToolbarPrefs.Items.push_back(std::move(created));
								found = std::prev(ToolbarPrefs.Items.end());
							}
							return *found;
						};

						ImGui::TableNextRow();
						ImGui::PushID(key.c_str());
						ImGui::TableNextColumn();
						bool visible = effective() == nullptr ? button.Visible : effective()->Visible;
						if (ImGui::Checkbox("##visible", &visible)) {
							ensure().Visible = visible;
							save();
						}

						ImGui::TableNextColumn();
						ImGui::TextUnformatted(button.Name.c_str());
						ImGui::TextDisabled("%s", plugin.Manifest.Name.c_str());

						ImGui::TableNextColumn();
						const std::string current = effective() == nullptr || effective()->Tab.empty()
														? defaultTab
														: effective()->Tab;
						const auto currentChoice =
							std::find_if(choices.begin(), choices.end(), [&](const TabChoice &choice) {
								return choice.Id == current;
							});
						const char *preview =
							currentChoice == choices.end() ? current.c_str() : currentChoice->Name.c_str();
						if (ImGui::BeginCombo("##tab", preview)) {
							for (const TabChoice &choice : choices) {
								if (ImGui::Selectable(choice.Name.c_str(), choice.Id == current)) {
									ensure().Tab = choice.Id;
									save();
								}
							}
							ImGui::EndCombo();
						}

						ImGui::TableNextColumn();
						float width =
							effective() == nullptr ? ClampPluginToolWidth(button.Width) : effective()->Width;
						ImGui::BeginDisabled(button.Kind == PluginControlKind::Builtin);
						ImGui::SetNextItemWidth(-1.0f);
						if (ImGui::DragFloat(
								"##width",
								&width,
								1.0f,
								PLUGIN_TOOL_MINIMUM_WIDTH,
								PLUGIN_TOOL_MAXIMUM_WIDTH,
								"%.0f px",
								ImGuiSliderFlags_AlwaysClamp
							)) {
							ensure().Width = ClampPluginToolWidth(width);
							save();
						}
						ImGui::EndDisabled();
						ImGui::PopID();
					}
				}
			}
			ImGui::EndTable();
		}

		ImGui::End();
	}

	void Editor::DrawDockWidgetEditor() {
		if (!ShowDockWidgetEditor) {
			return;
		}
		if (!BeginPanel("Dock Widgets", &ShowDockWidgetEditor)) {
			ImGui::End();
			return;
		}

		ImGui::TextWrapped(
			"Plugin widgets are ordinary ImGui dock windows. The requested dock and size limits apply on "
			"first use; "
			"after that, the saved layout belongs to the person using Studio."
		);
		ImGui::Separator();

		bool any = false;
		for (PluginPresentation *pluginPointer : Plugins) {
			PluginPresentation &plugin = *pluginPointer;
			for (PluginWidget &widget : plugin.Widgets) {
				any = true;
				const std::string id =
					PluginIdentity(plugin) + "/widget/" + (widget.Id.empty() ? widget.Title : widget.Id);
				ImGui::PushID(id.c_str());
				ImGui::Checkbox("##open", &widget.Open);
				ImGui::SameLine();
				ImGui::Text("%s  (%s)", widget.Title.c_str(), plugin.Manifest.Name.c_str());

				ImGui::SetNextItemWidth(engine::ui::Scaled(140.0f));
				if (ImGui::BeginCombo("Dock", Describe(widget.Dock))) {
					for (size_t ordinal = 0; ordinal <= static_cast<size_t>(PluginDock::Bottom); ordinal++) {
						const auto dock = static_cast<PluginDock>(ordinal);
						if (ImGui::Selectable(Describe(dock), dock == widget.Dock)) {
							widget.Dock = dock;
						}
					}
					ImGui::EndCombo();
				}
				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
				ImGui::DragFloat("Min W", &widget.MinimumWidth, 1.0f, 1.0f, 4096.0f, "%.0f px");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
				ImGui::DragFloat("Min H", &widget.MinimumHeight, 1.0f, 1.0f, 4096.0f, "%.0f px");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
				ImGui::DragFloat("Max W", &widget.MaximumWidth, 1.0f, 0.0f, 8192.0f, "%.0f px");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
				ImGui::DragFloat("Max H", &widget.MaximumHeight, 1.0f, 0.0f, 8192.0f, "%.0f px");
				widget.MinimumWidth = std::max(1.0f, widget.MinimumWidth);
				widget.MinimumHeight = std::max(1.0f, widget.MinimumHeight);
				widget.MaximumWidth = std::max(0.0f, widget.MaximumWidth);
				widget.MaximumHeight = std::max(0.0f, widget.MaximumHeight);
				ImGui::Separator();
				ImGui::PopID();
			}
		}
		if (!any) {
			ImGui::TextDisabled("No running plugin created a dock widget.");
		}
		ImGui::End();
	}

	void Editor::DrawPlugins() {
		if (!ShowPlugins) {
			return;
		}

		if (!BeginPanel("Plugins", &ShowPlugins)) {
			ImGui::End();
			return;
		}

		ImGui::TextDisabled("%s", PluginRoot().string().c_str());
		ImGui::Separator();

		if (ImGui::Button("Reload", ImVec2(96.0f, 0.0f))) {
			LoadPlugins();
		}
		ImGui::SameLine();
		ImGui::TextDisabled("A reload restarts Studio and active playtest plugin instances.");

		ImGui::Spacing();

		// **The toolbars are not here any more; they are the ribbon's Plugins
		// tab.** A toolbar button is pressed while working and this panel is
		// opened when something is wrong, so the two belong in different places
		// - and drawing them in both would be two sets of the same buttons that
		// could disagree about which is active. `DrawPluginTools` is the one.

		if (Plugins.empty()) {
			ImGui::TextDisabled("nothing installed");
			ImGui::TextWrapped("No native definitions or script plugin folders are available.");
			ImGui::End();
			return;
		}

		bool reloadAfterTable = false;
		bool saveState = false;
		const bool compact = ImGui::GetContentRegionAvail().x < engine::ui::Scaled(440.0f);
		// The last column fits its widest line and the table scrolls sideways,
		// so a plugin with many widget toggles or a long error is never clipped.
		constexpr ImGuiTableFlags TABLE_FLAGS =
			ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
		if (ImGui::BeginTable("plugins", compact ? 3 : 4, TABLE_FLAGS)) {
			ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 36.0f);
			ImGui::TableSetupColumn(
				"Plugin",
				compact ? ImGuiTableColumnFlags_WidthStretch : ImGuiTableColumnFlags_WidthFixed,
				150.0f
			);
			ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 90.0f);
			if (!compact) ImGui::TableSetupColumn("What it is doing", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();

			for (PluginPresentation *pluginPointer : Plugins) {
				PluginPresentation &plugin = *pluginPointer;
				ImGui::TableNextRow();

				ImGui::TableNextColumn();
				const std::string identity = PluginIdentity(plugin);
				bool enabled = plugin.Manifest.Enabled;
				const std::string enabledId = "##enabled." + identity;
				if (ImGui::Checkbox(enabledId.c_str(), &enabled)) {
					PluginEnabled[identity] = enabled;
					saveState = true;
					reloadAfterTable = true;
				}

				ImGui::TableNextColumn();
				ImGui::TextUnformatted(plugin.Manifest.Name.c_str());
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("%s", plugin.Root.string().c_str());
				}
				if (!plugin.Manifest.Version.empty() || !plugin.Manifest.Author.empty()) {
					ImGui::TextDisabled(
						"%s%s%s",
						plugin.Manifest.Version.empty() ? "" : plugin.Manifest.Version.c_str(),
						!plugin.Manifest.Version.empty() && !plugin.Manifest.Author.empty() ? " by " : "",
						plugin.Manifest.Author.empty() ? "" : plugin.Manifest.Author.c_str()
					);
				}
				std::string targets;
				for (const PluginRunTarget target : {
						 PluginRunTarget::Studio,
						 PluginRunTarget::PlaytestServer,
						 PluginRunTarget::PlaytestClient,
					 }) {
					if (!RunsIn(plugin.Manifest.Runs, target)) {
						continue;
					}
					if (!targets.empty()) {
						targets += ", ";
					}
					targets += Describe(target);
				}
				ImGui::TextDisabled("%s | %s", plugin.Native ? "C++" : "script", targets.c_str());
				const auto details = [&] {
					for (PluginWidget &widget : plugin.Widgets) {
						const std::string id =
							widget.Title + "###toggle." + plugin.Manifest.Name + "." + widget.Title;
						ImGui::Checkbox(id.c_str(), &widget.Open);
						if (!compact) ImGui::SameLine();
					}
					// Wrapping against a column that fits its content would never
					// widen it, so the wide layout prints whole lines and scrolls.
					const auto text = [&](const std::string &line) {
						if (compact) {
							ImGui::TextWrapped("%s", line.c_str());
						} else {
							ImGui::TextUnformatted(line.c_str());
						}
					};
					if (!plugin.Error.empty()) {
						text(plugin.Error);
					} else if (!plugin.Manifest.Description.empty()) {
						text(plugin.Manifest.Description);
					} else {
						ImGui::TextDisabled("-");
					}
				};
				if (compact) details();

				ImGui::TableNextColumn();
				if (plugin.Running) {
					ImGui::TextColored(ImVec4(0.4f, 0.8f, 0.4f, 1.0f), "running");
				} else if ((plugin.Native ? static_cast<LoadedCppPlugin &>(plugin).Faults
										  : static_cast<LoadedPlugin &>(plugin).Faults) > 0) {
					ImGui::TextColored(ImVec4(0.9f, 0.4f, 0.4f, 1.0f), "faulted");
				} else {
					ImGui::TextDisabled("stopped");
				}

				if (!compact) {
					ImGui::TableNextColumn();
					details();
				}
			}
			ImGui::EndTable();
		}

		if (saveState) {
			std::string error;
			if (!SavePluginState(ConfigPath("plugins.json"), PluginEnabled, error)) {
				Say(error, engine::core::LogLevel::Warning);
				reloadAfterTable = false;
			}
		}
		if (reloadAfterTable) {
			LoadPlugins();
		}

		ImGui::End();
	}

	// --- ChangeHistoryService's events ----------------------------------------
	//
	// **One watcher on the log, fanned out here.** `CommandLog` has a single
	// seam because a log that knew what a plugin was would be a log that knows
	// what an editor is. Deciding who hears about a waypoint is this class's
	// job: the plugins, and - when one is open - the team-create edit stream.
	//
	// **Every running plugin hears every event, including its own.** Roblox does
	// the same, and the alternative needs the log to record which plugin made a
	// change, which it deliberately does not: an edit is an edit whoever asked
	// for it, and a plugin that reacts to its own undo is a plugin that asked to.

	void Editor::InstallHistoryWatcher() {
		if (Commands == nullptr) {
			return;
		}

		CommandLog::Watcher watcher;

		watcher.Undone = [this](std::string_view waypoint) {
			const engine::script::HostValue name = engine::script::HostValue::Of(waypoint);
			for (LoadedPlugin &plugin : ScriptPlugins) {
				InvokePlugin(plugin, plugin.OnUndo, false, engine::script::HostArguments(&name, 1));
			}
		};

		watcher.Redone = [this](std::string_view waypoint) {
			const engine::script::HostValue name = engine::script::HostValue::Of(waypoint);
			for (LoadedPlugin &plugin : ScriptPlugins) {
				InvokePlugin(plugin, plugin.OnRedo, false, engine::script::HostArguments(&name, 1));
			}
		};

		watcher.RecordingStarted = [this](const Recording &recording) {
			// Roblox passes name and displayName, in that order.
			const engine::script::HostValue arguments[] = {
				engine::script::HostValue::Of(std::string_view(recording.Name)),
				engine::script::HostValue::Of(std::string_view(recording.DisplayName)),
			};
			for (LoadedPlugin &plugin : ScriptPlugins) {
				InvokePlugin(
					plugin, plugin.OnRecordingStarted, false, engine::script::HostArguments(arguments, 2)
				);
			}
		};

		watcher.RecordingFinished = [this](const Recording &recording, FinishOperation operation) {
			// Name, displayName, identifier, operation - Roblox's order. The
			// operation crosses as its member's name, which is how an
			// `EnumItem` crosses in the other direction too.
			const engine::script::HostValue arguments[] = {
				engine::script::HostValue::Of(std::string_view(recording.Name)),
				engine::script::HostValue::Of(std::string_view(recording.DisplayName)),
				engine::script::HostValue::Of(std::string_view(recording.Identifier)),
				engine::script::HostValue::Of(std::string_view(Describe(operation))),
			};
			for (LoadedPlugin &plugin : ScriptPlugins) {
				InvokePlugin(
					plugin, plugin.OnRecordingFinished, false, engine::script::HostArguments(arguments, 4)
				);
			}
		};

		watcher.Committed = [this](uint64_t waypoint, std::span<const Command> group) {
			// Publish each completed action batch in order. A continuing drag may
			// publish another batch for the same undo waypoint on a later frame.
			// Nothing is sent while no team session is open.
			if (Team != nullptr) {
				Team->PublishEdits(waypoint, group, engine::core::Clock::Seconds());
			}
		};

		Commands->Watch(std::move(watcher));
	}
}
