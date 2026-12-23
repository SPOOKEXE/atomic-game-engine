#include <algorithm>
#include <cstdio>
#include <loadtest/Statistics.hpp>
#include <unordered_set>

namespace loadtest {

	namespace {
		// One row of the report. Kept to a helper so the block lines up whatever
		// the numbers are - a report an operator diffs between two runs has to
		// diff cleanly.
		void Line(std::string &into, const char *label, const char *format, double value) {
			char text[256];
			std::snprintf(text, sizeof(text), format, value);
			char row[320];
			std::snprintf(row, sizeof(row), "  %-28s %s\n", label, text);
			into += row;
		}

		void Count(std::string &into, const char *label, uint64_t value) {
			char row[320];
			std::snprintf(row, sizeof(row), "  %-28s %llu\n", label, static_cast<unsigned long long>(value));
			into += row;
		}
	}

	double Percentile(std::vector<double> readings, double fraction) {
		if (readings.empty()) {
			return 0.0;
		}
		std::sort(readings.begin(), readings.end());
		const auto rank = static_cast<size_t>(fraction * static_cast<double>(readings.size() - 1) + 0.5);
		return readings[std::min(rank, readings.size() - 1)];
	}

	namespace {
		std::vector<NetworkGroup> GroupByNetwork(std::span<const SessionReport> reports) {
			std::vector<NetworkGroup> groups;
			for (const SessionReport &report : reports)
				if (std::ranges::find(groups, report.Network, &NetworkGroup::Name) == groups.end())
					groups.push_back({.Name = report.Network});
			for (NetworkGroup &group : groups) {
				std::vector<double> joined;
				std::vector<double> roundTrips;
				uint64_t sent = 0;
				uint64_t lost = 0;
				uint64_t applied = 0;
				for (const SessionReport &report : reports) {
					if (report.Network != group.Name) continue;
					group.Sessions++;
					if (report.Final == Stage::Playing) group.Playing++;
					if (report.JoinSeconds > 0.0) joined.push_back(report.JoinSeconds);
					if (report.RoundTripMilliseconds > 0.0)
						roundTrips.push_back(report.RoundTripMilliseconds);
					sent += report.PacketsSent;
					lost += report.SendsLost;
					applied += report.Applied;
					group.BytesReceived += report.BytesReceived;
					group.Incomplete += report.Incomplete;
					if (report.CharacterMovement > 0.001) group.MovingCharacters++;
				}
				group.JoinP50Seconds = Percentile(joined, 0.50);
				group.JoinP95Seconds = Percentile(joined, 0.95);
				group.RoundTripP50Milliseconds = Percentile(roundTrips, 0.50);
				group.SendsLostShare =
					sent == 0 ? 0.0 : static_cast<double>(lost) / static_cast<double>(sent);
				group.MeanApplied = static_cast<double>(applied) / static_cast<double>(group.Sessions);
			}
			return groups;
		}
	}

	Summary Summarise(std::span<const SessionReport> reports, double seconds) {
		Summary summary;
		summary.Sessions = reports.size();
		summary.Networks = GroupByNetwork(reports);
		summary.Seconds = seconds;

		std::vector<double> admitted;
		std::vector<double> joined;
		std::unordered_set<uint64_t> playerIds;
		double admitTotal = 0.0;
		double joinTotal = 0.0;

		bool first = true;
		for (const SessionReport &report : reports) {
			switch (report.Final) {
			case Stage::Dialling:
				summary.Dialling++;
				break;
			case Stage::Streaming:
				summary.Streaming++;
				break;
			case Stage::Playing:
				summary.Playing++;
				break;
			case Stage::Refused:
				summary.Refused++;
				break;
			case Stage::TimedOut:
				summary.TimedOut++;
				break;
			}

			// The time rather than the stage, because a session that was admitted
			// and then timed out was still admitted - and a run where that is
			// happening is exactly the one an operator is looking at.
			if (report.AdmitSeconds > 0.0) {
				summary.Admitted++;
				admitted.push_back(report.AdmitSeconds);
				admitTotal += report.AdmitSeconds;
			}
			if (report.JoinSeconds > 0.0) {
				joined.push_back(report.JoinSeconds);
				joinTotal += report.JoinSeconds;
			}

			summary.BytesSent += report.BytesSent;
			summary.BytesReceived += report.BytesReceived;
			summary.PacketsSent += report.PacketsSent;
			summary.PacketsReceived += report.PacketsReceived;
			summary.PacketsLost += report.PacketsLost;
			summary.SendsLost += report.SendsLost;

			summary.InputsSent += report.InputsSent;
			summary.InputsRefused += report.InputsRefused;
			summary.Applied += report.Applied;
			summary.Deltas += report.Deltas;
			summary.Incomplete += report.Incomplete;
			summary.Refusals += report.Refusals;
			if (report.PlayerId != 0) playerIds.insert(report.PlayerId);
			if (report.CharacterMovement > 0.001) summary.MovingCharacters++;
			summary.CharacterMovement += report.CharacterMovement;

			summary.ApplyTotalMilliseconds += report.ApplyMicroseconds / 1000.0;
			summary.Polls += report.Polls;

			summary.SmallestReplica =
				first ? report.Entities : std::min(summary.SmallestReplica, report.Entities);
			summary.LargestReplica = std::max(summary.LargestReplica, report.Entities);
			first = false;
		}

		if (!admitted.empty()) {
			summary.AdmitMeanSeconds = admitTotal / static_cast<double>(admitted.size());
			summary.AdmitP50Seconds = Percentile(admitted, 0.50);
			summary.AdmitP99Seconds = Percentile(admitted, 0.99);
		}
		if (!joined.empty()) {
			summary.JoinMeanSeconds = joinTotal / static_cast<double>(joined.size());
			summary.JoinP50Seconds = Percentile(joined, 0.50);
			summary.JoinP95Seconds = Percentile(joined, 0.95);
			summary.JoinP99Seconds = Percentile(joined, 0.99);
		}

		if (summary.Polls > 0) {
			summary.ApplyMeanMicroseconds =
				summary.ApplyTotalMilliseconds * 1000.0 / static_cast<double>(summary.Polls);
		}
		summary.UniquePlayerIds = playerIds.size();
		if (seconds > 0.0) {
			summary.SentBytesPerSecond = static_cast<double>(summary.BytesSent) / seconds;
			summary.ReceivedBytesPerSecond = static_cast<double>(summary.BytesReceived) / seconds;
		}

		return summary;
	}

