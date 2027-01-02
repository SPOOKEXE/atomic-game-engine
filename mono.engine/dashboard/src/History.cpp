#include "History.hpp"

#include <algorithm>
#include <utility>

namespace engine::dashboard {
	float Rate::Add(double seconds, double total) {
		if (!Readings.empty() && total < Readings.back().Total) Readings.clear();
		if (!Readings.empty() && seconds <= Readings.back().Seconds) return Latest;
		Readings.push_back({seconds, total});
		// One reading stays from before the window, so the rate covers all of it.
		while (Readings.size() > 2 && Readings[1].Seconds <= seconds - WINDOW_SECONDS)
			Readings.pop_front();
		if (Readings.size() < 2) {
			Latest = UNKNOWN;
			return Latest;
		}
		const Reading &first = Readings.front();
		Latest = static_cast<float>((total - first.Total) / (seconds - first.Seconds));
		return Latest;
	}

	void LiveHistory::Add(LivePoint point) {
		point.Id = NextId++;
		Points.push_back(point);
		if (Points.size() > MAXIMUM_POINTS) Points.pop_front();
	}

	std::vector<LivePoint> LiveHistory::After(uint64_t id) const {
		if (Points.empty() || id == Newest()) return {};
		const uint64_t first = Points.front().Id;
		const size_t skipped = id >= first && id < NextId ? id - first + 1 : 0;
		return {Points.begin() + static_cast<std::ptrdiff_t>(skipped), Points.end()};
	}

	void WorldHistory::Add(double seconds, std::vector<WorldRow> &worlds) {
		Round++;
		for (WorldRow &world : worlds) {
			Entry &entry = Entries[world.Name];
			entry.Seen = Round;
			Point point;
			point.TickRate = entry.Ticks.Add(seconds, static_cast<double>(world.Ticks));
			point.Milliseconds = world.LastTickMilliseconds;
			entry.Dropped.Add(seconds, static_cast<double>(world.DroppedTicks));
			entry.Points.push_back(point);
			if (entry.Points.size() > MAXIMUM_POINTS) entry.Points.pop_front();
			if (!world.Components.empty()) entry.Components = std::move(world.Components);
			if (!world.Systems.empty()) entry.Systems = std::move(world.Systems);
		}
		std::erase_if(Entries, [&](const auto &entry) { return entry.second.Seen != Round; });
	}

	const WorldHistory::Entry *WorldHistory::Find(const std::string &name) const {
		const auto found = Entries.find(name);
		return found == Entries.end() ? nullptr : &found->second;
	}

	void LinkHistory::Add(double seconds, std::span<const LinkRow> links) {
		Round++;
		for (const LinkRow &link : links) {
			Entry &entry = Entries[link.Name];
			entry.Seen = Round;
			entry.Sent.Add(seconds, static_cast<double>(link.BytesSent));
			entry.Received.Add(seconds, static_cast<double>(link.BytesReceived));
			entry.PacketsSent.Add(seconds, static_cast<double>(link.PacketsSent));
			entry.PacketsReceived.Add(seconds, static_cast<double>(link.PacketsReceived));
			entry.Lost.Add(seconds, static_cast<double>(link.PacketsLost));
		}
		std::erase_if(Entries, [&](const auto &entry) { return entry.second.Seen != Round; });
	}

	const LinkHistory::Entry *LinkHistory::Find(const std::string &name) const {
		const auto found = Entries.find(name);
		return found == Entries.end() ? nullptr : &found->second;
	}

	void CounterHistory::Keep(std::span<const core::Counter> counters) {
		const std::lock_guard lock(Guard);
		IsKept = true;
		for (const core::Counter &counter : counters) {
			Total &total = Kept[counter.Name];
			total.Value += counter.Value;
			total.Samples += counter.Samples;
			total.IsTime = counter.IsTime;
		}
	}

	CounterHistory::Totals CounterHistory::Now() const {
		{
			const std::lock_guard lock(Guard);
			if (IsKept) return Kept;
		}
		Totals totals;
		for (const core::Counter &counter : core::Metrics::Counters())
			totals[counter.Name] = {counter.Value, counter.Samples, counter.IsTime};
		return totals;
	}

	void CounterHistory::Tick(double seconds) {
		if (!Snapshots.empty() && seconds - Snapshots.back().Seconds < SNAPSHOT_SECONDS) return;
		Snapshots.push_back({seconds, Now()});
		while (Snapshots.front().Seconds < seconds - KEPT_SECONDS - SNAPSHOT_SECONDS)
			Snapshots.pop_front();
	}

	std::vector<CounterHistory::Row> CounterHistory::Read(double seconds, double window) const {
		const Totals now = Now();
		// The newest snapshot that is old enough, or the oldest there is.
		const Snapshot *from = nullptr;
		for (const Snapshot &snapshot : Snapshots) {
			if (from != nullptr && snapshot.Seconds > seconds - window) break;
			from = &snapshot;
		}
		const double elapsed = from != nullptr ? seconds - from->Seconds : 0.0;
		std::vector<Row> rows;
		rows.reserve(now.size());
		for (const auto &[name, total] : now) {
			Row row{.Name = name, .IsTime = total.IsTime, .Total = total.Value, .Samples = total.Samples};
			if (elapsed > 0.0) {
				Total before;
				if (const auto found = from->Values.find(name); found != from->Values.end())
					before = found->second;
				// Fewer samples than before: somebody emptied the sink in between.
				if (before.Samples > total.Samples) before = {};
				row.PerSecond = (total.Value - before.Value) / elapsed;
				row.SamplesPerSecond = static_cast<double>(total.Samples - before.Samples) / elapsed;
			}
			rows.push_back(row);
		}
		std::ranges::sort(rows, {}, [](const Row &row) { return row.Name.Text(); });
		return rows;
	}
}
