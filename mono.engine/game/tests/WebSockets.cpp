// The host's list of what scripts may open, and `WebSocketService` over real
// loopback sockets behind it, in both languages.

#include <engine/core/Arguments.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/Flags.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/WebSockets.hpp>
#include <engine/net/websocket/Client.hpp>
#include <engine/net/websocket/Server.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.game.websockets")
TEST_DEPENDS("engine.net.websocket")
TEST_DEPENDS("engine.scripthost.websocketservice")

namespace {
	using namespace engine;
	using namespace std::chrono_literals;
	using game::WebSocketAccess;
	using script::Language;
	using script::WebSocketEvent;
	using script::WebSocketHandle;
	using script::WebSocketSendResult;

	// Generous, because the machine that runs this may be busy.
	constexpr auto PATIENCE = 30s;

	bool Until(const std::function<bool()> &done) {
		const auto deadline = std::chrono::steady_clock::now() + PATIENCE;
		while (!done()) {
			if (std::chrono::steady_clock::now() > deadline) return false;
			std::this_thread::sleep_for(1ms);
		}
		return true;
	}

	WebSocketAccess Allow(
		const std::vector<std::string> &connect,
		const std::vector<std::string> &listen,
		const std::vector<std::string> &origins = {}
	) {
		WebSocketAccess access;
		std::string error;
		for (const std::string &one : connect)
			REQUIRE(access.AddDestination(one, error));
		for (const std::string &one : listen)
			REQUIRE(access.AddListener(one, error));
		for (const std::string &one : origins)
			REQUIRE(access.AddOrigin(one, error));
		return access;
	}

	// What a program does with its command line, in order.
	std::optional<WebSocketAccess> Launch(std::vector<std::string> line, std::string &error) {
		core::Flags::Reset();
		core::Arguments arguments("test", "test");
		core::Config::DeclareOptions(arguments);
		REQUIRE(game::DeclareWebSocketOptions(arguments));
		line.insert(line.begin(), "test");
		std::vector<char *> given;
		for (std::string &word : line)
			given.push_back(word.data());
		REQUIRE(arguments.Parse(static_cast<int>(given.size()), given.data()).Ok);
		game::ApplyWebSocketOptions(arguments);
		(void)core::Config::ApplyArguments(arguments);
		auto access = WebSocketAccess::FromFlags(error);
		core::Flags::Reset();
		return access;
	}

	std::span<const std::byte> AsBytes(std::string_view text) {
		return std::as_bytes(std::span(text));
	}

	struct World {
		ecs::Store Store{"sockets"};
		std::unique_ptr<script::Runtime> Runtime;
		Language Which;

		World(Language language, const WebSocketAccess &access, const game::WebSocketLimits &limits = {})
			: Which(language) {
			// Each Luau chunk has its own globals. What the chunks here share is
			// a module's table, read into locals before each and stored after.
			scene::InstallServices(Store);
			script::SourceCache sources;
			sources.Set(core::Name("Kit.luau"), "return {}");
			Store.SetResource(std::move(sources));
			const ecs::Entity kit = script::MakeModule(Store, "Kit.luau", "Kit");
			REQUIRE(Store.SetParent(kit, scene::WorkspaceOf(Store)));

			script::RuntimeLimits given;
			given.WebSockets = game::MakeWebSocketFactory(access, limits);
			Runtime = script::MakeRuntime(Store, language, given);
			REQUIRE(Runtime != nullptr);
			Run("sockets = game:GetService('WebSocketService') heard = {}",
				"globalThis.sockets = game.GetService('WebSocketService'); globalThis.heard = [];");
		}

		bool Try(const std::string &luau, const std::string &js) {
			if (Which == Language::JavaScript) return Runtime->Run(js);
			return Runtime->Run(
				"local kit = require(workspace.Kit) local sockets, heard, server = kit.sockets, kit.heard, "
				"kit.server " +
				luau + "\nkit.sockets, kit.heard, kit.server = sockets, heard, server"
			);
		}

