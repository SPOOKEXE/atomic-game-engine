#include <engine/assets/WorkLog.hpp>
#include <engine/core/Clock.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/ThreadClock.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <iterator>
#include <unordered_map>
#include <utility>

namespace engine::assets {

	namespace {
		// By the enum's value.
		constexpr std::array<const char *, WORK_STAGE_COUNT> STAGE_NAMES = {
			"unknown",
			"check",
			"cook",
			"decode",
			"mips",
			"encode",
			"mesh",
			"levels",
			"graph",
			"gpu",
			"store",
			"copy",
			"load",
			"hash",
			"train",
			"compress",
			"serve",
		};
		static_assert(static_cast<size_t>(WorkStage::Serve) + 1 == WORK_STAGE_COUNT);

		// The scope that is innermost on this thread.
		thread_local WorkScope *Innermost = nullptr;

		// The name, cut to the limit without splitting a UTF-8 character.
		std::string Bounded(std::string_view name) {
			if (name.size() > WorkLog::NAME_BYTES) {
				size_t end = WorkLog::NAME_BYTES;
				while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0u) == 0x80u)
					end--;
				name = name.substr(0, end);
			}
			return std::string(name);
		}

		// Copies the newest entries that `fresh` accepts to `out`, oldest first.
		template <class T, class Fresh>
		void CopyNewest(const std::vector<T> &ring, size_t head, std::vector<T> &out, const Fresh &fresh) {
			size_t count = 0;
			while (count < ring.size() && fresh(ring[(head + ring.size() - 1 - count) % ring.size()]))
				count++;
			out.reserve(count);
			for (size_t index = ring.size() - count; index < ring.size(); index++)
				out.push_back(ring[(head + index) % ring.size()]);
		}

		double Dearness(const WorkStageCost &cost) {
			return cost.CpuNanoseconds + cost.GpuNanoseconds;
		}
	}

	const char *Describe(WorkStage stage) {
		const auto index = static_cast<size_t>(stage);
		return index < STAGE_NAMES.size() ? STAGE_NAMES[index] : STAGE_NAMES[0];
	}

	WorkStage WorkStageOf(std::string_view text) {
		const auto found = std::find(STAGE_NAMES.begin(), STAGE_NAMES.end(), text);
		return found == STAGE_NAMES.end() ? WorkStage::Unknown
										  : static_cast<WorkStage>(std::distance(STAGE_NAMES.begin(), found));
	}

	WorkLog::WorkLog(size_t capacity) : Capacity(std::max<size_t>(capacity, 1)) {
		CompleteFrom = core::Clock::Nanoseconds();
		// The monotonic clock restarts with the machine and two processes may
		// start at one reading of it, so the process id is mixed in.
		Run = (CompleteFrom ^ (parallel::CurrentProcessId() << 40)) | 1u;
	}

	WorkLog &WorkLog::Process() {
		static WorkLog log;
		return log;
	}

	void WorkLog::Remember(uint64_t now) {
		{
			std::lock_guard lock(Guard);
			if (now < NextReading) return;
			NextReading = now + READING_NANOSECONDS;
		}
		// Outside the lock, because it opens a file.
		WorkMemory reading;
		reading.AtNanoseconds = now;
		reading.Bytes = parallel::ResidentBytes();
		if (reading.Bytes == 0) return;

		std::lock_guard lock(Guard);
		reading.Sequence = ++Last;
		if (Readings.size() < READINGS) {
			Readings.push_back(reading);
			return;
		}
		Readings[ReadingHead] = reading;
		ReadingHead = (ReadingHead + 1) % Readings.size();
	}

	void WorkLog::ReadMemory() {
		Remember(core::Clock::Nanoseconds());
	}

	void WorkLog::Record(WorkSample sample) {
		if (sample.Asset.size() > NAME_BYTES) sample.Asset = Bounded(sample.Asset);
		sample.EndNanoseconds = std::max(sample.EndNanoseconds, sample.StartNanoseconds);
		const uint64_t ended = sample.EndNanoseconds;
		{
			std::lock_guard lock(Guard);
			sample.Sequence = ++Last;
			if (Samples.size() < Capacity) {
				Samples.push_back(std::move(sample));
			} else {
				CompleteFrom = std::max(CompleteFrom, Samples[SampleHead].EndNanoseconds);
				LastDropped = Samples[SampleHead].Sequence;
				Samples[SampleHead] = std::move(sample);
				SampleHead = (SampleHead + 1) % Samples.size();
			}
		}
		Remember(ended);
	}

	WorkPage WorkLog::Header() const {
		WorkPage page;
		page.Run = Run;
		// Read under the lock, so nothing on the page ended after it.
		page.NowNanoseconds = core::Clock::Nanoseconds();
		page.CompleteFrom = CompleteFrom;
		page.Next = Last;
		for (const Slot &slot : Running)
			if (slot.Taken) page.Open.push_back(slot);
		return page;
	}

	WorkPage WorkLog::ReadLast(uint64_t nanoseconds) const {
		std::lock_guard lock(Guard);
		WorkPage page = Header();
		const uint64_t from = page.NowNanoseconds - std::min(page.NowNanoseconds, nanoseconds);
		CopyNewest(Samples, SampleHead, page.Samples, [from](const WorkSample &sample) {
			return sample.EndNanoseconds >= from;
		});
		CopyNewest(Readings, ReadingHead, page.Memory, [from](const WorkMemory &reading) {
			return reading.AtNanoseconds >= from;
		});
		return page;
	}

	WorkPage WorkLog::Read(uint64_t after, size_t maximum) const {
		std::lock_guard lock(Guard);
		WorkPage page = Header();
		if (after > 0 && after >= LastDropped) page.CompleteFrom = 0;
		const auto fresh = [after](const auto &entry) { return entry.Sequence > after; };
		CopyNewest(Samples, SampleHead, page.Samples, fresh);
		CopyNewest(Readings, ReadingHead, page.Memory, fresh);
		if (page.Samples.size() + page.Memory.size() > maximum) {
			// Both lists rise in one sequence, so the cut is one sequence number.
			size_t samples = 0, readings = 0;
			page.Next = after;
			while (samples + readings < maximum) {
				const bool sampleFirst = readings == page.Memory.size() ||
										 (samples < page.Samples.size() &&
										  page.Samples[samples].Sequence < page.Memory[readings].Sequence);
				page.Next = sampleFirst ? page.Samples[samples++].Sequence : page.Memory[readings++].Sequence;
			}
			page.Samples.resize(samples);
			page.Memory.resize(readings);
			page.More = true;
		}
		return page;
	}

	size_t WorkLog::Open(std::string_view asset, WorkStage stage, uint64_t start) {
		std::lock_guard lock(Guard);
		size_t slot = 0;
		while (slot < Running.size() && Running[slot].Taken)
			slot++;
		if (slot == OPEN) return NOWHERE;
		if (slot == Running.size()) Running.emplace_back();
		Running[slot].Asset.assign(asset);
		Running[slot].Stage = stage;
		Running[slot].StartNanoseconds = start;
		Running[slot].Taken = true;
		return slot;
	}

	void WorkLog::Close(size_t slot) {
		if (slot == NOWHERE) return;
		std::lock_guard lock(Guard);
		Running[slot].Taken = false;
	}

	WorkScope::WorkScope(std::string_view asset, WorkStage stage, WorkLog &log)
		: Log(log), Parent(Innermost) {
		Sample.Asset = Bounded(asset);
		Sample.Stage = stage;
		Sample.StartNanoseconds = core::Clock::Nanoseconds();
		Slot = Log.Open(Sample.Asset, stage, Sample.StartNanoseconds);
		Innermost = this;
		CpuStart = parallel::ThreadCpuNanoseconds();
	}

	WorkScope::~WorkScope() {
		const uint64_t spent = parallel::ThreadCpuNanoseconds() - CpuStart;
		Innermost = Parent;
		Log.Close(Slot);
		// What a dropped piece did itself stays with the piece around it.
		if (Parent != nullptr) Parent->InsideNanoseconds += Dropped ? InsideNanoseconds : spent;
		if (Dropped) return;
		Sample.CpuNanoseconds = spent - std::min(spent, InsideNanoseconds);
		Sample.EndNanoseconds = core::Clock::Nanoseconds();
		Log.Record(std::move(Sample));
	}

	void WorkScope::Become(WorkStage stage) {
		Sample.Stage = stage;
		if (Slot == WorkLog::NOWHERE) return;
		std::lock_guard lock(Log.Guard);
		Log.Running[Slot].Stage = stage;
	}

	double ShareWithin(const WorkSample &sample, WorkSpan span) {
		if (sample.EndNanoseconds <= sample.StartNanoseconds)
			return sample.StartNanoseconds >= span.From && sample.StartNanoseconds < span.To ? 1.0 : 0.0;
		const uint64_t from = std::max(sample.StartNanoseconds, span.From);
		const uint64_t to = std::min(sample.EndNanoseconds, span.To);
		if (to <= from) return 0.0;
		return static_cast<double>(to - from) /
			   static_cast<double>(sample.EndNanoseconds - sample.StartNanoseconds);
	}

	void WorkStageCost::Add(const WorkStageCost &other) {
		Pieces += other.Pieces;
		CpuNanoseconds += other.CpuNanoseconds;
		GpuNanoseconds += other.GpuNanoseconds;
		WholeCpuNanoseconds += other.WholeCpuNanoseconds;
		WholeGpuNanoseconds += other.WholeGpuNanoseconds;
		BytesIn += other.BytesIn;
		BytesOut += other.BytesOut;
	}

	WorkBreakdown BreakDown(std::span<const WorkSample> samples, WorkSpan span) {
		WorkBreakdown out;
		std::unordered_map<std::string_view, size_t> known;
		for (const WorkSample &sample : samples) {
			const double share = ShareWithin(sample, span);
			if (share <= 0.0) continue;

			WorkStageCost cost;
			cost.Stage = sample.Stage;
			cost.Pieces = 1;
			cost.WholeCpuNanoseconds = static_cast<double>(sample.CpuNanoseconds);
			cost.WholeGpuNanoseconds = static_cast<double>(sample.GpuNanoseconds);
			cost.CpuNanoseconds = cost.WholeCpuNanoseconds * share;
			cost.GpuNanoseconds = cost.WholeGpuNanoseconds * share;
			cost.BytesIn = sample.BytesIn;
			cost.BytesOut = sample.BytesOut;

			// Keyed by the sample's own text, which outlives this call.
			const auto [found, added] = known.try_emplace(sample.Asset, out.Assets.size());
			if (added) out.Assets.push_back({sample.Asset, {}, {}});
			WorkAssetCost &asset = out.Assets[found->second];
			const auto stage = std::ranges::find(asset.Stages, sample.Stage, &WorkStageCost::Stage);
			if (stage == asset.Stages.end())
				asset.Stages.push_back(cost);
			else
				stage->Add(cost);
			asset.Total.Add(cost);
			out.Total.Add(cost);
		}

		for (WorkAssetCost &asset : out.Assets)
			std::ranges::stable_sort(asset.Stages, std::greater<>(), Dearness);
		std::ranges::sort(out.Assets, [](const WorkAssetCost &left, const WorkAssetCost &right) {
			const double a = Dearness(left.Total), b = Dearness(right.Total);
			return a != b ? a > b : left.Asset < right.Asset;
		});
		return out;
	}
}
