#include "Recorder.hpp"

#include <engine/core/CoreWait.hpp>

#include <algorithm>
#include <utility>

namespace engine::dashboard {
	namespace {
		// How long at least one of the ranges ran.
		float BusyMilliseconds(std::span<const core::FrameSpan> ranges) {
			std::vector<std::pair<float, float>> runs;
			runs.reserve(ranges.size());
			for (const core::FrameSpan &range : ranges)
				runs.emplace_back(range.StartMilliseconds, range.StartMilliseconds + range.Milliseconds);
			std::ranges::sort(runs);
			float busy = 0.0f;
			float end = 0.0f;
			for (const auto &[from, to] : runs) {
				if (to <= end) continue;
				busy += to - std::max(from, end);
				end = to;
			}
			return busy;
		}
	}

	Recorder::Recorder() : Building(std::make_unique<RecordedFrame>()) {
		// The first of each is where the ones without a place go.
		Names.push_back({std::string(OVERFLOW_NAME), core::ProfileCategory::Engine});
		for (size_t lane = 0; lane < static_cast<size_t>(Lane::Count); lane++)
			Paths.push_back({RecordedSpan::NO_PARENT, 0, static_cast<Lane>(lane)});
	}

	uint32_t Recorder::SiteOf(std::string_view name, core::ProfileCategory category) {
		if (category >= core::ProfileCategory::Count) category = core::ProfileCategory::Engine;
		auto &known = NamesByCategory[static_cast<size_t>(category)];
		if (const auto found = known.find(name); found != known.end()) return found->second;
		if (Names.size() >= MAXIMUM_SITES) return 0;
		const auto site = static_cast<uint32_t>(Names.size());
		Names.push_back({std::string(name), category});
		known.emplace(name, site);
		return site;
	}

	uint32_t Recorder::PathOf(uint32_t parent, uint32_t site, Lane whose) {
		// A root of the frame and one of the card are different paths of one name.
		const uint64_t above = parent == RecordedSpan::NO_PARENT
								   ? (uint64_t{UINT32_MAX} - static_cast<uint64_t>(whose)) << 32
								   : uint64_t{parent} << 32;
		const auto [found, isNew] = PathsByStep.try_emplace(above | site, 0u);
		if (!isNew) return found->second;
		if (Paths.size() >= MAXIMUM_PATHS) {
			PathsByStep.erase(found);
			return static_cast<uint32_t>(whose);
		}
		found->second = static_cast<uint32_t>(Paths.size());
		Paths.push_back({parent, site, whose});
		return found->second;
	}

	Recorder::Bucket &Recorder::BucketAt(double seconds) {
		if (Buckets.empty() || seconds - Buckets.back().Start >= BUCKET_SECONDS) {
			Buckets.push_back({.Start = seconds, .End = seconds, .Costs = {}});
			while (Buckets.front().End < seconds - KEPT_SECONDS)
				Buckets.pop_front();
		}
		Buckets.back().End = std::max(Buckets.back().End, seconds);
		return Buckets.back();
	}

	void Recorder::AddCosts(Bucket &bucket, std::span<const RecordedSpan> spans, Lane whose) {
		PathOfSpan.resize(spans.size());
		for (size_t index = 0; index < spans.size(); index++) {
			const RecordedSpan &span = spans[index];
			const uint32_t parent = span.Parent < index ? PathOfSpan[span.Parent] : RecordedSpan::NO_PARENT;
			const uint32_t path = PathOf(parent, span.Site, whose);
			PathOfSpan[index] = path;
			if (bucket.Costs.size() < Paths.size()) bucket.Costs.resize(Paths.size());
			Cost &cost = bucket.Costs[path];
			cost.Total += span.Milliseconds;
			cost.Self += span.Self;
			cost.Longest = std::max(cost.Longest, span.Milliseconds);
			cost.Calls++;
		}
	}

