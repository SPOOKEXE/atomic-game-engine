// Breakpoints, and what they caught.
//
// **This is a capture debugger and the panel says so.** `script/Debugger.hpp`
// carries the argument: a paused world is not a replayable one, and the editor's
// frame loop is the thread the VM runs on - so holding a script inside a line
// would freeze the window that was going to show you the answer. What this does
// instead is record the stack and every local at the moment the line ran.
//
// Written on the panel rather than only in a header, because somebody who
// expected a step debugger and got this one needs to be told at the point of use
// rather than discovering it by pressing a button that is not there.

#include <engine/script/BreakpointHost.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <cstdio>
#include <imgui.h>
#include <string>
#include <studio/Editor.hpp>
#include <studio/Widgets.hpp>

namespace studio {

	using engine::script::BreakAction;
	using engine::script::Breakpoint;
	using engine::script::DebugFrame;
	using engine::script::DebugHit;
	using engine::script::DebugLocal;
	using engine::script::DebugRun;

	namespace {
		// The most captures of one run these panels list. The Breakpoint History
		// panel shows the rest.
		constexpr size_t MAXIMUM_LISTED_HITS = 256;

		const DebugHit *FindCapture(const std::vector<const DebugHit *> &hits, uint64_t id) {
			if (id == 0) return nullptr;
			const auto found = std::find_if(hits.begin(), hits.end(), [id](const DebugHit *hit) {
				return hit->CaptureId == id;
			});
			return found == hits.end() ? nullptr : *found;
		}

		// Where a breakpoint is: the script, and its line or lines.
		std::string DescribePlace(const Breakpoint &point) {
			std::string text = point.Source + ":" + std::to_string(point.Line);
			if (point.IsSpan()) text += "-" + std::to_string(point.EndLine);
			return text;
		}

		// What a breakpoint does, in a few words.
		std::string DescribeAction(const Breakpoint &point) {
			std::string text;
			const auto add = [&](const char *word) {
				if (!text.empty()) text += " + ";
				text += word;
			};
			if (Has(point.Action, BreakAction::Stop))
				add("stop");
			else if (point.Action != BreakAction::Profile)
				add("capture");
			if (Has(point.Action, BreakAction::Profile)) add("profile");
			if (point.Filter.Skip > 0) text += ", after " + std::to_string(point.Filter.Skip);
			if (point.Filter.Every > 1) text += ", every " + std::to_string(point.Filter.Every);
			if (point.Filter.Limit > 0) text += ", at most " + std::to_string(point.Filter.Limit);
			return text;
		}
	}

