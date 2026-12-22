// The arithmetic that turns two hundred session reports into the dozen numbers
// somebody compares between two runs.
//
// The failure worth catching is a summary that averages away what a load test is
// looking for, so these are about the distribution and about which sessions
// count towards which figure.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <loadtest/Statistics.hpp>
#include <vector>

TEST_SUITE_ID("tools.loadtest.statistics")

using loadtest::SessionReport;
using loadtest::Stage;
using loadtest::Summarise;

TEST_CASE("a percentile is a reading somebody actually took", "[loadtest]") {
	const std::vector<double> readings{1.0, 2.0, 3.0, 4.0, 100.0};

	// Nearest-rank, not interpolated: an interpolated p99 over five readings
	// reports a number no session measured.
	REQUIRE(loadtest::Percentile(readings, 0.0) == 1.0);
	REQUIRE(loadtest::Percentile(readings, 0.5) == 3.0);
	REQUIRE(loadtest::Percentile(readings, 0.99) == 100.0);
	REQUIRE(loadtest::Percentile({}, 0.5) == 0.0);
}

TEST_CASE("sessions count under their final stage, and admission counts apart", "[loadtest]") {
	// **The number an operator reads first when a run goes wrong.** Admission is
	// the handshake and joining is the whole world having arrived, so counting
	// admissions by final stage would report a streaming failure as an admission
	// failure - which sends the reader to the wrong half of the server.
	std::vector<SessionReport> reports(4);
	reports[0].Final = Stage::Playing;
	reports[0].AdmitSeconds = 0.2;
	reports[0].JoinSeconds = 1.5;
	reports[1].Final = Stage::Playing;
	reports[1].AdmitSeconds = 0.3;
	reports[1].JoinSeconds = 1.5;
	reports[2].Final = Stage::TimedOut;
	reports[2].AdmitSeconds = 0.4;
	reports[3].Final = Stage::Refused;

	const loadtest::Summary summary = Summarise(reports, 10.0);
	CHECK(summary.Sessions == 4);
	CHECK(summary.Playing == 2);
	CHECK(summary.TimedOut == 1);
	CHECK(summary.Refused == 1);
	CHECK(summary.Streaming == 0);
	CHECK(summary.Admitted == 3);
	CHECK(summary.JoinP50Seconds == 1.5);
}

TEST_CASE("the join distribution keeps the tail a mean would hide", "[loadtest]") {
	std::vector<SessionReport> reports(100);
	for (size_t index = 0; index < reports.size(); index++) {
		reports[index].Final = Stage::Playing;
		reports[index].AdmitSeconds = 0.1;
		// Ninety-five quick joins and five that took ten seconds. The mean barely
		// moves; p99 is the whole point of carrying the distribution.
		reports[index].JoinSeconds = index >= 95 ? 10.0 : 0.5;
	}

	const loadtest::Summary summary = Summarise(reports, 20.0);
	REQUIRE(summary.JoinMeanSeconds < 1.0);
	REQUIRE(summary.JoinP50Seconds == 0.5);
	REQUIRE(summary.JoinP99Seconds == 10.0);
}

TEST_CASE("traffic totals become a rate against the run's own clock", "[loadtest]") {
	std::vector<SessionReport> reports(2);
	reports[0].BytesSent = 1000;
	reports[0].BytesReceived = 40000;
	reports[1].BytesSent = 1000;
	reports[1].BytesReceived = 40000;

	const loadtest::Summary summary = Summarise(reports, 4.0);
	REQUIRE(summary.BytesSent == 2000);
	REQUIRE(summary.BytesReceived == 80000);
	REQUIRE(summary.SentBytesPerSecond == 500.0);
	REQUIRE(summary.ReceivedBytesPerSecond == 20000.0);
}

