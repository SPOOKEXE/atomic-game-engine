#include <engine/script/BreakHistory.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <utility>

namespace engine::script {

	bool SameValue(const DebugLocal &left, const DebugLocal &right) {
		if (left.Kind != right.Kind || left.Value != right.Value ||
			left.Entries.size() != right.Entries.size())
			return false;
		// The text of a number is rounded, so the number itself decides. Two
		// NaNs read the same.
		if (left.Kind == DebugValueKind::Number && left.Number != right.Number &&
			!(std::isnan(left.Number) && std::isnan(right.Number))) {
			return false;
		}
		return std::equal(
			left.Entries.begin(),
			left.Entries.end(),
			right.Entries.begin(),
			[](const DebugLocal &one, const DebugLocal &other) {
				return one.Name == other.Name && SameValue(one, other);
			}
		);
	}

	namespace {
		// A variable by name. The last one of a name is the one in scope, since
		// an inner local shadows an outer one.
		const DebugLocal *FindValue(const std::vector<DebugLocal> &values, std::string_view name) {
			const auto found = std::find_if(values.rbegin(), values.rend(), [name](const DebugLocal &value) {
				return value.Name == name;
			});
			return found == values.rend() ? nullptr : &*found;
		}

		const std::vector<DebugLocal> &ValuesOf(const DebugFrame &frame, bool upvalues) {
			return upvalues ? frame.Upvalues : frame.Locals;
		}

		const DebugLocal *CellOf(const DebugHit &hit, const HistoryColumn &column) {
			if (hit.Frames.empty()) return nullptr;
			return FindValue(ValuesOf(hit.Frames.front(), column.Upvalue), column.Name);
		}

		std::string Number(double value) {
			char text[40];
			std::snprintf(text, sizeof(text), "%.17g", value);
			return text;
		}

		// One CSV field, quoted when it has to be.
		void AppendField(std::string &into, std::string_view text) {
			if (text.find_first_of(",\"\r\n") == std::string_view::npos) {
				into += text;
				return;
			}
			into += '"';
			for (const char letter : text) {
				if (letter == '"') into += '"';
				into += letter;
			}
			into += '"';
		}

		std::string InstanceText(ecs::Entity instance) {
			return instance == ecs::NULL_ENTITY ? std::string() : "#" + std::to_string(instance.Id);
		}
	}

	HistoryTable TabulateHistory(const BreakHistory &history, size_t maximumColumns) {
		HistoryTable table;
		table.Rows.reserve(history.Captures.size());
		for (const DebugHit &hit : history.Captures)
			table.Rows.push_back(&hit);

		for (const bool upvalues : {false, true}) {
			for (const DebugHit *hit : table.Rows) {
				if (hit->Frames.empty()) continue;
				for (const DebugLocal &value : ValuesOf(hit->Frames.front(), upvalues)) {
					const auto known = std::find_if(
						table.Columns.begin(), table.Columns.end(), [&](const HistoryColumn &column) {
							return column.Upvalue == upvalues && column.Name == value.Name;
						}
					);
					if (known == table.Columns.end() && table.Columns.size() < maximumColumns)
						table.Columns.push_back({value.Name, upvalues, false});
				}
			}
		}

		table.Cells.resize(table.Rows.size() * table.Columns.size());
		for (size_t column = 0; column < table.Columns.size(); column++) {
			// Scripts that share a chunk each have their own sequence of values.
			std::map<uint64_t, const DebugLocal *> before;
			for (size_t row = 0; row < table.Rows.size(); row++) {
				HistoryCell &cell = table.Cells[row * table.Columns.size() + column];
				cell.Value = CellOf(*table.Rows[row], table.Columns[column]);
				if (cell.Value != nullptr && cell.Value->Kind == DebugValueKind::Number)
					table.Columns[column].Numeric = true;
				const auto [previous, first] = before.try_emplace(table.Rows[row]->Instance.Id, cell.Value);
				if (first) continue;
				cell.Changed = cell.Value != nullptr && previous->second != nullptr
								   ? !SameValue(*cell.Value, *previous->second)
								   : cell.Value != previous->second;
				previous->second = cell.Value;
			}
		}
		return table;
	}

	std::vector<double> SeriesOf(const HistoryTable &table, size_t column) {
		std::vector<double> series(table.Rows.size(), std::numeric_limits<double>::quiet_NaN());
		if (column >= table.Columns.size()) return series;
		for (size_t row = 0; row < table.Rows.size(); row++) {
			const DebugLocal *value = table.At(row, column).Value;
			if (value != nullptr && value->Kind == DebugValueKind::Number) series[row] = value->Number;
		}
		return series;
	}

	namespace {
		// Where a comparison stands, and where it writes.
		struct Comparison {
			std::vector<ValueChange> &Out;
			size_t Frame = 0;
			bool Upvalue = false;
		};

		std::string Joined(const std::string &path, const std::string &name) {
			if (path.empty()) return name;
			return name.starts_with('[') ? path + name : path + "." + name;
		}

