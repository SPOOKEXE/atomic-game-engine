#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Chat.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldShard.hpp>

#include <vector>

namespace engine::scene {

	ecs::ClassId ChatChannelClass() {
		static const ecs::ClassId channel = (ServiceClass(), ecs::Classes::Find(core::Name("ChatChannel")));
		return channel;
	}

	ecs::ClassId ChatMemberClass() {
		static const ecs::ClassId member = (ServiceClass(), ecs::Classes::Find(core::Name("ChatMember")));
		return member;
	}

	ecs::Entity ChatServiceOf(const ecs::Store &store) {
		return ServiceOf(store, ecs::Classes::Find(core::Name("ChatService")));
	}

	ecs::Entity FindChatChannel(const ecs::Store &store, std::string_view name) {
		const ecs::Entity service = ChatServiceOf(store);
		// A name is kept as long as the process and this one may be a client's text,
		// so one that names nothing yet is not made.
		if (service == ecs::NULL_ENTITY || name.empty() || !core::Name::Exists(name)) return ecs::NULL_ENTITY;
		const core::Name wanted(name);
		ecs::Entity found = ecs::NULL_ENTITY;
		store.EachChild(service, [&](ecs::Entity child) {
			if (found == ecs::NULL_ENTITY && store.Has<ChatChannel>(child) &&
				store.InstanceNameOf(child) == wanted)
				found = child;
		});
		return found;
	}

	ecs::Entity FindChatMember(const ecs::Store &store, ecs::Entity channel, ecs::Entity player) {
		if (channel == ecs::NULL_ENTITY || player == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
		ecs::Entity found = ecs::NULL_ENTITY;
		store.EachChild(channel, [&](ecs::Entity child) {
			const ChatMember *member = store.Get<ChatMember>(child);
			if (found == ecs::NULL_ENTITY && member != nullptr && member->Player == player) found = child;
		});
		return found;
	}

	ecs::Entity AddChatChannel(ecs::Store &store, std::string_view name, bool autoJoin, bool readOnly) {
		const ecs::Entity service = ChatServiceOf(store);
		if (service == ecs::NULL_ENTITY || name.empty() || FindChatChannel(store, name) != ecs::NULL_ENTITY)
			return ecs::NULL_ENTITY;
		const ecs::Entity channel = store.CreateInstance(ChatChannelClass(), name);
		if (channel == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
		store.Set(channel, ChatChannel{autoJoin, readOnly});
		store.SetParent(channel, service);
		return channel;
	}

	ecs::Entity AddChatMember(ecs::Store &store, ecs::Entity channel, ecs::Entity player) {
		if (!store.Alive(channel) || !store.Has<ChatChannel>(channel) || !store.Alive(player) ||
			!store.IsA(player, PlayerClass()))
			return ecs::NULL_ENTITY;
		if (const ecs::Entity existing = FindChatMember(store, channel, player); existing != ecs::NULL_ENTITY)
			return existing;
		const ecs::Entity member =
			store.CreateInstance(ChatMemberClass(), store.InstanceNameOf(player).Text());
		if (member == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
		ChatMember row;
		row.Player = player;
		store.Set(member, row);
		store.SetParent(member, channel);
		return member;
	}

	void JoinChatChannels(ecs::Store &store, ecs::Entity player) {
		if (store.AdoptOnly()) return;
		// The channels are outside cells, so the home shard makes the rows for everybody.
		if (const auto *shard = store.Resource<WorldShard>(); shard != nullptr && !shard->IsHome()) return;
		const ecs::Entity service = ChatServiceOf(store);
		if (service == ecs::NULL_ENTITY || !store.Alive(player) || !store.IsA(player, PlayerClass())) return;
		std::vector<ecs::Entity> channels;
		store.EachChild(service, [&](ecs::Entity child) {
			const ChatChannel *channel = store.Get<ChatChannel>(child);
			if (channel != nullptr && channel->AutoJoin) channels.push_back(child);
		});
		for (const ecs::Entity channel : channels)
			(void)AddChatMember(store, channel, player);
	}

	void InstallChatChannels(ecs::Store &store) {
		if (store.AdoptOnly()) return;
		if (FindChatChannel(store, CHAT_GENERAL) == ecs::NULL_ENTITY)
			(void)AddChatChannel(store, CHAT_GENERAL, true, false);
		if (FindChatChannel(store, CHAT_SYSTEM) == ecs::NULL_ENTITY)
			(void)AddChatChannel(store, CHAT_SYSTEM, true, true);
	}
}
