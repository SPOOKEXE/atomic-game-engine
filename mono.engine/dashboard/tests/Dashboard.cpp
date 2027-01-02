#include <engine/core/Arguments.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/Endpoint.hpp>
#include <engine/net/http/Client.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.dashboard.page")
TEST_DEPENDS("engine.dashboard.recorder")
TEST_DEPENDS("engine.dashboard.history")

using engine::core::FrameGraph;
using engine::core::Name;
using engine::dashboard::Dashboard;
using engine::dashboard::HostSample;
using engine::dashboard::ReadWorlds;
using engine::world::Universe;
using nlohmann::json;
namespace http = engine::net::http;

namespace {
	constexpr double PATIENCE_SECONDS = 30.0;

	struct Crate {
		int Weight = 0;
	};

	struct Answered {
		http::Status Code = http::Status::Unknown;
		std::string Type;
		std::string Body;
	};

	// What a browser does, over a real socket.
	class Browser {
	  public:
		explicit Browser(uint16_t port) : Port(port), Fetcher(http::MakeClient()) {}

		Answered Ask(std::string target, http::Method verb = http::Method::Get, std::string_view host = "") {
			http::Request request;
			request.Verb = verb;
			request.Target = std::move(target);
			const std::string own = "127.0.0.1:" + std::to_string(Port);
			const http::FetchId id = Fetcher->Submit(
				engine::net::Endpoint::LoopbackIPv4(Port),
				request,
				host.empty() ? std::string_view(own) : host
			);
			const double end = engine::core::Clock::Seconds() + PATIENCE_SECONDS;
			while (Fetcher->StateOf(id) == http::FetchState::Pending &&
				   engine::core::Clock::Seconds() < end) {
				Fetcher->Pump();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			Answered answer;
			if (const auto response = Fetcher->Take(id)) {
				answer.Code = response->Code;
				answer.Type = std::string(response->Find("content-type").value_or(""));
				answer.Body.assign(
					reinterpret_cast<const char *>(response->Body.data()), response->Body.size()
				);
			}
			return answer;
		}

		json Read(const std::string &target) {
			const Answered answer = Ask(target);
			INFO(target);
			REQUIRE(answer.Code == http::Status::Ok);
			CHECK(answer.Type == "application/json");
			return json::parse(answer.Body);
		}

		// Asks again until the answer is as wanted: the page's thread has a pace of its own.
		json ReadUntil(const std::string &target, const std::function<bool(const json &)> &wanted) {
			const double end = engine::core::Clock::Seconds() + PATIENCE_SECONDS;
			json answer = Read(target);
			while (!wanted(answer) && engine::core::Clock::Seconds() < end) {
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
				answer = Read(target);
			}
			INFO(target);
			REQUIRE(wanted(answer));
			return answer;
		}

	  private:
		uint16_t Port;
		std::unique_ptr<http::Client> Fetcher;
	};