	void Recorder::AddGpu(std::span<const core::FrameSpan> ranges) {
		if (ranges.empty()) return;
		auto frame = std::make_shared<RecordedGpuFrame>();
		frame->Milliseconds = BusyMilliseconds(ranges);
		frame->Spans.reserve(ranges.size());
		const std::lock_guard lock(Guard);
		for (const core::FrameSpan &range : ranges)
			frame->Spans.push_back(
				{.Site = SiteOf(range.Name, core::ProfileCategory::Gpu),
				 .Start = range.StartMilliseconds,
				 .Milliseconds = range.Milliseconds,
				 .Self = range.Milliseconds,
				 .Flags = RecordedSpan::REPORTED}
			);
		std::ranges::stable_sort(frame->Spans, {}, &RecordedSpan::Start);
		frame->Id = NextGpuFrame++;
		// Every frame of the card counts, also one that no frame of the program shows.
		Bucket &bucket = BucketAt(LastSeconds);
		bucket.GpuFrames++;
		AddCosts(bucket, frame->Spans, Lane::Gpu);
		Interval.GpuFrames++;
		Interval.Gpu += frame->Milliseconds;
		LastGpu = std::move(frame);
		GpuPending = true;
	}

	void Recorder::Add(const core::AnalysedFrame &frame) {
		const std::lock_guard lock(Guard);
		RecordedFrame &into = *Building;
		const auto offset = static_cast<uint32_t>(into.Spans.size());
		const float from = into.Milliseconds;
		into.Spans.reserve(into.Spans.size() + frame.Spans.size());
		for (const core::FrameSpan &span : frame.Spans) {
			const uint32_t flags = (span.Reported ? RecordedSpan::REPORTED : 0u) |
								   (span.Concurrent ? RecordedSpan::CONCURRENT : 0u);
			into.Spans.push_back(
				{.Site = SiteOf(span.Name, span.Category),
				 .Parent = span.Parent < frame.Spans.size() && span.Depth > 0 ? span.Parent + offset
																			  : RecordedSpan::NO_PARENT,
				 .Start = from + span.StartMilliseconds,
				 .Milliseconds = span.Milliseconds,
				 .Self = span.SelfMilliseconds,
				 .Flags = flags}
			);
			if (span.Name == core::CORE_WAIT_SPAN && !span.Reported) into.CoreWait += span.Milliseconds;
		}
		into.Seconds = frame.Seconds;
		into.Milliseconds += frame.Milliseconds;
		into.Idle += frame.IdleMilliseconds;
		into.Unmarked += frame.UnmarkedMilliseconds;
		// A scope of another thread costs this frame no time.
		into.Dropped +=
			static_cast<uint32_t>(frame.Dropped - std::min(frame.Dropped, frame.OffThreadDropped));
		LastSeconds = frame.Seconds;
		// A program that shows nothing for a while would grow one frame without end.
		if (frame.Drew || into.Spans.size() >= core::FrameGraph::MAXIMUM_SPANS) Finish();
	}

	void Recorder::Finish() {
		RecordedFrame &frame = *Building;
		if (frame.Spans.empty() && frame.Milliseconds <= 0.0f) return;
		frame.Id = NextFrame++;
		frame.Gpu = LastGpu;
		frame.GpuIsNew = std::exchange(GpuPending, false);
		frame.Spans.shrink_to_fit();

		Bucket &bucket = BucketAt(frame.Seconds);
		bucket.Frames++;
		bucket.Milliseconds += frame.Milliseconds;
		AddCosts(bucket, frame.Spans, Lane::Frame);

		Interval.Frames++;
		Interval.Idle += frame.Idle;
		Interval.CoreWait += frame.CoreWait;
		Interval.Unmarked += frame.Unmarked;
		Interval.Busy += frame.Milliseconds - frame.Idle;
		IntervalFrames.push_back(frame.Milliseconds);

		const std::shared_ptr<const RecordedFrame> done(std::move(Building));
		Building = std::make_unique<RecordedFrame>();
		Building->Spans.reserve(done->Spans.size());

		Frames.push_back(done);
		SpansKept += done->Spans.size();
		while (Frames.size() > 1 && (SpansKept > MAXIMUM_SPANS || Frames.size() > MAXIMUM_FRAMES)) {
			SpansKept -= Frames.front()->Spans.size();
			Frames.pop_front();
		}

		std::erase_if(Slowest, [&](const auto &slow) {
			return slow->Seconds < done->Seconds - KEPT_SECONDS;
		});
		if (Slowest.size() == MAXIMUM_WORST && Slowest.back()->Milliseconds >= done->Milliseconds) return;
		const auto place =
			std::ranges::upper_bound(Slowest, done->Milliseconds, std::greater<>{}, [](const auto &slow) {
				return slow->Milliseconds;
			});
		Slowest.insert(place, done);
		if (Slowest.size() > MAXIMUM_WORST) Slowest.pop_back();
	}

