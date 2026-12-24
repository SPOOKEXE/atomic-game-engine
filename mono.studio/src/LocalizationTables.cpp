#include "LocalizationTables.hpp"

#include "InputActionMaps.hpp"
#include "TextValues.hpp"
#include "UiExternalImport.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/TextResolution.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/world/World.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <studio/Commands.hpp>
#include <studio/InstancePath.hpp>
#include <system_error>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;

		engine::ecs::ClassId TableClass() {
			return engine::ecs::Classes::Find(Name("LocalizationTable"));
		}

		// A number or a bullet reads the same in every language.
		bool HasLetter(std::string_view text) {
			return std::ranges::any_of(text, [](char letter) {
				const auto byte = static_cast<unsigned char>(letter);
				return byte >= 0x80 || (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z');
			});
		}

		struct CapturedText {
			std::string Key;
			std::string Text;
			std::string Where;
		};

		// What a prompt and the controls page call the actions of the project's maps. An
		// action a player cannot meet by name is left out.
		void CaptureActionNames(Store &store, std::vector<CapturedText> &captured) {
			for (const Entity instance : engine::inputactions::InputActionMaps(store)) {
				engine::inputactions::MapDefinition map;
				std::vector<engine::inputactions::MapIssue> issues;
				if (!ReadInputActionMap(store, instance, map, issues)) continue;
				const std::string where = Describe(PathOf(store, instance)) + ", ";
				for (const engine::inputactions::ActionDefinition &action : map.Actions) {
					if (action.DisplayName.empty() && !action.Rebindable) continue;
					const std::string &shown = action.DisplayName.empty() ? action.Name : action.DisplayName;
					if (HasLetter(shown)) captured.push_back({{}, shown, where + action.Name});
					if (HasLetter(action.Category))
						captured.push_back({{}, action.Category, where + action.Name});
				}
			}
		}
	}

	std::vector<Entity> LocalizationTablesOf(Store &store) {
		std::vector<std::pair<std::string, Entity>> found;
		const auto text = engine::ecs::Components::Find(Name("scene.TextContent"));
		if (!text.IsValid() || !TableClass().IsValid()) return {};
		store.EachMatching(std::array{text}, [&](Entity instance) {
			if (store.IsA(instance, TableClass()))
				found.emplace_back(Describe(PathOf(store, instance)), instance);
		});
		std::ranges::sort(found, [](const auto &left, const auto &right) {
			return left.first != right.first ? left.first < right.first : left.second.Id < right.second.Id;
		});
		std::vector<Entity> tables;
		for (const auto &[path, instance] : found)
			tables.push_back(instance);
		return tables;
	}

	Entity CreateLocalizationTable(Store &store, engine::world::WorldId world, CommandLog &commands) {
		const Entity service = engine::scene::LocalizationServiceOf(store);
		if (service == NULL_ENTITY || !TableClass().IsValid()) return NULL_ENTITY;
		const Entity table = store.CreateInstance(TableClass(), "LocalizationTable");
		if (table == NULL_ENTITY) return NULL_ENTITY;
		if (!store.SetParent(table, service)) {
			store.DestroyInstance(table);
			return NULL_ENTITY;
		}
		commands.RecordCreate(store, world, table, "Create localization table");
		return table;
	}

	bool EditLocalizationTable(
		Store &store,
		engine::world::WorldId world,
		Entity table,
		CommandLog &commands,
		std::string description,
		const std::function<bool(engine::gui::LocalizationDocument &)> &edit,
		engine::gui::DocumentReport &report
	) {
		engine::gui::LocalizationDocument document;
		std::string sourceLocale;
		if (!engine::gui::ReadLocalizationTable(store, table, document, sourceLocale, report)) {
			if (report.Issues.empty()) report.Issues.push_back({"$", "the localization table is gone", 0});
			return false;
		}
		if (!edit(document)) return false;
		std::string text = engine::gui::EncodeLocalizationCsv(document);
		if (text.size() > engine::gui::LocalizationDocument::MAXIMUM_CSV_BYTES) {
			report.Issues.push_back({"$", "a localization table is at most 4 MiB", 0});
			return false;
		}
		bool changed = false;
		if (!WriteTextValue(store, world, table, commands, std::move(description), std::move(text), changed))
			report.Issues.push_back({"$", "the localization table could not be written", 0});
		return changed;
	}

	size_t CaptureLabelText(Store &store, engine::gui::LocalizationDocument &document) {
		std::vector<CapturedText> captured;
		store.Each<const engine::gui::Label>([&](Entity instance, const engine::gui::Label &label) {
			const auto *presentation = store.Get<engine::gui::LabelPresentation>(instance);
			const bool keyed = presentation != nullptr && presentation->LocalizationKey.IsValid();
			if (!HasLetter(label.Text) || (!keyed && !engine::gui::LocalizesOwnText(store, instance))) return;
			captured.push_back(
				{keyed ? std::string(presentation->LocalizationKey.Text()) : std::string(),
				 label.Text,
				 Describe(PathOf(store, instance))}
			);
		});
		// The same place always gives the same table.
		std::ranges::sort(captured, [](const CapturedText &left, const CapturedText &right) {
			return std::tie(left.Where, left.Key, left.Text) < std::tie(right.Where, right.Key, right.Text);
		});
		// After the labels, in the order the maps have: a text both have says where it is seen.
		CaptureActionNames(store, captured);

		std::unordered_set<std::string> keys;
		std::unordered_set<std::string> sources;
		for (const engine::gui::LocalizationRow &row : document.Rows) {
			keys.emplace(row.Id());
			sources.insert(row.Source);
		}
		size_t added = 0;
		for (const CapturedText &found : captured) {
			const bool held = found.Key.empty() ? keys.contains(found.Text) || sources.contains(found.Text)
												: keys.contains(found.Key);
			if (held || !document.SetRow(found.Key, found.Text, found.Where)) continue;
			keys.insert(found.Key.empty() ? found.Text : found.Key);
			sources.insert(found.Text);
			added++;
		}
		return added;
	}

	bool ReadLocalizationFile(
		const std::filesystem::path &path,
		engine::gui::LocalizationDocument &document,
		engine::gui::DocumentReport &report
	) {
		std::string source;
		return ReadUiExternalImportFile(
				   path, source, report, engine::gui::LocalizationDocument::MAXIMUM_CSV_BYTES
			   ) &&
			   engine::gui::DecodeLocalizationCsv(source, document, report);
	}

	bool WriteLocalizationFile(
		const std::filesystem::path &path,
		const engine::gui::LocalizationDocument &document,
		engine::gui::DocumentReport &report
	) {
		report = {};
		const std::string text = engine::gui::EncodeLocalizationCsv(document);
		std::filesystem::path temporary = path;
		temporary += ".tmp";
		std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
		output.write(text.data(), static_cast<std::streamsize>(text.size()));
		output.close();
		std::error_code error;
		if (output) std::filesystem::rename(temporary, path, error);
		if (output && !error) return true;
		std::filesystem::remove(temporary, error);
		report.Issues.push_back({path.string(), "could not write the CSV", 0});
		return false;
	}
}
