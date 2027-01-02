#pragma once
// @tier L0 · shared

#include <engine/core/Name.hpp>

#include <string_view>

namespace engine::core {

	// The name `text` was interned as, or an invalid Name when nothing has
	// interned it. Costs what `Name(text)` costs for a known text.
	//
	// For a question about text that may come from outside, such as a lookup a
	// script makes with a player's words: the registry never releases an entry,
	// so asking with `Name(text)` keeps every text ever asked for.
	//
	// @threadsafe
	Name FindName(std::string_view text);
}
