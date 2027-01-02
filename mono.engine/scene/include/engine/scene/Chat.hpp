#pragma once

// The instance tree player text chat reads: `ChatService` holds one
// `ChatChannel` per channel and each channel holds one `ChatMember` per player
// in it. The authority checks a send against these rows and fans a message
// out to the channel's members; a client sees the same rows replicated, so a
// chat window lists its channels from the tree. The message path itself is
// `script/TextChatService.hpp`.
//
// @tier L8 · shared

#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The channel every player joins and may write to.
	inline constexpr std::string_view CHAT_GENERAL = "General";
	// The channel every player joins and only the server writes.
	inline constexpr std::string_view CHAT_SYSTEM = "System";

	// What a `ChatChannel` instance is. Its instance name is the channel name.
	struct ChatChannel {
		// Every player gets a member here when they join, and a player already
		// present gets one the next time the authority looks.
		bool AutoJoin = false;
		// Only server code may post; members still receive.
		bool ReadOnly = false;
	};

	// What a `ChatMember` instance is: one player in its parent channel.
	struct ChatMember {
		// The `Player` this row admits.
		ecs::Entity Player;
		// May send to the channel. Receiving needs only membership.
		bool CanSend = true;
		// Sends are refused as muted until cleared. Still receives.
		bool Muted = false;
		// Names the sender by `Player.DisplayName` (its `Name` when empty);
		// false names them by `Name`.
		bool UseDisplayName = true;
		// Explicit padding, so a save and a delta carry no unwritten bytes.
		uint8_t Reserved[sizeof(ecs::Entity) - 3] = {};
	};

	ecs::ClassId ChatChannelClass();
	ecs::ClassId ChatMemberClass();

	// The world's `ChatService`, or null before `InstallServices`.
	ecs::Entity ChatServiceOf(const ecs::Store &store);

	// The channel named `name` under `ChatService`, or null.
	ecs::Entity FindChatChannel(const ecs::Store &store, std::string_view name);

	// `player`'s member row in `channel`, or null.
	ecs::Entity FindChatMember(const ecs::Store &store, ecs::Entity channel, ecs::Entity player);

	// Creates a channel under `ChatService`. Null when the name is empty or
	// taken, or the world has no `ChatService`.
	ecs::Entity
	AddChatChannel(ecs::Store &store, std::string_view name, bool autoJoin = false, bool readOnly = false);

	// Adds `player` to `channel`, or answers the row it already has. Null when
	// either is not what it should be.
	ecs::Entity AddChatMember(ecs::Store &store, ecs::Entity channel, ecs::Entity player);

	// Gives `player` a member in every `AutoJoin` channel it is not in yet.
	// Does nothing in a replica, where the authority makes the rows, or in a shard
	// that is not the home shard, which makes them for all.
	void JoinChatChannels(ecs::Store &store, ecs::Entity player);

	// Creates General and System when `ChatService` has neither, as
	// `InstallServices` does on an authority.
	void InstallChatChannels(ecs::Store &store);
}