TEST_CASE("the smallest replica is a real reading and not a zero", "[loadtest]") {
	// Two numbers because one would hide the case worth catching: clients seeing
	// different amounts of the world is interest management working, and one
	// client seeing none of it is a client that never really joined. A smallest
	// that started at zero would report the first every time.
	std::vector<SessionReport> reports(3);
	reports[0].Entities = 500;
	reports[1].Entities = 480;
	reports[2].Entities = 512;

	const loadtest::Summary summary = Summarise(reports, 1.0);
	REQUIRE(summary.SmallestReplica == 480);
	REQUIRE(summary.LargestReplica == 512);
}

TEST_CASE("player handles and replicated character movement stay visible", "[loadtest]") {
	std::vector<SessionReport> reports(3);
	reports[0].Final = Stage::Playing;
	reports[0].PlayerId = 101;
	reports[0].CharacterMovement = 2.5;
	reports[1].Final = Stage::Playing;
	reports[1].PlayerId = 102;
	reports[1].CharacterMovement = 0.75;
	reports[2].Final = Stage::Playing;
	reports[2].PlayerId = 102;

	const loadtest::Summary summary = Summarise(reports, 1.0);
	REQUIRE(summary.UniquePlayerIds == 2);
	REQUIRE(summary.MovingCharacters == 2);
	REQUIRE(summary.CharacterMovement == 3.25);
}

TEST_CASE("the apply cost is a mean over polls and not over sessions", "[loadtest]") {
	// A session that joined late polled fewer times, so dividing by the session
	// count reports a per-poll cost that is really a per-session one - and the
	// question this answers is whether one poll fits in a tick.
	std::vector<SessionReport> reports(2);
	reports[0].ApplyMicroseconds = 1000.0;
	reports[0].Polls = 100;
	reports[1].ApplyMicroseconds = 500.0;
	reports[1].Polls = 25;

	const loadtest::Summary summary = Summarise(reports, 1.0);
	REQUIRE(summary.Polls == 125);
	REQUIRE(summary.ApplyMeanMicroseconds == 12.0);
}

TEST_CASE("a run with no sessions summarises to nothing rather than dividing by zero", "[loadtest]") {
	const loadtest::Summary summary = Summarise({}, 0.0);
	REQUIRE(summary.Sessions == 0);
	REQUIRE(summary.ApplyMeanMicroseconds == 0.0);
	REQUIRE(summary.SentBytesPerSecond == 0.0);
	REQUIRE(summary.SmallestReplica == 0);
	REQUIRE_FALSE(loadtest::Describe(summary).empty());
}

TEST_CASE("clients on a bad network are not averaged into those on a good one", "[loadtest]") {
	std::vector<SessionReport> reports(4);
	for (size_t index = 0; index < reports.size(); index++) {
		SessionReport &report = reports[index];
		const bool poor = index % 2 == 1;
		report.Network = poor ? "poor" : "wifi";
		report.Final = index == 3 ? Stage::TimedOut : Stage::Playing;
		report.JoinSeconds = index == 3 ? 0.0 : (poor ? 4.0 : 0.5);
		report.RoundTripMilliseconds = poor ? 300.0 : 20.0;
		report.PacketsSent = 100;
		report.SendsLost = poor ? 10 : 0;
		report.Applied = poor ? 50 : 100;
	}
	const loadtest::Summary summary = Summarise(reports, 1.0);
	REQUIRE(summary.Networks.size() == 2);
	const loadtest::NetworkGroup &wifi = summary.Networks[0];
	const loadtest::NetworkGroup &poor = summary.Networks[1];
	CHECK(wifi.Name == "wifi");
	CHECK(wifi.Playing == 2);
	CHECK(wifi.JoinP95Seconds == 0.5);
	CHECK(poor.Sessions == 2);
	CHECK(poor.Playing == 1);
	CHECK(poor.JoinP95Seconds == 4.0);
	CHECK(poor.RoundTripP50Milliseconds == 300.0);
	CHECK(poor.SendsLostShare == 0.1);
	CHECK(poor.MeanApplied == 50.0);
	CHECK(loadtest::Describe(summary).find("poor") != std::string::npos);

	// With one real network there is nothing to split.
	const std::vector<SessionReport> plain(2);
	CHECK(loadtest::Describe(Summarise(plain, 1.0)).find("by simulated network") == std::string::npos);
}
