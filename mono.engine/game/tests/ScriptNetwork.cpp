// What the person running a program allows its scripts, from the command line and
// back, and `HttpService` over real loopback servers behind it in both languages.

#include "../../net/tests/fixtures/TlsPeer.hpp"

#include <engine/core/Arguments.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/Flags.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/ScriptNetwork.hpp>
#include <engine/net/websocket/Server.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.game.scriptnetwork")
TEST_DEPENDS("engine.net.fetch")
TEST_DEPENDS("engine.scripthost.httprequests")

namespace {
	using namespace engine;
	using namespace std::chrono_literals;
	using fixtures::Conversation;
	using fixtures::Peer;
	using game::ScriptNetwork;
	using script::Language;

	// What a program does with its command line, in order.
	std::optional<ScriptNetwork> Launch(std::vector<std::string> line, std::string &error) {
		core::Flags::Reset();
		core::Arguments arguments("test", "test");
		core::Config::DeclareOptions(arguments);
		REQUIRE(game::DeclareScriptNetworkOptions(arguments));
		line.insert(line.begin(), "test");
		std::vector<char *> given;
		for (std::string &word : line)
			given.push_back(word.data());
		REQUIRE(arguments.Parse(static_cast<int>(given.size()), given.data()).Ok);
		game::ApplyScriptNetworkOptions(arguments);
		(void)core::Config::ApplyArguments(arguments);
		auto network = ScriptNetwork::FromFlags(error);
		core::Flags::Reset();
		return network;
	}

	// Answers with the request itself, except on the paths that say otherwise.
	void Serve(Conversation &with) {
		const std::string request = with.ReadRequest();
		const std::string path = request.substr(0, request.find(" HTTP/"));
		const auto answer = [&](std::string_view status, std::string_view fields, std::string_view body) {
			with.Write(
				"HTTP/1.1 " + std::string(status) + "\r\n" + std::string(fields) +
				"Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + std::string(body)
			);
		};
		if (path.ends_with("/missing")) {
			answer("404 Not Found", "", "nothing here");
		} else if (path.ends_with("/moved")) {
			answer("302 Found", "Location: http://127.0.0.1:1/elsewhere\r\n", "");
		} else if (path.ends_with("/silent")) {
			(void)with.Read();
		} else {
			answer("200 OK", "X-Twice: a\r\nX-Twice: b\r\n", request);
		}
	}
}

