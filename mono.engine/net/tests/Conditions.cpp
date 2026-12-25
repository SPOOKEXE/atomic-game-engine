// Network conditions as numbers, and what a seed makes of them.
//
// Every lab scenario leans on two claims checked here: the nth decision depends
// on nothing but `n`, the conditions and the seed, and the rates that come out
// are the rates asked for. The profile text is untrusted, so the rest is about
// what it refuses.

#include <engine/core/Arguments.hpp>
#include <engine/net/ConditionOptions.hpp>
#include <engine/net/Conditions.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.net.conditions")
TEST_TIER("fast")

using namespace engine::net;

TEST_CASE("a profile file names both directions and starts from known profiles", "[net][conditions]") {
	std::vector<NetworkProfile> profiles;
	std::string error;
	REQUIRE(ParseProfiles(
		"# comment\n"
		"[train]\r\n"
		"base = mobile\n"
		"latency-ms = 80 ; both ways\n"
		"down.loss-percent = 5\n"
		"\n"
		"[tunnel]\n"
		"base = train\n"
		"up.rate-kbps = 64\n"
		"interrupt-for-seconds = 2",
		profiles,
		error
	));
	REQUIRE(profiles.size() == 2);
	const NetworkProfile &train = profiles[0];
	CHECK(train.Name == "train");
	CHECK(train.Up.LatencySeconds == Catch::Approx(0.080));
	CHECK(train.Down.LatencySeconds == Catch::Approx(0.080));
	CHECK(train.Down.LossChance == Catch::Approx(0.05));
	CHECK(train.Up.LossChance == Catch::Approx(0.01));
	const NetworkProfile &tunnel = profiles[1];
	CHECK(tunnel.Up.BytesPerSecond == Catch::Approx(8000.0));
	CHECK(tunnel.Down.BytesPerSecond == train.Down.BytesPerSecond);
	CHECK(tunnel.Down.InterruptForSeconds == 2.0);

	// Every preset survives being written down and read back, under a name that
	// is free.
	for (NetworkProfile preset : PresetProfiles()) {
		INFO(preset.Name);
		preset.Name = "copy";
		std::vector<NetworkProfile> again;
		REQUIRE(ParseProfiles(WriteProfile(preset), again, error));
		REQUIRE(again.size() == 1);
		for (const ConditionField &field : ConditionFields()) {
			INFO(field.Key);
			CHECK(field.Read(again[0].Up) == Catch::Approx(field.Read(preset.Up)));
			CHECK(field.Read(again[0].Down) == Catch::Approx(field.Read(preset.Down)));
		}
	}
	CHECK_FALSE(PresetProfiles().front().Active());
	CHECK(PresetProfiles().front().Name == "off");
}

TEST_CASE("a profile file that is wrong anywhere is refused whole", "[net][conditions]") {
	const std::string good = "[good]\nlatency-ms = 1\n";
	const std::vector<std::string> refused{
		"[bad\nlatency-ms = 1\n",
		"[]\n",
		"[Capital]\n",
		"[" + std::string(MAXIMUM_PROFILE_NAME + 1, 'a') + "]\n",
		"[mobile]\n",
		"[good]\n",
		"[a]\nlatency = 1\n",
		"[a]\nsideways.latency-ms = 1\n",
		"[a]\nlatency-ms\n",
		"[a]\nlatency-ms =\n",
		"[a]\nlatency-ms = -1\n",
		"[a]\nlatency-ms = nan\n",
		"[a]\nlatency-ms = inf\n",
		"[a]\nlatency-ms = 10001\n",
		"[a]\nloss-percent = 100.5\n",
		"[a]\nloss-percent = 5%\n",
		"[a]\nqueue-kib = 99999999999999999999\n",
		"[a]\nbase = nobody\n",
		"[a]\nbase = a\n",
		"[a]\nlatency-ms = 1\nbase = mobile\n",
		"[a]\nlatency-ms = " + std::string(300, '1') + "\n",
		std::string(MAXIMUM_PROFILE_FILE_BYTES + 1, '\n'),
	};
	for (const std::string &text : refused) {
		INFO(text.substr(0, 60));
		std::vector<NetworkProfile> profiles;
		std::string error;
		REQUIRE(ParseProfiles(good, profiles, error));
		CHECK_FALSE(ParseProfiles("[first]\njitter-ms = 1\n" + text, profiles, error));
		CHECK_FALSE(error.empty());
		CHECK(profiles.size() == 1);
	}

	// A number before any name belongs to nothing.
	std::vector<NetworkProfile> nameless;
	std::string complaint;
	CHECK_FALSE(ParseProfiles("latency-ms = 1\n", nameless, complaint));
	CHECK(nameless.empty());

	std::string many;
	for (size_t index = 0; index <= MAXIMUM_PROFILES; index++)
		many += "[p" + std::to_string(index) + "]\n";
	std::vector<NetworkProfile> profiles;
	std::string error;
	CHECK_FALSE(ParseProfiles(many, profiles, error));

	// Cut anywhere, a file is either refused or a shorter file. It never
	// crashes and never leaves a half-read profile behind.
	const std::string whole = "[one]\nbase = poor\nup.latency-ms = 12.5\n[two]\nloss-percent = 3\n";
	for (size_t length = 0; length < whole.size(); length++) {
		std::vector<NetworkProfile> read;
		if (!ParseProfiles(whole.substr(0, length), read, error)) CHECK(read.empty());
	}
	CHECK_FALSE(LoadProfiles("no-such-profiles.txt", profiles, error));
}

