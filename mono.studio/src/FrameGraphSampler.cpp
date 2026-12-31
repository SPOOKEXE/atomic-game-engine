#include "FrameGraphSampler.hpp"

#include <algorithm>
#include <utility>

namespace studio {
	void FrameGraphSampler::Configure(const Controls &controls) {
		const std::lock_guard lock(Guard);
		if (controls.Mode != Wanted.Mode || controls.Interval != Wanted.Interval) Generation++;
		Wanted = controls;
	}

	void FrameGraphSampler::Restart(bool publish) {
		{
			const std::lock_guard lock(Guard);
			Generation++;
			PublishNext = publish;
			Ready = false;
			Fired.reset();
		}
		// Frames from both sides of a pause are not the last ten of anything.
		const std::lock_guard recent(RecentGuard);
		Recent.Clear();
	}

	void FrameGraphSampler::Copy(const engine::core::AnalysedFrame &frame, FrameGraphDisplay &into) {
		// Assigned over the rows already there, so a steady frame copies text
		// without freeing and allocating a string per span.
		into.Spans.resize(frame.Spans.size());
		for (size_t index = 0; index < frame.Spans.size(); index++) {
			const engine::core::FrameSpan &span = frame.Spans[index];
			DiagnosticSpan &row = into.Spans[index];
			row.Name.assign(span.Name);
			row.Depth = span.Depth;
			row.Parent = span.Parent;
			row.StartMilliseconds = span.StartMilliseconds;
			row.Milliseconds = span.Milliseconds;
			row.SelfMilliseconds = span.SelfMilliseconds;
			row.IdleMilliseconds = span.IdleMilliseconds;
			row.DroppedMilliseconds = span.DroppedMilliseconds;
			row.Category = span.Category;
			row.Owner = span.Owner;
			row.Reported = span.Reported;
			row.Summary = span.Summary;
			row.Concurrent = span.Concurrent;
			row.Occurrences = 0;
		}
		into.Counts.clear();
		for (const engine::core::FrameCount &count : frame.Counts) {
			into.Counts.push_back({std::string(count.Name), count.Category, count.Value});
		}
		into.FrameMilliseconds = frame.Milliseconds;
		into.IdleMilliseconds = frame.IdleMilliseconds;
		into.UnmarkedMilliseconds = frame.UnmarkedMilliseconds;
		into.Dropped = frame.Dropped;
		into.OffThreadDropped = frame.OffThreadDropped;
		into.Timeline = DiagnosticTimeline::Measured;
		into.PublishedFrames = 1;
	}

	void FrameGraphSampler::Add(const engine::core::AnalysedFrame &frame) {
		{
			const std::lock_guard lock(Guard);
			Used = Wanted;
			if (Window != Generation) {
				Window = Generation;
				Due = PublishNext;
				Stopped = false;
				Frames = 0;
				Started = frame.Seconds;
			}
		}
		if (!Used.Active || Stopped) return;
		{
			const std::lock_guard recent(RecentGuard);
			Recent.Add(frame);
		}

		// The frame a rule fired on is the whole reading: a mean with one bad
		// frame in it is what the rule exists to replace.
		if (frame.Hit != nullptr) {
			Copy(frame, Building);
			Stopped = true;
			Publish(*frame.Hit);
			return;
		}

		const engine::core::FrameStatistic statistic = RecentStatisticOf(Used.Mode);
		const bool recent = statistic != engine::core::FrameStatistic::Raw;
		const bool average = Used.Interval > 0.0 && Used.Mode == DiagnosticAggregation::Average;
		const double interval = recent ? std::max(Used.Interval, RECENT_INTERVAL) : Used.Interval;
		const bool publish = Due || frame.Seconds - Started >= interval;
		if (recent) {
			if (publish) (void)ReadRecent(statistic, Building);
		} else if (average) {
			if (Frames == 0) {
				Building.Spans.clear();
				Building.Counts.clear();
				Building.FrameMilliseconds = 0.0f;
				Building.IdleMilliseconds = 0.0f;
				Building.UnmarkedMilliseconds = 0.0f;
				Building.Dropped = 0;
				Building.OffThreadDropped = 0;
				Building.Timeline = DiagnosticTimeline::ByStart;
			}
			AccumulateDiagnosticSpans(frame.Spans, Building.Spans);
			for (const engine::core::FrameCount &count : frame.Counts) {
				const auto found = std::ranges::find_if(Building.Counts, [&](const DiagnosticCount &row) {
					return row.Category == count.Category && row.Name == count.Name;
				});
				if (found != Building.Counts.end()) {
					found->Value += count.Value;
				} else {
					Building.Counts.push_back({std::string(count.Name), count.Category, count.Value});
				}
			}
			Building.FrameMilliseconds += frame.Milliseconds;
			Building.IdleMilliseconds += frame.IdleMilliseconds;
			Building.UnmarkedMilliseconds += frame.UnmarkedMilliseconds;
			// A window with one lost span is partial even when its per-frame mean
			// rounds to zero, so this stays the window's total.
			Building.Dropped += frame.Dropped;
			Building.OffThreadDropped += frame.OffThreadDropped;
		} else if (Used.Mode == DiagnosticAggregation::Latest || Used.Interval <= 0.0
					   ? publish
					   : ShouldReplaceDiagnosticSnapshot(
							 Used.Mode, Frames > 0, Building.FrameMilliseconds, frame.Milliseconds
						 )) {
			Copy(frame, Building);
		}
		Frames++;
		if (!publish) return;

		if (average) {
			const auto frames = static_cast<float>(Frames);
			FinishDiagnosticAverage(Building.Spans, Frames);
			for (DiagnosticCount &count : Building.Counts)
				count.Value /= static_cast<double>(Frames);
			Building.FrameMilliseconds /= frames;
			Building.IdleMilliseconds /= frames;
			Building.UnmarkedMilliseconds /= frames;
			Building.PublishedFrames = Frames;
		}
		Publish(std::nullopt);
		Due = false;
		Frames = 0;
		Started = frame.Seconds;
	}