		void Run(const std::string &luau, const std::string &js) {
			const bool ran = Try(luau, js);
			INFO(Runtime->LastError());
			REQUIRE(ran);
		}

		std::string Refusal(const std::string &luau, const std::string &js) {
			CHECK_FALSE(Try(luau, js));
			return Runtime->LastError();
		}

		// Beats until a script's condition holds.
		void Await(const std::string &luau, const std::string &js) {
			const bool came = Until([&] {
				const bool beat = Runtime->Heartbeat(1.0f / 60.0f);
				INFO(Runtime->LastError());
				REQUIRE(beat);
				return Try("assert(" + luau + ")", "if (!(" + js + ")) throw new Error('not yet');");
			});
			(void)Try("error(table.concat(heard, ' | '))", "throw new Error(heard.join(' | '));");
			INFO(Runtime->LastError());
			REQUIRE(came);
		}
	};
}

TEST_CASE("only the person running a program allows scripts a socket", "[game][websocket]") {
	std::string error;

	// Nothing said is nothing allowed, and then there is no maker of sockets.
	const auto none = Launch({}, error);
	REQUIRE(none);
	CHECK(none->IsEmpty());
	CHECK_FALSE(static_cast<bool>(game::MakeWebSocketFactory(*none)));

	// Every spelling, by option and by setting, and back out for another process.
	const auto access = Launch(
		{"--websocket-connect",
		 "Example.TEST:9001",
		 "--websocket-connect",
		 "localhost:*",
		 "--websocket-connect",
		 "[::1]:80",
		 "--websocket-listen",
		 "8080",
		 "--websocket-listen",
		 "0.0.0.0:0",
		 "--websocket-origin",
		 "https://example.test:8443",
		 "--flag",
		 "script.websocket-listen=[::1]:9000"},
		error
	);
	INFO(error);
	REQUIRE(access);
	const std::vector<std::string> spelled{
		"--websocket-connect=example.test:9001",
		"--websocket-connect=localhost:*",
		"--websocket-connect=[::1]:80",
		"--websocket-listen=127.0.0.1:8080",
		"--websocket-listen=0.0.0.0:0",
		"--websocket-listen=[::1]:9000",
		"--websocket-origin=https://example.test:8443",
	};
	CHECK(access->CommandLine() == spelled);
	const auto child = Launch(access->CommandLine(), error);
	REQUIRE(child);
	CHECK(child->CommandLine() == spelled);
	auto closed = none->CommandLine();
	closed.insert(closed.begin(), "--websocket-listen=8080");
	const auto narrowed = Launch(closed, error);
	REQUIRE(narrowed);
	CHECK(narrowed->IsEmpty());

	// A wrong entry stops the program rather than being skipped.
	for (const auto &[option, value] : std::vector<std::pair<std::string, std::string>>{
			 {"--websocket-connect", "example.test"},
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
		 }) {
		INFO(option << " " << value);
		error.clear();
		CHECK_FALSE(Launch({option, value}, error));
		CHECK(error.starts_with("script.websocket-"));
		CHECK(error.find(value) != std::string::npos);
	}
	CHECK_FALSE(Launch({"--websocket-listen", "80", "--websocket-listen", "0.0.0.0:80"}, error));
	CHECK(error.find("twice") != std::string::npos);
}