TEST_CASE("the example profile file in the guide is one the engine reads", "[net][conditions]") {
	std::vector<NetworkProfile> profiles;
	std::string error;
	const bool read =
		LoadProfiles(engine::testing::SourceRoot() / "docs/engine/network-profiles.txt", profiles, error);
	INFO(error);
	REQUIRE(read);
	REQUIRE(profiles.size() == 3);
	CHECK(profiles[0].Name == "train");
	CHECK(profiles[0].Down.Interrupted(21.0));
	CHECK(profiles[1].Up.LossChance > profiles[1].Down.LossChance);
	CHECK_FALSE(profiles[2].Up.LossChance > 0.0f);

	// The guide names every preset and every key.
	std::ifstream file(engine::testing::SourceRoot() / "docs/engine/NETWORK_SIMULATION.md");
	const std::string guide(std::istreambuf_iterator<char>(file), {});
	for (const NetworkProfile &preset : PresetProfiles()) {
		INFO(preset.Name);
		CHECK(guide.find("| `" + preset.Name + "` |") != std::string::npos);
	}
	for (const ConditionField &field : ConditionFields()) {
		INFO(field.Key);
		CHECK(guide.find("`" + std::string(field.Key) + "`") != std::string::npos);
	}
}

TEST_CASE("a profile is chosen by name with changes after it", "[net][conditions]") {
	std::vector<NetworkProfile> extra;
	std::string error;
	REQUIRE(ParseProfiles("[mine]\nlatency-ms = 7\n", extra, error));

	const auto plain = ParseProfileSpec("mobile", extra, error);
	REQUIRE(plain);
	CHECK(plain->Name == "mobile");
	CHECK(plain->Active());

	const auto changed = ParseProfileSpec(" mine , latency-ms=120, down.loss-percent = 5", extra, error);
	REQUIRE(changed);
	CHECK(changed->Name == "mine*");
	CHECK(changed->Up.LatencySeconds == Catch::Approx(0.120));
	CHECK(changed->Up.LossChance == 0.0f);
	CHECK(changed->Down.LossChance == Catch::Approx(0.05));

	for (const char *bad :
		 {"", "nobody", "mobile,", "mobile,latency-ms", "mobile,latency-ms=x", ",latency-ms=1"}) {
		INFO(bad);
		CHECK_FALSE(ParseProfileSpec(bad, extra, error));
		CHECK_FALSE(error.empty());
	}
	CHECK_FALSE(ParseProfileSpec("off" + std::string(2000, ','), extra, error));
}

