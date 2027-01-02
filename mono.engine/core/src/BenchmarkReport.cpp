#include <engine/core/BenchmarkReport.hpp>
#include <engine/core/Metrics.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <utility>

namespace engine::core {
	namespace {
		// Lowercase letters, digits and underscores, so a key needs no escaping.
		bool IsKey(std::string_view name) {
			return !name.empty() && std::all_of(name.begin(), name.end(), [](char character) {
				return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') ||
					   character == '_';
			});
		}

		bool Usable(double value) {
			return std::isfinite(value) && value >= 0.0;
		}

		// A label or tag as a JSON string. They are engine literals, but a pass
		// name can come from a project's file.
		std::string Quoted(std::string_view text) {
			std::string out = "\"";
			for (const char character : text) {
				if (character == '"' || character == '\\') out += '\\';
				out += static_cast<unsigned char>(character) < 0x20 ? ' ' : character;
			}
			return out += '"';
		}

		// Writes `{` ... `}` or `[` ... `]` with commas between the entries.
		class Block {
		  public:
			Block(std::ostream &output, char open, char close) : Output(output), Close(close) {
				Output << open;
			}
			~Block() {
				Output << Close;
			}
			Block(const Block &) = delete;
			Block &operator=(const Block &) = delete;

			std::ostream &Next() {
				if (!First) Output << ',';
				First = false;
				return Output << "\n  ";
			}
			std::ostream &Key(std::string_view name) {
				return Next() << Quoted(name) << ": ";
			}

		  private:
			std::ostream &Output;
			char Close;
			bool First = true;
		};

		// The value that `part` of the sorted values do not exceed.
		float Quantile(const std::vector<float> &sorted, double part) {
			const auto rank = static_cast<size_t>(part * static_cast<double>(sorted.size()));
			return sorted[std::min(rank, sorted.size() - 1)];
		}

		GpuTrafficFrame Since(const GpuTrafficFrame &from, const GpuTrafficFrame &to) {
			return {
				.UploadBytes = to.UploadBytes - from.UploadBytes,
				.DownloadBytes = to.DownloadBytes - from.DownloadBytes,
				.WaitMicroseconds = to.WaitMicroseconds - from.WaitMicroseconds,
				.Uploads = to.Uploads - from.Uploads,
				.Downloads = to.Downloads - from.Downloads,
				.Waits = to.Waits - from.Waits,
			};
		}

		void WriteTraffic(std::ostream &output, const GpuTrafficFrame &moved) {
			output << "\"upload_bytes\": " << moved.UploadBytes << ", \"uploads\": " << moved.Uploads
				   << ", \"download_bytes\": " << moved.DownloadBytes
				   << ", \"downloads\": " << moved.Downloads
				   << ", \"wait_ms\": " << static_cast<double>(moved.WaitMicroseconds) / 1000.0
				   << ", \"waits\": " << moved.Waits;
		}
	}

	BenchmarkState BenchmarkState::Read(bool beginning, double growthSeconds) {
		BenchmarkState state;
		if (!beginning) state.Heap = HeapProfile::Totals();
		const uint32_t nodes = HeapProfile::NodeCount();
		state.Tags.reserve(nodes);
		for (uint32_t index = 0; index < nodes; index++) {
			const HeapNodeView node = HeapProfile::Node(index);
			state.Tags.push_back(
				{HeapProfile::Path(index), node.LiveBytes, node.TotalBytes, node.TotalBlocks}
			);
		}
		if (growthSeconds > 0.0) state.Growth = HeapProfile::Growth(growthSeconds);
		for (const Counter &counter : Metrics::Counters()) {
			state.Counters.push_back({std::string(counter.Name.Text()), counter.Value});
		}
		GpuTraffic::Read(state.Traffic);
		// The history is for a panel; the sources hold the totals.
		state.Traffic.Frames.clear();
		if (DeltaProfile::IsEnabled()) {
			DeltaProfile::Read(state.Updates);
			state.Updates.Frames.clear();
		}
		if (beginning) state.Heap = HeapProfile::Totals();
		return state;
	}

