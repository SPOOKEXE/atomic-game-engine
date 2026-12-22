#include "Frame.hpp"

#include <algorithm>
#include <utility>

namespace engine::net::websocket {
	namespace {
		constexpr size_t MAXIMUM_CONTROL_BYTES = 125;

		// Room taken up front for a message. A header may claim the whole limit
		// and never send it, so the claim alone buys no more than this.
		constexpr uint64_t FIRST_RESERVE = 16u * 1024u;

		bool IsControl(Opcode opcode) {
			return (static_cast<uint8_t>(opcode) & 0x8u) != 0;
		}
	}

	bool IsUtf8(std::span<const std::byte> bytes) {
		const auto *at = reinterpret_cast<const uint8_t *>(bytes.data());
		const uint8_t *const end = at + bytes.size();
		while (at != end) {
			const uint8_t lead = *at++;
			if (lead < 0x80) {
				continue;
			}
			// The first continuation byte has a narrower range after four of the
			// leads, and those ranges are what exclude overlong forms,
			// surrogates and anything past U+10FFFF.
			size_t follow = 0;
			uint8_t low = 0x80;
			uint8_t high = 0xBF;
			if (lead >= 0xC2 && lead <= 0xDF) {
				follow = 1;
			} else if (lead >= 0xE0 && lead <= 0xEF) {
				follow = 2;
				low = lead == 0xE0 ? 0xA0 : low;
				high = lead == 0xED ? 0x9F : high;
			} else if (lead >= 0xF0 && lead <= 0xF4) {
				follow = 3;
				low = lead == 0xF0 ? 0x90 : low;
				high = lead == 0xF4 ? 0x8F : high;
			} else {
				return false;
			}
			if (static_cast<size_t>(end - at) < follow) {
				return false;
			}
			for (size_t index = 0; index < follow; index++) {
				const uint8_t next = *at++;
				if (next < low || next > high) {
					return false;
				}
				low = 0x80;
				high = 0xBF;
			}
		}
		return true;
	}

	bool IsApplicationCloseCode(uint16_t code) {
		return code == close::NORMAL || (code >= 3000 && code <= 4999);
	}

	bool IsWireCloseCode(uint16_t code) {
		// 1004 to 1006 and 1015 are reserved for reports and never sent.
		return (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1014) ||
			   (code >= 3000 && code <= 4999);
	}

	std::string_view FitCloseReason(std::string_view reason) {
		if (reason.size() <= MAXIMUM_CLOSE_REASON_BYTES) {
			return reason;
		}
		size_t size = MAXIMUM_CLOSE_REASON_BYTES;
		while (size > 0 && (static_cast<uint8_t>(reason[size]) & 0xC0u) == 0x80u) {
			size--;
		}
		return reason.substr(0, size);
	}

	std::vector<std::byte> EncodeFrame(
		Role role, Opcode opcode, std::span<const std::byte> payload, const std::array<std::byte, 4> &mask
	) {
		const size_t size = payload.size();
		const size_t extended = size < 126 ? 0 : size <= 0xFFFF ? 2 : 8;
		const bool masked = role == Role::Client;
		const size_t header = 2 + extended + (masked ? mask.size() : 0);

		std::vector<std::byte> frame(header + size);
		frame[0] = static_cast<std::byte>(0x80u | static_cast<uint8_t>(opcode));
		const auto lengthField = static_cast<uint8_t>(extended == 0 ? size : extended == 2 ? 126 : 127);
		frame[1] = static_cast<std::byte>((masked ? 0x80u : 0u) | lengthField);
		for (size_t at = 0; at < extended; at++) {
			frame[2 + at] = static_cast<std::byte>((size >> ((extended - 1 - at) * 8)) & 0xFFu);
		}
		if (masked) {
			std::copy(mask.begin(), mask.end(), frame.begin() + static_cast<ptrdiff_t>(2 + extended));
			for (size_t at = 0; at < size; at++) {
				frame[header + at] = payload[at] ^ mask[at % mask.size()];
			}
		} else {
			std::copy(payload.begin(), payload.end(), frame.begin() + static_cast<ptrdiff_t>(header));
		}
		return frame;
	}

	std::vector<std::byte> ClosePayload(uint16_t code, std::string_view reason) {
		if (code == close::NO_STATUS) {
			return {};
		}
		const std::string_view fitted = FitCloseReason(reason);
		std::vector<std::byte> payload(2 + fitted.size());
		payload[0] = static_cast<std::byte>(code >> 8);
		payload[1] = static_cast<std::byte>(code & 0xFFu);
		std::transform(fitted.begin(), fitted.end(), payload.begin() + 2, [](char character) {
			return static_cast<std::byte>(character);
		});
		return payload;
	}

	Incoming FrameReader::Fail(uint16_t code, std::string reason) {
		Broken = true;
		Message = {};
		Incoming failure;
		failure.What = Incoming::Kind::Failed;
		failure.Code = code;
		failure.Reason = std::move(reason);
		return failure;
	}

