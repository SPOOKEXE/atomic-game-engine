#include <engine/core/Chars.hpp>
#include <engine/core/Locale.hpp>
#include <engine/gui/Localization.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <utility>

namespace engine::gui {
	namespace {
		constexpr size_t MAXIMUM_FORMAT_DEPTH = 8;
		constexpr size_t MAXIMUM_SELECTOR_CASES = 16;
		constexpr std::string_view FSI = "\xE2\x81\xA8";
		constexpr std::string_view PDI = "\xE2\x81\xA9";

		bool IsAscii(std::string_view text) {
			return std::ranges::all_of(text, [](char byte) {
				return static_cast<unsigned char>(byte) < 0x80;
			});
		}

		std::string_view Trim(std::string_view value) {
			const size_t first = value.find_first_not_of(" \t\r\n");
			if (first == std::string_view::npos) return {};
			return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
		}

		bool IsSpace(char character) {
			return std::isspace(static_cast<unsigned char>(character)) != 0;
		}

		// One past the brace closing the group that opened before `begin`, or
		// `npos` when nothing closes it.
		size_t EndOfGroup(std::string_view text, size_t begin) {
			int open = 1;
			for (size_t at = begin; at < text.size(); at++) {
				open += text[at] == '{' ? 1 : text[at] == '}' ? -1 : 0;
				if (open == 0) return at + 1;
			}
			return std::string_view::npos;
		}

		// Writes one message. A failure leaves `Output` partial, and the caller
		// shows the message as it was written instead.
		class MessageWriter {
		  public:
			MessageWriter(const LocalizedMessage &message, std::string_view locale)
				: Message(message), Locale(locale) {}

			std::string Output;
			// Whether the failure was the output limit.
			bool Limited = false;

			bool Write(std::string_view source, size_t depth = 0, const double *plural = nullptr) {
				if (depth > MAXIMUM_FORMAT_DEPTH) return false;
				for (size_t at = 0; at < source.size();) {
					if (source[at] == '#' && plural != nullptr) {
						if (!Add(core::FormatNumber(Locale, *plural))) return false;
						at++;
					} else if (source[at] == '{') {
						const size_t end = EndOfGroup(source, at + 1);
						if (end == std::string_view::npos) return false;
						if (!WriteArgument(source.substr(at + 1, end - at - 2), depth, plural)) return false;
						at = end;
					} else {
						const size_t end = std::min(source.find_first_of("{#", at + 1), source.size());
						if (!Add(source.substr(at, end - at))) return false;
						at = end;
					}
				}
				return true;
			}

		  private:
			const LocalizedMessage &Message;
			std::string_view Locale;

			bool Add(std::string_view text) {
				if (text.size() > LocalizationCatalogue::MAXIMUM_OUTPUT_BYTES - Output.size()) {
					Limited = true;
					return false;
				}
				Output += text;
				return true;
			}

			const LocalizedArgument *FindArgument(std::string_view name) const {
				for (const LocalizedArgument &argument :
					 std::span(Message.Arguments)
						 .first(std::min(Message.ArgumentCount, Message.Arguments.size())))
					if (argument.Name.Text() == name) return &argument;
				return nullptr;
			}

			// The inside of one pair of braces: `name`, or `name, type, detail`.
			bool WriteArgument(std::string_view token, size_t depth, const double *plural) {
				const size_t first = std::min(token.find(','), token.size());
				const size_t second =
					std::min(token.find(',', std::min(first + 1, token.size())), token.size());
				const LocalizedArgument *argument = FindArgument(Trim(token.substr(0, first)));
				if (argument == nullptr) return false;

				const bool typed = first < token.size();
				const std::string_view type = typed ? Trim(token.substr(first + 1, second - first - 1)) : "";
				const std::string_view detail = second < token.size() ? Trim(token.substr(second + 1)) : "";
				const bool number = argument->Type == LocalizedArgumentType::Number;
				const bool date = argument->Type == LocalizedArgumentType::Date;

				if (!typed) {
					if (number) return Add(core::FormatNumber(Locale, argument->Number));
					if (date) return Add(core::FormatDate(Locale, argument->UnixSeconds));
					// Isolated, so a right-to-left name cannot reorder the words
					// around it. Plain ASCII in left-to-right text cannot.
					if (!core::LocaleIsRightToLeft(Locale) && IsAscii(argument->Value))
						return Add(argument->Value);
					return Add(FSI) && Add(argument->Value) && Add(PDI);
				}
				if (type == "number" && number) {
					core::NumberStyle style = core::NumberStyle::Decimal;
					if (detail == "integer")
						style = core::NumberStyle::Integer;
					else if (detail == "percent")
						style = core::NumberStyle::Percent;
					else if (second < token.size())
						return false;
					return Add(core::FormatNumber(Locale, argument->Number, style));
				}
				if (type == "date" && (date || number) && second == token.size()) {
					return Add(
						core::FormatDate(
							Locale,
							date ? argument->UnixSeconds : static_cast<int64_t>(std::floor(argument->Number))
						)
					);
				}
				if (type == "plural" && number && !detail.empty()) {
					return WriteCase(
						detail,
						core::Describe(core::PluralCategoryOf(Locale, argument->Number)),
						&argument->Number,
						depth,
						&argument->Number
					);
				}
				if (type == "select" && !number && !date && !detail.empty())
					return WriteCase(detail, argument->Value, nullptr, depth, plural);
				return false;
			}

