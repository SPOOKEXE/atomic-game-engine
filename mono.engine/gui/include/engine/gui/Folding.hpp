#pragma once

// Text for a face that has only ASCII, such as the host's own menus.
//
// @tier L7 · shared

#include <optional>
#include <string>
#include <string_view>

namespace engine::gui {

	// The text in ASCII, as a person without its letters would type it: `Größe` is
	// `Grosse`. Accents go, and typographic dashes and quotes become the plain ones.
	//
	// @return Nothing for text that cannot be written so, as Greek and Japanese cannot,
	//         and for bytes that are not UTF-8.
	// @since v0.28
	std::optional<std::string> FoldToAscii(std::string_view text);
}