		void CompareLists(
			const Comparison &at,
			const std::string &path,
			const std::vector<DebugLocal> &before,
			const std::vector<DebugLocal> &after
		);

		void CompareValues(
			const Comparison &at, const std::string &path, const DebugLocal *before, const DebugLocal *after
		) {
			ValueChange change;
			change.Path = path;
			change.Frame = at.Frame;
			change.Upvalue = at.Upvalue;
			if (before != nullptr) change.Before = before->Value;
			if (after != nullptr) change.After = after->Value;
			change.Kind = before == nullptr			   ? ValueChangeKind::Added
						  : after == nullptr		   ? ValueChangeKind::Removed
						  : SameValue(*before, *after) ? ValueChangeKind::Same
													   : ValueChangeKind::Changed;
			const bool inside = change.Kind == ValueChangeKind::Changed;
			at.Out.push_back(std::move(change));
			if (inside) CompareLists(at, path, before->Entries, after->Entries);
		}

		void CompareLists(
			const Comparison &at,
			const std::string &path,
			const std::vector<DebugLocal> &before,
			const std::vector<DebugLocal> &after
		) {
			const bool entries = !path.empty();
			for (const DebugLocal &value : after) {
				if (FindValue(after, value.Name) != &value) continue;
				const DebugLocal *old = FindValue(before, value.Name);
				// An unchanged entry says nothing its table does not.
				if (entries && old != nullptr && SameValue(*old, value)) continue;
				CompareValues(at, Joined(path, value.Name), old, &value);
			}
			for (const DebugLocal &value : before) {
				if (FindValue(before, value.Name) == &value && FindValue(after, value.Name) == nullptr)
					CompareValues(at, Joined(path, value.Name), &value, nullptr);
			}
		}
	}

	std::vector<ValueChange> CompareHits(const DebugHit &before, const DebugHit &after) {
		static const DebugFrame NONE;
		std::vector<ValueChange> changes;
		const size_t frames = std::max(before.Frames.size(), after.Frames.size());
		for (size_t frame = 0; frame < frames; frame++) {
			const DebugFrame &left = frame < before.Frames.size() ? before.Frames[frame] : NONE;
			const DebugFrame &right = frame < after.Frames.size() ? after.Frames[frame] : NONE;
			for (const bool upvalues : {false, true})
				CompareLists(
					{changes, frame, upvalues}, {}, ValuesOf(left, upvalues), ValuesOf(right, upvalues)
				);
		}
		return changes;
	}

