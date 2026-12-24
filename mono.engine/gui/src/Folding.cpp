#include <engine/gui/Folding.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <utf8proc.h>
#include <utility>

namespace engine::gui {

	namespace {
		// Latin letters that are not a plain one with a mark, and double quotes, neither of
		// which utf8proc writes in ASCII.
		constexpr std::array<std::pair<utf8proc_int32_t, std::string_view>, 18> LETTERS{{
			{0x00AB, "\""},
			{0x00BB, "\""},
			{0x00C6, "AE"},
			{0x00D8, "O"},
			{0x00DF, "ss"},
			{0x00E6, "ae"},
			{0x00F8, "o"},
			{0x0110, "D"},
			{0x0111, "d"},
			{0x0131, "i"},
			{0x0141, "L"},
			{0x0142, "l"},
			{0x0152, "OE"},
			{0x0153, "oe"},
			{0x1E9E, "SS"},
			{0x201C, "\""},
			{0x201D, "\""},
			{0x201E, "\""},
		}};
	}

	std::optional<std::string> FoldToAscii(std::string_view text) {
		const auto plain = [](std::string_view words) {
			return std::ranges::all_of(words, [](char letter) {
				return static_cast<unsigned char>(letter) < 0x80;
			});
		};
		if (plain(text)) return std::string(text);

		utf8proc_uint8_t *mapped = nullptr;
		const utf8proc_ssize_t length = utf8proc_map(
			reinterpret_cast<const utf8proc_uint8_t *>(text.data()),
			static_cast<utf8proc_ssize_t>(text.size()),
			&mapped,
			static_cast<utf8proc_option_t>(
				UTF8PROC_STABLE | UTF8PROC_COMPAT | UTF8PROC_DECOMPOSE | UTF8PROC_STRIPMARK | UTF8PROC_LUMP
			)
		);
		const std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)> held(mapped, &std::free);
		if (length < 0) return std::nullopt;

		std::string out;
		out.reserve(static_cast<size_t>(length));
		for (utf8proc_ssize_t at = 0; at < length;) {
			utf8proc_int32_t letter = 0;
			const utf8proc_ssize_t read = utf8proc_iterate(mapped + at, length - at, &letter);
			if (read <= 0) return std::nullopt;
			at += read;
			if (letter < 0x80) {
				out.push_back(static_cast<char>(letter));
				continue;
			}
			const auto *found =
				std::ranges::find(LETTERS, letter, &std::pair<utf8proc_int32_t, std::string_view>::first);
			if (found == LETTERS.end()) return std::nullopt;
			out += found->second;
		}
		return out;
	}
}
