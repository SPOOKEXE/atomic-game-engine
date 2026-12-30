#pragma once

// The little of HTTP/3 that opening a WebTransport session takes (RFC 9114, RFC 9204, RFC 9220 and
// draft-ietf-webtrans-http3), for the server's side.
//
// A page asks for a session with one CONNECT request, and from then on both ends speak in datagrams.
// So this reads one header block and writes one of two answers. It keeps no table: the settings a
// server sends allow the page none (`SETTINGS_QPACK_MAX_TABLE_CAPACITY` is left at 0), so every field
// arrives whole and whatever the page says on its one-way streams can be thrown away.
//
// Every byte read here is a stranger's.
//
// @tier L11 · shared

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::net::webtransport {

	// The request fields a session is judged by. A field the request left out is empty.
	struct Request {
		std::string Method;
		std::string Protocol;
		std::string Scheme;
		std::string Authority;
		std::string Path;
		std::string Origin;
	};

	// The most a request may take, frame headers included.
	inline constexpr size_t MAXIMUM_REQUEST_BYTES = 8192;

	// A variable-length integer of RFC 9000 section 16, taken off the front of `bytes`.
	//
	// @return The number, or nothing when `bytes` ends first, and then `bytes` is as it was.
	std::optional<uint64_t> TakeNumber(std::span<const std::byte> &bytes);

	// Appends `value`, which is below 2^62, in its shortest form.
	void PutNumber(std::vector<std::byte> &out, uint64_t value);

	// What a server says first, on a one-way stream of its own: that it takes extended CONNECT,
	// datagrams and WebTransport sessions.
	std::vector<std::byte> ServerSettings();

	// The answer to a request: 200, which opens the session, or 403.
	std::vector<std::byte> Answer(bool accepted);

	// Reads one encoded field section, without the frame around it.
	//
	// @return The fields, or nothing when the block is malformed, names a dynamic table, or gives a
	//         field of `Request` twice.
	std::optional<Request> ReadFields(std::span<const std::byte> block);

	// Writes the request a client opens a session with. No program here does: it is what a test sends.
	std::vector<std::byte> WriteRequest(const Request &request);

	// Reads a request off its stream, however the network cut it.
	class RequestReader {
	  public:
		enum class State : uint8_t { NeedMore, Ready, Broken };

		// Takes the next bytes. Those after the header block belong to the session and are ignored.
		State Read(std::span<const std::byte> bytes);

		// The request, once `Ready`.
		const Request &Taken() const {
			return Fields;
		}

	  private:
		State Now = State::NeedMore;
		std::vector<std::byte> Held;
		size_t Seen = 0;
		Request Fields;
	};

	// Whether a page of `origin` may connect. The list holds origins or `*`. A client that is no
	// browser sends none, and that is admitted, as it is for a WebSocket.
	bool Admits(std::span<const std::string> origins, std::string_view origin);
}
