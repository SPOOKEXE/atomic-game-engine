// The device bridge over a real loopback socket: who gets in, what is told back, and
// what the world sees when a producer stops, breaks off or sends too much.

#include <engine/control/DeviceBridge.hpp>
#include <engine/core/Clock.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <asio.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

TEST_SUITE_ID("engine.control.devicebridge")
TEST_DEPENDS("engine.script.devicefeed")

using namespace engine;
using control::DeviceBridge;
using scene::VirtualDeviceStatus;

namespace {
	using Tcp = asio::ip::tcp;
	constexpr scene::VirtualDeviceOwner OWNER{7, {}};

	struct Folder {
		std::filesystem::path Path;
		explicit Folder(const char *name)
			: Path(
				  std::filesystem::temp_directory_path() /
				  (std::string("atomic-") + name + std::to_string(core::Clock::Seconds()))
			  ) {
			std::filesystem::create_directories(Path);
		}
		~Folder() {
			std::error_code ignored;
			std::filesystem::remove_all(Path, ignored);
		}
	};

	// A producer, and the host it talks to, on one thread.
	struct Bench {
		Folder Where{"bridge"};
		DeviceBridge Bridge;
		ecs::Store Store{"device-bridge"};
		double Now = 0.0;
		uint64_t Definition = 0;

		Bench() {
			scene::EnsureClassTree();
			scene::RegisterSceneComponents();
			script::RegisterScriptComponents();
			std::string failure;
			const bool started = Bridge.Start({0, Where.Path / "token"}, failure);
			INFO(failure);
			REQUIRE(started);
			scene::VirtualDeviceSchema schema;
			schema.Fields.emplace_back().Name = "On";
			REQUIRE(
				scene::EnsureVirtualDevices(Store).Define(
					"Pad",
					scene::VirtualDeviceMultiplicity::Multiple,
					std::move(schema),
					OWNER,
					false,
					Definition
				)
			);
		}
		ecs::Entity Make(const std::string &source) {
			scene::VirtualDeviceOptions options;
			options.Name = options.ExternalSource = source;
			ecs::Entity device;
			REQUIRE(
				scene::EnsureVirtualDevices(Store).CreateDevice(Store, Definition, options, OWNER, 0, device)
			);
			return device;
		}
		const scene::VirtualDevice &Of(ecs::Entity device) {
			return *scene::EnsureVirtualDevices(Store).Find(device);
		}
		size_t Waiting() {
			const auto *ingress = Store.Resource<script::VirtualDeviceIngress>();
			return ingress == nullptr ? 0 : ingress->Size();
		}
		std::string Token() {
			std::ifstream file(Bridge.TokenFile());
			std::string token;
			std::getline(file, token);
			return token;
		}
		// Polls until something is so, or fails after a while.
		template <class Done> bool Until(const Done &done) {
			for (int round = 0; round < 2000; round++) {
				Bridge.Poll(Now);
				if (done()) return true;
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return false;
		}
	};

	struct Producer {
		asio::io_context Context;
		Tcp::socket Socket{Context};
		std::string Read;

		explicit Producer(uint16_t port) {
			Socket.connect({asio::ip::address_v4::loopback(), port});
			Socket.non_blocking(true);
		}
		void Send(std::string_view text) {
			Socket.non_blocking(false);
			asio::write(Socket, asio::buffer(text));
			Socket.non_blocking(true);
		}
		// The next line, or nothing yet. Empty once the host has closed.
		std::optional<std::string> Line() {
			char chunk[512];
			asio::error_code failed;
			const size_t count = Socket.read_some(asio::buffer(chunk), failed);
			Read.append(chunk, count);
			if (const size_t end = Read.find('\n'); end != std::string::npos) {
				std::string line = Read.substr(0, end);
				Read.erase(0, end + 1);
				return line;
			}
			if (failed && failed != asio::error::would_block) return std::string();
			return std::nullopt;
		}
	};

	std::string Ask(Bench &bench, Producer &producer) {
		std::optional<std::string> line;
		REQUIRE(bench.Until([&] {
			line = producer.Line();
			return line.has_value();
		}));
		return *line;
	}

	std::string Hello(std::string_view token) {
		return R"({"type":"hello","version":1,"name":"test","token":")" + std::string(token) + "\"}\n";
	}

