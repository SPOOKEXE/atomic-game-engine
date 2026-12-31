#include "Answers.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/GpuTraffic.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Version.hpp>
#include <engine/parallel/Process.hpp>

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <thread>
#include <unordered_map>
#include <utility>

namespace engine::dashboard {
	namespace {
		using nlohmann::json;

		// A float written in full has seventeen digits, and nobody reads past the fourth.
		json Number(double value) {
			if (!std::isfinite(value)) return nullptr;
			return std::round(value * 10'000.0) / 10'000.0;
		}

		// Names come from scripts and files, so a byte that is no text must not end the answer.
		std::string Write(const json &answer) {
			return answer.dump(-1, ' ', false, json::error_handler_t::replace);
		}

		json Parent(uint32_t parent) {
			return parent == UINT32_MAX ? json(-1) : json(parent);
		}

		// The names an answer uses, numbered in the order it met them.
		class NameTable {
		  public:
			explicit NameTable(std::span<const Site> sites) : Sites(sites) {}

			uint32_t Of(uint32_t site) {
				const auto [found, isNew] = Known.try_emplace(site, static_cast<uint32_t>(Known.size()));
				if (isNew) {
					static const Site GONE;
					const Site &named = site < Sites.size() ? Sites[site] : GONE;
					Rows.push_back(json::array({named.Name, static_cast<int>(named.Category)}));
				}
				return found->second;
			}
			json Take() {
				return std::move(Rows);
			}

		  private:
			std::span<const Site> Sites;
			std::unordered_map<uint32_t, uint32_t> Known;
			json Rows = json::array();
		};

		json Spans(std::span<const RecordedSpan> spans, NameTable &names) {
			json rows = json::array();
			for (const RecordedSpan &span : spans)
				rows.push_back(
					json::array(
						{names.Of(span.Site),
						 Parent(span.Parent),
						 Number(span.Start),
						 Number(span.Milliseconds),
						 Number(span.Self),
						 span.Flags}
					)
				);
			return rows;
		}

		json Nodes(const core::MemoryReading &reading) {
			json rows = json::array();
			for (const core::MemoryNode &node : reading.Nodes)
				rows.push_back(
					json::array(
						{node.Name,
						 Parent(node.Parent),
						 static_cast<int>(node.System),
						 node.Bytes,
						 node.SelfBytes,
						 node.Count,
						 node.Counted}
					)
				);
			return rows;
		}
	}

	std::string AnswerInfo(const Settings &settings, double upSeconds) {
		json categories = json::array();
		for (int index = 0; index < static_cast<int>(core::ProfileCategory::Count); index++) {
			const auto category = static_cast<core::ProfileCategory>(index);
			categories.push_back(
				{{"name", core::GetCategoryName(category)},
				 {"domain", core::GetProfileDomainName(core::DomainOf(category))}}
			);
		}
		return Write(
			{{"program", settings.Program},
			 {"unit", settings.Unit},
			 {"budget", Number(settings.BudgetMilliseconds)},
			 {"version", core::Version()},
			 {"optimised", core::FrameGraph::IsOptimisedBuild()},
			 {"heapTags", core::HeapProfile::IsCompiledIn()},
			 {"cores", std::thread::hardware_concurrency()},
			 {"up", Number(upSeconds)},
			 {"keptSeconds", Recorder::KEPT_SECONDS},
			 {"categories", std::move(categories)}}
		);
	}

	std::string AnswerLive(const LiveHistory &live, uint64_t after, const MachineLoad &machine) {
		json points = json::array();
		for (const LivePoint &point : live.After(after)) {
			json row = json::array({point.Id});
			for (const float value : point.Values)
				row.push_back(Number(value));
			points.push_back(std::move(row));
		}
		json cores = json::array();
		for (const float core : machine.Cores)
			cores.push_back(Number(core));
		return Write(
			{{"columns", COLUMN_NAMES},
			 {"newest", live.Newest()},
			 {"points", std::move(points)},
			 {"cores", std::move(cores)}}
		);
	}

	std::string AnswerFrames(std::span<const FrameFigures> frames) {
		json rows = json::array();
		for (const FrameFigures &frame : frames)
			rows.push_back(
				json::array(
					{frame.Id,
					 Number(frame.Milliseconds),
					 Number(frame.Idle),
					 Number(frame.CoreWait),
					 frame.Gpu < 0.0f ? json(nullptr) : Number(frame.Gpu)}
				)
			);
		return Write({{"frames", std::move(rows)}});
	}

