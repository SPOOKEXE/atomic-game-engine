#pragma once

// The user-lane message a client sends when its player uses the tool they hold.
//
// Tagged from `Play.hpp`'s `PlayMessage` list, like `TextChat.hpp`. This file
// only frames it. `scene::AcceptToolActivation` decides whether it happens,
// with the player the host gave the connection, so the payload names no sender.
//
// @tier L10 · shared

#include <engine/scene/characters/ToolActivation.hpp>

#include <cstddef>
#include <span>
#include <vector>

namespace engine::game {

	// Frames one use.
	std::vector<std::byte> EncodeToolActivation(const scene::ToolActivationRequest &request);

	// Decodes one use. `out` is untouched on refusal: another tag, a null tool,
	// or any other length.
	bool DecodeToolActivation(std::span<const std::byte> bytes, scene::ToolActivationRequest &out);
}
