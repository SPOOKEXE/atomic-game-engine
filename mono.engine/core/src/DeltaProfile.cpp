#include <engine/core/DeltaProfile.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace engine::core {
	namespace {
		// Twice the row count, so a probe stays short when the table is full.
		constexpr size_t DELTA_SLOTS = DeltaProfile::MAXIMUM_SOURCES * 2;
		constexpr uint32_t NO_DELTA_ROW = UINT32_MAX;

		// Frames a verdict needs, and how long a place that keeps running may pause. Worlds
		// tick at 60 or 20 a second where frames may be drawn at 240.
		constexpr uint64_t JUDGED_FRAMES = 30;
		constexpr uint32_t LONGEST_PAUSE = 15;
		// Something new in this share of the frames or less is as good as never: what is seen
		// for the first time counts as new.
		constexpr double RARELY_CHANGED = 0.02;
		// A scan looks at this many rows a frame and finds fewer than one in twenty new.
		constexpr double SCANNED_ROWS = 64.0;
		constexpr double SCANNED_CHANGED = 0.05;
		// A split job runs this often a frame, over fewer rows than this each time.
		constexpr double SPLIT_HITS = 8.0;
		constexpr double SPLIT_ROWS = 16.0;

		// One kept frame of one place. Narrow, because there are many.
		struct Kept {
			uint32_t Hits = 0;
			uint32_t Visited = 0;
			uint32_t Changed = 0;
		};

		// The counters marks write to. A line of its own for each, so that workers
		// with different marks do not take turns.
		struct alignas(64) OpenRow {
			std::atomic<uint64_t> Hits{0};
			std::atomic<uint64_t> Visited{0};
			std::atomic<uint64_t> Changed{0};
			std::atomic<bool> HasRows{false};
		};

		struct ClosedRow {
			std::array<char, DeltaProfile::NAME_BYTES> Name{};
			uint8_t NameLength = 0;
			uint64_t Hash = 0;
			DeltaCount Total;
			uint32_t Streak = 0;
			uint32_t Gap = 0;
			uint32_t LongestGap = 0;
			uint64_t ActiveFrames = 0;
			uint64_t ChangedFrames = 0;

			std::string_view View() const {
				return {Name.data(), NameLength};
			}
		};

		constinit std::array<OpenRow, DeltaProfile::MAXIMUM_SOURCES> OpenRows{};

		struct DeltaState {
			// Guards everything but `OpenRows`.
			std::mutex Lock;
			// Rows are appended and never removed, so a name view lives for the process.
			std::array<ClosedRow, DeltaProfile::MAXIMUM_SOURCES> Rows;
			uint32_t Used = 0;
			std::array<uint32_t, DELTA_SLOTS> Slots;
			// `HISTORY` frames of every row, made when counting first starts.
			std::vector<Kept> History;
			std::array<DeltaCount, DeltaProfile::HISTORY> Sums{};
			size_t HistoryNext = 0;
			size_t HistoryCount = 0;
			uint64_t ClosedFrames = 0;

			DeltaState() {
				Slots.fill(NO_DELTA_ROW);
			}
			// The place of a frame, zero for the newest.
			size_t FrameAt(size_t back) const {
				return (HistoryNext + DeltaProfile::HISTORY - 1 - back) % DeltaProfile::HISTORY;
			}
			Kept &At(size_t frame, uint32_t row) {
				return History[frame * DeltaProfile::MAXIMUM_SOURCES + row];
			}
		};

		DeltaState &SharedDeltas() {
			static DeltaState state;
			return state;
		}

		uint64_t HashDeltaName(std::string_view text) {
			uint64_t hash = 1469598103934665603ull;
			for (const char character : text)
				hash = (hash ^ static_cast<unsigned char>(character)) * 1099511628211ull;
			return hash;
		}

		// `group.name`, joined without allocating.
		struct JoinedName {
			JoinedName(std::string_view group, std::string_view name) {
				Append(group);
				Append(".");
				Append(name);
			}
			void Append(std::string_view part) {
				const size_t taken = std::min(part.size(), Text.size() - Length);
				std::memcpy(Text.data() + Length, part.data(), taken);
				Length += taken;
			}
			std::string_view View() const {
				return {Text.data(), Length};
			}

			std::array<char, DeltaProfile::NAME_BYTES> Text;
			size_t Length = 0;
		};

		// The slot that holds `name`, or the empty one where it would go.
		size_t FindDeltaSlot(const DeltaState &state, std::string_view name, uint64_t hash) {
			size_t slot = hash % DELTA_SLOTS;
			while (state.Slots[slot] != NO_DELTA_ROW) {
				const ClosedRow &row = state.Rows[state.Slots[slot]];
				if (row.Hash == hash && row.View() == name) break;
				slot = (slot + 1) % DELTA_SLOTS;
			}
			return slot;
		}

		uint32_t Narrow(uint64_t value) {
			return static_cast<uint32_t>(std::min<uint64_t>(value, UINT32_MAX));
		}

		// The row of `name`, added on first sight. Once the table is full the rest
		// share the overflow row, which the last row is held back for.
		uint32_t DeltaRowFor(DeltaState &state, std::string_view name) {
			name = name.substr(0, DeltaProfile::NAME_BYTES);
			uint64_t hash = HashDeltaName(name);
			size_t slot = FindDeltaSlot(state, name, hash);
			if (state.Slots[slot] == NO_DELTA_ROW && state.Used + 1 >= DeltaProfile::MAXIMUM_SOURCES) {
				name = DeltaProfile::OVERFLOW_NAME;
				hash = HashDeltaName(name);
				slot = FindDeltaSlot(state, name, hash);
			}
			if (state.Slots[slot] != NO_DELTA_ROW) return state.Slots[slot];
			const uint32_t index = state.Used++;
			ClosedRow &row = state.Rows[index];
			row.Gap = row.LongestGap = Narrow(state.ClosedFrames);
			std::memcpy(row.Name.data(), name.data(), name.size());
			row.NameLength = static_cast<uint8_t>(name.size());
			row.Hash = hash;
			state.Slots[slot] = index;
			return index;
		}

		uint32_t LookUp(std::string_view name) {
			DeltaState &state = SharedDeltas();
			std::lock_guard lock(state.Lock);
			return DeltaRowFor(state, name);
		}

		void AddOpen(uint32_t index, uint64_t visited, uint64_t changed, bool hasRows) {
			OpenRow &row = OpenRows[index];
			row.Hits.fetch_add(1, std::memory_order_relaxed);
			if (!hasRows) return;
			row.Visited.fetch_add(visited, std::memory_order_relaxed);
			row.Changed.fetch_add(changed, std::memory_order_relaxed);
			if (!row.HasRows.load(std::memory_order_relaxed))
				row.HasRows.store(true, std::memory_order_relaxed);
		}

		DeltaCount TakeOpen(uint32_t index) {
			OpenRow &row = OpenRows[index];
			return {
				row.Hits.exchange(0, std::memory_order_relaxed),
				row.Visited.exchange(0, std::memory_order_relaxed),
				row.Changed.exchange(0, std::memory_order_relaxed)
			};
		}

		void ClearDeltas(DeltaState &state) {
			for (uint32_t index = 0; index < state.Used; index++) {
				TakeOpen(index);
				OpenRows[index].HasRows.store(false, std::memory_order_relaxed);
				ClosedRow &row = state.Rows[index];
				row.Total = {};
				row.Streak = row.Gap = row.LongestGap = 0;
				row.ActiveFrames = 0;
				row.ChangedFrames = 0;
			}
			std::fill(state.History.begin(), state.History.end(), Kept{});
			state.HistoryNext = 0;
			state.HistoryCount = 0;
			state.ClosedFrames = 0;
		}

		double PerFrame(uint64_t total, uint64_t frames) {
			return frames == 0 ? 0.0 : static_cast<double>(total) / static_cast<double>(frames);
		}
	}

	std::string_view GetDeltaVerdictName(DeltaVerdict verdict) {
		switch (verdict) {
		case DeltaVerdict::None:
			return "none";
		case DeltaVerdict::Unchanged:
			return "unchanged";
		case DeltaVerdict::Scan:
			return "scan";
		case DeltaVerdict::Split:
			return "split";
		case DeltaVerdict::Always:
			return "always";
		case DeltaVerdict::Count:
			break;
		}
		return "?";
	}

	std::string_view DescribeDeltaVerdict(DeltaVerdict verdict) {
		switch (verdict) {
		case DeltaVerdict::Unchanged:
			return "Keeps running and finds nothing new. Compare a revision first and skip it.";
		case DeltaVerdict::Scan:
			return "Looks at many rows for the few that changed. Walk a list of what changed.";
		case DeltaVerdict::Split:
			return "Runs many times a frame over a few rows each. Gather them, over all worlds, into one "
				   "call.";
		case DeltaVerdict::Always:
			return "Keeps running and does not say how much was new. Count its rows, or skip it when nothing "
				   "changed.";
		default:
			return {};
		}
	}

	DeltaVerdict JudgeDelta(const DeltaSource &source, uint64_t closedFrames) {
		if (closedFrames < JUDGED_FRAMES || source.ActiveFrames == 0 || source.LongestGap > LONGEST_PAUSE)
			return DeltaVerdict::None;
		const double hits = PerFrame(source.Total.Hits, source.ActiveFrames);
		if (!source.HasRows) return hits >= SPLIT_HITS ? DeltaVerdict::Split : DeltaVerdict::Always;
		const double visited = PerFrame(source.Total.Visited, source.ActiveFrames);
		const double changed = PerFrame(source.Total.Changed, source.ActiveFrames);
		if (visited <= 0.0) return DeltaVerdict::None;
		if (PerFrame(source.ChangedFrames, source.ActiveFrames) <= RARELY_CHANGED)
			return DeltaVerdict::Unchanged;
		if (visited >= SCANNED_ROWS && changed < visited * SCANNED_CHANGED) return DeltaVerdict::Scan;
		if (hits >= SPLIT_HITS && visited < hits * SPLIT_ROWS) return DeltaVerdict::Split;
		return DeltaVerdict::None;
	}

	void DeltaProfile::SetEnabled(bool enabled) {
		if (IsEnabled() == enabled) return;
		DeltaState &state = SharedDeltas();
		std::lock_guard lock(state.Lock);
		if (enabled) {
			state.History.resize(HISTORY * MAXIMUM_SOURCES);
			ClearDeltas(state);
		}
		Enabled.store(enabled, std::memory_order_relaxed);
	}

	uint32_t DeltaProfile::Site::Resolve() {
		const uint32_t known = Row.load(std::memory_order_relaxed);
		if (known != 0) return known - 1;
		const uint32_t index = LookUp(Name);
		Row.store(index + 1, std::memory_order_relaxed);
		return index;
	}

	void DeltaProfile::Site::Hit() {
		AddOpen(Resolve(), 0, 0, false);
	}

	void DeltaProfile::Site::Hit(uint64_t visited, uint64_t changed) {
		AddOpen(Resolve(), visited, changed, true);
	}

	void DeltaProfile::Record(std::string_view group, std::string_view name) {
		if (!IsEnabled()) return;
		AddOpen(LookUp(JoinedName(group, name).View()), 0, 0, false);
	}

	void
	DeltaProfile::Record(std::string_view group, std::string_view name, uint64_t visited, uint64_t changed) {
		if (!IsEnabled()) return;
		AddOpen(LookUp(JoinedName(group, name).View()), visited, changed, true);
	}

	void DeltaProfile::EndFrame() {
		if (!IsEnabled()) return;
		DeltaState &state = SharedDeltas();
		std::lock_guard lock(state.Lock);
		if (state.History.empty()) return;
		const size_t frame = state.HistoryNext;
		DeltaCount sum;
		for (uint32_t index = 0; index < state.Used; index++) {
			const DeltaCount open = TakeOpen(index);
			ClosedRow &row = state.Rows[index];
			row.Streak = open.Hits > 0 ? row.Streak + 1 : 0;
			row.Gap = open.Hits > 0 ? 0 : row.Gap + 1;
			row.LongestGap = std::max(row.LongestGap, row.Gap);
			row.ActiveFrames += open.Hits > 0 ? 1 : 0;
			row.ChangedFrames += open.Changed > 0 ? 1 : 0;
			row.Total += open;
			sum += open;
			state.At(frame, index) = {Narrow(open.Hits), Narrow(open.Visited), Narrow(open.Changed)};
		}
		state.Sums[frame] = sum;
		state.HistoryNext = (frame + 1) % HISTORY;
		state.HistoryCount = std::min(state.HistoryCount + 1, HISTORY);
		state.ClosedFrames++;
	}

	void DeltaProfile::Read(DeltaSample &into, const DeltaView &view) {
		into.Sources.clear();
		into.Frames.clear();
		DeltaState &state = SharedDeltas();
		std::lock_guard lock(state.Lock);
		into.ClosedFrames = state.ClosedFrames;
		for (size_t back = state.HistoryCount; back-- > 0;)
			into.Frames.push_back(state.Sums[state.FrameAt(back)]);

		const size_t window = std::min(state.HistoryCount, FRAME_WINDOW_FRAMES);
		const auto shown = [&](uint32_t row) {
			if (view.Statistic == FrameStatistic::Raw) {
				if (view.FramesBack >= state.HistoryCount) return DeltaCount{};
				const Kept &kept = state.At(state.FrameAt(view.FramesBack), row);
				return DeltaCount{kept.Hits, kept.Visited, kept.Changed};
			}
			std::array<std::array<double, FRAME_WINDOW_FRAMES>, 3> readings{};
			for (size_t back = 0; back < window; back++) {
				const Kept &kept = state.At(state.FrameAt(back), row);
				readings[0][back] = kept.Hits;
				readings[1][back] = kept.Visited;
				readings[2][back] = kept.Changed;
			}
			const auto pick = [&](size_t which) {
				return static_cast<uint64_t>(PickReading({readings[which].data(), window}, view.Statistic));
			};
			return DeltaCount{pick(0), pick(1), pick(2)};
		};
		for (uint32_t index = 0; index < state.Used; index++) {
			const ClosedRow &row = state.Rows[index];
			if (row.ActiveFrames == 0) continue;
			DeltaSource source;
			source.Name = row.View();
			source.Shown = shown(index);
			source.Total = row.Total;
			source.Streak = row.Streak;
			source.LongestGap = row.LongestGap;
			source.ActiveFrames = row.ActiveFrames;
			source.ChangedFrames = row.ChangedFrames;
			source.HasRows = OpenRows[index].HasRows.load(std::memory_order_relaxed);
			into.Sources.push_back(source);
		}
		std::sort(into.Sources.begin(), into.Sources.end(), [](const auto &left, const auto &right) {
			return left.Name < right.Name;
		});
	}

	void DeltaProfile::Reset() {
		DeltaState &state = SharedDeltas();
		std::lock_guard lock(state.Lock);
		ClearDeltas(state);
	}

	std::vector<DeltaNode> BuildDeltaTree(const DeltaSample &sample) {
		std::vector<const DeltaSource *> sources;
		for (const DeltaSource &source : sample.Sources)
			sources.push_back(&source);
		// By part and not by text, or `a-b` would come between `a` and `a.b`.
		const auto parts = [](std::string_view left, std::string_view right) {
			const auto rank = [](char character) {
				return character == '.' ? -1 : static_cast<int>(static_cast<unsigned char>(character));
			};
			return std::lexicographical_compare(
				left.begin(), left.end(), right.begin(), right.end(), [&rank](char a, char b) {
					return rank(a) < rank(b);
				}
			);
		};
		std::sort(sources.begin(), sources.end(), [&parts](const auto *left, const auto *right) {
			return parts(left->Name, right->Name);
		});

		std::vector<DeltaNode> nodes;
		// The open path, from the root down.
		std::vector<uint32_t> open;
		for (const DeltaSource *source : sources) {
			while (!open.empty()) {
				const std::string &path = nodes[open.back()].Path;
				if (source->Name == path ||
					(source->Name.starts_with(path) && source->Name[path.size()] == '.'))
					break;
				open.pop_back();
			}
			size_t from = open.empty() ? 0 : nodes[open.back()].Path.size() + 1;
			while (from <= source->Name.size()) {
				const size_t dot = std::min(source->Name.find('.', from), source->Name.size());
				DeltaNode node;
				node.Path = source->Name.substr(0, dot);
				node.Label = source->Name.substr(from, dot - from);
				node.Depth = static_cast<uint32_t>(open.size());
				node.Parent = open.empty() ? DeltaNode::NO_PARENT : open.back();
				open.push_back(static_cast<uint32_t>(nodes.size()));
				nodes.push_back(std::move(node));
				from = dot + 1;
			}
			DeltaNode &leaf = nodes[open.back()];
			leaf.IsSource = true;
			leaf.Own = source->Shown;
			leaf.Verdict = JudgeDelta(*source, sample.ClosedFrames);
			const auto active = static_cast<float>(PerFrame(source->ActiveFrames, sample.ClosedFrames));
			for (const uint32_t index : open) {
				DeltaNode &node = nodes[index];
				node.Shown += source->Shown;
				node.Total += source->Total;
				node.Suspects += leaf.Verdict != DeltaVerdict::None ? 1 : 0;
				node.ActiveShare = std::max(node.ActiveShare, active);
			}
		}
		return nodes;
	}

	std::vector<DeltaRank> RankDeltas(const DeltaSample &sample) {
		std::vector<DeltaRank> ranks;
		ranks.reserve(sample.Sources.size());
		for (const DeltaSource &source : sample.Sources)
			ranks.push_back({&source, JudgeDelta(source, sample.ClosedFrames)});
		// A call counts as a row, so that places without rows have a rank as well.
		const auto weight = [](const DeltaRank &rank) {
			const DeltaCount &total = rank.Source->Total;
			const uint64_t useful =
				rank.Verdict == DeltaVerdict::None ? 0 : std::min(total.Changed, total.Visited);
			return total.Hits + total.Visited - useful;
		};
		std::stable_sort(
			ranks.begin(), ranks.end(), [&weight](const DeltaRank &left, const DeltaRank &right) {
				const bool suspect = left.Verdict != DeltaVerdict::None;
				if (suspect != (right.Verdict != DeltaVerdict::None)) return suspect;
				return weight(left) > weight(right);
			}
		);
		return ranks;
	}

	std::string FormatDeltaJson(const DeltaSample &sample, std::string_view unit) {
		// System names come from scripts too, so a name can hold anything.
		const auto quoted = [](std::string_view text) {
			std::string out = "\"";
			for (const char character : text) {
				if (character == '"' || character == '\\') out += '\\';
				out += static_cast<unsigned char>(character) < 0x20 ? ' ' : character;
			}
			return out += '"';
		};
		std::string out = "{\"schema\": 1, \"unit\": " + quoted(unit) +
						  ", \"closed_frames\": " + std::to_string(sample.ClosedFrames) + ", \"sources\": [";
		std::string_view before = "\n";
		for (const DeltaRank &rank : RankDeltas(sample)) {
			const DeltaSource &source = *rank.Source;
			const auto rows = [&source](uint64_t count) {
				return source.HasRows ? std::to_string(count) : std::string("null");
			};
			out += before;
			out += "  {\"name\": " + quoted(source.Name) +
				   ", \"verdict\": " + quoted(GetDeltaVerdictName(rank.Verdict)) +
				   ", \"hits\": " + std::to_string(source.Total.Hits) +
				   ", \"visited\": " + rows(source.Total.Visited) +
				   ", \"changed\": " + rows(source.Total.Changed) +
				   ", \"active_frames\": " + std::to_string(source.ActiveFrames) +
				   ", \"changed_frames\": " + std::to_string(source.ChangedFrames) + '}';
			before = ",\n";
		}
		return out += "\n]}\n";
	}

	std::string FormatDeltaReport(const DeltaSample &sample, std::string_view unit) {
		std::string out;
		const auto append = [&out](const char *format, auto... values) {
			char text[256];
			std::snprintf(text, sizeof(text), format, values...);
			out += text;
		};
		const std::string one(unit);
		append(
			"%zu places updated something in %llu %ss.\n",
			sample.Sources.size(),
			static_cast<unsigned long long>(sample.ClosedFrames),
			one.c_str()
		);

		std::vector<DeltaRank> suspects = RankDeltas(sample);
		std::erase_if(suspects, [](const DeltaRank &rank) { return rank.Verdict == DeltaVerdict::None; });
		const auto figures = [&](const DeltaCount &total, bool hasRows) {
			append("%10.1f", PerFrame(total.Hits, sample.ClosedFrames));
			if (hasRows)
				append(
					" %12.1f %12.1f",
					PerFrame(total.Visited, sample.ClosedFrames),
					PerFrame(total.Changed, sample.ClosedFrames)
				);
			else
				out += "            -            -";
		};
		if (suspects.empty()) {
			out += "\nNo place is suspect.\n";
		} else {
			out += "\n### Suspects\n\n";
			for (size_t index = 1; index < static_cast<size_t>(DeltaVerdict::Count); index++) {
				const auto verdict = static_cast<DeltaVerdict>(index);
				if (std::none_of(suspects.begin(), suspects.end(), [verdict](const DeltaRank &suspect) {
						return suspect.Verdict == verdict;
					}))
					continue;
				out += "- `" + std::string(GetDeltaVerdictName(verdict)) +
					   "`: " + std::string(DescribeDeltaVerdict(verdict)) + "\n";
			}
			append(
				"\n```text\n%-10s %10s %12s %12s  place, each %s\n",
				"verdict",
				"calls",
				"rows",
				"new",
				one.c_str()
			);
			for (const DeltaRank &suspect : suspects) {
				append("%-10s ", std::string(GetDeltaVerdictName(suspect.Verdict)).c_str());
				figures(suspect.Source->Total, suspect.Source->HasRows);
				out += "  " + std::string(suspect.Source->Name) + '\n';
			}
			out += "```\n";
		}
		if (sample.Sources.empty()) return out;
		append(
			"\n### Updates\n\n```text\n%10s %12s %12s %7s  each %s\n",
			"calls",
			"rows",
			"new",
			"ran in",
			one.c_str()
		);
		for (const DeltaNode &node : BuildDeltaTree(sample)) {
			figures(node.Total, node.Total.Visited > 0);
			append(" %6.0f%%  ", 100.0 * static_cast<double>(node.ActiveShare));
			out.append(size_t{node.Depth} * 2, ' ');
			out += node.Label + '\n';
		}
		out += "```\n";
		return out;
	}
}