	BenchmarkSchedule::Phase BenchmarkSchedule::Advance(double now, bool ready) {
		Now = now;
		if (State == Phase::Waiting && ready) {
			State = Phase::Warming;
			ReadyAt = now;
		} else if (State == Phase::Waiting && now >= LONGEST_WAIT_SECONDS) {
			State = Phase::Failed;
		} else if (State != Phase::Waiting && !ready) {
			State = Phase::Failed;
		}
		if (State != Phase::Measuring) MeasuredFrom = now;
		if (State == Phase::Warming && now - ReadyAt >= Warmup) State = Phase::Measuring;
		return State;
	}

	BenchmarkReport::BenchmarkReport() {
		Frames.reserve(EXPECTED_FRAMES);
	}

	void BenchmarkReport::Begin(BenchmarkState initial) {
		Initial = std::move(initial);
		Turns = Dropped = OffThreadDropped = 0;
		Open = {};
		OpenHasTurns = false;
		Frames.clear();
		Valid = true;
	}

	void BenchmarkReport::AddTurn(
		std::span<const FrameSpan> spans, double milliseconds, size_t dropped, size_t offThreadDropped
	) {
		Turns++;
		Dropped += dropped;
		OffThreadDropped += offThreadDropped;
		OpenHasTurns = true;
		Valid = Valid && offThreadDropped <= dropped && Usable(milliseconds);
		Open.back() += milliseconds;
		for (const FrameSpan &span : spans) {
			// Worker and device spans overlap the frame, so they are not part of it.
			if (span.Reported) continue;
			Valid = Valid && Usable(span.SelfMilliseconds) && span.Category < ProfileCategory::Count;
			if (Valid) Open[static_cast<size_t>(span.Category)] += span.SelfMilliseconds;
		}
	}

	void BenchmarkReport::EndFrame() {
		if (!OpenHasTurns) return;
		std::array<float, SERIES> &row = Frames.emplace_back();
		for (size_t index = 0; index < SERIES; index++)
			row[index] = static_cast<float>(Open[index]);
		Open = {};
		OpenHasTurns = false;
	}

	uint64_t BenchmarkReport::FrameCount() const {
		return Frames.size();
	}

