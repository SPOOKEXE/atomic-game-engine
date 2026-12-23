// A game's scripts over WebSockets, on a real server process that was started
// with sockets allowed, on one that was not, and in a replay.
//
// The test plays the outside world: a WebSocket server the script connects to,
// and a client of the server the script opens.

#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/websocket/Client.hpp>
#include <engine/net/websocket/Server.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Recording.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <server/Server.hpp>
#include <span>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("server.e2e.script-websockets")
TEST_TIER("e2e")
TEST_DEPENDS("engine.game.websockets")
TEST_DEPENDS("server.host")

namespace {
	using namespace engine;
	namespace websocket = engine::net::websocket;

	// A server process may take most of a minute to start on a busy machine.
	constexpr auto PATIENCE = std::chrono::seconds(240);

	// Echoes what each client says, and tells the test's server its own port,
	// what it was refused, and who left.
	constexpr const char *LUAU = R"(
local sockets = game:GetService("WebSocketService")
local server = sockets:Listen(0)
local report = sockets:Connect("ws://localhost:$PORT/report")
server.ClientConnected:Connect(function(client)
	client.MessageReceived:Connect(function(data, binary)
		client:Send(data)
	end)
	client.Closed:Connect(function(code, reason, clean)
		report:Send(`left {code} {reason} {clean}`)
	end)
end)
report.Opened:Connect(function()
	local ok, why = pcall(function()
		sockets:Connect("ws://127.0.0.1:$PORT/")
	end)
	report:Send("port " .. server.Port)
	report:Send(`{ok} {why}`)
end)
report.MessageReceived:Connect(function(data, binary)
	if binary then
		report:Send(data)
	else
		report:Close(4001, data)
	end
end)
)";

	constexpr const char *JAVASCRIPT = R"(
const sockets = game.GetService("WebSocketService");
const server = sockets.Listen(0);
const report = sockets.Connect("ws://localhost:$PORT/report");
server.ClientConnected.Connect((client) => {
	client.MessageReceived.Connect((data) => client.Send(data));
	client.Closed.Connect((code, reason, clean) => report.Send(`left ${code} ${reason} ${clean}`));
});
report.Opened.Connect(() => {
	let why = "true";
	try {
		sockets.Connect("ws://127.0.0.1:$PORT/");
	} catch (error) {
		why = "false " + error;
	}
	report.Send("port " + server.Port);
	report.Send(why);
});
report.MessageReceived.Connect((data, binary) => {
	if (binary) report.Send(data);
	else report.Close(4001, data);
});
)";

	// A scene that fails to start ends its server, so the way this one ends says
	// which answer it got.
	constexpr const char *REFUSED = R"(
local ok, why = pcall(function()
	game:GetService("WebSocketService"):Connect("ws://localhost:$PORT/")
end)
if not ok and string.find(tostring(why), "allows no WebSockets", 1, true) then
	error("refused, as this test wants")
end
)";

	constexpr const char *LISTENING = R"(
local ok, why = pcall(function()
	return game:GetService("WebSocketService"):Listen(0).Port > 0
end)
workspace:SetAttribute("Answer", tostring(ok) .. " " .. tostring(why))
task.spawn(function()
	local _, refusal = pcall(function()
		return game:GetService("HttpService"):GetAsync("http://localhost:1/")
	end)
	workspace:SetAttribute("Request", tostring(refusal))
end)
)";

	std::filesystem::path ServerProgram() {
		return core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
	}

	std::span<const std::byte> AsBytes(std::string_view text) {
		return std::as_bytes(std::span(text));
	}

	// What one end heard, by connection.
	struct Desk {
		std::mutex Guard;
		std::condition_variable Changed;
		std::vector<std::pair<websocket::ConnectionId, std::string>> Opened;
		std::map<websocket::ConnectionId, std::vector<std::string>> Said;
		std::map<websocket::ConnectionId, websocket::CloseInfo> Closed;

		websocket::Callbacks Handlers() {
			return {
				.Open =
					[this](auto id, const auto &info) {
						const std::lock_guard lock(Guard);
						Opened.emplace_back(id, info.Target);
						Changed.notify_all();
						return true;
					},
				.Message =
					[this](auto id, auto payload, bool binary) {
						const std::lock_guard lock(Guard);
						Said[id].push_back(
							(binary ? "bytes " : "words ") +
							std::string(reinterpret_cast<const char *>(payload.data()), payload.size())
						);
						Changed.notify_all();
						return true;
					},
				.Close =
					[this](auto id, const auto &info) {
						const std::lock_guard lock(Guard);
						Closed.emplace(id, info);
						Changed.notify_all();
					},
			};
		}

		// Waits for `done`, or for the process that should bring it to end.
		bool Wait(parallel::Process &process, const std::function<bool()> &done) {
			const auto deadline = std::chrono::steady_clock::now() + PATIENCE;
			std::unique_lock lock(Guard);
			while (!done()) {
				if (std::chrono::steady_clock::now() > deadline || !process.Poll().Alive()) return done();
				Changed.wait_for(lock, std::chrono::milliseconds(100));
			}
			return true;
		}
	};

	std::filesystem::path
	WriteScene(const std::filesystem::path &path, std::string source, uint16_t port = 0) {
		for (size_t at = source.find("$PORT"); at != std::string::npos; at = source.find("$PORT"))
			source.replace(at, 5, std::to_string(port));
		std::ofstream(path) << source;
		return path;
	}

	std::string AnswerOf(server::Server &host, const char *name = "Answer") {
		std::string answer;
		host.Worlds().Enter(host.Primary(), [&](ecs::Store &store) {
			ecs::AttributeValue value;
			if (ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name(name), value))
				answer = value.String;
		});
		return answer;
	}
}