	std::string AnswerFrame(const RecordedFrame &frame, std::span<const Site> sites, double now) {
		NameTable names(sites);
		json answer{
			{"id", frame.Id},
			{"age", Number(now - frame.Seconds)},
			{"milliseconds", Number(frame.Milliseconds)},
			{"idle", Number(frame.Idle)},
			{"coreWait", Number(frame.CoreWait)},
			{"unmarked", Number(frame.Unmarked)},
			{"dropped", frame.Dropped},
			{"spans", Spans(frame.Spans, names)},
			{"gpu", nullptr},
		};
		if (frame.Gpu != nullptr)
			answer["gpu"] = {
				{"id", frame.Gpu->Id},
				{"milliseconds", Number(frame.Gpu->Milliseconds)},
				{"new", frame.GpuIsNew},
				{"spans", Spans(frame.Gpu->Spans, names)}
			};
		answer["names"] = names.Take();
		return Write(answer);
	}

	std::string AnswerTree(const MergedTree &tree, std::span<const Site> sites) {
		NameTable names(sites);
		json nodes = json::array();
		for (const MergedNode &node : tree.Nodes)
			nodes.push_back(
				json::array(
					{names.Of(node.Site),
					 Parent(node.Parent),
					 static_cast<int>(node.Whose),
					 Number(node.Total),
					 Number(node.Self),
					 Number(node.Longest),
					 node.Calls}
				)
			);
		return Write(
			{{"seconds", Number(tree.Seconds)},
			 {"frames", tree.Frames},
			 {"gpuFrames", tree.GpuFrames},
			 {"milliseconds", Number(tree.FrameMilliseconds)},
			 {"names", names.Take()},
			 {"nodes", std::move(nodes)}}
		);
	}

	std::string AnswerWorst(
		std::span<const std::shared_ptr<const RecordedFrame>> frames, std::span<const Site> sites, double now
	) {
		constexpr size_t SHOWN = 4;
		json rows = json::array();
		for (const auto &frame : frames) {
			// What took most of it, by name, since one name may stand in many places.
			std::unordered_map<uint32_t, double> selves;
			for (const RecordedSpan &span : frame->Spans)
				if ((span.Flags & RecordedSpan::CONCURRENT) == 0) selves[span.Site] += span.Self;
			std::vector<std::pair<uint32_t, double>> ranked(selves.begin(), selves.end());
			const size_t shown = std::min(SHOWN, ranked.size());
			std::ranges::partial_sort(
				ranked,
				ranked.begin() + static_cast<std::ptrdiff_t>(shown),
				std::greater<>{},
				&std::pair<uint32_t, double>::second
			);
			json reasons = json::array();
			for (size_t index = 0; index < shown; index++) {
				const auto &[site, milliseconds] = ranked[index];
				if (site >= sites.size()) continue;
				reasons.push_back(
					json::array(
						{sites[site].Name, static_cast<int>(sites[site].Category), Number(milliseconds)}
					)
				);
			}
			rows.push_back(
				{{"id", frame->Id},
				 {"age", Number(now - frame->Seconds)},
				 {"milliseconds", Number(frame->Milliseconds)},
				 {"idle", Number(frame->Idle)},
				 {"coreWait", Number(frame->CoreWait)},
				 {"gpu", frame->Gpu != nullptr ? Number(frame->Gpu->Milliseconds) : json(nullptr)},
				 {"spans", frame->Spans.size()},
				 {"reasons", std::move(reasons)}}
			);
		}
		return Write({{"frames", std::move(rows)}});
	}

	std::string AnswerThreads(const MachineLoad &machine) {
		json threads = json::array();
		for (const ThreadLoad &thread : machine.Threads)
			threads.push_back(
				{{"id", thread.Id},
				 {"name", thread.Name},
				 {"core", thread.Core},
				 {"running", Number(thread.Running)},
				 {"waiting", Number(thread.Waiting)},
				 {"wakes", Number(thread.WakesPerSecond)}}
			);
		return Write({{"threads", std::move(threads)}});
	}

