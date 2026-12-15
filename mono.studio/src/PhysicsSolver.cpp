#include "PhysicsProfiler.hpp"
#include "ProfilerFlame.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>

#include <algorithm>
#include <imgui.h>
#include <optional>
#include <string>
#include <studio/Editor.hpp>
#include <studio/PhysicsInspection.hpp>

namespace studio {
	namespace {
		bool CapturePhysics(std::vector<DiagnosticSpan> &into) {
			return CapturePhysicsProfilerSpans(engine::core::FrameGraph::Spans(), into);
		}

		void DrawPhysicsFlame(const std::vector<DiagnosticSpan> &spans, float capturedFrame) {
			if (spans.empty()) {
				ImGui::TextDisabled("no physics spans recorded yet");
				return;
			}
			const float frame = std::max(capturedFrame, 0.001f);
			std::vector<DiagnosticSpan> measured;
			MeasuredProfilerSpans(spans, measured);
			std::vector<uint32_t> rows;
			const uint32_t rowCount = LayoutDiagnosticRows(measured, rows);
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float width = ImGui::GetContentRegionAvail().x;
			constexpr float HEIGHT = 20.0f;
			ImDrawList *draw = ImGui::GetWindowDrawList();
			for (size_t index = 0; index < measured.size(); ++index) {
				const DiagnosticSpan &span = measured[index];
				const float left = origin.x + std::clamp(span.StartMilliseconds / frame, 0.0f, 1.0f) * width;
				const float right =
					origin.x +
					std::clamp((span.StartMilliseconds + span.Milliseconds) / frame, 0.0f, 1.0f) * width;
				const float top = origin.y + static_cast<float>(rows[index]) * HEIGHT;
				const ImVec2 min(left, top);
				const ImVec2 max(std::max(left + 1.0f, right), top + HEIGHT - 2.0f);
				draw->AddRectFilled(min, max, IM_COL32(180, 94, 220, 220));
				draw->PushClipRect(min, max, true);
				draw->AddText(ImVec2(left + 3.0f, top + 2.0f), IM_COL32_WHITE, span.Name.c_str());
				draw->PopClipRect();
				if (ImGui::IsMouseHoveringRect(min, max))
					ImGui::SetTooltip("%s\n%.3f ms measured", span.Name.c_str(), span.Milliseconds);
			}
			ImGui::Dummy(ImVec2(width, static_cast<float>(rowCount) * HEIGHT));
			for (const DiagnosticSpan &span : spans)
				if (span.Reported)
					ImGui::TextDisabled(
						"reported worker: %s, %.3f ms measured", span.Name.c_str(), span.Milliseconds
					);
		}

		// Rows a live table shows; the rest are counted.
		constexpr size_t SHOWN_ROWS = 512;

		// A name cell that selects its instance when clicked.
		void NameCell(
			const engine::ecs::Store &store,
			engine::ecs::Entity instance,
			std::optional<engine::ecs::Entity> &picked
		) {
			const std::string name = instance == engine::ecs::NULL_ENTITY ? std::string("world")
									 : store.Alive(instance)
										 ? std::string(store.InstanceNameOf(instance).Text())
										 : std::string("(gone)");
			ImGui::PushID(static_cast<int>(instance.Id));
			if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
				picked = instance;
			ImGui::PopID();
		}

		bool BeginRows(const char *id, int columns) {
			return ImGui::BeginTable(
				id,
				columns,
				ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY,
				ImVec2(0.0f, ImGui::GetContentRegionAvail().y)
			);
		}