TEST_CASE("only the person running a program says what scripts reach", "[game][http][websocket]") {
	const fixtures::Authority authority("script-network");
	std::string error;

	// Nothing said is nothing allowed, and then a runtime gets no maker at all.
	const auto none = Launch({}, error);
	REQUIRE(none);
	CHECK(none->IsEmpty());
	script::RuntimeLimits limits;
	none->Allow(limits);
	CHECK_FALSE(static_cast<bool>(limits.WebSockets));
	CHECK_FALSE(static_cast<bool>(limits.HttpRequests));

	// Every spelling, by option and by setting, and back out for another process.
	const auto network = Launch(
		{"--http-request",
		 "API.Example.TEST",
		 "--http-request",
		 "[::1]",
		 "--http-request",
		 "localhost:*",
		 "--websocket-connect",
		 "Example.TEST:9001",
		 "--websocket-connect",
		 "[::1]:80",
		 "--websocket-listen",
		 "8080",
		 "--websocket-listen",
		 "0.0.0.0:0",
		 "--websocket-origin",
		 "https://example.test:8443",
		 "--tls-ca",
		 authority.File.string(),
		 "--flag",
		 "script.websocket-listen=[::1]:9000",
		 "--flag",
		 "script.http-request=127.0.0.1:8000"},
		error
	);
	INFO(error);
	REQUIRE(network);
	const std::vector<std::string> spelled{
		"--http-request=api.example.test:80",
		"--http-request=api.example.test:443",
		"--http-request=[::1]:*",
		"--http-request=localhost:*",
		"--http-request=127.0.0.1:8000",
		"--websocket-connect=example.test:9001",
		"--websocket-connect=[::1]:80",
		"--websocket-listen=127.0.0.1:8080",
		"--websocket-listen=0.0.0.0:0",
		"--websocket-listen=[::1]:9000",
		"--websocket-origin=https://example.test:8443",
		"--tls-ca=" + authority.File.string(),
	};
	CHECK(network->CommandLine() == spelled);
	const auto child = Launch(network->CommandLine(), error);
	REQUIRE(child);
	CHECK(child->CommandLine() == spelled);
	auto closed = none->CommandLine();
	closed.insert(closed.begin(), {"--websocket-listen=8080", "--http-request=a", "--tls-ca=/nowhere"});
	const auto narrowed = Launch(closed, error);
	INFO(error);
	REQUIRE(narrowed);
	CHECK((narrowed->IsEmpty() && narrowed->Authorities.empty()));

	// This machine has three spellings and any port. Another host alone has the
	// ports of `http` and `https`, or `ws` and `wss`, and no name stands for it.
	for (const char *option : {"--http-request", "--websocket-connect"}) {
		for (const char *here : {"localhost", "127.0.0.1", "[::1]"}) {
			const auto local = Launch({option, here}, error);
			REQUIRE(local);
			const auto &list = local->Requests.empty() ? local->WebSockets.Destinations : local->Requests;
			for (const char *host : {"LocalHost", "127.0.0.1", "::1"})
				CHECK(game::Allows(list, {host, 3000}));
			CHECK_FALSE(game::Allows(list, {"127.0.0.2", 3000}));
			CHECK_FALSE(game::Allows(list, {"localhost.example.test", 3000}));
		}
		const auto named = Launch({option, "example.test", option, "127.0.0.1:8000"}, error);
		REQUIRE(named);
		const auto &list = named->Requests.empty() ? named->WebSockets.Destinations : named->Requests;
		CHECK((game::Allows(list, {"example.test", 80}) && game::Allows(list, {"example.test", 443})));
		CHECK_FALSE(game::Allows(list, {"example.test", 8080}));
		CHECK((game::Allows(list, {"localhost", 8000}) && !game::Allows(list, {"localhost", 8001})));
	}

	// A wrong entry stops the program rather than being skipped.
	for (const auto &[option, value] : std::vector<std::pair<std::string, std::string>>{
			 {"--http-request", "https://example.test"},
			 {"--http-request", "example.test/path"},
			 {"--http-request", "example.test:"},
			 {"--http-request", "*"},
			 {"--http-request", "*:443"},
			 {"--http-request", "::1"},
			 {"--http-request", "[name]"},
			 {"--http-request", "[]"},
			 {"--websocket-connect", "example.test:"},
			 {"--websocket-connect", "example.test:0"},
			 {"--websocket-connect", "example.test:70000"},
			 {"--websocket-connect", "ws://example.test:80"},
			 {"--websocket-connect", "*:80"},
			 {"--websocket-connect", ":80"},
			 {"--websocket-connect", "::1:80"},
			 {"--websocket-connect", "[name]:80"},
			 {"--websocket-listen", "http"},
			 {"--websocket-listen", "localhost:80"},
			 {"--websocket-listen", "70000"},
			 {"--websocket-listen", "-1"},
			 {"--websocket-origin", "example.test"},
			 {"--websocket-origin", "https://example.test/"},
			 {"--websocket-origin", "https://*.test"},
			 {"--tls-ca", "no-such-authority.pem"},
		 }) {
		INFO(option << " " << value);
		error.clear();
		CHECK_FALSE(Launch({option, value}, error));
		INFO(error);
		CHECK(error.starts_with("script." + option.substr(2)));
		CHECK(error.find(value) != std::string::npos);
	}
	CHECK_FALSE(Launch({"--websocket-listen", "80", "--websocket-listen", "0.0.0.0:80"}, error));
	CHECK(error.find("twice") != std::string::npos);
}

