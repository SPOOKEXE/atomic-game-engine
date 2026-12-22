#pragma once

// A dialled connection and the address that answered, for `JoinDriver`.
//
// Private, because the socket layer's public call has no use for the address:
// its caller already knows what it dialled, by name.

#include <engine/orchestration/HostSocket.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace engine::orchestration {

	// The moment a timeout runs out. One that is not a positive number has
	// already run out, and one past an hour is an hour.
	std::chrono::steady_clock::time_point DeadlineAfter(double timeoutSeconds);

	// `DialHost`, keeping the numeric address that answered.
	//
	// @param address    `host:port`, as `DialHost` takes it.
	// @param deadline   When to stop trying.
	// @param[out] error Why there is no connection. Untouched on success.
	// @return The connection and its peer, or nothing.
	std::optional<AcceptedSocket>
	Dial(std::string_view address, std::chrono::steady_clock::time_point deadline, std::string &error);
}