	std::vector<FrameFigures> Recorder::Newest(size_t count) const {
		const std::lock_guard lock(Guard);
		count = std::min(count, Frames.size());
		std::vector<FrameFigures> figures;
		figures.reserve(count);
		for (size_t index = Frames.size() - count; index < Frames.size(); index++) {
			const RecordedFrame &frame = *Frames[index];
			figures.push_back(
				{frame.Id,
				 frame.Milliseconds,
				 frame.Idle,
				 frame.CoreWait,
				 frame.GpuIsNew ? frame.Gpu->Milliseconds : -1.0f}
			);
		}
		return figures;
	}

	std::shared_ptr<const RecordedFrame> Recorder::Find(uint64_t id) const {
		const std::lock_guard lock(Guard);
		// Numbers rise by one, so the place is known.
		if (!Frames.empty() && id >= Frames.front()->Id && id <= Frames.back()->Id)
			return Frames[id - Frames.front()->Id];
		for (const auto &slow : Slowest)
			if (slow->Id == id) return slow;
		return nullptr;
	}

	std::vector<std::shared_ptr<const RecordedFrame>> Recorder::Worst() const {
		const std::lock_guard lock(Guard);
		return Slowest;
	}

	MergedTree Recorder::Merge(double seconds, double now) const {
		MergedTree tree;
		const std::lock_guard lock(Guard);
		std::vector<MergedNode> sums(Paths.size());
		double start = now;
		for (const Bucket &bucket : Buckets) {
			if (bucket.End < now - seconds) continue;
			start = std::min(start, bucket.Start);
			tree.Frames += bucket.Frames;
			tree.GpuFrames += bucket.GpuFrames;
			tree.FrameMilliseconds += bucket.Milliseconds;
			for (size_t path = 0; path < bucket.Costs.size(); path++) {
				const Cost &cost = bucket.Costs[path];
				MergedNode &sum = sums[path];
				sum.Total += cost.Total;
				sum.Self += cost.Self;
				sum.Longest = std::max(sum.Longest, static_cast<double>(cost.Longest));
				sum.Calls += cost.Calls;
			}
		}
		tree.Seconds = std::max(now - start, 0.001);
		// A path is made after the one above it, so one pass finds every parent.
		std::vector<uint32_t> placed(Paths.size(), RecordedSpan::NO_PARENT);
		for (size_t path = 0; path < Paths.size(); path++) {
			if (sums[path].Calls == 0) continue;
			placed[path] = static_cast<uint32_t>(tree.Nodes.size());
			MergedNode node = sums[path];
			node.Site = Paths[path].Site;
			node.Whose = Paths[path].Whose;
			node.Parent = Paths[path].Parent == RecordedSpan::NO_PARENT ? RecordedSpan::NO_PARENT
																		: placed[Paths[path].Parent];
			tree.Nodes.push_back(node);
		}
		return tree;
	}

	std::vector<Site> Recorder::Sites() const {
		const std::lock_guard lock(Guard);
		return Names;
	}

	FrameInterval Recorder::TakeInterval() {
		std::vector<float> frames;
		FrameInterval taken;
		{
			const std::lock_guard lock(Guard);
			frames.swap(IntervalFrames);
			taken = std::exchange(Interval, {});
			IntervalFrames.reserve(frames.size());
		}
		if (taken.GpuFrames > 0) taken.Gpu /= static_cast<float>(taken.GpuFrames);
		if (frames.empty()) return taken;
		std::ranges::sort(frames);
		const auto at = [&](double share) {
			return frames[std::min(
				frames.size() - 1, static_cast<size_t>(static_cast<double>(frames.size()) * share)
			)];
		};
		taken.Median = at(0.5);
		taken.NinetyFifth = at(0.95);
		taken.Longest = frames.back();
		const auto count = static_cast<float>(frames.size());
		taken.Busy /= count;
		taken.Idle /= count;
		taken.CoreWait /= count;
		taken.Unmarked /= count;
		return taken;
	}

	void Recorder::Clear() {
		const std::lock_guard lock(Guard);
		// Names, paths and numbers stay, so what a page holds already does not change its meaning.
		Frames.clear();
		SpansKept = 0;
		Slowest.clear();
		Buckets.clear();
		IntervalFrames.clear();
		Interval = {};
	}
}
