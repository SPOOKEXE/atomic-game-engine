#pragma once

// The numbers of a style that is written as text: `StrandStyle` and `ScatterStyle`.
//
// Such a style is a struct of floats and nothing else. One table says of each float what it
// is called, what it may be and what it does, and the text, the sliders of an editor and the
// tables of a script are all made from it.
//
// @tier L7 · shared

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::scene {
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
		// Of a choice: its words, separated by commas. The number is which of them.
		std::string_view Options = {};
		// Whether only whole numbers mean something.
		bool Whole = false;
	};

	// Whether the text in a texture slot is a style of any kind, and so no name of a file.
	bool IsStyleText(std::string_view text);

	// The word of a choice, or nothing when `at` is past the last.
	std::string_view StyleOption(const StyleField &field, uint32_t at);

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
