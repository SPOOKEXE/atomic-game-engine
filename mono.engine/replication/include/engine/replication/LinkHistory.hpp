#pragma once

// What one connection did over the last minute, for a person or a tool that
// asks why it is bad.
//
// A `LinkSample` is every counter one end holds, read at one moment. A
// `LinkHistory` keeps ten a second and answers what happened between any two of
// them, so nothing under it has to know about time or rates.
//
// The client's panel, Studio's panel, the `network_inspect` control tool and the
// network lab all read this one form.
//
// @tier L13 · shared

#include <engine/net/ConnectionStats.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/replication/Prediction.hpp>
#include <engine/replication/Protocol.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::replication {
	class Connector;
	class Listener;

	// Every counter one end of a connection holds. All are totals since it
	// opened, apart from those named as levels.
	//
	// @since v0.28
	struct LinkSample {
		double AtSeconds = 0.0;
		uint64_t Tick = 0;

		net::ConnectionStats Link;
		TrafficBreakdown Sent;
		TrafficBreakdown Received;

		// What simulated conditions did here. Zero without any.
		//@{
		net::LossStatistics Arriving;
		net::LossStatistics Leaving;
		//@}

		// Rows of replicated state: carried by the client's deltas on a client,
		// and offered to clients by publishes on a server.
		uint64_t Rows = 0;

		// Rows a server owed its clients after the last publish. A level.
		uint64_t RowsBehind = 0;

		// Ticks a part of which never arrived, and messages about a tick already
		// passed. A client's.
		//@{
		uint64_t Incomplete = 0;
		uint64_t Stale = 0;
		//@}

		PredictionTotals Prediction;
	};

	// A sample of a client's end. The caller fills in what the connector does not
	// hold: the conditions, and the prediction.
	LinkSample SampleOf(const Connector &connector, double nowSeconds);

	// A sample of a server's end, over every client: totals are added up, and the
	// round trip and the queue are those of the worst client.
	LinkSample SampleOf(const Listener &listener, uint64_t tick, double nowSeconds);

	// Messages and bytes of one reliability class.
	//
	// @since v0.28
	struct ChannelTraffic {
		uint64_t Messages = 0;
		uint64_t Bytes = 0;
	};

	// The part of `traffic` that travels on one channel. A kind always travels on
	// the same one, whichever wire is underneath.
	ChannelTraffic TrafficOn(const TrafficBreakdown &traffic, net::ChannelKind channel);

	// Samples at a steady rate, the oldest overwritten first.
	//
	// @since v0.28
	class LinkHistory {
	  public:
		static constexpr double INTERVAL_SECONDS = 0.1;
		static constexpr size_t MAXIMUM_SAMPLES = 600;

		// Whether it is time for another sample. A caller asks first because
		// taking a sample costs more than keeping one.
		bool Due(double nowSeconds) const;

		// Keeps a sample. One with an earlier time than the newest starts the
		// history again: the clock, or the connection, is another one.
		void Add(const LinkSample &sample);

		void Clear();

		size_t Size() const {
			return Samples.size();
		}

		// A sample by age, zero for the newest. `ago` must be below `Size`.
		const LinkSample &Ago(size_t ago) const;

		// What changed over the last `seconds`, or over all there is when that is
		// less. Totals are differences, levels are the newest, and `AtSeconds` is
		// the time covered. Empty with fewer than two samples.
		LinkSample Over(double seconds) const;

	  private:
		// A ring once it is full; `Next` is then the oldest.
		std::vector<LinkSample> Samples;
		size_t Next = 0;
	};
}