	// Collects a header and checks everything it says. Returns whether the
	// payload may be read; when it may not, either the input ran out or
	// `failure` was filled.
	bool FrameReader::ReadHeader(std::span<const std::byte> &input, Incoming &failure) {
		const auto collect = [&](size_t wanted) {
			while (HeaderSize < wanted && !input.empty()) {
				Header[HeaderSize++] = static_cast<uint8_t>(input.front());
				input = input.subspan(1);
			}
			return HeaderSize >= wanted;
		};

		if (!collect(2)) {
			return false;
		}
		Final = (Header[0] & 0x80u) != 0;
		Type = static_cast<Opcode>(Header[0] & 0x0Fu);
		const bool masked = (Header[1] & 0x80u) != 0;
		const uint8_t shortLength = Header[1] & 0x7Fu;

		// Judged on the first two bytes, before waiting for a length that may
		// never come.
		if ((Header[0] & 0x70u) != 0) {
			failure = Fail(close::PROTOCOL_ERROR, "a reserved bit is set");
			return false;
		}
		if (masked != (Self == Role::Server)) {
			failure = Fail(
				close::PROTOCOL_ERROR,
				Self == Role::Server ? "a client frame is not masked" : "a server frame is masked"
			);
			return false;
		}
		switch (Type) {
		case Opcode::Continuation:
			if (!Joining) {
				failure = Fail(close::PROTOCOL_ERROR, "a continuation follows no message");
				return false;
			}
			break;
		case Opcode::Text:
		case Opcode::Binary:
			if (Joining) {
				failure = Fail(close::PROTOCOL_ERROR, "a message starts inside another");
				return false;
			}
			break;
		case Opcode::Close:
		case Opcode::Ping:
		case Opcode::Pong:
			if (!Final || shortLength > MAXIMUM_CONTROL_BYTES) {
				failure = Fail(close::PROTOCOL_ERROR, "a control frame is fragmented or too long");
				return false;
			}
			break;
		default:
			failure = Fail(close::PROTOCOL_ERROR, "unknown frame type");
			return false;
		}

		const size_t extended = shortLength < 126 ? 0 : shortLength == 126 ? 2 : 8;
		if (!collect(2 + extended + (masked ? Mask.size() : 0))) {
			return false;
		}
		uint64_t length = shortLength;
		if (extended != 0) {
			length = 0;
			for (size_t at = 0; at < extended; at++) {
				length = (length << 8) | Header[2 + at];
			}
			// One length has one spelling, and the top bit is not a length.
			if (length < (extended == 2 ? 126u : 0x10000u) || (length >> 63) != 0) {
				failure = Fail(close::PROTOCOL_ERROR, "a frame length is badly encoded");
				return false;
			}
		}
		if (!IsControl(Type) && length > MaximumMessageBytes - Message.size()) {
			failure = Fail(close::TOO_LARGE, "a message is over the size limit");
			return false;
		}
		if (masked) {
			std::copy_n(Header.begin() + static_cast<ptrdiff_t>(2 + extended), Mask.size(), Mask.begin());
		}
		Remaining = length;
		MaskAt = 0;
		return true;
	}

	Incoming FrameReader::FinishFrame() {
		InPayload = false;
		HeaderSize = 0;

		Incoming out;
		if (!IsControl(Type)) {
			if (!Final) {
				return out;
			}
			Joining = false;
			if (!MessageBinary && !IsUtf8(Message)) {
				return Fail(close::INVALID_TEXT, "a text message is not UTF-8");
			}
			Delivered = true;
			out.What = MessageBinary ? Incoming::Kind::Binary : Incoming::Kind::Text;
			out.Payload = Message;
			return out;
		}

		out.Payload = Control;
		if (Type != Opcode::Close) {
			out.What = Type == Opcode::Ping ? Incoming::Kind::Ping : Incoming::Kind::Pong;
			return out;
		}

		out.What = Incoming::Kind::Close;
		out.Code = close::NO_STATUS;
		if (Control.empty()) {
			return out;
		}
		if (Control.size() == 1) {
			return Fail(close::PROTOCOL_ERROR, "a close code is cut short");
		}
		out.Code = static_cast<uint16_t>(
			(static_cast<uint16_t>(Control[0]) << 8) | static_cast<uint16_t>(Control[1])
		);
		if (!IsWireCloseCode(out.Code)) {
			return Fail(close::PROTOCOL_ERROR, "a close code is not allowed");
		}
		const std::span<const std::byte> reason = std::span(Control).subspan(2);
		if (!IsUtf8(reason)) {
			return Fail(close::INVALID_TEXT, "a close reason is not UTF-8");
		}
		out.Reason.assign(reinterpret_cast<const char *>(reason.data()), reason.size());
		return out;
	}

	Incoming FrameReader::Read(std::span<const std::byte> &input) {
		if (Broken) {
			return Fail(close::PROTOCOL_ERROR, "the stream is already broken");
		}
		if (Delivered) {
			Delivered = false;
			Message.clear();
		}

		while (true) {
			if (!InPayload) {
				Incoming failure;
				if (!ReadHeader(input, failure)) {
					return failure;
				}
				InPayload = true;
				if (IsControl(Type)) {
					Control.clear();
				} else if (Type != Opcode::Continuation) {
					Joining = true;
					MessageBinary = Type == Opcode::Binary;
					Message.reserve(static_cast<size_t>(std::min(Remaining, FIRST_RESERVE)));
				}
			}

			std::vector<std::byte> &into = IsControl(Type) ? Control : Message;
			const size_t taken = static_cast<size_t>(std::min<uint64_t>(Remaining, input.size()));
			const size_t base = into.size();
			into.insert(into.end(), input.begin(), input.begin() + static_cast<ptrdiff_t>(taken));
			if (Self == Role::Server) {
				for (size_t at = 0; at < taken; at++) {
					into[base + at] ^= static_cast<std::byte>(Mask[(MaskAt + at) % Mask.size()]);
				}
				MaskAt = (MaskAt + taken) % Mask.size();
			}
			input = input.subspan(taken);
			Remaining -= taken;
			if (Remaining != 0) {
				return {};
			}

			Incoming finished = FinishFrame();
			if (finished.What != Incoming::Kind::NeedMore) {
				return finished;
			}
		}
	}
}
