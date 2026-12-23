#include <engine/core/Arguments.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Log.hpp>
#include <engine/game/ScriptNetwork.hpp>

#include <array>
#include <utility>

namespace engine::game {
	namespace {
		// `--http-request HOST` alone means the port of `https`.
		constexpr uint16_t HTTPS_PORT = 443;

		// One setting, the option that is a shorter spelling of it, and what an
		// entry of it does.
		struct NetworkOption {
			std::string_view Flag;
			std::string_view Option;
			std::string_view Value;
			std::string_view Description;
			bool (*Add)(ScriptNetwork &, std::string_view, std::string &);
		};
		constexpr std::array<NetworkOption, 5> NETWORK_OPTIONS{{
			{"script.http-request",
			 "http-request",
			 "HOST:PORT",
			 "Let game scripts send HTTP and HTTPS requests to this host, on any port with HOST:* and on 443 "
			 "with HOST alone. Repeat it for more. None by default",
			 [](ScriptNetwork &network, std::string_view text, std::string &error) {
				 return AddDestination(network.Requests, text, HTTPS_PORT, error);
			 }},
			{"script.websocket-connect",
			 "websocket-connect",
			 "HOST:PORT",
			 "Let game scripts open a WebSocket to this host, on any port with HOST:*. Repeat it for more. "
			 "None by default",
			 [](ScriptNetwork &network, std::string_view text, std::string &error) {
				 return network.WebSockets.AddDestination(text, error);
			 }},
			{"script.websocket-listen",
			 "websocket-listen",
			 "PORT",
			 "Let game scripts listen for WebSockets on this port of 127.0.0.1, or on ADDRESS:PORT. Zero is "
			 "any free port. Repeat it for more. None by default",
			 [](ScriptNetwork &network, std::string_view text, std::string &error) {
				 return network.WebSockets.AddListener(text, error);
			 }},
			{"script.websocket-origins",
			 "websocket-origin",
			 "ORIGIN",
			 "Let web pages of this browser origin, or * for any, connect to a script's WebSocket server. "
			 "Repeat it for more. None by default",
			 [](ScriptNetwork &network, std::string_view text, std::string &error) {
				 return network.WebSockets.AddOrigin(text, error);
			 }},
			{"script.tls-ca",
			 "tls-ca",
			 "FILE",
			 "Believe certificates of this authority too, in PEM or DER, when a game script connects with "
			 "https or wss. Repeat it for more. The operating system's authorities by default",
			 [](ScriptNetwork &network, std::string_view text, std::string &error) {
				 std::error_code failed;
				 network.Authorities.push_back(
					 std::filesystem::absolute(std::filesystem::path(text), failed)
				 );
				 if (failed) error = "'" + std::string(text) + "' is not a path: " + failed.message();
				 return !failed;
			 }},
		}};

		std::string PathText(const std::filesystem::path &path) {
			const std::u8string text = path.u8string();
			return {reinterpret_cast<const char *>(text.data()), text.size()};
		}
	}

	bool ScriptNetwork::Load(std::string &error) {
		Trust = net::tls::Trust::Make(Authorities, &error);
		return Trust != nullptr;
	}

	void ScriptNetwork::Allow(script::RuntimeLimits &limits) const {
		net::fetch::ClientSettings requests;
		requests.Trust = Trust;
		limits.HttpRequests = MakeHttpRequestFactory(Requests, std::move(requests));
		limits.WebSockets = MakeWebSocketFactory(WebSockets, {}, Trust);
	}

	std::vector<std::string> ScriptNetwork::CommandLine() const {
		// An empty list is said too, so that the other program's own environment
		// cannot add what this one does not allow.
		std::vector<std::string> line;
		const auto say = [&](std::string_view option, const auto &list, auto &&text) {
			const std::string start = "--" + std::string(option) + "=";
			if (list.empty()) line.push_back(start);
			for (const auto &one : list)
				line.push_back(start + text(one));
		};
		say("http-request", Requests, [](const Destination &one) { return one.Text(); });
		say("websocket-connect", WebSockets.Destinations, [](const Destination &one) { return one.Text(); });
		say("websocket-listen", WebSockets.Listeners, [](const net::Endpoint &one) { return one.Text(); });
		say("websocket-origin", WebSockets.Origins, [](const std::string &one) { return one; });
		say("tls-ca", Authorities, PathText);
		return line;
	}

	std::optional<ScriptNetwork> ScriptNetwork::FromFlags(std::string &error) {
		ScriptNetwork network;
		// A program that declared none of them allows nothing.
		if (!core::Flags::Has(NETWORK_OPTIONS[0].Flag)) return network;
		for (const NetworkOption &option : NETWORK_OPTIONS) {
			const core::Flag given(option.Flag);
			for (const std::string &item : given.Items()) {
				if (!option.Add(network, item, error)) {
					error = std::string(option.Flag) + ": " + error;
					return std::nullopt;
				}
			}
		}
		if (!network.Load(error)) {
			error = "script.tls-ca: " + error;
			return std::nullopt;
		}
		for (const Destination &one : network.Requests)
			ENGINE_INFO("scripts may send requests to {}", one.Text());
		for (const Destination &one : network.WebSockets.Destinations)
			ENGINE_INFO("scripts may open WebSockets to {}", one.Text());
		for (const net::Endpoint &one : network.WebSockets.Listeners)
			ENGINE_INFO("scripts may listen for WebSockets on {}", one.Text());
		return network;
	}

	bool DeclareScriptNetworkOptions(core::Arguments &arguments) {
		std::vector<core::FlagDescription> flags;
		for (const NetworkOption &option : NETWORK_OPTIONS) {
			arguments.Value(option.Option, option.Value, option.Description);
			flags.push_back({option.Flag, core::FlagKind::List, "", option.Description});
		}
		return core::Flags::Declare(flags);
	}

	void ApplyScriptNetworkOptions(const core::Arguments &arguments) {
		for (const NetworkOption &option : NETWORK_OPTIONS)
			for (const std::string_view given : arguments.GetAll(option.Option))
				(void)core::Flags::Set(option.Flag, given, core::FlagSource::CommandLine);
	}
}
