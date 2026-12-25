#pragma once

// What `RemoteEvent.cpp`, `TextChatService.cpp` and `ShardRemotes.cpp` ask of each other.

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/script/TextChatService.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {
	// In RemoteEvent.cpp.

	// Queues what a player in another shard sent, as `AcceptRemoteEvent` does.
	bool AcceptShardRequest(ecs::Store &store, std::span<const std::byte> message, ecs::Entity sender);
	// Queues what another shard sends to a player.
	//
	// @param early Whether it comes from the shard they left, and so goes ahead of what waits here.
	//              `JoinEarlyPushes` puts it there.
	bool
	AcceptShardPush(ecs::Store &store, std::span<const std::byte> message, ecs::Entity player, bool early);
	// Puts what a player was not told in the shard they left ahead of what waits for them here.
	void JoinEarlyPushes(ecs::Store &store, ecs::Entity player);
	// Takes what is waiting for players who are in another shard, in order for each.
	//
	// @param stays Whether what waits for a player stays here for now.
	void TakeFarPushes(
		ecs::Store &store,
		const std::function<bool(ecs::Entity)> &stays,
		const std::function<void(ecs::Entity, std::vector<std::byte>)> &body
	);

	// In TextChatService.cpp.

	// Takes what the home shard decided, for these players of this shard.
	void AcceptShardChat(
		ecs::Store &store, TextChatMessage message, std::vector<ecs::Entity> recipients, bool logged
	);
	// Takes what is waiting for players who are in another shard by now, in order.
	void
	TakeFarChat(ecs::Store &store, const std::function<void(const TextChatMessage &, ecs::Entity)> &body);

	// In ShardChat.cpp. Nothing is read that is over the limits of text chat.

	struct ShardChatSend {
		std::string Channel;
		std::string Text;
	};
	std::vector<std::byte> EncodeShardChatSend(std::string_view channel, std::string_view text);
	std::optional<ShardChatSend> DecodeShardChatSend(std::span<const std::byte> bytes);

	struct ShardChatDelivery {
		TextChatMessage Message;
		std::vector<ecs::Entity> Recipients;
		bool Logged = false;
	};
	// Players one delivery names at most. More are told by another one.
	inline constexpr size_t SHARD_CHAT_RECIPIENTS = 256;
	std::vector<std::byte> EncodeShardChatDelivery(
		const TextChatMessage &message, std::span<const ecs::Entity> recipients, bool logged
	);
	std::optional<ShardChatDelivery> DecodeShardChatDelivery(std::span<const std::byte> bytes);

	// In ShardRemotes.cpp.

	// Asks the home shard to decide about a text a player of this shard said, or one of
	// its scripts when `player` is null.
	//
	// @return False in the home shard and in a world that is not split. They decide.
	bool
	AskHomeToChat(ecs::Store &store, ecs::Entity player, std::string_view channel, std::string_view text);
	// Tells the other shards what the home shard decided, and takes the players they have
	// out of `recipients`.
	//
	// @param logged Whether every shard keeps it, which none does with a refusal.
	void ShareTextChat(
		ecs::Store &store, const TextChatMessage &message, std::vector<ecs::Entity> &recipients, bool logged
	);
	// Lets the players of other shards into the channels everybody is in. Only the home
	// shard does anything here.
	void JoinFarPlayers(ecs::Store &store);

	// Asks the shard that has a player to send them for their next character.
	//
	// @return False for a player who is not in another shard.
	bool AskForCharacter(ecs::Store &store, ecs::Entity player);

	// Sends what a client of this shard said to the other shards.
	//
	// @return False in a world that is not split.
	bool PassRequestOn(ecs::Store &store, std::span<const std::byte> message, ecs::Entity sender);
	// Whether a player came from another shard that has not passed on all it had for them. Nothing
	// is sent to them until then, or it would come ahead of that.
	bool AwaitsLastShard(const ecs::Store &store, ecs::Entity player);
	// Whether a call nobody here listens to is certainly kept by the home shard.
	bool IsKeptElsewhere(const ecs::Store &store);
}
