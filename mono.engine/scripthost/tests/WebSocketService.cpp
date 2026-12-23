// `WebSocketService` in both languages over a bridge this file plays by hand,
// so that what arrives and when is the test's choice. The real sockets behind
// the real policy are `engine.game.websockets`.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/WebSockets.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scripthost.websocketservice")
TEST_DEPENDS("engine.script.instanceshim")

namespace {
	using namespace engine;
	using script::Language;
	using script::WebSocketEvent;
	using script::WebSocketHandle;
	using script::WebSocketSendResult;

	// What scripts asked of the bridge, and what it will say next.
	struct Wire {
		std::vector<script::WebSocketConnect> Connects;
		std::vector<script::WebSocketListen> Listens;
		std::vector<std::string> Calls;
		std::vector<WebSocketEvent> Arriving;
		WebSocketSendResult Answer = WebSocketSendResult::Sent;
		WebSocketHandle Next = 1;
		int Alive = 0;
	};

	class PlayedBridge final : public script::WebSocketBridge {
	  public:
		explicit PlayedBridge(std::shared_ptr<Wire> wire) : Line(std::move(wire)) {
			Line->Alive++;
		}
		~PlayedBridge() override {
			Line->Alive--;
		}

		size_t MaximumMessageBytes() const override {
			return 100'000;
		}

		WebSocketHandle Connect(const script::WebSocketConnect &request, std::string &error) override {
			if (request.Host == "forbidden") {
				error = "'forbidden:80' is not on the list";
				return 0;
			}
			Line->Connects.push_back(request);
			return Line->Next++;
		}

		WebSocketHandle
		Listen(const script::WebSocketListen &request, uint16_t &port, std::string &error) override {
			if (request.Port == 81) {
				error = "port 81 is not on the list";
				return 0;
			}
			Line->Listens.push_back(request);
			port = request.Port == 0 ? 40000 : request.Port;
			return Line->Next++;
		}

		WebSocketSendResult
		Send(WebSocketHandle socket, std::span<const std::byte> payload, bool binary) override {
			if (Line->Answer != WebSocketSendResult::Sent) return Line->Answer;
			const std::string text(reinterpret_cast<const char *>(payload.data()), payload.size());
			Line->Calls.push_back("send " + std::to_string(socket) + (binary ? " binary " : " text ") + text);
			return WebSocketSendResult::Sent;
		}

		void Close(WebSocketHandle socket, uint16_t code, std::string_view reason) override {
			Line->Calls.push_back(
				"close " + std::to_string(socket) + " " + std::to_string(code) + " " + std::string(reason)
			);
		}

		void CloseServer(WebSocketHandle server) override {
			Line->Calls.push_back("stop " + std::to_string(server));
		}

		void Take(std::vector<WebSocketEvent> &into) override {
			for (WebSocketEvent &event : Line->Arriving)
				into.push_back(std::move(event));
			Line->Arriving.clear();
		}

	  private:
		std::shared_ptr<Wire> Line;
	};

	struct World {
		std::shared_ptr<Wire> Line = std::make_shared<Wire>();
		ecs::Store Store{"sockets"};
		std::unique_ptr<script::Runtime> Runtime;
		Language Which;

		explicit World(
			Language language, bool allowed = true, script::HostRole role = script::HostRole::OfServer()
		)
			: Which(language) {
			// Each Luau chunk has its own globals. What the chunks here share is
			// a module's table, read into locals before each and stored after.
			scene::InstallServices(Store);
			script::SourceCache sources;
			sources.Set(core::Name("Kit.luau"), "return {}");
			Store.SetResource(std::move(sources));
			const ecs::Entity kit = script::MakeModule(Store, "Kit.luau", "Kit");
			REQUIRE(Store.SetParent(kit, scene::WorkspaceOf(Store)));

			script::RuntimeLimits limits;
			limits.Role = role;
			if (allowed) limits.WebSockets = [line = Line] { return std::make_unique<PlayedBridge>(line); };
			Runtime = script::MakeRuntime(Store, language, limits);
			REQUIRE(Runtime != nullptr);
			Run("local lines = {} heard = lines note = function(...) local words = {...} "
				"for i, word in words do words[i] = tostring(word) end "
				"table.insert(lines, table.concat(words, ' ')) end",
				"globalThis.heard = []; globalThis.note = (...words) => heard.push(words.join(' '));");
		}