			// Whether a case is `=N` for exactly this value.
			static bool MatchesExactly(std::string_view key, double value) {
				if (!key.starts_with('=')) return false;
				double wanted = 0.0;
				const auto read = core::FromChars(key.data() + 1, key.data() + key.size(), wanted);
				return read.ec == std::errc{} && read.ptr == key.data() + key.size() && wanted == value;
			}

			// Picks a `name {body}` case: an exact `=N`, then `desired`, then
			// `other`.
			bool WriteCase(
				std::string_view cases,
				std::string_view desired,
				const double *exact,
				size_t depth,
				const double *plural
			) {
				std::optional<std::string_view> selected;
				std::optional<std::string_view> fallback;
				bool matched = false;
				size_t at = 0;
				for (size_t parsed = 0; at < cases.size(); parsed++) {
					if (parsed == MAXIMUM_SELECTOR_CASES) return false;
					const size_t nameBegin = at;
					while (at < cases.size() && !IsSpace(cases[at]) && cases[at] != '{')
						at++;
					const std::string_view name = cases.substr(nameBegin, at - nameBegin);
					while (at < cases.size() && IsSpace(cases[at]))
						at++;
					if (name.empty() || at == cases.size() || cases[at] != '{') return false;
					const size_t bodyBegin = at + 1;
					at = EndOfGroup(cases, bodyBegin);
					if (at == std::string_view::npos) return false;
					const std::string_view body = cases.substr(bodyBegin, at - bodyBegin - 1);
					while (at < cases.size() && IsSpace(cases[at]))
						at++;

					if (exact != nullptr && MatchesExactly(name, *exact)) {
						selected = body;
						matched = true;
					} else if (name == desired && !matched) {
						selected = body;
					}
					if (name == "other") fallback = body;
				}
				if (!selected) selected = fallback;
				return selected && Write(*selected, depth + 1, plural);
			}
		};

		std::string
		RenderMessage(std::string_view source, const LocalizedMessage &message, std::string_view locale) {
			constexpr std::string_view LIMIT = "[localization limit]";
			if (source.size() > LocalizationCatalogue::MAXIMUM_MESSAGE_BYTES) return std::string(LIMIT);
			if (source.find('{') == std::string_view::npos) return std::string(source);
			MessageWriter writer(message, locale);
			if (writer.Write(source)) return std::move(writer.Output);
			return std::string(writer.Limited ? LIMIT : source);
		}

		// The language a tag falls back to last: `fr` for `fr-CA`.
		std::string LanguageOf(std::string_view locale) {
			std::string language(locale);
			for (std::string parent = core::LocaleParent(language); !parent.empty();
				 parent = core::LocaleParent(parent))
				language = parent;
			return language;
		}

		uint64_t MixDigest(uint64_t digest, std::string_view text) {
			for (const char character : text)
				digest = (digest ^ static_cast<uint8_t>(character)) * 0x100000001B3ull;
			// The length separates `ab`,`c` from `a`,`bc`.
			digest ^= text.size() + 0x9E3779B97F4A7C15ull;
			digest *= 0xBF58476D1CE4E5B9ull;
			return digest ^ (digest >> 29);
		}
	}

	LocalizedArgument LocalizedArgument::FromNumber(core::Name name, double value) {
		LocalizedArgument argument;
		argument.Name = name;
		argument.Type = LocalizedArgumentType::Number;
		argument.Number = value;
		return argument;
	}

	LocalizedArgument LocalizedArgument::FromDate(core::Name name, int64_t unixSeconds) {
		LocalizedArgument argument;
		argument.Name = name;
		argument.Type = LocalizedArgumentType::Date;
		argument.UnixSeconds = unixSeconds;
		return argument;
	}