TEST_CASE("scripts talk over real sockets, in either language", "[game][websocket]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	CAPTURE(static_cast<int>(language));
	World world(language, Allow({"localhost:*", "127.0.0.1:9"}, {"0"}));

	// What is not on the list is refused by name, with the option that allows it.
	CHECK(
		world.Refusal("sockets:Connect('ws://127.0.0.1:80/')", "sockets.Connect('ws://127.0.0.1:80/')")
			.find("--websocket-connect 127.0.0.1:80") != std::string::npos
	);
	CHECK(
		world.Refusal("sockets:Connect('ws://[::1]:80/')", "sockets.Connect('ws://[::1]:80/')")
			.find("--websocket-connect [::1]:80") != std::string::npos
	);
	CHECK(
		world.Refusal("sockets:Listen(8080)", "sockets.Listen(8080)").find("--websocket-listen 8080") !=
		std::string::npos
	);

	world.Run(
		R"(
		server = sockets:Listen(0, { MaximumMessageBytes = 70000 })
		assert(server.Port > 0)
		server.ClientConnected:Connect(function(client)
			table.insert(heard, "in " .. client.Url)
			client.MessageReceived:Connect(function(data, binary)
				table.insert(heard, (binary and "bytes " or "words ") .. (binary and buffer.len(data) or #data))
				client:Send(data)
			end)
			client.Closed:Connect(function(code, reason, clean)
				table.insert(heard, "out " .. code .. " " .. reason .. " " .. tostring(clean))
			end)
		end)
		local socket = sockets:Connect("ws://LOCALHOST:" .. server.Port .. "/room?x=1")
		local words = "caf\u{e9} " .. string.rep("z", 60000)
		local bytes = buffer.create(256)
		for at = 0, 255 do buffer.writeu8(bytes, at, at) end
		local echoes = {}
		socket.Opened:Connect(function()
			assert(socket.RemoteAddress == "127.0.0.1:" .. server.Port)
			assert(socket:Send(words) and socket:Send(bytes) and socket:Send(""))
		end)
		socket.MessageReceived:Connect(function(data, binary)
			table.insert(echoes, data)
			if #echoes == 3 then
				assert(echoes[1] == words and buffer.tostring(echoes[2]) == buffer.tostring(bytes) and echoes[3] == "")
				table.insert(heard, "echoed")
				socket:Close(4000, "done")
			end
		end)
		socket.Closed:Connect(function(code, reason, clean)
			table.insert(heard, "closed " .. code .. " " .. reason .. " " .. tostring(clean))
		end)
	)",
		R"(
		globalThis.server = sockets.Listen(0, { MaximumMessageBytes: 70000 });
		if (!(server.Port > 0)) throw new Error("port");
		server.ClientConnected.Connect((client) => {
			heard.push("in " + client.Url);
			client.MessageReceived.Connect((data, binary) => {
				heard.push(binary ? "bytes " + data.byteLength : "words " + (data.length + (data.length ? 1 : 0)));
				client.Send(data);
			});
			client.Closed.Connect((code, reason, clean) => heard.push(`out ${code} ${reason} ${clean}`));
		});
		const socket = sockets.Connect(`ws://LOCALHOST:${server.Port}/room?x=1`);
		const words = "caf\u00e9 " + "z".repeat(60000);
		const bytes = Uint8Array.from({ length: 256 }, (_, at) => at);
		const echoes = [];
		socket.Opened.Connect(() => {
			if (socket.RemoteAddress !== "127.0.0.1:" + server.Port) throw new Error(socket.RemoteAddress);
			if (!socket.Send(words) || !socket.Send(bytes) || !socket.Send("")) throw new Error("send");
		});
		socket.MessageReceived.Connect((data, binary) => {
			echoes.push(data);
			if (echoes.length === 3) {
				const back = new Uint8Array(echoes[1]);
				if (echoes[0] !== words || back.join() !== bytes.join() || echoes[2] !== "") throw new Error("echo");
				heard.push("echoed");
				socket.Close(4000, "done");
			}
		});
		socket.Closed.Connect((code, reason, clean) => heard.push(`closed ${code} ${reason} ${clean}`));
	)"
	);
	world.Await("#heard == 7", "heard.length === 7");
	world.Run(
		R"(
		table.sort(heard)
		assert(table.concat(heard, "|") ==
			"bytes 256|closed 4000 done true|echoed|in /room?x=1|out 4000 done true|words 0|words 60006",
			table.concat(heard, "|"))
	)",
		R"(
		heard.sort();
		if (heard.join("|") !==
			"bytes 256|closed 4000 done true|echoed|in /room?x=1|out 4000 done true|words 0|words 60006")
			throw new Error(heard.join("|"));
	)"
	);

	// A message over the listener's limit, a port nobody listens on, and a
	// client's own timeout each say why. Closing the server ends its clients.
	world.Run(
		R"(
		table.clear(heard)
		local function watch(name, socket)
			socket.Error:Connect(function(message) table.insert(heard, name .. ": " .. message) end)
			socket.Closed:Connect(function(code) table.insert(heard, name .. " " .. code) end)
			return socket
		end
		local loud = watch("loud", sockets:Connect("ws://localhost:" .. server.Port))
		loud.Opened:Connect(function() loud:Send(string.rep("x", 70001)) end)
		watch("nobody", sockets:Connect("ws://127.0.0.1:9/"))
	)",
		R"(
		heard.length = 0;
		globalThis.watch = (name, socket) => {
			socket.Error.Connect((message) => heard.push(name + ": " + message));
			socket.Closed.Connect((code) => heard.push(name + " " + code));
			return socket;
		};
		const loud = watch("loud", sockets.Connect("ws://localhost:" + server.Port));
		loud.Opened.Connect(() => loud.Send("x".repeat(70001)));
		watch("nobody", sockets.Connect("ws://127.0.0.1:9/"));
	)"
	);
	world.Await(
		"table.find(heard, 'loud 1009') and table.find(heard, 'nobody 1006') and "
		"string.find(table.concat(heard), 'could not connect')",
		"heard.includes('loud 1009') && heard.includes('nobody 1006') && heard.join().includes('could not "
		"connect')"
	);
	world.Run(
		R"(
		table.clear(heard)
		local last = sockets:Connect("ws://localhost:" .. server.Port)
		last.Closed:Connect(function(code) table.insert(heard, "last " .. code) end)
	)",
		R"(
		heard.length = 0;
		const last = sockets.Connect("ws://localhost:" + server.Port);
		last.Closed.Connect((code) => heard.push("last " + code));
	)"
	);
	world.Await("heard[1] and string.sub(heard[1], 1, 2) == 'in'", "heard[0]?.startsWith('in')");
	world.Run("server:Close()", "server.Close();");
	world.Await("#heard == 3", "heard.length === 3");
	world.Run(
		"assert(table.find(heard, 'last 1001') and table.find(heard, 'out 1001 the server closed false'), "
		"table.concat(heard, '|'))",
		"if (!heard.includes('last 1001') || !heard.includes('out 1001 the server closed false')) "
		"throw new Error(heard.join('|'));"
	);

	// The runtime goes with a listener open and a connection half made.
	world.Run(
		"local final = sockets:Listen(0) sockets:Connect('ws://localhost:' .. final.Port)",
		"const final = sockets.Listen(0); sockets.Connect('ws://localhost:' + final.Port);"
	);
	world.Runtime.reset();
}