		std::string Whole(const std::string &luau, const std::string &js) const {
			if (Which == Language::JavaScript) return js;
			const std::string names = "heard, note, sockets, socket, server, first, busy";
			const std::string kept =
				"kit.heard, kit.note, kit.sockets, kit.socket, kit.server, kit.first, kit.busy";
			return "local kit = require(workspace.Kit) local " + names + " = " + kept + " " + luau + "\n" +
				   kept + " = " + names;
		}

		void Run(const std::string &luau, const std::string &js) {
			const std::string source = Whole(luau, js);
			INFO(source);
			const bool ran = Runtime->Run(source);
			INFO(Runtime->LastError());
			REQUIRE(ran);
		}

		std::string Refusal(const std::string &luau, const std::string &js) {
			const std::string source = Whole(luau, js);
			INFO(source);
			CHECK_FALSE(Runtime->Run(source));
			return Runtime->LastError();
		}

		void Beat(std::vector<WebSocketEvent> events = {}) {
			for (WebSocketEvent &event : events)
				Line->Arriving.push_back(std::move(event));
			const bool beat = Runtime->Heartbeat(1.0f / 60.0f);
			INFO(Runtime->LastError());
			REQUIRE(beat);
		}

		// Checks what the scripts noted, in order, and forgets it.
		void Expect(const std::string &lines) {
			Run("local all = table.concat(heard, '\\n'); table.clear(heard) assert(all == [==[" + lines +
					"]==], all)",
				"{ const all = heard.join('\\n'); heard.length = 0; if (all !== `" + lines +
					"`) throw new Error(all); }");
		}
	};

	WebSocketEvent Message(WebSocketHandle socket, std::string data, bool binary) {
		return {
			.What = WebSocketEvent::Kind::Message, .Socket = socket, .Data = std::move(data), .Binary = binary
		};
	}
}