	// Frames of the real frame graph, the way a program makes them.
	void RunFrames(int count) {
		for (int index = 0; index < count; index++) {
			FrameGraph::BeginFrame();
			{
				const FrameGraph::Scope outer("test.update", engine::core::ProfileCategory::Simulation);
				const FrameGraph::Scope inner("test.physics", engine::core::ProfileCategory::Physics);
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			FrameGraph::EndFrame();
		}
	}

	// Nothing of a run stays behind for the next suite.
	struct Profilers {
		Profilers() {
			FrameGraph::SetEnabled(true);
		}
		~Profilers() {
			FrameGraph::SetEnabled(false);
			FrameGraph::ResetHistory();
			engine::core::Metrics::Clear();
		}
	};
}

TEST_CASE("a page shows the frames, the worlds and the memory of a running program", "[dashboard]") {
	const Profilers profilers;
	Dashboard web;
	CHECK_FALSE(web.Due());
	web.Give({});
	REQUIRE(web.Start({.Program = "test \xff", .Unit = "tick", .BudgetMilliseconds = 16.0f}));
	REQUIRE(web.IsRunning());
	CHECK(web.Address() == "http://127.0.0.1:" + std::to_string(web.Port()) + "/");
	Browser browser(web.Port());

	// The page itself, and nothing beside it.
	const Answered page = browser.Ask("/");
	CHECK(page.Code == http::Status::Ok);
	CHECK(page.Type.starts_with("text/html"));
	CHECK(page.Body == browser.Ask("/index.html").Body);
	for (const char *file : {"/app.js", "/app.css"})
		CHECK(browser.Ask(file).Code == http::Status::Ok);
	CHECK(browser.Ask("/../CMakeLists.txt").Code == http::Status::NotFound);
	CHECK(browser.Ask("/api/nothing").Code == http::Status::NotFound);

	// A name that is not text is mended and does not end the answer.
	const json info = browser.Read("/api/info");
	CHECK(info["program"].get<std::string>().starts_with("test "));
	CHECK(info["unit"] == "tick");
	CHECK(info["categories"].size() == static_cast<size_t>(engine::core::ProfileCategory::Count));

	RunFrames(5);
	const json frames =
		browser.ReadUntil("/api/frames", [](const json &answer) { return answer["frames"].size() >= 4; });
	const auto id = frames["frames"][1][0].get<uint64_t>();
	const json frame = browser.Read("/api/frame?id=" + std::to_string(id));
	CHECK(frame["id"] == id);
	std::vector<std::string> names;
	for (const json &span : frame["spans"])
		names.push_back(frame["names"][span[0].get<size_t>()][0]);
	CHECK(std::ranges::find(names, "test.update") != names.end());
	CHECK(std::ranges::find(names, "test.physics") != names.end());
	CHECK(browser.Ask("/api/frame?id=99999999").Code == http::Status::NotFound);
	CHECK(browser.Read("/api/tree?seconds=60")["frames"].get<int>() >= 4);
	const json worst = browser.Read("/api/worst");
	REQUIRE_FALSE(worst["frames"].empty());
	CHECK_FALSE(worst["frames"][0]["reasons"].empty());

	Universe worlds;
	const auto town = worlds.Create({.Name = Name("town square")});
	(void)worlds.Create({.Name = Name("cave")});
	REQUIRE(worlds.Enter(town, [](engine::ecs::Store &store) {
		for (int index = 0; index < 10; index++)
			store.Set<Crate>(store.Create(), {index});
	}) == engine::world::WorldStatus::Ok);
	const auto give = [&] {
		HostSample sample;
		sample.Worlds = ReadWorlds(worlds, web.Wanted().WorldDetails);
		sample.Links.push_back({.Name = "client 1", .BytesSent = 1000});
		sample.HasGpu = true;
		sample.Gpu.LiveBytes = 4096;
		if (web.Wanted().Memory) {
			sample.GpuMemory.push_back({.Name = "shadow map", .Bytes = 4096, .Count = 1});
			sample.PreciseMemory = web.Wanted().PreciseMemory;
		}
		web.Give(std::move(sample));
	};
	CHECK(web.Due());
	CHECK_FALSE(web.Wanted().WorldDetails);
	give();
	CHECK_FALSE(web.Due());
	const json shown =
		browser.ReadUntil("/api/worlds", [](const json &answer) { return answer["worlds"].size() == 2; });
	const json &square =
		shown["worlds"][0]["name"] == "town square" ? shown["worlds"][0] : shown["worlds"][1];
	CHECK(square["entities"] == 10);
	CHECK(square["state"] == "active");
	CHECK(square["targetRate"] == 60.0);
	CHECK_FALSE(square.contains("components"));
	CHECK(browser.Read("/api/links")["links"][0]["name"] == "client 1");

	// Details cost something, so the program is asked for them only once a page wants them.
	(void)browser.Read("/api/worlds?details=town%20square");
	CHECK(web.Wanted().WorldDetails);
	CHECK_FALSE(web.Wanted().Memory);
	give();
	browser.ReadUntil("/api/worlds?details=town%20square", [](const json &answer) {
		for (const json &world : answer["worlds"])
			if (world.contains("components") && !world["components"].empty()) return true;
		return false;
	});

	const json before = browser.Read("/api/memory?precise=1");
	CHECK(before["gpu"].is_null());
	CHECK(before["hasGpu"] == true);
	CHECK_FALSE(before["cpu"]["nodes"].empty());
	CHECK(before["process"]["resident"].get<uint64_t>() > 0);
	CHECK(web.Wanted().Memory);
	CHECK(web.Wanted().PreciseMemory);
	give();
	const json memory = browser.ReadUntil("/api/memory?precise=1", [](const json &answer) {
		return !answer["gpu"].is_null();
	});
	CHECK(memory["gpu"]["nodes"][0][3] == 4096);

	engine::core::Metrics::Count("dashboard.test.pages", 3.0);
	const json counters = browser.Read("/api/counters");
	bool counted = false;
	for (const json &row : counters["counters"])
		counted = counted || (row["name"] == "dashboard.test.pages" && row["total"] == 3.0);
	CHECK(counted);
	(void)browser.Read("/api/threads");
	(void)browser.Read("/api/traffic");
	(void)browser.Read("/api/updates");

	const json live = browser.ReadUntil("/api/live", [](const json &answer) {
		return !answer["points"].empty() && !answer["points"].back()[13].is_null();
	});
	CHECK(live["columns"][12] == "worlds");
	CHECK(live["points"].back()[13] == 2.0);
	CHECK(live["points"].back().size() == live["columns"].size() + 1);
	const auto newest = live["newest"].get<uint64_t>();
	const json later = browser.Read("/api/live?after=" + std::to_string(newest));
	CHECK(later["points"].size() < live["points"].size() + 1);

	CHECK(browser.Ask("/api/clear", http::Method::Put).Code == http::Status::Ok);
	CHECK(browser.Read("/api/tree?seconds=60")["frames"] == 0);
	CHECK(browser.Ask("/api/frame", http::Method::Put).Code == http::Status::NotFound);

	web.Stop();
	CHECK_FALSE(web.IsRunning());
	CHECK(web.Address().empty());
	RunFrames(1);
}

TEST_CASE("a page of another site cannot read the program through a name of its own", "[dashboard]") {
	Dashboard web;
	REQUIRE(web.Start({}));
	Browser browser(web.Port());
	CHECK(browser.Ask("/api/info", http::Method::Get, "evil.example").Code == http::Status::Forbidden);
	CHECK(browser.Ask("/", http::Method::Get, "127.0.0.1.evil.example").Code == http::Status::Forbidden);
	// A forwarded port has another number on the far side.
	CHECK(browser.Ask("/api/info", http::Method::Get, "localhost:9000").Code == http::Status::Ok);
	CHECK(browser.Ask("/api/info", http::Method::Get, "[::1]:9000").Code == http::Status::Ok);
}

TEST_CASE("the page is asked for with its usual port or with another", "[dashboard]") {
	// What `port` is after a command line, from -1, or -2 when it is refused.
	const auto after = [](std::vector<std::string> words) {
		engine::core::Arguments arguments("test", "A test");
		engine::dashboard::AddFlags(arguments, 8735);
		words.insert(words.begin(), "test");
		std::vector<char *> given;
		for (std::string &word : words)
			given.push_back(word.data());
		REQUIRE(arguments.Parse(static_cast<int>(given.size()), given.data()).Ok);
		int port = -1;
		return engine::dashboard::ReadFlags(arguments, 8735, port) ? port : -2;
	};
	CHECK(after({}) == -1);
	CHECK(after({"--dashboard"}) == 8735);
	CHECK(after({"--dashboard-port", "9000"}) == 9000);
	CHECK(after({"--dashboard", "--dashboard-port", "0"}) == 0);
	CHECK(after({"--dashboard-port", "70000"}) == -2);
	CHECK(after({"--dashboard-port", "page"}) == -2);
}

// Windows lets a second listener share the port, because the first one allows rebinding.
#if !defined(_WIN32)
TEST_CASE("a taken port is said and leaves the program without a page", "[dashboard]") {
	Dashboard first;
	REQUIRE(first.Start({}));
	Dashboard second;
	CHECK_FALSE(second.Start({.Port = first.Port()}));
	CHECK_FALSE(second.IsRunning());
	CHECK_FALSE(second.Due());
	CHECK(second.Port() == 0);
}
#endif