	bool Has(const std::string &text, std::string_view part) {
		INFO(text);
		return text.find(part) != std::string::npos;
	}
}

TEST_CASE("a producer with the token feeds a device until it stops", "[devicebridge]") {
	Bench bench;
	const ecs::Entity pad = bench.Make("pad");
	const std::string token = bench.Token();
	CHECK(token.size() == 32);
#if !defined(_WIN32)
	const auto mode = std::filesystem::status(bench.Bridge.TokenFile()).permissions();
	CHECK(
		(mode & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) ==
		std::filesystem::perms::none
	);
#endif

	auto producer = std::make_unique<Producer>(bench.Bridge.Port());
	// In pieces, and several lines at once, with the line ends of either system.
	const std::string hello = Hello(token);
	producer->Send(hello.substr(0, 20));
	bench.Bridge.Poll(bench.Now);
	producer->Send(hello.substr(20));
	const std::string welcome = Ask(bench, *producer);
	CHECK(Has(welcome, R"("type":"welcome")"));
	CHECK(Has(welcome, R"("session":"bridge-1")"));
	CHECK(bench.Bridge.Statistics().Connected == 1);

	producer->Send(
		"{\"type\":\"sample\",\"source\":\"pad\",\"sequence\":1,\"data\":{\"On\":true}}\r\n\n"
		"{\"type\":\"sample\",\"source\":\"nobody\",\"sequence\":1,\"data\":1}\n"
		"{\"type\":\"sample\",\"source\":\"nobody\",\"sequence\":2,\"data\":1}\n"
	);
	REQUIRE(bench.Until([&] {
		bench.Bridge.Deliver(bench.Store);
		return bench.Bridge.Statistics().Refused == 2;
	}));
	CHECK(bench.Bridge.Statistics().Accepted == 1);
	CHECK(bench.Waiting() == 1);
	// Told once for a run of the same refusal.
	const std::string refused = Ask(bench, *producer);
	CHECK(Has(refused, R"("reason":"NotFound")"));
	CHECK(Has(refused, R"("sequence":1)"));
	for (int round = 0; round < 20; round++)
		bench.Bridge.Poll(bench.Now);
	CHECK_FALSE(producer->Line().has_value());

	// An end stands in its place among the samples.
	producer->Send(
		"{\"type\":\"end\",\"source\":\"pad\"}\n"
		"{\"type\":\"sample\",\"source\":\"pad\",\"sequence\":2,\"data\":{\"On\":false}}\n"
	);
	REQUIRE(bench.Until([&] {
		bench.Bridge.Deliver(bench.Store);
		return bench.Bridge.Statistics().Accepted == 2;
	}));
	auto &ingress = *bench.Store.ResourceMutable<script::VirtualDeviceIngress>();
	const auto left = ingress.Take(OWNER.Runtime);
	REQUIRE(left.size() == 1);
	CHECK(left[0].Source.Sequence == 2);

	// It breaks off with its device connected.
	auto &registry = scene::EnsureVirtualDevices(bench.Store);
	REQUIRE(registry.Admit(pad, left[0].Source, 1));
	const scene::VirtualDeviceInput on{"On", true};
	REQUIRE(registry.Commit(pad, {&on, 1}, left[0].Source, 1, 1));
	producer.reset();
	REQUIRE(bench.Until([&] {
		bench.Bridge.Deliver(bench.Store);
		return bench.Of(pad).Status == VirtualDeviceStatus::Disconnected;
	}));
	CHECK(bench.Of(pad).StatusReason == "SourceLost");
	CHECK(bench.Bridge.Statistics().Connected == 0);

	// Back again is another session.
	Producer second(bench.Bridge.Port());
	second.Send(Hello(token));
	CHECK(Has(Ask(bench, second), R"("session":"bridge-2")"));
	bench.Bridge.Stop();
	CHECK_FALSE(bench.Bridge.Running());
	CHECK_FALSE(std::filesystem::exists(bench.Where.Path / "token"));
	CHECK(Ask(bench, second).empty());
}

