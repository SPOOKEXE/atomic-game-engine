#include "ShardCalls.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Chat.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/TextChatService.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace engine::script {
	namespace {
		// Chat belongs to live connections, so a restored world starts with none.
		void WriteTransientTextChat(core::ByteWriter &, const void *, size_t) {}

		void ReadTransientTextChat(core::ByteReader &, void *destination, size_t count) {
			auto *states = static_cast<TextChatState *>(destination);
			for (size_t index = 0; index < count; index++) {
				states[index] = {};
			}
		}

		bool IsPlayer(const ecs::Store &store, ecs::Entity player) {
			return player != ecs::NULL_ENTITY && store.Alive(player) &&
				   store.IsA(player, scene::PlayerClass());
		}

		// Appends to the log, dropping the oldest entries past the capacity.
		void Log(TextChatState &state, TextChatMessage message) {
			message.Sequence = state.NextSequence++;
			state.Log.push_back(std::move(message));
			if (state.Log.size() > TEXT_CHAT_LOG_CAPACITY) {
				state.Log.erase(state.Log.begin(), state.Log.end() - TEXT_CHAT_LOG_CAPACITY);
			}
		}

		// The longest prefix of `text` within `limit` bytes that does not end
		// inside a UTF-8 sequence.
		std::string Clipped(std::string_view text, size_t limit) {
			if (text.size() <= limit) return std::string(text);
			size_t end = limit;
			while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
				end--;
			return std::string(text.substr(0, end));
		}

		// `DisplayName`, or `Name` when it is empty or `byDisplayName` is
		// false, read when the message is accepted so a rename applies from the
		// next message on.
		std::string SenderNameOf(const ecs::Store &store, ecs::Entity player, bool byDisplayName = true) {
			if (const auto *identity = store.Get<scene::PlayerIdentity>(player); byDisplayName && identity) {
				if (identity->DisplayName.IsValid() && !identity->DisplayName.Text().empty()) {
					return Clipped(identity->DisplayName.Text(), MAXIMUM_TEXT_CHAT_SENDER_BYTES);
				}
			}
			return Clipped(store.InstanceNameOf(player).Text(), MAXIMUM_TEXT_CHAT_SENDER_BYTES);
		}

		int64_t UserIdOf(const ecs::Store &store, ecs::Entity player) {
			const auto *identity = store.Get<scene::PlayerIdentity>(player);
			return identity == nullptr ? 0 : identity->UserId;
		}

		// The players a channel's `ChatMember` rows admit, each once.
		std::vector<ecs::Entity> RecipientsOf(const ecs::Store &store, ecs::Entity channel) {
			std::vector<ecs::Entity> out;
			store.EachChild(channel, [&](ecs::Entity child) {
				const scene::ChatMember *member = store.Get<scene::ChatMember>(child);
				if (member != nullptr && IsPlayer(store, member->Player) &&
					std::ranges::find(out, member->Player) == out.end())
					out.push_back(member->Player);
			});
			return out;
		}

		// Whether `player` has room under the rate limit at `now`, forgetting
		// sends that have left the window.
		bool WithinRate(TextChatState &state, ecs::Entity player, double now) {
			std::vector<double> &sends = state.RecentSends[player.Id];
			std::erase_if(sends, [&](double at) { return now - at >= state.RateWindowSeconds; });
			return sends.size() < state.MessagesPerWindow;
		}

		// Forgets fan-out entries nobody collected in time.
		void ExpireOutgoing(TextChatState &state, double now) {
			std::erase_if(state.Outgoing, [&](const TextChatDelivery &delivery) {
				return now - delivery.QueuedAt > TEXT_CHAT_DELIVERY_SECONDS;
			});
		}

		// No message can carry a longer name, to a client or to another shard, so a channel with
		// one is nobody's.
		ecs::Entity ChannelNamed(const ecs::Store &store, std::string_view channel) {
			return channel.size() > MAXIMUM_TEXT_CHAT_CHANNEL_BYTES ? ecs::NULL_ENTITY
																	: scene::FindChatChannel(store, channel);
		}

		// Logs and queues one accepted message for everybody on its channel.
		TextChatStatus
		Deliver(ecs::Store &store, TextChatState &state, ecs::Entity channel, TextChatMessage message) {
			message.Id = state.NextId++;
			message.Timestamp = store.Time().Elapsed;
			message.Status = TextChatStatus::Success;
			if (state.Fanout) {
				ExpireOutgoing(state, message.Timestamp);
				JoinFarPlayers(store);
				std::vector<ecs::Entity> recipients = RecipientsOf(store, channel);
				ShareTextChat(store, message, recipients, true);
				state.Outgoing.push_back({message, std::move(recipients), message.Timestamp});
			}
			Log(state, std::move(message));
			return TextChatStatus::Success;
		}

		// A refusal reaches its sender and nobody else.
		TextChatStatus Refuse(
			ecs::Store &store,
			TextChatState &state,
			ecs::Entity player,
			std::string_view channel,
			std::string_view text,
			TextChatStatus status
		) {
			TextChatMessage message;
			message.Channel = Clipped(channel, MAXIMUM_TEXT_CHAT_CHANNEL_BYTES);
			message.Text = Clipped(text, MAXIMUM_TEXT_CHAT_BYTES);
			message.Timestamp = store.Time().Elapsed;
			message.Status = status;
			if (IsPlayer(store, player)) {
				message.SenderUserId = UserIdOf(store, player);
				message.SenderName = SenderNameOf(store, player);
			}
			if (state.Fanout) {
				ExpireOutgoing(state, message.Timestamp);
				if (!IsPlayer(store, player)) return status;
				std::vector<ecs::Entity> recipients{player};
				ShareTextChat(store, message, recipients, false);
				const double now = message.Timestamp;
				if (!recipients.empty())
					state.Outgoing.push_back({std::move(message), std::move(recipients), now});
			} else {
				Log(state, std::move(message));
			}
			return status;
		}

		// Records the local `Sending` entry `SendingMessage` fires for.
		void
		LogSending(ecs::Store &store, TextChatState &state, std::string_view channel, std::string_view text) {
			TextChatMessage sending;
			sending.Channel = std::string(channel);
			sending.Text = std::string(text);
			sending.Timestamp = store.Time().Elapsed;
			sending.Status = TextChatStatus::Sending;
			if (const auto *local = store.Resource<scene::LocalPlayer>();
				local != nullptr && IsPlayer(store, local->Instance)) {
				sending.SenderUserId = UserIdOf(store, local->Instance);
				sending.SenderName = SenderNameOf(store, local->Instance);
			}
			Log(state, std::move(sending));
		}

		// Length of the UTF-8 sequence starting at `lead`, or zero when it
		// cannot start one.
		size_t SequenceLength(unsigned char lead) {
			if (lead < 0x80) return 1;
			if (lead >= 0xC2 && lead <= 0xDF) return 2;
			if (lead >= 0xE0 && lead <= 0xEF) return 3;
			if (lead >= 0xF0 && lead <= 0xF4) return 4;
			return 0;
		}

		// Decodes one scalar at `index`, refusing overlong forms, surrogates
		// and values past U+10FFFF. Returns zero bytes on failure.
		size_t DecodeScalar(std::string_view text, size_t index, uint32_t &scalar) {
			const auto lead = static_cast<unsigned char>(text[index]);
			const size_t length = SequenceLength(lead);
			if (length == 0 || index + length > text.size()) return 0;
			if (length == 1) {
				scalar = lead;
				return 1;
			}
			scalar = lead & (0x7Fu >> length);
			for (size_t offset = 1; offset < length; offset++) {
				const auto next = static_cast<unsigned char>(text[index + offset]);
				if ((next & 0xC0) != 0x80) return 0;
				scalar = (scalar << 6) | (next & 0x3Fu);
			}
			constexpr std::array<uint32_t, 5> SMALLEST{0, 0, 0x80, 0x800, 0x10000};
			if (scalar < SMALLEST[length] || scalar > 0x10FFFF || (scalar >= 0xD800 && scalar <= 0xDFFF))
				return 0;
			return length;
		}

		ScriptValue Text(std::string_view text) {
			ScriptValue out(ValueTag::String);
			out.Text = std::string(text);
			return out;
		}

		ScriptValue Number(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}

		// Text is read with room for whitespace the checks will trim; anything
		// longer is too long whatever it holds.
		std::string MessageArgument(ScriptCall &call, size_t index) {
			return call.AsBoundedString(index, MAXIMUM_TEXT_CHAT_BYTES * 2);
		}

		// The channel a method was called on, or a raise naming the method.
		std::string ChannelSubject(ScriptCall &call, const char *method) {
			const ecs::Store &store = call.World();
			const ecs::Entity subject = call.Subject();
			if (subject == ecs::NULL_ENTITY || !store.Has<scene::ChatChannel>(subject))
				call.Raise((std::string(method) + " is a ChatChannel method").c_str());
			return std::string(store.InstanceNameOf(subject).Text());
		}

		// `channel:SendAsync(text): string`, the `TextChatStatus` name.
		//
		// A client queues the send and answers "Sending"; the result arrives as
		// a `MessageReceived` with the final status. A host that is both client
		// and server submits for its local player at once.
		void SendAsyncMethod(ScriptCall &call) {
			const std::string channel = ChannelSubject(call, "SendAsync");
			const std::string text = MessageArgument(call, 0);
			ecs::Store &store = call.World();
			const HostRole &role = call.Role();
			if (!role.Client) call.Raise("SendAsync is for a client; a server uses DisplaySystemMessage");
			if (!role.Server) {
				call.ReturnString(TextChatStatusName(QueueTextChat(store, channel, text)));
				return;
			}
			const auto *local = store.Resource<scene::LocalPlayer>();
			const ecs::Entity player = local == nullptr ? ecs::NULL_ENTITY : local->Instance;
			std::string normalized;
			if (NormalizeTextChat(text, normalized) == TextChatStatus::Success) {
				LogSending(store, ReachTextChat(store), channel, normalized);
			}
			call.ReturnString(TextChatStatusName(SubmitTextChat(store, player, channel, text)));
		}

		// `channel:DisplaySystemMessage(text): string`. A server's reaches every
		// member of the channel; a client's is shown to that client alone.
		void DisplaySystemMessageMethod(ScriptCall &call) {
			const std::string channel = ChannelSubject(call, "DisplaySystemMessage");
			const std::string text = MessageArgument(call, 0);
			ecs::Store &store = call.World();
			call.ReturnString(TextChatStatusName(
				call.Role().Server ? PostSystemMessage(store, channel, text)
								   : ShowSystemMessage(store, channel, text)
			));
		}

		// `ChatService:GetRecentMessages(): { message }`, oldest first, without
		// `Sending` entries.
		void GetRecentMessagesMethod(ScriptCall &call) {
			const ecs::Entity subject = call.Subject();
			if (subject == ecs::NULL_ENTITY || subject != scene::ChatServiceOf(call.World()))
				call.Raise("GetRecentMessages is a ChatService method");
			ScriptValue out(ValueTag::Array);
			for (const TextChatMessage &message : TextChatLogOf(call.World())) {
				if (message.Status != TextChatStatus::Sending)
					out.Items.push_back(TextChatMessagePayload(message));
			}
			call.ReturnValue(out);
		}

		constexpr std::array<InstanceMethod, 3> CHAT_METHODS{{
			{"SendAsync", SendAsyncMethod},
			{"DisplaySystemMessage", DisplaySystemMessageMethod},
			{"GetRecentMessages", GetRecentMessagesMethod},
		}};
	}

	void RegisterTextChatComponents() {
		ecs::Components::Register<TextChatState>(
			"script.TextChatState", WriteTransientTextChat, ReadTransientTextChat
		);
	}

	TextChatState &ReachTextChat(ecs::Store &store) {
		if (!store.HasResource<TextChatState>()) {
			store.SetResource(TextChatState{});
		}
		return *store.ResourceMutable<TextChatState>();
	}

	std::string_view TextChatStatusName(TextChatStatus status) {
		switch (status) {
		case TextChatStatus::Success:
			return "Success";
		case TextChatStatus::Sending:
			return "Sending";
		case TextChatStatus::Empty:
			return "Empty";
		case TextChatStatus::TooLong:
			return "TooLong";
		case TextChatStatus::InvalidText:
			return "InvalidText";
		case TextChatStatus::Throttled:
			return "Throttled";
		case TextChatStatus::UnknownChannel:
			return "UnknownChannel";
		case TextChatStatus::NotMember:
			return "NotMember";
		case TextChatStatus::NoSender:
			return "NoSender";
		case TextChatStatus::Muted:
			return "Muted";
		}
		return "InvalidText";
	}

	TextChatStatus NormalizeTextChat(std::string_view text, std::string &normalized) {
		if (text.size() > MAXIMUM_TEXT_CHAT_BYTES * 2) return TextChatStatus::TooLong;
		std::string out;
		out.reserve(text.size());
		size_t index = 0;
		while (index < text.size()) {
			uint32_t scalar = 0;
			const size_t length = DecodeScalar(text, index, scalar);
			if (length == 0) return TextChatStatus::InvalidText;
			const bool lineBreak = scalar == '\n' || scalar == '\r' || scalar == '\t';
			const bool control = scalar < 0x20 || scalar == 0x7F || (scalar >= 0x80 && scalar < 0xA0);
			if (lineBreak) {
				out.push_back(' ');
			} else if (control) {
				return TextChatStatus::InvalidText;
			} else {
				out.append(text.substr(index, length));
			}
			index += length;
		}

		const size_t first = out.find_first_not_of(' ');
		if (first == std::string::npos) return TextChatStatus::Empty;
		out = out.substr(first, out.find_last_not_of(' ') - first + 1);

		size_t scalars = 0;
		for (const char byte : out) {
			scalars += (static_cast<unsigned char>(byte) & 0xC0) != 0x80 ? 1 : 0;
		}
		if (scalars > MAXIMUM_TEXT_CHAT_SCALARS || out.size() > MAXIMUM_TEXT_CHAT_BYTES)
			return TextChatStatus::TooLong;
		normalized = std::move(out);
		return TextChatStatus::Success;
	}

	TextChatStatus
	SubmitTextChat(ecs::Store &store, ecs::Entity player, std::string_view channel, std::string_view text) {
		TextChatState &state = ReachTextChat(store);
		if (!IsPlayer(store, player))
			return Refuse(store, state, player, channel, text, TextChatStatus::NoSender);
		if (channel.size() > MAXIMUM_TEXT_CHAT_CHANNEL_BYTES)
			return Refuse(store, state, player, channel, text, TextChatStatus::UnknownChannel);
		if (text.size() <= MAXIMUM_TEXT_CHAT_BYTES * 2 && AskHomeToChat(store, player, channel, text))
			return TextChatStatus::Sending;

		std::string normalized;
		if (const TextChatStatus status = NormalizeTextChat(text, normalized);
			status != TextChatStatus::Success) {
			return Refuse(store, state, player, channel, text, status);
		}
		const ecs::Entity found = scene::FindChatChannel(store, channel);
		if (found == ecs::NULL_ENTITY)
			return Refuse(store, state, player, channel, normalized, TextChatStatus::UnknownChannel);
		// An `AutoJoin` channel made after this player arrived admits them now.
		scene::JoinChatChannels(store, player);
		const scene::ChatMember *member =
			store.Get<scene::ChatMember>(scene::FindChatMember(store, found, player));
		if (store.Get<scene::ChatChannel>(found)->ReadOnly || member == nullptr || !member->CanSend) {
			return Refuse(store, state, player, channel, normalized, TextChatStatus::NotMember);
		}
		if (member->Muted) return Refuse(store, state, player, channel, normalized, TextChatStatus::Muted);
		const double now = store.Time().Elapsed;
		if (!WithinRate(state, player, now)) {
			return Refuse(store, state, player, channel, normalized, TextChatStatus::Throttled);
		}
		state.RecentSends[player.Id].push_back(now);

		TextChatMessage message;
		message.Channel = std::string(channel);
		message.SenderUserId = UserIdOf(store, player);
		message.SenderName = SenderNameOf(store, player, member->UseDisplayName);
		message.Text = std::move(normalized);
		return Deliver(store, state, found, std::move(message));
	}

	TextChatStatus PostSystemMessage(ecs::Store &store, std::string_view channel, std::string_view text) {
		TextChatState &state = ReachTextChat(store);
		std::string normalized;
		if (const TextChatStatus status = NormalizeTextChat(text, normalized);
			status != TextChatStatus::Success) {
			return status;
		}
		const ecs::Entity found = ChannelNamed(store, channel);
		if (found == ecs::NULL_ENTITY) return TextChatStatus::UnknownChannel;
		if (AskHomeToChat(store, ecs::NULL_ENTITY, channel, normalized)) return TextChatStatus::Success;

		TextChatMessage message;
		message.Channel = std::string(channel);
		message.SenderName = "System";
		message.Text = std::move(normalized);
		return Deliver(store, state, found, std::move(message));
	}

	TextChatStatus ShowSystemMessage(ecs::Store &store, std::string_view channel, std::string_view text) {
		TextChatMessage message;
		const TextChatStatus status = NormalizeTextChat(text, message.Text);
		if (status != TextChatStatus::Success) return status;
		if (ChannelNamed(store, channel) == ecs::NULL_ENTITY) return TextChatStatus::UnknownChannel;
		message.Channel = std::string(channel);
		message.SenderName = "System";
		message.Timestamp = store.Time().Elapsed;
		Log(ReachTextChat(store), std::move(message));
		return TextChatStatus::Success;
	}

	TextChatStatus QueueTextChat(ecs::Store &store, std::string_view channel, std::string_view text) {
		TextChatState &state = ReachTextChat(store);
		std::string normalized;
		if (const TextChatStatus status = NormalizeTextChat(text, normalized);
			status != TextChatStatus::Success) {
			return status;
		}
		if (channel.empty() || channel.size() > MAXIMUM_TEXT_CHAT_CHANNEL_BYTES)
			return TextChatStatus::UnknownChannel;
		if (state.Outbox.size() >= MAXIMUM_TEXT_CHAT_OUTBOX) return TextChatStatus::Throttled;

		LogSending(store, state, channel, normalized);
		state.Outbox.push_back({std::string(channel), std::move(normalized)});
		return TextChatStatus::Sending;
	}

	std::vector<TextChatSendRequest> TakeTextChatOutbox(ecs::Store &store) {
		auto *state = store.ResourceMutable<TextChatState>();
		if (state == nullptr) return {};
		return std::exchange(state->Outbox, {});
	}

	void DeliverTextChat(
		ecs::Store &store, ecs::Entity player, const std::function<bool(const TextChatMessage &)> &send
	) {
		// Run per connected player every tick, which is also when an
		// `AutoJoin` channel made after they arrived admits them.
		scene::JoinChatChannels(store, player);
		auto *state = store.ResourceMutable<TextChatState>();
		if (state == nullptr || AwaitsLastShard(store, player)) return;
		for (TextChatDelivery &delivery : state->Outgoing) {
			const auto found = std::ranges::find(delivery.Recipients, player);
			if (found == delivery.Recipients.end()) continue;
			if (!send(delivery.Message)) break;
			delivery.Recipients.erase(found);
		}
		std::erase_if(state->Outgoing, [](const TextChatDelivery &delivery) {
			return delivery.Recipients.empty();
		});
	}

	void AcceptShardChat(
		ecs::Store &store, TextChatMessage message, std::vector<ecs::Entity> recipients, bool logged
	) {
		TextChatState &state = ReachTextChat(store);
		const double now = store.Time().Elapsed;
		ExpireOutgoing(state, now);
		if (logged) Log(state, message);
		if (recipients.empty()) return;
		// One that followed its player here may come after a newer one.
		auto at = state.Outgoing.end();
		if (message.Id != 0)
			at = std::ranges::find_if(state.Outgoing, [&](const TextChatDelivery &waiting) {
				return waiting.Message.Id > message.Id;
			});
		state.Outgoing.insert(at, {std::move(message), std::move(recipients), now});
	}

	void
	TakeFarChat(ecs::Store &store, const std::function<void(const TextChatMessage &, ecs::Entity)> &body) {
		const auto isFar = [&](ecs::Entity player) { return scene::IsGhost(store, player); };
		const auto *held = store.Resource<TextChatState>();
		if (held == nullptr || std::ranges::none_of(held->Outgoing, [&](const TextChatDelivery &delivery) {
				return std::ranges::any_of(delivery.Recipients, isFar);
			}))
			return;
		auto &outgoing = store.ResourceMutable<TextChatState>()->Outgoing;
		for (TextChatDelivery &delivery : outgoing)
			std::erase_if(delivery.Recipients, [&](ecs::Entity player) {
				if (!isFar(player)) return false;
				body(delivery.Message, player);
				return true;
			});
		std::erase_if(outgoing, [](const TextChatDelivery &delivery) { return delivery.Recipients.empty(); });
	}

	void AcceptTextChatMessage(ecs::Store &store, TextChatMessage message) {
		Log(ReachTextChat(store), std::move(message));
	}

	std::span<const TextChatMessage> TextChatLogOf(const ecs::Store &store) {
		const auto *state = store.Resource<TextChatState>();
		return state == nullptr ? std::span<const TextChatMessage>{} : std::span(state->Log);
	}

	uint64_t FirstTextChatRecord(const ecs::Store &store) {
		const auto *state = store.Resource<TextChatState>();
		return state == nullptr ? 1 : state->NextSequence;
	}

	std::vector<TextChatMessage> TakeTextChatRecords(const ecs::Store &store, uint64_t &cursor) {
		std::vector<TextChatMessage> out;
		const auto *state = store.Resource<TextChatState>();
		if (state == nullptr) return out;
		for (const TextChatMessage &message : state->Log) {
			if (message.Sequence >= cursor) out.push_back(message);
		}
		cursor = state->NextSequence;
		return out;
	}

	ScriptValue TextChatMessagePayload(const TextChatMessage &message) {
		ScriptValue result(ValueTag::Map);
		result.Entries = {
			{"MessageId", Text(message.Id == 0 ? std::string() : std::to_string(message.Id))},
			{"Channel", Text(message.Channel)},
			{"Text", Text(message.Text)},
			{"Status", Text(TextChatStatusName(message.Status))},
			{"Timestamp", Number(message.Timestamp)},
			{"SenderUserId", Number(static_cast<double>(message.SenderUserId))},
			{"SenderName", Text(message.SenderName)},
		};
		return result;
	}

	std::span<const InstanceMethod> ChatInstanceMethods() {
		return CHAT_METHODS;
	}
}
