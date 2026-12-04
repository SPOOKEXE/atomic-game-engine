#pragma once

// `TextChatService`: player text chat channels, the authority's send checks,
// and the message log that both script languages and a client's chat window
// read.
//
// One send travels like this. A client script calls `SendAsync`, which checks
// the text, records a `Sending` entry and queues a `TextChatSendRequest` in
// `TextChatState::Outbox`. The client host carries it over the user lane
// (`game/TextChat.hpp`) and the server calls `SubmitTextChat` with the player
// that client owns. The server checks the text again, the channel, membership
// and the rate, then names the sender from `PlayerIdentity::DisplayName` (or
// `Name` when that is empty). An accepted message lands in the server's log
// and, when the host fans out, in `TextChatState::Outgoing` addressed to every
// member; a refusal goes back to the sender alone. A client host hands each
// delivered message to `AcceptTextChatMessage`.
//
// What it deliberately is not: hosted moderation, mute, block, report and
// direct conversations from phase 6 of `docs/system-plans/session-and-social.md`.
// A refusal never reaches anyone but its sender, and raw text is never
// forwarded before the authority accepts it.
//
// @tier L9 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/script/Codec.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::script {
	struct ServiceSurface;

	// What happened to one send. The spelling scripts see is `TextChatStatusName`.
	// Stored on the wire as a byte, so add members at the end.
	enum class TextChatStatus : uint8_t {
		// Accepted by the authority and delivered to the channel.
		Success,
		// Queued locally and not yet answered. Only the sender ever sees it.
		Sending,
		// Nothing but whitespace.
		Empty,
		// Over `MAXIMUM_TEXT_CHAT_SCALARS` or `MAXIMUM_TEXT_CHAT_BYTES`.
		TooLong,
		// Not UTF-8, or holds a control character other than a line break or tab.
		InvalidText,
		// Over the sender's rate limit.
		Throttled,
		// The channel does not exist on the authority.
		UnknownChannel,
		// The sender is not a member, or the channel is for system output only.
		NotMember,
		// No player could be named as the sender.
		NoSender,
	};

	// The last status member, for range checks on decoded bytes.
	inline constexpr TextChatStatus LAST_TEXT_CHAT_STATUS = TextChatStatus::NoSender;

	// The channel every player is in and may write to.
	inline constexpr std::string_view TEXT_CHAT_GENERAL = "General";
	// The channel every player hears and only the server writes.
	inline constexpr std::string_view TEXT_CHAT_SYSTEM = "System";

	// Most Unicode scalars one message may hold after trimming.
	inline constexpr size_t MAXIMUM_TEXT_CHAT_SCALARS = 200;
	// Most UTF-8 bytes one message may hold, so a short run of wide scalars
	// cannot cost four times the scalar cap on the wire.
	inline constexpr size_t MAXIMUM_TEXT_CHAT_BYTES = 800;
	// Most bytes in a channel name.
	inline constexpr size_t MAXIMUM_TEXT_CHAT_CHANNEL_BYTES = 64;
	// Most bytes in a sender name carried on the wire.
	inline constexpr size_t MAXIMUM_TEXT_CHAT_SENDER_BYTES = 128;
	// Messages one world keeps for late readers such as a chat window opened
	// after they arrived. Older entries fall off the front.
	inline constexpr size_t TEXT_CHAT_LOG_CAPACITY = 100;
	// Sends a client may have queued for its host at once.
	inline constexpr size_t MAXIMUM_TEXT_CHAT_OUTBOX = 16;
	// Channels one authority may hold, General and System included.
	inline constexpr size_t MAXIMUM_TEXT_CHAT_CHANNELS = 32;
	// World seconds an undelivered fan-out entry is kept. A recipient with no
	// connection to send through, such as a player a script added, would
	// otherwise hold it for ever.
	inline constexpr double TEXT_CHAT_DELIVERY_SECONDS = 10.0;

	// One chat message as a log entry and as it crosses the wire.
	struct TextChatMessage {
		// Local log order, assigned by the world that logged it. Never sent.
		uint64_t Sequence = 0;
		// Authority-assigned message number. Zero for a local `Sending` entry
		// and for a refusal.
		uint64_t Id = 0;
		// Channel name.
		std::string Channel;
		// `PlayerIdentity::UserId` of the sender; zero for system output.
		int64_t SenderUserId = 0;
		// Display name at the moment the authority accepted it.
		std::string SenderName;
		// Normalized text.
		std::string Text;
		// Authority `WorldTime::Elapsed` seconds when it was accepted.
		double Timestamp = 0.0;
		// Outcome. Anything but `Success` reaches the sender only.
		TextChatStatus Status = TextChatStatus::Success;
	};

	// One named channel on the authority.
	struct TextChatChannel {
		std::string Name;
		// Every player is a member, which General and System are.
		bool AllPlayers = false;
		// Only server code may write. Players still receive it.
		bool SystemOnly = false;
		// Member `Player` entity ids when `AllPlayers` is false.
		std::vector<uint64_t> Members;
	};

	// One message the host must send, and to which players.
	struct TextChatDelivery {
		TextChatMessage Message;
		std::vector<ecs::Entity> Recipients;
	};

	// One client send waiting for its host's transport.
	struct TextChatSendRequest {
		std::string Channel;
		std::string Text;
	};

	// The world's chat state. Transient: a restored snapshot starts empty, for
	// the reason a teleport outbox does - it belongs to live connections.
	struct TextChatState {
		// Authority channels. Seeded with General and System on first reach.
		std::vector<TextChatChannel> Channels;
		// Recent messages, oldest first, at most `TEXT_CHAT_LOG_CAPACITY`.
		std::vector<TextChatMessage> Log;
		// Sequence the next logged entry takes.
		uint64_t NextSequence = 1;
		// Id the next accepted message takes.
		uint64_t NextId = 1;
		// Accepted send times per sender `Player` entity id, for the rate limit.
		// Keyed by entity rather than `UserId` because local players share 0.
		std::unordered_map<uint64_t, std::vector<double>> RecentSends;
		// Set by a host that sends to remote clients. Without it nothing is
		// queued for fan-out and a refusal is logged locally instead.
		bool Fanout = false;
		// Server to client deliveries, drained by the host.
		std::vector<TextChatDelivery> Outgoing;
		// Client to server sends, drained by the client host.
		std::vector<TextChatSendRequest> Outbox;
		// Rate limit: at most this many accepted sends per `RateWindowSeconds`.
		uint32_t MessagesPerWindow = 5;
		double RateWindowSeconds = 10.0;
	};

	// Registers `TextChatState` before the component table is sealed.
	void RegisterTextChatComponents();

	// The world's chat state, installed with General and System when absent.
	TextChatState &ReachTextChat(ecs::Store &store);

	// The stable script-visible spelling of a status, such as "Throttled".
	std::string_view TextChatStatusName(TextChatStatus status);

	// Checks and normalizes message text: rejects invalid UTF-8 and control
	// characters, turns line breaks and tabs into spaces, trims the ends and
	// applies the length caps. `normalized` is written only on `Success`.
	TextChatStatus NormalizeTextChat(std::string_view text, std::string &normalized);

	// The authority's send path for one player's message. On `Success` the
	// message is logged and, with fan-out, queued for every member. A refusal
	// is queued for the sender alone with fan-out, or logged locally without.
	TextChatStatus
	SubmitTextChat(ecs::Store &store, ecs::Entity player, std::string_view channel, std::string_view text);

	// Server output on a channel, sender "System" and user id zero. Bypasses
	// membership and the rate limit, never the text checks.
	TextChatStatus PostSystemMessage(ecs::Store &store, std::string_view channel, std::string_view text);

	// A client's send: checks the text, logs a `Sending` entry and queues the
	// request for the host. The authority checks it again.
	TextChatStatus QueueTextChat(ecs::Store &store, std::string_view channel, std::string_view text);

	// Moves out the queued client sends.
	std::vector<TextChatSendRequest> TakeTextChatOutbox(ecs::Store &store);

	// Moves out the queued authority deliveries.
	std::vector<TextChatDelivery> TakeTextChatOutgoing(ecs::Store &store);

	// Hands each queued delivery addressed to `player` to `send`, oldest first.
	// A delivery `send` accepts stops naming the player and is dropped once it
	// names nobody; the first refusal stops the walk so order is kept for the
	// next try. This is how a host with several connections fans out.
	void DeliverTextChat(
		ecs::Store &store, ecs::Entity player, const std::function<bool(const TextChatMessage &)> &send
	);

	// Logs one message the authority delivered to this client.
	void AcceptTextChatMessage(ecs::Store &store, TextChatMessage message);

	// Server channel management. Names are bounded and unique; General and
	// System cannot be removed or have their membership changed.
	bool CreateTextChatChannel(ecs::Store &store, std::string_view name);
	bool AddTextChatMember(ecs::Store &store, std::string_view channel, ecs::Entity player);
	bool RemoveTextChatMember(ecs::Store &store, std::string_view channel, ecs::Entity player);

	// Channel names this world knows: the authority's list, or on a client the
	// two built-in channels plus any a delivered message named.
	std::vector<std::string> TextChatChannelNames(const ecs::Store &store);

	// The recent log, oldest first. Empty when the world has no chat state.
	std::span<const TextChatMessage> TextChatLogOf(const ecs::Store &store);

	// The sequence the next logged entry will take, so a runtime made now hears
	// only messages after it.
	[[nodiscard]] uint64_t FirstTextChatRecord(const ecs::Store &store);

	// Entries logged at or after `cursor`, oldest first, and moves `cursor`
	// past them.
	[[nodiscard]] std::vector<TextChatMessage> TakeTextChatRecords(const ecs::Store &store, uint64_t &cursor);

	// The table a handler receives: `{ MessageId, Channel, Text, Status,
	// Timestamp, SenderUserId, SenderName }`.
	[[nodiscard]] ScriptValue TextChatMessagePayload(const TextChatMessage &message);

	// The service both VMs install.
	const ServiceSurface &TextChatServiceSurface();
}
