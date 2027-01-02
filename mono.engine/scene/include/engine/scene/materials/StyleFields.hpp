#pragma once

// The numbers of a style that is written as text: `StrandStyle` and `ScatterStyle`.
//
// Such a style is a struct of floats and nothing else. One table says of each float what it
// is called, what it may be and what it does, and the text, the sliders of an editor and the
// tables of a script are all made from it.
//
// @tier L7 · shared

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::scene {
	// An enum as a table can hold it. Scripts know it by the same name.
	struct StyleEnum {
		std::string_view Name;
		// By number.
		std::span<const std::string_view> Members;
	};

	// The names of an enum's members, all from its `Describe`, which answers nothing past the last.
	template <class E>
	inline constexpr auto STYLE_MEMBERS = [] {
		constexpr size_t COUNT = [] {
			size_t count = 0;
			while (!Describe(static_cast<E>(count)).empty())
				++count;
			return count;
		}();
		std::array<std::string_view, COUNT> members;
		for (size_t at = 0; at < COUNT; ++at)
			members[at] = Describe(static_cast<E>(at));
		return members;
	}();

	enum class StyleKind : uint8_t {
		Number,
		// Only whole numbers mean something.
		Whole,
		// On from a half up.
		Switch,
		// Which member of `StyleField::Choice` it is.
		Choice,
	};

	// One number of a style. A colour is three in a row.
	struct StyleField {
		// As written in the text.
		std::string_view Key;
		std::string_view Label;
		std::string_view Group;
		std::string_view Help;
		// Which float of the struct it is, and how many it takes: 1, or 3 for a colour.
		uint32_t Index = 0;
		uint32_t Count = 1;
		float Least = 0.0f;
		float Most = 1.0f;
		StyleKind Kind = StyleKind::Number;
		const StyleEnum *Choice = nullptr;
		// Of a field that means something only to some members of the enum that its table turns
		// on: a bit for each of those. 0 is all of them.
		uint32_t For = 0;
	};

	template <class E> constexpr uint32_t StyleBit(E member) {
		return 1u << static_cast<uint32_t>(member);
	}
	// Whether the field means something to that member. Everything else an editor may hide.
	template <class E> constexpr bool StyleUses(const StyleField &field, E member) {
		return field.For == 0 || (field.For & StyleBit(member)) != 0;
	}

	// Whether the text in a texture slot is a style of any kind, and so no name of a file.
	bool IsStyleText(std::string_view text);

	// The name of the member a choice's number is.
	std::string_view StyleMember(const StyleField &field, float value);
	// Sets a choice by the name of a member. False when there is no such member.
	bool SetStyleMember(const StyleField &field, std::string_view name, float &value);
	// "Inside, Outside, Joined", for a message.
	std::string StyleMembers(const StyleField &field);
	// `value` as the field may have it: in its range, and whole unless it is a plain number.
	float FitStyleValue(const StyleField &field, float value);

	const StyleField *FindStyleField(std::span<const StyleField> fields, std::string_view key);

	// Reads `key=value;key=value`. Values out of range are moved into it.
	//
	// @param values What the fields index. Keys that are not in the text are left alone.
	// @param what   What the message calls the thing, such as "a strand".
	// @param other  Called with keys no field has, and answers whether it took it.
	bool ReadStyleFields(
		std::string_view text,
		std::span<const StyleField> fields,
		float *values,
		std::string_view what,
		std::string *problem,
		bool (*other)(void *context, std::string_view key, std::string_view value) = nullptr,
		void *context = nullptr
	);

	// Appends the numbers that differ from `defaults` in the same form, after a `;` when
	// `text` already holds a pair.
	void WriteStyleFields(
		std::string &text,
		std::span<const StyleField> fields,
		const float *values,
		const float *defaults,
		bool follows
	);
}
