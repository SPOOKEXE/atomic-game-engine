// The record behind the inspector: when it samples, what it forgets, and that a
// difference of two samples is what happened between them.

#include <engine/replication/LinkHistory.hpp>
#include <engine/replication/QuicSession.hpp>
#include <engine/replication/Session.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.replication.linkhistory")

using namespace engine;
using namespace engine::replication;

TEST_CASE("a link history keeps a minute and answers any part of it", "[replication][inspector]") {
	LinkHistory history;
	CHECK(history.Due(0.0));
	CHECK(history.Over(1.0).AtSeconds == 0.0);

	const auto add = [&](double at, uint64_t bytes) {
		LinkSample sample;
		sample.AtSeconds = at;
		sample.Link.BytesReceived = bytes;
		sample.Link.QueueMilliseconds = static_cast<float>(bytes);
		sample.Rows = bytes * 2;
		history.Add(sample);
	};
	for (size_t index = 0; index < LinkHistory::MAXIMUM_SAMPLES + 50; index++)
		add(static_cast<double>(index) * LinkHistory::INTERVAL_SECONDS, index * 10);
	CHECK(history.Size() == LinkHistory::MAXIMUM_SAMPLES);
	const double newest = history.Ago(0).AtSeconds;
	CHECK(history.Ago(history.Size() - 1).Link.BytesReceived == 500);
	CHECK_FALSE(history.Due(newest + LinkHistory::INTERVAL_SECONDS * 0.5));
	CHECK(history.Due(newest + LinkHistory::INTERVAL_SECONDS));

	LinkSample change = history.Over(1.0);
	CHECK(change.AtSeconds == Catch::Approx(1.0));
	CHECK(change.Link.BytesReceived == 100);
	CHECK(change.Rows == 200);
	// A level is the newest and not a difference.
	CHECK(change.Link.QueueMilliseconds == history.Ago(0).Link.QueueMilliseconds);
	CHECK(history.Over(1e9).Link.BytesReceived == (LinkHistory::MAXIMUM_SAMPLES - 1) * 10);

	// A new connection counts from zero, and what changed is its own total.
	add(newest + 0.1, 30);
	CHECK(history.Over(0.1).Link.BytesReceived == 30);

	// Another clock starts another record.
	add(0.0, 1);
	CHECK(history.Size() == 1);
}

TEST_CASE("every message kind is on one channel", "[replication][inspector]") {
	TrafficBreakdown traffic;
	for (size_t kind = 0; kind < MESSAGE_KINDS; kind++) {
		traffic.Messages[kind] = 1;
		traffic.Bytes[kind] = 10 + kind;
		// The two wires agree about what may be lost.
		const auto named = static_cast<MessageKind>(kind);
		CHECK(QuicRouteFor(named).Reliable == (ChannelFor(named) == net::ChannelKind::Reliable));
	}
	const ChannelTraffic reliable = TrafficOn(traffic, net::ChannelKind::Reliable);
	const ChannelTraffic unreliable = TrafficOn(traffic, net::ChannelKind::Unreliable);
	CHECK(reliable.Messages + unreliable.Messages == MESSAGE_KINDS);
	CHECK(reliable.Bytes + unreliable.Bytes == traffic.TotalBytes());
}