	bool BenchmarkReport::Write(
		const std::filesystem::path &path,
		const BenchmarkRun &run,
		const BenchmarkState &final,
		bool heapCompiled
	) const {
		const HeapTotals &from = Initial.Heap;
		const HeapTotals &to = final.Heap;
		if (!Valid || !heapCompiled || Frames.empty() || !IsKey(run.Program) || !Usable(run.WarmupSeconds) ||
			!Usable(run.DurationSeconds) || !Usable(run.RequiredSeconds) || run.RequiredSeconds <= 0.0 ||
			run.DurationSeconds < run.RequiredSeconds || to.TotalBytes < from.TotalBytes ||
			to.TotalBlocks < from.TotalBlocks || to.DroppedScopes < from.DroppedScopes || to.LiveBytes < 0 ||
			to.LiveBlocks < 0) {
			return false;
		}
		for (const auto list : {run.Totals, run.Levels}) {
			for (const BenchmarkMetric &metric : list) {
				if (!IsKey(metric.Name) || !Usable(metric.Value)) return false;
			}
		}

		// Per label, what moved inside the measured time.
		struct Source {
			std::string_view Name;
			GpuTrafficFrame Moved;
			uint32_t ActiveFrames = 0;
		};
		std::vector<Source> sources;
		GpuTrafficFrame moved;
		uint64_t overflowed = 0;
		for (const GpuTrafficSource &now : final.Traffic.Sources) {
			const auto before = std::find_if(
				Initial.Traffic.Sources.begin(),
				Initial.Traffic.Sources.end(),
				[&now](const GpuTrafficSource &old) { return old.Name == now.Name; }
			);
			const bool known = before != Initial.Traffic.Sources.end();
			const Source source{
				now.Name,
				Since(known ? before->Total : GpuTrafficFrame{}, now.Total),
				now.ActiveFrames - (known ? before->ActiveFrames : 0),
			};
			if (!source.Moved.Active()) continue;
			moved.UploadBytes += source.Moved.UploadBytes;
			moved.DownloadBytes += source.Moved.DownloadBytes;
			moved.WaitMicroseconds += source.Moved.WaitMicroseconds;
			moved.Uploads += source.Moved.Uploads;
			moved.Downloads += source.Moved.Downloads;
			moved.Waits += source.Moved.Waits;
			if (now.Name == GpuTraffic::OVERFLOW_LABEL)
				overflowed = source.Moved.Uploads + source.Moved.Downloads;
			sources.push_back(source);
		}
		std::stable_sort(sources.begin(), sources.end(), [](const Source &left, const Source &right) {
			return left.Moved.UploadBytes + left.Moved.DownloadBytes >
				   right.Moved.UploadBytes + right.Moved.DownloadBytes;
		});

		// Tags are never removed and keep their index, so rows line up.
		struct Tag {
			const BenchmarkState::HeapTag *Now;
			uint64_t Bytes;
			uint64_t Blocks;
		};
		std::vector<Tag> tags;
		for (size_t index = 0; index < final.Tags.size(); index++) {
			const BenchmarkState::HeapTag &now = final.Tags[index];
			const bool known = index < Initial.Tags.size();
			tags.push_back(
				{&now,
				 now.TotalBytes - (known ? Initial.Tags[index].TotalBytes : 0),
				 now.TotalBlocks - (known ? Initial.Tags[index].TotalBlocks : 0)}
			);
		}
		const auto writeTags = [&tags](std::ostream &output, auto weight) {
			std::stable_sort(tags.begin(), tags.end(), [&weight](const Tag &left, const Tag &right) {
				return weight(left) > weight(right);
			});
			Block list(output, '[', ']');
			for (size_t index = 0; index < std::min(tags.size(), LISTED); index++) {
				const Tag &tag = tags[index];
				if (weight(tag) <= 0) break;
				list.Next() << "{\"path\": " << Quoted(tag.Now->Path)
							<< ", \"live_bytes\": " << tag.Now->LiveBytes
							<< ", \"allocated_bytes\": " << tag.Bytes << ", \"allocations\": " << tag.Blocks
							<< '}';
			}
		};

		std::ofstream output(path);
		if (!output) return false;
		output.imbue(std::locale::classic());
		output << std::setprecision(17);
		{
			Block report(output, '{', '}');
			report.Key("schema") << 2;
			report.Key("program") << Quoted(run.Program);
			report.Key("warmup_seconds") << run.WarmupSeconds;
			report.Key("duration_seconds") << run.DurationSeconds;
			report.Key("frames") << Frames.size();
			report.Key("turns") << Turns;
			report.Key("first_frame") << run.FirstFrame;
			{
				// Anything but zero means a figure below is not the whole picture.
				Block lost(report.Key("dropped"), '{', '}');
				lost.Key("spans") << Dropped - OffThreadDropped;
				lost.Key("worker_spans") << OffThreadDropped;
				lost.Key("heap_scopes") << to.DroppedScopes - from.DroppedScopes;
				lost.Key("traffic_labels") << overflowed;
			}
			{
				Block totals(report.Key("totals"), '{', '}');
				totals.Key("cpu_allocated_bytes") << to.TotalBytes - from.TotalBytes;
				totals.Key("cpu_allocations") << to.TotalBlocks - from.TotalBlocks;
				totals.Key("upload_bytes") << moved.UploadBytes;
				totals.Key("uploads") << moved.Uploads;
				totals.Key("download_bytes") << moved.DownloadBytes;
				totals.Key("downloads") << moved.Downloads;
				totals.Key("gpu_waits") << moved.Waits;
				for (const BenchmarkMetric &metric : run.Totals)
					totals.Key(metric.Name) << metric.Value;
			}
			{
				Block levels(report.Key("levels"), '{', '}');
				levels.Key("cpu_live_bytes") << to.LiveBytes;
				levels.Key("cpu_live_blocks") << to.LiveBlocks;
				// Of the process since it started, loading included.
				levels.Key("cpu_peak_bytes") << to.PeakBytes;
				levels.Key("cpu_profiler_bytes") << to.OverheadBytes;
				for (const BenchmarkMetric &metric : run.Levels)
					levels.Key(metric.Name) << metric.Value;
			}
			{
				Block times(report.Key("milliseconds"), '{', '}');
				std::vector<float> sorted(Frames.size());
				for (size_t series = 0; series < SERIES; series++) {
					double sum = 0.0;
					for (size_t frame = 0; frame < Frames.size(); frame++) {
						sorted[frame] = Frames[frame][series];
						sum += sorted[frame];
					}
					const bool whole = series + 1 == SERIES;
					if (sum <= 0.0 && !whole) continue;
					std::sort(sorted.begin(), sorted.end());
					std::string name(whole ? "frame" : GetCategoryName(static_cast<ProfileCategory>(series)));
					std::transform(name.begin(), name.end(), name.begin(), [](char character) {
						return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a')
																	: character;
					});
					Block row(times.Key(name), '{', '}');
					row.Key("mean") << sum / static_cast<double>(sorted.size());
					row.Key("p50") << Quantile(sorted, 0.50);
					row.Key("p95") << Quantile(sorted, 0.95);
					row.Key("p99") << Quantile(sorted, 0.99);
					row.Key("max") << sorted.back();
				}
				Block waited(times.Key("gpu_wait"), '{', '}');
				waited.Key("mean") << static_cast<double>(moved.WaitMicroseconds) / 1000.0 /
										  static_cast<double>(Frames.size());
			}
			{
				Block list(report.Key("traffic"), '[', ']');
				for (size_t index = 0; index < std::min(sources.size(), LISTED); index++) {
					list.Next() << "{\"label\": " << Quoted(sources[index].Name)
								<< ", \"active_frames\": " << sources[index].ActiveFrames << ", ";
					WriteTraffic(output, sources[index].Moved);
					output << '}';
				}
			}
			{
				// From before the measured time, so it says what the program does over and
				// over and nothing about this minute's times.
				report.Key("update_frames") << Initial.Updates.ClosedFrames;
				Block list(report.Key("updates"), '[', ']');
				const std::vector<DeltaRank> ranks = RankDeltas(Initial.Updates);
				for (size_t index = 0; index < std::min(ranks.size(), LISTED); index++) {
					const DeltaSource &source = *ranks[index].Source;
					list.Next() << "{\"name\": " << Quoted(source.Name)
								<< ", \"verdict\": " << Quoted(GetDeltaVerdictName(ranks[index].Verdict))
								<< ", \"hits\": " << source.Total.Hits;
					// A place that does not count its rows has none here.
					if (source.HasRows)
						output << ", \"visited\": " << source.Total.Visited
							   << ", \"changed\": " << source.Total.Changed;
					output << ", \"active_frames\": " << source.ActiveFrames
						   << ", \"changed_frames\": " << source.ChangedFrames << '}';
				}
			}
			writeTags(report.Key("heap_live"), [](const Tag &tag) { return tag.Now->LiveBytes; });
			writeTags(report.Key("heap_churn"), [](const Tag &tag) {
				return static_cast<int64_t>(tag.Bytes);
			});
			{
				Block list(report.Key("heap_growth"), '[', ']');
				for (size_t index = 0; index < std::min(final.Growth.size(), LISTED); index++) {
					const HeapGrowth &row = final.Growth[index];
					list.Next() << "{\"path\": " << Quoted(row.Path)
								<< ", \"bytes_per_second\": " << row.BytesPerSecond
								<< ", \"fit\": " << row.Fit << '}';
				}
			}
			{
				Block counters(report.Key("counters"), '{', '}');
				for (const BenchmarkState::Total &now : final.Counters) {
					const auto before = std::find_if(
						Initial.Counters.begin(),
						Initial.Counters.end(),
						[&now](const BenchmarkState::Total &old) { return old.Name == now.Name; }
					);
					const double amount =
						now.Value - (before == Initial.Counters.end() ? 0.0 : before->Value);
					if (std::isfinite(amount) && amount != 0.0) counters.Key(now.Name) << amount;
				}
			}
		}
		output << '\n';
		output.close();
		return !output.fail();
	}
}
