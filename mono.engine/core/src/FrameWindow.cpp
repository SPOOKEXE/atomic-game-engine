#include <engine/core/FrameWindow.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace engine::core {
	namespace {
		constexpr uint32_t NO_NODE = UINT32_MAX;
		constexpr size_t CATEGORIES = static_cast<size_t>(ProfileCategory::Count);

		using Readings = std::array<double, FRAME_WINDOW_FRAMES>;

		// The first `held` of `readings`, which are newest first.
		float Pick(const Readings &readings, size_t held, FrameStatistic statistic) {
			return static_cast<float>(PickReading({readings.data(), held}, statistic));
		}

		// What makes two spans of different frames the same one, but for which of
		// a parent's equal children each is: `SameWalk` tells those apart.
		struct SpanKey {
			uint32_t Parent = NO_NODE;
			std::string_view Name;
			ProfileCategory Category = ProfileCategory::Engine;
			bool Reported = false;

			bool operator==(const SpanKey &) const = default;
		};
		struct SpanKeyHash {
			size_t operator()(const SpanKey &key) const {
				size_t hash = std::hash<std::string_view>{}(key.Name);
				const auto mix = [&hash](size_t value) {
					hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
				};
				mix(key.Parent);
				mix(static_cast<size_t>(key.Category) * 2 + (key.Reported ? 1 : 0));
				return hash;
			}
		};

		// Rows with one key, in the order they came. The nth of one pass is the nth of
		// every other, so a pass walks the chain from its head, and one lookup finds a
		// row whatever its number.
		struct SameWalk {
			uint32_t Next = NO_NODE;
			// Of the head only: the last row a pass took, and which pass that was.
			uint32_t Last = NO_NODE;
			uint32_t Pass = 0;
		};

		// The row of `rows` the next one with the key of `head` is, and whether it is
		// a new one the caller has yet to add at the end of `rows`.
		template <typename ROW>
		std::pair<uint32_t, bool> TakeSame(std::vector<ROW> &rows, uint32_t head, uint32_t pass) {
			const auto fresh = static_cast<uint32_t>(rows.size());
			if (head == fresh) return {fresh, true};
			SameWalk &walk = rows[head].Same;
			if (walk.Pass != pass) {
				walk.Pass = pass;
				walk.Last = head;
				return {head, false};
			}
			uint32_t &next = rows[walk.Last].Same.Next;
			const bool added = next == NO_NODE;
			if (added) next = fresh;
			walk.Last = next;
			return {walk.Last, added};
		}

		// One span of the merged tree. Children are a linked list, so that one which
		// ran only in an older frame goes in behind the sibling it followed there.
		struct Node {
			const FrameSpan *Newest = nullptr;
			std::string_view Name;
			uint32_t Parent = NO_NODE;
			uint32_t FirstChild = NO_NODE;
			uint32_t NextSibling = NO_NODE;
			SameWalk Same;
			bool InNewest = false;
			// How far into its parent it began, in the frame `Newest` is of. A device
			// range is not on the parent's clock, so its is into the frame.
			float Offset = 0.0f;
			Readings Busy{};
			Readings Idle{};
			Readings Self{};
			Readings Dropped{};
		};
	}

	std::string_view GetFrameStatisticName(FrameStatistic statistic) {
		switch (statistic) {
		case FrameStatistic::Raw:
			return "raw";
		case FrameStatistic::Median:
			return "q50";
		case FrameStatistic::Ninetieth:
			return "q90";
		case FrameStatistic::Maximum:
			return "max";
		case FrameStatistic::Count:
			break;
		}
		return "?";
	}

	FrameStatistic StepFrameStatistic(FrameStatistic statistic, int by) {
		constexpr int COUNT = static_cast<int>(FrameStatistic::Count);
		const int at = (static_cast<int>(statistic) + by) % COUNT;
		return static_cast<FrameStatistic>(at < 0 ? at + COUNT : at);
	}

	double PickReading(std::span<const double> newestFirst, FrameStatistic statistic) {
		if (newestFirst.empty()) return 0.0;
		if (statistic == FrameStatistic::Raw) return newestFirst.front();

		Readings sorted{};
		const size_t count = std::min(newestFirst.size(), sorted.size());
		std::copy_n(newestFirst.begin(), count, sorted.begin());
		std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count));
		// In whole numbers: 0.9 * 10 is not exactly nine.
		size_t rank = count;
		if (statistic == FrameStatistic::Median) rank = (count * 5 + 9) / 10;
		if (statistic == FrameStatistic::Ninetieth) rank = (count * 9 + 9) / 10;
		return sorted[rank - 1];
	}

	void FrameWindow::Frame::Clear() {
		Text.clear();
		Passes.clear();
		Rows.clear();
		Counts.clear();
		Milliseconds = 0.0f;
		IdleMilliseconds = 0.0f;
		UnmarkedMilliseconds = 0.0f;
		Categories.fill(0.0f);
		Dropped = 0;
		OffThreadDropped = 0;
	}

	void FrameWindow::Add(const AnalysedFrame &frame) {
		Frame &into = Building;
		const auto keep = [&into](std::string_view name) {
			const auto at = static_cast<uint32_t>(into.Text.size());
			into.Text.append(name);
			return at;
		};
		into.Passes.push_back(into.Rows.size());
		into.Rows.reserve(into.Rows.size() + frame.Spans.size());
		for (const FrameSpan &span : frame.Spans) {
			Row row{span, keep(span.Name), static_cast<uint32_t>(span.Name.size())};
			row.Span.Name = {};
			row.Span.StartMilliseconds += into.Milliseconds;
			into.Rows.push_back(row);
			// As `FrameGraph::CategoryMilliseconds` counts them.
			const auto category = static_cast<size_t>(span.Category);
			if (category < CATEGORIES && (!span.Reported || span.Category != ProfileCategory::Idle))
				into.Categories[category] += span.SelfMilliseconds;
		}
		for (const FrameCount &count : frame.Counts)
			into.Counts.push_back(
				{count.Category, count.Value, keep(count.Name), static_cast<uint32_t>(count.Name.size())}
			);
		into.Milliseconds += frame.Milliseconds;
		into.IdleMilliseconds += frame.IdleMilliseconds;
		into.UnmarkedMilliseconds += frame.UnmarkedMilliseconds;
		into.Dropped += frame.Dropped;
		into.OffThreadDropped += frame.OffThreadDropped;
		// The bound is for a program that never draws again.
		if (!frame.Drew && into.Rows.size() < FrameGraph::MAXIMUM_SPANS) return;

		// The frame that falls out leaves its buffers to the next one.
		std::swap(Ring[Next], Building);
		Building.Clear();
		Next = (Next + 1) % FRAME_WINDOW_FRAMES;
		Held = std::min(Held + 1, FRAME_WINDOW_FRAMES);
	}

	FrameReading FrameWindow::Read(FrameStatistic statistic) const {
		FrameReading out;
		if (Held == 0) return out;
		// The newest frame as it is needs no other.
		const size_t held = statistic == FrameStatistic::Raw ? 1 : Held;
		out.Frames = static_cast<uint32_t>(held);

		const auto pick = [&](auto figure) {
			Readings readings{};
			for (size_t back = 0; back < held; back++)
				readings[back] = figure(Back(back));
			return Pick(readings, held, statistic);
		};
		out.FrameMilliseconds = pick([](const Frame &frame) { return frame.Milliseconds; });
		out.IdleMilliseconds = pick([](const Frame &frame) { return frame.IdleMilliseconds; });
		out.UnmarkedMilliseconds = pick([](const Frame &frame) { return frame.UnmarkedMilliseconds; });
		out.BusyMilliseconds = pick([](const Frame &frame) {
			return std::max(frame.Milliseconds - frame.IdleMilliseconds, 0.0f);
		});
		for (size_t category = 0; category < CATEGORIES; category++)
			out.Categories[category] = pick([&](const Frame &frame) { return frame.Categories[category]; });

		// The merged tree, from the newest frame back, so its order is that frame's.
		std::vector<Node> nodes;
		uint32_t firstRoot = NO_NODE;
		std::unordered_map<SpanKey, uint32_t, SpanKeyHash> found;
		uint32_t passes = 0;
		std::vector<uint32_t> placed;
		// The last child each node was given in the frame being merged.
		std::vector<uint32_t> lastChild;
		for (size_t back = 0; back < held; back++) {
			const Frame &frame = Back(back);
			out.Dropped += frame.Dropped;
			out.OffThreadDropped += frame.OffThreadDropped;
			placed.assign(frame.Rows.size(), NO_NODE);
			uint32_t lastRoot = NO_NODE;
			size_t pass = 0;
			size_t first = 0;
			for (size_t index = 0; index < frame.Rows.size(); index++) {
				// Passes that recorded nothing begin where the next one does.
				for (; pass < frame.Passes.size() && frame.Passes[pass] == index; pass++) {
					first = index;
					lastChild.assign(nodes.size(), NO_NODE);
					lastRoot = NO_NODE;
					passes++;
				}
				const Row &row = frame.Rows[index];
				const size_t parent = first + row.Span.Parent;
				const SpanKey key{
					.Parent = parent < index ? placed[parent] : NO_NODE,
					.Name = std::string_view(frame.Text).substr(row.NameAt, row.NameLength),
					.Category = row.Span.Category,
					.Reported = row.Span.Reported,
				};
				const uint32_t head =
					found.try_emplace(key, static_cast<uint32_t>(nodes.size())).first->second;
				const auto [id, added] = TakeSame(nodes, head, passes);
				uint32_t &before = key.Parent == NO_NODE ? lastRoot : lastChild[key.Parent];
				if (added) {
					Node node;
					node.Newest = &row.Span;
					node.Name = key.Name;
					node.Parent = key.Parent;
					node.InNewest = back == 0;
					node.Offset = row.Span.StartMilliseconds;
					if (parent < index && row.Span.Category != ProfileCategory::Gpu)
						node.Offset -= frame.Rows[parent].Span.StartMilliseconds;
					node.Same = {.Last = id, .Pass = passes};
					uint32_t &eldest = key.Parent == NO_NODE ? firstRoot : nodes[key.Parent].FirstChild;
					uint32_t &link = before == NO_NODE ? eldest : nodes[before].NextSibling;
					node.NextSibling = link;
					link = id;
					before = id;
					nodes.push_back(node);
					lastChild.push_back(NO_NODE);
				} else {
					before = id;
				}
				placed[index] = id;
				Node &node = nodes[id];
				node.Busy[back] += std::max(row.Span.Milliseconds - row.Span.IdleMilliseconds, 0.0f);
				node.Idle[back] += row.Span.IdleMilliseconds;
				node.Self[back] += row.Span.SelfMilliseconds;
				node.Dropped[back] += row.Span.DroppedMilliseconds;
			}
		}

		struct Picked {
			float Busy = 0.0f;
			float Idle = 0.0f;
			float Self = 0.0f;
			float Dropped = 0.0f;
			bool Kept = false;
		};
		std::vector<Picked> picked(nodes.size());
		// Children come after their parents, so backwards a kept child keeps its parent.
		for (size_t index = nodes.size(); index-- > 0;) {
			const Node &node = nodes[index];
			Picked &figures = picked[index];
			figures.Busy = Pick(node.Busy, held, statistic);
			figures.Idle = Pick(node.Idle, held, statistic);
			figures.Self = Pick(node.Self, held, statistic);
			figures.Dropped = std::min(Pick(node.Dropped, held, statistic), figures.Self);
			figures.Kept |=
				node.InNewest || figures.Busy > 0.0f || figures.Idle > 0.0f || figures.Self > 0.0f;
			if (figures.Kept && node.Parent != NO_NODE) picked[node.Parent].Kept = true;
		}

		std::vector<uint32_t> placedAt(nodes.size(), FrameGraph::NO_PARENT);
		out.Spans.reserve(nodes.size());
		for (uint32_t at = firstRoot; at != NO_NODE;) {
			const Node &node = nodes[at];
			const Picked &figures = picked[at];
			if (figures.Kept) {
				placedAt[at] = static_cast<uint32_t>(out.Spans.size());
				FrameSpan span = *node.Newest;
				span.Name = out.Names.emplace_back(node.Name);
				span.Parent = node.Parent == NO_NODE ? FrameGraph::NO_PARENT : placedAt[node.Parent];
				// One pass of one frame is copied as it was.
				if (statistic != FrameStatistic::Raw || Back(0).Passes.size() > 1) {
					span.Milliseconds = figures.Busy + figures.Idle;
					span.IdleMilliseconds = figures.Idle;
					span.SelfMilliseconds = figures.Self;
					span.DroppedMilliseconds = figures.Dropped;
					// Its place and its length come from different frames, and so do its
					// parent's, so only the place within the parent means anything.
					const FrameSpan *parent =
						span.Parent < out.Spans.size() && span.Category != ProfileCategory::Gpu
							? &out.Spans[span.Parent]
							: nullptr;
					const float from = parent != nullptr ? parent->StartMilliseconds : 0.0f;
					const float room = parent != nullptr ? parent->Milliseconds : out.FrameMilliseconds;
					span.StartMilliseconds = std::clamp(
						from + std::clamp(node.Offset, 0.0f, std::max(room - span.Milliseconds, 0.0f)),
						0.0f,
						std::max(out.FrameMilliseconds - span.Milliseconds, 0.0f)
					);
				}
				out.Spans.push_back(span);
			}
			// Down, else along, else up to the first ancestor with a next.
			if (figures.Kept && node.FirstChild != NO_NODE) {
				at = node.FirstChild;
				continue;
			}
			uint32_t from = at;
			while (from != NO_NODE && nodes[from].NextSibling == NO_NODE)
				from = nodes[from].Parent;
			at = from == NO_NODE ? NO_NODE : nodes[from].NextSibling;
		}

		// A frame's counts are already one row for each name and category.
		struct CountSum {
			std::string_view Name;
			ProfileCategory Category;
			Readings Values{};
		};
		std::vector<CountSum> counts;
		for (size_t back = 0; back < held; back++) {
			const Frame &frame = Back(back);
			for (const CountRow &row : frame.Counts) {
				const std::string_view name = std::string_view(frame.Text).substr(row.NameAt, row.NameLength);
				auto same = std::ranges::find_if(counts, [&](const CountSum &sum) {
					return sum.Category == row.Category && sum.Name == name;
				});
				if (same == counts.end()) same = counts.insert(counts.end(), CountSum{name, row.Category});
				same->Values[back] += row.Value;
			}
		}
		for (const CountSum &sum : counts)
			out.Counts.push_back(
				{out.Names.emplace_back(sum.Name),
				 sum.Category,
				 PickReading({sum.Values.data(), held}, statistic)}
			);
		return out;
	}

	void FrameRowWindow::Begin() {
		Ring[Next].Text.clear();
		Ring[Next].Rows.clear();
		Next = (Next + 1) % FRAME_WINDOW_FRAMES;
		Held = std::min(Held + 1, FRAME_WINDOW_FRAMES);
	}

	void FrameRowWindow::Put(std::string_view name, double value, uint32_t samples, bool isTime) {
		if (Held == 0) Begin();
		Frame &frame = Ring[(Next + FRAME_WINDOW_FRAMES - 1) % FRAME_WINDOW_FRAMES];
		frame.Rows.push_back({
			.Value = value,
			.Samples = samples,
			.IsTime = isTime,
			.NameAt = static_cast<uint32_t>(frame.Text.size()),
			.NameLength = static_cast<uint32_t>(name.size()),
		});
		frame.Text += name;
	}

	void FrameRowWindow::Put(const Counter &counter) {
		Put(counter.Name.Text(),
			counter.IsTime ? counter.Value / 1'000'000.0 : counter.Value,
			counter.Samples,
			counter.IsTime);
	}

	void FrameRowWindow::Add(const std::vector<FrameRow> &rows) {
		Begin();
		for (const FrameRow &row : rows)
			Put(row.Name, row.Value, row.Samples, row.IsTime);
	}

	void FrameRowWindow::Add(std::span<const Counter> counters) {
		Begin();
		for (const Counter &counter : counters)
			Put(counter);
	}

	void FrameRowWindow::AddTotals(std::span<const Counter> totals) {
		if (HasTotals) {
			Begin();
			for (size_t index = 0; index < totals.size(); index++) {
				const Counter &counter = totals[index];
				const Counter *last = index < Totals.size() ? &Totals[index] : nullptr;
				if (last == nullptr || last->Name != counter.Name) {
					const auto moved = std::find_if(Totals.begin(), Totals.end(), [&](const Counter &old) {
						return old.Name == counter.Name;
					});
					last = moved != Totals.end() ? &*moved : nullptr;
				}
				Counter change = counter;
				// Fewer samples than before means somebody emptied the sink.
				if (last != nullptr && last->Samples <= counter.Samples) {
					change.Value -= last->Value;
					change.Samples -= last->Samples;
				}
				if (change.Samples > 0) Put(change);
			}
		}
		Totals.assign(totals.begin(), totals.end());
		HasTotals = true;
	}

	std::vector<FrameRow> FrameRowWindow::Read(FrameStatistic statistic) const {
		std::vector<FrameRow> out;
		if (Held == 0) return out;
		const auto rowOf = [](const Frame &frame, const Row &row) {
			return FrameRow{
				.Name = std::string(frame.NameOf(row)),
				.Value = row.Value,
				.Samples = row.Samples,
				.IsTime = row.IsTime,
			};
		};
		if (statistic == FrameStatistic::Raw) {
			for (const Row &row : Back(0).Rows)
				out.push_back(rowOf(Back(0), row));
			return out;
		}

		struct Sum {
			const Frame *Of = nullptr;
			const Row *Newest = nullptr;
			bool InNewest = false;
			SameWalk Same;
			Readings Values{};
			Readings Samples{};
		};
		std::vector<Sum> sums;
		std::unordered_map<std::string_view, uint32_t> found;
		for (size_t back = 0; back < Held; back++) {
			const auto pass = static_cast<uint32_t>(back + 1);
			const Frame &frame = Back(back);
			for (const Row &row : frame.Rows) {
				const uint32_t head =
					found.try_emplace(frame.NameOf(row), static_cast<uint32_t>(sums.size())).first->second;
				const auto [id, added] = TakeSame(sums, head, pass);
				if (added)
					sums.push_back({
						.Of = &frame,
						.Newest = &row,
						.InNewest = back == 0,
						.Same = {.Last = id, .Pass = pass},
					});
				Sum &sum = sums[id];
				sum.Values[back] = row.Value;
				sum.Samples[back] = row.Samples;
			}
		}
		for (const Sum &sum : sums) {
			const std::span<const double> values(sum.Values.data(), Held);
			const std::span<const double> samples(sum.Samples.data(), Held);
			FrameRow row = rowOf(*sum.Of, *sum.Newest);
			row.Value = PickReading(values, statistic);
			row.Samples = static_cast<uint32_t>(PickReading(samples, statistic));
			if (sum.InNewest || row.Value != 0.0) out.push_back(std::move(row));
		}
		return out;
	}

	void HeapWindow::Add(HeapFigures figures) {
		Held.push_front(std::move(figures));
		if (Held.size() > FRAME_WINDOW_FRAMES) Held.pop_back();
	}

	HeapFigures HeapWindow::Read(FrameStatistic statistic) const {
		if (Held.empty()) return {};
		if (statistic == FrameStatistic::Raw) return Held.front();

		HeapFigures out;
		const auto pick = [&](auto &into, auto figure) {
			Readings readings{};
			for (size_t back = 0; back < Held.size(); back++)
				readings[back] = static_cast<double>(figure(Held[back]));
			into = static_cast<std::remove_reference_t<decltype(into)>>(
				PickReading({readings.data(), Held.size()}, statistic)
			);
		};
		const auto total = [&](auto member) {
			pick(out.Totals.*member, [member](const HeapFigures &one) { return one.Totals.*member; });
		};
		total(&HeapTotals::LiveBytes);
		total(&HeapTotals::LiveBlocks);
		total(&HeapTotals::TotalBytes);
		total(&HeapTotals::TotalBlocks);
		total(&HeapTotals::PeakBytes);
		total(&HeapTotals::OverheadBytes);
		total(&HeapTotals::ForeignFrees);
		total(&HeapTotals::DroppedScopes);
		total(&HeapTotals::Nodes);
		const auto device = [&](auto member) {
			pick(out.Gpu.*member, [member](const HeapFigures &one) { return one.Gpu.*member; });
		};
		device(&GpuHeapFigures::LiveBytes);
		device(&GpuHeapFigures::PeakBytes);
		device(&GpuHeapFigures::AllocatedBytes);
		device(&GpuHeapFigures::ReleasedBytes);
		device(&GpuHeapFigures::BufferAllocations);
		device(&GpuHeapFigures::TransferBufferAllocations);
		device(&GpuHeapFigures::TextureAllocations);
		device(&GpuHeapFigures::BufferBytes);
		device(&GpuHeapFigures::TransferBufferBytes);
		device(&GpuHeapFigures::TextureBytes);

		// A tag keeps its node for the life of the process. The tree is the newest
		// sample's; a tag gone since is not in it.
		for (const HeapTreeRow &row : Held.front().Rows) {
			HeapTreeRow picked = row;
			const auto tag = [&](auto member) {
				pick(picked.*member, [&, member](const HeapFigures &one) {
					const auto same = std::ranges::find(one.Rows, row.Node, &HeapTreeRow::Node);
					return same == one.Rows.end() ? int64_t{0} : (*same).*member;
				});
			};
			tag(&HeapTreeRow::InclusiveBytes);
			tag(&HeapTreeRow::SelfBytes);
			tag(&HeapTreeRow::LiveBlocks);
			out.Rows.push_back(picked);
		}
		return out;
	}
}