TEST_CASE("the nth decision depends on the seed and on nothing else", "[net][conditions]") {
	const DirectionConditions rough{
		.LatencySeconds = 0.1,
		.JitterSeconds = 0.05,
		.LossChance = 0.1f,
		.BurstChance = 0.02f,
		.BurstDatagrams = 4.0f,
		.DuplicateChance = 0.05f,
		.ReorderChance = 0.05f,
	};
	// Another size and another pace for every datagram.
	const auto run = [&rough](uint32_t seed, double pace, size_t bytes) {
		LinkConditioner link(rough, seed);
		std::vector<DatagramFate> fates;
		for (int index = 0; index < 4000; index++)
			fates.push_back(link.Offer(bytes + static_cast<size_t>(index % 7), index * pace));
		return fates;
	};
	const auto same = [](const std::vector<DatagramFate> &left, const std::vector<DatagramFate> &right) {
		size_t agreed = 0;
		for (size_t index = 0; index < left.size(); index++) {
			agreed += left[index].Lost == right[index].Lost &&
					  left[index].Duplicate == right[index].Duplicate &&
					  left[index].Reorder == right[index].Reorder &&
					  left[index].DelaySeconds == right[index].DelaySeconds;
		}
		return agreed;
	};
	const auto first = run(7, 0.001, 100);
	CHECK(same(first, run(7, 0.25, 1100)) == first.size());
	CHECK(same(first, run(8, 0.001, 100)) < first.size());

	// A limit and an interruption take datagrams by the clock. What they leave
	// has the fate it had without them.
	DirectionConditions limited = rough;
	limited.BytesPerSecond = 50'000.0;
	limited.QueueBytes = 4000;
	limited.InterruptAtSeconds = 1.0;
	limited.InterruptForSeconds = 0.5;
	LinkConditioner narrow(limited, 7);
	size_t queued = 0;
	size_t interrupted = 0;
	for (size_t index = 0; index < first.size(); index++) {
		const DatagramFate fate = narrow.Offer(100, static_cast<double>(index) * 0.001);
		queued += fate.Lost == LossCause::Queue;
		interrupted += fate.Lost == LossCause::Interrupted;
		if (fate.Lost == LossCause::Queue || fate.Lost == LossCause::Interrupted) continue;
		CHECK(fate.Lost == first[index].Lost);
		CHECK(fate.Reorder == first[index].Reorder);
		CHECK(fate.DelaySeconds >= first[index].DelaySeconds);
	}
	CHECK(queued > 0);
	CHECK(interrupted == 500);
}

TEST_CASE("the rates that come out are the rates asked for", "[net][conditions]") {
	constexpr int DATAGRAMS = 100'000;
	for (const float asked : {0.01f, 0.05f, 0.15f, 0.30f}) {
		INFO(asked);
		LinkConditioner link({.LossChance = asked}, 3);
		int lost = 0;
		for (int index = 0; index < DATAGRAMS; index++)
			lost += link.Offer(100, 0.0).Lost == LossCause::Chance;
		// Five standard deviations of a binomial count.
		const double expected = DATAGRAMS * static_cast<double>(asked);
		CHECK(std::abs(lost - expected) < 5.0 * std::sqrt(expected * (1.0 - static_cast<double>(asked))));
	}

	LinkConditioner bursts({.BurstChance = 0.01f, .BurstDatagrams = 8.0f}, 3);
	int lost = 0;
	int runs = 0;
	bool inside = false;
	for (int index = 0; index < DATAGRAMS; index++) {
		const bool gone = bursts.Offer(100, 0.0).Lost == LossCause::Burst;
		lost += gone;
		runs += gone && !inside;
		inside = gone;
	}
	// About 900 bursts, so the mean length is known to a few percent.
	CHECK(static_cast<double>(lost) / runs == Catch::Approx(8.0).epsilon(0.15));
	CHECK(static_cast<double>(lost) / DATAGRAMS == Catch::Approx(0.08 / 1.08).epsilon(0.15));
}

