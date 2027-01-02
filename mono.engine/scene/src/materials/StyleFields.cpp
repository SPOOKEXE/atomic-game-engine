#include <engine/core/Chars.hpp>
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

		// One value: the name of a member for a choice, else a number.
		bool ReadStyleValue(const StyleField &field, std::string_view one, float &value) {
			if (field.Choice != nullptr) return SetStyleMember(field, one, value);
			float read = 0.0f;
			const auto parsed = core::FromChars(one.data(), one.data() + one.size(), read);
			if (parsed.ec != std::errc{} || parsed.ptr != one.data() + one.size() || !std::isfinite(read))
				return false;
			value = FitStyleValue(field, read);
			return true;
		}
	}

	bool IsStyleText(std::string_view text) {
		return IsStrandStyle(text) || IsScatterStyle(text);
	}

	std::string_view StyleMember(const StyleField &field, float value) {
		return field.Choice->Members[static_cast<size_t>(FitStyleValue(field, value))];
	}

	bool SetStyleMember(const StyleField &field, std::string_view name, float &value) {
		const auto found = std::ranges::find(field.Choice->Members, name);
		if (found == field.Choice->Members.end()) return false;
		value = static_cast<float>(found - field.Choice->Members.begin());
		return true;
	}

	std::string StyleMembers(const StyleField &field) {
		std::string all;
		for (const std::string_view member : field.Choice->Members) {
			if (!all.empty()) all += ", ";
			all += member;
		}
		return all;
	}

	float FitStyleValue(const StyleField &field, float value) {
		return std::clamp(
			field.Kind == StyleKind::Number ? value : std::round(value), field.Least, field.Most
		);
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
						field->Choice == nullptr
							? "'" + key + "' takes " + std::to_string(field->Count) + " number(s)"
							: "'" + key + "' is one of " + StyleMembers(*field)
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
				text += separator;
				separator = ',';
				if (field.Choice != nullptr) {
					text += StyleMember(field, from[index]);
					continue;
				}
				const float value = std::clamp(from[index], field.Least, field.Most);
				char number[32];
				const auto written = std::to_chars(number, number + sizeof(number), value);
				text.append(number, written.ptr);
			}
		}
	}
}