	void studio::Editor::DrawDebugger() {
		if (!ShowDebugger) {
			return;
		}

		if (!BeginPanel("Debugger", &ShowDebugger)) {
			ImGui::End();
			return;
		}

		// --- adding one --------------------------------------------------------

		ImGui::SetNextItemWidth(180.0f * Settings.Scale);
		TextField("##break-source", BreakSource, "script path - enemy.luau");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(70.0f * Settings.Scale);
		ImGui::InputInt("line###break-line", &BreakLine, 0, 0);
		ImGui::SameLine();

		ImGui::SetNextItemWidth(70.0f * Settings.Scale);
		ImGui::InputInt("end line###break-end", &BreakEndLine, 0, 0);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("End line of a measured span. Zero for a breakpoint on one line.");
		ImGui::SameLine();

		const bool valid =
			!BreakSource.empty() && BreakLine > 0 && BreakEndLine >= 0 && BreakEndLine != BreakLine;
		ImGui::BeginDisabled(!valid);
		if (ImGui::Button("Add")) {
			// **The same refusal the gutter gives, from the same function.** A
			// panel that accepted what a gutter click refused would be two
			// answers to one question.
			const std::string_view refused = engine::script::BreakpointsRefused(BreakSource);

			if (!refused.empty()) {
				Say("cannot break in " + BreakSource + ": " + std::string(refused),
					engine::core::LogLevel::Warning);
			} else {
				Breakpoint point;
				point.Source = BreakSource;
				point.Line = BreakLine;
				point.EndLine = BreakEndLine;
				point.Action = BreakStops ? BreakAction::Stop : BreakAction::None;
				if (BreakProfiles || point.IsSpan()) point.Action = point.Action | BreakAction::Profile;
				// A breakpoint captures unless it is only there to measure.
				if (BreakCaptures) point.Action = point.Action | BreakAction::Capture;
				point.Filter.Skip = static_cast<uint64_t>(std::max(BreakSkip, 0));
				point.Filter.Every = static_cast<uint64_t>(std::max(BreakEvery, 1));
				point.Filter.Limit = static_cast<uint64_t>(std::max(BreakLimit, 0));
				if (!BreakpointsHost().Add(point))
					Say("there are too many breakpoints", engine::core::LogLevel::Warning);
			}
		}
		ImGui::EndDisabled();

		// **Said before the button is pressed as well as after.** Somebody who
		// has typed a `.ts` path should be told it cannot carry a breakpoint
		// while they are looking at the field, not once they have given up.
		if (const std::string_view refused = engine::script::BreakpointsRefused(BreakSource);
			!refused.empty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			ImGui::TextWrapped("%s", std::string(refused).c_str());
			ImGui::PopStyleColor();
		}

		ImGui::Checkbox("capture", &BreakCaptures);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Records the stack and every local, and lets the script carry on.");
		ImGui::SameLine();
		ImGui::Checkbox("profile", &BreakProfiles);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Measures what runs from one hit to the next, or to the end line.");
		ImGui::SameLine();
		ImGui::Checkbox("stop", &BreakStops);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ends that script's run with an ordinary error.");

		// Which hits to act on. Every hit is counted whatever these say.
		const auto number = [&](const char *label, int &value, const char *hint) {
			ImGui::SameLine();
			ImGui::SetNextItemWidth(56.0f * Settings.Scale);
			ImGui::InputInt(label, &value, 0, 0);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", hint);
		};
		number("after", BreakSkip, "Ignore this many hits first.");
		number("every", BreakEvery, "Then act on every Nth hit.");
		number("at most", BreakLimit, "Stop acting after this many. Zero for no limit.");

		// The thing somebody has to know before they trust this panel.
		ImGui::TextDisabled("captures the stack - it does not pause the world");
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"A held tick is work crossing a tick boundary, which is what makes\n"
				"a recording stop replaying - and the editor's frame loop is the\n"
				"thread the VM runs on, so a pause would freeze this window too."
			);
		}

		ImGui::Separator();

		DrawBreakpointList();
		ImGui::Separator();

		const std::vector<DebugRun> runs = BreakpointsHost().Runs();
		if (runs.empty()) {
			ImGui::TextDisabled("nothing is running - press Play or Run");
			ImGui::End();
			return;
		}

		// One run has the rest of the panel. More of them share it, and scroll.
		const auto listHeight = [&] {
			const float least = 180.0f * Settings.Scale;
			return runs.size() == 1 ? std::max(least, ImGui::GetContentRegionAvail().y) : least;
		};
		for (const DebugRun &run : runs) {
			engine::script::Debugger &debug = *run.Debug;
			const std::vector<const DebugHit *> hits = debug.Latest(MAXIMUM_LISTED_HITS);

			char header[256];
			std::snprintf(
				header,
				sizeof(header),
				"%s%s - %zu caught###run%llu",
				run.World.c_str(),
				run.Ended ? " (ended)" : "",
				hits.size(),
				static_cast<unsigned long long>(run.Identity)
			);

			if (!ImGui::CollapsingHeader(header, ImGuiTreeNodeFlags_DefaultOpen)) {
				continue;
			}

			ImGui::PushID(reinterpret_cast<const void *>(static_cast<uintptr_t>(run.Identity)));

			// --- what this world caught ------------------------------------------
			//
			// The breakpoints themselves are above and belong to the editor;
			// what is per-world is what actually fired here.

			if (SelectedRuntime == run.Identity && SelectedHit != 0 &&
				FindCapture(hits, SelectedHit) == nullptr) {
				SelectedRuntime = 0;
				SelectedHit = 0;
				SelectedFrame = 0;
			}
			if (hits.empty()) {
				ImGui::TextDisabled("nothing caught yet");
			} else {
				if (ImGui::SmallButton("Clear caught")) {
					debug.ClearHits();
					if (SelectedRuntime == run.Identity) {
						SelectedRuntime = 0;
						SelectedHit = 0;
						SelectedFrame = 0;
					}
					ImGui::PopID();
					continue;
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("History")) ShowBreakpointHistory = true;

				// **A list beside a detail view rather than a tree of trees.**
				// A capture has two axes - which hit, and which frame of it - and
				// two lists is what that is.
				const float side = 220.0f * Settings.Scale;
				const float height = listHeight();
				ImGui::BeginChild("##hits", ImVec2(side, height), true);

				// **Newest first.** The log keeps the most recent hits and drops
				// the oldest, so somebody watching a loop is reading the end of
				// it - and making them scroll there every time would be an
				// interface arguing with its own data.
				for (size_t index = hits.size(); index-- > 0;) {
					const DebugHit &hit = *hits[index];

					char label[224];
					std::snprintf(
						label,
						sizeof(label),
						"%.*s:%d  #%llu###hit%llu",
						120,
						hit.Source.c_str(),
						hit.Line,
						static_cast<unsigned long long>(hit.HitIndex),
						static_cast<unsigned long long>(hit.CaptureId)
					);

					const bool chosen = SelectedRuntime == run.Identity && SelectedHit == hit.CaptureId;
					if (ImGui::Selectable(label, chosen)) {
						SelectedRuntime = run.Identity;
						SelectedHit = hit.CaptureId;

						// **The innermost frame, which is where the breakpoint
						// was.** Keeping the previous frame index would point
						// somewhere arbitrary in a stack of a different depth.
						SelectedFrame = 0;
					}
				}
				ImGui::EndChild();

				ImGui::SameLine();
				ImGui::BeginChild("##frames", ImVec2(0.0f, height), true);
				const DebugHit *selected =
					SelectedRuntime == run.Identity ? FindCapture(hits, SelectedHit) : nullptr;
				if (selected == nullptr)
					ImGui::TextDisabled("pick a capture");
				else
					DrawCapture(*selected);
				ImGui::EndChild();
			}

			ImGui::PopID();
		}

		ImGui::End();
	}

	void studio::Editor::DrawCapture(const DebugHit &hit) {
		if (hit.Instance != engine::ecs::NULL_ENTITY) {
			// Which script was running, when the runtime knew - a path alone does
			// not say which of two instances sharing a module was the one that
			// got here.
			ImGui::TextDisabled(
				"script #%llu  thread %u  tick %llu",
				static_cast<unsigned long long>(hit.Instance.Id),
				hit.Thread,
				static_cast<unsigned long long>(hit.Tick)
			);
		}

		const auto stack = [&] {
			// Innermost first, which is the order a stack is read in and the order
			// the capture walked it.
			for (size_t at = 0; at < hit.Frames.size(); at++) {
				const DebugFrame &frame = hit.Frames[at];

				char row[224];
				std::snprintf(
					row,
					sizeof(row),
					"%zu  %s  %s:%d###frame%zu",
					at,
					frame.Function.empty() ? "(chunk)" : frame.Function.c_str(),
					frame.Source.c_str(),
					frame.Line,
					at
				);

				if (ImGui::Selectable(row, SelectedFrame == at, ImGuiSelectableFlags_AllowDoubleClick)) {
					SelectedFrame = at;
					if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
						RevealSource(frame.Source, frame.Line);
				}
			}
			if (hit.FramesDropped > 0) ImGui::TextDisabled("%u more frames", hit.FramesDropped);
		};
		// Beside the values where both fit, and a tab of its own in a narrow panel.
		const bool beside = ImGui::GetContentRegionAvail().x >= 560.0f * Settings.Scale;
		if (beside) {
			ImGui::BeginChild("##stack", ImVec2(280.0f * Settings.Scale, 0.0f), ImGuiChildFlags_ResizeX);
			stack();
			ImGui::EndChild();
			ImGui::SameLine();
			ImGui::BeginChild("##frame-values");
		}
		if (!ImGui::BeginTabBar("##capture")) {
			if (beside) ImGui::EndChild();
			return;
		}
		if (!beside && ImGui::BeginTabItem("Call Stack")) {
			stack();
			ImGui::EndTabItem();
		}

		const DebugFrame *frame = SelectedFrame < hit.Frames.size() ? &hit.Frames[SelectedFrame] : nullptr;

		// **Locals and upvalues are two tabs, not one list.** A local is a value
		// this frame made and an upvalue is one it captured from an enclosing
		// scope - so "why did this change when nothing here touched it" is a
		// question only the second answers, and merging them loses it.
		if (ImGui::BeginTabItem("Locals")) {
			DrawDebugValues(frame == nullptr ? nullptr : &frame->Locals, "no locals");
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Upvalues")) {
			DrawDebugValues(
				frame == nullptr ? nullptr : &frame->Upvalues,
				"nothing captured - a chunk's own frame closes over nothing in Luau"
			);
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
		if (beside) ImGui::EndChild();
	}

	void studio::Editor::DrawBreakpointList() {
		engine::script::BreakpointHost &host = BreakpointsHost();
		const Breakpoint *removed = nullptr;

		// The widest of each part, so that every row's parts start in one line.
		const float gap = 12.0f * Settings.Scale;
		float places = 0.0f;
		float actions = 0.0f;
		float hitsWidth = ImGui::CalcTextSize("0000 hits").x;
		const auto hitText = [&](const Breakpoint &point) {
			const uint64_t hits = host.HitsOf(point);
			return std::to_string(hits) + (hits == 1 ? " hit" : " hits");
		};
		for (const Breakpoint &point : host.List().Breakpoints()) {
			places = std::max(places, ImGui::CalcTextSize(DescribePlace(point).c_str()).x);
			actions = std::max(actions, ImGui::CalcTextSize(DescribeAction(point).c_str()).x);
			hitsWidth = std::max(hitsWidth, ImGui::CalcTextSize(hitText(point).c_str()).x);
		}

		for (const Breakpoint &point : host.List().Breakpoints()) {
			ImGui::PushID(reinterpret_cast<const void *>(static_cast<uintptr_t>(point.Id)));

			bool enabled = point.Enabled;
			if (ImGui::Checkbox("##on", &enabled))
				host.Enable(point.Source, point.Line, enabled, point.EndLine);

			ImGui::SameLine();
			const float action = ImGui::GetCursorPosX() + places + gap;
			ImGui::TextUnformatted(DescribePlace(point).c_str());
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("double-click to open the line");
			if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
				RevealSource(point.Source, point.Line);

			ImGui::SameLine(action);
			ImGui::TextDisabled("%s", DescribeAction(point).c_str());
			ImGui::SameLine(action + actions + gap);
			ImGui::TextDisabled("%s", hitText(point).c_str());

			ImGui::SameLine(action + actions + hitsWidth + gap * 2.0f);
			if (ImGui::SmallButton("history")) ShowHistoryOf(point.Source, point.Line, point.EndLine);
			ImGui::SameLine();
			if (ImGui::SmallButton("x")) removed = &point;
			ImGui::PopID();
		}
		if (removed != nullptr) host.Remove(removed->Source, removed->Line, removed->EndLine);
		if (host.List().Breakpoints().empty()) ImGui::TextDisabled("no breakpoints");
	}

	void studio::Editor::DrawDebugValues(const std::vector<DebugLocal> *values, const char *empty) {
		if (values == nullptr) {
			ImGui::TextDisabled("pick a frame");
			return;
		}
		if (values->empty()) {
			// **The reason, not just the absence.** An empty upvalue list is the
			// ordinary state of a chunk's own frame in Luau, and a panel that
			// only said "none" would read as the capture having failed.
			ImGui::TextDisabled("%s", empty);
			return;
		}

		if (!ImGui::BeginTable("##values", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
			return;
		}

		ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 140.0f * Settings.Scale);
		ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableHeadersRow();

		for (const DebugLocal &value : *values) {
			ImGui::TableNextRow();

			ImGui::TableNextColumn();
			ImGui::TextUnformatted(value.Name.c_str());

			ImGui::TableNextColumn();

			// Wrapped rather than truncated: a rendered table or a long string
			// is exactly the value somebody opened this panel to read.
			ImGui::TextWrapped("%s", value.Value.c_str());
		}

		ImGui::EndTable();
	}
}

