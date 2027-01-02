#include <engine/core/Assert.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/replication/Session.hpp>

#include <algorithm>

namespace engine::replication {

	namespace {
		// A counter that went backwards belongs to a new connection, whose own
		// total is then what changed.
		uint64_t Since(uint64_t newest, uint64_t oldest) {
			return newest >= oldest ? newest - oldest : newest;
		}

		TrafficBreakdown Since(const TrafficBreakdown &newest, const TrafficBreakdown &oldest) {
			TrafficBreakdown change;
			for (size_t kind = 0; kind < MESSAGE_KINDS; kind++) {
				change.Messages[kind] = Since(newest.Messages[kind], oldest.Messages[kind]);
				change.Bytes[kind] = Since(newest.Bytes[kind], oldest.Bytes[kind]);
			}
			change.UnknownMessages = Since(newest.UnknownMessages, oldest.UnknownMessages);
			change.UnknownBytes = Since(newest.UnknownBytes, oldest.UnknownBytes);
			return change;
		}

		net::LossStatistics Since(const net::LossStatistics &newest, const net::LossStatistics &oldest) {
			net::LossStatistics change = newest;
			for (const auto counter : {
					 &net::LossStatistics::Arrived,
					 &net::LossStatistics::ArrivedBytes,
					 &net::LossStatistics::Delivered,
					 &net::LossStatistics::DeliveredBytes,
					 &net::LossStatistics::Dropped,
					 &net::LossStatistics::DroppedInBurst,
					 &net::LossStatistics::DroppedInQueue,
					 &net::LossStatistics::DroppedInterrupted,
					 &net::LossStatistics::Duplicated,
					 &net::LossStatistics::Reordered,
					 &net::LossStatistics::Delayed,
					 &net::LossStatistics::Refused,
				 }) {
				change.*counter = Since(newest.*counter, oldest.*counter);
			}
			return change;
		}

		// The totals of `ConnectionStats`, which are what adds up over clients and
		// subtracts over time. The rest are levels.
		constexpr uint64_t net::ConnectionStats::*LINK_TOTALS[] = {
			&net::ConnectionStats::BytesReceived,
			&net::ConnectionStats::BytesSent,
			&net::ConnectionStats::PacketsReceived,
			&net::ConnectionStats::PacketsSent,
			&net::ConnectionStats::PacketsRefused,
			&net::ConnectionStats::PacketsStale,
			&net::ConnectionStats::SendsOverBudget,
			&net::ConnectionStats::SendsOverAllowance,
			&net::ConnectionStats::SendsLost,
			&net::ConnectionStats::PacketsLost,
		};

		void AddTo(TrafficBreakdown &into, const TrafficBreakdown &more) {
			for (size_t kind = 0; kind < MESSAGE_KINDS; kind++) {
				into.Messages[kind] += more.Messages[kind];
				into.Bytes[kind] += more.Bytes[kind];
			}
			into.UnknownMessages += more.UnknownMessages;
			into.UnknownBytes += more.UnknownBytes;
		}
	}

	LinkSample SampleOf(const Connector &connector, double nowSeconds) {
		LinkSample sample;
		sample.AtSeconds = nowSeconds;
		sample.Tick = connector.Applied();
		sample.Link = connector.LinkStats();
		sample.Sent = connector.Stats().Sent;
		sample.Received = connector.Stats().Received;
		const Replica::Statistics &replica = connector.ReplicaStats();
		sample.Rows = replica.Rows;
		sample.Incomplete = replica.Incomplete;
		sample.Stale = replica.Stale;
		return sample;
	}

