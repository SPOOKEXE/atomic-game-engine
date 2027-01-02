// Every iteration of a breakpoint: what changed, what it cost and where.
//
// A list of places on the left, by script. On the right the captures of the
// chosen place as a table with one row per iteration, or its measured iterations
// as bars with a flame graph under them.
//
// Nothing here is measured or kept: the records live in each run's `Debugger`,
// and `script/BreakHistory.hpp` and `studio/BreakpointView.hpp` do the reading.
// What the panel caches is keyed by the records' identities.

#include "EditorState.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/script/BreakHistory.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/ui/FlameBars.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Prompts.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <imgui.h>
#include <initializer_list>
#include <memory>
#include <string>
#include <studio/BreakpointView.hpp>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <studio/Widgets.hpp>
#include <utility>
#include <vector>

namespace studio {

	using engine::script::BreakAction;
	using engine::script::BreakHistory;
	using engine::script::Breakpoint;
	using engine::script::CostMetric;
	using engine::script::CostMetricInfo;
	using engine::script::DebugHit;
	using engine::script::DebugRun;
	using engine::script::FlameNode;
	using engine::script::FlameNodeKind;
	using engine::script::FlameSymbol;
	using engine::script::FlameTree;
	using engine::script::HistoryCell;
	using engine::script::ProfiledIteration;
	using engine::script::ProfileRow;
	using engine::script::ValueChange;
	using engine::script::ValueChangeKind;

	// --- the host ------------------------------------------------------------------

	engine::script::Debugger &Editor::BreakpointRuns::List() {
		return Owner.Breakpoints;
	}

