// The Markdown half of FrameWindow.hpp.

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameWindow.hpp>
#include <engine/core/Version.hpp>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <system_error>

namespace engine::core {
	namespace {
		template <typename... Arguments>
		void Append(std::string &out, const char *format, Arguments... arguments) {
			char line[256];
			const int written = std::snprintf(line, sizeof(line), format, arguments...);
			if (written > 0) out.append(line, std::min(static_cast<size_t>(written), sizeof(line) - 1));
		}

		// A name from a script can hold anything. One row stays one row.
		void AppendName(std::string &out, std::string_view name, bool table) {
			for (const char letter : name) {
				if (static_cast<unsigned char>(letter) < 0x20 || letter == '`')
					out += ' ';
				else if (table && letter == '|')
					out += "\\|";
				else
					out += letter;
			}
		}

		std::string Bytes(double bytes) {
			const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
			size_t unit = 0;
			for (; (bytes >= 1024.0 || bytes <= -1024.0) && unit + 1 < std::size(units); unit++)
				bytes /= 1024.0;
			std::string out;
			Append(out, unit == 0 ? "%.0f %s" : "%.2f %s", bytes, units[unit]);
			return out;
		}

		void AppendSpans(std::string &out, std::string_view title, const FrameReading &reading) {
			Append(
				out,
				"\n### %.*s\n\n%.3f ms, of it %.3f busy, %.3f idle and %.3f outside every span.\n",
				static_cast<int>(title.size()),
				title.data(),
				reading.FrameMilliseconds,
				reading.BusyMilliseconds,
				reading.IdleMilliseconds,
				reading.UnmarkedMilliseconds
			);
			if (reading.Dropped > 0)
				Append(out, "%zu spans were lost, so the tree is not whole.\n", reading.Dropped);
			// A tree needs its indent, which a table cell drops.
			out += "\n```text\n  total ms    busy ms    idle ms    self ms  category    span\n";
			for (const FrameSpan &span : reading.Spans) {
				Append(
					out,
					"%10.3f %10.3f %10.3f %10.3f  %-10s  ",
					span.Milliseconds,
					std::max(span.Milliseconds - span.IdleMilliseconds, 0.0f),
					span.IdleMilliseconds,
					span.SelfMilliseconds,
					std::string(GetCategoryName(span.Category)).c_str()
				);
				out.append(size_t{std::min(span.Depth, FrameGraph::MAXIMUM_DEPTH)} * 2, ' ');
				AppendName(out, span.Name, false);
				if (span.Reported) out += " (reported)";
				out += '\n';
			}
			out += "```\n";
		}

		void AppendCategories(std::string &out, const FrameReading &reading) {
			out += "\n### Categories\n\n| category | self ms |\n| --- | ---: |\n";
			for (size_t index = 0; index < reading.Categories.size(); index++) {
				if (reading.Categories[index] <= 0.0f) continue;
				const std::string name(GetCategoryName(static_cast<ProfileCategory>(index)));
				Append(out, "| %s | %.3f |\n", name.c_str(), reading.Categories[index]);
			}
			if (reading.Counts.empty()) return;
			out += "\n### Counts\n\n| category | count | value |\n| --- | --- | ---: |\n";
			for (const FrameCount &count : reading.Counts) {
				Append(out, "| %s | ", std::string(GetCategoryName(count.Category)).c_str());
				AppendName(out, count.Name, true);
				Append(out, " | %.10g |\n", count.Value);
			}
		}

		void AppendRows(std::string &out, std::string_view title, const std::vector<FrameRow> &rows) {
			Append(out, "\n### %.*s\n\n", static_cast<int>(title.size()), title.data());
			if (rows.empty()) {
				out += "None were recorded.\n";
				return;
			}
			out += "| name | value | samples |\n| --- | ---: | ---: |\n";
			for (const FrameRow &row : rows) {
				out += "| ";
				AppendName(out, row.Name, true);
				Append(out, row.IsTime ? " | %.3f ms | %u |\n" : " | %.10g | %u |\n", row.Value, row.Samples);
			}
		}

		void AppendHeap(std::string &out, const HeapFigures &heap, size_t samples) {
			Append(out, "\n### Heap\n\nFrom %zu samples, taken about once a second.\n", samples);
			out += "\n| figure | value |\n| --- | ---: |\n";
			const auto bytes = [&out](const char *name, auto value) {
				Append(out, "| %s | %s |\n", name, Bytes(static_cast<double>(value)).c_str());
			};
			const auto count = [&out](const char *name, auto value) {
				Append(out, "| %s | %.0f |\n", name, static_cast<double>(value));
			};
			bytes("live", heap.Totals.LiveBytes);
			bytes("peak", heap.Totals.PeakBytes);
			bytes("ever allocated", heap.Totals.TotalBytes);
			bytes("profiler overhead", heap.Totals.OverheadBytes);
			count("live blocks", heap.Totals.LiveBlocks);
			count("blocks ever allocated", heap.Totals.TotalBlocks);
			if (heap.Totals.DroppedScopes > 0) count("scopes refused", heap.Totals.DroppedScopes);
			if (heap.Gpu.AllocatedBytes > 0) {
				bytes("gpu live", heap.Gpu.LiveBytes);
				bytes("gpu peak", heap.Gpu.PeakBytes);
				bytes("gpu buffers", heap.Gpu.BufferBytes);
				bytes("gpu transfer buffers", heap.Gpu.TransferBufferBytes);
				bytes("gpu textures", heap.Gpu.TextureBytes);
			}
			if (heap.Rows.empty()) return;
			out += "\n```text\n  with children          self      blocks  tag\n";
			for (const HeapTreeRow &row : heap.Rows) {
				Append(
					out,
					"%15s %13s %11lld  ",
					Bytes(static_cast<double>(row.InclusiveBytes)).c_str(),
					Bytes(static_cast<double>(row.SelfBytes)).c_str(),
					static_cast<long long>(row.LiveBlocks)
				);
				out.append(size_t{row.Depth} * 2, ' ');
				AppendName(out, row.Name, false);
				out += '\n';
			}
			out += "```\n";
		}

