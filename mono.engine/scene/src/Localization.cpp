#include <engine/core/Bytes.hpp>
#include <engine/core/Locale.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Services.hpp>

#include <array>
#include <utility>

namespace engine::scene {
	namespace {
		using ecs::Classes;
		using ecs::ClassId;
		using ecs::ComponentSet;
		using ecs::PropertyDescriptor;

		// A row holding one locale, written as text and checked on the way back
		// because a file and a wire are both untrusted.
		template <auto Member, class Row>
		void WriteLocaleRows(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const Row *>(source);
			for (size_t index = 0; index < count; index++)
				writer.WriteString(rows[index].*Member);
		}

		template <auto Member, class Row>
		void ReadLocaleRows(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<Row *>(destination);
			for (size_t index = 0; index < count; index++)
				rows[index].*Member = core::NormalizeLocale(reader.ReadString());
		}

		// Which locale somebody is reading in belongs to the run, not the file.
		void WriteLocalizationViewers(core::ByteWriter &, const void *, size_t) {}

		void ReadLocalizationViewers(core::ByteReader &, void *destination, size_t count) {
			auto *viewers = static_cast<LocalizationViewer *>(destination);
			for (size_t index = 0; index < count; index++)
				viewers[index] = {};
		}

		// A locale held as text in a row the instance may not have yet.
		template <auto Member, class Row> PropertyDescriptor LocaleField(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({ecs::Components::Of<Row>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const Row *row = store.Get<Row>(instance);
				*static_cast<std::string *>(out) = row != nullptr ? row->*Member : Row{}.*Member;
				return true;
			};
			return property;
		}

		PropertyDescriptor ReadOnlyLocaleField(PropertyDescriptor property) {
			property.Writable = false;
			property.Writes = &ComponentSet::Intern({});
			property.Set = [](ecs::Store &, ecs::Entity, const void *) { return false; };
			return property;
		}

		constexpr ecs::PropertyDoc LOCALIZATION_SERVICE_PROPERTY_DOCS[] = {
			{"LocaleId",
			 "The locale this client shows its interface in. A LocalScript may change it, and every "
			 "translated label follows."},
			{"SystemLocaleId", "Read-only: the locale this client's operating system asked for."},
		};
		constexpr ecs::PropertyDoc PLAYER_LOCALE_PROPERTY_DOCS[] = {
			{"LocaleId",
			 "Read-only: the locale this player reads in, or an empty string before their client reports it "
			 "and on other clients."},
		};
		constexpr ecs::PropertyDoc LOCALIZATION_SOURCE_PROPERTY_DOCS[] = {
			{"SourceLocaleId", "The locale the table's Source column is written in."},
		};
	}

	ecs::Entity LocalizationServiceOf(const ecs::Store &store) {
		return ServiceOf(store, Classes::Find(core::Name("LocalizationService")));
	}

	bool InstallLocalizationViewer(ecs::Store &store, std::string_view system) {
		const ecs::Entity service = LocalizationServiceOf(store);
		if (service == ecs::NULL_ENTITY) return false;
		std::string canonical = core::NormalizeLocale(system);
		if (canonical.empty()) canonical = DEFAULT_LOCALE;

		const LocalizationViewer *held = store.Get<LocalizationViewer>(service);
		if (held == nullptr) {
			store.Set(service, LocalizationViewer{canonical, canonical});
		} else if (held->SystemLocaleId != canonical) {
			const bool follows = held->LocaleId == held->SystemLocaleId;
			store.Set(service, LocalizationViewer{follows ? canonical : held->LocaleId, canonical});
		}
		return true;
	}

	std::string ViewerLocale(const ecs::Store &store) {
		const ecs::Entity service = LocalizationServiceOf(store);
		const LocalizationViewer *viewer =
			service == ecs::NULL_ENTITY ? nullptr : store.Get<LocalizationViewer>(service);
		return viewer != nullptr ? viewer->LocaleId : std::string(DEFAULT_LOCALE);
	}