TEST_CASE("a script connects, talks both ways and hears the end, in either language", "[script][websocket]") {
	World world(GENERATE(Language::Luau, Language::JavaScript));
	Wire &line = *world.Line;

	world.Run(
		R"(
		sockets = game:GetService("WebSocketService")
		socket = sockets:Connect("WS://Example.test:9001/chat?room=1", { ConnectTimeout = 2.5, MaximumMessageBytes = 5000 })
		assert(socket:IsA("WebSocket") and socket.Url == "WS://Example.test:9001/chat?room=1")
		assert(socket.State == Enum.WebSocketState.Connecting and socket.RemoteAddress == "")
		assert(socket.Parent == nil and socket:Send("early") == true)
		assert(not pcall(function() socket.State = Enum.WebSocketState.Open end))
		assert(not pcall(function() Instance.new("WebSocket") end))
		socket.Opened:Connect(function() note("opened", socket.State.Name, socket.RemoteAddress) end)
		socket.MessageReceived:Connect(function(data, binary)
			if binary then
				note("binary", buffer.len(data), buffer.readu8(data, 0), buffer.readu8(data, 1))
			else
				note("text", type(data), data)
			end
		end)
		socket.Error:Connect(function(message) note("error", message, socket.State.Name) end)
		socket.Closed:Connect(function(code, reason, clean) note("closed", code, reason, clean, socket.State.Name) end)
	)",
		R"(
		globalThis.sockets = game.GetService("WebSocketService");
		globalThis.socket = sockets.Connect("WS://Example.test:9001/chat?room=1", { ConnectTimeout: 2.5, MaximumMessageBytes: 5000 });
		const need = (truth, why) => { if (!truth) throw new Error(why); };
		need(socket.IsA("WebSocket") && socket.Url === "WS://Example.test:9001/chat?room=1", "url");
		need(socket.State === Enum.WebSocketState.Connecting && socket.RemoteAddress === "", "state");
		need(!socket.Parent && socket.Send("early") === true, "send");
		const refuses = (body) => { try { body(); return false; } catch { return true; } };
		need(refuses(() => { "use strict"; socket.State = Enum.WebSocketState.Open; }), "state is read-only");
		need(refuses(() => Instance.new("WebSocket")), "not creatable");
		socket.Opened.Connect(() => note("opened", socket.State.Name, socket.RemoteAddress));
		socket.MessageReceived.Connect((data, binary) => {
			if (binary) {
				const bytes = new Uint8Array(data);
				note("binary", bytes.length, bytes[0], bytes[1]);
			} else {
				note("text", typeof data, data);
			}
		});
		socket.Error.Connect((message) => note("error", message, socket.State.Name));
		socket.Closed.Connect((code, reason, clean) => note("closed", code, reason, clean, socket.State.Name));
	)"
	);
	REQUIRE(line.Connects.size() == 1);
	CHECK(line.Connects[0].Host == "Example.test");
	CHECK(line.Connects[0].Port == 9001);
	CHECK(line.Connects[0].Target == "/chat?room=1");
	CHECK(line.Connects[0].TimeoutSeconds == 2.5);
	CHECK(line.Connects[0].MaximumMessageBytes == 5000);

	// Nothing is heard until a beat, and then all of it in order.
	line.Arriving = {
		{.What = WebSocketEvent::Kind::Opened, .Socket = 1, .Remote = "10.0.0.1:9001"},
		Message(1, "caf\xC3\xA9", false),
		Message(1, std::string("\x00\xFF", 2), true),
		Message(1, "", false),
	};
	world.Expect("");
	world.Beat();
	world.Expect("opened Open 10.0.0.1:9001\ntext string caf\xC3\xA9\nbinary 2 0 255\ntext string ");

	// Text and bytes, and either sent as the other.
	line.Calls.clear();
	world.Run(
		R"(
		local bytes = buffer.create(2) buffer.writeu8(bytes, 0, 0) buffer.writeu8(bytes, 1, 65)
		assert(socket:Send("caf\u{e9}") and socket:Send(bytes) and socket:Send("raw", true))
		assert(socket:Send(buffer.fromstring("words"), false))
	)",
		R"(
		const bytes = new Uint8Array([0, 65]);
		const words = new Uint8Array([119, 111, 114, 100, 115]);
		if (!socket.Send("caf\u00e9") || !socket.Send(bytes.buffer) || !socket.Send("raw", true)) throw new Error("send");
		if (!socket.Send(words, false)) throw new Error("send words");
	)"
	);
	CHECK(
		line.Calls == std::vector<std::string>{
						  "send 1 text caf\xC3\xA9",
						  std::string("send 1 binary \0A", 16),
						  "send 1 binary raw",
						  "send 1 text words",
					  }
	);
	CHECK(world.Refusal("socket:Send(5)", "socket.Send(5)").find("uffer") != std::string::npos);
	CHECK(
		world.Refusal("socket:Send(string.rep('x', 100001))", "socket.Send('x'.repeat(100001))")
			.find("too large") != std::string::npos
	);
	line.Answer = WebSocketSendResult::InvalidText;
	CHECK(world.Refusal("socket:Send('x')", "socket.Send('x')").find("UTF-8") != std::string::npos);
	line.Answer = WebSocketSendResult::TooLarge;
	CHECK(world.Refusal("socket:Send('x')", "socket.Send('x')").find("Maximum") != std::string::npos);
	line.Answer = WebSocketSendResult::NotOpen;
	world.Run("assert(socket:Send('x') == false)", "if (socket.Send('x') !== false) throw new Error();");
	line.Answer = WebSocketSendResult::Sent;

	// A failure is an `Error` and then a `Closed`, both showing the new state.
	world.Beat({{.What = WebSocketEvent::Kind::Closed, .Socket = 1, .Code = 1006, .Error = "lost"}});
	world.Expect("error lost Closed\nclosed 1006  false Closed");
	line.Calls.clear();
	world.Run(
		"assert(socket:Send('late') == false) socket:Close()",
		"if (socket.Send('late') !== false) throw new Error(); socket.Close();"
	);
	CHECK(line.Calls.empty());

	// A script's own close: what was already on its way is not delivered, and
	// how the peer took it is not an error.
	world.Run(
		R"(
		local second = sockets:Connect("wss://[::1]")
		second.MessageReceived:Connect(function() note("late message") end)
		second.Error:Connect(function() note("late error") end)
		second.Closed:Once(function(code) note("second closed", code) end)
		second:Close(4001, "enough") second:Close(4002)
		assert(second.State == Enum.WebSocketState.Closing)
	)",
		R"(
		const second = sockets.Connect("wss://[::1]");
		second.MessageReceived.Connect(() => note("late message"));
		second.Error.Connect(() => note("late error"));
		second.Closed.Once((code) => note("second closed", code));
		second.Close(4001, "enough"); second.Close(4002);
		if (second.State !== Enum.WebSocketState.Closing) throw new Error(String(second.State));
	)"
	);
	CHECK(line.Calls == std::vector<std::string>{"close 2 4001 enough"});
	CHECK((line.Connects[1].Host == "::1" && line.Connects[1].Port == 443 && line.Connects[1].Target == "/"));
	CHECK((line.Connects[1].Secure && !line.Connects[0].Secure));
	world.Beat(
		{Message(2, "x", false),
		 {.What = WebSocketEvent::Kind::Closed, .Socket = 2, .Code = 1006, .Error = "never opened"}}
	);
	world.Expect("second closed 1006");
}

