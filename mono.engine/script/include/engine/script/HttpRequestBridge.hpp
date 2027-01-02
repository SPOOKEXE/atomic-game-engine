#pragma once

// The door between `HttpService`'s requests and the network.
//
// `WebSocketBridge.hpp` for requests: the program that hosts the world implements
// this with its own list of addresses behind it (`game::ScriptNetwork`) and hands a
// factory to the runtime in `RuntimeLimits`. No factory means no requests.
//
// Every call comes from the thread that owns the runtime. The requests run on
// other threads, and `Take` collects what they brought back.
//
// @tier L9 · shared
// @since v0.28

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {

	// Names one request of a bridge. Never reused, and zero is none.
	using HttpRequestHandle = uint64_t;

	// Header names and values, in order.
	using HttpHeaders = std::vector<std::pair<std::string, std::string>>;

	// What a script asked for, with its URL already split.
	struct HttpRequest {
		std::string Method = "GET";

		// `https`. The host checks the server's certificate against `Host`.
		bool Secure = false;

		// A name or a literal address, IPv6 without brackets.
		std::string Host{};
		uint16_t Port = 80;

		// The path and query, starting with `/`.
		std::string Target = "/";

		HttpHeaders Headers{};
		std::vector<std::byte> Body{};

		// Zero leaves the host's own limit. A longer one is cut to it.
		double TimeoutSeconds = 0.0;
	};

	// How one request ended.
	struct HttpResponse {
		HttpRequestHandle Request = 0;

		// Why there is no response, for the script's author. Empty when there is
		// one, whatever its status.
		std::string Error{};

		int Status = 0;
		std::string Reason{};
		// Names in lower case. A name the server repeated is here as often.
		HttpHeaders Headers{};
		std::string Body{};
	};

	// One runtime's requests. Destroying it cancels them all.
	class HttpRequestBridge {
	  public:
		virtual ~HttpRequestBridge() = default;

		// The largest body this host lets a request carry.
		virtual size_t MaximumBodyBytes() const = 0;

		// Starts a request the host allows. It ends within the host's time limit.
		//
		// @param[out] error Why not, for the script's author.
		// @return The request, or zero.
		virtual HttpRequestHandle Start(HttpRequest request, std::string &error) = 0;

		// Ends a request without a response. Nothing follows.
		virtual void Cancel(HttpRequestHandle request) = 0;

		// The next request that ended, in the order they did, without waiting.
		virtual bool Take(HttpResponse &out) = 0;
	};

	// Makes one runtime's bridge, the first time one of its scripts asks.
	using HttpRequestBridgeFactory = std::function<std::unique_ptr<HttpRequestBridge>()>;
}
