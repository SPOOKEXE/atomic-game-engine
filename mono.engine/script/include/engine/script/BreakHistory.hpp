#pragma once

// Reads a breakpoint's history: values over time, two iterations side by side,
// the numbers of a profile, and all of it as text.
//
// Free functions over `Debugger`'s records, so a panel, a plugin and a test read
// the same answer. Nothing here changes a record.
//
// @tier L9 · shared

#include <engine/script/Debugger.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	// One variable of a history table.
	//
	// @since v0.28
	struct HistoryColumn {
		std::string Name;
		bool Upvalue = false;
		// Whether any captured value is a number, so it can be plotted.
		bool Numeric = false;
	};

	// One variable at one iteration.
	//
	// @since v0.28
	struct HistoryCell {
		// Null when the variable was not in scope.
		const DebugLocal *Value = nullptr;
		// Whether it differs from the iteration before it of the same script
		// instance. The first one of an instance never does.
		bool Changed = false;
	};

	// A breakpoint's captures with one row per iteration, oldest first, and one
	// column per variable of the innermost frame.
	//
	// Borrows from the history: it is valid until the next record or clear.
	//
	// @since v0.28
	struct HistoryTable {
		std::vector<HistoryColumn> Columns;
		std::vector<const DebugHit *> Rows;
		// Row by row.
		std::vector<HistoryCell> Cells;

		const HistoryCell &At(size_t row, size_t column) const {
			return Cells[row * Columns.size() + column];
		}
	};

	// Whether two captured values read the same. Entries are compared, so a
	// table that was changed in place counts as changed.
	bool SameValue(const DebugLocal &left, const DebugLocal &right);

	// Builds the table of a history.
	//
	// @param history What a breakpoint captured.
	// @param maximumColumns The most variables to list. Locals come first.
	// @since v0.28
	HistoryTable TabulateHistory(const BreakHistory &history, size_t maximumColumns = 32);

	// One column as numbers, for a plot. An iteration without a number there
	// answers NaN.
	//
	// @since v0.28
	std::vector<double> SeriesOf(const HistoryTable &table, size_t column);

	// How one value moved between two iterations.
	//
	// @since v0.28
	enum class ValueChangeKind : uint8_t { Same, Changed, Added, Removed };

	// One value of either of two iterations.
	//
	// @since v0.28
	struct ValueChange {
		// `name`, or `name.key` for a table's entry.
		std::string Path;
		// The frame, innermost being zero.
		size_t Frame = 0;
		bool Upvalue = false;
		ValueChangeKind Kind = ValueChangeKind::Same;
		std::string Before;
		std::string After;
	};

	// Every value of two captures side by side, unchanged ones included.
	//
	// Frames are paired from the innermost out. A table that changed is followed
	// by its entries that changed.
	//
	// @since v0.28
	std::vector<ValueChange> CompareHits(const DebugHit &before, const DebugHit &after);

	// One metric of a profile, summed up.
	//
	// @since v0.28
	struct ProfileRow {
		CostMetric Metric = CostMetric::Compute;
		// False when this build cannot measure it. The numbers are then zero and
		// a reader prints n/a.
		bool Measured = true;
		// Over every iteration since the last clear, nested ones left out.
		double Total = 0.0;
		double Mean = 0.0;
		// Over every iteration since the last clear.
		double Minimum = 0.0;
		double Maximum = 0.0;
		// Over the iterations still kept, by nearest rank.
		double Percentile95 = 0.0;
	};

	// Sums up a profile, one row per metric. Empty when nothing was measured.
	//
	// @since v0.28
	std::vector<ProfileRow> SummariseProfile(const BreakHistory &history);

	// The value below which `fraction` of the kept iterations fall, by nearest
	// rank. Zero when none is kept.
	double CostPercentile(const BreakHistory &history, CostMetric metric, double fraction);

	// A cost as a person reads it, such as `1.25 ms` or `3.4 KiB`.
	std::string FormatCost(double value, CostUnit unit);

	// The captures as text for a person, one block per iteration, with what
	// changed marked by `*`.
	//
	// @since v0.28
	std::string ExportHistoryText(const Breakpoint &point, const BreakHistory &history);

	// The captures as CSV (RFC 4180), one row per iteration and one column per
	// variable of the innermost frame.
	//
	// @since v0.28
	std::string ExportHistoryCsv(const BreakHistory &history);

	// The kept measured iterations as CSV, one row each. A metric this build
	// cannot measure is an empty field.
	//
	// @since v0.28
	std::string ExportProfileCsv(const BreakHistory &history);
}