	std::string
	AnswerWorlds(std::span<const WorldRow> worlds, const WorldHistory &history, const std::string &details) {
		json rows = json::array();
		for (const WorldRow &world : worlds) {
			json row{
				{"name", world.Name},
				{"state", world.State},
				{"host", world.Host},
				{"role", world.Role},
				{"targetRate", Number(world.TargetRate)},
				{"ticks", world.Ticks},
				{"droppedTicks", world.DroppedTicks},
				{"faults", world.Faults},
				{"lastTick", Number(world.LastTickMilliseconds)},
				{"slowestTick", Number(world.SlowestTickMilliseconds)},
				{"entities", world.Entities},
				{"tables", world.Tables},
				{"bytes", world.Bytes},
				{"tickRate", nullptr},
				{"droppedPerSecond", nullptr},
			};
			if (const WorldHistory::Entry *entry = history.Find(world.Name); entry != nullptr) {
				row["tickRate"] = Number(entry->Ticks.Value());
				row["droppedPerSecond"] = Number(entry->Dropped.Value());
				json points = json::array();
				for (const WorldHistory::Point &point : entry->Points)
					points.push_back(json::array({Number(point.TickRate), Number(point.Milliseconds)}));
				row["points"] = std::move(points);
				if (world.Name == details) {
					json components = json::array();
					for (const ComponentRow &component : entry->Components)
						components.push_back(json::array({component.Name, component.Rows, component.Bytes}));
					json systems = json::array();
					for (const SystemRow &system : entry->Systems)
						systems.push_back(json::array({system.Name, Number(system.Milliseconds)}));
					row["components"] = std::move(components);
					row["systems"] = std::move(systems);
				}
			}
			rows.push_back(std::move(row));
		}
		return Write({{"worlds", std::move(rows)}});
	}

	std::string AnswerMemory(const MemoryAnswer &memory) {
		const core::HeapTotals heap = core::HeapProfile::Totals();
		const uint64_t resident = parallel::ResidentBytes();
		json answer{
			{"cpu", {{"nodes", Nodes(memory.Cpu)}, {"precise", memory.Cpu.Precise}}},
			{"gpu", nullptr},
			{"hasGpu", memory.HasGpu},
			// The system updates the two at different moments.
			{"process",
			 {{"resident", resident}, {"peakResident", std::max(resident, parallel::PeakResidentBytes())}}},
			{"heap", nullptr},
		};
		if (core::HeapProfile::IsCompiledIn())
			answer["heap"] = {
				{"live", heap.LiveBytes},
				{"blocks", heap.LiveBlocks},
				{"allocated", heap.TotalBytes},
				{"allocations", heap.TotalBlocks},
				{"peak", heap.PeakBytes},
				{"overhead", heap.OverheadBytes}
			};
		if (memory.HasGpu)
			answer["card"] = {
				{"live", memory.Figures.LiveBytes},
				{"buffers", memory.Figures.BufferBytes},
				{"transferBuffers", memory.Figures.TransferBufferBytes},
				{"textures", memory.Figures.TextureBytes}
			};
		if (memory.GpuKnown) answer["gpu"] = {{"nodes", Nodes(memory.Gpu)}, {"precise", memory.Gpu.Precise}};
		return Write(answer);
	}

	std::string AnswerTraffic() {
		core::GpuTrafficSample sample;
		core::GpuTraffic::Read(sample);
		const auto figures = [](const core::GpuTrafficFrame &frame) {
			return json::array(
				{frame.Uploads,
				 frame.UploadBytes,
				 frame.Downloads,
				 frame.DownloadBytes,
				 frame.Waits,
				 frame.WaitMicroseconds}
			);
		};
		json frames = json::array();
		for (const core::GpuTrafficFrame &frame : sample.Frames)
			frames.push_back(figures(frame));
		json sources = json::array();
		for (const core::GpuTrafficSource &source : sample.Sources)
			sources.push_back(
				json::array(
					{source.Name,
					 figures(source.Last),
					 figures(source.Total),
					 source.ActiveFrames,
					 source.Streak,
					 source.LongestStreak}
				)
			);
		return Write(
			{{"enabled", core::GpuTraffic::IsEnabled()},
			 {"closedFrames", sample.ClosedFrames},
			 {"frames", std::move(frames)},
			 {"sources", std::move(sources)}}
		);
	}

