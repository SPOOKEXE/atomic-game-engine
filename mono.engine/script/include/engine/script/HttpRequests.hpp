#pragma once

// The requests one runtime's scripts wait for.
//
//     local http = game:GetService("HttpService")
//     local response = http:RequestAsync({ Url = "https://api.example.com/scores" })
//     if response.Success then print(response.Body) end
//
// `HttpService.cpp` says what a script may reach and who decides.
//
// @tier L9 · shared
// @since v0.28

#include <engine/ecs/Entity.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/HttpRequestBridge.hpp>

#include <functional>
#include <map>
#include <memory>
#include <string>

namespace engine::script {
	struct HostRole;

	// What the waiting script gets when its request ends.
	struct HttpAnswerShape {
		// Named in the message when the request fails.
		const char *Method = "HttpService:RequestAsync";
		// The body alone, and a failure for a status outside 200 to 299.
		bool BodyOnly = false;
		// The body as a buffer and not as a string.
		bool Binary = false;
	};

	// One script to resume.
	struct HttpDelivery {
		HttpRequestHandle Request = 0;
		// Raised in the script when it is not empty.
		std::string Failure;
		ScriptValue Value;
	};

	// Both VMs own one and pump it alike. In `Heartbeat`:
	//
	//     while (requests.Next(delivery)) resume the script that waits for it
	class HttpRequests {
	  public:
		// Sets what makes the bridge, under `WebSockets::SetFactory`'s rule: a
		// runtime that is not a server and nothing else has none.
		void SetFactory(HttpRequestBridgeFactory factory, const HostRole &role);

		// The bridge, made on first use, or null when the host allows none.
		HttpRequestBridge *Bridge();

		// Remembers a request `source`, the script that asked, now waits for.
		void Keep(HttpRequestHandle request, ecs::Entity source, HttpAnswerShape shape);

		// Cancels every request whose script `stopped` answers for.
		void CancelOwned(const std::function<bool(ecs::Entity)> &stopped);

		// The next request that ended, in the order they did.
		//
		// @return `false` when there are no more this beat.
		bool Next(HttpDelivery &out);

	  private:
		struct Record {
			ecs::Entity Source;
			HttpAnswerShape Shape;
		};

		HttpRequestBridgeFactory Factory;
		std::unique_ptr<HttpRequestBridge> Requests;
		// Ordered, so that cancelling walks it the same way every time.
		std::map<HttpRequestHandle, Record> Records;
	};
}
