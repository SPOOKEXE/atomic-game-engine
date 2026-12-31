#pragma once

// The rows of `DeclareFlags` in a page. `client-page.js` sets both through the environment.

#include <engine/core/Flags.hpp>

namespace engine::net::settings {
	inline constexpr core::FlagDescription SERVER_URL{
		"server.url",
		core::FlagKind::Text,
		"",
		"ENDPOINT=URL: reach the server at ENDPOINT through this wss:// or ws:// address"
	};
	inline constexpr core::FlagDescription SERVER_CERTIFICATES{
		"server.certificates",
		core::FlagKind::Text,
		"",
		"ENDPOINT=HASHES: the certificates that server may show, SHA-256 in hex with commas between"
	};
}