	std::string AnswerUpdates() {
		core::DeltaSample sample;
		core::DeltaProfile::Read(sample);
		json frames = json::array();
		for (const core::DeltaCount &frame : sample.Frames)
			frames.push_back(json::array({frame.Hits, frame.Visited, frame.Changed}));
		json sources = json::array();
		for (const core::DeltaSource &source : sample.Sources)
			sources.push_back(
				json::array(
					{source.Name,
					 core::GetDeltaVerdictName(core::JudgeDelta(source, sample.ClosedFrames)),
					 source.Total.Hits,
					 source.Total.Visited,
					 source.Total.Changed,
					 source.ActiveFrames,
					 source.ChangedFrames,
					 source.Streak,
					 source.LongestGap,
					 source.HasRows}
				)
			);
		json verdicts = json::object();
		for (int index = 0; index < static_cast<int>(core::DeltaVerdict::Count); index++) {
			const auto verdict = static_cast<core::DeltaVerdict>(index);
			verdicts[std::string(core::GetDeltaVerdictName(verdict))] = core::DescribeDeltaVerdict(verdict);
		}
		return Write(
			{{"enabled", core::DeltaProfile::IsEnabled()},
			 {"closedFrames", sample.ClosedFrames},
			 {"verdicts", std::move(verdicts)},
			 {"frames", std::move(frames)},
			 {"sources", std::move(sources)}}
		);
	}

	std::string AnswerCounters(const CounterHistory &counters, double now, double window) {
		json rows = json::array();
		// Nanoseconds are what a time is kept in and milliseconds what is read.
		const auto scaled = [](double value, bool isTime) { return Number(isTime ? value / 1e6 : value); };
		for (const CounterHistory::Row &row : counters.Read(now, window))
			rows.push_back(
				{{"name", row.Name.Text()},
				 {"time", row.IsTime},
				 {"total", scaled(row.Total, row.IsTime)},
				 {"samples", row.Samples},
				 {"perSecond", scaled(row.PerSecond, row.IsTime)},
				 {"samplesPerSecond", Number(row.SamplesPerSecond)}}
			);
		const core::MetricsSnapshot snapshot = core::Metrics::Snapshot();
		json gauges = json::array();
		for (const core::Gauge &gauge : snapshot.Gauges)
			gauges.push_back({{"name", gauge.Name.Text()}, {"value", Number(gauge.Value)}});
		json histograms = json::array();
		for (const core::Histogram &histogram : snapshot.Histograms)
			histograms.push_back(
				{{"name", histogram.Name.Text()},
				 {"time", histogram.IsTime},
				 {"samples", histogram.Samples},
				 {"mean", scaled(histogram.Mean, histogram.IsTime)},
				 {"p50", scaled(histogram.P50, histogram.IsTime)},
				 {"p95", scaled(histogram.P95, histogram.IsTime)},
				 {"p99", scaled(histogram.P99, histogram.IsTime)},
				 {"longest", scaled(histogram.Maximum, histogram.IsTime)}}
			);
		return Write(
			{{"counters", std::move(rows)},
			 {"gauges", std::move(gauges)},
			 {"histograms", std::move(histograms)}}
		);
	}

	std::string AnswerLinks(std::span<const LinkRow> links, const LinkHistory &history) {
		json rows = json::array();
		for (const LinkRow &link : links) {
			json row{
				{"name", link.Name},
				{"bytesSent", link.BytesSent},
				{"bytesReceived", link.BytesReceived},
				{"packetsSent", link.PacketsSent},
				{"packetsReceived", link.PacketsReceived},
				{"packetsLost", link.PacketsLost},
				{"sendsLost", link.SendsLost},
				{"sendsRefused", link.SendsRefused},
				{"roundTrip", Number(link.RoundTripMilliseconds)},
				{"jitter", Number(link.JitterMilliseconds)},
				{"queue", Number(link.QueueMilliseconds)},
			};
			if (const LinkHistory::Entry *entry = history.Find(link.Name); entry != nullptr) {
				row["sentPerSecond"] = Number(entry->Sent.Value());
				row["receivedPerSecond"] = Number(entry->Received.Value());
				row["packetsSentPerSecond"] = Number(entry->PacketsSent.Value());
				row["packetsReceivedPerSecond"] = Number(entry->PacketsReceived.Value());
				row["lostPerSecond"] = Number(entry->Lost.Value());
			}
			rows.push_back(std::move(row));
		}
		return Write({{"links", std::move(rows)}});
	}
}
