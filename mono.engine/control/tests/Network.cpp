// The two network tools, over a host made here. What the numbers mean is
// `engine.replication.linkhistory`'s to check; this is what an answer holds and
// what is refused.

#include <engine/control/features/Network.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.control.network")

using nlohmann::json;
using namespace engine;

namespace {
	json Call(const control::Tool &tool, const json &arguments, std::string &failure) {
		failure.clear();
		return tool.Call(arguments, failure);
	}

	// Everything a host owns, and its two tools.
	struct Bench {
		replication::LinkHistory History;
		net::NetworkSetup Network;
		std::vector<replication::Listener::ClientLink> Clients;
		double Interrupted = 0.0;
		control::Tool Inspect;
		control::Tool Conditions;

		explicit Bench(bool allowed) {
			const control::NetworkToolHost host{
				.History = [this] { return &History; },
				.Clients = [this] { return Clients; },
				.Network = [this]() -> const net::NetworkSetup & { return Network; },
				.Change = [this](const net::NetworkProfile &to) { Network.Profile = to; },
				.Interrupt = [this](double seconds) { Interrupted = seconds; }
			};
			Inspect = control::NetworkInspectTool(host);
			Conditions = control::NetworkConditionsTool(host, allowed);
		}

		Bench(const Bench &) = delete;
		Bench &operator=(const Bench &) = delete;
	};
}

TEST_CASE("network_inspect answers totals, a window and the samples in it", "[control][network]") {
	Bench bench(true);
	std::string failure;
	json reply = Call(bench.Inspect, json::object(), failure);
	REQUIRE(failure.empty());
	CHECK(reply["connected"] == false);
	CHECK_FALSE(reply.contains("total"));
	CHECK(reply["network"]["profile"] == "off");

	for (int index = 0; index <= 20; index++) {
		replication::LinkSample sample;
		sample.AtSeconds = 10.0 + index * 0.1;
		sample.Link.BytesReceived = 1000u * static_cast<uint64_t>(index);
		sample.Link.RoundTripMilliseconds = static_cast<float>(index);
		const auto delta = static_cast<size_t>(replication::MessageKind::Delta);
		sample.Received.Messages[delta] = static_cast<uint64_t>(index);
		sample.Received.Bytes[delta] = 900u * static_cast<uint64_t>(index);
		sample.Prediction.Corrections = static_cast<uint64_t>(index / 10);
		bench.History.Add(sample);
	}
	bench.Clients.push_back({});
	reply = Call(bench.Inspect, {{"seconds", 1}, {"series", true}}, failure);
	REQUIRE(failure.empty());
	CHECK(reply["connected"] == true);
	CHECK(reply["total"]["link"]["bytes_received"] == 20000);
	CHECK(reply["total"]["prediction"]["corrections"] == 2);
	CHECK(reply["recent"]["seconds"].get<double>() == Catch::Approx(1.0));
	CHECK(reply["recent"]["link"]["bytes_received"] == 10000);
	CHECK(reply["recent"]["received"]["channels"]["unreliable"]["bytes"] == 9000);
	CHECK(reply["recent"]["received"]["channels"]["reliable"]["bytes"] == 0);
	CHECK(reply["series"].size() == 11);
	CHECK(reply["series"].back()["seconds_ago"] == 0.0);
	CHECK(reply["clients"].size() == 1);

	for (const json &refused :
		 {json::array(),
		  json{{"seconds", -1}},
		  json{{"seconds", 61}},
		  json{{"seconds", "5"}},
		  json{{"series", 1}},
		  json{{"client", 1}}}) {
		CAPTURE(refused.dump());
		CHECK(Call(bench.Inspect, refused, failure).is_null());
		CHECK(failure.starts_with("validation_failed: "));
	}
}

TEST_CASE("network_conditions changes the network, and only where that is allowed", "[control][network]") {
	Bench bench(true);
	std::string failure;
	json reply = Call(bench.Conditions, {{"profile", "mobile,down.loss-percent=5"}}, failure);
	REQUIRE(failure.empty());
	CHECK(reply["profile"] == "mobile*");
	CHECK(reply["down"]["loss-percent"].get<double>() == Catch::Approx(5.0));
	CHECK(bench.Network.Profile.Down.LossChance == Catch::Approx(0.05));
	CHECK(reply["known"].size() == net::PresetProfiles().size());

	(void)Call(bench.Conditions, {{"interrupt_seconds", 1.5}}, failure);
	REQUIRE(failure.empty());
	CHECK(bench.Interrupted == 1.5);

	const net::NetworkProfile before = bench.Network.Profile;
	for (const json &refused :
		 {json{{"profile", "nowhere"}},
		  json{{"profile", 4}},
		  json{{"profile", "mobile,loss-percent=101"}},
		  json{{"interrupt_seconds", 601}},
		  json{{"loss", 1}}}) {
		CAPTURE(refused.dump());
		CHECK(Call(bench.Conditions, refused, failure).is_null());
		CHECK(failure.starts_with("validation_failed: "));
	}
	CHECK(bench.Network.Profile == before);

	Bench shipped(false);
	CHECK(Call(shipped.Conditions, json::object(), failure)["allowed"] == false);
	CHECK(failure.empty());
	CHECK(Call(shipped.Conditions, {{"profile", "mobile"}}, failure).is_null());
	CHECK(failure.starts_with("unavailable: "));
	CHECK(Call(shipped.Conditions, {{"interrupt_seconds", 1}}, failure).is_null());
	CHECK_FALSE(shipped.Network.Profile.Active());
}