TEST_CASE("what peers can make a world hold is bounded", "[game][websocket]") {
	game::WebSocketLimits limits;
	limits.MaximumConnections = 3;
	limits.MaximumListeners = 2;
	limits.MaximumMessageBytes = 1000;
	limits.MaximumWaitingBytes = 20'000;
	limits.MaximumTotalWaitingBytes = 30'000;
	limits.ConnectTimeout = 20s;
	const auto bridge = game::MakeWebSocketFactory(Allow({"127.0.0.1:*"}, {"0"}), limits)();
	CHECK(bridge->MaximumMessageBytes() == 1000);

	std::string error;
	uint16_t port = 0;
	uint16_t other = 0;
	const WebSocketHandle server = bridge->Listen({}, port, error);
	INFO(error);
	REQUIRE(server != 0);
	const WebSocketHandle second = bridge->Listen({.MaximumMessageBytes = 1 << 20}, other, error);
	REQUIRE(second != 0);
	CHECK(bridge->Listen({}, other, error) == 0);
	CHECK(error.find("2 WebSocket servers") != std::string::npos);

	// Peers of somebody else's, each with what it was closed with.
	std::array<std::atomic<int>, 8> codes{};
	std::array<std::atomic<bool>, 8> open{};
	const auto peers = net::websocket::MakeClient({
		.Open =
			[&](auto id, const auto &) {
				open[id] = true;
				return true;
			},
		.Message = {},
		.Close = [&](auto id, const auto &info) { codes[id] = info.Code; },
	});
	const auto dial = [&] {
		const auto id = peers->Connect({.Host = "127.0.0.1", .Port = port});
		REQUIRE(id != 0);
		REQUIRE(Until([&] { return open[id].load(); }));
		return id;
	};

	// Nobody takes anything, as when a world is paused. The one that floods is
	// closed, and the quiet one is still heard.
	const auto flood = dial();
	const auto quiet = dial();
	const std::string block(1000, 'f');
	REQUIRE(Until([&] {
		(void)peers->Send(flood, AsBytes(block));
		return codes[flood] != 0;
	}));
	CHECK(codes[flood] == net::websocket::close::TRY_AGAIN_LATER);
	CHECK(peers->Send(quiet, AsBytes("still here")) == net::websocket::SendResult::Sent);

	std::vector<WebSocketEvent> events;
	const auto count = [&](WebSocketEvent::Kind kind) {
		return std::ranges::count(events, kind, &WebSocketEvent::What);
	};
	size_t most = 0;
	REQUIRE(Until([&] {
		bridge->Take(events);
		if (most == 0)
			for (const WebSocketEvent &event : events)
				most += event.Data.size();
		return std::ranges::any_of(events, [](const auto &event) { return event.Data == "still here"; });
	}));
	CHECK((most > 10'000 && most <= limits.MaximumWaitingBytes));
	REQUIRE(count(WebSocketEvent::Kind::Accepted) == 2);
	CHECK(count(WebSocketEvent::Kind::Closed) == 1);
	CHECK(std::ranges::find(events, WebSocketEvent::Kind::Closed, &WebSocketEvent::What)->Code == 1013);
	const WebSocketHandle heard = std::ranges::find(events, "still here", &WebSocketEvent::Data)->Socket;
	CHECK(events.front().Server == server);

	// Sends are held to the same limits, whichever end asked for the socket.
	CHECK(bridge->Send(heard, AsBytes(std::string(1001, 'x')), false) == WebSocketSendResult::TooLarge);
	CHECK(bridge->Send(heard, AsBytes("\xFF"), false) == WebSocketSendResult::InvalidText);
	CHECK(bridge->Send(heard + 100, AsBytes("x"), false) == WebSocketSendResult::NotOpen);

	// Outbound connections and clients share one count. A peer past it is told.
	const auto connect = [&] {
		return bridge->Connect({.Host = "127.0.0.1", .Port = port, .TimeoutSeconds = 3600}, error);
	};
	REQUIRE(connect() != 0);
	events.clear();
	REQUIRE(Until([&] {
		bridge->Take(events);
		return count(WebSocketEvent::Kind::Opened) == 1 && count(WebSocketEvent::Kind::Accepted) == 1;
	}));
	CHECK(connect() == 0);
	CHECK(error.find("3 WebSocket connections") != std::string::npos);
	const auto extra = dial();
	REQUIRE(Until([&] { return codes[extra] != 0; }));
	CHECK(codes[extra] == net::websocket::close::TRY_AGAIN_LATER);

	// Closing the server reports each client once and nothing after.
	events.clear();
	bridge->CloseServer(server);
	bridge->CloseServer(server);
	bridge->Take(events);
	const auto ended = [&](const WebSocketEvent &event) {
		return event.What == WebSocketEvent::Kind::Closed && event.Socket == heard && event.Code == 1001;
	};
	CHECK(std::ranges::count_if(events, ended) == 1);
	CHECK(bridge->Send(heard, AsBytes("x"), false) == WebSocketSendResult::NotOpen);
	REQUIRE(Until([&] { return codes[quiet] != 0; }));
	CHECK(codes[quiet] == net::websocket::close::GOING_AWAY);

	// There is room for a third listener again.
	CHECK(bridge->Listen({}, other, error) != 0);
}
