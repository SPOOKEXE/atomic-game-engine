#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/scene/materials/StrandStyle.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>

namespace engine::scene {
	namespace {
		bool StyleFail(std::string *problem, std::string why) {
			if (problem != nullptr) *problem = std::move(why);
			return false;
		}

		// One value: a word of the field's choice or a number.
		bool ReadStyleValue(const StyleField &field, std::string_view one, float &value) {
			for (uint32_t at = 0; !field.Options.empty(); ++at) {
				const std::string_view word = StyleOption(field, at);
				if (word.empty()) break;
				if (word != one) continue;
				value = static_cast<float>(at);
				return true;
			}
			float read = 0.0f;
			const auto parsed = std::from_chars(one.data(), one.data() + one.size(), read);
			if (parsed.ec != std::errc{} || parsed.ptr != one.data() + one.size() || !std::isfinite(read))
				return false;
			value = std::clamp(field.Whole ? std::round(read) : read, field.Least, field.Most);
			return true;
		}
	}

	bool IsStyleText(std::string_view text) {
		return IsStrandStyle(text) || IsScatterStyle(text);
	}

	std::string_view StyleOption(const StyleField &field, uint32_t at) {
		std::string_view rest = field.Options;
		for (; at > 0 && !rest.empty(); --at) {
			const size_t comma = rest.find(',');
			rest = comma == rest.npos ? std::string_view{} : rest.substr(comma + 1);
		}
		return rest.substr(0, rest.find(','));
	}

	const StyleField *FindStyleField(std::span<const StyleField> fields, std::string_view key) {
		const auto found = std::ranges::find(fields, key, &StyleField::Key);
		return found == fields.end() ? nullptr : &*found;
	}

	bool ReadStyleFields(
		std::string_view text,
		std::span<const StyleField> fields,
		float *values,
		std::string_view what,
		std::string *problem,
		bool (*other)(void *context, std::string_view key, std::string_view value),
		void *context
	) {
		while (!text.empty()) {
			const size_t end = std::min(text.find(';'), text.size());
			const std::string_view pair = text.substr(0, end);
			text.remove_prefix(std::min(end + 1, text.size()));
			if (pair.empty()) continue;
			const size_t equals = pair.find('=');
			const std::string key(pair.substr(0, equals));
			std::string_view rest = equals == pair.npos ? std::string_view{} : pair.substr(equals + 1);
			if (equals != pair.npos && other != nullptr && other(context, key, rest)) continue;
			const StyleField *const field = FindStyleField(fields, key);
			if (equals == pair.npos || field == nullptr)
				return StyleFail(problem, std::string(what) + " has no '" + key + "'");
			for (uint32_t index = 0; index < field->Count; ++index) {
				const size_t comma = std::min(rest.find(','), rest.size());
				if (!ReadStyleValue(*field, rest.substr(0, comma), values[field->Index + index]))
					return StyleFail(
						problem,
						field->Options.empty()
							? "'" + key + "' takes " + std::to_string(field->Count) + " number(s)"
							: "'" + key + "' is one of " + std::string(field->Options)
					);
				rest.remove_prefix(std::min(comma + 1, rest.size()));
			}
			if (!rest.empty())
				return StyleFail(
					problem, "'" + key + "' takes " + std::to_string(field->Count) + " number(s)"
				);
		}
		return true;
	}

	void WriteStyleFields(
		std::string &text,
		std::span<const StyleField> fields,
		const float *values,
		const float *defaults,
		bool follows
	) {
		for (const StyleField &field : fields) {
			const float *const from = values + field.Index;
			if (std::equal(from, from + field.Count, defaults + field.Index)) continue;
			if (follows) text += ';';
			follows = true;
			text += field.Key;
			char separator = '=';
			for (uint32_t index = 0; index < field.Count; ++index) {
				const float value = std::clamp(from[index], field.Least, field.Most);
				text += separator;
				separator = ',';
				const std::string_view word = StyleOption(field, static_cast<uint32_t>(value));
				if (!word.empty()) {
					text += word;
					continue;
				}
				char number[32];
				const auto written = std::to_chars(number, number + sizeof(number), value);
				text.append(number, written.ptr);
			}
		}
	}
}
