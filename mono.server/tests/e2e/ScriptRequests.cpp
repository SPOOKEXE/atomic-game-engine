// A game's scripts making HTTP and HTTPS requests and holding a secure WebSocket,
// on a real server process that was started with them allowed and on one that was
// not. The test plays the machines outside, with an authority of its own.

#include "../../../mono.engine/net/tests/fixtures/TlsPeer.hpp"

#include <engine/core/Paths.hpp>
#include <engine/net/websocket/Server.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("server.e2e.script-requests")
TEST_TIER("e2e")
TEST_DEPENDS("engine.game.scriptnetwork")
TEST_DEPENDS("server.host")

namespace {
	using namespace engine;
	using fixtures::Conversation;
	using fixtures::Peer;

	// A server process may take most of a minute to start on a busy machine.
	constexpr auto PATIENCE = std::chrono::seconds(240);

	// Asks the secure peer and tells the plain one what it said, and does the same
	// with a WebSocket and with a request nobody allowed.
	constexpr const char *LUAU = R"(
local http = game:GetService("HttpService")
local function report(text)
	http:PostAsync("http://localhost:$PLAIN/report", text, "text/plain")
end
task.spawn(function()
	local answer = http:RequestAsync({
		Url = "https://localhost:$SECURE/scores", Method = "PATCH",
		Headers = { Authorization = "Bearer key" }, Body = "ten\0points",
	})
	report(`request {answer.StatusCode} {#answer.Body} {answer.Headers["x-seen"]}`)
	local ok, why = pcall(function() http:GetAsync("https://127.0.0.1:$SECURE/") end)
	report(`refused {ok} {why}`)
end)
local socket = game:GetService("WebSocketService"):Connect("wss://localhost:$FRONT/")
socket.Opened:Connect(function() socket:Send("hello") end)
socket.MessageReceived:Connect(function(data)
	report("socket " .. data)
end)
)";

	constexpr const char *JAVASCRIPT = R"(
const http = game.GetService("HttpService");
const report = (text) => http.PostAsync("http://localhost:$PLAIN/report", text, "text/plain");
(async () => {
	const answer = await http.RequestAsync({
		Url: "https://localhost:$SECURE/scores", Method: "PATCH",
		Headers: { Authorization: "Bearer key" }, Body: "ten\0points",
	});
	await report(`request ${answer.StatusCode} ${answer.Body.length} ${answer.Headers["x-seen"]}`);
	try {
		await http.GetAsync("https://127.0.0.1:$SECURE/");
	} catch (error) {
		await report(`refused false ${error.message}`);
	}
})();
const socket = game.GetService("WebSocketService").Connect("wss://localhost:$FRONT/");
socket.Opened.Connect(() => socket.Send("hello"));
socket.MessageReceived.Connect((data) => { report("socket " + data); });
)";

	// A scene that fails to start ends its server, so the way this one ends says
	// which answer it got.
	constexpr const char *REFUSED = R"(
local ok, why = pcall(function()
	game:GetService("HttpService"):GetAsync("http://localhost:$PLAIN/report")
end)
if not ok and string.find(tostring(why), "allows no requests", 1, true) then
	error("refused, as this test wants")
end
)";

	std::filesystem::path RequestServer() {
		return core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
	}

	// What the plain peer was told, whoever told it.
	struct Reports {
		std::mutex Guard;
		std::condition_variable Changed;
		std::vector<std::string> Lines;

		// How many lines start with one thing and have another in them.
		size_t Count(const std::string &start, const std::string &part = {}) {
			size_t found = 0;
			for (const std::string &line : Lines)
				found += line.starts_with(start) && line.find(part) != std::string::npos ? 1 : 0;
			return found;
		}

		// Waits for `count` lines, or for the process that sends them to end.
		bool Wait(parallel::Process &process, size_t count) {
			const auto deadline = std::chrono::steady_clock::now() + PATIENCE;
			std::unique_lock lock(Guard);
			while (Lines.size() < count) {
				if (std::chrono::steady_clock::now() > deadline || !process.Poll().Alive()) return false;
				Changed.wait_for(lock, std::chrono::milliseconds(100));
			}
			return true;
		}
	};
}

