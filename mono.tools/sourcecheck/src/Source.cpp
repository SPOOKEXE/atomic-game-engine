#include <algorithm>
#include <cctype>
#include <cstddef>
#include <fstream>
#include <set>
#include <sourcecheck/Source.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace sourcecheck {

	namespace {

		namespace fs = std::filesystem;

		bool IsSourceIdentifierChar(char c) {
			return (std::isalnum(static_cast<unsigned char>(c)) != 0) || c == '_';
		}

		// A word boundary check, so `namespace` matches and `mynamespace` does not.
		bool WordAt(std::string_view text, size_t index, std::string_view word) {
			if (index + word.size() > text.size() || text.compare(index, word.size(), word) != 0) {
				return false;
			}
			if (index > 0 && IsSourceIdentifierChar(text[index - 1])) {
				return false;
			}
			const size_t after = index + word.size();
			return after >= text.size() || !IsSourceIdentifierChar(text[after]);
		}

		size_t SkipSpace(std::string_view text, size_t index) {
			while (index < text.size() && (std::isspace(static_cast<unsigned char>(text[index])) != 0)) {
				index++;
			}
			return index;
		}

		// Reads an identifier, allowing `::` so a qualified name comes back whole.
		std::string ReadName(std::string_view text, size_t &index) {
			const size_t start = index;
			while (index < text.size()) {
				if (IsSourceIdentifierChar(text[index])) {
					index++;
				} else if (text[index] == ':' && index + 1 < text.size() && text[index + 1] == ':') {
					index += 2;
				} else {
					break;
				}
			}
			return std::string(text.substr(start, index - start));
		}

		size_t LineOf(std::string_view text, size_t offset) {
			return static_cast<size_t>(
					   std::count(text.begin(), text.begin() + static_cast<long>(offset), '\n')
				   ) +
				   1;
		}

		// The keywords that appear where a member's type would, and mean the
		// declaration is not a data member.
		bool IsDeclarationKeyword(std::string_view word) {
			static constexpr std::string_view WORDS[] = {
				"using",	 "typedef",	  "static",	   "friend",  "return",	  "enum",	"template", "public",
				"private",	 "protected", "explicit",  "virtual", "operator", "struct", "class",	"union",
				"namespace", "constexpr", "consteval", "inline",  "extern",	  "auto",	"decltype",
			};
			for (const std::string_view candidate : WORDS) {
				if (word == candidate) {
					return true;
				}
			}
			return false;
		}

		// The identifiers that can sit in front of a `(` without the record having
		// behaviour.
		bool IsControlWord(std::string_view word) {
			static constexpr std::string_view WORDS[] = {
				"if",
				"for",
				"while",
				"switch",
				"return",
				"sizeof",
				"alignof",
				"static_assert",
				"noexcept",
				"decltype",
			};
			for (const std::string_view candidate : WORDS) {
				if (word == candidate) {
					return true;
				}
			}
			return false;
		}

		// Splits a record body into `;`-terminated declarations at the body's own
		// depth, so a nested record contributes one entry rather than its members.
		std::vector<std::pair<size_t, std::string>> Declarations(std::string_view body, size_t bodyStart) {
			std::vector<std::pair<size_t, std::string>> parts;
			int depth = 0;
			size_t start = 0;
			for (size_t index = 0; index < body.size(); index++) {
				const char c = body[index];
				if (c == '{' || c == '(' || c == '[') {
					depth++;
				} else if (c == '}' || c == ')' || c == ']') {
					depth--;
				} else if (c == ';' && depth == 0) {
					parts.emplace_back(bodyStart + start, std::string(body.substr(start, index - start)));
					start = index + 1;
				}
			}
			if (start < body.size()) {
				parts.emplace_back(bodyStart + start, std::string(body.substr(start)));
			}
			return parts;
		}

		std::string Collapse(std::string_view text) {
			std::string out;
			bool space = false;
			for (const char c : text) {
				if (std::isspace(static_cast<unsigned char>(c)) != 0) {
					space = !out.empty();
					continue;
				}
				if (space) {
					out.push_back(' ');
					space = false;
				}
				out.push_back(c);
			}
			return out;
		}

		// Whether a `;`-terminated declaration declares a function.
		//
		// The text is cut at the first `=` first, so `int Count = Size();` is data
		// with an initialiser rather than behaviour.
		bool DeclaresFunction(std::string_view declaration) {
			int depth = 0;
			size_t end = declaration.size();
			for (size_t index = 0; index < declaration.size(); index++) {
				const char c = declaration[index];
				if (c == '{' || c == '(' || c == '[' || c == '<') {
					depth++;
				} else if (c == '}' || c == ')' || c == ']' || c == '>') {
					depth--;
				} else if (c == '=' && depth == 0) {
					end = index;
					break;
				}
			}

			const std::string_view head = declaration.substr(0, end);
			for (size_t index = 0; index < head.size(); index++) {
				if (head[index] != '(') {
					continue;
				}
				size_t back = index;
				while (back > 0 && (std::isspace(static_cast<unsigned char>(head[back - 1])) != 0)) {
					back--;
				}
				const size_t nameEnd = back;
				while (back > 0 && IsSourceIdentifierChar(head[back - 1])) {
					back--;
				}
				if (back == nameEnd) {
					continue;
				}
				if (!IsControlWord(head.substr(back, nameEnd - back))) {
					return true;
				}
			}
			return false;
		}

		// The offset of the last character of a declaration's head, so a member
		// spread over several lines is reported on the line its name is on rather
		// than on the line the previous declaration ended.
		size_t HeadEnd(std::string_view declaration) {
			int depth = 0;
			size_t end = declaration.size();
			for (size_t index = 0; index < declaration.size(); index++) {
				const char c = declaration[index];
				if (c == '(' || c == '[' || c == '{' || c == '<') {
					depth++;
				} else if (c == ')' || c == ']' || c == '}' || c == '>') {
					depth--;
				} else if (c == '=' && depth == 0) {
					end = index;
					break;
				}
			}
			while (end > 0 && (std::isspace(static_cast<unsigned char>(declaration[end - 1])) != 0)) {
				end--;
			}
			return (end == 0) ? 0 : end - 1;
		}

		// Pulls `TYPE NAME` out of one declaration, or reports that it is not a
		// data member.
		bool AsMember(std::string_view declaration, std::string &type, std::string &name) {
			int depth = 0;
			size_t end = declaration.size();
			for (size_t index = 0; index < declaration.size(); index++) {
				const char c = declaration[index];
				if (c == '(' || c == '[' || c == '{') {
					depth++;
				} else if (c == ')' || c == ']' || c == '}') {
					depth--;
				} else if (c == '=' && depth == 0) {
					end = index;
					break;
				}
			}

			std::string head = Collapse(declaration.substr(0, end));

			// An access specifier has no `;` after it, so it arrives glued to the
			// front of the declaration that follows it.
			for (const std::string_view specifier : {"public:", "private:", "protected:"}) {
				const size_t at = head.rfind(specifier);
				if (at != std::string::npos) {
					head = head.substr(at + specifier.size());
				}
			}
			const size_t lead = head.find_first_not_of(' ');
			head = (lead == std::string::npos) ? std::string() : head.substr(lead);

			// A trailing array bound is part of the declarator, not the name.
			const size_t bracket = head.find('[');
			if (bracket != std::string::npos) {
				head = head.substr(0, bracket);
			}
			// A bit-field declares its width after a colon. `::` is qualification
			// and is not one.
			for (size_t scan = 0; scan + 1 < head.size() + 1 && scan < head.size(); scan++) {
				if (head[scan] != ':') {
					continue;
				}
				if (scan + 1 < head.size() && head[scan + 1] == ':') {
					scan++;
					continue;
				}
				head = head.substr(0, scan);
				break;
			}
			while (!head.empty() && head.back() == ' ') {
				head.pop_back();
			}
			if (head.empty() || head.find('(') != std::string::npos || head.find('{') != std::string::npos) {
				return false;
			}

			const size_t nameEnd = head.size();
			if (!IsSourceIdentifierChar(head[nameEnd - 1])) {
				return false;
			}
			size_t nameStart = nameEnd;
			while (nameStart > 0 && IsSourceIdentifierChar(head[nameStart - 1])) {
				nameStart--;
			}
			if (nameStart == 0) {
				return false;
			}

			name = head.substr(nameStart, nameEnd - nameStart);
			std::string front = head.substr(0, nameStart);
			while (!front.empty() && front.back() == ' ') {
				front.pop_back();
			}
			if (front.empty()) {
				return false;
			}

			// `mutable const std::vector<T>` is still a vector of T; the leading
			// specifier is not the type and is not what a rule matches on.
			size_t cursor = 0;
			while (cursor < front.size()) {
				const size_t wordEnd = front.find(' ', cursor);
				const std::string word =
					front.substr(cursor, wordEnd == std::string::npos ? std::string::npos : wordEnd - cursor);
				if (word == "mutable" || word == "const" || word == "volatile") {
					cursor = (wordEnd == std::string::npos) ? front.size() : wordEnd + 1;
					continue;
				}
				break;
			}
			front = front.substr(cursor);
			if (front.empty()) {
				return false;
			}

			const size_t firstEnd = front.find(' ');
			const std::string firstWord = front.substr(0, firstEnd);
			if (IsDeclarationKeyword(firstWord) || firstWord.starts_with("#")) {
				return false;
			}

			type = front;
			return true;
		}
	}

	namespace {
		// Whether the quote at `index` only parts the digits of a number, as in `1'000`.
		bool PartsDigits(std::string_view text, size_t index) {
			const auto word = [&](size_t at) {
				return at < text.size() && std::isalnum(static_cast<unsigned char>(text[at])) != 0;
			};
			if (index == 0 || !word(index - 1) || !word(index + 1)) return false;
			size_t first = index;
			while (first > 0 && (word(first - 1) || text[first - 1] == '\'' || text[first - 1] == '.'))
				first--;
			return std::isdigit(static_cast<unsigned char>(text[first])) != 0;
		}
	}

	std::string Strip(std::string_view text) {
		std::string out(text.size(), ' ');
		size_t index = 0;
		while (index < text.size()) {
			const char c = text[index];

			if (c == '\n') {
				out[index] = '\n';
				index++;
				continue;
			}

			if (c == '/' && index + 1 < text.size() && text[index + 1] == '/') {
				while (index < text.size() && text[index] != '\n') {
					index++;
				}
				continue;
			}

			if (c == '/' && index + 1 < text.size() && text[index + 1] == '*') {
				index += 2;
				while (index + 1 < text.size() && !(text[index] == '*' && text[index + 1] == '/')) {
					if (text[index] == '\n') {
						out[index] = '\n';
					}
					index++;
				}
				index = std::min(index + 2, text.size());
				continue;
			}

			// A raw string ends at its own delimiter, so a `//` or a brace inside
			// embedded shader source is text rather than code.
			if (c == 'R' && index + 1 < text.size() && text[index + 1] == '"') {
				const size_t open = text.find('(', index + 2);
				if (open != std::string::npos) {
					const std::string closing =
						")" + std::string(text.substr(index + 2, open - index - 2)) + "\"";
					const size_t close = text.find(closing, open);
					const size_t end = (close == std::string::npos) ? text.size() : close + closing.size();
					for (size_t scan = index; scan < end; scan++) {
						out[scan] = (text[scan] == '\n') ? '\n' : ' ';
					}
					index = end;
					continue;
				}
			}

			if (c == '"' || (c == '\'' && !PartsDigits(text, index))) {
				out[index] = c;
				index++;
				while (index < text.size() && text[index] != c) {
					if (text[index] == '\\') {
						index++;
					}
					if (index < text.size() && text[index] == '\n') {
						out[index] = '\n';
					}
					index++;
				}
				if (index < text.size()) {
					out[index] = c;
					index++;
				}
				continue;
			}

			out[index] = c;
			index++;
		}
		return out;
	}

	std::vector<Record> Records(std::string_view text) {
		std::vector<Record> found;

		// One linear pass with a scope stack. Namespaces and records are pushed
		// by name; every other brace is pushed anonymously, so a function body
		// cannot be mistaken for a record's.
		struct Scope {
			enum class Kind : uint8_t { Namespace, Record, Other };
			Kind What = Kind::Other;
			std::string Name;
			size_t Index = 0;
			size_t BodyStart = 0;
		};
		std::vector<Scope> stack;

		const auto namespaceChain = [&stack]() {
			std::string chain;
			for (const Scope &scope : stack) {
				if (scope.What != Scope::Kind::Namespace || scope.Name.empty()) {
					continue;
				}
				if (!chain.empty()) {
					chain += "::";
				}
				chain += scope.Name;
			}
			return chain;
		};

		const auto enclosingRecord = [&stack]() {
			for (size_t index = stack.size(); index > 0; index--) {
				if (stack[index - 1].What == Scope::Kind::Record) {
					return stack[index - 1].Name;
				}
			}
			return std::string();
		};

		size_t index = 0;
		while (index < text.size()) {
			const char c = text[index];

			if (c == '}') {
				if (!stack.empty()) {
					const Scope scope = stack.back();
					stack.pop_back();
					if (scope.What == Scope::Kind::Record) {
						Record &record = found[scope.Index];
						const std::string_view body = text.substr(scope.BodyStart, index - scope.BodyStart);
						for (const auto &[offset, declaration] : Declarations(body, scope.BodyStart)) {
							if (DeclaresFunction(declaration)) {
								record.HasBehaviour = true;
								continue;
							}
							std::string type;
							std::string name;
							if (AsMember(declaration, type, name)) {
								record.Members.push_back(
									{type, name, LineOf(text, offset + HeadEnd(declaration))}
								);
							}
						}
					}
				}
				index++;
				continue;
			}

			if (c == '{') {
				stack.push_back({Scope::Kind::Other, "", 0, index + 1});
				index++;
				continue;
			}

			if (c == 'n' && WordAt(text, index, "namespace")) {
				size_t cursor = SkipSpace(text, index + 9);
				const std::string name = ReadName(text, cursor);
				cursor = SkipSpace(text, cursor);
				if (cursor < text.size() && text[cursor] == '{') {
					stack.push_back({Scope::Kind::Namespace, name, 0, cursor + 1});
					index = cursor + 1;
					continue;
				}
				index += 9;
				continue;
			}

			// `enum class` and `enum struct` open an enumeration, not a record,
			// and reading one as a record would mint a member out of its last
			// enumerator.
			const bool isStruct = c == 's' && WordAt(text, index, "struct");
			const bool isClass = c == 'c' && WordAt(text, index, "class");
			const bool isUnion = c == 'u' && WordAt(text, index, "union");
			bool afterEnum = false;
			if (isStruct || isClass || isUnion) {
				size_t before = index;
				while (before > 0 && (std::isspace(static_cast<unsigned char>(text[before - 1])) != 0)) {
					before--;
				}
				afterEnum = before >= 4 && WordAt(text, before - 4, "enum");
			}
			if (!afterEnum && (isStruct || isClass || isUnion)) {
				const size_t keyword = isClass ? 5u : (isUnion ? 5u : 6u);
				size_t cursor = SkipSpace(text, index + keyword);
				const std::string name = ReadName(text, cursor);
				cursor = SkipSpace(text, cursor);

				// `final`, then an optional base list, then the body. A `;` or a
				// `(` first means a forward declaration or an elaborated type in
				// a parameter, and neither opens a scope.
				if (WordAt(text, cursor, "final")) {
					cursor = SkipSpace(text, cursor + 5);
				}
				if (cursor < text.size() && text[cursor] == ':') {
					while (cursor < text.size() && text[cursor] != '{' && text[cursor] != ';' &&
						   text[cursor] != ')') {
						cursor++;
					}
				}
				if (!name.empty() && cursor < text.size() && text[cursor] == '{') {
					Record record;
					record.Name = name;
					record.Namespace = namespaceChain();
					record.Enclosing = enclosingRecord();
					record.Line = LineOf(text, index);
					found.push_back(record);
					stack.push_back({Scope::Kind::Record, name, found.size() - 1, cursor + 1});
					index = cursor + 1;
					continue;
				}
				index += keyword;
				continue;
			}

			index++;
		}

		return found;
	}

	std::vector<Enumeration> Enums(std::string_view text) {
		std::vector<Enumeration> found;
		std::vector<std::string> namespaces;
		std::vector<bool> named;

		size_t index = 0;
		while (index < text.size()) {
			const char c = text[index];
			if (c == '}') {
				if (!named.empty()) {
					if (named.back()) {
						namespaces.pop_back();
					}
					named.pop_back();
				}
				index++;
				continue;
			}
			if (c == '{') {
				named.push_back(false);
				index++;
				continue;
			}
			if (c == 'n' && WordAt(text, index, "namespace")) {
				size_t cursor = SkipSpace(text, index + 9);
				const std::string name = ReadName(text, cursor);
				cursor = SkipSpace(text, cursor);
				if (cursor < text.size() && text[cursor] == '{' && !name.empty()) {
					namespaces.push_back(name);
					named.push_back(true);
					index = cursor + 1;
					continue;
				}
				index += 9;
				continue;
			}
			if (c == 'e' && WordAt(text, index, "enum")) {
				size_t cursor = SkipSpace(text, index + 4);
				if (WordAt(text, cursor, "class")) {
					cursor = SkipSpace(text, cursor + 5);
				} else if (WordAt(text, cursor, "struct")) {
					cursor = SkipSpace(text, cursor + 6);
				}
				const std::string name = ReadName(text, cursor);
				if (!name.empty()) {
					std::string chain;
					for (const std::string &part : namespaces) {
						if (!chain.empty()) {
							chain += "::";
						}
						chain += part;
					}
					found.push_back({name, chain, LineOf(text, index)});
				}
				index += 4;
				continue;
			}
			index++;
		}

		return found;
	}

	std::vector<std::string> Includes(std::string_view raw) {
		std::vector<std::string> found;
		size_t line = 0;
		while (line < raw.size()) {
			size_t end = raw.find('\n', line);
			if (end == std::string_view::npos) {
				end = raw.size();
			}
			const std::string_view text = raw.substr(line, end - line);
			const size_t hash = text.find('#');
			if (hash != std::string_view::npos && text.find("include", hash) != std::string_view::npos) {
				const size_t open = text.find_first_of("<\"", hash);
				if (open != std::string_view::npos) {
					const char closing = (text[open] == '<') ? '>' : '"';
					const size_t close = text.find(closing, open + 1);
					if (close != std::string_view::npos) {
						found.emplace_back(text.substr(open + 1, close - open - 1));
					}
				}
			}
			line = end + 1;
		}
		return found;
	}

	namespace {

		// Where a marker starts, when the line is a comment and the marker is the
		// first thing in it.
		//
		// **The line has to begin with the comment**, so that this file's own
		// prose about `// arch-waiver` - and the tool's help text, which prints an
		// example - are not read as markers by a scan of the repository that
		// contains them.
		size_t MarkerAt(std::string_view line, std::string_view marker) {
			const size_t first = line.find_first_not_of(" \t");
			if (first == std::string_view::npos || line.compare(first, 2, "//") != 0) {
				return std::string_view::npos;
			}
			const size_t text = line.find_first_not_of(" \t", first + 2);
			if (text == std::string_view::npos || line.compare(text, marker.size(), marker) != 0) {
				return std::string_view::npos;
			}
			return text;
		}

		// One line of a file, by its one-based number.
		std::string_view LineText(std::string_view raw, size_t number) {
			size_t cursor = 0;
			for (size_t current = 1; cursor < raw.size(); current++) {
				size_t end = raw.find('\n', cursor);
				if (end == std::string_view::npos) {
					end = raw.size();
				}
				if (current == number) {
					return raw.substr(cursor, end - cursor);
				}
				cursor = end + 1;
			}
			return {};
		}

		// The one-based line of the first line at or after `from` that carries
		// something other than a comment or whitespace.
		size_t FirstCodeLine(std::string_view raw, size_t from) {
			size_t line = from;
			size_t number = 0;
			size_t cursor = 0;
			size_t current = 1;
			while (cursor < raw.size()) {
				size_t end = raw.find('\n', cursor);
				if (end == std::string_view::npos) {
					end = raw.size();
				}
				if (current > line) {
					const std::string_view text = raw.substr(cursor, end - cursor);
					const size_t first = text.find_first_not_of(" \t\r");
					if (first != std::string_view::npos && text.compare(first, 2, "//") != 0) {
						number = current;
						break;
					}
				}
				cursor = end + 1;
				current++;
			}
			return number;
		}
	}

	std::vector<Waiver> Waivers(std::string_view raw) {
		std::vector<Waiver> found;
		size_t cursor = 0;
		size_t current = 1;
		while (cursor < raw.size()) {
			size_t end = raw.find('\n', cursor);
			if (end == std::string_view::npos) {
				end = raw.size();
			}
			const std::string_view text = raw.substr(cursor, end - cursor);
			const size_t marker = MarkerAt(text, "arch-waiver ");
			if (marker != std::string_view::npos) {
				const std::string_view rest = text.substr(marker + 12);
				const size_t colon = rest.find(':');
				Waiver waiver;
				waiver.Line = current;
				if (colon == std::string_view::npos) {
					waiver.Rule = std::string(rest);
				} else {
					waiver.Rule = std::string(rest.substr(0, colon));
					std::string reason(rest.substr(colon + 1));
					const size_t first = reason.find_first_not_of(" \t\r");
					reason = (first == std::string::npos) ? std::string() : reason.substr(first);
					while (!reason.empty() && (reason.back() == ' ' || reason.back() == '\r')) {
						reason.pop_back();
					}
					waiver.Reason = reason;
				}
				while (!waiver.Rule.empty() && waiver.Rule.back() == ' ') {
					waiver.Rule.pop_back();
				}
				waiver.Covers = FirstCodeLine(raw, current);

				// A reason wraps, so the comment lines between the marker and the
				// declaration it covers are the rest of the same sentence. Reading only
				// the first line would print half a reason in a build log, which is the
				// half that reads like an excuse.
				for (size_t line = current + 1; line < waiver.Covers; line++) {
					const std::string_view more = LineText(raw, line);
					const size_t at = more.find("//");
					if (at == std::string_view::npos) {
						continue;
					}
					const size_t start = more.find_first_not_of(" \t", at + 2);
					if (start == std::string_view::npos) {
						continue;
					}
					std::string tail(more.substr(start));
					while (!tail.empty() && (tail.back() == ' ' || tail.back() == '\r')) {
						tail.pop_back();
					}
					if (waiver.Reason.empty()) {
						waiver.Reason = tail;
					} else if (!tail.empty()) {
						waiver.Reason += " " + tail;
					}
				}

				found.push_back(waiver);
			}
			cursor = end + 1;
			current++;
		}
		return found;
	}

	std::vector<size_t> Crossings(std::string_view raw) {
		std::vector<size_t> found;
		size_t cursor = 0;
		size_t current = 1;
		while (cursor < raw.size()) {
			size_t end = raw.find('\n', cursor);
			if (end == std::string_view::npos) {
				end = raw.size();
			}
			const std::string_view text = raw.substr(cursor, end - cursor);
			if (MarkerAt(text, "arch-crossing") != std::string_view::npos) {
				const size_t covers = FirstCodeLine(raw, current);
				if (covers != 0) {
					found.push_back(covers);
				}
			}
			cursor = end + 1;
			current++;
		}
		return found;
	}

	namespace {

		// Blanks every preprocessor line, continuations included, so a macro
		// body is never read as a declaration. Offsets and newlines stay.
		std::string BlankDirectives(std::string_view stripped) {
			std::string out(stripped);
			size_t line = 0;
			while (line < out.size()) {
				const size_t first = out.find_first_not_of(" \t", line);
				size_t end = out.find('\n', line);
				if (first != std::string::npos && first < (end == std::string::npos ? out.size() : end) &&
					out[first] == '#') {
					while (end != std::string::npos && end > 0 && out[end - 1] == '\\') {
						end = out.find('\n', end + 1);
					}
					const size_t stop = end == std::string::npos ? out.size() : end;
					for (size_t index = first; index < stop; index++) {
						if (out[index] != '\n') {
							out[index] = ' ';
						}
					}
				}
				line = end == std::string::npos ? out.size() : end + 1;
			}
			return out;
		}

		// The offset just past the brace that closes the one at `open`.
		size_t PastBraces(std::string_view text, size_t open) {
			int depth = 0;
			for (size_t index = open; index < text.size(); index++) {
				if (text[index] == '{') {
					depth++;
				} else if (text[index] == '}' && --depth == 0) {
					return index + 1;
				}
			}
			return text.size();
		}

		// The first `=` that is an initialiser rather than part of `==`, `<=`,
		// `>=`, `!=` or `operator=`.
		size_t Assignment(std::string_view text) {
			for (size_t index = 0; index < text.size(); index++) {
				if (text[index] != '=') {
					continue;
				}
				const char before = index > 0 ? text[index - 1] : ' ';
				const char after = index + 1 < text.size() ? text[index + 1] : ' ';
				if (after == '=' || before == '=' || before == '<' || before == '>' || before == '!') {
					index++;
					continue;
				}
				if (index >= 8 && text.substr(index - 8, 8) == "operator") {
					continue;
				}
				return index;
			}
			return std::string_view::npos;
		}

		// The identifier ending just before `end`, skipping spaces.
		std::string_view WordBefore(std::string_view text, size_t end) {
			while (end > 0 && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
				end--;
			}
			size_t start = end;
			while (start > 0 && IsSourceIdentifierChar(text[start - 1])) {
				start--;
			}
			return text.substr(start, end - start);
		}

		bool StartsWithWord(std::string_view text, std::string_view word) {
			return WordAt(text, 0, word);
		}

		// Whether a `{` after this head opens an initialiser rather than a body:
		// `= {...}`, `= T{1}`, or `Type name{...}`.
		bool IsInitialiser(std::string_view head) {
			// An `=` inside a parameter list is a default argument, not this.
			const size_t equals = Assignment(head);
			if (equals != std::string_view::npos && equals < head.find('(')) {
				return true;
			}
			if (StartsWithWord(head, "struct") || StartsWithWord(head, "class") ||
				StartsWithWord(head, "union") || StartsWithWord(head, "enum") ||
				StartsWithWord(head, "template") || head.find('(') != std::string_view::npos) {
				return false;
			}
			return !head.empty() && IsSourceIdentifierChar(head.back()) &&
				   head.find(' ') != std::string_view::npos;
		}

		// A parameter list's types: names and defaults dropped, spacing removed,
		// so `const Vec &a, int b = 2` and `const Vec& x, int` agree.
		std::string ParameterShape(std::string_view list) {
			std::string shape;
			int depth = 0;
			size_t start = 0;
			for (size_t index = 0; index <= list.size(); index++) {
				const char c = index < list.size() ? list[index] : ',';
				if (c == '(' || c == '<' || c == '[' || c == '{') {
					depth++;
					continue;
				}
				if (c == ')' || c == '>' || c == ']' || c == '}') {
					depth--;
					continue;
				}
				if (c != ',' || depth > 0) {
					continue;
				}
				std::string_view parameter = list.substr(start, index - start);
				start = index + 1;
				const size_t equals = Assignment(parameter);
				if (equals != std::string_view::npos) {
					parameter = parameter.substr(0, equals);
				}
				std::string text = Collapse(parameter);
				// A trailing name follows a space, `&` or `*` and leaves a type.
				size_t name = text.size();
				while (name > 0 && IsSourceIdentifierChar(text[name - 1])) {
					name--;
				}
				if (name > 0 && name < text.size() &&
					(text[name - 1] == ' ' || text[name - 1] == '&' || text[name - 1] == '*')) {
					text.erase(name);
				}
				std::erase(text, ' ');
				if (!shape.empty()) {
					shape += ',';
				}
				shape += text;
			}
			return shape;
		}

		// Reads one namespace-scope declaration and records it when it is
		// internal. `body` says whether a `{...}` followed rather than a `;`.
		void Declare(
			std::string_view source,
			size_t offset,
			std::string_view raw,
			bool body,
			bool anonymous,
			const std::string &chain,
			std::vector<Internal> &out
		) {
			const std::string head = Collapse(raw);
			if (head.empty()) {
				return;
			}
			const size_t equals = Assignment(head);
			const size_t paren = head.find('(');
			const std::string_view before =
				std::string_view(head).substr(0, std::min({equals, paren, head.size()}));
			bool isStatic = false;
			for (size_t index = 0; index < before.size(); index++) {
				if (WordAt(before, index, "static")) {
					isStatic = true;
					break;
				}
			}
			if (!anonymous && !isStatic) {
				return;
			}
			for (const std::string_view skip :
				 {"namespace",
				  "friend",
				  "typedef",
				  "extern",
				  "static_assert",
				  "template class",
				  "template struct"}) {
				if (head.starts_with(skip) &&
					(head.size() == skip.size() || !IsSourceIdentifierChar(head[skip.size()]))) {
					return;
				}
			}
			if (head.starts_with("using namespace")) {
				return;
			}

			Internal found;
			found.Namespace = chain;
			const size_t lead = raw.find_first_not_of(" \t\r\n");
			found.Line = LineOf(source, offset + (lead == std::string_view::npos ? 0 : lead));

			std::string_view rest = head;
			if (StartsWithWord(rest, "template")) {
				int depth = 0;
				size_t index = rest.find('<');
				for (; index != std::string_view::npos && index < rest.size(); index++) {
					if (rest[index] == '<') {
						depth++;
					} else if (rest[index] == '>' && --depth == 0) {
						break;
					}
				}
				rest = index == std::string_view::npos || index >= rest.size()
						   ? std::string_view()
						   : rest.substr(SkipSpace(rest, index + 1));
			}
			const bool isTemplate = rest.size() != head.size();

			if (StartsWithWord(rest, "using")) {
				size_t cursor = SkipSpace(rest, 5);
				found.Name = ReadName(rest, cursor);
				const size_t alias = Assignment(rest);
				if (found.Name.empty() || alias == std::string_view::npos) {
					return;
				}
				found.What = Internal::Kind::Alias;
				found.Shape = Collapse(rest.substr(alias + 1));
				std::erase(found.Shape, ' ');
				out.push_back(found);
				return;
			}

			if (StartsWithWord(rest, "struct") || StartsWithWord(rest, "class") ||
				StartsWithWord(rest, "union") || StartsWithWord(rest, "enum")) {
				if (!body || paren != std::string::npos) {
					return;
				}
				const size_t keyword = rest.find(' ');
				if (keyword == std::string_view::npos) {
					return;
				}
				size_t cursor = SkipSpace(rest, keyword);
				// `enum class` and `enum struct`.
				if (WordAt(rest, cursor, "class")) {
					cursor = SkipSpace(rest, cursor + 5);
				} else if (WordAt(rest, cursor, "struct")) {
					cursor = SkipSpace(rest, cursor + 6);
				}
				if (rest.substr(cursor).starts_with("[[")) {
					const size_t close = rest.find("]]", cursor);
					if (close == std::string_view::npos) {
						return;
					}
					cursor = SkipSpace(rest, close + 2);
				}
				found.Name = ReadName(rest, cursor);
				if (found.Name.empty()) {
					return;
				}
				found.What = Internal::Kind::Type;
				out.push_back(found);
				return;
			}

			if (paren != std::string::npos && (equals == std::string::npos || paren < equals)) {
				if (!body) {
					return;
				}
				const std::string_view name = WordBefore(head, paren);
				// `Owner::Method(` defines a member, which is not internal.
				const size_t nameStart = static_cast<size_t>(name.data() - head.data());
				if (name.empty() || IsControlWord(name) || IsDeclarationKeyword(name) ||
					(nameStart > 0 && head[nameStart - 1] == ':')) {
					return;
				}
				if (before.find("operator") != std::string_view::npos) {
					return;
				}
				int depth = 0;
				size_t close = paren;
				for (; close < head.size(); close++) {
					if (head[close] == '(') {
						depth++;
					} else if (head[close] == ')' && --depth == 0) {
						break;
					}
				}
				found.Name = std::string(name);
				found.What = Internal::Kind::Function;
				found.Shape = (isTemplate ? "template " : "") +
							  ParameterShape(std::string_view(head).substr(paren + 1, close - paren - 1));
				out.push_back(found);
				return;
			}

			// A variable: the last identifier before its initialiser, with an
			// array extent or brace initialiser cut off first.
			std::string_view declarator = std::string_view(head).substr(0, std::min(equals, head.size()));
			const size_t brace = declarator.find('{');
			if (brace != std::string_view::npos) {
				declarator = declarator.substr(0, brace);
			}
			const size_t extent = declarator.find('[');
			if (extent != std::string_view::npos) {
				declarator = declarator.substr(0, extent);
			}
			const std::string_view name = WordBefore(declarator, declarator.size());
			if (name.empty() || IsDeclarationKeyword(name) ||
				Collapse(declarator).find(' ') == std::string::npos) {
				return;
			}
			found.Name = std::string(name);
			found.What = Internal::Kind::Variable;
			out.push_back(found);
		}
	}

	std::vector<Internal> Internals(std::string_view stripped) {
		const std::string text = BlankDirectives(stripped);
		std::vector<Internal> found;

		// Only namespaces are pushed. Every other brace is stepped over whole.
		struct Scope {
			bool Anonymous = false;
			std::string Name;
		};
		std::vector<Scope> stack;
		const auto chain = [&stack]() {
			std::string joined;
			for (const Scope &scope : stack) {
				if (scope.Name.empty()) {
					continue;
				}
				joined += (joined.empty() ? "" : "::") + scope.Name;
			}
			return joined;
		};
		const auto anonymous = [&stack]() {
			return std::any_of(stack.begin(), stack.end(), [](const Scope &scope) {
				return scope.Anonymous;
			});
		};

		size_t start = 0;
		size_t index = 0;
		while (index < text.size()) {
			const char c = text[index];
			if (c == '{') {
				const std::string_view raw = std::string_view(text).substr(start, index - start);
				const std::string head = Collapse(raw);
				if (head == "namespace" || head.starts_with("namespace ") ||
					head.starts_with("inline namespace")) {
					const size_t word = head.rfind("namespace") + 9;
					size_t cursor = SkipSpace(head, word);
					const std::string name = ReadName(head, cursor);
					stack.push_back({name.empty(), name});
					start = index + 1;
					index++;
					continue;
				}
				if (head.starts_with("extern \"")) {
					// `extern "C" {` scopes linkage, not names.
					stack.push_back({false, ""});
					start = index + 1;
					index++;
					continue;
				}
				const size_t past = PastBraces(text, index);
				if (IsInitialiser(head)) {
					index = past;
					continue;
				}
				Declare(text, start, raw, true, anonymous(), chain(), found);
				index = past;
				start = past;
				continue;
			}
			if (c == '}') {
				if (!stack.empty()) {
					stack.pop_back();
				}
				start = index + 1;
			} else if (c == ';') {
				Declare(
					text,
					start,
					std::string_view(text).substr(start, index - start),
					false,
					anonymous(),
					chain(),
					found
				);
				start = index + 1;
			}
			index++;
		}
		return found;
	}

	std::vector<std::string> NoUnitySources(std::string_view cmake) {
		std::vector<std::string> sources;
		size_t at = 0;
		// CMake keeps a source with compile settings of its own out as well, listed or in a variable.
		constexpr std::string_view PROPERTIES = "set_source_files_properties(",
								   HERE = "${CMAKE_CURRENT_SOURCE_DIR}/";
		constexpr std::string_view APART[] = {
			"SKIP_UNITY_BUILD_INCLUSION",
			"COMPILE_OPTIONS",
			"COMPILE_DEFINITIONS",
			"COMPILE_FLAGS",
			"INCLUDE_DIRECTORIES"
		};
		const auto each = [](std::string_view list, const auto &take) {
			for (size_t from = 0;
				 (from = list.find_first_not_of(" \t\r\n\"", from)) != std::string_view::npos;) {
				const size_t to = std::min(list.find_first_of(" \t\r\n\"", from), list.size());
				take(list.substr(from, to - from));
				from = to;
			}
		};
		const auto source = [&](std::string_view token) {
			if (token.starts_with(HERE)) token.remove_prefix(HERE.size());
			if (token.ends_with(".cpp") && std::ranges::find(sources, token) == sources.end())
				sources.emplace_back(token);
		};
		while ((at = cmake.find(PROPERTIES, at)) != std::string_view::npos) {
			at += PROPERTIES.size();
			const std::string_view call = cmake.substr(at, cmake.find(')', at) - at);
			const size_t split = call.find("PROPERTIES");
			if (split == std::string_view::npos || std::ranges::none_of(APART, [&](std::string_view key) {
					return call.find(key, split) != std::string_view::npos;
				}))
				continue;
			each(call.substr(0, split), [&](std::string_view token) {
				source(token);
				if (!token.starts_with("${") || !token.ends_with('}')) return;
				const std::string name(token.substr(2, token.size() - 3));
				const std::string opens = "set(" + name + " ";
				const size_t set = cmake.find(opens);
				if (set == std::string_view::npos) return;
				const size_t from = set + opens.size();
				each(cmake.substr(from, cmake.find(')', from) - from), source);
			});
		}
		at = 0;
		while ((at = cmake.find("NO_UNITY", at)) != std::string_view::npos) {
			const bool word = (at == 0 || !IsSourceIdentifierChar(cmake[at - 1])) &&
							  (at + 8 >= cmake.size() || !IsSourceIdentifierChar(cmake[at + 8]));
			size_t cursor = at + 8;
			at = cursor;
			if (!word) {
				continue;
			}
			// Tokens until `)` or the next all-capitals keyword. A `#` comment
			// runs to the end of its line.
			while (cursor < cmake.size()) {
				const char c = cmake[cursor];
				if (std::isspace(static_cast<unsigned char>(c)) != 0) {
					cursor++;
					continue;
				}
				if (c == '#') {
					cursor = cmake.find('\n', cursor);
					cursor = cursor == std::string_view::npos ? cmake.size() : cursor;
					continue;
				}
				if (c == ')') {
					break;
				}
				size_t end = cursor;
				while (end < cmake.size() && std::isspace(static_cast<unsigned char>(cmake[end])) == 0 &&
					   cmake[end] != ')') {
					end++;
				}
				const std::string_view token = cmake.substr(cursor, end - cursor);
				if (std::all_of(token.begin(), token.end(), [](char t) {
						return (std::isupper(static_cast<unsigned char>(t)) != 0) || t == '_';
					})) {
					break;
				}
				sources.emplace_back(token);
				cursor = end;
			}
		}
		return sources;
	}

	File Parse(std::string_view path, std::string_view text) {
		File file;
		file.Path = std::string(path);
		file.Raw = std::string(text);
		file.Stripped = Strip(text);
		file.Records = Records(file.Stripped);
		file.Enums = Enums(file.Stripped);
		file.Includes = Includes(file.Raw);
		file.Waivers = Waivers(file.Raw);
		file.Crossings = Crossings(file.Raw);
		file.Internals = Internals(file.Stripped);
		return file;
	}

	namespace {

		bool SkippedDirectory(const std::string &name) {
			// `fixtures` is this tool's own negative test data. Scanning the
			// repository that holds it would otherwise report every deliberate
			// violation in it, and the tool would fail on its own suite.
			return name == "mono.vendor" || name == "node_modules" || name == "fixtures" ||
				   name.starts_with(".");
		}

		std::string Normalise(const fs::path &path) {
			std::string text = path.generic_string();
			return text;
		}
	}

	Tree Scan(const fs::path &root) {
		Tree tree;
		std::vector<fs::path> paths;
		std::vector<fs::path> shaders;

		std::error_code error;
		fs::recursive_directory_iterator walk(root, fs::directory_options::skip_permission_denied, error);
		if (error) {
			return tree;
		}
		for (auto entry = walk; entry != fs::recursive_directory_iterator(); entry.increment(error)) {
			if (error) {
				break;
			}
			if (entry->is_directory(error)) {
				if (SkippedDirectory(entry->path().filename().string())) {
					entry.disable_recursion_pending();
				}
				continue;
			}
			const std::string extension = entry->path().extension().string();
			if (extension == ".glsl" || extension == ".vert" || extension == ".frag" ||
				extension == ".comp") {
				if (Normalise(entry->path()).find("/shaders/") != std::string::npos) {
					shaders.push_back(entry->path());
				}
				continue;
			}
			if (extension != ".hpp" && extension != ".cpp" && extension != ".h" && extension != ".inl") {
				continue;
			}
			paths.push_back(entry->path());
		}
		std::sort(paths.begin(), paths.end());
		std::sort(shaders.begin(), shaders.end());

		for (const fs::path &path : shaders) {
			std::ifstream stream(path, std::ios::binary);
			std::ostringstream buffer;
			buffer << stream.rdbuf();
			File file;
			file.Path = Normalise(fs::relative(path, root));
			file.Raw = buffer.str();
			file.Stripped = Strip(file.Raw);
			file.Includes = Includes(file.Raw);
			file.Waivers = Waivers(file.Raw);
			tree.Shaders.push_back(std::move(file));
		}

		for (const fs::path &path : paths) {
			std::ifstream stream(path, std::ios::binary);
			if (!stream) {
				continue;
			}
			std::ostringstream buffer;
			buffer << stream.rdbuf();

			const std::string relative = Normalise(fs::relative(path, root));
			File file = Parse(relative, buffer.str());

			// A module is a directory with an `include/` in it. Walking up from
			// the file finds it without a list of module names to maintain.
			fs::path directory = path.parent_path();
			while (directory.string().size() >= root.string().size()) {
				if (fs::is_directory(directory / "include")) {
					file.Module = directory.filename().string();
					file.ModuleDir = Normalise(fs::relative(directory, root));
					const std::string prefix = file.ModuleDir + "/include/";
					if (file.Path.starts_with(prefix)) {
						file.IncludePath = file.Path.substr(prefix.size());
					}
					break;
				}
				if (!directory.has_parent_path() || directory.parent_path() == directory) {
					break;
				}
				directory = directory.parent_path();
			}

			file.Test = file.Path.find("/tests/") != std::string::npos ||
						file.Path.find("/benchmarks/") != std::string::npos ||
						file.Path.starts_with("tests/") || file.Path.starts_with("benchmarks/");

			tree.Files.push_back(std::move(file));
		}

		const auto readText = [](const fs::path &path) {
			std::ifstream stream(path, std::ios::binary);
			std::ostringstream buffer;
			buffer << stream.rdbuf();
			return buffer.str();
		};

		// `set(MONO_UNITY_BATCH "8" ...)`.
		const std::string top = readText(root / "CMakeLists.txt");
		const size_t batch = top.find("set(MONO_UNITY_BATCH");
		if (batch != std::string::npos) {
			const size_t digits = top.find_first_of("0123456789", batch);
			if (digits != std::string::npos) {
				tree.UnityBatch =
					std::stoul(top.substr(digits, top.find_first_not_of("0123456789", digits) - digits));
			}
		}

		// Every module directory holding a `src/` source, read once.
		std::vector<std::string> modules;
		for (const File &file : tree.Files) {
			const size_t src = file.Path.find("/src/");
			if (!file.Test && src != std::string::npos && file.Path.ends_with(".cpp")) {
				modules.push_back(file.Path.substr(0, src));
			}
		}
		std::sort(modules.begin(), modules.end());
		modules.erase(std::unique(modules.begin(), modules.end()), modules.end());
		for (const std::string &module : modules) {
			const std::string cmake = readText(root / module / "CMakeLists.txt");
			if (cmake.find("mono_add_library(") == std::string::npos) {
				continue;
			}
			tree.UnityTargets.push_back(module);
			for (const std::string &source : NoUnitySources(cmake)) {
				tree.NoUnity.push_back(module + "/" + source);
			}
		}

		// Every directory holding a `tests/`, the same way.
		std::set<std::string> tested;
		for (const File &file : tree.Files) {
			const size_t tests = file.Path.find("/tests/");
			if (tests != std::string::npos) {
				tested.insert(file.Path.substr(0, tests));
			}
		}
		for (const std::string &module : tested) {
			const std::string cmake = readText(root / module / "CMakeLists.txt");
			if (cmake.find("mono_add_library(") != std::string::npos ||
				cmake.find("mono_add_tests(") != std::string::npos) {
				tree.TestTargets.push_back(module);
			}
		}

		return tree;
	}
}
