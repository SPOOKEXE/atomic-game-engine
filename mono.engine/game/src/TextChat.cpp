#include <engine/core/Bytes.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/TextChat.hpp>

#include <string>

namespace engine::game {
	namespace {
		std::vector<std::byte> Finished(const core::ByteWriter &writer) {
			const std::span<const std::byte> bytes = writer.Bytes();
			return {bytes.begin(), bytes.end()};
		}

		// Raw text may be longer than a message before trimming, so the send
		// bound is the one `NormalizeTextChat` reads.
		constexpr size_t MAXIMUM_SEND_TEXT_BYTES = script::MAXIMUM_TEXT_CHAT_BYTES * 2;
	}

	std::vector<std::byte> EncodeTextChatSend(const script::TextChatSendRequest &request) {
		if (request.Channel.size() > script::MAXIMUM_TEXT_CHAT_CHANNEL_BYTES ||
			request.Text.size() > MAXIMUM_SEND_TEXT_BYTES)
			return {};
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::TextChatSend));
		writer.WriteString(request.Channel);
		writer.WriteString(request.Text);
		return Finished(writer);
	}

	bool DecodeTextChatSend(std::span<const std::byte> bytes, script::TextChatSendRequest &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::TextChatSend)) return false;
		const std::string_view channel = reader.ReadString();
		const std::string_view text = reader.ReadString();
		if (reader.Failed() || !reader.AtEnd() || channel.size() > script::MAXIMUM_TEXT_CHAT_CHANNEL_BYTES ||
			text.size() > MAXIMUM_SEND_TEXT_BYTES)
			return false;
		out = {std::string(channel), std::string(text)};
		return true;
	}

	std::vector<std::byte> EncodeTextChatMessage(const script::TextChatMessage &message) {
		if (message.Channel.size() > script::MAXIMUM_TEXT_CHAT_CHANNEL_BYTES ||
			message.SenderName.size() > script::MAXIMUM_TEXT_CHAT_SENDER_BYTES ||
			message.Text.size() > script::MAXIMUM_TEXT_CHAT_BYTES)
			return {};
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::TextChatMessage));
		writer.WriteUInt64(message.Id);
		writer.WriteString(message.Channel);
		writer.WriteInt64(message.SenderUserId);
		writer.WriteString(message.SenderName);
		writer.WriteString(message.Text);
		writer.WriteDouble(message.Timestamp);
		writer.WriteUInt8(static_cast<uint8_t>(message.Status));
		return Finished(writer);
	}

	bool DecodeTextChatMessage(std::span<const std::byte> bytes, script::TextChatMessage &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::TextChatMessage)) return false;
		script::TextChatMessage message;
		message.Id = reader.ReadUInt64();
		const std::string_view channel = reader.ReadString();
		message.SenderUserId = reader.ReadInt64();
		const std::string_view sender = reader.ReadString();
		const std::string_view text = reader.ReadString();
		message.Timestamp = reader.ReadDouble();
		const uint8_t status = reader.ReadUInt8();
		if (reader.Failed() || !reader.AtEnd() || channel.size() > script::MAXIMUM_TEXT_CHAT_CHANNEL_BYTES ||
			sender.size() > script::MAXIMUM_TEXT_CHAT_SENDER_BYTES ||
			text.size() > script::MAXIMUM_TEXT_CHAT_BYTES ||
			status > static_cast<uint8_t>(script::LAST_TEXT_CHAT_STATUS))
			return false;
		message.Channel = channel;
		message.SenderName = sender;
		message.Text = text;
		message.Status = static_cast<script::TextChatStatus>(status);
		out = std::move(message);
		return true;
	}
}
