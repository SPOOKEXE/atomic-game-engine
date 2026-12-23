#pragma once

// UTF-8 as text from outside has to be before it is kept, shown or written.
//
// @tier L8 · shared

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace engine::inputactions {

	// The bytes of the codepoint at a place, or zero when none is well formed
	// there: a stray or missing byte, a spelling longer than it needs to be, a
	// surrogate, or a number past the last codepoint.
	inline size_t CodepointWidth(std::string_view text, size_t at) {
		const auto byte = [&](size_t offset) {
			return at + offset < text.size() ? static_cast<uint8_t>(text[at + offset]) : uint8_t{0};
		};
		const uint8_t lead = byte(0);
		if (lead < 0x80) return at < text.size() ? 1 : 0;
		const size_t width = lead >= 0xc2 && lead <= 0xdf	? 2
							 : (lead & 0xf0) == 0xe0		? 3
							 : lead >= 0xf0 && lead <= 0xf4 ? 4
															: 0;
		for (size_t offset = 1; offset < width; offset++) {
			if ((byte(offset) & 0xc0) != 0x80) return 0;
		}
		const uint8_t second = byte(1);
		const bool bad = (lead == 0xe0 && second < 0xa0) || (lead == 0xed && second > 0x9f) ||
						 (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second > 0x8f);
		return bad ? 0 : width;
	}

	// Whether every byte belongs to a well-formed codepoint.
	inline bool IsUtf8(std::string_view text) {
		for (size_t at = 0; at < text.size();) {
			const size_t width = CodepointWidth(text, at);
			if (width == 0) return false;
			at += width;
		}
		return true;
	}
}
