#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/WorldLocalization.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::gui {
	namespace {
		uint64_t MixTables(uint64_t digest, uint64_t value) {
			digest = (digest ^ value) * 0xBF58476D1CE4E5B9ull;
			return digest ^ (digest >> 29);
		}

		uint64_t MixTableText(uint64_t digest, std::string_view text) {
			digest = MixTables(digest, text.size());
			while (!text.empty()) {
				uint64_t word = 0;
				const size_t taken = std::min(text.size(), sizeof(word));
				std::memcpy(&word, text.data(), taken);
				digest = MixTables(digest, word);
				text.remove_prefix(taken);
			}
			return digest;
		}

		// The components that decide which tables count and what they hold. The
		// first two belong to `scene`, which this module names and never links.
		std::array<ecs::ComponentId, 4> TableComponents() {
			return {
				ecs::Components::Find(core::Name("scene.TextContent")),
				ecs::Components::Find(core::Name("scene.LocalizationSource")),
				ecs::Components::Find(core::Name("ecs.Hierarchy")),
				ecs::Components::Of<LocalizationScope>(),
			};
		}

		uint64_t TableVersions(ecs::Store &store) {
			uint64_t versions = MixTables(1, store.Identity());
			for (const ecs::ComponentId component : TableComponents()) {
				if (!component.IsValid()) continue;
				store.Observe(component);
				versions = MixTables(versions, store.ComponentChangeVersion(component));
				versions = MixTables(versions, store.ComponentMembershipVersion(component));
			}
			return versions;
		}

		ecs::ClassId TableClass() {
			return ecs::Classes::Find(core::Name("LocalizationTable"));
		}

		// Every table in the world, wherever it is.
		std::vector<ecs::Entity> AllTables(ecs::Store &store) {
			std::vector<ecs::Entity> tables;
			const ecs::ComponentId text = ecs::Components::Find(core::Name("scene.TextContent"));
			const ecs::ClassId table = TableClass();
			if (!text.IsValid() || !table.IsValid()) return tables;
			store.EachMatching(std::array{text}, [&](ecs::Entity instance) {
				if (store.IsA(instance, table)) tables.push_back(instance);
			});
			return tables;
		}

		// What the tables hold and where they are, without parsing any of them.
		uint64_t TableDigest(ecs::Store &store, const std::vector<ecs::Entity> &tables) {
			uint64_t digest = 1;
			std::string text;
			for (const ecs::Entity table : tables) {
				for (ecs::Entity at = table; at != ecs::NULL_ENTITY; at = store.ParentOf(at))
					digest = MixTables(digest, at.Id);
				for (const std::string_view property : {"Value", "SourceLocaleId"})
					if (store.GetProperty(table, core::Name(property), &text, sizeof(text)))
						digest = MixTableText(digest, text);
			}
			store.Each<const LocalizationScope>([&](ecs::Entity entity, const LocalizationScope &scope) {
				if (scope.RootLocalizationTable == ecs::NULL_ENTITY) return;
				digest = MixTables(MixTables(digest, entity.Id), scope.RootLocalizationTable.Id);
			});
			return digest;
		}

		bool AddTable(const ecs::Store &store, ecs::Entity table, LocalizationCatalogue &catalogue) {
			LocalizationDocument document;
			std::string sourceLocale;
			DocumentReport report;
			const std::string name(store.InstanceNameOf(table).Text());
			if (!ReadLocalizationTable(store, table, document, sourceLocale, report)) {
				const bool listed = !report.Issues.empty();
				ENGINE_WARN(
					"LocalizationTable '{}' is ignored, line {}: {}",
					name,
					listed ? report.Issues.front().SourceLine : 0,
					listed ? report.Issues.front().Message : "not readable"
				);
				return false;
			}
			if (!catalogue.Add(document, sourceLocale)) {
				ENGINE_WARN("LocalizationTable '{}' does not fit in the catalogue whole", name);
			}
			return true;
		}

		LocalizationCatalogue BuildCatalogue(ecs::Store &store) {
			LocalizationCatalogue catalogue;
			const ecs::ClassId table = TableClass();
			bool first = true;
			for (const ecs::Entity instance : LocalizationTables(store)) {
				if (!AddTable(store, instance, catalogue)) continue;
				std::string sourceLocale;
				if (std::exchange(first, false) &&
					store.GetProperty(
						instance, core::Name("SourceLocaleId"), &sourceLocale, sizeof(sourceLocale)
					))
					(void)catalogue.SetSourceLocale(sourceLocale);
			}

			std::vector<ecs::Entity> roots;
			store.Each<const LocalizationScope>([&](ecs::Entity, const LocalizationScope &scope) {
				if (scope.RootLocalizationTable != ecs::NULL_ENTITY)
					roots.push_back(scope.RootLocalizationTable);
			});
			for (const ecs::Entity root : roots) {
				if (catalogue.Root(root) != nullptr || !store.Alive(root) || !store.IsA(root, table))
					continue;
				LocalizationCatalogue own;
				if (AddTable(store, root, own)) catalogue.SetRoot(root, std::move(own));
			}
			return catalogue;
		}
	}

	std::vector<ecs::Entity> LocalizationTables(const ecs::Store &store) {
		std::vector<ecs::Entity> tables;
		const ecs::ClassId table = TableClass();
		if (!table.IsValid()) return tables;
		for (const std::string_view service : {"ReplicatedStorage", "LocalizationService"}) {
			const ecs::Entity root = store.FindFirstRoot(service);
			if (root == ecs::NULL_ENTITY) continue;
			store.EachDescendant(root, [&](ecs::Entity instance) {
				if (store.IsA(instance, table)) tables.push_back(instance);
			});
		}
		return tables;
	}

	bool ReadLocalizationTable(
		const ecs::Store &store,
		ecs::Entity table,
		LocalizationDocument &out,
		std::string &sourceLocale,
		DocumentReport &report
	) {
		report = {};
		std::string text;
		const ecs::ClassId wanted = TableClass();
		if (!wanted.IsValid() || !store.Alive(table) || !store.IsA(table, wanted) ||
			!store.GetProperty(table, core::Name("Value"), &text, sizeof(text)))
			return false;
		std::string locale;
		if (store.GetProperty(table, core::Name("SourceLocaleId"), &locale, sizeof(locale)) &&
			!locale.empty())
			sourceLocale = std::move(locale);
		else
			sourceLocale = "en";
		return DecodeLocalizationCsv(text, out, report);
	}

	bool WriteLocalizationTable(ecs::Store &store, ecs::Entity table, const LocalizationDocument &document) {
		const ecs::ClassId wanted = TableClass();
		if (!wanted.IsValid() || !store.Alive(table) || !store.IsA(table, wanted)) return false;
		const std::string text = EncodeLocalizationCsv(document);
		return text.size() <= LocalizationDocument::MAXIMUM_CSV_BYTES &&
			   store.SetProperty(table, core::Name("Value"), &text, sizeof(text));
	}

	const LocalizationCatalogue &WorldLocalization(ecs::Store &store) {
		const uint64_t versions = TableVersions(store);
		LocalizationCache *cache = store.ResourceMutable<LocalizationCache>();
		if (cache == nullptr) {
			store.SetResource(LocalizationCache{});
			cache = store.ResourceMutable<LocalizationCache>();
		}
		if (cache->Catalogue != nullptr && cache->Versions == versions) return *cache->Catalogue;

		const uint64_t tables = TableDigest(store, AllTables(store));
		if (cache->Catalogue == nullptr || cache->Tables != tables) {
			cache->Catalogue = std::make_shared<const LocalizationCatalogue>(BuildCatalogue(store));
			cache->Tables = tables;
		}
		cache->Versions = versions;
		return *cache->Catalogue;
	}
}