TEST_CASE("a server process lets its game talk over websockets when told to", "[server][websocket]") {
	if (!std::filesystem::exists(ServerProgram())) {
		SKIP("the server program was not built into this preset");
	}
	const auto directory = std::filesystem::temp_directory_path() / "server-e2e-script-websockets";
	std::filesystem::create_directories(directory);

	Desk desk;
	const auto outside = websocket::Listen(net::Endpoint::LoopbackIPv4(0), desk.Handlers());
	REQUIRE(outside != nullptr);
	const uint16_t port = outside->Local().Port;
	std::string every;
	for (int value = 0; value < 256; value++)
		every += static_cast<char>(value);

	// The Luau game has a second world in a host process, which has to be told
	// what is allowed too.
	for (const bool luau : {true, false}) {
		CAPTURE(luau);
		const auto scene =
			WriteScene(directory / (luau ? "game.luau" : "game.js"), luau ? LUAU : JAVASCRIPT, port);
		std::vector<std::string> line{
			"--game",
			scene.string(),
			"--seconds",
			"600",
			"--websocket-listen",
			"0",
			"--websocket-connect",
			"LocalHost:" + std::to_string(port),
		};
		if (luau) line.insert(line.end(), {"--remote-world", "elsewhere"});
		const size_t worlds = luau ? 2 : 1;
		const size_t before = desk.Opened.size();

		parallel::Process process;
		REQUIRE(process.Start(ServerProgram(), line));
		REQUIRE(desk.Wait(process, [&] { return desk.Opened.size() == before + worlds; }));

		for (size_t world = before; world < before + worlds; world++) {
			CAPTURE(world);
			const auto game = desk.Opened[world].first;
			CHECK(desk.Opened[world].second == "/report");
			REQUIRE(desk.Wait(process, [&] { return desk.Said[game].size() == 2; }));
			REQUIRE(desk.Said[game][0].starts_with("words port "));
			CHECK(desk.Said[game][1].starts_with("words false"));
			CHECK(
				desk.Said[game][1].find("--websocket-connect 127.0.0.1:" + std::to_string(port)) !=
				std::string::npos
			);

			// The script's own server, from outside: text and bytes and back.
			Desk visitor;
			const auto client = websocket::MakeClient(visitor.Handlers());
			const auto id = client->Connect(
				{.Host = "127.0.0.1",
				 .Port = static_cast<uint16_t>(std::stoi(desk.Said[game][0].substr(11))),
				 .Timeout = std::chrono::seconds(60)}
			);
			REQUIRE(id != 0);
			REQUIRE(visitor.Wait(process, [&] { return visitor.Opened.size() == 1; }));
			REQUIRE(client->Send(id, AsBytes("caf\xC3\xA9")) == websocket::SendResult::Sent);
			REQUIRE(client->Send(id, AsBytes(every), true) == websocket::SendResult::Sent);
			REQUIRE(visitor.Wait(process, [&] { return visitor.Said[id].size() == 2; }));
			CHECK(visitor.Said[id][0] == "words caf\xC3\xA9");
			CHECK(visitor.Said[id][1] == "bytes " + every);
			client->Close(id, 4002, "seen");
			REQUIRE(desk.Wait(process, [&] { return desk.Said[game].size() == 3; }));
			CHECK(desk.Said[game][2] == "words left 4002 seen true");

			// The connection it opened, the same way.
			REQUIRE(outside->Send(game, AsBytes(every), true) == websocket::SendResult::Sent);
			REQUIRE(desk.Wait(process, [&] { return desk.Said[game].size() == 4; }));
			CHECK(desk.Said[game][3] == "bytes " + every);
			REQUIRE(outside->Send(game, AsBytes("over")) == websocket::SendResult::Sent);
			REQUIRE(desk.Wait(process, [&] { return desk.Closed.contains(game); }));
			CHECK((desk.Closed[game].Code == 4001 && desk.Closed[game].Reason == "over"));
			CHECK(desk.Closed[game].Clean);
		}
		process.Kill();
		process.Wait();
	}

	// Told nothing, the same request goes nowhere and the script hears why.
	{
		const size_t before = desk.Opened.size();
		parallel::Process process;
		REQUIRE(process.Start(
			ServerProgram(),
			{"--game",
			 WriteScene(directory / "refused.luau", REFUSED, port).string(),
			 "--ticks",
			 "30",
			 "--unpaced"}
		));
		const parallel::ProcessStatus status = process.Wait();
		CHECK(status.Reason == parallel::ExitReason::Exited);
		CHECK(status.Code != 0);
		CHECK(desk.Opened.size() == before);
	}
	// And an entry that means nothing stops the program.
	{
		parallel::Process process;
		REQUIRE(process.Start(ServerProgram(), {"--ticks", "1", "--websocket-connect", "ws://localhost:1"}));
		CHECK(process.Wait().Code == 2);
	}
	std::error_code ignored;
	std::filesystem::remove_all(directory, ignored);
}

