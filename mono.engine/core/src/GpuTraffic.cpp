#include <engine/core/GpuTraffic.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>

namespace engine::core {
	namespace {
		// Twice the source count, so a probe stays short when the table is full.
		constexpr size_t SLOTS = GpuTraffic::MAXIMUM_SOURCES * 2;
		constexpr uint16_t EMPTY = UINT16_MAX;

		struct SourceRow {
			std::array<char, GpuTraffic::NAME_BYTES> Name{};
			uint8_t NameLength = 0;
			uint64_t Hash = 0;
			GpuTrafficFrame Open;
			GpuTrafficFrame Last;
			GpuTrafficFrame Total;
			uint32_t Streak = 0;
			uint32_t LongestStreak = 0;
			uint32_t ActiveFrames = 0;

			std::string_view View() const {
				return {Name.data(), NameLength};
			}
		};

		struct TrafficState {
			std::mutex Lock;
			// Rows are appended and never removed, so a name view lives for the
			// process.
			std::array<SourceRow, GpuTraffic::MAXIMUM_SOURCES> Rows;
			size_t Used = 0;
			// Open addressing over `Rows`, keyed by the label's hash.
			std::array<uint16_t, SLOTS> Slots;
			GpuTrafficFrame Open;
			std::array<GpuTrafficFrame, GpuTraffic::HISTORY> History{};
			// Next write position in `History`, and how many entries are valid.
			size_t HistoryNext = 0;
			size_t HistoryCount = 0;
			uint64_t ClosedFrames = 0;

			TrafficState() {
				Slots.fill(EMPTY);
			}
		};

		TrafficState &Shared() {
			static TrafficState state;
			return state;
		}

		std::atomic<bool> TrafficEnabled{false};

		uint64_t HashLabel(std::string_view label) {
			uint64_t hash = 1469598103934665603ull;
			for (const char character : label) {
				hash = (hash ^ static_cast<unsigned char>(character)) * 1099511628211ull;
			}
			return hash;
		}

		// The row for `label`, interning it on first sight. A label past the
		// table's capacity, or one longer than `NAME_BYTES`, shares a row with
		// every other such label under its truncated or overflow name.
		// The row for `label`, or the slot where it would go.
		struct Probe {
			uint64_t Hash = 0;
			size_t Slot = 0;
			bool Found = false;
		};

		Probe Find(const TrafficState &state, std::string_view label) {
			Probe probe{HashLabel(label), 0, false};
			probe.Slot = probe.Hash % SLOTS;
			while (state.Slots[probe.Slot] != EMPTY) {
				const SourceRow &row = state.Rows[state.Slots[probe.Slot]];
				if (row.Hash == probe.Hash && row.View() == label) {
					probe.Found = true;
					return probe;
				}
				probe.Slot = (probe.Slot + 1) % SLOTS;
			}
			return probe;
		}

		// The row for `label`, interning it on first sight. Names are cut to
		// `NAME_BYTES`. A new label that arrives once the table is full shares
		// the overflow row, which the last row is held back for.
		SourceRow &RowFor(TrafficState &state, std::string_view label) {
			label = label.substr(0, GpuTraffic::NAME_BYTES);
			Probe probe = Find(state, label);
			if (!probe.Found && state.Used + 1 >= GpuTraffic::MAXIMUM_SOURCES) {
				label = GpuTraffic::OVERFLOW_LABEL;
				probe = Find(state, label);
			}
			if (probe.Found) return state.Rows[state.Slots[probe.Slot]];
			const uint16_t index = static_cast<uint16_t>(state.Used++);
			SourceRow &row = state.Rows[index];
			std::memcpy(row.Name.data(), label.data(), label.size());
			row.NameLength = static_cast<uint8_t>(label.size());
			row.Hash = probe.Hash;
			state.Slots[probe.Slot] = index;
			return row;
		}