	std::string Describe(const Summary &summary) {
		std::string text;
		text += "load test\n";

		Count(text, "sessions", summary.Sessions);
		Count(text, "admitted", summary.Admitted);
		Count(text, "playing at the end", summary.Playing);
		Count(text, "still streaming", summary.Streaming);
		Count(text, "never admitted", summary.Dialling);
		// **"gave up" and not "refused", because the connector cannot tell them
		// apart and the wrong word sends an operator to the wrong place.**
		// `Connector::Rejected` is true both when the server said no and when
		// nothing answered inside `ConnectorSettings::AttemptSeconds` on either
		// transport - and a server too busy to answer a handshake is by far the
		// commoner of the two under load. The connector logs which it was, per
		// session, with the transport named.
		Count(text, "gave up dialling", summary.Refused);
		Count(text, "timed out", summary.TimedOut);

		Line(text, "run seconds", "%.2f", summary.Seconds);

		text += "\nadmission and join, seconds\n";
		Line(text, "admit mean", "%.3f", summary.AdmitMeanSeconds);
		Line(text, "admit p50", "%.3f", summary.AdmitP50Seconds);
		Line(text, "admit p99", "%.3f", summary.AdmitP99Seconds);
		Line(text, "join mean", "%.3f", summary.JoinMeanSeconds);
		Line(text, "join p50", "%.3f", summary.JoinP50Seconds);
		Line(text, "join p95", "%.3f", summary.JoinP95Seconds);
		Line(text, "join p99", "%.3f", summary.JoinP99Seconds);

		text += "\ntraffic, measured at the sockets\n";
		Count(text, "bytes sent", summary.BytesSent);
		Count(text, "bytes received", summary.BytesReceived);
		Line(text, "bytes sent per second", "%.0f", summary.SentBytesPerSecond);
		Line(text, "bytes received per second", "%.0f", summary.ReceivedBytesPerSecond);
		Count(text, "packets sent", summary.PacketsSent);
		Count(text, "packets received", summary.PacketsReceived);
		Count(text, "packets lost arriving", summary.PacketsLost);
		Count(text, "packets lost leaving", summary.SendsLost);

		// Only when there is something to tell apart from the totals.
		if (summary.Networks.size() > 1 ||
			(!summary.Networks.empty() && summary.Networks.front().Name != "off")) {
			char row[256];
			std::snprintf(
				row,
				sizeof(row),
				"\nby simulated network\n  %-16s %7s %7s %8s %8s %7s %6s %9s %8s %7s\n",
				"network",
				"clients",
				"playing",
				"join p50",
				"join p95",
				"rtt ms",
				"lost %",
				"KiB down",
				"applied",
				"moving"
			);
			text += row;
			for (const NetworkGroup &group : summary.Networks) {
				std::snprintf(
					row,
					sizeof(row),
					"  %-16s %7zu %7zu %8.3f %8.3f %7.1f %6.2f %9.0f %8.0f %7zu\n",
					group.Name.c_str(),
					group.Sessions,
					group.Playing,
					group.JoinP50Seconds,
					group.JoinP95Seconds,
					group.RoundTripP50Milliseconds,
					group.SendsLostShare * 100.0,
					static_cast<double>(group.BytesReceived) / 1024.0,
					group.MeanApplied,
					group.MovingCharacters
				);
				text += row;
			}
		}

		text += "\nwhat the replicas did\n";
		Count(text, "inputs sent", summary.InputsSent);
		Count(text, "inputs refused", summary.InputsRefused);
		Count(text, "deltas applied", summary.Deltas);
		Count(text, "incomplete ticks", summary.Incomplete);
		Count(text, "datagrams refused", summary.Refusals);
		Count(text, "smallest replica", summary.SmallestReplica);
		Count(text, "largest replica", summary.LargestReplica);
		Count(text, "unique player IDs", summary.UniquePlayerIds);
		Count(text, "moving characters", summary.MovingCharacters);
		Line(text, "character movement units", "%.2f", summary.CharacterMovement);

		text += "\nclient-side cost\n";
		Count(text, "polls", summary.Polls);
		Line(text, "apply mean microseconds", "%.2f", summary.ApplyMeanMicroseconds);
		Line(text, "apply total ms", "%.1f", summary.ApplyTotalMilliseconds);

		return text;
	}
}