TEST_CASE("a stranger is told why once and let go", "[devicebridge]") {
	Bench bench;
	const std::string token = bench.Token();
	struct Case {
		std::string Sent;
		const char *Reason;
	};
	const Case cases[] = {
		{Hello("wrong"), "token is wrong"},
		{Hello(token.substr(1) + "x"), "token is wrong"},
		{"GET / HTTP/1.1\r\n", "error"},
		{"{\"type\":\"sample\",\"source\":\"pad\",\"data\":1}\n", "first message is hello"},
		{Hello(token) + Hello(token), "hello once"},
		{std::string(script::MAX_DEVICE_FEED_LINE + 2, 'x'), "longer than 65536"},
	};
	for (const Case &one : cases) {
		Producer producer(bench.Bridge.Port());
		// The host may close while this still writes.
		asio::error_code ignored;
		producer.Socket.non_blocking(false);
		std::thread writer([&] { asio::write(producer.Socket, asio::buffer(one.Sent), ignored); });
		std::string heard;
		REQUIRE(bench.Until([&] {
			return bench.Bridge.Statistics().Malformed > static_cast<uint64_t>(&one - cases);
		}));
		writer.join();
		producer.Socket.non_blocking(true);
		for (std::string line = Ask(bench, producer); !line.empty(); line = Ask(bench, producer))
			heard += line;
		CHECK(Has(heard, one.Reason));
	}
	CHECK(bench.Bridge.Statistics().Connected == 0);

	// Silent ones do not keep the places of others.
	std::vector<std::unique_ptr<Producer>> silent;
	for (size_t index = 0; index < control::MAX_DEVICE_BRIDGE_CLIENTS; index++)
		silent.push_back(std::make_unique<Producer>(bench.Bridge.Port()));
	for (int round = 0; round < 20; round++) {
		bench.Bridge.Poll(bench.Now);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	Producer fifth(bench.Bridge.Port());
	CHECK(Ask(bench, fifth).empty());
	bench.Now += control::DEVICE_BRIDGE_HELLO_SECONDS + 1.0;
	CHECK(Has(Ask(bench, *silent[0]), "no hello"));
	Producer welcome(bench.Bridge.Port());
	welcome.Send(Hello(token));
	CHECK(Has(Ask(bench, welcome), "welcome"));
}

TEST_CASE("a producer that sends too fast waits and loses nothing it was not told of", "[devicebridge]") {
	Bench bench;
	(void)bench.Make("pad");
	Producer producer(bench.Bridge.Port());
	producer.Send(Hello(bench.Token()));
	(void)Ask(bench, producer);
	constexpr uint64_t SENT = 500;
	std::string burst;
	for (uint64_t sequence = 1; sequence <= SENT; sequence++)
		burst += "{\"type\":\"sample\",\"source\":\"pad\",\"sequence\":" + std::to_string(sequence) +
				 ",\"data\":{\"On\":true}}\n";
	producer.Send(burst);
	uint64_t next = 1;
	REQUIRE(bench.Until([&] {
		const uint64_t before = bench.Bridge.Statistics().Accepted + bench.Bridge.Statistics().Refused;
		bench.Bridge.Deliver(bench.Store);
		const uint64_t after = bench.Bridge.Statistics().Accepted + bench.Bridge.Statistics().Refused;
		// One frame never brings more than one connection may have waiting.
		CHECK(after - before <= control::MAX_DEVICE_BRIDGE_WAITING);
		if (auto *ingress = bench.Store.ResourceMutable<script::VirtualDeviceIngress>())
			for (const auto &sample : ingress->Take(OWNER.Runtime)) {
				CHECK(*sample.Source.Sequence >= next);
				next = *sample.Source.Sequence + 1;
			}
		return after == SENT;
	}));
	CHECK(bench.Bridge.Statistics().Refused > 0);
	CHECK(Has(Ask(bench, producer), R"("reason":"QueueFull")"));
}

TEST_CASE("a producer follows the world that is played, and comes back", "[devicebridge]") {
	Bench bench;
	Producer producer(bench.Bridge.Port());
	producer.Send(Hello(bench.Token()));
	(void)Ask(bench, producer);

	world::Universe universe;
	const world::WorldId worlds[] = {
		universe.Create({.Name = core::Name("devices.first")}),
		universe.Create({.Name = core::Name("devices.second")}),
	};
	for (const world::WorldId world : worlds) {
		REQUIRE(universe.Enter(world, [](ecs::Store &store) {
			auto &registry = scene::EnsureVirtualDevices(store);
			scene::VirtualDeviceSchema schema;
			schema.Fields.emplace_back().Name = "On";
			uint64_t definition = 0;
			REQUIRE(registry.Define(
				"Pad", scene::VirtualDeviceMultiplicity::Multiple, std::move(schema), OWNER, false, definition
			));
			scene::VirtualDeviceOptions options;
			options.Name = options.ExternalSource = "pad";
			ecs::Entity device;
			REQUIRE(registry.CreateDevice(store, definition, options, OWNER, 0, device));
		}) == world::WorldStatus::Ok);
	}
	// Commits what waits, as the runtime that owns the device would.
	const auto taken = [&](world::WorldId world) {
		size_t good = 0;
		(void)universe.Enter(world, [&](ecs::Store &store) {
			auto *ingress = store.ResourceMutable<script::VirtualDeviceIngress>();
			if (ingress == nullptr) return;
			auto &registry = scene::EnsureVirtualDevices(store);
			for (const auto &sample : ingress->Take(OWNER.Runtime)) {
				const scene::VirtualDeviceInput on{"On", true};
				REQUIRE(registry.Admit(sample.Device, sample.Source, 0));
				REQUIRE(registry.Commit(sample.Device, {&on, 1}, sample.Source, sample.Admission, 0));
				good++;
			}
		});
		return good;
	};
	const auto status = [&](world::WorldId world) {
		auto now = VirtualDeviceStatus::Count;
		(void)universe.Enter(world, [&](ecs::Store &store) {
			now = scene::EnsureVirtualDevices(store).Devices()[0].Status;
		});
		return now;
	};
	uint64_t sequence = 0;
	const auto feeds = [&](world::WorldId world) {
		producer.Send(
			"{\"type\":\"sample\",\"source\":\"pad\",\"sequence\":" + std::to_string(++sequence) +
			",\"data\":{\"On\":true}}\n"
		);
		return bench.Until([&] {
			bench.Bridge.Serve(universe, world, bench.Now);
			return taken(world) == 1;
		});
	};
	// Nothing is played yet: what comes waits, and no world hears of it.
	bench.Bridge.Serve(universe, {}, bench.Now);
	REQUIRE(feeds(worlds[0]));
	CHECK(status(worlds[0]) == VirtualDeviceStatus::Connected);
	REQUIRE(feeds(worlds[1]));
	CHECK(status(worlds[0]) == VirtualDeviceStatus::Disconnected);
	CHECK(status(worlds[1]) == VirtualDeviceStatus::Connected);
	// The same connection is as good in the first world as it was.
	REQUIRE(feeds(worlds[0]));
	CHECK(status(worlds[0]) == VirtualDeviceStatus::Connected);
	CHECK(status(worlds[1]) == VirtualDeviceStatus::Disconnected);
	// A world that has gone is nobody's to leave.
	REQUIRE(universe.Destroy(worlds[0]) == world::WorldStatus::Ok);
	REQUIRE(feeds(worlds[1]));
}

TEST_CASE("a token file is kept, made or refused", "[devicebridge]") {
	const Folder where("token");
	const auto write = [&](const char *name, std::string_view text) {
		std::ofstream(where.Path / name) << text;
		return where.Path / name;
	};
	DeviceBridge bridge;
	std::string failure;
	const auto kept = write("kept", "a token somebody chose\r\n");
	REQUIRE(bridge.Start({0, kept}, failure));
	// The port is taken now.
	DeviceBridge other;
	CHECK_FALSE(other.Start({bridge.Port(), where.Path / "other"}, failure));
	CHECK(Has(failure, "could not listen"));
	CHECK_FALSE(std::filesystem::exists(where.Path / "other"));
	bridge.Stop();
	CHECK(std::filesystem::exists(kept));

	CHECK_FALSE(bridge.Start({0, write("short", "secret\n")}, failure));
	CHECK(Has(failure, "16 to 128"));
	CHECK_FALSE(bridge.Start({0, where.Path / "no" / "folder"}, failure));
	CHECK(Has(failure, "could not write"));
	CHECK_FALSE(bridge.Running());
}
