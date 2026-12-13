#include "Utf8.hpp"

#include <engine/core/Locale.hpp>
#include <engine/gui/LocalizationDocument.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>

namespace engine::gui {
	namespace {
		constexpr std::array<std::string_view, 4> FIELD_NAMES{"Key", "Source", "Context", "Example"};
		constexpr size_t FIELD_COUNT = FIELD_NAMES.size();

		struct CsvRow {
			std::vector<std::string> Fields;
			uint32_t Line = 1;
		};

		// Collects problems, up to the report's own limit.
		struct Reporter {
			DocumentReport &Report;

			void Add(std::string path, std::string message, uint32_t line) {
				if (Report.Issues.size() < DocumentLimits::HARD_MAXIMUM_ISSUES)
					Report.Issues.push_back({std::move(path), std::move(message), line});
				else
					Report.Truncated = true;
			}
		};

		bool SameIgnoringCase(std::string_view left, std::string_view right) {
			return std::equal(left.begin(), left.end(), right.begin(), right.end(), [](char a, char b) {
				const auto lower = [](char c) {
					return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
				};
				return lower(a) == lower(b);
			});
		}

		// Splits RFC 4180 text into rows. A blank line is skipped.
		bool
		ReadRows(std::string_view source, size_t maximumRows, std::vector<CsvRow> &rows, Reporter &reporter) {
			CsvRow row;
			std::string field;
			bool quoted = false;
			bool closed = false;
			uint32_t line = 1;
			const auto endField = [&] {
				row.Fields.push_back(std::move(field));
				field.clear();
				closed = false;
			};
			const auto endRow = [&] {
				endField();
				if (row.Fields.size() > 1 || !row.Fields.front().empty()) rows.push_back(std::move(row));
				row = {};
				if (rows.size() <= maximumRows) return true;
				reporter.Add("$", "localization row limit exceeded", rows.back().Line);
				return false;
			};
			row.Line = line;
			for (size_t index = 0; index < source.size(); index++) {
				const char character = source[index];
				if (quoted) {
					if (character != '"') {
						field += character;
						if (character == '\n') line++;
					} else if (index + 1 < source.size() && source[index + 1] == '"') {
						field += character;
						index++;
					} else {
						quoted = false;
						closed = true;
					}
					continue;
				}
				if (character == ',') {
					endField();
				} else if (character == '\n' || character == '\r') {
					if (character == '\r' && index + 1 < source.size() && source[index + 1] == '\n') index++;
					if (!endRow()) return false;
					row.Line = ++line;
				} else if (closed) {
					reporter.Add("$", "CSV text follows a closing quote", line);
					return false;
				} else if (character == '"') {
					if (!field.empty()) {
						reporter.Add("$", "quote begins after unquoted CSV text", line);
						return false;
					}
					quoted = true;
				} else {
					field += character;
				}
			}
			if (quoted) {
				reporter.Add("$", "CSV quoted field is unterminated", line);
				return false;
			}
			return (field.empty() && row.Fields.empty() && !closed) || endRow();
		}

		std::string RowPath(size_t index) {
			return "$.rows[" + std::to_string(index) + "]";
		}

		// Checks one row's cells and adds them, refusing a repeated id.
		bool Accept(
			LocalizationDocument &document,
			std::unordered_map<std::string, size_t> &byId,
			LocalizationRow row,
			const std::string &path,
			uint32_t line,
			Reporter &reporter
		) {
			const auto bad = [&](const char *message) {
				reporter.Add(path, message, line);
				return false;
			};
			if (row.Id().empty()) return bad("row has neither a key nor a source text");
			if (row.Key.size() > LocalizationDocument::MAXIMUM_KEY_BYTES) return bad("key is too long");
			for (const std::string *text : {&row.Source, &row.Context, &row.Example})
				if (text->size() > LocalizationDocument::MAXIMUM_TEXT_BYTES) return bad("text is too long");
			for (const std::string &text : row.Values)
				if (text.size() > LocalizationDocument::MAXIMUM_TEXT_BYTES) return bad("text is too long");
			if (!byId.emplace(row.Id(), document.Rows.size()).second) return bad("key is duplicated");
			document.Rows.push_back(std::move(row));
			return true;
		}