TEST_CASE("a script listens, and each client is a socket, in either language", "[script][websocket]") {
	World world(GENERATE(Language::Luau, Language::JavaScript));
	Wire &line = *world.Line;
	world.Run(
		R"(
		sockets = game:GetService("WebSocketService")
		server = sockets:Listen(0, { MaximumClients = 3, MaximumMessageBytes = 100 })
		assert(server:IsA("WebSocketServer") and server.Port == 40000)
		server.ClientConnected:Connect(function(client)
			note("client", client.Url, client.RemoteAddress, client.State.Name)
			client.MessageReceived:Connect(function(data) client:Send("re: " .. data) end)
			client.Closed:Connect(function(code, reason, clean) note("left", code, reason, clean) end)
		end)
	)",
		R"(
		globalThis.sockets = game.GetService("WebSocketService");
		globalThis.server = sockets.Listen(0, { MaximumClients: 3, MaximumMessageBytes: 100 });
		if (!server.IsA("WebSocketServer") || server.Port !== 40000) throw new Error("port");
		server.ClientConnected.Connect((client) => {
			note("client", client.Url, client.RemoteAddress, client.State.Name);
			client.MessageReceived.Connect((data) => client.Send("re: " + data));
			client.Closed.Connect((code, reason, clean) => note("left", code, reason, clean));
		});
	)"
	);
	REQUIRE(line.Listens.size() == 1);
	CHECK(line.Listens[0].MaximumClients == 3);
	CHECK(line.Listens[0].MaximumMessageBytes == 100);

	const auto accepted = [](WebSocketHandle socket) {
		return WebSocketEvent{
			.What = WebSocketEvent::Kind::Accepted,
			.Socket = socket,
			.Server = 1,
			.Remote = "127.0.0.1:" + std::to_string(socket),
			.Target = "/room"
		};
	};
	// A client that spoke in the beat it arrived in is heard, because its
	// handler was connected before its message was delivered.
	world.Beat({accepted(10), Message(10, "a", false), accepted(11), Message(11, "b", false)});
	world.Expect("client /room 127.0.0.1:10 Open\nclient /room 127.0.0.1:11 Open");
	CHECK(line.Calls == std::vector<std::string>{"send 10 text re: a", "send 11 text re: b"});
	line.Calls.clear();

	// Closing the server ends its clients, each of which still says so. One
	// that was let in at that moment is turned away.
	world.Beat(
		{{.What = WebSocketEvent::Kind::Closed, .Socket = 11, .Code = 1000, .Reason = "bye", .Clean = true}}
	);
	world.Run(
		"server:Close() assert(server.Port == 0) server:Close()",
		"server.Close(); if (server.Port !== 0) throw new Error(); server.Close();"
	);
	world.Beat(
		{accepted(12),
		 {.What = WebSocketEvent::Kind::Closed, .Socket = 10, .Code = 1001, .Reason = "the server closed"}}
	);
	world.Expect("left 1000 bye true\nleft 1001 the server closed false");
	CHECK(line.Calls == std::vector<std::string>{"stop 1", "close 12 1001 the server closed"});

	// A destroyed socket and a destroyed server are closed at the next beat, and
	// closed instances past the limit are taken away, oldest first.
	line.Calls.clear();
	world.Run(
		R"(
		local gone = sockets:Connect("ws://a/") gone:Destroy()
		local stopped = sockets:Listen(5) stopped:Destroy()
		first = sockets:Connect("ws://a/") first.Name = "First"
		first.Closed:Connect(function() end)
	)",
		R"(
		const gone = sockets.Connect("ws://a/"); gone.Destroy();
		const stopped = sockets.Listen(5); stopped.Destroy();
		globalThis.first = sockets.Connect("ws://a/"); first.Name = "First";
		first.Closed.Connect(() => {});
	)"
	);
	const WebSocketHandle last = line.Next - 1;
	world.Beat();
	CHECK(
		line.Calls == std::vector<std::string>{
						  "close " + std::to_string(last - 2) + " 1001 the socket was destroyed",
						  "stop " + std::to_string(last - 1),
					  }
	);
	world.Run("busy = sockets:Listen(6)", "globalThis.busy = sockets.Listen(6);");
	world.Beat({{.What = WebSocketEvent::Kind::Closed, .Socket = last, .Code = 1000, .Clean = true}});
	CHECK(world.Store.FindFirstRoot("First") != ecs::NULL_ENTITY);
	std::vector<WebSocketEvent> crowd;
	for (WebSocketHandle visitor = 1000; visitor < 1000 + script::MAXIMUM_CLOSED_WEBSOCKETS; visitor++) {
		crowd.push_back(accepted(visitor));
		crowd.back().Server = last + 1;
		crowd.push_back(
			{.What = WebSocketEvent::Kind::Closed, .Socket = visitor, .Code = 1000, .Clean = true}
		);
	}
	world.Beat(std::move(crowd));
	CHECK(world.Store.FindFirstRoot("First") == ecs::NULL_ENTITY);
	size_t held = 0;
	world.Store.Each<const script::WebSocket>([&](ecs::Entity, const script::WebSocket &) { held++; });
	CHECK(held == script::MAXIMUM_CLOSED_WEBSOCKETS);

	// The bridge goes with the runtime, and is made once.
	CHECK(line.Alive == 1);
	world.Runtime.reset();
	CHECK(line.Alive == 0);
}