		bool
		WriteReportText(const std::filesystem::path &path, const std::string &text, std::string &failure) {
			std::error_code error;
			if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), error);
			if (error) {
				failure = "cannot make " + path.parent_path().string() + ": " + error.message();
				return false;
			}
			std::ofstream out(path, std::ios::binary | std::ios::trunc);
			out << text;
			out.close();
			if (!out) {
				failure = "cannot write " + path.string();
				return false;
			}
			return true;
		}
	}

	std::string FormatFrameReport(const FrameReport &report) {
		const std::string program(report.Program);
		const std::string unit(report.Unit);
		const size_t frames = report.Frames != nullptr ? report.Frames->Frames() : 0;
		std::string out;
		Append(out, "# %s frame report\n\n", program.c_str());
		Append(out, "Version %s. ", std::string(Version()).c_str());
		if (!FrameGraph::IsOptimisedBuild())
			out += "This build is unoptimised, so every time below is far above its shipped cost. ";
		Append(out, "Read from the last %zu %ss.\n\n", frames, unit.c_str());
		Append(out, "- `raw` is the newest %s as it was.\n", unit.c_str());
		out += "- `q50`, `q90` and `max` pick each figure on its own: half, nine in ten, or all of the ";
		Append(out, "%ss cost that or less.\n", unit.c_str());
		Append(out, "- Something that did not run in a %s counts as zero there.\n", unit.c_str());
		out += "- `reported` work ran on another thread or on the device, beside its parent.\n";

		for (size_t index = 0; index < static_cast<size_t>(FrameStatistic::Count); index++) {
			const auto statistic = static_cast<FrameStatistic>(index);
			Append(out, "\n## %s\n", std::string(GetFrameStatisticName(statistic)).c_str());
			if (report.Frames != nullptr) {
				const FrameReading reading = report.Frames->Read(statistic);
				AppendSpans(out, "Spans", reading);
				AppendCategories(out, reading);
			}
			if (report.Gpu != nullptr) AppendSpans(out, "GPU spans", report.Gpu->Read(statistic));
			if (report.Systems != nullptr) AppendRows(out, "Systems", report.Systems->Read(statistic));
			if (report.Counters != nullptr) AppendRows(out, "Counters", report.Counters->Read(statistic));
			if (report.Heap != nullptr) AppendHeap(out, report.Heap->Read(statistic), report.Heap->Samples());
		}
		if (report.Deltas != nullptr) {
			Append(out, "\n## Updates\n\nCounted since collection began, over every %s.\n\n", unit.c_str());
			out += FormatDeltaReport(*report.Deltas, report.Unit);
		}
		return out;
	}

	bool
	WriteFrameReport(const std::filesystem::path &path, const FrameReport &report, std::string &failure) {
		return WriteReportText(path, FormatFrameReport(report), failure);
	}

	bool WriteDeltaReport(
		const std::filesystem::path &path,
		const DeltaSample &sample,
		std::string_view program,
		std::string_view unit,
		std::string &failure
	) {
		if (path.extension() == ".json") return WriteReportText(path, FormatDeltaJson(sample, unit), failure);
		std::string out;
		Append(out, "# %s update report\n\n", std::string(program).c_str());
		Append(out, "Version %s. ", std::string(Version()).c_str());
		return WriteReportText(path, out + FormatDeltaReport(sample, unit), failure);
	}

	std::filesystem::path NextFrameReportPath(
		const std::filesystem::path &directory,
		std::string_view program,
		std::chrono::system_clock::time_point now
	) {
		const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
		std::tm local{};
#if defined(_WIN32)
		localtime_s(&local, &seconds);
#else
		localtime_r(&seconds, &local);
#endif
		std::string stem(program);
		Append(
			stem,
			"-%04d%02d%02d-%02d%02d%02d",
			local.tm_year + 1900,
			local.tm_mon + 1,
			local.tm_mday,
			local.tm_hour,
			local.tm_min,
			local.tm_sec
		);
		std::filesystem::path path = directory / (stem + ".md");
		std::error_code error;
		for (int suffix = 1; std::filesystem::exists(path, error) && suffix < 1000; suffix++)
			path = directory / (stem + "-" + std::to_string(suffix) + ".md");
		return path;
	}
}