		// `locale,key,text`: each line fills one cell of the row its key names.
		void ReadLongForm(std::span<const CsvRow> rows, LocalizationDocument &document, Reporter &reporter) {
			std::unordered_map<std::string, size_t> byId;
			for (size_t index = 0; index < rows.size(); index++) {
				const CsvRow &row = rows[index];
				const auto bad = [&](const char *message) {
					reporter.Add(RowPath(index), message, row.Line);
				};
				if (row.Fields.size() != 3) {
					bad("CSV row must have three fields");
					continue;
				}
				if (!document.AddLocale(row.Fields[0])) {
					bad("locale tag is not valid, or there are too many");
					continue;
				}
				const std::string &key = row.Fields[1];
				auto found = byId.find(key);
				if (found == byId.end()) {
					if (!Accept(document, byId, {key, {}, {}, {}, {}}, RowPath(index), row.Line, reporter))
						continue;
					found = byId.find(key);
				}
				std::vector<std::string> &values = document.Rows[found->second].Values;
				values.resize(document.Locales.size());
				std::string &cell = values[document.Column(core::NormalizeLocale(row.Fields[0]))];
				if (!cell.empty())
					bad("locale and key are duplicated");
				else if (row.Fields[2].size() > LocalizationDocument::MAXIMUM_TEXT_BYTES)
					bad("text is too long");
				else
					cell = row.Fields[2];
			}
			for (LocalizationRow &row : document.Rows)
				row.Values.resize(document.Locales.size());
		}

		// One row per message. `columns` says what each header cell named: a
		// field, or `FIELD_COUNT` plus a locale's index.
		void ReadWideForm(
			std::span<const CsvRow> rows,
			std::span<const size_t> columns,
			LocalizationDocument &document,
			Reporter &reporter
		) {
			std::unordered_map<std::string, size_t> byId;
			for (size_t index = 0; index < rows.size(); index++) {
				const CsvRow &source = rows[index];
				if (source.Fields.size() > columns.size()) {
					reporter.Add(RowPath(index), "CSV row has more fields than the header", source.Line);
					continue;
				}
				LocalizationRow row;
				row.Values.resize(document.Locales.size());
				const std::array<std::string *, FIELD_COUNT> fields{
					&row.Key, &row.Source, &row.Context, &row.Example
				};
				for (size_t field = 0; field < source.Fields.size(); field++) {
					std::string &cell = columns[field] < FIELD_COUNT
											? *fields[columns[field]]
											: row.Values[columns[field] - FIELD_COUNT];
					cell = source.Fields[field];
				}
				(void)Accept(document, byId, std::move(row), RowPath(index), source.Line, reporter);
			}
		}

		void AppendCell(std::string &out, std::string_view text) {
			const bool quote = text.find_first_of(",\"\r\n") != std::string_view::npos ||
							   text.starts_with(' ') || text.ends_with(' ');
			if (!quote) {
				out += text;
				return;
			}
			out += '"';
			for (const char character : text) {
				if (character == '"') out += '"';
				out += character;
			}
			out += '"';
		}

		bool ValidCell(std::string_view text) {
			return text.size() <= LocalizationDocument::MAXIMUM_TEXT_BYTES && ValidUtf8(text);
		}
	}

	size_t LocalizationDocument::Column(std::string_view locale) const {
		return static_cast<size_t>(std::find(Locales.begin(), Locales.end(), locale) - Locales.begin());
	}

	LocalizationRow *LocalizationDocument::Find(std::string_view id) {
		const auto found = std::find_if(Rows.begin(), Rows.end(), [&](const LocalizationRow &row) {
			return row.Id() == id;
		});
		return found == Rows.end() ? nullptr : &*found;
	}

	const LocalizationRow *LocalizationDocument::Find(std::string_view id) const {
		return const_cast<LocalizationDocument *>(this)->Find(id);
	}

	bool LocalizationDocument::AddLocale(std::string_view locale) {
		std::string canonical = core::NormalizeLocale(locale);
		if (canonical.empty()) return false;
		if (Column(canonical) != Locales.size()) return true;
		if (Locales.size() == MAXIMUM_LOCALES) return false;
		Locales.push_back(std::move(canonical));
		for (LocalizationRow &row : Rows)
			row.Values.resize(Locales.size());
		return true;
	}

	bool LocalizationDocument::RemoveLocale(std::string_view locale) {
		const size_t column = Column(core::NormalizeLocale(locale));
		if (column == Locales.size()) return false;
		Locales.erase(Locales.begin() + static_cast<std::ptrdiff_t>(column));
		for (LocalizationRow &row : Rows)
			row.Values.erase(row.Values.begin() + static_cast<std::ptrdiff_t>(column));
		return true;
	}

	bool LocalizationDocument::SetRow(
		std::string_view key, std::string_view source, std::string_view context, std::string_view example
	) {
		if ((key.empty() && source.empty()) || key.size() > MAXIMUM_KEY_BYTES || !ValidUtf8(key) ||
			!ValidCell(source) || !ValidCell(context) || !ValidCell(example))
			return false;
		LocalizationRow *row = Find(key.empty() ? source : key);
		if (row == nullptr) {
			if (Rows.size() == MAXIMUM_ROWS) return false;
			row = &Rows.emplace_back();
			row->Key = key;
			row->Values.resize(Locales.size());
		}
		row->Source = source;
		row->Context = context;
		row->Example = example;
		return true;
	}

