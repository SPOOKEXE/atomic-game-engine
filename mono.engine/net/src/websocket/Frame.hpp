#pragma once

// The RFC 6455 frame format, and no socket in the file.
//
// @tier L11 · shared

#include <engine/net/websocket/Connection.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::net::websocket {

	// Which end of a connection this side is. A client masks what it sends and
	// a server does not, and each end must refuse the other way round.
	enum class Role : uint8_t { Client, Server };

	// The frame types RFC 6455 defines. Every other value ends the connection.
	enum class Opcode : uint8_t {
		Continuation = 0x0,
		Text = 0x1,
		Binary = 0x2,
		Close = 0x8,
		Ping = 0x9,
		Pong = 0xA,
	};

	// Whether the bytes are well-formed UTF-8: no overlong form, no surrogate,
	// nothing above U+10FFFF.
	bool IsUtf8(std::span<const std::byte> bytes);

	// Whether a peer may put this close code on the wire.
	bool IsWireCloseCode(uint16_t code);

	// Cuts a close reason to what a close frame holds, at a character boundary.
	std::string_view FitCloseReason(std::string_view reason);

	// Encodes one unfragmented frame.
	//
	// @param role The sending end. A client's frame is masked with `mask`.
	// @param mask Four unpredictable bytes. Ignored for a server.
	std::vector<std::byte> EncodeFrame(
		Role role, Opcode opcode, std::span<const std::byte> payload, const std::array<std::byte, 4> &mask
	);

	// The payload of a close frame. `NO_STATUS` gives the empty one.
	std::vector<std::byte> ClosePayload(uint16_t code, std::string_view reason);

	// One thing the peer said, whole.
	struct Incoming {
		enum class Kind : uint8_t {
			// The input ran out inside a frame. Read more.
			NeedMore,
			Text,
			Binary,
			Ping,
			Pong,
			Close,
			// The peer broke the protocol. `Code` and `Reason` are what to close
			// with, and nothing after it can be trusted to be a frame.
			Failed,
		};

		Kind What = Kind::NeedMore;

		// The message, ping or pong. Valid until the next `Read`.
		std::span<const std::byte> Payload;

		// For `Close` and `Failed`.
		uint16_t Code = 0;
		std::string Reason;
	};

	// Reads frames out of a byte stream cut anywhere, and joins fragments.
	//
	// It buffers at most one message and one control frame. A length is checked
	// against the limit before a byte of the payload is kept.
	class FrameReader {
	  public:
		// @param role This end. The peer is the other one.
		// @param maximumMessageBytes The largest whole message.
		FrameReader(Role role, size_t maximumMessageBytes)
			: Self(role), MaximumMessageBytes(maximumMessageBytes) {}

		// Takes the next message, control frame or failure off the front.
		//
		// @param[in,out] input What has arrived. Advanced past what was used;
		//        call again until this returns `NeedMore`.
		Incoming Read(std::span<const std::byte> &input);

	  private:
		Incoming Fail(uint16_t code, std::string reason);
		bool ReadHeader(std::span<const std::byte> &input, Incoming &failure);
		Incoming FinishFrame();

		Role Self;
		size_t MaximumMessageBytes;

		// Two bytes, eight of length and four of mask at the most.
		std::array<uint8_t, 14> Header{};
		size_t HeaderSize = 0;

		// The frame being read, once its header is whole.
		bool InPayload = false;
		bool Final = false;
		Opcode Type = Opcode::Continuation;
		uint64_t Remaining = 0;
		std::array<uint8_t, 4> Mask{};
		size_t MaskAt = 0;

		// The message being joined, and what kind its first frame said it is.
		std::vector<std::byte> Message;
		bool Joining = false;
		bool MessageBinary = false;

		// A control frame may arrive between two fragments, so it has its own
		// storage.
		std::vector<std::byte> Control;

		// Set when the last `Read` returned `Message`, which the caller may still
		// have been looking at.
		bool Delivered = false;
		bool Broken = false;
	};
}
