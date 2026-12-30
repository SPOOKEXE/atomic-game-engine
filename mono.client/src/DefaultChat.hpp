#pragma once

// The engine's default chat window, shipped as a Luau `LocalScript` rather
// than drawn by the host: it builds a `ScreenGui` of frames, labels and a
// `TextBox` in the local player's `PlayerGui`, so chat uses the same fonts and
// text path as any game interface. "/" or a click focuses the entry, Enter
// sends to the selected channel, Escape lets go of it, and neither works while
// `GuiService.MenuIsOpen`. The log wraps long lines, keeps the last hundred
// and scrolls. It draws under the game's own
// screens, so a full-screen menu covers it. The window starts hidden. A player
// shows and hides it with the `Toggle` button in the top left corner or the default
// `PlayerModule`'s `ToggleChat` action, Tab, which both flip `Window.Visible`; "/"
// shows it too. A red dot on the button says that a message came while the window was
// hidden. A game takes the window and its button away with
// `PlayerGui.Chat.Enabled`.
// Channel tabs come from the replicated `ChatService` tree. The client and
// Studio Play install the same script, in Luau or in JavaScript to match the
// world, because one world runs one language.
// @tier L13 · client

#include <engine/ecs/Entity.hpp>
#include <engine/script/Language.hpp>

#include <optional>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace client {

	// The installed script's instance name, under `ReplicatedFirst`.
	inline constexpr std::string_view DEFAULT_CHAT_NAME = "DefaultChat";

	// The window's program in `language`.
	std::string_view DefaultChatSource(engine::script::Language language);

	// The language the window should be in: JavaScript when a client script
	// other than the window is JavaScript, Luau otherwise.
	engine::script::Language DefaultChatLanguage(engine::ecs::Store &store);

	// Whether `instance` is the script `InstallDefaultChat` made.
	bool IsDefaultChat(const engine::ecs::Store &store, engine::ecs::Entity instance);

	// Adds the default chat `LocalScript` in `language` under `ReplicatedFirst`
	// as a client-local instance, so it is never saved or sent. Replaces one in
	// the other language and answers the existing one when it already matches.
	// Null when the world has no `ReplicatedFirst` yet.
	engine::ecs::Entity InstallDefaultChat(engine::ecs::Store &store, engine::script::Language language);

	// Removes the default chat script, or only one not in `keep`.
	void RemoveDefaultChat(engine::ecs::Store &store, std::optional<engine::script::Language> keep = {});
}
