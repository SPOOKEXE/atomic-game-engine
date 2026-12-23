#pragma once

// One place the person running a program lets game scripts reach.
//
// @tier L12 · shared
// @since v0.28

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::game {

	// A host as a script must write it. Letter case does not matter; `localhost`
	// and `127.0.0.1` are two hosts.
	//
	// @since v0.28
	struct Destination {
		std::string Host;
		// Zero is any port.
		uint16_t Port = 0;

		// `HOST:PORT` or `HOST:*`, with IPv6 as `[::1]:80`.
		std::string Text() const;
	};

	// Adds one entry as a person writes it.
	//
	// @param text `HOST:PORT` or `HOST:*`, with IPv6 as `[::1]:80`.
	// @param bare The port a `HOST` alone means, or zero to refuse one.
	// @param[out] error What is wrong with it.
	// @return Whether it was added.
	// @since v0.28
	bool
	AddDestination(std::vector<Destination> &list, std::string_view text, uint16_t bare, std::string &error);

	// Whether `list` has this place.
	//
	// @since v0.28
	bool Allows(const std::vector<Destination> &list, const Destination &wanted);
}