void studio::Editor::DrawCallStack() {
	if (!ShowCallStack) {
		return;
	}

	if (!BeginPanel("Call Stack", &ShowCallStack)) {
		ImGui::End();
		return;
	}

	// Find the selected hit across all runs
	const DebugHit *selectedHit = nullptr;
	std::string selectedWorld;
	for (const engine::script::DebugRun &run : BreakpointsHost().Runs()) {
		if (SelectedRuntime != run.Identity) continue;
		selectedHit = FindCapture(run.Debug->Latest(MAXIMUM_LISTED_HITS), SelectedHit);
		selectedWorld = run.World;
		break;
	}

	if (selectedHit == nullptr) {
		SelectedRuntime = 0;
		SelectedHit = 0;
		SelectedFrame = 0;
		ImGui::TextDisabled("no capture selected - pick one in the Debugger panel");
		ImGui::End();
		return;
	}

	ImGui::TextDisabled("world: %s", selectedWorld.c_str());

	if (ImGui::BeginTable(
			"##callstack",
			3,
			ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable |
				ImGuiTableFlags_ScrollY
		)) {
		ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 40.0f * Settings.Scale);
		ImGui::TableSetupColumn("Function", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Location", ImGuiTableColumnFlags_WidthFixed, 200.0f * Settings.Scale);
		ImGui::TableHeadersRow();

		for (size_t at = 0; at < selectedHit->Frames.size(); at++) {
			const DebugFrame &frame = selectedHit->Frames[at];

			ImGui::TableNextRow();

			ImGui::TableNextColumn();
			ImGui::Text("%zu", at);

			ImGui::TableNextColumn();
			const char *funcName = frame.Function.empty() ? "(chunk)" : frame.Function.c_str();
			bool isSelected = (SelectedFrame == at);
			ImGui::PushID(static_cast<int>(at));
			if (ImGui::Selectable(funcName, isSelected, ImGuiSelectableFlags_SpanAllColumns)) {
				SelectedFrame = at;
			}
			ImGui::PopID();

			ImGui::TableNextColumn();
			ImGui::Text("%s:%d", frame.Source.c_str(), frame.Line);
		}

		ImGui::EndTable();
	}

	ImGui::Separator();

	// Show locals/upvalues for selected frame
	const DebugFrame *frame =
		SelectedFrame < selectedHit->Frames.size() ? &selectedHit->Frames[SelectedFrame] : nullptr;

	if (frame != nullptr) {
		if (ImGui::BeginTabBar("##callstack_values")) {
			if (ImGui::BeginTabItem("Locals")) {
				DrawDebugValues(&frame->Locals, "no locals");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Upvalues")) {
				DrawDebugValues(
					&frame->Upvalues, "nothing captured - a chunk's own frame closes over nothing in Luau"
				);
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
	}

	ImGui::End();
}

void studio::Editor::DrawBreakpointsWatch() {
	if (!ShowBreakpointsWatch) {
		return;
	}

	if (!BeginPanel("Breakpoints", &ShowBreakpointsWatch)) {
		ImGui::End();
		return;
	}

	DrawBreakpointList();
	ImGui::End();
}
