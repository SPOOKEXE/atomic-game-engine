#include <engine/core/Locale.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/TextResolution.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/LocalizationService.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ScriptCall.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		using gui::LocalizationDocument;

		// A translator belongs to the run that asked for it.
		void WriteTranslators(core::ByteWriter &, const void *, size_t) {}

		void ReadTranslators(core::ByteReader &, void *destination, size_t count) {
			auto *translators = static_cast<Translator *>(destination);
			for (size_t index = 0; index < count; index++)
				translators[index] = {};
		}

		[[noreturn]] void Refuse(ScriptCall &call, const std::string &message) {
			call.Raise(message.c_str());
			std::abort();
		}

		void RequireClass(ScriptCall &call, std::string_view name, const char *method) {
			const ecs::ClassId wanted = ecs::Classes::Find(core::Name(name));
			if (!wanted.IsValid() || !call.World().IsA(call.Subject(), wanted))
				Refuse(call, std::string(method) + " needs a " + std::string(name));
		}

		std::string LocaleArgument(ScriptCall &call, size_t index, const char *method) {
			std::string locale =
				core::NormalizeLocale(call.AsBoundedString(index, core::MAXIMUM_LOCALE_BYTES));
			if (locale.empty()) Refuse(call, std::string(method) + " needs a locale such as 'fr' or 'pt-BR'");
			return locale;
		}

		std::string TextArgument(ScriptCall &call, size_t index) {
			return call.IsNil(index) ? std::string()
									 : call.AsBoundedString(index, LocalizationDocument::MAXIMUM_TEXT_BYTES);
		}

		// The world's translator for a locale, made on first use and kept.
		ecs::Entity TranslatorFor(ScriptCall &call, const std::string &locale) {
			ecs::Store &store = call.World();
			const bool local = store.AdoptOnly() || (call.Role().Client && !call.Role().Server);
			ecs::Entity found = ecs::NULL_ENTITY;
			size_t held = 0;
			store.Each<const Translator>([&](ecs::Entity entity, const Translator &translator) {
				held++;
				if (translator.LocaleId == locale && store.Has<ecs::ClientLocal>(entity) == local)
					found = entity;
			});
			if (found != ecs::NULL_ENTITY) return found;
			if (held >= MAXIMUM_TRANSLATORS)
				call.Raise("this world already has a Translator for 256 locales");

			const ecs::ClassId translator = ecs::Classes::Find(core::Name("Translator"));
			const ecs::Entity made = local ? store.CreatePredictedInstance(translator, "Translator")
										   : store.CreateInstance(translator, "Translator");
			if (made == ecs::NULL_ENTITY) call.Raise("could not create a Translator in this world");
			if (local) store.Set(made, ecs::ClientLocal{});
			store.Set(made, Translator{locale});
			return made;
		}

		void GetTranslatorForLocale(ScriptCall &call) {
			RequireClass(call, "LocalizationService", "GetTranslatorForLocaleAsync");
			call.ReturnInstance(TranslatorFor(call, LocaleArgument(call, 0, "GetTranslatorForLocaleAsync")));
		}

		void GetTranslatorForPlayer(ScriptCall &call) {
			RequireClass(call, "LocalizationService", "GetTranslatorForPlayerAsync");
			const ecs::Store &store = call.World();
			const ecs::Entity player = call.AsInstance(0);
			if (!store.IsA(player, scene::PlayerClass()))
				call.Raise("GetTranslatorForPlayerAsync needs a Player");
			const auto *reported = store.Get<scene::PlayerLocale>(player);
			const auto *local = store.Resource<scene::LocalPlayer>();
			std::string locale(scene::DEFAULT_LOCALE);
			if (local != nullptr && local->Instance == player)
				locale = scene::ViewerLocale(store);
			else if (reported != nullptr && !reported->LocaleId.empty())
				locale = reported->LocaleId;
			call.ReturnInstance(TranslatorFor(call, locale));
		}

		// One row as `{ Key, Source, Context, Example, Values = { [locale] = text } }`.
		ScriptValue EntryValue(const LocalizationDocument &document, const gui::LocalizationRow &row) {
			const auto text = [](const std::string &value) {
				ScriptValue out(ValueTag::String);
				out.Text = value;
				return out;
			};
			ScriptValue values(ValueTag::Map);
			for (size_t column = 0; column < document.Locales.size(); column++)
				if (!row.Values[column].empty())
					values.Entries.emplace_back(document.Locales[column], text(row.Values[column]));
			ScriptValue entry(ValueTag::Map);
			entry.Entries = {
				{"Key", text(row.Key)},
				{"Source", text(row.Source)},
				{"Context", text(row.Context)},
				{"Example", text(row.Example)},
				{"Values", std::move(values)},
			};
			return entry;
		}

		LocalizationDocument ReadTable(ScriptCall &call, ecs::Entity table) {
			LocalizationDocument document;
			std::string sourceLocale;
			gui::DocumentReport report;
			if (!gui::ReadLocalizationTable(call.World(), table, document, sourceLocale, report))
				Refuse(
					call,
					"the LocalizationTable's CSV is not valid" +
						(report.Issues.empty()
							 ? std::string()
							 : ", line " + std::to_string(report.Issues.front().SourceLine) + ": " +
								   report.Issues.front().Message)
				);
			return document;
		}

		void GetTableEntries(ScriptCall &call) {
			RequireClass(call, "LocalizationService", "GetTableEntries");
			std::vector<ecs::Entity> tables;
			if (call.IsNil(0))
				tables = gui::LocalizationTables(call.World());
			else
				tables.push_back(call.AsInstance(0));
			ScriptValue out(ValueTag::Array);
			for (const ecs::Entity table : tables) {
				const LocalizationDocument document = ReadTable(call, table);
				for (const gui::LocalizationRow &row : document.Rows)
					out.Items.push_back(EntryValue(document, row));
			}
			call.ReturnValue(out);
		}

		std::string TranslatorLocale(ScriptCall &call, const char *method) {
			const Translator *translator = call.World().Get<Translator>(call.Subject());
			if (translator == nullptr) Refuse(call, std::string(method) + " needs a Translator");
			return translator->LocaleId;
		}

		void Translate(ScriptCall &call) {
			const std::string locale = TranslatorLocale(call, "Translate");
			const ecs::Entity context = call.IsNil(0) ? ecs::NULL_ENTITY : call.AsInstance(0);
			gui::LocalizedMessage message;
			message.Source = call.AsBoundedString(1, LocalizationDocument::MAXIMUM_TEXT_BYTES);
			const gui::LocalizationCatalogue &world = gui::WorldLocalization(call.World());
			const gui::LocalizationCatalogue *own = gui::RootCatalogue(call.World(), context, world);
			const gui::LocalizationCatalogue &from =
				own != nullptr && own->HasSource(message.Source) ? *own : world;
			call.ReturnString(
				from.HasSource(message.Source) ? from.Resolve(message, locale) : message.Source
			);
		}

		// Adds `{ name = text or number }`, or a list for `{1}`, `{2}`.
		void AddFormatArguments(ScriptCall &call, size_t index, gui::LocalizedMessage &message) {
			if (call.IsNil(index)) return;
			ScriptValue values;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(index, values, why) ||
				(values.Tag != ValueTag::Map && values.Tag != ValueTag::Array))
				call.Raise("FormatByKey's arguments are a table of strings and numbers");
			std::vector<std::pair<std::string, ScriptValue>> named = std::move(values.Entries);
			for (size_t item = 0; item < values.Items.size(); item++)
				named.emplace_back(std::to_string(item + 1), std::move(values.Items[item]));
			for (const auto &[name, value] : named) {
				gui::LocalizedArgument argument;
				argument.Name = core::Name(name);
				if (value.Tag == ValueTag::Number) {
					argument.Type = gui::LocalizedArgumentType::Number;
					argument.Number = value.Number;
				} else if (value.Tag == ValueTag::String) {
					argument.Value = value.Text;
				} else {
					Refuse(call, "FormatByKey's argument '" + name + "' is neither a string nor a number");
				}
				if (!message.AddArgument(std::move(argument)))
					call.Raise("FormatByKey takes at most 8 arguments, each finite and under 8192 bytes");
			}
		}

		void FormatByKey(ScriptCall &call) {
			const std::string locale = TranslatorLocale(call, "FormatByKey");
			const std::string key = call.AsBoundedString(0, LocalizationDocument::MAXIMUM_KEY_BYTES);
			const gui::LocalizationCatalogue &catalogue = gui::WorldLocalization(call.World());
			if (!catalogue.HasKey(key)) Refuse(call, "no LocalizationTable has the key '" + key + "'");
			gui::LocalizedMessage message;
			message.Key = core::Name(key);
			AddFormatArguments(call, 1, message);
			call.ReturnString(catalogue.Resolve(message, locale));
		}

		// --- LocalizationTable ---------------------------------------------------

		LocalizationDocument Subject(ScriptCall &call, const char *method) {
			RequireClass(call, "LocalizationTable", method);
			return ReadTable(call, call.Subject());
		}

		// Stores a changed table through the property a script may write, so a
		// client cannot edit a table the server owns.
		void StoreTable(ScriptCall &call, const LocalizationDocument &document) {
			const std::string csv = gui::EncodeLocalizationCsv(document);
			if (csv.size() > LocalizationDocument::MAXIMUM_CSV_BYTES)
				call.Raise("the LocalizationTable would be larger than 4 MiB");
			ecs::Store &store = call.World();
			const ecs::PropertyDescriptor *value = ScriptableProperty(store, call.Subject(), "Value");
			const bool client = call.Role().Client && !call.Role().Server;
			if (value == nullptr ||
				!WriteInstanceProperty(store, call.Subject(), *value, &csv, sizeof(csv), client))
				call.Raise("this script may not change this LocalizationTable");
		}

		void Accept(ScriptCall &call, bool accepted, const char *method) {
			if (!accepted)
				Refuse(
					call,
					std::string(method) +
						" refused: a key is at most 256 bytes and a text 4096, both UTF-8, in at most 16384 "
						"entries and 64 locales"
				);
		}

		// The row a `key, source, context` triple names: by key, or by source
		// when the key is nil or empty.
		std::string RowArgument(ScriptCall &call, const char *method) {
			const std::string key = TextArgument(call, 0);
			const std::string source = TextArgument(call, 1);
			if (key.empty() && source.empty()) Refuse(call, std::string(method) + " needs a key or a source");
			return key.empty() ? source : key;
		}

		// Reads one entry table into a document, replacing the row it names.
		void AddEntry(ScriptCall &call, const ScriptValue &entry, LocalizationDocument &out) {
			const auto field = [&](std::string_view name) -> const ScriptValue * {
				for (const auto &[key, value] : entry.Entries)
					if (key == name && value.Tag != ValueTag::Nil) return &value;
				return nullptr;
			};
			const auto text = [&](std::string_view name) {
				const ScriptValue *value = field(name);
				if (value != nullptr && value->Tag != ValueTag::String)
					Refuse(call, "a localization entry's " + std::string(name) + " must be a string");
				return value != nullptr ? value->Text : std::string();
			};
			if (entry.Tag != ValueTag::Map)
				call.Raise("a localization entry is a table with a Key or a Source");
			gui::LocalizationRow row{text("Key"), text("Source"), text("Context"), text("Example"), {}};
			const ScriptValue *values = field("Values");
			if (values != nullptr && values->Tag != ValueTag::Map && !values->Items.empty())
				call.Raise("a localization entry's Values is a table of texts by locale");
			if (values != nullptr) {
				// A script table has no order of its own; columns are added by name.
				auto texts = values->Entries;
				std::ranges::sort(texts, {}, [](const auto &entry) -> const std::string & {
					return entry.first;
				});
				for (const auto &[locale, value] : texts) {
					if (value.Tag != ValueTag::String || !out.AddLocale(locale))
						Refuse(call, "a localization entry's Values has no text for '" + locale + "'");
					row.Values.resize(out.Locales.size());
					row.Values[out.Column(core::NormalizeLocale(locale))] = value.Text;
				}
			}
			row.Values.resize(out.Locales.size());
			for (gui::LocalizationRow &other : out.Rows)
				other.Values.resize(out.Locales.size());
			out.Rows.push_back(std::move(row));
		}

		void GetEntries(ScriptCall &call) {
			const LocalizationDocument document = Subject(call, "GetEntries");
			ScriptValue out(ValueTag::Array);
			for (const gui::LocalizationRow &row : document.Rows)
				out.Items.push_back(EntryValue(document, row));
			call.ReturnValue(out);
		}

		ScriptValue EntryArgument(ScriptCall &call, const char *method) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(0, value, why)) Refuse(call, std::string(method) + ": " + call.Refused(why));
			return value;
		}

		// Encoding and reading back applies every limit and finds a repeated key
		// once, with the same words an imported file is refused with.
		void StoreChecked(ScriptCall &call, const LocalizationDocument &document, const char *method) {
			LocalizationDocument checked;
			gui::DocumentReport report;
			if (!gui::DecodeLocalizationCsv(gui::EncodeLocalizationCsv(document), checked, report))
				Refuse(
					call,
					std::string(method) + " refused entry " +
						std::to_string(report.Issues.empty() ? 0 : report.Issues.front().SourceLine - 1) +
						": " +
						(report.Issues.empty() ? std::string("not valid") : report.Issues.front().Message)
				);
			StoreTable(call, checked);
		}

		void SetEntries(ScriptCall &call) {
			RequireClass(call, "LocalizationTable", "SetEntries");
			const ScriptValue entries = EntryArgument(call, "SetEntries");
			if (entries.Tag != ValueTag::Array && !entries.Entries.empty())
				call.Raise("SetEntries needs a list of entries");
			LocalizationDocument document;
			for (const ScriptValue &entry : entries.Items)
				AddEntry(call, entry, document);
			StoreChecked(call, document, "SetEntries");
		}

		void SetEntry(ScriptCall &call) {
			LocalizationDocument document = Subject(call, "SetEntry");
			AddEntry(call, EntryArgument(call, "SetEntry"), document);
			gui::LocalizationRow added = std::move(document.Rows.back());
			document.Rows.pop_back();
			if (gui::LocalizationRow *held = document.Find(added.Id()); held != nullptr)
				*held = std::move(added);
			else
				document.Rows.push_back(std::move(added));
			StoreChecked(call, document, "SetEntry");
		}

		void SetEntryValue(ScriptCall &call) {
			LocalizationDocument document = Subject(call, "SetEntryValue");
			const std::string id = RowArgument(call, "SetEntryValue");
			const std::string locale = LocaleArgument(call, 3, "SetEntryValue");
			const std::string text = TextArgument(call, 4);
			if (document.Find(id) == nullptr)
				Accept(
					call,
					document.SetRow(TextArgument(call, 0), TextArgument(call, 1), TextArgument(call, 2)),
					"SetEntryValue"
				);
			Accept(call, document.SetValue(id, locale, text), "SetEntryValue");
			StoreTable(call, document);
		}

		void SetEntryKey(ScriptCall &call) {
			LocalizationDocument document = Subject(call, "SetEntryKey");
			const std::string id = RowArgument(call, "SetEntryKey");
			if (!document.RenameRow(id, TextArgument(call, 3)))
				Refuse(call, "SetEntryKey found no entry '" + id + "', or another entry has the new key");
			StoreTable(call, document);
		}

		void RemoveEntry(ScriptCall &call) {
			LocalizationDocument document = Subject(call, "RemoveEntry");
			if (document.RemoveRow(RowArgument(call, "RemoveEntry"))) StoreTable(call, document);
		}

		void RemoveEntryValue(ScriptCall &call) {
			LocalizationDocument document = Subject(call, "RemoveEntryValue");
			const std::string id = RowArgument(call, "RemoveEntryValue");
			const std::string locale = LocaleArgument(call, 3, "RemoveEntryValue");
			if (document.Column(locale) < document.Locales.size() && document.SetValue(id, locale, {}))
				StoreTable(call, document);
		}

		void RemoveTargetLocale(ScriptCall &call) {
			LocalizationDocument document = Subject(call, "RemoveTargetLocale");
			if (document.RemoveLocale(LocaleArgument(call, 0, "RemoveTargetLocale")))
				StoreTable(call, document);
		}

		constexpr std::array<InstanceMethod, 13> LOCALIZATION_METHODS{{
			{"GetTranslatorForLocaleAsync", GetTranslatorForLocale},
			{"GetTranslatorForPlayerAsync", GetTranslatorForPlayer},
			{"GetTableEntries", GetTableEntries},
			{"Translate", Translate},
			{"FormatByKey", FormatByKey},
			{"GetEntries", GetEntries},
			{"SetEntries", SetEntries},
			{"SetEntry", SetEntry},
			{"SetEntryValue", SetEntryValue},
			{"SetEntryKey", SetEntryKey},
			{"RemoveEntry", RemoveEntry},
			{"RemoveEntryValue", RemoveEntryValue},
			{"RemoveTargetLocale", RemoveTargetLocale},
		}};

		constexpr ecs::PropertyDoc TRANSLATOR_PROPERTY_DOCS[] = {
			{"LocaleId", "Read-only: the locale this translator answers in."},
		};
	}

	void RegisterLocalizationServiceComponents() {
		ecs::Components::Register<Translator>("script.Translator", WriteTranslators, ReadTranslators);
	}

	void RegisterTranslatorClass() {
		const ecs::ClassId translator = ecs::Classes::Register(
			"Translator",
			ecs::Classes::Find(core::Name("Instance")),
			std::array{ecs::Components::Of<Translator>()}
		);
		ecs::Classes::SetCreatable(translator, false);
		ecs::Classes::SetStudioVisible(translator, false);
		ecs::PropertyDescriptor locale;
		locale.Name = core::Name("LocaleId");
		locale.Type = ecs::PropertyType::String;
		locale.Size = sizeof(std::string);
		locale.Kind = ecs::PropertyKind::Computed;
		locale.Writable = false;
		locale.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Translator>()});
		locale.Writes = &ecs::ComponentSet::Intern({});
		locale.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
			const Translator *held = store.Get<Translator>(instance);
			if (held == nullptr) return false;
			*static_cast<std::string *>(out) = held->LocaleId;
			return true;
		};
		locale.Set = [](ecs::Store &, ecs::Entity, const void *) { return false; };
		ecs::Classes::Computed(translator, locale);
		(void)ecs::Classes::SetPropertiesTag(translator, "LocaleId", core::Name("Localization"));
		ecs::Classes::Document(translator, TRANSLATOR_PROPERTY_DOCS);
	}

	std::span<const InstanceMethod> LocalizationInstanceMethods() {
		return LOCALIZATION_METHODS;
	}
}
