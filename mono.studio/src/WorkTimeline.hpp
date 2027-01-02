#pragma once

// The arithmetic of the Content Processing panel: what is kept of a source's
// work, how time is cut into the columns of its graph, what one moment cost and
// what a click pins.
//
// No ImGui and no clock here, so a suite states every case. All times are the
// source's own, which for another machine is another clock.

#include <engine/assets/WorkLog.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace studio {

	// What a source reported and is still kept.
	struct WorkHistory {
		static constexpr size_t PIECES = 32768;
		static constexpr size_t READINGS = 8192;

		uint64_t Run = 0;
		// Where the next read continues.
		uint64_t Cursor = 0;
		// The source's clock when it was last read.
		uint64_t Now = 0;
		// Pieces that ended at or before this are not all here.
		uint64_t CompleteFrom = 0;
		// Rises whenever the pieces or the readings change.
		uint64_t Revision = 0;
		std::vector<engine::assets::WorkSample> Pieces;
		std::vector<engine::assets::WorkMemory> Memory;
		std::vector<engine::assets::OpenWork> Open;

		// Adds a page that was asked for with `Cursor`. A page of another run
		// empties the history first, because its times mean nothing beside these.
		//
		// @return Whether the source has more to read at once.
		bool Take(engine::assets::WorkPage page);
	};

	// The columns of the graph.
	//
	// They are cut at whole multiples of their width, so a stretch of time stays
	// one column with the same edges while the graph moves on under it.
	struct WorkAxis {
		// How long one column is.
		uint64_t Width = 1;
		// The first column's place among all columns since the clock's zero.
		uint64_t First = 0;
		size_t Columns = 0;

		engine::assets::WorkSpan SpanOf(size_t column) const;
		uint64_t Begin() const {
			return First * Width;
		}
		uint64_t End() const {
			return (First + Columns) * Width;
		}
		// Where a time is, in columns from the left edge. Outside the graph it is
		// below zero or past `Columns`.
		double PlaceOf(uint64_t time) const;
		// The column under a pointer `x` pixels from the left edge of a graph this
		// wide, or nothing outside it.
		std::optional<size_t> ColumnAt(float x, float graphWidth) const;
	};

	// The columns that end with the last whole one before `now`. A column that is
	// still filling would read low, so it is left out.
	WorkAxis AxisEndingAt(uint64_t now, uint64_t columnWidth, size_t columns);

	// The three lines.
	struct WorkSeries {
		// Processor seconds of content work for each second: how many cores it
		// kept busy.
		std::vector<float> Cores;
		// GPU milliseconds of content work for each second.
		std::vector<float> Gpu;
		// Bytes the whole process had resident, or a negative number where nobody
		// read it.
		std::vector<double> Memory;
		float CoresPeak = 0.0f;
		float GpuPeak = 0.0f;
		double MemoryLow = 0.0;
		double MemoryHigh = 0.0;
		// Whether any piece in view had GPU timestamps. Without one there is no
		// line to draw, and zero would claim a measurement.
		bool GpuTimed = false;
	};
	WorkSeries SeriesOf(const WorkHistory &history, const WorkAxis &axis);

	// What one stretch of time cost.
	struct WorkMoment {
		engine::assets::WorkSpan Span;
		engine::assets::WorkBreakdown Cost;
		// The last reading in the stretch or shortly before it. Zero for none.
		uint64_t MemoryBytes = 0;
		// Work that had started by the end of the stretch and was still going when
		// this was read. What it cost is not in `Cost`.
		std::vector<engine::assets::OpenWork> Running;
		// Whether every piece that ran then was still kept.
		bool Whole = true;
	};
	WorkMoment MomentAt(const WorkHistory &history, engine::assets::WorkSpan span);

	// The moment a click holds.
	//
	// It is a copy, so nothing that arrives or leaves later changes it.
	struct WorkPin {
		std::optional<WorkMoment> Held;

		// One frame of the mouse. A click over the graph frees what is held, or
		// holds the column under the pointer.
		//
		// @param under   The column's span, or nothing when the pointer is not over
		//                the graph.
		// @param clicked Whether the left button was pressed and released there.
		// @return Whether what is held changed.
		bool Step(const WorkHistory &history, std::optional<engine::assets::WorkSpan> under, bool clicked);

		// How many pieces that ran in the held moment have ended since it was
		// held. They are not in its cost.
		uint32_t EndedSince(const WorkHistory &history) const;

		// Whether the held moment has left what is kept, so that only the copy is
		// left of it.
		bool LeftKept(const WorkHistory &history) const;
	};

	// One line of the breakdown table: an asset, or one of its stages under it.
	struct WorkRow {
		size_t Asset = 0;
		// Which of the asset's stages, or `ASSET` for the asset itself.
		size_t Stage = ASSET;
		static constexpr size_t ASSET = SIZE_MAX;
	};

	// The rows of a breakdown. An asset with one stage is one row.
	std::vector<WorkRow> RowsOf(const engine::assets::WorkBreakdown &cost);

	// A round number at or above `peak`, for the top of a lane: 1, 2 or 5 times a
	// power of ten.
	double LaneTop(double peak, double least);
}