TEST_CASE("a server process lets its game make requests when told to", "[server][http][websocket]") {
	if (!std::filesystem::exists(RequestServer())) {
		SKIP("the server program was not built into this preset");
	}
	const fixtures::Authority authority("server-e2e-requests");
	Reports reports;
	Peer plain([&](Conversation &with) {
		const std::string request = with.ReadRequest();
		with.Write("HTTP/1.1 204 No Content\r\n\r\n");
		const std::lock_guard lock(reports.Guard);
		reports.Lines.push_back(request.substr(request.find("\r\n\r\n") + 4));
		reports.Changed.notify_all();
	});
	Peer secure(
		[](Conversation &with) {
			const std::string request = with.ReadRequest();
			const bool whole = request.starts_with("PATCH /scores HTTP/1.1\r\n") &&
							   request.find("\r\nAuthorization: Bearer key\r\n") != std::string::npos &&
							   request.ends_with(std::string("\r\n\r\nten\0points", 14));
			// In chunks, which a script never notices.
			with.Write(
				"HTTP/1.1 201 Created\r\nTransfer-Encoding: chunked\r\nX-Seen: " +
				std::string(whole ? "whole" : "broken") + "\r\n\r\n4\r\nmade\r\n3\r\n it\r\n0\r\n\r\n"
			);
		},
		authority.Sign({})
	);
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

	const auto directory = std::filesystem::temp_directory_path() / "server-e2e-script-requests";
	std::filesystem::create_directories(directory);
	const auto write = [&](const char *name, std::string source) {
		for (const auto &[mark, port] : std::vector<std::pair<std::string, uint16_t>>{
				 {"$PLAIN", plain.Port}, {"$SECURE", secure.Port}, {"$FRONT", front.Port}
			 })
			for (size_t at = source.find(mark); at != std::string::npos; at = source.find(mark))
				source.replace(at, mark.size(), std::to_string(port));
		std::ofstream(directory / name) << source;
		return (directory / name).string();
	};
	const auto place = [](uint16_t port) { return "localhost:" + std::to_string(port); };

	// The Luau game has a second world in a host process, which has to be told
	// what is allowed and whom to trust too.
	for (const bool luau : {true, false}) {
		CAPTURE(luau);
		const size_t worlds = luau ? 2 : 1;
		{
			const std::lock_guard lock(reports.Guard);
			reports.Lines.clear();
		}
		std::vector<std::string> line{
			"--game",
			luau ? write("game.luau", LUAU) : write("game.js", JAVASCRIPT),
			"--seconds",
			"600",
			"--http-request",
			place(plain.Port),
			"--http-request",
			place(secure.Port),
			"--websocket-connect",
			place(front.Port),
			"--tls-ca",
			authority.File.string(),
		};
		if (luau) line.insert(line.end(), {"--remote-world", "elsewhere"});
		parallel::Process process;
		REQUIRE(process.Start(RequestServer(), line));
		const bool told = reports.Wait(process, worlds * 3);
		{
			const std::lock_guard lock(reports.Guard);
			std::string heard;
			for (const std::string &report : reports.Lines)
				heard += report + "\n";
			INFO(heard);
			CHECK(told);
			CHECK(reports.Count("request 201 7 whole") == worlds);
			CHECK(reports.Count("socket hello") == worlds);
			CHECK(
				reports.Count(
					"refused false",
					"HttpService:GetAsync: this host does not allow a request to 127.0.0.1:" +
						std::to_string(secure.Port)
				) == worlds
			);
		}
		process.Kill();
		process.Wait();
	}

	// Told nothing, the same request goes nowhere and the script hears why.
	{
		const int before = plain.Accepted;
		parallel::Process process;
		REQUIRE(process.Start(
			RequestServer(), {"--game", write("refused.luau", REFUSED), "--ticks", "30", "--unpaced"}
		));
		const parallel::ProcessStatus status = process.Wait();
		CHECK(status.Reason == parallel::ExitReason::Exited);
		CHECK(status.Code != 0);
		CHECK(plain.Accepted == before);
	}
	// And an authority that cannot be read stops the program.
	{
		parallel::Process process;
		REQUIRE(process.Start(RequestServer(), {"--ticks", "1", "--tls-ca", "no-such-file.pem"}));
		CHECK(process.Wait().Code == 2);
	}
	std::error_code ignored;
	std::filesystem::remove_all(directory, ignored);
}
