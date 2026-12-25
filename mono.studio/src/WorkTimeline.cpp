#include "WorkTimeline.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace studio {

	namespace {
		using engine::assets::OpenWork;
		using engine::assets::WorkBreakdown;
		using engine::assets::WorkMemory;
		using engine::assets::WorkSample;
		using engine::assets::WorkSpan;

		// How old a memory reading may be and still speak for a moment. Readings
		// come four times a second while anything works or anybody looks.
		constexpr uint64_t READING_HOLDS = 1'000'000'000;

		// Drops the oldest once there is a quarter too many, so that the move is
		// paid for once in many pages.
		template <class T> size_t Excess(const std::vector<T> &held, size_t limit) {
			return held.size() > limit + limit / 4 ? held.size() - limit : 0;
		}

		// The last reading at or before a time, if it is recent enough.
		const WorkMemory *ReadingAt(const std::vector<WorkMemory> &readings, uint64_t time) {
			const auto after = std::ranges::upper_bound(readings, time, {}, &WorkMemory::AtNanoseconds);
			if (after == readings.begin()) return nullptr;
			const WorkMemory &last = *std::prev(after);
			return time - last.AtNanoseconds <= READING_HOLDS ? &last : nullptr;
		}
	}

	bool WorkHistory::Take(engine::assets::WorkPage page) {
		if (page.Run != Run) {
			const bool fromStart = Cursor == 0;
			const uint64_t revision = Revision;
			*this = {};
			Run = page.Run;
			Revision = revision + 1;
			// This page began at the old run's cursor, so it is read again whole.
			if (!fromStart) return true;
		}
		Cursor = page.Next;
		Now = std::max(Now, page.NowNanoseconds);
		CompleteFrom = std::max(CompleteFrom, page.CompleteFrom);
		Open = std::move(page.Open);
		if (page.Samples.empty() && page.Memory.empty()) return page.More;

		Revision++;
		std::ranges::move(page.Samples, std::back_inserter(Pieces));
		std::ranges::move(page.Memory, std::back_inserter(Memory));
		if (const size_t excess = Excess(Pieces, PIECES)) {
			const auto end = Pieces.begin() + static_cast<ptrdiff_t>(excess);
			for (auto piece = Pieces.begin(); piece != end; ++piece)
				CompleteFrom = std::max(CompleteFrom, piece->EndNanoseconds);
			Pieces.erase(Pieces.begin(), end);
		}
		if (const size_t excess = Excess(Memory, READINGS))
			Memory.erase(Memory.begin(), Memory.begin() + static_cast<ptrdiff_t>(excess));
		return page.More;
	}

	WorkSpan WorkAxis::SpanOf(size_t column) const {
		return {(First + column) * Width, (First + column + 1) * Width};
	}

	double WorkAxis::PlaceOf(uint64_t time) const {
		return (static_cast<double>(time) - static_cast<double>(Begin())) / static_cast<double>(Width);
	}

	std::optional<size_t> WorkAxis::ColumnAt(float x, float graphWidth) const {
		if (!(x >= 0.0f) || !(x < graphWidth) || Columns == 0) return std::nullopt;
		const auto column = static_cast<size_t>(x / graphWidth * static_cast<float>(Columns));
		return std::min(column, Columns - 1);
	}

	WorkAxis AxisEndingAt(uint64_t now, uint64_t columnWidth, size_t columns) {
		WorkAxis axis;
		axis.Width = std::max<uint64_t>(columnWidth, 1);
		axis.Columns = columns;
		// A clock younger than the graph is wide starts at its left edge.
		axis.First = now / axis.Width - std::min<uint64_t>(now / axis.Width, columns);
		return axis;
	}

	WorkSeries SeriesOf(const WorkHistory &history, const WorkAxis &axis) {
		WorkSeries out;
		std::vector<double> cpu(axis.Columns), gpu(axis.Columns);
		const WorkSpan view{axis.Begin(), axis.End()};
		for (const WorkSample &piece : history.Pieces) {
			if (engine::assets::ShareWithin(piece, view) <= 0.0) continue;
			out.GpuTimed |= piece.GpuNanoseconds > 0;
			const uint64_t from = std::max(piece.StartNanoseconds, view.From);
			const uint64_t to = std::min(std::max(piece.EndNanoseconds, piece.StartNanoseconds + 1), view.To);
			const auto last = static_cast<size_t>((to - 1) / axis.Width - axis.First);
			for (auto column = static_cast<size_t>(from / axis.Width - axis.First); column <= last;
				 column++) {
				const double share = engine::assets::ShareWithin(piece, axis.SpanOf(column));
				cpu[column] += share * static_cast<double>(piece.CpuNanoseconds);
				gpu[column] += share * static_cast<double>(piece.GpuNanoseconds);
			}
		}

		const auto width = static_cast<double>(axis.Width);
		bool read = false;
		for (size_t column = 0; column < axis.Columns; column++) {
			out.Cores.push_back(static_cast<float>(cpu[column] / width));
			out.Gpu.push_back(static_cast<float>(gpu[column] / width * 1000.0));
			out.CoresPeak = std::max(out.CoresPeak, out.Cores.back());
			out.GpuPeak = std::max(out.GpuPeak, out.Gpu.back());
			const WorkMemory *reading = ReadingAt(history.Memory, axis.SpanOf(column).To - 1);
			if (reading == nullptr) {
				out.Memory.push_back(-1.0);
				continue;
			}
			const auto bytes = static_cast<double>(reading->Bytes);
			out.Memory.push_back(bytes);
			out.MemoryLow = read ? std::min(out.MemoryLow, bytes) : bytes;
			out.MemoryHigh = read ? std::max(out.MemoryHigh, bytes) : bytes;
			read = true;
		}
		return out;
	}

	WorkMoment MomentAt(const WorkHistory &history, WorkSpan span) {
		WorkMoment out;
		out.Span = span;
		out.Cost = engine::assets::BreakDown(history.Pieces, span);
		if (const WorkMemory *reading = ReadingAt(history.Memory, span.To - std::min<uint64_t>(span.To, 1)))
			out.MemoryBytes = reading->Bytes;
		std::ranges::copy_if(history.Open, std::back_inserter(out.Running), [span](const OpenWork &work) {
			return work.StartNanoseconds < span.To;
		});
		out.Whole = span.From >= history.CompleteFrom;
		return out;
	}

	bool WorkPin::Step(const WorkHistory &history, std::optional<WorkSpan> under, bool clicked) {
		if (!clicked || !under) return false;
		if (Held)
			Held.reset();
		else
			Held = MomentAt(history, *under);
		return true;
	}

	uint32_t WorkPin::EndedSince(const WorkHistory &history) const {
		// Once pieces of it are dropped the count says nothing.
		if (!Held || Held->Span.From < history.CompleteFrom) return 0;
		uint32_t pieces = 0;
		for (const WorkSample &piece : history.Pieces)
			pieces += engine::assets::ShareWithin(piece, Held->Span) > 0.0 ? 1 : 0;
		return pieces - std::min(pieces, Held->Cost.Total.Pieces);
	}

	bool WorkPin::LeftKept(const WorkHistory &history) const {
		return Held && Held->Whole && Held->Span.From < history.CompleteFrom;
	}

	std::vector<WorkRow> RowsOf(const WorkBreakdown &cost) {
		std::vector<WorkRow> rows;
		for (size_t asset = 0; asset < cost.Assets.size(); asset++) {
			rows.push_back({asset, WorkRow::ASSET});
			if (cost.Assets[asset].Stages.size() < 2) continue;
			for (size_t stage = 0; stage < cost.Assets[asset].Stages.size(); stage++)
				rows.push_back({asset, stage});
		}
		return rows;
	}

	double LaneTop(double peak, double least) {
		if (!(peak > least)) return least;
		const double power = std::pow(10.0, std::floor(std::log10(peak)));
		for (const double step : {1.0, 2.0, 5.0})
			// The room keeps 0.3 / 0.1 from rounding up a whole step.
			if (peak <= step * power * (1.0 + 1e-9)) return step * power;
		return 10.0 * power;
	}
}