TEST_CASE("scripts make requests and hold secure sockets, in either language", "[game][http][websocket]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	CAPTURE(static_cast<int>(language));
	const fixtures::Authority authority("script-requests");
	Peer plain(Serve);
	Peer secure(Serve, authority.Sign({}));
	Peer stranger(Serve, fixtures::Issue({}));

	net::websocket::Server *echo = nullptr;
	const auto echoes = net::websocket::Listen(
		net::Endpoint::LoopbackIPv4(0),
		{.Open = {},
		 .Message = [&](
						auto id, auto payload, bool binary
					) { return echo->Send(id, payload, binary) == net::websocket::SendResult::Sent; },
		 .Close = {}}
	);
	REQUIRE(echoes != nullptr);
	echo = echoes.get();
	Peer front([&](Conversation &with) { fixtures::Relay(with, echoes->Local().Port); }, authority.Sign({}));

	ScriptNetwork network;
	std::string error;
	network.Authorities.push_back(authority.File);
	REQUIRE(network.Load(error));
	for (const uint16_t port : {plain.Port, secure.Port, stranger.Port})
		REQUIRE(game::AddDestination(network.Requests, "LocalHost:" + std::to_string(port), error));
	REQUIRE(network.WebSockets.AddDestination("localhost:" + std::to_string(front.Port), error));

	ecs::Store store{"requests"};
	scene::InstallServices(store);
	// Registers the script classes, the sockets' among them, as a program does.
	(void)script::ScriptClass();
	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfServer();
	network.Allow(limits);
	const auto runtime = script::MakeRuntime(store, language, limits);
	REQUIRE(runtime != nullptr);

	std::string source = language == Language::Luau ? R"(
		local http = game:GetService("HttpService")
		local plain, secure = "http://LOCALHOST:$PLAIN", "https://localhost:$SECURE"
		local function refused(what, url, options)
			local ok, why = pcall(function()
				options = options or {}
				options.Url = url
				return http:RequestAsync(options)
			end)
			assert(not ok and string.find(why, what, 1, true), tostring(why))
		end
		task.spawn(function()
			local every = buffer.create(256)
			for at = 0, 255 do buffer.writeu8(every, at, at) end
			local answer = http:RequestAsync({
				Url = secure .. "/echo?x=1", Method = "PUT", Headers = { ["X-Key"] = "k" }, Body = every,
			})
			assert(answer.Success and answer.StatusCode == 200 and answer.StatusMessage == "OK")
			assert(answer.Headers["x-twice"] == "a, b")
			assert(string.sub(answer.Body, 1, 17) == "PUT /echo?x=1 HTT")
			assert(string.find(answer.Body, "X-Key: k", 1, true))
			assert(string.sub(answer.Body, -256) == buffer.tostring(every))

			assert(string.sub(http:GetAsync(plain .. "/a"), 1, 6) == "GET /a")
			local posted = http:PostAsync(secure, "caf\u{e9}")
			assert(string.find(posted, "Content-Type: application/json", 1, true))
			assert(string.sub(posted, -5) == "caf\u{e9}")

			local missing = http:RequestAsync({ Url = plain .. "/missing" })
			assert(not missing.Success and missing.StatusCode == 404 and missing.Body == "nothing here")
			local moved = http:RequestAsync({ Url = secure .. "/moved" })
			assert(moved.StatusCode == 302 and moved.Headers.location == "http://127.0.0.1:1/elsewhere")

			refused("--http-request 127.0.0.2:$PLAIN", "http://127.0.0.2:$PLAIN/")
			refused("--http-request localhost:1", "https://localhost:1/")
			refused("authority this machine trusts", "https://localhost:$STRANGER/")
			refused("too long", plain .. "/silent", { Timeout = 0.3 })
			refused("line break", plain, { Headers = { A = "b\r\nHost: c" } })
			refused("set by the connection", plain, { Headers = { Host = "c" } })
			refused("the method must be", plain, { Method = "TRACE" })
			refused("takes no body", plain, { Body = "x" })
			workspace:SetAttribute("Requests", true)
		end)
		local socket = game:GetService("WebSocketService"):Connect("wss://localhost:$FRONT/")
		socket.Opened:Connect(function() socket:Send("over tls") end)
		socket.MessageReceived:Connect(function(data) workspace:SetAttribute("Socket", data) end)
		-- Never ends, and goes with the runtime.
		task.spawn(function() http:GetAsync(plain .. "/silent") end)
	)"
													: R"(
		const http = game.GetService("HttpService");
		const plain = "http://LOCALHOST:$PLAIN", secure = "https://localhost:$SECURE";
		const check = (truth, what) => { if (!truth) throw new Error(what); };
		const refused = async (what, url, options = {}) => {
			let why = "nothing was wrong";
			try { await http.RequestAsync({ ...options, Url: url }); } catch (error) { why = error.message; }
			check(why.includes(what), why);
		};
		(async () => {
			const every = Uint8Array.from({ length: 256 }, (_, at) => at);
			const answer = await http.RequestAsync({
				Url: secure + "/echo?x=1", Method: "PUT", Headers: { "X-Key": "k" }, Body: every, Binary: true,
			});
			check(answer.Success && answer.StatusCode === 200 && answer.StatusMessage === "OK", "status");
			check(answer.Headers["x-twice"] === "a, b", "headers");
			const body = new Uint8Array(answer.Body);
			check(String.fromCharCode(...body.slice(0, 17)) === "PUT /echo?x=1 HTT", "head");
			check(String.fromCharCode(...body).includes("X-Key: k"), "key");
			check(body.slice(-256).join() === every.join(), "bytes");

			check((await http.GetAsync(plain + "/a")).startsWith("GET /a"), "get");
			const posted = await http.PostAsync(secure, "caf\u00e9");
			check(posted.includes("Content-Type: application/json") && posted.endsWith("caf\u00e9"), posted);

			const missing = await http.RequestAsync({ Url: plain + "/missing" });
			check(!missing.Success && missing.StatusCode === 404 && missing.Body === "nothing here", "404");
			const moved = await http.RequestAsync({ Url: secure + "/moved" });
			check(moved.StatusCode === 302 && moved.Headers.location === "http://127.0.0.1:1/elsewhere", "302");

			await refused("--http-request 127.0.0.2:$PLAIN", "http://127.0.0.2:$PLAIN/");
			await refused("--http-request localhost:1", "https://localhost:1/");
			await refused("authority this machine trusts", "https://localhost:$STRANGER/");
			await refused("too long", plain + "/silent", { Timeout: 0.3 });
			await refused("line break", plain, { Headers: { A: "b\r\nHost: c" } });
			await refused("set by the connection", plain, { Headers: { Host: "c" } });
			await refused("the method must be", plain, { Method: "TRACE" });
			await refused("takes no body", plain, { Body: "x" });
			workspace.SetAttribute("Requests", true);
		})();
		const socket = game.GetService("WebSocketService").Connect("wss://localhost:$FRONT/");
		socket.Opened.Connect(() => socket.Send("over tls"));
		socket.MessageReceived.Connect((data) => workspace.SetAttribute("Socket", data));
		// Never ends, and goes with the runtime.
		http.GetAsync(plain + "/silent").catch(() => {});
	)";
	for (const auto &[name, port] : std::vector<std::pair<std::string, uint16_t>>{
			 {"$PLAIN", plain.Port},
			 {"$SECURE", secure.Port},
			 {"$STRANGER", stranger.Port},
			 {"$FRONT", front.Port}
		 })
		for (size_t at = source.find(name); at != std::string::npos; at = source.find(name))
			source.replace(at, name.size(), std::to_string(port));

	const bool ran = runtime->Run(source);
	INFO(runtime->LastError());
	REQUIRE(ran);
	const std::string done =
		language == Language::Luau
			? "assert(workspace:GetAttribute('Requests') and workspace:GetAttribute('Socket') == 'over tls')"
			: "if (!workspace.GetAttribute('Requests') || workspace.GetAttribute('Socket') !== 'over tls') "
			  "throw new Error('not yet');";
	const auto deadline = std::chrono::steady_clock::now() + 60s;
	bool finished = false;
	while (!finished && std::chrono::steady_clock::now() < deadline) {
		const bool beat = runtime->Heartbeat(1.0f / 60.0f);
		INFO(runtime->LastError());
		REQUIRE(beat);
		finished = runtime->Run(done);
		std::this_thread::sleep_for(1ms);
	}
	CHECK(finished);
}