	bool LocalizationDocument::RenameRow(std::string_view id, std::string_view key) {
		LocalizationRow *row = Find(id);
		if (row == nullptr || key.size() > MAXIMUM_KEY_BYTES || !ValidUtf8(key)) return false;
		const std::string_view next = key.empty() ? std::string_view(row->Source) : key;
		if (next.empty()) return false;
		const LocalizationRow *holder = Find(next);
		if (holder != nullptr && holder != row) return false;
		row->Key = std::string(key);
		return true;
	}

	bool LocalizationDocument::SetValue(std::string_view id, std::string_view locale, std::string_view text) {
		LocalizationRow *row = Find(id);
		if (row == nullptr || !ValidCell(text) || !AddLocale(locale)) return false;
		row->Values[Column(core::NormalizeLocale(locale))] = text;
		return true;
	}

	bool LocalizationDocument::RemoveRow(std::string_view id) {
		const LocalizationRow *row = Find(id);
		if (row == nullptr) return false;
		Rows.erase(Rows.begin() + (row - Rows.data()));
		return true;
	}

	bool DecodeLocalizationCsv(std::string_view source, LocalizationDocument &out, DocumentReport &report) {
		report = {};
		Reporter reporter{report};
		if (source.size() > LocalizationDocument::MAXIMUM_CSV_BYTES) {
			reporter.Add("$", "localization source exceeds byte limit", 1);
			return false;
		}
		if (!ValidUtf8(source)) {
			reporter.Add("$", "CSV must be valid UTF-8", 1);
			return false;
		}
		if (source.starts_with("\xEF\xBB\xBF")) source.remove_prefix(3);

		// The long form spends a line on each translation, so the line count is
		// bounded by cells and `Accept` bounds the rows.
		std::vector<CsvRow> rows;
		if (!ReadRows(source, LocalizationDocument::MAXIMUM_ROWS * 8, rows, reporter)) return false;

		LocalizationDocument decoded;
		if (!rows.empty()) {
			const std::span<const CsvRow> body = std::span(rows).subspan(1);
			const std::vector<std::string> &header = rows.front().Fields;
			const bool longForm = header.size() == 3 && SameIgnoringCase(header[0], "locale") &&
								  SameIgnoringCase(header[1], "key") && SameIgnoringCase(header[2], "text");
			if (longForm) {
				ReadLongForm(body, decoded, reporter);
			} else {
				std::vector<size_t> columns;
				bool identified = false;
				for (const std::string &name : header) {
					const auto field =
						std::find_if(FIELD_NAMES.begin(), FIELD_NAMES.end(), [&](std::string_view candidate) {
							return SameIgnoringCase(name, candidate);
						});
					size_t column = static_cast<size_t>(field - FIELD_NAMES.begin());
					if (column == FIELD_COUNT) {
						if (!decoded.AddLocale(name)) {
							reporter.Add(
								"$",
								"CSV header must be Key,Source,Context,Example and locale tags, or "
								"locale,key,text",
								1
							);
							return false;
						}
						column += decoded.Column(core::NormalizeLocale(name));
					}
					if (std::find(columns.begin(), columns.end(), column) != columns.end()) {
						reporter.Add("$", "CSV header names a column twice", 1);
						return false;
					}
					identified = identified || column < 2;
					columns.push_back(column);
				}
				if (!identified) {
					reporter.Add("$", "CSV header needs a Key or a Source column", 1);
					return false;
				}
				ReadWideForm(body, columns, decoded, reporter);
			}
			if (decoded.Rows.size() > LocalizationDocument::MAXIMUM_ROWS)
				reporter.Add("$", "localization row limit exceeded", 1);
		}
		if (!report.Ok()) return false;
		out = std::move(decoded);
		return true;
	}

	std::string EncodeLocalizationCsv(const LocalizationDocument &document) {
		std::string out = "Key,Source,Context,Example";
		for (const std::string &locale : document.Locales)
			out += ',' + locale;
		out += '\n';
		for (const LocalizationRow &row : document.Rows) {
			for (const std::string *cell : {&row.Key, &row.Source, &row.Context, &row.Example}) {
				if (cell != &row.Key) out += ',';
				AppendCell(out, *cell);
			}
			for (const std::string &value : row.Values) {
				out += ',';
				AppendCell(out, value);
			}
			out += '\n';
		}
		return out;
	}
}
