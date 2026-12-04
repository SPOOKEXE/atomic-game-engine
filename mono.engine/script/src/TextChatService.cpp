#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ServiceSurface.hpp>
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

		void SeedChannels(TextChatState &state) {
			if (!state.Channels.empty()) return;
			state.Channels.push_back({std::string(TEXT_CHAT_GENERAL), true, false, {}});
			state.Channels.push_back({std::string(TEXT_CHAT_SYSTEM), true, true, {}});
		}

		TextChatChannel *FindChannel(TextChatState &state, std::string_view name) {
			for (TextChatChannel &channel : state.Channels) {
				if (channel.Name == name) return &channel;
			}
			return nullptr;
		}

		bool IsBuiltIn(std::string_view name) {
			return name == TEXT_CHAT_GENERAL || name == TEXT_CHAT_SYSTEM;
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

		// `DisplayName`, or `Name` when it is empty, read when the message is
		// accepted so a rename applies from the next message on.
		std::string SenderNameOf(const ecs::Store &store, ecs::Entity player) {
			if (const auto *identity = store.Get<scene::PlayerIdentity>(player)) {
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

		bool IsMember(const ecs::Store &store, const TextChatChannel &channel, ecs::Entity player) {
			if (!IsPlayer(store, player)) return false;
			return channel.AllPlayers ||
				   std::ranges::find(channel.Members, player.Id) != channel.Members.end();
		}

		std::vector<ecs::Entity> RecipientsOf(const ecs::Store &store, const TextChatChannel &channel) {
			std::vector<ecs::Entity> out;
			const ecs::Entity players = scene::PlayersOf(store);
			if (players == ecs::NULL_ENTITY) return out;
			store.EachChild(players, [&](ecs::Entity child) {
				if (IsMember(store, channel, child)) out.push_back(child);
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
				return now - delivery.Message.Timestamp > TEXT_CHAT_DELIVERY_SECONDS;
			});
		}

		// Logs and queues one accepted message for everybody on its channel.
		TextChatStatus Deliver(
			ecs::Store &store, TextChatState &state, const TextChatChannel &channel, TextChatMessage message
		) {
			message.Id = state.NextId++;
			message.Timestamp = store.Time().Elapsed;
			message.Status = TextChatStatus::Success;
			if (state.Fanout) {
				ExpireOutgoing(state, message.Timestamp);
				state.Outgoing.push_back({message, RecipientsOf(store, channel)});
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
				if (IsPlayer(store, player)) state.Outgoing.push_back({std::move(message), {player}});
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

		std::string ChannelArgument(ScriptCall &call, size_t index) {
			if (call.Arguments() <= index || call.IsNil(index)) return std::string(TEXT_CHAT_GENERAL);
			std::string channel = call.AsBoundedString(index, MAXIMUM_TEXT_CHAT_CHANNEL_BYTES);
			if (channel.empty()) call.Raise("TextChatService: a channel name must not be empty");
			return channel;
		}

		// Text is read with room for whitespace the checks will trim; anything
		// longer is too long whatever it holds.
		std::string MessageArgument(ScriptCall &call, size_t index) {
			return call.AsBoundedString(index, MAXIMUM_TEXT_CHAT_BYTES * 2);
		}

		void RequireServer(ScriptCall &call, const char *method) {
			if (!call.Role().Server) {
				call.Raise(
					(std::string("TextChatService:") + method + " is only available on the server").c_str()
				);
			}
		}

		// `SendAsync(text, channel?): string`, the `TextChatStatus` name.
		//
		// A client queues the send and answers "Sending"; the result arrives as
		// a `MessageReceived` with the final status. A host that is both client
		// and server submits for its local player at once.
		void SendAsyncService(ScriptCall &call) {
			const std::string text = MessageArgument(call, 0);
			const std::string channel = ChannelArgument(call, 1);
			ecs::Store &store = call.World();
			const HostRole &role = call.Role();
			if (!role.Client) {
				call.Raise("TextChatService:SendAsync is for a client; a server uses DisplaySystemMessage");
			}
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

		// `DisplaySystemMessage(text, channel?): string`, server only.
		void DisplaySystemMessageService(ScriptCall &call) {
			RequireServer(call, "DisplaySystemMessage");
			const std::string text = MessageArgument(call, 0);
			const std::string channel = call.Arguments() > 1 && !call.IsNil(1)
											? ChannelArgument(call, 1)
											: std::string(TEXT_CHAT_SYSTEM);
			call.ReturnString(TextChatStatusName(PostSystemMessage(call.World(), channel, text)));
		}

		// `CreateChannel(name): boolean`, server only.
		void CreateChannelService(ScriptCall &call) {
			RequireServer(call, "CreateChannel");
			call.ReturnBoolean(CreateTextChatChannel(call.World(), ChannelArgument(call, 0)));
		}

		// `AddMember(channel, player): boolean`, server only.
		void AddMemberService(ScriptCall &call) {
			RequireServer(call, "AddMember");
			const std::string channel = ChannelArgument(call, 0);
			call.ReturnBoolean(AddTextChatMember(call.World(), channel, call.AsInstance(1)));
		}

		// `RemoveMember(channel, player): boolean`, server only.
		void RemoveMemberService(ScriptCall &call) {
			RequireServer(call, "RemoveMember");
			const std::string channel = ChannelArgument(call, 0);
			call.ReturnBoolean(RemoveTextChatMember(call.World(), channel, call.AsInstance(1)));
		}

		// `GetChannels(): { string }`
		void GetChannelsService(ScriptCall &call) {
			const std::vector<std::string> names = TextChatChannelNames(call.World());
			std::vector<std::string_view> views(names.begin(), names.end());
			call.ReturnStrings(views);
		}

		// `GetRecentMessages(): { message }`, oldest first, without `Sending`
		// entries.
		void GetRecentMessagesService(ScriptCall &call) {
			ScriptValue out(ValueTag::Array);
			for (const TextChatMessage &message : TextChatLogOf(call.World())) {
				if (message.Status != TextChatStatus::Sending)
					out.Items.push_back(TextChatMessagePayload(message));
			}
			call.ReturnValue(out);
		}

		constexpr std::array<ServiceMethod, 7> TEXT_CHAT_METHODS{{
			{"SendAsync", SendAsyncService},
			{"DisplaySystemMessage", DisplaySystemMessageService},
			{"CreateChannel", CreateChannelService},
			{"AddMember", AddMemberService},
			{"RemoveMember", RemoveMemberService},
			{"GetChannels", GetChannelsService},
			{"GetRecentMessages", GetRecentMessagesService},
		}};

		constexpr std::array<ServiceSignal, 2> TEXT_CHAT_SIGNALS{{
			{"MessageReceived", SignalKind::TextChatMessageReceived},
			{"SendingMessage", SignalKind::TextChatSendingMessage},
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
		TextChatState &state = *store.ResourceMutable<TextChatState>();
		SeedChannels(state);
		return state;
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

		std::string normalized;
		if (const TextChatStatus status = NormalizeTextChat(text, normalized);
			status != TextChatStatus::Success) {
			return Refuse(store, state, player, channel, text, status);
		}
		const TextChatChannel *found = FindChannel(state, channel);
		if (found == nullptr)
			return Refuse(store, state, player, channel, normalized, TextChatStatus::UnknownChannel);
		if (found->SystemOnly || !IsMember(store, *found, player)) {
			return Refuse(store, state, player, channel, normalized, TextChatStatus::NotMember);
		}
		const double now = store.Time().Elapsed;
		if (!WithinRate(state, player, now)) {
			return Refuse(store, state, player, channel, normalized, TextChatStatus::Throttled);
		}
		state.RecentSends[player.Id].push_back(now);

		TextChatMessage message;
		message.Channel = found->Name;
		message.SenderUserId = UserIdOf(store, player);
		message.SenderName = SenderNameOf(store, player);
		message.Text = std::move(normalized);
		return Deliver(store, state, *found, std::move(message));
	}

	TextChatStatus PostSystemMessage(ecs::Store &store, std::string_view channel, std::string_view text) {
		TextChatState &state = ReachTextChat(store);
		std::string normalized;
		if (const TextChatStatus status = NormalizeTextChat(text, normalized);
			status != TextChatStatus::Success) {
			return status;
		}
		const TextChatChannel *found = FindChannel(state, channel);
		if (found == nullptr) return TextChatStatus::UnknownChannel;

		TextChatMessage message;
		message.Channel = found->Name;
		message.SenderName = "System";
		message.Text = std::move(normalized);
		return Deliver(store, state, *found, std::move(message));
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

	std::vector<TextChatDelivery> TakeTextChatOutgoing(ecs::Store &store) {
		auto *state = store.ResourceMutable<TextChatState>();
		if (state == nullptr) return {};
		return std::exchange(state->Outgoing, {});
	}

	void DeliverTextChat(
		ecs::Store &store, ecs::Entity player, const std::function<bool(const TextChatMessage &)> &send
	) {
		auto *state = store.ResourceMutable<TextChatState>();
		if (state == nullptr) return;
		for (TextChatDelivery &delivery : state->Outgoing) {
			const auto found = std::ranges::find(delivery.Recipients, player);
			if (found == delivery.Recipients.end()) continue;
			if (!send(delivery.Message)) break;
			delivery.Recipients.erase(found);
		}
		std::erase_if(state->Outgoing, [](const TextChatDelivery &delivery) { return delivery.Recipients.empty(); });
	}

	void AcceptTextChatMessage(ecs::Store &store, TextChatMessage message) {
		TextChatState &state = ReachTextChat(store);
		if (message.Status == TextChatStatus::Success && FindChannel(state, message.Channel) == nullptr &&
			state.Channels.size() < MAXIMUM_TEXT_CHAT_CHANNELS) {
			state.Channels.push_back({message.Channel, false, false, {}});
		}
		Log(state, std::move(message));
	}

	bool CreateTextChatChannel(ecs::Store &store, std::string_view name) {
		TextChatState &state = ReachTextChat(store);
		if (name.empty() || name.size() > MAXIMUM_TEXT_CHAT_CHANNEL_BYTES ||
			FindChannel(state, name) != nullptr || state.Channels.size() >= MAXIMUM_TEXT_CHAT_CHANNELS)
			return false;
		state.Channels.push_back({std::string(name), false, false, {}});
		return true;
	}

	bool AddTextChatMember(ecs::Store &store, std::string_view channel, ecs::Entity player) {
		TextChatState &state = ReachTextChat(store);
		TextChatChannel *found = FindChannel(state, channel);
		if (found == nullptr || IsBuiltIn(channel) || !IsPlayer(store, player)) return false;
		if (std::ranges::find(found->Members, player.Id) != found->Members.end()) return false;
		found->Members.push_back(player.Id);
		return true;
	}

	bool RemoveTextChatMember(ecs::Store &store, std::string_view channel, ecs::Entity player) {
		TextChatState &state = ReachTextChat(store);
		TextChatChannel *found = FindChannel(state, channel);
		if (found == nullptr || IsBuiltIn(channel)) return false;
		return std::erase(found->Members, player.Id) > 0;
	}

	std::vector<std::string> TextChatChannelNames(const ecs::Store &store) {
		std::vector<std::string> out;
		const auto *state = store.Resource<TextChatState>();
		if (state == nullptr || state->Channels.empty()) {
			out.emplace_back(TEXT_CHAT_GENERAL);
			out.emplace_back(TEXT_CHAT_SYSTEM);
			return out;
		}
		for (const TextChatChannel &channel : state->Channels) {
			out.push_back(channel.Name);
		}
		return out;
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

	const ServiceSurface &TextChatServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "TextChatService";
			surface.Methods = TEXT_CHAT_METHODS;
			surface.Signals = TEXT_CHAT_SIGNALS;
			return surface;
		}();
		return SURFACE;
	}
}