	double CostPercentile(const BreakHistory &history, CostMetric metric, double fraction) {
		if (history.Profiles.empty()) return 0.0;
		std::vector<double> values;
		values.reserve(history.Profiles.size());
		for (const ProfiledIteration &iteration : history.Profiles)
			values.push_back(CostOf(iteration.Cost, metric));
		const double rank = std::ceil(std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size()));
		const size_t index = rank < 1.0 ? 0 : static_cast<size_t>(rank) - 1;
		std::nth_element(values.begin(), values.begin() + static_cast<ptrdiff_t>(index), values.end());
		return values[index];
	}

	std::vector<ProfileRow> SummariseProfile(const BreakHistory &history) {
		std::vector<ProfileRow> rows;
		if (history.Totals.Iterations == 0) return rows;
		// Whether the engine's heap is counted is a fact of the build, so any
		// iteration answers it.
		const IterationCost sample = history.Worst ? history.Worst->Cost : IterationCost{};
		for (size_t index = 0; index < static_cast<size_t>(CostMetric::Count); index++) {
			ProfileRow &row = rows.emplace_back();
			row.Metric = static_cast<CostMetric>(index);
			row.Measured = CostMeasured(sample, row.Metric);
			if (!row.Measured) continue;
			const CostStatistic &statistic = history.Totals.Of(row.Metric);
			row.Total = statistic.Total;
			row.Mean = history.Totals.Mean(row.Metric);
			row.Minimum = statistic.Minimum;
			row.Maximum = statistic.Maximum;
			row.Percentile95 = CostPercentile(history, row.Metric, 0.95);
		}
		return rows;
	}

	std::string FormatCost(double value, CostUnit unit) {
		struct Step {
			double Size;
			const char *Name;
		};
		static constexpr Step TIMES[] = {{1e9, "s"}, {1e6, "ms"}, {1e3, "us"}};
		static constexpr Step SIZES[] = {
			{1024.0 * 1024.0 * 1024.0, "GiB"}, {1024.0 * 1024.0, "MiB"}, {1024.0, "KiB"}
		};
		char text[64];
		if (unit != CostUnit::Number) {
			for (const Step &step : unit == CostUnit::Nanoseconds ? TIMES : SIZES) {
				if (std::fabs(value) < step.Size) continue;
				std::snprintf(text, sizeof(text), "%.2f %s", value / step.Size, step.Name);
				return text;
			}
		}
		// A mean of a count may have a fraction worth showing.
		const char *format = value == std::floor(value) ? "%.0f%s" : "%.1f%s";
		std::snprintf(
			text,
			sizeof(text),
			format,
			value,
			unit == CostUnit::Nanoseconds ? " ns"
			: unit == CostUnit::Bytes	  ? " B"
										  : ""
		);
		return text;
	}

	namespace {
		void AppendValues(
			std::string &text, const DebugHit *before, const DebugHit &hit, size_t frame, bool upvalues
		) {
			for (const DebugLocal &value : ValuesOf(hit.Frames[frame], upvalues)) {
				const DebugLocal *old = before != nullptr && frame < before->Frames.size()
											? FindValue(ValuesOf(before->Frames[frame], upvalues), value.Name)
											: nullptr;
				const bool changed = before != nullptr && (old == nullptr || !SameValue(*old, value));
				text += changed ? "  * " : "    ";
				if (upvalues) text += "^";
				text += value.Name + " = ";
				// One value, one line.
				for (const char letter : value.Value) {
					if (letter == '\n')
						text += "\\n";
					else if (letter != '\r')
						text += letter;
				}
				text += "\n";
			}
		}
	}

	std::string ExportHistoryText(const Breakpoint &point, const BreakHistory &history) {
		std::string text = point.Source + ":" + std::to_string(point.Line);
		if (point.IsSpan()) text += "-" + std::to_string(point.EndLine);
		text += "\n" + std::to_string(point.Hits) + " hits, " + std::to_string(history.Captures.size()) +
				" kept, " + std::to_string(history.CapturesDropped) + " dropped, " +
				std::to_string(history.CapturesSkipped) + " not captured\n";

		std::map<uint64_t, const DebugHit *> before;
		for (const DebugHit &hit : history.Captures) {
			char head[128];
			std::snprintf(
				head,
				sizeof(head),
				"\nhit %llu  tick %llu  %.6f s  thread %u",
				static_cast<unsigned long long>(hit.HitIndex),
				static_cast<unsigned long long>(hit.Tick),
				hit.Seconds,
				hit.Thread
			);
			text += head;
			if (hit.Instance != ecs::NULL_ENTITY) text += "  script " + InstanceText(hit.Instance);
			text += "\n";

			const DebugHit *previous = std::exchange(before[hit.Instance.Id], &hit);
			for (size_t frame = 0; frame < hit.Frames.size(); frame++) {
				const DebugFrame &record = hit.Frames[frame];
				text += "  " + (record.Function.empty() ? std::string("(chunk)") : record.Function) + "  " +
						record.Source + ":" + std::to_string(record.Line) + "\n";
				AppendValues(text, previous, hit, frame, false);
				AppendValues(text, previous, hit, frame, true);
			}
			if (hit.FramesDropped > 0) text += "  " + std::to_string(hit.FramesDropped) + " more frames\n";
		}
		return text;
	}

	std::string ExportHistoryCsv(const BreakHistory &history) {
		const HistoryTable table = TabulateHistory(history, DebugFrame::MAXIMUM_VALUES * 2);
		std::string text = "hit,tick,seconds,thread,script,line";
		for (const HistoryColumn &column : table.Columns) {
			text += ",";
			AppendField(text, column.Upvalue ? "^" + column.Name : column.Name);
		}
		text += "\r\n";
		for (size_t row = 0; row < table.Rows.size(); row++) {
			const DebugHit &hit = *table.Rows[row];
			text += std::to_string(hit.HitIndex) + "," + std::to_string(hit.Tick) + "," +
					Number(hit.Seconds) + "," + std::to_string(hit.Thread) + "," +
					InstanceText(hit.Instance) + "," + std::to_string(hit.Line);
			for (size_t column = 0; column < table.Columns.size(); column++) {
				text += ",";
				const DebugLocal *value = table.At(row, column).Value;
				if (value == nullptr) continue;
				AppendField(
					text, value->Kind == DebugValueKind::Number ? Number(value->Number) : value->Value
				);
			}
			text += "\r\n";
		}
		return text;
	}

	std::string ExportProfileCsv(const BreakHistory &history) {
		std::string text = "iteration,hit,tick,seconds,thread,script,end,nested";
		constexpr auto METRICS = static_cast<size_t>(CostMetric::Count);
		for (size_t metric = 0; metric < METRICS; metric++) {
			text += ",";
			text += DescribeMetric(static_cast<CostMetric>(metric)).Name;
		}
		text += "\r\n";
		for (const ProfiledIteration &iteration : history.Profiles) {
			text += std::to_string(iteration.Index) + "," + std::to_string(iteration.HitIndex) + "," +
					std::to_string(iteration.Tick) + "," + Number(iteration.Seconds) + "," +
					std::to_string(iteration.Thread) + "," + InstanceText(iteration.Instance) + ",";
			text += IterationEndName(iteration.End);
			text += iteration.Nested ? ",yes" : ",no";
			for (size_t index = 0; index < METRICS; index++) {
				const auto metric = static_cast<CostMetric>(index);
				text += ",";
				if (CostMeasured(iteration.Cost, metric)) text += Number(CostOf(iteration.Cost, metric));
			}
			text += "\r\n";
		}
		return text;
	}
}
