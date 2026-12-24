#include "ProfilerKeys.hpp"

namespace server {
	ProfilerKeyPress DecodeProfilerKey(std::string_view bytes) {
		if (bytes.empty()) return {};
		if (bytes.front() != '\x1b') {
			switch (bytes.front()) {
			case 'e':
			case 'E':
				return {ProfilerKey::Next, 1};
			case 'q':
			case 'Q':
				return {ProfilerKey::Previous, 1};
			default:
				return {ProfilerKey::None, 1};
			}
		}

		// F1 is `ESC O P` from most terminals and `ESC [ 1 1 ~` from the rest, and
		// `ESC [ [ A` on the Linux console.
		for (const std::string_view f1 : {"\x1bOP", "\x1b[11~", "\x1b[[A"})
			if (bytes.starts_with(f1)) return {ProfilerKey::Save, f1.size()};
		if (bytes.size() == 1) return {};
		if (bytes[1] == 'O') return {ProfilerKey::None, bytes.size() < 3 ? size_t{0} : size_t{3}};
		if (bytes[1] != '[') return {ProfilerKey::None, 1};
		if (bytes.starts_with("\x1b[[")) return {ProfilerKey::None, bytes.size() < 4 ? size_t{0} : size_t{4}};
		for (size_t index = 2; index < bytes.size(); index++)
			if (bytes[index] >= '@' && bytes[index] <= '~') return {ProfilerKey::None, index + 1};
		return {};
	}
}
