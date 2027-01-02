#pragma once

// arch-waiver public-header: forward net API. A script host constructs this
// complete client contract from its own bridge.

// Asynchronous HTTP requests to servers somebody else runs, over `http` or
// `https`.
//
// **This is not `http/`.** That one speaks to a content server of this engine
// and refuses what such a server never does. A public server chunks its answers,
// takes `POST`, and has a name and a certificate. The rules here are as strict
// and the two share no parser, so widening this one cannot loosen that one.
//
// One connection carries one request. Nothing is reused, so an answer can only
// belong to the request that waits for it.
//
// @tier L11 · shared

#include <engine/net/http/Message.hpp>
#include <engine/net/tls/Trust.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace engine::net::fetch {

	// Stable identity for one request. Zero is never issued.
	using RequestId = uint64_t;

	// What one answer may be. The reader holds an answer to these while it
	// arrives, whatever its header claims.
	//
	// @since v0.28
	struct AnswerLimits {
		// The status line and the fields, and the trailer of a chunked body.
		size_t HeaderBytes = 64u * 1024u;
		size_t HeaderCount = 200;

		// The body, after any chunks are joined.
		size_t BodyBytes = 8u * 1024u * 1024u;
	};

	// How a client is bounded.
	//
	// @since v0.28
	struct ClientSettings {
		AnswerLimits Answers;

		// The fields a request sends, and its body.
		size_t MaximumRequestHeaderBytes = 32u * 1024u;
		size_t MaximumRequestBodyBytes = 4u * 1024u * 1024u;

		// Bodies held at once in both directions, finished answers nobody has
		// taken included.
		size_t MaximumHeldBytes = 32u * 1024u * 1024u;

		// Requests with a connection, and requests waiting for one.
		size_t MaximumInFlight = 32;
		size_t MaximumQueued = 256;

		// The name lookup, the connection and the TLS handshake together.
		std::chrono::milliseconds ConnectTimeout{10000};

		// Everything from `Start` on, waiting for a connection included.
		std::chrono::milliseconds Timeout{60000};

		// Whose certificates `https` believes. Without it `https` is refused.
		std::shared_ptr<const tls::Trust> Trust;
	};

	// What to ask for.
	//
	// **A name never reaches a special address**, by the rule in
	// `websocket::ConnectRequest`.
	//
	// @since v0.28
	struct Request {
		// `GET`, `HEAD`, `POST`, `PUT`, `PATCH`, `DELETE` or `OPTIONS`.
		std::string Method = "GET";

		// A DNS name or a literal address, IPv6 without its brackets.
		std::string Host;

		// The TCP port. Zero is refused.
		uint16_t Port = 80;

		// Whether to speak `https`. The certificate has to be for `Host`.
		bool Secure = false;

		// The request target. It begins with `/`.
		std::string Target = "/";

		// Fields to send as well. One the connection owns, such as `Host` or
		// `Content-Length`, is refused, and so is one named twice.
		std::vector<http::Header> Headers;

		// The body. `GET` and `HEAD` take none.
		std::vector<std::byte> Body;

		// Replaces `ClientSettings::Timeout` when above zero and shorter.
		std::chrono::milliseconds Timeout{0};
	};

	// What a server answered. A 404 and a redirect are answers. **No redirect is
	// followed**: where it leads is for the caller to judge.
	//
	// @since v0.28
	struct Answer {
		int Status = 0;

		// The words after the code. HTTP lets a server send none.
		std::string Reason;

		// Lower-case names, in the order they came. A name may repeat.
		std::vector<http::Header> Headers;

		std::vector<std::byte> Body;
	};

	// A finished request.
	//
	// @since v0.28
	struct Outcome {
		RequestId Id = 0;

		// Why there is no answer, empty when there is one. This is text for a
		// person.
		std::string Error;

		Answer Got;
	};

	// Owns requests and the one worker thread they run on. Destroying it drops
	// them all and joins the worker. A name lookup in progress is waited for: the
	// operating system offers no way to abandon one.
	//
	// @since v0.28
	class Client {
	  public:
		virtual ~Client() = default;

		// Starts a request, or queues it when `MaximumInFlight` are running.
		//
		// @param request What to ask for.
		// @param[out] error Why nothing was started. Optional.
		// @return The request, or zero when it is malformed or too much is
		//         waiting.
		virtual RequestId Start(Request request, std::string *error = nullptr) = 0;

		// Drops a request. It gives no outcome after this. Repeated calls are
		// harmless.
		virtual void Cancel(RequestId request) = 0;

		// Takes the next finished request, in the order they finished.
		//
		// @param[out] outcome Set when there was one.
		// @return Whether there was one.
		virtual bool Take(Outcome &outcome) = 0;

		// Returns how many requests are waiting, running or not taken yet.
		virtual size_t Requests() const = 0;
	};

	// Starts a client with no requests.
	std::unique_ptr<Client> MakeClient(const ClientSettings &settings = {});
}