	LinkSample SampleOf(const Listener &listener, uint64_t tick, double nowSeconds) {
		LinkSample sample;
		sample.AtSeconds = nowSeconds;
		sample.Tick = tick;
		for (const Listener::ClientLink &client : listener.Links()) {
			for (const auto counter : LINK_TOTALS)
				sample.Link.*counter += client.Link.*counter;
			sample.Link.SendAllowanceBytes += client.Link.SendAllowanceBytes;
			const auto worst = [&](float net::ConnectionStats::*level) {
				sample.Link.*level = std::max(sample.Link.*level, client.Link.*level);
			};
			worst(&net::ConnectionStats::RoundTripMilliseconds);
			worst(&net::ConnectionStats::RoundTripVarianceMilliseconds);
			worst(&net::ConnectionStats::QueueMilliseconds);
			worst(&net::ConnectionStats::SinceLastReceiveSeconds);
			AddTo(sample.Sent, client.Sent);
			AddTo(sample.Received, client.Received);
			sample.RowsBehind += listener.Authority().StatusOf(client.Client).Behind;
		}
		sample.Rows = listener.RowsOffered();
		return sample;
	}

	ChannelTraffic TrafficOn(const TrafficBreakdown &traffic, net::ChannelKind channel) {
		ChannelTraffic on;
		for (size_t kind = 0; kind < MESSAGE_KINDS; kind++) {
			if (ChannelFor(static_cast<MessageKind>(kind)) != channel) continue;
			on.Messages += traffic.Messages[kind];
			on.Bytes += traffic.Bytes[kind];
		}
		return on;
	}

	bool LinkHistory::Due(double nowSeconds) const {
		if (Samples.empty()) return true;
		const double since = nowSeconds - Ago(0).AtSeconds;
		// A caller on a tick lands a hair before the interval as often as after.
		return since < 0.0 || since >= INTERVAL_SECONDS - 1e-6;
	}

	void LinkHistory::Add(const LinkSample &sample) {
		if (!Samples.empty() && sample.AtSeconds < Ago(0).AtSeconds) Clear();
		if (Samples.size() < MAXIMUM_SAMPLES) {
			Samples.push_back(sample);
			return;
		}
		Samples[Next] = sample;
		Next = (Next + 1) % MAXIMUM_SAMPLES;
	}

	void LinkHistory::Clear() {
		Samples.clear();
		Next = 0;
	}

	const LinkSample &LinkHistory::Ago(size_t ago) const {
		ENGINE_ASSERT(ago < Samples.size());
		return Samples[(Next + Samples.size() - 1 - ago) % Samples.size()];
	}

	LinkSample LinkHistory::Over(double seconds) const {
		if (Samples.size() < 2) return {};
		const LinkSample &newest = Ago(0);
		size_t back = 1;
		while (back + 1 < Samples.size() && newest.AtSeconds - Ago(back).AtSeconds < seconds - 1e-6)
			back++;
		const LinkSample &oldest = Ago(back);

		LinkSample change = newest;
		change.AtSeconds = newest.AtSeconds - oldest.AtSeconds;
		change.Tick = Since(newest.Tick, oldest.Tick);
		for (const auto counter : LINK_TOTALS)
			change.Link.*counter = Since(newest.Link.*counter, oldest.Link.*counter);
		change.Sent = Since(newest.Sent, oldest.Sent);
		change.Received = Since(newest.Received, oldest.Received);
		change.Arriving = Since(newest.Arriving, oldest.Arriving);
		change.Leaving = Since(newest.Leaving, oldest.Leaving);
		change.Rows = Since(newest.Rows, oldest.Rows);
		change.Incomplete = Since(newest.Incomplete, oldest.Incomplete);
		change.Stale = Since(newest.Stale, oldest.Stale);
		PredictionTotals &prediction = change.Prediction;
		prediction.Reconciles = Since(newest.Prediction.Reconciles, oldest.Prediction.Reconciles);
		prediction.Corrections = Since(newest.Prediction.Corrections, oldest.Prediction.Corrections);
		prediction.Snaps = Since(newest.Prediction.Snaps, oldest.Prediction.Snaps);
		prediction.Distance = newest.Prediction.Distance >= oldest.Prediction.Distance
								  ? newest.Prediction.Distance - oldest.Prediction.Distance
								  : newest.Prediction.Distance;
		return change;
	}
}