TEST_CASE("a socket closes with the script that opened it", "[script][websocket]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	World world(language);
	Wire &line = *world.Line;
	const bool luau = language == Language::Luau;
	const auto start = [&](const char *name) {
		const ecs::Entity instance = world.Store.CreateInstance(script::ScriptClass(), name);
		const std::string path = std::string(name) + (luau ? ".luau" : ".js");
		world.Store.ResourceMutable<script::SourceCache>()->Set(
			core::Name(path),
			luau ? "local s = game:GetService('WebSocketService') s:Connect('ws://a/') s:Listen(7)"
				 : "const s = game.GetService('WebSocketService'); s.Connect('ws://a/'); s.Listen(7);"
		);
		script::SetSourcePath(world.Store, instance, core::Name(path));
		const bool ran = world.Runtime->RunInstance(instance);
		INFO(world.Runtime->LastError());
		REQUIRE(ran);
		return instance;
	};
	const ecs::Entity stopped = start("Stopped");
	const ecs::Entity destroyed = start("Destroyed");
	(void)start("Kept");
	world.Beat();
	CHECK(line.Calls.empty());
	world.Runtime->StopScript(stopped);
	CHECK(line.Calls == std::vector<std::string>{"close 1 1001 the script stopped", "stop 2"});
	line.Calls.clear();
	world.Store.DestroyInstance(destroyed);
	world.Beat();
	CHECK(line.Calls == std::vector<std::string>{"close 3 1001 the script stopped", "stop 4"});
}

