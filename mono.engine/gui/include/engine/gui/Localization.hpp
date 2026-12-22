#pragma once

// Looking a message up for a viewer's locale and filling its arguments in.
//
// A catalogue holds only strings it was given. Resolving one never reads a
// file, calls a script or inspects an instance tree, so a viewer's locale stays
// an explicit input to layout and compile. `WorldLocalization.hpp` fills a
// catalogue from the tables in a world.
//
// A message holds arguments in braces:
//
//     {name}                                  text, a number or a date
//     {count, number}                         1,234.5
//     {count, number, integer}                1,235
//     {share, number, percent}                12%
//     {day, date}                             12/31/2026
//     {count, plural, =0 {none} one {# coin} other {# coins}}
//     {who, select, pet {It} other {They}}
//
// Plural names are CLDR's: zero, one, two, few, many and other. Numbers, dates
// and plurals follow the locale of the text that is shown. A malformed message
// is shown as it was written.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/gui/Enums.hpp>
#include <engine/gui/LocalizationDocument.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::gui {
	// One named formatting value for a localized message.
	struct LocalizedArgument {
		// Placeholder name in the message source.
		core::Name Name;
		// String payload when Type is String.
		std::string Value;
		// Selects the active formatting payload.
		LocalizedArgumentType Type = LocalizedArgumentType::String;
		// Numeric payload when Type is Number. A date placeholder reads it as
		// unix seconds.
		double Number = 0.0;
		// UTC timestamp payload when Type is Date.
		int64_t UnixSeconds = 0;

		// Creates a numeric formatting argument.
		static LocalizedArgument FromNumber(core::Name name, double value);
		// Creates a UTC date formatting argument.
		static LocalizedArgument FromDate(core::Name name, int64_t unixSeconds);
	};

	// A source message and its bounded formatting arguments.
	struct LocalizedMessage {
		// Catalogue key. With none, the message is looked up by `Source`.
		core::Name Key{};
		// The authored text, shown when no translation resolves.
		std::string Source{};
		// Formatting arguments in insertion order.
		std::array<LocalizedArgument, 8> Arguments{};
		// Number of active entries in Arguments.
		size_t ArgumentCount = 0;

		// Adds a named argument within the fixed capacity.
		bool AddArgument(LocalizedArgument argument);
	};

	// One localized text value for a locale and message key.
	struct CatalogueEntry {
		// BCP 47 locale of this translation, in any accepted spelling.
		std::string Locale;
		// Message key this entry translates.
		core::Name Key;
		// Localized message source.
		std::string Text;
	};

	// Translated messages, found by key or by source text in constant time.
	//
	// Locales are tried in this order: the viewer's, its parents (`fr-CA`, then
	// `fr`), another region of the same language, the table's source locale, and
	// last the authored text.
	class LocalizationCatalogue {
	  public:
		// Most texts held, every locale of every message counted.
		static constexpr size_t MAXIMUM_TEXTS = 65536;
		// Most distinct locales.
		static constexpr size_t MAXIMUM_LOCALES = 128;
		// Most bytes of text held.
		static constexpr size_t MAXIMUM_TEXT_BYTES = 16u * 1024u * 1024u;
		// Longest locale a lookup accepts.
		static constexpr size_t MAXIMUM_LOCALE_BYTES = 64;
		// Largest localized message source.
		static constexpr size_t MAXIMUM_MESSAGE_BYTES = LocalizationDocument::MAXIMUM_TEXT_BYTES;
		// Largest formatted message output.
		static constexpr size_t MAXIMUM_OUTPUT_BYTES = 8192;

		// Adds or replaces one translation.
		//
		// @return Whether it was accepted: a valid locale and key, within limits.
		bool Set(CatalogueEntry entry);

		// Adds every message of a table. A cell already held is replaced, so the
		// table added last wins.
		//
		// @param sourceLocale The locale `LocalizationRow::Source` is written in.
		// @return Whether the whole table fitted. The part that did stays.
		bool Add(const LocalizationDocument &document, std::string_view sourceLocale);

		// Selects the locale of authored text no table describes.
		bool SetSourceLocale(std::string_view locale);

		// Resolves and formats a message for a viewer's locale.
		//
		// @param locale              A canonical tag. Anything else is a locale
		//                            nothing is translated to.
		// @param studioMissingMarker Whether to mark a message with no text in
		//                            the viewer's language.
		// @param resolvedLocale      When given, receives the locale the text is
		//                            in. Views this catalogue.
		std::string Resolve(
			const LocalizedMessage &message,
			std::string_view locale,
			bool studioMissingMarker = false,
			std::string_view *resolvedLocale = nullptr
		) const;

		// Whether a table has a message under this key.
		bool HasKey(std::string_view key) const;
		// Whether a table has a message written as this source text.
		bool HasSource(std::string_view source) const;
		// Every locale with a text, in the order first seen.
		std::vector<std::string_view> Locales() const;
		// How many texts are held.
		size_t TextCount() const {
			return Texts;
		}

		// A value that differs between two catalogues holding different texts.
		uint64_t Revision() const {
			return Digest;
		}

		// The catalogue of one table used as a `RootLocalizationTable`, or null.
		const LocalizationCatalogue *Root(ecs::Entity table) const;
		// Whether any table is used as a root.
		bool HasRoots() const {
			return !Roots.empty();
		}
		// Adds or replaces the catalogue of a root table.
		void SetRoot(ecs::Entity table, LocalizationCatalogue catalogue);

	  private:
		static constexpr uint16_t NO_LOCALE = 0xFFFF;

		struct TextHash {
			using is_transparent = void;
			size_t operator()(std::string_view text) const {
				return std::hash<std::string_view>{}(text);
			}
		};
		template <class T> using TextMap = std::unordered_map<std::string, T, TextHash, std::equal_to<>>;

		struct Translation {
			uint16_t Locale = NO_LOCALE;
			std::string Text;
		};
		struct Message {
			std::string Key;
			std::string Source;
			// The locale of `Source`, or `NO_LOCALE` for the catalogue's own.
			uint16_t SourceLocale = NO_LOCALE;
			std::vector<Translation> Translations;
		};
		struct KnownLocale {
			std::string Tag;
			// The last tag of its fallback chain, which is its language.
			std::string Language;
		};
		struct RootTable;

		uint16_t InternLocale(std::string_view locale);
		uint16_t FindLocale(std::string_view locale) const;
		bool Reserve(size_t bytes);
		bool Write(Message &message, uint16_t locale, std::string_view text);
		Message &Reach(std::string_view key, std::string_view source);
		const Message *Find(const LocalizedMessage &message) const;

		std::vector<Message> Messages;
		std::vector<KnownLocale> KnownLocales;
		TextMap<uint32_t> ByKey;
		TextMap<uint32_t> BySource;
		TextMap<uint16_t> ByLocale;
		std::vector<RootTable> Roots;
		std::string SourceLocale = "en";
		size_t Texts = 0;
		size_t TextBytes = 0;
		uint64_t Digest = 0;
	};

	// One root table and the catalogue built from it.
	struct LocalizationCatalogue::RootTable {
		ecs::Entity Table;
		LocalizationCatalogue Catalogue;
	};
}
