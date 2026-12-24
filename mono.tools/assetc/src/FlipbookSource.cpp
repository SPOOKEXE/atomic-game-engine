#include "FlipbookSource.hpp"

#include <engine/core/Chars.hpp>

#include <algorithm>
#include <charconv>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace assetc {

	namespace {
		std::string_view WithoutBlanks(std::string_view text) {
			constexpr std::string_view BLANKS = " \t\r";
			const size_t first = text.find_first_not_of(BLANKS);
			if (first == std::string_view::npos) return {};
			return text.substr(first, text.find_last_not_of(BLANKS) - first + 1);
		}

		template <typename Number> bool ReadNumber(std::string_view text, Number &out) {
			const char *const end = text.data() + text.size();
			std::from_chars_result read;
			if constexpr (std::is_floating_point_v<Number>)
				read = engine::core::FromChars(text.data(), end, out);
			else
				read = std::from_chars(text.data(), end, out);
			return read.ec == std::errc{} && read.ptr == end;
		}
	}

	bool ReadFlipbookSource(std::span<const std::byte> bytes, FlipbookSource &out, std::string &failure) {
		std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		FlipbookSource read;
		while (!text.empty()) {
			const size_t end = std::min(text.find('\n'), text.size());
			std::string_view line = text.substr(0, end);
			text.remove_prefix(std::min(end + 1, text.size()));
			line = WithoutBlanks(line.substr(0, line.find('#')));
			if (line.empty()) continue;

			const size_t equals = std::min(line.find('='), line.size());
			const std::string_view key = WithoutBlanks(line.substr(0, equals));
			const std::string_view value =
				equals == line.size() ? std::string_view() : WithoutBlanks(line.substr(equals + 1));
			bool sound = false;
			if (key == "side") sound = ReadNumber(value, read.Side);
			if (key == "frames") sound = ReadNumber(value, read.Frames);
			if (key == "fps") sound = ReadNumber(value, read.Fps);
			// A misspelt key would leave a still picture, and nobody would know why.
			if (!sound) {
				failure = "a flipbook has side, frames and fps, and cannot use '" + std::string(line) + "'";
				return false;
			}
		}
		out = read;
		return true;
	}
}
