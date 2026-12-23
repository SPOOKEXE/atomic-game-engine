#pragma once

// Everything the person running a program lets its game scripts reach, and the
// options that say so.
//
// **All of it is off until that person allows it**, on the command line or in the
// settings file they start the program with. A game file, a script and a server a
// client joined can neither read nor widen it.
//
// @tier L12 · shared
// @since v0.28

#include <engine/game/HttpRequests.hpp>
#include <engine/game/WebSockets.hpp>
#include <engine/net/tls/Trust.hpp>
#include <engine/script/Runtime.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	class Arguments;
}

namespace engine::game {

	// What one program allows. Empty allows nothing.
	//
	// @since v0.28
	struct ScriptNetwork {
		WebSocketAccess WebSockets;

		// Where a script may send an HTTP or HTTPS request.
		std::vector<Destination> Requests;

		// Certificate authorities to believe beside the operating system's, for a
		// private service. Absolute paths, which another process can read too.
		std::vector<std::filesystem::path> Authorities;

		// The certificates `https` and `wss` are checked against. Null refuses
		// both. `Load` sets it.
		std::shared_ptr<const net::tls::Trust> Trust;

		// Whether scripts reach nothing at all.
		bool IsEmpty() const {
			return WebSockets.IsEmpty() && Requests.empty();
		}

		// Reads `Authorities` and sets `Trust`.
		//
		// @param[out] error Which file cannot be used.
		bool Load(std::string &error);

		// Gives a game's server scripts this access. A host leaves it out for a
		// replay, a plugin and a client.
		void Allow(script::RuntimeLimits &limits) const;

		// The options that give another program exactly this access, for a
		// server's host processes.
		std::vector<std::string> CommandLine() const;

		// What the settings and the command line allow, said once in the log when
		// it is anything.
		//
		// @param[out] error Which entry is wrong.
		// @return The access, or nothing when an entry cannot be read.
		static std::optional<ScriptNetwork> FromFlags(std::string &error);
	};

	// Declares the settings and the options that set them: `--http-request`,
	// `--websocket-connect`, `--websocket-listen`, `--websocket-origin` and
	// `--tls-ca`. Call it before `Arguments::Parse`.
	//
	// @param arguments The program's options.
	// @return Whether the settings were declared.
	// @since v0.28
	bool DeclareScriptNetworkOptions(core::Arguments &arguments);

	// Moves the options into the settings. Call it between `Arguments::Parse` and
	// `core::Config::Apply`, which freezes the settings.
	//
	// @param arguments The parsed options.
	// @since v0.28
	void ApplyScriptNetworkOptions(const core::Arguments &arguments);
}
