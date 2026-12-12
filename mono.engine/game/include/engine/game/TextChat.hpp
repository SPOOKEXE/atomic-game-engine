#pragma once

// The two user-lane messages `ChatService` chat travels on: a client's send up
// to its host, and one chat message down to a client.
//
// Beside `Play.hpp` and tagged from its `PlayMessage` list, for that file's
// reason: a client and a server both link this module, so one definition of
// the wire format serves both. The meaning of a message is
// `script/TextChatService.hpp`; this file only frames it, and refuses anything
// past that header's bounds so a host never handles an oversized payload.
//
// @tier L10 · shared

#include <engine/script/TextChatService.hpp>

#include <cstddef>
#include <span>
#include <vector>

namespace engine::game {

	// Frames one client send. Empty when the request is past the bounds.
	std::vector<std::byte> EncodeTextChatSend(const script::TextChatSendRequest &request);

	// Decodes one client send. `out` is untouched on refusal.
	bool DecodeTextChatSend(std::span<const std::byte> bytes, script::TextChatSendRequest &out);

	// Frames one message for a client. `Sequence` stays local and is not sent.
	std::vector<std::byte> EncodeTextChatMessage(const script::TextChatMessage &message);

	// Decodes one message. `out` is untouched on refusal.
	bool DecodeTextChatMessage(std::span<const std::byte> bytes, script::TextChatMessage &out);
}