	std::vector<DebugRun> Editor::BreakpointRuns::Runs() const {
		std::vector<DebugRun> runs;
		const auto add = [&](WorldId world, engine::script::Runtime *runtime) {
			if (runtime == nullptr) return;
			runs.push_back(
				{std::string(Label(Owner.Universe->NameOf(world))),
				 runtime->Identity(),
				 false,
				 &runtime->Debug()}
			);
		};
		for (const WorldRun &run : Owner.Runs) {
			add(run.World, run.Runtime.get());
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link != nullptr && link->IsRunning())
					add(link->ReplicaWorld(), link->ReplicaRuntime().get());
			}
		}
		for (DebugRun &run : Ended.Runs())
			runs.push_back(std::move(run));
		return runs;
	}

	engine::script::BreakpointHost &Editor::BreakpointsHost() const {
		if (State->BreakRuns == nullptr)
			State->BreakRuns = std::make_unique<BreakpointRuns>(*const_cast<Editor *>(this));
		return *State->BreakRuns;
	}

	void Editor::KeepHistory(WorldId world, engine::script::Runtime *runtime) {
		if (runtime == nullptr) return;
		(void)BreakpointsHost();
		State->BreakRuns->Ended.Keep(
			std::string(Label(Universe->NameOf(world))), runtime->Identity(), runtime->TakeDebugger()
		);
	}

	void Editor::RevealSource(const std::string &source, int line) {
		std::vector<WorldId> worlds = Universe->Worlds();
		// The scene in front first, then any other that holds the script.
		std::ranges::stable_partition(worlds, [this](WorldId world) { return world == Active; });
		for (const WorldId world : worlds) {
			Entity found = engine::ecs::NULL_ENTITY;
			Universe->Enter(world, [&](engine::ecs::Store &store) {
				store.Each<const engine::script::LuaSourceContainer>([&](Entity instance, const auto &) {
					if (found == engine::ecs::NULL_ENTITY &&
						engine::script::ActiveSourceOf(store, instance).Text() == source) {
						found = instance;
					}
				});
			});
			if (found == engine::ecs::NULL_ENTITY) continue;
			OpenScriptTab(world, found, line);
			return;
		}
		Say("no open world holds " + source, engine::core::LogLevel::Warning);
	}

	namespace {
		// Turns to another place. What was picked in the last one is not in it.
		void ChoosePlace(BreakpointHistoryView &view, const std::string &source, int line, int endLine) {
			view.Source = source;
			view.Line = line;
			view.EndLine = endLine;
			view.Iteration = 0;
			view.Picked = 0;
			view.Compared = 0;
		}
	}

	void Editor::ShowHistoryOf(const std::string &source, int line, int endLine) {
		BreakpointHistoryView &view = State->BreakHistory;
		ShowBreakpointHistory = true;
		view.Focus = true;
		view.Filter = source;
		if (line != 0) ChoosePlace(view, source, line, endLine);
	}

	void Editor::DrawGutterMenu(const std::string &source, int line) {
		engine::script::BreakpointHost &host = BreakpointsHost();
		const Breakpoint *held = Breakpoints.Find(source, line);
		Breakpoint point = held != nullptr ? *held : Breakpoint{};
		point.Source = source;
		point.Line = line;
		if (held == nullptr) point.Action = BreakAction::None;

		const auto toggle = [&](const char *label, BreakAction bit) {
			const bool on = Has(point.Action, bit);
			if (!ImGui::MenuItem(label, nullptr, on)) return;
			const auto bits =
				static_cast<uint8_t>(static_cast<uint8_t>(point.Action) ^ static_cast<uint8_t>(bit));
			point.Action = static_cast<BreakAction>(bits);
			if (point.Action == BreakAction::None)
				host.Remove(source, line);
			else
				host.Add(point);
		};
		toggle("Capture", BreakAction::Capture);
		toggle("Profile", BreakAction::Profile);
		toggle("Stop", BreakAction::Stop);
		ImGui::Separator();
		if (ImGui::MenuItem("Start a span here")) {
			SpanSource = source;
			SpanLine = line;
		}
		const bool spans = SpanLine != 0 && SpanSource == source && SpanLine != line;
		const std::string end =
			spans ? "End the span from line " + std::to_string(SpanLine) : "End a span here";
		if (ImGui::MenuItem(end.c_str(), nullptr, false, spans)) {
			Breakpoint span;
			span.Source = source;
			span.Line = SpanLine;
			span.EndLine = line;
			span.Action = BreakAction::Profile;
			host.Add(span);
			SpanLine = 0;
		}
		for (const Breakpoint &span : Breakpoints.Breakpoints()) {
			if (!span.IsSpan() || span.Source != source || (span.Line != line && span.EndLine != line))
				continue;
			const std::string label =
				"Remove the span " + std::to_string(span.Line) + "-" + std::to_string(span.EndLine);
			if (!ImGui::MenuItem(label.c_str())) continue;
			host.Remove(source, span.Line, span.EndLine);
			break;
		}
		ImGui::Separator();
		if (ImGui::MenuItem("History of this line", nullptr, false, held != nullptr))
			ShowHistoryOf(source, line);
		if (ImGui::MenuItem("History of this script")) ShowHistoryOf(source);
	}

	// --- the panel -----------------------------------------------------------------

	namespace {
		std::string Cost(double value, CostMetric metric) {
			return engine::script::FormatCost(value, engine::script::DescribeMetric(metric).Unit);
		}

		// For what matters less than the text beside it. It reads on a chosen row
		// too, where the muted colour does not.
		unsigned int QuietColour() {
			return ImGui::GetColorU32(ImGuiCol_Text, 0.65f);
		}

		std::string PlaceText(const Breakpoint &point) {
			std::string text = std::to_string(point.Line);
			if (point.IsSpan()) text += "-" + std::to_string(point.EndLine);
			return text;
		}

		// Counts with what they count. The first is always there, and another only
		// when there is one.
		std::string CountText(std::initializer_list<std::pair<uint64_t, const char *>> counts) {
			std::string text;
			for (const auto &[count, name] : counts) {
				if (count == 0 && !text.empty()) continue;
				if (!text.empty()) text += ", ";
				text += std::to_string(count) + " " + name;
			}
			return text;
		}

		// The places by script, with what each cost. A click shows its history.
		void DrawPlaces(BreakpointHistoryView &view, const DebugRun &run) {
			for (const BreakpointGroup &group : GroupBreakpoints(run.Debug->Breakpoints(), view.Filter)) {
				const std::string source(group.Source);
				if (!ImGui::TreeNodeEx(
						source.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth
					)) {
					continue;
				}
				for (const Breakpoint *point : group.Points) {
					const BreakHistory *history = run.Debug->HistoryOf(point->Id);
					const std::string label =
						"line " + PlaceText(*point) + "###point" + std::to_string(point->Id);
					const bool chosen = point->At(view.Source, view.Line, view.EndLine);
					if (ImGui::Selectable(label.c_str(), chosen))
						ChoosePlace(view, source, point->Line, point->EndLine);
					const auto beside = [](float at, const std::string &text) {
						ImGui::SameLine(engine::ui::Scaled(at));
						ImGui::PushStyleColor(ImGuiCol_Text, QuietColour());
						ImGui::TextUnformatted(text.c_str());
						ImGui::PopStyleColor();
					};
					beside(96.0f, std::to_string(point->Hits) + (point->Hits == 1 ? " hit" : " hits"));
					if (history != nullptr && history->Totals.Iterations > 0) {
						const engine::script::ProfileTotals &totals = history->Totals;
						beside(160.0f, Cost(totals.Of(CostMetric::Compute).Total, CostMetric::Compute));
						beside(228.0f, Cost(totals.Of(CostMetric::Allocated).Total, CostMetric::Allocated));
					}
				}
				ImGui::TreePop();
			}
		}

		// Brings the cached table and its plots up to date.
		void RefreshTable(BreakpointHistoryView &view, const BreakHistory &history) {
			const uint64_t first = history.Captures.empty() ? 0 : history.Captures.front().CaptureId;
			const uint64_t last = history.Captures.empty() ? 0 : history.Captures.back().CaptureId;
			if (view.TableFirst == first && view.TableLast == last) return;
			view.TableFirst = first;
			view.TableLast = last;
			view.Table = engine::script::TabulateHistory(history);
			view.Series.clear();
			view.Widths.clear();
			for (size_t column = 0; column < view.Table.Columns.size(); column++) {
				// The newest rows are the ones in view.
				constexpr size_t MEASURED_ROWS = 16;
				const engine::script::HistoryColumn &named = view.Table.Columns[column];
				float width = ImGui::CalcTextSize(("^" + named.Name).c_str()).x;
				const size_t rows = view.Table.Rows.size();
				for (size_t row = rows - std::min(rows, MEASURED_ROWS); row < rows; row++) {
					const HistoryCell &cell = view.Table.At(row, column);
					if (cell.Value != nullptr)
						width = std::max(width, ImGui::CalcTextSize(ShortValue(*cell.Value).c_str()).x);
				}
				const float least = engine::ui::Scaled(named.Numeric ? 84.0f : 48.0f);
				view.Widths.push_back(std::clamp(width, least, engine::ui::Scaled(150.0f)));

				std::vector<float> &line = view.Series.emplace_back();
				if (!named.Numeric) continue;
				for (const double value : engine::script::SeriesOf(view.Table, column))
					line.push_back(static_cast<float>(value));
			}
		}

		// Numbers over the iterations, oldest on the left. A gap is an iteration
		// without one.
		void DrawSparkline(const std::vector<float> &values, float height) {
			const float width = ImGui::GetContentRegionAvail().x;
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			ImGui::Dummy(ImVec2(width, height));
			float low = INFINITY;
			float high = -INFINITY;
			for (const float value : values) {
				if (!std::isfinite(value)) continue;
				low = std::min(low, value);
				high = std::max(high, value);
			}
			if (!(low <= high) || values.size() < 2) return;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%g to %g", static_cast<double>(low), static_cast<double>(high));
			const float step = width / static_cast<float>(values.size() - 1);
			const float range = high > low ? high - low : 1.0f;
			ImDrawList *draw = ImGui::GetWindowDrawList();
			for (size_t index = 1; index < values.size(); index++) {
				if (!std::isfinite(values[index - 1]) || !std::isfinite(values[index])) continue;
				const auto at = [&](size_t point) {
					return ImVec2(
						origin.x + step * static_cast<float>(point),
						origin.y + (height - 2.0f) * (1.0f - (values[point] - low) / range) + 1.0f
					);
				};
				draw->AddLine(at(index - 1), at(index), engine::ui::AccentColour());
			}
		}

		// The whole of a value the last item may have cut short.
		void ValueTooltip(const std::string &text) {
			if (text.size() <= 12 || !ImGui::IsItemHovered() || !ImGui::BeginTooltip()) return;
			ImGui::PushTextWrapPos(engine::ui::Scaled(480.0f));
			ImGui::TextUnformatted(text.c_str());
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
		}

		const DebugHit *FindHit(const BreakHistory &history, uint64_t id) {
			const auto found = std::ranges::find(history.Captures, id, &DebugHit::CaptureId);
			return found == history.Captures.end() || id == 0 ? nullptr : &*found;
		}

		void DrawComparison(const DebugHit &before, const DebugHit &after) {
			ImGui::TextDisabled(
				"hit %llu against hit %llu",
				static_cast<unsigned long long>(before.HitIndex),
				static_cast<unsigned long long>(after.HitIndex)
			);
			if (!ImGui::BeginTable(
					"##diff", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable
				)) {
				return;
			}
			ImGui::TableSetupColumn("frame", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(40.0f));
			ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(160.0f));
			ImGui::TableSetupColumn("before", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("after", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();
			for (const ValueChange &change : engine::script::CompareHits(before, after)) {
				const bool same = change.Kind == ValueChangeKind::Same;
				ImGui::PushStyleColor(ImGuiCol_Text, same ? QuietColour() : engine::ui::BrightColour());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::Text("%zu", change.Frame);
				ImGui::TableNextColumn();
				ImGui::Text("%s%s", change.Upvalue ? "^" : "", change.Path.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(change.Before.c_str());
				ValueTooltip(change.Before);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(change.After.c_str());
				ValueTooltip(change.After);
				ImGui::PopStyleColor();
			}
			ImGui::EndTable();
		}

		// The captures, newest first. A click picks one and a click with Ctrl
		// picks the one to compare it with. A value that changed is bright, and
		// one that is as it was is quiet.
		void DrawHistoryTable(BreakpointHistoryView &view, float height) {
			const engine::script::HistoryTable &table = view.Table;
			constexpr int FIXED = 4;
			const int columns = FIXED + static_cast<int>(table.Columns.size());
			if (!ImGui::BeginTable(
					"##iterations",
					columns,
					ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
						ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable | ImGuiTableFlags_Reorderable |
						ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit,
					ImVec2(0.0f, height)
				)) {
				return;
			}
			// Wide enough for a run of hours, since a column keeps its first width.
			const auto counted = [](const char *name, const char *widest, ImGuiTableColumnFlags flags) {
				ImGui::TableSetupColumn(
					name, ImGuiTableColumnFlags_WidthFixed | flags, ImGui::CalcTextSize(widest).x
				);
			};
			counted("hit", "= 00000", ImGuiTableColumnFlags_NoHide);
			counted("tick", "000000", ImGuiTableColumnFlags_None);
			counted("time", "0000.000", ImGuiTableColumnFlags_None);
			counted("thread", "0000", ImGuiTableColumnFlags_DefaultHide);
			for (size_t at = 0; at < table.Columns.size(); at++) {
				const engine::script::HistoryColumn &column = table.Columns[at];
				ImGui::TableSetupColumn(
					(column.Upvalue ? "^" + column.Name : column.Name).c_str(),
					ImGuiTableColumnFlags_WidthFixed,
					view.Widths[at]
				);
			}
			const bool plots = std::ranges::any_of(table.Columns, &engine::script::HistoryColumn::Numeric);
			ImGui::TableSetupScrollFreeze(1, plots ? 2 : 1);
			ImGui::TableHeadersRow();
			if (plots) {
				ImGui::TableNextRow();
				for (size_t column = 0; column < table.Columns.size(); column++) {
					if (!ImGui::TableSetColumnIndex(FIXED + static_cast<int>(column))) continue;
					if (table.Columns[column].Numeric)
						DrawSparkline(view.Series[column], engine::ui::Scaled(20.0f));
				}
			}

			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(table.Rows.size()));
			while (clipper.Step()) {
				for (int at = clipper.DisplayStart; at < clipper.DisplayEnd; at++) {
					const size_t row = table.Rows.size() - 1 - static_cast<size_t>(at);
					const DebugHit &hit = *table.Rows[row];
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					char label[64];
					std::snprintf(
						label,
						sizeof(label),
						"%s%llu###row%llu",
						view.Compared == hit.CaptureId ? "= " : "",
						static_cast<unsigned long long>(hit.HitIndex),
						static_cast<unsigned long long>(hit.CaptureId)
					);
					const bool chosen = view.Picked == hit.CaptureId || view.Compared == hit.CaptureId;
					if (ImGui::Selectable(label, chosen, ImGuiSelectableFlags_SpanAllColumns)) {
						if (ImGui::GetIO().KeyCtrl) {
							view.Compared = view.Compared == hit.CaptureId ? 0 : hit.CaptureId;
						} else {
							view.Picked = hit.CaptureId;
							view.Compared = 0;
						}
					}
					ImGui::TableNextColumn();
					ImGui::Text("%llu", static_cast<unsigned long long>(hit.Tick));
					ImGui::TableNextColumn();
					ImGui::Text("%.3f", hit.Seconds);
					ImGui::TableNextColumn();
					ImGui::Text("%u", hit.Thread);
					for (size_t column = 0; column < table.Columns.size(); column++) {
						if (!ImGui::TableNextColumn()) continue;
						const HistoryCell &cell = table.At(row, column);
						ImGui::PushStyleColor(
							ImGuiCol_Text, cell.Changed ? engine::ui::BrightColour() : QuietColour()
						);
						ImGui::TextUnformatted(cell.Value == nullptr ? "-" : ShortValue(*cell.Value).c_str());
						ImGui::PopStyleColor();
						if (cell.Value != nullptr) ValueTooltip(cell.Value->Value);
					}
				}
			}
			ImGui::EndTable();
		}

		// One metric of the kept iterations as bars. The chosen one is bright.
		void DrawCostBars(
			BreakpointHistoryView &view, const BreakHistory &history, CostMetric metric, float height
		) {
			const CostMetricInfo &info = engine::script::DescribeMetric(metric);
			double most = 0.0;
			for (const ProfiledIteration &iteration : history.Profiles)
				most = std::max(most, CostOf(iteration.Cost, metric));
			ImGui::BeginGroup();
			ImGui::TextUnformatted(std::string(info.Label).c_str());
			ImGui::TextDisabled("max %s", Cost(most, metric).c_str());
			ImGui::EndGroup();
			ImGui::SameLine(engine::ui::Scaled(100.0f));
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
			ImGui::PushID(static_cast<int>(metric));
			ImGui::InvisibleButton("##bars", ImVec2(width, height));
			ImGui::PopID();
			const size_t count = history.Profiles.size();
			if (count == 0) return;

			ImDrawList *draw = ImGui::GetWindowDrawList();
			const float step = width / static_cast<float>(count);
			for (size_t index = 0; index < count; index++) {
				const ProfiledIteration &iteration = history.Profiles[index];
				const double value = CostOf(iteration.Cost, metric);
				const bool chosen = iteration.Index == view.Iteration;
				const float left = origin.x + step * static_cast<float>(index);
				const float right = left + std::max(step - (step > 3.0f ? 1.0f : 0.0f), 1.0f);
				const float tall = most > 0.0 ? static_cast<float>(value / most) * height : 0.0f;
				if (chosen)
					draw->AddRectFilled(
						ImVec2(left, origin.y),
						ImVec2(right, origin.y + height),
						ImGui::GetColorU32(ImGuiCol_HeaderActive, 0.5f)
					);
				if (tall <= 0.0f) continue;
				draw->AddRectFilled(
					ImVec2(left, origin.y + height - std::max(tall, 1.0f)),
					ImVec2(right, origin.y + height),
					chosen ? engine::ui::BrightColour() : engine::ui::AccentColour()
				);
			}
			if (!ImGui::IsItemHovered()) return;
			const float at = (ImGui::GetIO().MousePos.x - origin.x) / step;
			const size_t under = std::min(static_cast<size_t>(std::max(at, 0.0f)), count - 1);
			const ProfiledIteration &iteration = history.Profiles[under];
			ImGui::SetTooltip(
				"iteration %llu, hit %llu, %s\n%s %s",
				static_cast<unsigned long long>(iteration.Index),
				static_cast<unsigned long long>(iteration.HitIndex),
				std::string(IterationEndName(iteration.End)).c_str(),
				std::string(info.Label).c_str(),
				Cost(CostOf(iteration.Cost, metric), metric).c_str()
			);
			if (ImGui::IsItemClicked())
				view.Iteration = view.Iteration == iteration.Index ? 0 : iteration.Index;
		}

		// Every metric with its totals. The hint says what a number leaves out.
		void DrawCostTable(const BreakHistory &history, const ProfiledIteration *chosen) {
			static constexpr std::array<const char *, static_cast<size_t>(CostMetric::Count)> HINTS{
				"Time the VM ran for this iteration, without the profiler's hooks. Getting into and out "
				"of a hook stays in: some 15 ns for each call, return, loop turn and allocation, and "
				"some 100 ns for each iteration, in an optimised build.",
				"Clock time from start to end, with waiting and the profiler in it.",
				"Time the profiler's own hooks and the captures took. Not part of compute.",
				"Collector steps the allocations paid for. Part of compute.",
				"Calls, returns and loop turns. The same on every machine.",
				"Bytes the script allocated. The profiler and the captures are left out.",
				"Objects the script made.",
				"Bytes the collector freed meanwhile, often garbage of an earlier iteration.",
				"Objects the collector freed meanwhile.",
				"Allocated less released.",
				"Bytes the VM held as the iteration ended.",
				"The engine's own heap on this thread. The profiler's hooks are left out.",
				"Blocks of the engine's own heap.",
				"Bytes given back to the engine's own heap.",
				"Blocks given back to the engine's own heap.",
			};
			const int columns = chosen != nullptr ? 7 : 6;
			if (!ImGui::BeginTable(
					"##totals", columns, ImGuiTableFlags_RowBg | ImGuiTableFlags_NoHostExtendX
				)) {
				return;
			}
			static constexpr std::array<const char *, 7> TITLES{
				"cost", "total", "mean", "min", "max", "p95", "chosen"
			};
			for (int column = 0; column < columns; column++)
				ImGui::TableSetupColumn(
					TITLES[static_cast<size_t>(column)],
					ImGuiTableColumnFlags_WidthFixed,
					engine::ui::Scaled(column == 0 ? 120.0f : 80.0f)
				);
			ImGui::TableHeadersRow();
			for (const ProfileRow &row : engine::script::SummariseProfile(history)) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(std::string(engine::script::DescribeMetric(row.Metric).Label).c_str());
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", HINTS[static_cast<size_t>(row.Metric)]);
				if (!row.Measured) {
					ImGui::TableNextColumn();
					ImGui::TextDisabled("n/a");
					if (ImGui::IsItemHovered()) ImGui::SetTooltip("This build has no engine heap profiler.");
					continue;
				}
				// The heap's size does not add up over iterations.
				const bool sums = row.Metric != CostMetric::Live;
				ImGui::TableNextColumn();
				if (sums)
					ImGui::TextUnformatted(Cost(row.Total, row.Metric).c_str());
				else
					ImGui::TextDisabled("-");
				for (const double value : {row.Mean, row.Minimum, row.Maximum, row.Percentile95}) {
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(Cost(value, row.Metric).c_str());
				}
				if (chosen == nullptr) continue;
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(Cost(CostOf(chosen->Cost, row.Metric), row.Metric).c_str());
			}
			ImGui::EndTable();
		}

		unsigned int FlameColour(FlameNodeKind kind) {
			switch (kind) {
			case FlameNodeKind::Binding:
				return IM_COL32(120, 150, 170, 255);
			case FlameNodeKind::Span:
				return IM_COL32(200, 170, 90, 255);
			case FlameNodeKind::Function:
				break;
			}
			return engine::ui::AccentColour();
		}
	}

	void Editor::DrawBreakpointHistory() {
		if (!ShowBreakpointHistory) return;
		BreakpointHistoryView &view = State->BreakHistory;
		if (std::exchange(view.Focus, false)) ImGui::SetNextWindowFocus();
		if (!BeginPanel("Breakpoint History", &ShowBreakpointHistory)) {
			ImGui::End();
			return;
		}

		const std::vector<DebugRun> runs = BreakpointsHost().Runs();
		if (runs.empty()) {
			ImGui::TextDisabled(
				Breakpoints.Breakpoints().empty() ? "set a breakpoint in a script, then press Play or Run"
												  : "nothing has run yet - press Play or Run"
			);
			ImGui::End();
			return;
		}
		auto chosen = std::ranges::find(runs, view.Run, &DebugRun::Identity);
		if (chosen == runs.end()) {
			chosen = runs.begin();
			view.Run = chosen->Identity;
		}
		const DebugRun &run = *chosen;

		const auto title = [](const DebugRun &shown) {
			return shown.World + (shown.Ended ? " (ended)" : "");
		};
		ImGui::SetNextItemWidth(engine::ui::Scaled(180.0f));
		if (ImGui::BeginCombo("##run", title(run).c_str())) {
			for (const DebugRun &shown : runs) {
				const std::string label = title(shown) + "###run" + std::to_string(shown.Identity);
				if (ImGui::Selectable(label.c_str(), shown.Identity == run.Identity))
					view.Run = shown.Identity;
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(180.0f));
		TextField("##script", view.Filter, "filter scripts");
		ImGui::SameLine();
		if (ImGui::Button("Clear")) run.Debug->ClearHits();
		ImGui::SameLine();
		ImGui::TextDisabled(
			"%s of %s held",
			engine::script::FormatCost(
				static_cast<double>(run.Debug->HistoryBytes()), engine::script::CostUnit::Bytes
			)
				.c_str(),
			engine::script::FormatCost(
				static_cast<double>(engine::script::Debugger::MAXIMUM_BYTES), engine::script::CostUnit::Bytes
			)
				.c_str()
		);
		ImGui::Separator();

		ImGui::BeginChild("##places", ImVec2(engine::ui::Scaled(296.0f), 0.0f), ImGuiChildFlags_ResizeX);
		DrawPlaces(view, run);
		ImGui::EndChild();
		ImGui::SameLine();
		ImGui::BeginChild("##detail");

		const Breakpoint *point = run.Debug->Find(view.Source, view.Line, view.EndLine);
		if (point == nullptr) {
			ImGui::TextDisabled("pick a breakpoint");
			ImGui::EndChild();
			ImGui::End();
			return;
		}
		if (ImGui::SmallButton((point->Source + ":" + PlaceText(*point)).c_str()))
			RevealSource(point->Source, point->Line);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open the line");

		const BreakHistory *history = run.Debug->HistoryOf(point->Id);
		if (history == nullptr) {
			ImGui::SameLine();
			ImGui::TextDisabled(
				point->Hits > 0		 ? "reached, and nothing kept"
				: point->Places == 0 ? "not in any loaded script, or the line holds no code"
									 : "not reached yet"
			);
			ImGui::EndChild();
			ImGui::End();
			return;
		}

		// What leaves the panel, as text or as a file.
		const auto offer =
			[&](const char *label, const char *name, const std::function<std::string()> &text) {
				ImGui::PushID(label);
				ImGui::SameLine();
				if (ImGui::SmallButton(label)) ImGui::OpenPopup("##export");
				if (ImGui::BeginPopup("##export")) {
					if (ImGui::MenuItem("Copy")) ImGui::SetClipboardText(text().c_str());
					if (ImGui::MenuItem("Save as...")) {
						view.SaveText = text();
						view.SavePath = name;
						view.AskSave = true;
					}
					ImGui::EndPopup();
				}
				ImGui::PopID();
			};

		if (ImGui::BeginTabBar("##views")) {
			if (ImGui::BeginTabItem("History")) {
				ImGui::TextDisabled(
					"%s",
					CountText({
								  {history->Captures.size(), "kept"},
								  {history->CapturesDropped, "dropped"},
								  {history->CapturesSkipped, "not captured"},
							  })
						.c_str()
				);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(
						"The oldest are dropped first. One beat captures at most %llu hits of one line.\n"
						"Click a row to see it, and Ctrl-click another to compare the two.",
						static_cast<unsigned long long>(engine::script::Debugger::MAXIMUM_CAPTURES_PER_BEAT)
					);
				offer("text", "history.txt", [&] { return ExportHistoryText(*point, *history); });
				offer("csv", "history.csv", [&] { return ExportHistoryCsv(*history); });
				if (history->Captures.empty()) {
					ImGui::TextDisabled("this breakpoint only measures");
				} else {
					RefreshTable(view, *history);
					const DebugHit *picked = FindHit(*history, view.Picked);
					const DebugHit *compared = FindHit(*history, view.Compared);
					const float room = ImGui::GetContentRegionAvail().y;
					ImGui::PushID(reinterpret_cast<const void *>(static_cast<uintptr_t>(point->Id)));
					DrawHistoryTable(view, picked != nullptr ? room * 0.55f : 0.0f);
					if (picked != nullptr && compared != nullptr) {
						const bool ordered = picked->HitIndex < compared->HitIndex;
						DrawComparison(ordered ? *picked : *compared, ordered ? *compared : *picked);
					} else if (picked != nullptr) {
						DrawCapture(*picked);
					}
					ImGui::PopID();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Profile")) {
				const engine::script::ProfileTotals &totals = history->Totals;
				if (totals.Iterations == 0) {
					ImGui::TextDisabled("nothing measured - switch this breakpoint to profile");
				} else {
					ImGui::TextDisabled(
						"%s",
						CountText({
									  {totals.Iterations, "iterations"},
									  {history->Profiles.size(), "kept"},
									  {totals.Nested, "nested"},
									  {totals.Refused, "refused"},
								  })
							.c_str()
					);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip(
							"Totals count every iteration since the last clear, but for nested ones:\n"
							"a recursive call runs inside its caller's iteration.\n"
							"p95 is over the kept ones."
						);
					offer("csv", "profile.csv", [&] { return ExportProfileCsv(*history); });
					ImGui::SameLine();
					if (ImGui::SmallButton("Worst") && history->Worst) view.Iteration = history->Worst->Index;
					ImGui::SameLine();
					if (ImGui::SmallButton("All")) view.Iteration = 0;

					const ProfiledIteration *iteration = nullptr;
					for (const ProfiledIteration &kept : history->Profiles) {
						if (kept.Index == view.Iteration) iteration = &kept;
					}
					if (iteration == nullptr && history->Worst && history->Worst->Index == view.Iteration)
						iteration = &*history->Worst;

					const float bars = engine::ui::Scaled(36.0f);
					for (const CostMetric metric :
						 {CostMetric::Compute, CostMetric::Allocated, CostMetric::Released})
						DrawCostBars(view, *history, metric, bars);

					const FlameTree &tree = iteration != nullptr ? iteration->Flame : history->Merged;
					ImGui::AlignTextToFramePadding();
					if (iteration != nullptr)
						ImGui::Text(
							"iteration %llu, hit %llu, %s",
							static_cast<unsigned long long>(iteration->Index),
							static_cast<unsigned long long>(iteration->HitIndex),
							std::string(IterationEndName(iteration->End)).c_str()
						);
					else
						ImGui::TextUnformatted("all iterations");
					ImGui::SameLine();
					if (ImGui::RadioButton("time", view.Value == FlameValue::Time))
						view.Value = FlameValue::Time;
					ImGui::SameLine();
					if (ImGui::RadioButton("allocated", view.Value == FlameValue::Allocated))
						view.Value = FlameValue::Allocated;
					if (tree.Dropped > 0) {
						ImGui::SameLine();
						ImGui::TextDisabled(
							"%llu calls past the tree's size are in their caller",
							static_cast<unsigned long long>(tree.Dropped)
						);
					}

					const std::vector<FlameBar> laid = LayoutFlame(tree, view.Value);
					if (laid.empty()) {
						ImGui::TextDisabled(
							view.Value == FlameValue::Time ? "no time was measured" : "nothing was allocated"
						);
					} else {
						const engine::script::FlameSymbols &symbols = run.Debug->Symbols();
						const auto symbolOf = [&](uint32_t node) -> const FlameSymbol & {
							return symbols.At(tree.Nodes[node].Symbol);
						};
						const FlameBar *bar = engine::ui::DrawFlameBars(
							laid,
							[&](uint32_t node) { return std::string_view(symbolOf(node).Function); },
							[&](uint32_t node) { return FlameColour(symbolOf(node).Kind); }
						);
						if (bar != nullptr) {
							const FlameSymbol &symbol = symbolOf(bar->Node);
							const FlameNode &node = tree.Nodes[bar->Node];
							const bool time = view.Value == FlameValue::Time;
							const CostMetric metric = time ? CostMetric::Compute : CostMetric::Allocated;
							const uint64_t self = time ? node.SelfNanoseconds : node.SelfAllocatedBytes;
							const uint64_t whole =
								(time ? tree.InclusiveNanoseconds() : tree.InclusiveBytes())[bar->Node];
							ImGui::SetTooltip(
								"%s\n%s%s%s\n%s, %s of its own\n%u calls, %llu objects made",
								symbol.Function.c_str(),
								symbol.Source.c_str(),
								symbol.Line > 0 ? ":" : "",
								symbol.Line > 0 ? std::to_string(symbol.Line).c_str() : "",
								Cost(static_cast<double>(whole), metric).c_str(),
								Cost(static_cast<double>(self), metric).c_str(),
								node.Calls,
								static_cast<unsigned long long>(node.SelfAllocations)
							);
							if (!symbol.Source.empty() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
								RevealSource(symbol.Source, std::max(symbol.Line, 1));
						}
					}
					DrawCostTable(*history, iteration);
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		ImGui::EndChild();

		if (std::exchange(view.AskSave, false)) ImGui::OpenPopup("Save Breakpoint History");
		if (engine::ui::FilePrompt(
				"Save Breakpoint History", view.SavePath, "Save", {".txt", ".csv"}, false
			)) {
			std::ofstream file(view.SavePath, std::ios::binary);
			file << view.SaveText;
			file.close();
			if (file)
				Say("saved " + view.SavePath);
			else
				Say("could not write " + view.SavePath, engine::core::LogLevel::Error);
			view.SaveText.clear();
		} else if (!view.SaveText.empty() && !ImGui::IsPopupOpen("Save Breakpoint History")) {
			view.SaveText.clear();
		}
		ImGui::End();
	}
}