		void DrawContacts(engine::ecs::Store &store, std::optional<engine::ecs::Entity> &picked) {
			size_t total = 0;
			const std::vector<ContactRow> rows = InspectContacts(store, SHOWN_ROWS, total);
			ImGui::Text("%zu pairs touching%s", total, total > rows.size() ? ", first 512 shown" : "");
			if (!BeginRows("physics contacts", 10)) return;
			for (const char *label :
				 {"A",
				  "B",
				  "points",
				  "depth m",
				  "normal",
				  "push N s",
				  "friction N s",
				  "materials",
				  "friction, bounce",
				  "trigger"})
				ImGui::TableSetupColumn(label);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();
			for (const ContactRow &row : rows) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				NameCell(store, row.A, picked);
				ImGui::TableNextColumn();
				NameCell(store, row.B, picked);
				ImGui::TableNextColumn();
				ImGui::Text("%u", static_cast<unsigned>(row.Points));
				ImGui::TableNextColumn();
				ImGui::Text("%.4f", row.Depth);
				ImGui::TableNextColumn();
				ImGui::Text("%.2f %.2f %.2f", row.Normal.X, row.Normal.Y, row.Normal.Z);
				ImGui::TableNextColumn();
				if (!row.Trigger) ImGui::Text("%.3f", row.Push.Normal);
				ImGui::TableNextColumn();
				if (!row.Trigger) ImGui::Text("%.3f", row.Push.Friction);
				ImGui::TableNextColumn();
				const auto material = [](engine::core::Name name) {
					return name.IsValid() ? std::string(name.Text()) : std::string("none");
				};
				const std::string pair = material(row.Push.MaterialA) + " / " + material(row.Push.MaterialB);
				ImGui::TextUnformatted(pair.c_str());
				ImGui::TableNextColumn();
				if (!row.Trigger)
					ImGui::Text(
						"%.2f to %.2f, %.2f",
						row.Push.DynamicFriction,
						row.Push.StaticFriction,
						row.Push.Restitution
					);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Trigger ? "yes" : "");
			}
			ImGui::EndTable();
		}

		void DrawJoints(engine::ecs::Store &store, std::optional<engine::ecs::Entity> &picked) {
			const std::vector<JointRow> rows = InspectJoints(store);
			size_t active = 0;
			for (const JointRow &row : rows)
				active += row.Active ? 1 : 0;
			ImGui::Text("%zu joints, %zu solved", rows.size(), active);
			if (!BeginRows("physics joints", 6)) return;
			for (const char *label :
				 {"joint", "state", "force N", "torque Nm", "breaks at N", "breaks at Nm"})
				ImGui::TableSetupColumn(label);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();
			for (size_t at = 0; at < rows.size() && at < SHOWN_ROWS; at++) {
				const JointRow &row = rows[at];
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				NameCell(store, row.Joint, picked);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(
					row.Broken	   ? "broken"
					: !row.Enabled ? "off"
					: row.Active   ? "solved"
								   : "not solved"
				);
				const auto number = [](float value) {
					ImGui::TableNextColumn();
					if (value > 0.0f) ImGui::Text("%.1f", value);
				};
				number(row.Force);
				number(row.Torque);
				number(row.BreakForce);
				number(row.BreakTorque);
			}
			ImGui::EndTable();
		}

		void DrawDestruction(engine::ecs::Store &store, std::optional<engine::ecs::Entity> &picked) {
			const DestructionView view = InspectDestruction(store);
			ImGui::Text(
				"%zu fallen of %u allowed, %u a tick at most",
				view.FallenPieces,
				view.Limits.FallenPieces,
				view.Limits.PiecesPerTick
			);
			ImGui::Text(
				"let go %llu, removed %llu, expired %llu, refused %llu, reports dropped %llu",
				static_cast<unsigned long long>(view.State.Released),
				static_cast<unsigned long long>(view.State.Removed),
				static_cast<unsigned long long>(view.State.Expired),
				static_cast<unsigned long long>(view.State.Refused),
				static_cast<unsigned long long>(view.DroppedReports)
			);
			if (!BeginRows("physics break groups", 4)) return;
			for (const char *label : {"group", "standing", "fallen", "links"})
				ImGui::TableSetupColumn(label);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();
			for (const BreakGroupRow &row : view.Groups) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				NameCell(store, row.Group, picked);
				for (const size_t value : {row.Standing, row.Fallen, row.Links}) {
					ImGui::TableNextColumn();
					ImGui::Text("%zu", value);
				}
			}
			ImGui::EndTable();
		}

		void DrawProblems(engine::ecs::Store &store, std::optional<engine::ecs::Entity> &picked) {
			const std::vector<PhysicsProblem> problems = ValidatePhysics(store);
			if (problems.empty()) {
				ImGui::TextUnformatted("no problems");
				return;
			}
			if (!BeginRows("physics problems", 2)) return;
			ImGui::TableSetupColumn("instance");
			ImGui::TableSetupColumn("problem", ImGuiTableColumnFlags_WidthStretch, 3.0f);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();
			for (const PhysicsProblem &problem : problems) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				NameCell(store, problem.Instance, picked);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(problem.Text.c_str());
			}
			ImGui::EndTable();
		}
	}

	void Editor::DrawPhysicsSolver() {
		if (!ShowPhysicsSolver) return;
		ImGui::SetNextWindowSize(ImVec2(900.0f, 500.0f), ImGuiCond_FirstUseEver);
		if (!BeginPanel("Physics Profiler", &ShowPhysicsSolver)) {
			ImGui::End();
			return;
		}
		if (!PhysicsProfiler.Paused) {
			if (CapturePhysics(PhysicsProfiler.Spans)) {
				PhysicsProfiler.FrameMilliseconds = engine::core::FrameGraph::FrameMilliseconds();
				PhysicsProfiler.UnmarkedMilliseconds = engine::core::FrameGraph::UnmarkedMilliseconds();
				PhysicsProfiler.Dropped = engine::core::FrameGraph::Dropped();
			}
		}
		if (ImGui::Button(PhysicsProfiler.Paused ? "Resume" : "Pause"))
			PhysicsProfiler.Paused = !PhysicsProfiler.Paused;
		ImGui::SameLine();
		if (ImGui::Button("Snapshot")) {
			if (CapturePhysics(PhysicsProfiler.Spans)) {
				PhysicsProfiler.FrameMilliseconds = engine::core::FrameGraph::FrameMilliseconds();
				PhysicsProfiler.UnmarkedMilliseconds = engine::core::FrameGraph::UnmarkedMilliseconds();
				PhysicsProfiler.Dropped = engine::core::FrameGraph::Dropped();
			}
		}
		ImGui::SameLine();
		ImGui::TextWrapped(
			"all-world frame stages%s; active-world topology remains live. frame %.3f ms, unmarked %.3f "
			"ms, %zu dropped",
			PhysicsProfiler.Paused ? " (paused)" : "",
			PhysicsProfiler.FrameMilliseconds,
			PhysicsProfiler.UnmarkedMilliseconds,
			PhysicsProfiler.Dropped
		);
		ImGui::TextDisabled(
			"simulation and ecs.systems are inclusive stage times. They include scripts, scene work "
			"and other systems; the physics rows show only the measured physics share."
		);

		if (Universe == nullptr || !Active.IsValid())
			ImGui::TextDisabled("no active world");
		else
			Universe->Enter(Active, [&](engine::ecs::Store &store) {
				const auto *physics = store.Resource<engine::physics::PhysicsWorld>();
				if (physics == nullptr) {
					ImGui::TextDisabled("physics is not prepared for this world");
					return;
				}
				const engine::physics::SolverCounters &solve = physics->Counters();
				ImGui::Text("%zu contact rows, %zu joint rows", solve.ContactRows, solve.JointRows);
				ImGui::SameLine();
				ImGui::TextDisabled(
					"%zu islands, largest %zu bodies in %zu waves, %zu bodies asleep",
					solve.Islands,
					solve.LargestIslandBodies,
					solve.Waves,
					physics->SleepingBodies()
				);
				ImGui::TextDisabled(
					"%.3f ms of solving joined in %.3f ms, %zu constraints on the calling thread, %llu "
					"continuous sweeps (cumulative)",
					solve.WorkerSeconds * 1000.0,
					solve.JoinSeconds * 1000.0,
					solve.SerialConstraints,
					static_cast<unsigned long long>(physics->SweptBodies())
				);
			});

		if (ImGui::BeginTabBar("physics profile")) {
			if (ImGui::BeginTabItem("Stages")) {
				if (ImGui::BeginTable(
						"physics stages", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp
					)) {
					ImGui::TableSetupColumn("stage", ImGuiTableColumnFlags_WidthStretch);
					ImGui::TableSetupColumn("inclusive ms");
					ImGui::TableSetupColumn("self ms");
					ImGui::TableSetupColumn("idle ms");
					ImGui::TableHeadersRow();
					for (const DiagnosticSpan &span : PhysicsProfiler.Spans) {
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::Indent(12.0f * static_cast<float>(span.Depth));
						ImGui::TextUnformatted(span.Name.c_str());
						ImGui::Unindent(12.0f * static_cast<float>(span.Depth));
						if (span.Reported) {
							ImGui::SameLine();
							ImGui::TextDisabled("reported worker work");
						}
						ImGui::TableNextColumn();
						ImGui::Text("%.3f", span.Milliseconds);
						ImGui::TableNextColumn();
						ImGui::Text("%.3f", span.SelfMilliseconds);
						ImGui::TableNextColumn();
						ImGui::Text("%.3f", span.IdleMilliseconds);
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Flame graph")) {
				DrawPhysicsFlame(PhysicsProfiler.Spans, PhysicsProfiler.FrameMilliseconds);
				ImGui::EndTabItem();
			}
			// Live views of the active world. They read it only while their tab is
			// open, and select what is clicked once the world is left.
			const auto live = [&](const char *label, auto &&draw) {
				if (!ImGui::BeginTabItem(label)) return;
				std::optional<engine::ecs::Entity> picked;
				if (Universe != nullptr && Active.IsValid())
					Universe->Enter(Active, [&](engine::ecs::Store &store) { draw(store, picked); });
				else
					ImGui::TextDisabled("no active world");
				ImGui::EndTabItem();
				if (picked && *picked != engine::ecs::NULL_ENTITY) Select(Active, *picked, false);
			};
			live("Contacts", DrawContacts);
			live("Joints", DrawJoints);
			live("Destruction", DrawDestruction);
			live("Problems", DrawProblems);
			ImGui::EndTabBar();
		}
		ImGui::End();
	}
}
