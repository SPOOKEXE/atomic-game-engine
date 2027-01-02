#include "ShardCalls.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>

#include <cmath>
#include <utility>

namespace engine::script {
	std::vector<std::byte> EncodeShardChatSend(std::string_view channel, std::string_view text) {
		core::ByteWriter writer;
		writer.WriteString(channel);
		writer.WriteString(text);
		return writer.TakeBytes();
	}

	std::optional<ShardChatSend> DecodeShardChatSend(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		const std::string_view channel = reader.ReadString();
		const std::string_view text = reader.ReadString();
		// Text may be longer before it is trimmed.
		if (reader.Failed() || !reader.AtEnd() || channel.size() > MAXIMUM_TEXT_CHAT_CHANNEL_BYTES ||
			text.size() > MAXIMUM_TEXT_CHAT_BYTES * 2)
			return std::nullopt;
		return ShardChatSend{std::string(channel), std::string(text)};
	}

	std::vector<std::byte> EncodeShardChatDelivery(
		const TextChatMessage &message, std::span<const ecs::Entity> recipients, bool logged
	) {
		core::ByteWriter writer;
		writer.WriteUInt8(logged ? 1 : 0);
		writer.WriteUInt64(message.Id);
		writer.WriteString(message.Channel);
		writer.WriteInt64(message.SenderUserId);
		writer.WriteString(message.SenderName);
		writer.WriteString(message.Text);
		writer.WriteDouble(message.Timestamp);
		writer.WriteUInt8(static_cast<uint8_t>(message.Status));
		writer.WriteUInt32(static_cast<uint32_t>(recipients.size()));
		for (const ecs::Entity player : recipients)
			writer.WriteUInt64(player.Id);
		return writer.TakeBytes();
	}

	std::optional<ShardChatDelivery> DecodeShardChatDelivery(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		ShardChatDelivery out;
		const uint8_t logged = reader.ReadUInt8();
		out.Message.Id = reader.ReadUInt64();
		const std::string_view channel = reader.ReadString();
		out.Message.SenderUserId = reader.ReadInt64();
		const std::string_view sender = reader.ReadString();
		const std::string_view text = reader.ReadString();
		out.Message.Timestamp = reader.ReadDouble();
		const uint8_t status = reader.ReadUInt8();
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || logged > 1 || channel.size() > MAXIMUM_TEXT_CHAT_CHANNEL_BYTES ||
			sender.size() > MAXIMUM_TEXT_CHAT_SENDER_BYTES || text.size() > MAXIMUM_TEXT_CHAT_BYTES ||
			!std::isfinite(out.Message.Timestamp) || status > static_cast<uint8_t>(LAST_TEXT_CHAT_STATUS) ||
			count > SHARD_CHAT_RECIPIENTS || reader.Remaining() != count * sizeof(uint64_t))
			return std::nullopt;
		out.Message.Status = static_cast<TextChatStatus>(status);
		const bool accepted = out.Message.Status == TextChatStatus::Success;
		std::string normalized;
		// Only what was accepted has a number and is kept, and that text was checked.
		if (out.Message.Status == TextChatStatus::Sending || accepted != (out.Message.Id != 0) ||
			(logged != 0 && !accepted) ||
			(accepted &&
			 (NormalizeTextChat(text, normalized) != TextChatStatus::Success || normalized != text)))
			return std::nullopt;
		for (uint32_t at = 0; at < count; at++) {
			const ecs::Entity player{reader.ReadUInt64()};
			if (player == ecs::NULL_ENTITY || ecs::Store::IsPredicted(player)) return std::nullopt;
			out.Recipients.push_back(player);
		}
		out.Message.Channel = channel;
		out.Message.SenderName = sender;
		out.Message.Text = text;
		out.Logged = logged != 0;
		return out;
	}
}