	bool LocalizedMessage::AddArgument(LocalizedArgument argument) {
		if (!argument.Name.IsValid() || ArgumentCount == Arguments.size() ||
			argument.Value.size() > LocalizationCatalogue::MAXIMUM_OUTPUT_BYTES ||
			(argument.Type == LocalizedArgumentType::Number && !std::isfinite(argument.Number)))
			return false;
		Arguments[ArgumentCount++] = std::move(argument);
		return true;
	}

	uint16_t LocalizationCatalogue::FindLocale(std::string_view locale) const {
		const auto found = ByLocale.find(locale);
		return found == ByLocale.end() ? NO_LOCALE : found->second;
	}

	uint16_t LocalizationCatalogue::InternLocale(std::string_view locale) {
		std::string canonical = core::NormalizeLocale(locale);
		if (canonical.empty()) return NO_LOCALE;
		if (const uint16_t known = FindLocale(canonical); known != NO_LOCALE) return known;
		if (KnownLocales.size() == MAXIMUM_LOCALES) return NO_LOCALE;
		const auto index = static_cast<uint16_t>(KnownLocales.size());
		std::string language = LanguageOf(canonical);
		ByLocale.emplace(canonical, index);
		KnownLocales.push_back({std::move(canonical), std::move(language)});
		return index;
	}

	bool LocalizationCatalogue::Reserve(size_t bytes) {
		if (Texts == MAXIMUM_TEXTS || bytes > MAXIMUM_TEXT_BYTES - TextBytes) return false;
		Texts++;
		TextBytes += bytes;
		return true;
	}

	LocalizationCatalogue::Message &
	LocalizationCatalogue::Reach(std::string_view key, std::string_view source) {
		TextMap<uint32_t> &index = key.empty() ? BySource : ByKey;
		const std::string_view id = key.empty() ? source : key;
		if (const auto found = index.find(id); found != index.end() && Messages[found->second].Key == key)
			return Messages[found->second];
		index.insert_or_assign(std::string(id), static_cast<uint32_t>(Messages.size()));
		Message &made = Messages.emplace_back();
		made.Key = key;
		return made;
	}

	bool LocalizationCatalogue::Write(Message &message, uint16_t locale, std::string_view text) {
		const auto held = std::find_if(
			message.Translations.begin(), message.Translations.end(), [&](const Translation &value) {
				return value.Locale == locale;
			}
		);
		if (held != message.Translations.end()) {
			if (text.size() > held->Text.size() &&
				text.size() - held->Text.size() > MAXIMUM_TEXT_BYTES - TextBytes)
				return false;
			TextBytes = TextBytes - held->Text.size() + text.size();
			held->Text = text;
		} else {
			if (!Reserve(text.size())) return false;
			message.Translations.push_back({locale, std::string(text)});
		}
		Digest = MixDigest(Digest, message.Key.empty() ? message.Source : message.Key);
		Digest = MixDigest(Digest, KnownLocales[locale].Tag);
		Digest = MixDigest(Digest, text);
		return true;
	}

	bool LocalizationCatalogue::Set(CatalogueEntry entry) {
		if (!entry.Key.IsValid() || entry.Text.size() > MAXIMUM_MESSAGE_BYTES) return false;
		const uint16_t locale = InternLocale(entry.Locale);
		if (locale == NO_LOCALE) return false;
		return Write(Reach(entry.Key.Text(), {}), locale, entry.Text);
	}

	bool LocalizationCatalogue::Add(const LocalizationDocument &document, std::string_view sourceLocale) {
		const uint16_t source = InternLocale(sourceLocale);
		if (source == NO_LOCALE) return false;
		std::vector<uint16_t> columns;
		for (const std::string &locale : document.Locales)
			columns.push_back(InternLocale(locale));

		bool whole = std::find(columns.begin(), columns.end(), NO_LOCALE) == columns.end();
		for (const LocalizationRow &row : document.Rows) {
			Message &message = Reach(row.Key, row.Source);
			if (!row.Source.empty()) {
				if (!Reserve(row.Source.size())) return false;
				message.Source = row.Source;
				message.SourceLocale = source;
				BySource.insert_or_assign(row.Source, static_cast<uint32_t>(&message - Messages.data()));
				Digest = MixDigest(Digest, row.Key);
				Digest = MixDigest(Digest, KnownLocales[source].Tag);
				Digest = MixDigest(Digest, row.Source);
			}
			for (size_t column = 0; column < columns.size(); column++) {
				if (columns[column] == NO_LOCALE || row.Values[column].empty()) continue;
				whole = Write(message, columns[column], row.Values[column]) && whole;
			}
		}
		return whole;
	}