TEST_CASE("a socket a host did not allow is refused with the reason", "[script][websocket]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	const std::string luauService = "game:GetService('WebSocketService')";
	const std::string jsService = "game.GetService('WebSocketService')";
	{
		// The default: no bridge at all.
		World world(language, false);
		for (const char *call : {"Connect('ws://127.0.0.1:1/')", "Listen(0)"}) {
			const std::string why = world.Refusal(luauService + ":" + call, jsService + "." + call);
			CHECK(why.find("this host allows no WebSockets") != std::string::npos);
			CHECK(why.find("--websocket-") != std::string::npos);
		}
		world.Beat();
		size_t held = 0;
		world.Store.Each<const script::WebSocket>([&](ecs::Entity, const script::WebSocket &) { held++; });
		CHECK(held == 0);
	}

	// A player's machine opens none, even when its host passes the bridge. A
	// single-player run is one too.
	for (const script::HostRole role : {script::HostRole::OfClient(), script::HostRole::OfBoth()}) {
		World client(language, true, role);
		for (const char *call : {"Connect('ws://127.0.0.1:1/')", "Listen(0)"}) {
			const std::string why = client.Refusal(luauService + ":" + call, jsService + "." + call);
			CHECK(why.find("only a server's scripts have WebSockets") != std::string::npos);
		}
		client.Beat();
		CHECK((client.Line->Alive == 0 && client.Line->Connects.empty() && client.Line->Listens.empty()));
	}

	World world(language);
	struct Refused {
		const char *Call;
		const char *Why;
	};
	for (const Refused &one : std::vector<Refused>{
			 {"Connect('ws://forbidden/')", "'forbidden:80' is not on the list"},
			 {"Listen(81)", "port 81 is not on the list"},
			 {"Connect('http://example.test/')", "starts with ws:// or wss://"},
			 {"Connect('example.test')", "starts with ws:// or wss://"},
			 {"Connect('ws:///path')", "names no host"},
			 {"Connect('ws://user:pw@example.test/')", "user name"},
			 {"Connect('ws://example.test/#part')", "#fragment"},
			 {"Connect('ws://example.test:0/')", "port"},
			 {"Connect('ws://example.test:99999/')", "port"},
			 {"Connect('ws://example.test:/')", "port"},
			 {"Connect('ws://[::1/')", "closing ]"},
			 {"Connect('ws://[name]/')", "IPv6"},
			 {"Connect('ws://[::1]x/')", "does not follow"},
			 {"Listen(-1)", "whole number"},
			 {"Listen(80.5)", "whole number"},
			 {"Listen(65536)", "whole number"},
		 }) {
		INFO(one.Call);
		const std::string why = world.Refusal(luauService + ":" + one.Call, jsService + "." + one.Call);
		INFO(why);
		CHECK(why.find(one.Why) != std::string::npos);
	}
	CHECK(
		world
			.Refusal(
				luauService + ":Listen(1, { MaxClients = 2 })", jsService + ".Listen(1, { MaxClients: 2 })"
			)
			.find("no option 'MaxClients'") != std::string::npos
	);
	CHECK(
		world
			.Refusal(
				luauService + ":Connect('ws://a/', { ConnectTimeout = 0 })",
				jsService + ".Connect('ws://a/', { ConnectTimeout: 0 })"
			)
			.find("ConnectTimeout") != std::string::npos
	);
	CHECK(
		world.Refusal(luauService + ":Connect('ws://a/', 5)", jsService + ".Connect('ws://a/', 5)")
			.find("options") != std::string::npos
	);
	CHECK((world.Line->Connects.empty() && world.Line->Listens.empty()));
	CHECK(
		world
			.Refusal(
				luauService + ":Connect('ws://a/'):Close(1001)", jsService + ".Connect('ws://a/').Close(1001)"
			)
			.find("3000 to 4999") != std::string::npos
	);
}