		void Add(GpuTrafficFrame &frame, GpuTransfer kind, uint64_t amount) {
			switch (kind) {
			case GpuTransfer::Upload:
				frame.UploadBytes += amount;
				frame.Uploads++;
				break;
			case GpuTransfer::Download:
				frame.DownloadBytes += amount;
				frame.Downloads++;
				break;
			case GpuTransfer::Wait:
				frame.WaitMicroseconds += amount;
				frame.Waits++;
				break;
			}
		}

		void Accumulate(GpuTrafficFrame &into, const GpuTrafficFrame &from) {
			into.UploadBytes += from.UploadBytes;
			into.DownloadBytes += from.DownloadBytes;
			into.WaitMicroseconds += from.WaitMicroseconds;
			into.Uploads += from.Uploads;
			into.Downloads += from.Downloads;
			into.Waits += from.Waits;
		}

		void Clear(TrafficState &state) {
			for (size_t index = 0; index < state.Used; index++) {
				SourceRow &row = state.Rows[index];
				row.Open = {};
				row.Last = {};
				row.Total = {};
				row.Streak = 0;
				row.LongestStreak = 0;
				row.ActiveFrames = 0;
			}
			state.Open = {};
			state.HistoryNext = 0;
			state.HistoryCount = 0;
			state.ClosedFrames = 0;
		}
	}

	void GpuTraffic::SetEnabled(bool enabled) {
		if (TrafficEnabled.exchange(enabled) == enabled) return;
		TrafficState &state = Shared();
		std::lock_guard lock(state.Lock);
		Clear(state);
	}

	bool GpuTraffic::IsEnabled() {
		return TrafficEnabled.load(std::memory_order_relaxed);
	}

	void GpuTraffic::Record(std::string_view label, GpuTransfer kind, uint64_t amount) {
		if (!IsEnabled()) return;
		TrafficState &state = Shared();
		std::lock_guard lock(state.Lock);
		Add(RowFor(state, label).Open, kind, amount);
		Add(state.Open, kind, amount);
	}

	void GpuTraffic::EndFrame() {
		if (!IsEnabled()) return;
		TrafficState &state = Shared();
		std::lock_guard lock(state.Lock);
		for (size_t index = 0; index < state.Used; index++) {
			SourceRow &row = state.Rows[index];
			const bool active = row.Open.Active();
			row.Streak = active ? row.Streak + 1 : 0;
			row.LongestStreak = std::max(row.LongestStreak, row.Streak);
			row.ActiveFrames += active ? 1 : 0;
			Accumulate(row.Total, row.Open);
			row.Last = row.Open;
			row.Open = {};
		}
		state.History[state.HistoryNext] = state.Open;
		state.HistoryNext = (state.HistoryNext + 1) % HISTORY;
		state.HistoryCount = std::min(state.HistoryCount + 1, HISTORY);
		state.Open = {};
		state.ClosedFrames++;
	}

	void GpuTraffic::Read(GpuTrafficSample &into) {
		into.Frames.clear();
		into.Sources.clear();
		TrafficState &state = Shared();
		std::lock_guard lock(state.Lock);
		const size_t first = (state.HistoryNext + HISTORY - state.HistoryCount) % HISTORY;
		for (size_t offset = 0; offset < state.HistoryCount; offset++) {
			into.Frames.push_back(state.History[(first + offset) % HISTORY]);
		}
		for (size_t index = 0; index < state.Used; index++) {
			const SourceRow &row = state.Rows[index];
			if (!row.Total.Active() && !row.Open.Active()) continue;
			GpuTrafficSource source;
			source.Name = row.View();
			source.Last = row.Last;
			source.Total = row.Total;
			source.Streak = row.Streak;
			source.LongestStreak = row.LongestStreak;
			source.ActiveFrames = row.ActiveFrames;
			into.Sources.push_back(source);
		}
		into.ClosedFrames = state.ClosedFrames;
	}

	void GpuTraffic::Reset() {
		TrafficState &state = Shared();
		std::lock_guard lock(state.Lock);
		Clear(state);
	}
}
