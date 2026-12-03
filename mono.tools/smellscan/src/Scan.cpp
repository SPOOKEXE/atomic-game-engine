#include <algorithm>
#include <cctype>
#include <map>
#include <smellscan/Scan.hpp>

namespace smellscan {

	namespace {

		bool IsIdentifier(char c) {
			return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
		}

		size_t LineAt(std::string_view text, size_t offset) {
			return 1 + static_cast<size_t>(std::count(text.begin(), text.begin() + offset, '\n'));
		}

		void SkipSpace(std::string_view text, size_t &at) {
			while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])) != 0) {
				at++;
			}
		}

		// The offset just past a string literal starting at `at`, which is a `"`.
		size_t SkipString(std::string_view text, size_t at) {
			for (at++; at < text.size() && text[at] != '"'; at++) {
				if (text[at] == '\\') at++;
			}
			return std::min(at + 1, text.size());
		}

		// The offset just past a character literal starting at `at`, or `at + 1`
		// when the quote is a digit separator such as `1'000`.
		size_t SkipChar(std::string_view text, size_t at) {
			if (at > 0 && std::isalnum(static_cast<unsigned char>(text[at - 1])) != 0) return at + 1;
			for (at++; at < text.size() && text[at] != '\'' && text[at] != '\n'; at++) {
				if (text[at] == '\\') at++;
			}
			return std::min(at + 1, text.size());
		}

		// A bare integer literal (decimal or hex, optional sign and suffix).
		bool IsIntegerLiteral(std::string_view token) {
			if (!token.empty() && token.front() == '-') token.remove_prefix(1);
			if (token.empty() || std::isdigit(static_cast<unsigned char>(token.front())) == 0) {
				return false;
			}
			return std::ranges::all_of(token, [](char c) {
				return std::isxdigit(static_cast<unsigned char>(c)) != 0 || c == 'x' || c == 'X' ||
					   c == 'u' || c == 'U' || c == 'l' || c == 'L' || c == '\'';
			});
		}

		std::string_view Trim(std::string_view text) {
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
				text.remove_prefix(1);
			}
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
				text.remove_suffix(1);
			}
			return text;
		}

		// Whether the `{` at `at` opens a function body: it follows `)` (past
		// qualifiers such as `const`), and the word before the matching `(` is
		// a name rather than `if`, `for`, `while`, `switch` or `catch`.
		bool OpensFunction(std::string_view text, size_t at) {
			size_t back = at;
			for (;;) {
				while (back > 0 && std::isspace(static_cast<unsigned char>(text[back - 1])) != 0)
					back--;
				size_t word = back;
				while (word > 0 && IsIdentifier(text[word - 1]))
					word--;
				const std::string_view qualifier = text.substr(word, back - word);
				if (qualifier != "const" && qualifier != "noexcept" && qualifier != "override" &&
					qualifier != "final" && qualifier != "mutable") {
					break;
				}
				back = word;
			}
			if (back == 0 || text[back - 1] != ')') return false;
			int nesting = 0;
			for (back--;; back--) {
				if (text[back] == ')') nesting++;
				if (text[back] == '(' && --nesting == 0) break;
				if (back == 0) return false;
			}
			while (back > 0 && std::isspace(static_cast<unsigned char>(text[back - 1])) != 0)
				back--;
			size_t word = back;
			while (word > 0 && IsIdentifier(text[word - 1]))
				word--;
			const std::string_view name = text.substr(word, back - word);
			return !name.empty() && name != "if" && name != "for" && name != "while" && name != "switch" &&
				   name != "catch";
		}

		// `subject == "literal"` and `"literal" == subject`, grouped into runs
		// per subject where neighbours sit within `gap` lines. A run ends with
		// the function body it started in, so short lookups in neighbouring
		// functions that share a parameter name are not summed into one chain.
		void CompareChains(std::string_view text, const Thresholds &limits, std::vector<Finding> &out) {
			struct Run {
				size_t First = 0;
				size_t Last = 0;
				size_t Count = 0;
			};
			std::map<std::string, Run, std::less<>> open;
			auto close = [&](const std::string &subject, const Run &run) {
				if (run.Count >= limits.Chain) {
					out.push_back({Rule::CompareChain, run.First, run.Count, subject});
				}
			};
			auto record = [&](std::string_view subject, size_t line) {
				auto found = open.find(subject);
				if (found != open.end() && line - found->second.Last <= limits.ChainGap) {
					found->second.Last = line;
					found->second.Count++;
					return;
				}
				if (found != open.end()) {
					close(found->first, found->second);
					found->second = {line, line, 1};
					return;
				}
				open.emplace(std::string(subject), Run{line, line, 1});
			};

			size_t line = 1;
			int depth = 0;
			int functionDepth = 0;
			for (size_t at = 0; at < text.size(); at++) {
				const char c = text[at];
				if (c == '\n') {
					line++;
					continue;
				}
				if (c == '{') {
					depth++;
					if (functionDepth == 0 && OpensFunction(text, at)) functionDepth = depth;
					continue;
				}
				if (c == '}') {
					if (depth == functionDepth) {
						for (const auto &[subject, run] : open)
							close(subject, run);
						open.clear();
						functionDepth = 0;
					}
					depth--;
					continue;
				}
				if (c == '\'') {
					at = SkipChar(text, at) - 1;
					continue;
				}
				if (c == '"') {
					// `"literal" == subject`
					const size_t end = SkipString(text, at);
					size_t look = end;
					SkipSpace(text, look);
					if (text.substr(look, 2) == "==") {
						look += 2;
						SkipSpace(text, look);
						const size_t start = look;
						while (look < text.size() && IsIdentifier(text[look]))
							look++;
						if (look > start) record(text.substr(start, look - start), line);
					}
					for (size_t i = at; i < end && i < text.size(); i++) {
						if (text[i] == '\n') line++;
					}
					at = end - 1;
					continue;
				}
				if (text.substr(at, 2) != "==" || (at > 0 && (text[at - 1] == '!' || text[at - 1] == '='))) {
					continue;
				}
				// `subject == "literal"`: walk back over the subject.
				size_t back = at;
				while (back > 0 && std::isspace(static_cast<unsigned char>(text[back - 1])) != 0)
					back--;
				const size_t end = back;
				while (back > 0 && (IsIdentifier(text[back - 1]) || text[back - 1] == '.'))
					back--;
				size_t look = at + 2;
				SkipSpace(text, look);
				if (end > back && look < text.size() && text[look] == '"') {
					record(text.substr(back, end - back), line);
				}
				at++;
			}
			for (const auto &[subject, run] : open)
				close(subject, run);
		}

		// Integer `case` labels counted per `switch`, by brace depth.
		void MagicSwitches(std::string_view text, const Thresholds &limits, std::vector<Finding> &out) {
			struct Open {
				size_t Line = 0;
				int Depth = 0;
				size_t Integers = 0;
			};
			std::vector<Open> switches;
			int depth = 0;
			bool pendingSwitch = false;
			size_t pendingLine = 0;
			for (size_t at = 0; at < text.size(); at++) {
				const char c = text[at];
				if (c == '"') {
					at = SkipString(text, at) - 1;
					continue;
				}
				if (c == '\'') {
					// A character literal: `'{'` must not move the depth.
					at = SkipChar(text, at) - 1;
					continue;
				}
				if (c == '{') {
					depth++;
					if (pendingSwitch) {
						switches.push_back({pendingLine, depth, 0});
						pendingSwitch = false;
					}
					continue;
				}
				if (c == '}') {
					if (!switches.empty() && switches.back().Depth == depth) {
						if (switches.back().Integers >= limits.Cases) {
							out.push_back(
								{Rule::MagicSwitch, switches.back().Line, switches.back().Integers, {}}
							);
						}
						switches.pop_back();
					}
					depth--;
					continue;
				}
				if (!IsIdentifier(c) || (at > 0 && IsIdentifier(text[at - 1]))) continue;
				size_t end = at;
				while (end < text.size() && IsIdentifier(text[end]))
					end++;
				const std::string_view word = text.substr(at, end - at);
				if (word == "switch") {
					pendingSwitch = true;
					pendingLine = LineAt(text, at);
				} else if (word == "case" && !switches.empty()) {
					const size_t colon = text.find(':', end);
					if (colon != std::string_view::npos &&
						IsIntegerLiteral(Trim(text.substr(end, colon - end)))) {
						switches.back().Integers++;
					}
				}
				at = end - 1;
			}
		}

		// `JS_..._MAGIC_DEF(..., 3)`: the last argument a bare integer.
		void MagicDefs(std::string_view text, const Thresholds &limits, std::vector<Finding> &out) {
			size_t count = 0;
			size_t first = 0;
			for (size_t at = text.find("_MAGIC_DEF("); at != std::string_view::npos;
				 at = text.find("_MAGIC_DEF(", at + 1)) {
				int nesting = 0;
				size_t close = at + 10;
				size_t comma = close;
				for (; close < text.size(); close++) {
					if (text[close] == '"') {
						close = SkipString(text, close) - 1;
					} else if (text[close] == '(') {
						nesting++;
					} else if (text[close] == ')') {
						if (--nesting == 0) break;
					} else if (text[close] == ',' && nesting == 1) {
						comma = close;
					}
				}
				if (close >= text.size() || comma == at + 10) continue;
				if (IsIntegerLiteral(Trim(text.substr(comma + 1, close - comma - 1)))) {
					if (count == 0) first = LineAt(text, at);
					count++;
				}
			}
			if (count >= limits.MagicRows) out.push_back({Rule::MagicDef, first, count, {}});
		}
	}

	std::string_view RuleName(Rule rule) {
		switch (rule) {
		case Rule::CompareChain:
			return "compare-chain";
		case Rule::MagicSwitch:
			return "magic-switch";
		case Rule::MagicDef:
			return "magic-def";
		}
		return "unknown";
	}

	std::string StripComments(std::string_view text) {
		std::string out;
		out.reserve(text.size());
		for (size_t at = 0; at < text.size(); at++) {
			if (text[at] == '\'') {
				const size_t end = std::min(SkipChar(text, at), text.size());
				out.append(text.substr(at, end - at));
				at = end - 1;
			} else if (text[at] == '"') {
				// A raw string `R"(...)"` is not handled; the engine keeps its
				// few in tests and shaders, which a stray finding only flags.
				const size_t end = std::min(SkipString(text, at), text.size());
				out.append(text.substr(at, end - at));
				at = end - 1;
			} else if (text.substr(at, 2) == "//") {
				while (at < text.size() && text[at] != '\n')
					at++;
				if (at < text.size()) out.push_back('\n');
			} else if (text.substr(at, 2) == "/*") {
				const size_t end = text.find("*/", at + 2);
				const size_t stop = end == std::string_view::npos ? text.size() : end + 2;
				for (size_t i = at; i < stop; i++) {
					if (text[i] == '\n') out.push_back('\n');
				}
				at = stop - 1;
			} else {
				out.push_back(text[at]);
			}
		}
		return out;
	}

	std::vector<Finding> Scan(std::string_view text, const Thresholds &thresholds) {
		const std::string code = StripComments(text);
		std::vector<Finding> findings;
		CompareChains(code, thresholds, findings);
		MagicSwitches(code, thresholds, findings);
		MagicDefs(code, thresholds, findings);
		std::ranges::sort(findings, {}, &Finding::Line);
		return findings;
	}
}