TEST_CASE("a limited link delays what it queues and loses what does not fit", "[net][conditions]") {
	std::string error;
	// Twice what the link carries, for ten seconds.
	const DirectionConditions narrow{.BytesPerSecond = 10'000.0, .QueueBytes = 5000};
	LinkConditioner link(narrow, 1);
	size_t carried = 0;
	double longest = 0.0;
	for (int index = 0; index < 200; index++) {
		const double now = index * 0.05;
		const DatagramFate fate = link.Offer(1000, now);
		CHECK(link.QueuedBytes(now) <= narrow.QueueBytes + 0.001);
		if (fate.Lost != LossCause::None) continue;
		carried += 1000;
		longest = std::max(longest, fate.DelaySeconds);
	}
	// What it carries in the time, and one queue over.
	CHECK(carried >= 100'000);
	CHECK(carried <= 106'000);
	CHECK(longest == Catch::Approx(0.5).margin(0.051));

	// Quiet for longer than the queue takes, and it is empty again.
	CHECK(link.Offer(1000, 60.0).DelaySeconds == Catch::Approx(0.1));

	// One datagram bigger than the whole queue still crosses an idle link.
	LinkConditioner tiny({.BytesPerSecond = 1000.0, .QueueBytes = 100}, 1);
	CHECK(tiny.Offer(1200, 0.0).Lost == LossCause::None);
	CHECK(tiny.Offer(10, 0.0).Lost == LossCause::Queue);

	// A rate so low that one datagram takes hours. Once it is raised the link owes
	// those bytes at the new rate, and a change that raises nothing changes nothing.
	const auto crawl = ParseProfileSpec("off,rate-kbps=0.001", {}, error);
	REQUIRE(crawl);
	LinkConditioner slow(crawl->Up, 1);
	CHECK(slow.Offer(1200, 0.0).DelaySeconds > 9000.0);
	slow.SetConditions(crawl->Up, 1.0);
	CHECK(slow.Offer(10, 1.0).DelaySeconds > 9000.0);
	slow.SetConditions(narrow, 2.0);
	CHECK(slow.QueuedBytes(2.0) == Catch::Approx(1210.0).margin(1.0));
	CHECK(slow.Offer(1000, 2.5).DelaySeconds == Catch::Approx(0.1));
}

TEST_CASE("an interruption comes when it is due and again when it repeats", "[net][conditions]") {
	const DirectionConditions once{.InterruptAtSeconds = 2.0, .InterruptForSeconds = 1.0};
	CHECK_FALSE(once.Interrupted(1.99));
	CHECK(once.Interrupted(2.0));
	CHECK_FALSE(once.Interrupted(3.0));
	CHECK_FALSE(once.Interrupted(100.5));

	DirectionConditions again = once;
	again.InterruptEverySeconds = 10.0;
	CHECK(again.Interrupted(12.5));
	CHECK_FALSE(again.Interrupted(13.5));

	// Asked for part way through a run, it is counted from there.
	LinkConditioner link({.LatencySeconds = 0.01}, 1);
	CHECK(link.Offer(10, 0.0).Lost == LossCause::None);
	link.SetConditions({.InterruptForSeconds = 1.0}, 0.0);
	CHECK(link.Offer(10, 50.0).Lost == LossCause::Interrupted);
	CHECK(link.Offer(10, 51.0).Lost == LossCause::None);
	CHECK(link.Offered() == 3);
}

TEST_CASE("the command line gives a program its network, or says why it cannot", "[net][conditions]") {
	const auto read =
		[](std::vector<std::string> words, NetworkSetup &into, std::string &error, bool allowed) {
			engine::core::Arguments arguments("program", "");
			DeclareConditionOptions(arguments);
			words.insert(words.begin(), "program");
			std::vector<char *> raw;
			for (std::string &word : words)
				raw.push_back(word.data());
			REQUIRE(arguments.Parse(static_cast<int>(raw.size()), raw.data()).Ok);
			error.clear();
			return ReadConditionOptions(arguments, into, error, allowed);
		};

	NetworkSetup setup;
	std::string error;
	REQUIRE(read({}, setup, error, true));
	CHECK_FALSE(setup.Profile.Active());
	CHECK(setup.Arguments.empty());

	const std::vector<std::string> words{"--net-profile", "mobile,latency-ms=90", "--net-seed", "7"};
	REQUIRE(read(words, setup, error, true));
	CHECK(setup.Profile.Name == "mobile*");
	CHECK(setup.Profile.Up.LatencySeconds == Catch::Approx(0.09));
	CHECK(setup.Seed == 7);

	// What it hands a process it starts reads back as the same network.
	NetworkSetup child;
	REQUIRE(read(setup.Arguments, child, error, true));
	CHECK(child.Profile == setup.Profile);
	CHECK(child.Seed == setup.Seed);

	for (const std::vector<std::string> &refused : std::vector<std::vector<std::string>>{
			 {"--net-profile", "nowhere"},
			 {"--net-profile", "mobile,loss-percent=200"},
			 {"--net-profiles", "/no/such/file"},
			 {"--net-seed", "-1"},
			 {"--net-seed", "4294967296"},
			 {"--net-seed", "many"},
		 }) {
		INFO(refused[0] << " " << refused[1]);
		CHECK_FALSE(read(refused, setup, error, true));
		CHECK_FALSE(error.empty());
		CHECK(setup.Seed == 7);
	}

	// A shipping build answers a person who asks, and runs for one who does not.
	NetworkSetup shipped;
	CHECK(read({}, shipped, error, false));
	CHECK_FALSE(read({"--net-seed", "3"}, shipped, error, false));
	CHECK_FALSE(read(words, shipped, error, false));
	CHECK(error.find("--net-profile") != std::string::npos);
	CHECK_FALSE(shipped.Profile.Active());
}