	bool LocalizationCatalogue::SetSourceLocale(std::string_view locale) {
		std::string canonical = core::NormalizeLocale(locale);
		if (canonical.empty()) return false;
		if (canonical != SourceLocale) {
			SourceLocale = std::move(canonical);
			Digest = MixDigest(Digest, SourceLocale);
		}
		return true;
	}

	bool LocalizationCatalogue::HasKey(std::string_view key) const {
		return !key.empty() && ByKey.contains(key);
	}

	bool LocalizationCatalogue::HasSource(std::string_view source) const {
		return !BySource.empty() && !source.empty() && BySource.contains(source);
	}

	std::vector<std::string_view> LocalizationCatalogue::Locales() const {
		std::vector<std::string_view> out;
		for (const KnownLocale &locale : KnownLocales)
			out.push_back(locale.Tag);
		return out;
	}

	const LocalizationCatalogue *LocalizationCatalogue::Root(ecs::Entity table) const {
		for (const RootTable &root : Roots)
			if (root.Table == table) return &root.Catalogue;
		return nullptr;
	}

	void LocalizationCatalogue::SetRoot(ecs::Entity table, LocalizationCatalogue catalogue) {
		Digest = (Digest ^ table.Id) * 0x94D049BB133111EBull;
		Digest = (Digest ^ catalogue.Digest) * 0xBF58476D1CE4E5B9ull;
		for (RootTable &root : Roots) {
			if (root.Table != table) continue;
			root.Catalogue = std::move(catalogue);
			return;
		}
		Roots.push_back({table, std::move(catalogue)});
	}

	const LocalizationCatalogue::Message *LocalizationCatalogue::Find(const LocalizedMessage &message) const {
		const bool keyed = message.Key.IsValid();
		const TextMap<uint32_t> &index = keyed ? ByKey : BySource;
		const auto found = index.find(keyed ? std::string_view(message.Key.Text()) : message.Source);
		return found == index.end() ? nullptr : &Messages[found->second];
	}

	std::string LocalizationCatalogue::Resolve(
		const LocalizedMessage &message,
		std::string_view locale,
		bool studioMissingMarker,
		std::string_view *resolvedLocale
	) const {
		if (locale.size() > MAXIMUM_LOCALE_BYTES) locale = {};
		const std::string language = LanguageOf(locale);

		const std::string_view fallbackLocale = SourceLocale;
		const Message *held = Find(message);
		const uint16_t source = held != nullptr && held->SourceLocale != NO_LOCALE
									? held->SourceLocale
									: FindLocale(fallbackLocale);

		// The source text counts as a translation into the source locale, under
		// one a translator wrote for it.
		const std::string *text = nullptr;
		uint16_t chosen = NO_LOCALE;
		const auto take = [&](uint16_t candidate) {
			if (held == nullptr || candidate == NO_LOCALE) return false;
			for (const Translation &translation : held->Translations)
				if (translation.Locale == candidate) text = &translation.Text;
			if (text == nullptr && candidate == held->SourceLocale) text = &held->Source;
			if (text != nullptr) chosen = candidate;
			return text != nullptr;
		};
		for (std::string tag(locale); !tag.empty() && text == nullptr; tag = core::LocaleParent(tag))
			(void)take(FindLocale(tag));
		if (held != nullptr && text == nullptr && !language.empty()) {
			for (uint16_t index = 0; index < KnownLocales.size(); index++)
				if (KnownLocales[index].Language == language && take(index)) break;
		}
		const bool translated = text != nullptr;
		if (!translated) (void)take(source);

		const std::string_view textLocale =
			chosen != NO_LOCALE ? std::string_view(KnownLocales[chosen].Tag) : fallbackLocale;
		if (resolvedLocale != nullptr) *resolvedLocale = textLocale;
		// A text in the viewer's own language is formatted for the viewer's
		// region, so one `en` table writes British dates to a British viewer.
		const bool sameLanguage = !language.empty() && LanguageOf(textLocale) == language;
		std::string rendered = RenderMessage(
			text != nullptr ? std::string_view(*text) : message.Source,
			message,
			sameLanguage ? locale : textLocale
		);

		const bool missing =
			!translated && (message.Key.IsValid() || held != nullptr) && !(held != nullptr && sameLanguage);
		if (!studioMissingMarker || !missing) return rendered;
		const std::string marker = message.Key.IsValid()
									   ? "[missing " + std::string(message.Key.Text()) + "] "
									   : std::string("[missing] ");
		return marker.size() + rendered.size() > MAXIMUM_OUTPUT_BYTES ? "[localization limit]"
																	  : marker + rendered;
	}
}