	bool SetViewerLocale(ecs::Store &store, std::string_view locale) {
		const ecs::Entity service = LocalizationServiceOf(store);
		std::string canonical = core::NormalizeLocale(locale);
		if (service == ecs::NULL_ENTITY || canonical.empty()) return false;
		const LocalizationViewer *held = store.Get<LocalizationViewer>(service);
		if (held == nullptr) return false;
		// Written only when it changes, so an idle write fires no signal.
		if (held->LocaleId != canonical)
			store.GetMutable<LocalizationViewer>(service)->LocaleId = std::move(canonical);
		return true;
	}

	bool SetPlayerLocale(ecs::Store &store, ecs::Entity player, std::string_view locale) {
		std::string canonical = core::NormalizeLocale(locale);
		if (canonical.empty() || !store.Alive(player) || !store.IsA(player, PlayerClass())) return false;
		const PlayerLocale *held = store.Get<PlayerLocale>(player);
		if (held == nullptr || held->LocaleId != canonical)
			store.Set(player, PlayerLocale{std::move(canonical)});
		return true;
	}

	void RegisterLocalizationComponents() {
		ecs::Components::Register<LocalizationViewer>(
			"scene.LocalizationViewer", WriteLocalizationViewers, ReadLocalizationViewers
		);
		ecs::Components::Register<PlayerLocale>(
			"scene.PlayerLocale",
			WriteLocaleRows<&PlayerLocale::LocaleId, PlayerLocale>,
			ReadLocaleRows<&PlayerLocale::LocaleId, PlayerLocale>
		);
		ecs::Components::Register<LocalizationSource>(
			"scene.LocalizationSource",
			WriteLocaleRows<&LocalizationSource::LocaleId, LocalizationSource>,
			ReadLocaleRows<&LocalizationSource::LocaleId, LocalizationSource>
		);
	}

	void RegisterLocalizationProperties(ClassId player) {
		const ClassId service = Classes::Find(core::Name("LocalizationService"));
		PropertyDescriptor locale =
			LocaleField<&LocalizationViewer::LocaleId, LocalizationViewer>("LocaleId");
		// Every client's own service row, which the authority never holds.
		locale.ReplicaLocalWrite = true;
		// Who is reading is a fact about the run, so no file carries it.
		locale.DocumentWritable = false;
		locale.Set = [](ecs::Store &store, ecs::Entity, const void *value) {
			return SetViewerLocale(store, *static_cast<const std::string *>(value));
		};
		Classes::Computed(service, locale);
		Classes::Computed(
			service,
			ReadOnlyLocaleField(
				LocaleField<&LocalizationViewer::SystemLocaleId, LocalizationViewer>("SystemLocaleId")
			)
		);
		Classes::Computed(
			player, ReadOnlyLocaleField(LocaleField<&PlayerLocale::LocaleId, PlayerLocale>("LocaleId"))
		);

		const ClassId table = Classes::Find(core::Name("LocalizationTable"));
		PropertyDescriptor source =
			LocaleField<&LocalizationSource::LocaleId, LocalizationSource>("SourceLocaleId");
		source.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
			std::string canonical = core::NormalizeLocale(*static_cast<const std::string *>(value));
			if (canonical.empty()) return false;
			if (store.Has<LocalizationSource>(instance))
				return ecs::WriteField<&LocalizationSource::LocaleId>(store, instance, canonical);
			store.Set(instance, LocalizationSource{std::move(canonical)});
			return true;
		};
		Classes::Computed(table, source);

		for (const std::string_view property : {"LocaleId", "SystemLocaleId"})
			(void)Classes::SetPropertiesTag(service, property, core::Name("Localization"));
		(void)Classes::SetPropertiesTag(player, "LocaleId", core::Name("Player"));
		(void)Classes::SetPropertiesTag(table, "SourceLocaleId", core::Name("Data"));
		Classes::Document(service, LOCALIZATION_SERVICE_PROPERTY_DOCS);
		Classes::Document(player, PLAYER_LOCALE_PROPERTY_DOCS);
		Classes::Document(table, LOCALIZATION_SOURCE_PROPERTY_DOCS);
	}
}