TEST_CASE(
	"a replay reaches nothing outside and claims no end state for it", "[server][websocket][http][replay]"
) {
	const auto directory = std::filesystem::temp_directory_path() / "server-e2e-websocket-replay";
	std::filesystem::create_directories(directory);
	server::Options options;
	options.GamePath = WriteScene(directory / "listening.luau", LISTENING).string();
	options.Processes = 1;
	options.MaximumTicks = 20;
	options.Unpaced = true;

	std::string error;
	engine::game::ScriptNetwork access;
	REQUIRE(access.WebSockets.AddListener("0", error));
	REQUIRE(engine::game::AddDestination(access.Requests, "localhost:1", 0, error));
	for (const bool allowed : {true, false}) {
		CAPTURE(allowed);
		options.RecordPath = directory / (allowed ? "allowed.rec" : "refused.rec");
		options.ScriptAccess = allowed ? access : engine::game::ScriptNetwork{};
		{
			server::Server host;
			REQUIRE(host.Initialise(options));
			REQUIRE(host.Run().Ticks == 20);
			const std::string answer = AnswerOf(host);
			INFO(answer);
			CHECK((answer == "true true") == allowed);
			CHECK((answer.find("this host allows no WebSockets") != std::string::npos) == !allowed);
			const std::string request = AnswerOf(host, "Request");
			INFO(request);
			CHECK((request.find("this host allows no requests") != std::string::npos) == !allowed);
			host.Shutdown();
		}

		// What comes from outside is not recorded, so there is no end to compare.
		std::ifstream file(options.RecordPath, std::ios::binary);
		const std::vector<char> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		core::ByteReader reader(std::as_bytes(std::span(bytes)));
		world::Replayer recording;
		REQUIRE(recording.Load(reader));
		CHECK(recording.RecordedEnd().has_value() == !allowed);

		// The person replaying may allow what they like.
		server::Options again;
		again.ReplayPath = options.RecordPath;
		again.ScriptAccess = access;
		server::Server host;
		REQUIRE(host.Initialise(again));
		const server::RunSummary summary = host.Run();
		CHECK(summary.Ticks == 20);
		CHECK_FALSE(summary.Failed);
		CHECK(AnswerOf(host).find("this host allows no WebSockets") != std::string::npos);
		CHECK(AnswerOf(host, "Request").find("this host allows no requests") != std::string::npos);
		host.Shutdown();
	}
	std::error_code ignored;
	std::filesystem::remove_all(directory, ignored);
}
