#pragma once

// The requests behind `HttpService`, held to what the host allows.
//
// `WebSockets.hpp`'s rule: nothing is allowed until the person who runs the
// program says so, and the list is checked here, where the request is made.
//
// @tier L12 · shared
// @since v0.28

#include <engine/game/Destination.hpp>
#include <engine/net/fetch/Client.hpp>
#include <engine/script/HttpRequestBridge.hpp>

#include <vector>

namespace engine::game {

	// What to put in `script::RuntimeLimits::HttpRequests`: a maker of real
	// requests to the places in `allowed`, or nothing when there are none.
	//
	// @param allowed Where a script may send a request, under `http` or `https`.
	// @param limits  What each runtime is held to, and whose certificates it
	//                believes. A script may ask for a shorter time and no more.
	// @since v0.28
	script::HttpRequestBridgeFactory
	MakeHttpRequestFactory(std::vector<Destination> allowed, net::fetch::ClientSettings limits = {});
}
