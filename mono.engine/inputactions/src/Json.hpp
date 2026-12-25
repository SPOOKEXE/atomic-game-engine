#pragma once

// Reading and writing bounded JSON with every mistake named. Shared by the map
// and the profile, and private to this module.

#include <engine/core/Chars.hpp>
#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Map.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::inputactions::json {

	using Json = nlohmann::ordered_json;

	template <size_t N> using Names = std::array<std::string_view, N>;

	// Collects issues under a path, so a reader says where it is once.
	class Reporter {
	  public:
		explicit Reporter(std::vector<MapIssue> &issues) : Issues(issues) {}

		void Fail(std::string where, std::string message) {
			Fatal = true;
			Add({std::move(where), std::move(message), true});
		}
		void Warn(std::string where, std::string message) {
			Add({std::move(where), std::move(message), false});
		}

		bool Fatal = false;

	  private:
		void Add(MapIssue issue) {
			if (Issues.size() < MAXIMUM_ISSUES) Issues.push_back(std::move(issue));
		}

		std::vector<MapIssue> &Issues;
	};

	inline std::string Indexed(std::string_view where, size_t index) {
		return std::string(where) + "[" + std::to_string(index) + "]";
	}

	// One JSON object being read. Every field asked for is marked, so whatever
	// is left over is reported rather than ignored.
	class Fields {
	  public:
		Fields(const Json &object, std::string where, Reporter &report)
			: Object(object), Where(std::move(where)), Report(report) {}

		const Json *Find(std::string_view name) {
			Seen.emplace(name);
			const auto found = Object.find(name);
			return found == Object.end() ? nullptr : &*found;
		}

		std::string At(std::string_view name) const {
			return Where.empty() ? std::string(name) : Where + "." + std::string(name);
		}

		void Text(std::string_view name, std::string &out, size_t limit = MAXIMUM_PATH_BYTES) {
			const Json *value = Find(name);
			if (value == nullptr) return;
			if (!value->is_string() || value->get_ref<const std::string &>().size() > limit) {
				Report.Fail(At(name), "must be text of at most " + std::to_string(limit) + " bytes");
				return;
			}
			out = value->get<std::string>();
		}

		void Flag(std::string_view name, bool &out) {
			const Json *value = Find(name);
			if (value == nullptr) return;
			if (!value->is_boolean()) return Report.Fail(At(name), "must be true or false");
			out = value->get<bool>();
		}

		void Number(std::string_view name, float &out) {
			const Json *value = Find(name);
			if (value == nullptr) return;
			const double number = value->is_number() ? value->get<double>() : NAN;
			if (!std::isfinite(number) || std::abs(number) > 1e6)
				return Report.Fail(At(name), "must be a number between -1000000 and 1000000");
			out = static_cast<float>(number);
		}

		template <typename Integer>
		void Whole(std::string_view name, Integer &out, int64_t low, int64_t high) {
			const Json *value = Find(name);
			if (value == nullptr) return;
			const bool whole = value->is_number_integer() &&
							   (!value->is_number_unsigned() || value->get<uint64_t>() <= INT64_MAX);
			const int64_t number = whole ? value->get<int64_t>() : 0;
			if (!whole || number < low || number > high)
				return Report.Fail(
					At(name),
					"must be a whole number from " + std::to_string(low) + " to " + std::to_string(high)
				);
			out = static_cast<Integer>(number);
		}

		template <typename E, size_t N> void Choice(std::string_view name, const Names<N> &names, E &out) {
			const Json *value = Find(name);
			if (value == nullptr) return;
			if (value->is_string()) {
				const auto found = std::ranges::find(names, value->get_ref<const std::string &>());
				if (found != names.end()) {
					out = static_cast<E>(found - names.begin());
					return;
				}
			}
			std::string message = "must be one of";
			for (const std::string_view choice : names)
				message.append(" ").append(choice);
			Report.Fail(At(name), std::move(message));
		}

		void Texts(std::string_view name, std::vector<std::string> &out, size_t limit) {
			const Json *value = Find(name);
			if (value == nullptr) return;
			if (!value->is_array() || value->size() > limit)
				return Report.Fail(At(name), "must be a list of at most " + std::to_string(limit));
			for (size_t index = 0; index < value->size(); index++) {
				const Json &entry = (*value)[index];
				if (!entry.is_string() || entry.get_ref<const std::string &>().size() > MAXIMUM_PATH_BYTES) {
					Report.Fail(Indexed(At(name), index), "must be text");
					continue;
				}
				out.push_back(entry.get<std::string>());
			}
		}

		// Calls back for each object of a list.
		template <typename Read> void Rows(std::string_view name, size_t limit, Read &&read) {
			const Json *value = Find(name);
			if (value == nullptr) return;
			if (!value->is_array() || value->size() > limit)
				return Report.Fail(At(name), "must be a list of at most " + std::to_string(limit));
			for (size_t index = 0; index < value->size(); index++)
				read((*value)[index], index);
		}

		void RefuseTheRest() {
			for (const auto &[key, value] : Object.items()) {
				if (!Seen.contains(key)) Report.Fail(At(key), "is not a field this version knows");
			}
		}

	  private:
		const Json &Object;
		std::string Where;
		Reporter &Report;
		std::set<std::string, std::less<>> Seen;
	};

	// Parses text into JSON with a bound on depth, a bound on the fields of an object
	// and no key given twice.
	inline std::optional<Json> ReadJson(std::string_view source, Reporter &report) {
		if (source.size() > MAXIMUM_MAP_BYTES) {
			report.Fail("", "is larger than " + std::to_string(MAXIMUM_MAP_BYTES) + " bytes");
			return std::nullopt;
		}
		// Both are checked before the parser sees them. Its own stack is what a deep
		// document would spend, and an ordered object looks through every field it
		// has for each new one, so a wide one takes the square of its size.
		size_t depth = 0;
		std::array<size_t, MAXIMUM_JSON_DEPTH + 1> fields{};
		bool quoted = false;
		for (size_t at = 0; at < source.size(); at++) {
			const char character = source[at];
			if (quoted) {
				if (character == '\\') at++;
				if (character == '"') quoted = false;
			} else if (character == '"') {
				quoted = true;
			} else if (character == '{' || character == '[') {
				if (++depth > MAXIMUM_JSON_DEPTH) {
					report.Fail("", "is nested deeper than " + std::to_string(MAXIMUM_JSON_DEPTH));
					return std::nullopt;
				}
				fields[depth] = 0;
			} else if (character == ':') {
				if (++fields[depth] > MAXIMUM_JSON_FIELDS) {
					report.Fail(
						"", "has more than " + std::to_string(MAXIMUM_JSON_FIELDS) + " fields in one object"
					);
					return std::nullopt;
				}
			} else if ((character == '}' || character == ']') && depth > 0) {
				depth--;
			}
		}

		std::vector<std::set<std::string>> keys;
		std::string repeated;
		const auto watch = [&](int, Json::parse_event_t event, Json &value) {
			if (event == Json::parse_event_t::object_start) keys.emplace_back();
			if (event == Json::parse_event_t::object_end && !keys.empty()) keys.pop_back();
			if (event == Json::parse_event_t::key && !keys.empty() &&
				!keys.back().insert(value.get<std::string>()).second)
				repeated = value.get<std::string>();
			return true;
		};
		try {
			Json parsed = Json::parse(source.begin(), source.end(), watch);
			if (!repeated.empty()) {
				report.Fail(repeated, "is given twice in one object");
				return std::nullopt;
			}
			return parsed;
		} catch (const Json::exception &error) {
			report.Fail("", std::string("is not JSON: ") + error.what());
			return std::nullopt;
		}
	}

	// The double that prints as the float's shortest text, so 0.2f is written 0.2.
	inline double Shortest(float value) {
		std::array<char, 32> text{};
		const auto end = std::to_chars(text.data(), text.data() + text.size(), value).ptr;
		double result = value;
		(void)core::FromChars(text.data(), end, result);
		return result;
	}
}
