#pragma once

// The user-lane message a client tells its host which locale it reads in with.
//
// Tagged from `Play.hpp`'s `PlayMessage` list. It names no player: the host
// applies it to the one the connection owns.
//
// @tier L10 · shared
// @since v0.27

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::game {

	// Frames a locale. Empty when it is not one.
	std::vector<std::byte> EncodeViewerLocale(std::string_view locale);

	// Reads a locale back in its canonical spelling. `out` is untouched when the
	// message is another kind, too long, or not a locale.
	bool DecodeViewerLocale(std::span<const std::byte> bytes, std::string &out);
}
