#pragma once

// The engine's default chat window, shipped as a Luau `LocalScript` rather
// than drawn by the host: it builds a `ScreenGui` of frames, labels and a
// `TextBox` in the local player's `PlayerGui`, so chat uses the same fonts and
// text path as any game interface. "/" opens the entry, Enter sends to the
// selected channel, Escape closes it, and nothing opens while
// `GuiService.MenuIsOpen`. Channel tabs come from the replicated
// `ChatService` tree. The client and Studio Play install the same script.
//
// A world whose scripts are JavaScript gets no default window, because one
// world runs one language.
// @tier L13 · client

#include <engine/ecs/Entity.hpp>

#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace client {

	// The installed script's instance name, under `ReplicatedFirst`.
	inline constexpr std::string_view DEFAULT_CHAT_NAME = "DefaultChat";

	// The window's Luau source.
	std::string_view DefaultChatSource();

	// Whether `instance` is the script `InstallDefaultChat` made.
	bool IsDefaultChat(const engine::ecs::Store &store, engine::ecs::Entity instance);

	// Adds the default chat `LocalScript` under `ReplicatedFirst` as a
	// client-local instance, so it is never saved or sent. Answers the existing
	// one when it is already there, and null when the world has no
	// `ReplicatedFirst` yet or a client script in another language is present.
	engine::ecs::Entity InstallDefaultChat(engine::ecs::Store &store);

	// Removes the default chat script, as a replica switching to JavaScript does.
	void RemoveDefaultChat(engine::ecs::Store &store);
}