	bool FrameGraphSampler::ReadRecent(engine::core::FrameStatistic statistic, FrameGraphDisplay &shown) {
		engine::core::FrameReading reading;
		{
			const std::lock_guard recent(RecentGuard);
			reading = Recent.Read(statistic);
		}
		if (reading.Frames == 0) return false;
		Copy(
			{.Spans = reading.Spans,
			 .Counts = reading.Counts,
			 .Milliseconds = reading.FrameMilliseconds,
			 // The panel shows busy time as the frame less this.
			 .IdleMilliseconds = std::max(reading.FrameMilliseconds - reading.BusyMilliseconds, 0.0f),
			 .UnmarkedMilliseconds = reading.UnmarkedMilliseconds,
			 .Dropped = reading.Dropped,
			 .OffThreadDropped = reading.OffThreadDropped},
			shown
		);
		if (statistic != engine::core::FrameStatistic::Raw) shown.Timeline = DiagnosticTimeline::ByPlace;
		shown.PublishedFrames = reading.Frames;
		return true;
	}

	engine::core::FrameWindow FrameGraphSampler::CopyRecent() {
		const std::lock_guard recent(RecentGuard);
		return Recent;
	}

	void FrameGraphSampler::Publish(std::optional<engine::core::FrameTriggerHit> fired) {
		std::ranges::sort(Building.Counts, {}, [](const DiagnosticCount &count) {
			return std::pair(count.Category, std::string_view(count.Name));
		});
		Building.OwnerFilter = Used.OwnerFilter;
		Building.DomainFilter = Used.DomainFilter;
		Building.HiddenCategories = Used.HiddenCategories;
		Building.Precise = Used.Precise;
		BuildFrameGraphDisplay(Building);

		const std::lock_guard lock(Guard);
		// Started before the panel asked for a new window: what it holds is not
		// what was asked for any more.
		if (Window != Generation) return;
		std::swap(Published, Building);
		Ready = true;
		PublishNext = false;
		Fired = std::move(fired);
	}

	bool FrameGraphSampler::Take(
		FrameGraphDisplay &shown, bool &dirty, std::optional<engine::core::FrameTriggerHit> &fired
	) {
		const std::lock_guard lock(Guard);
		if (!Ready) return false;
		Ready = false;
		fired = std::exchange(Fired, std::nullopt);
		std::swap(shown, Published);

		// The filters are the panel's, and so is the painted geometry, which is
		// reused when nothing under it moved.
		dirty = shown.OwnerFilter != Published.OwnerFilter || shown.DomainFilter != Published.DomainFilter ||
				shown.HiddenCategories != Published.HiddenCategories || shown.Precise != Published.Precise;
		shown.OwnerFilter = Published.OwnerFilter;
		shown.DomainFilter = Published.DomainFilter;
		shown.HiddenCategories = Published.HiddenCategories;
		shown.Precise = Published.Precise;
		shown.Flame.Geometry = std::move(Published.Flame.Geometry);
		shown.Flame.Revision = Published.Flame.Revision + 1;
		return true;
	}
}
