// The viewport's physics overlay and the limit handles of a selected
// constraint.
//
// What is drawn comes from `PhysicsOverlayLines` and `LimitHandles`, which read
// the world and are tested without a window; this file only projects and drags.
// A handle drag edits the `scene.Constraint` live and lands as one undo entry
// when the button is let go.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Constraints.hpp>

#include <cmath>
#include <imgui.h>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/PhysicsInspection.hpp>
#include <studio/Viewports.hpp>

namespace studio {
	namespace {
		// How far from the eye the overlay draws, and how much of it.
		constexpr float OVERLAY_REACH = 120.0f;
		constexpr size_t OVERLAY_LINES = 40000;

		// How near the pointer must be to take a handle, in pixels.
		constexpr float GRAB_PIXELS = 8.0f;

		std::vector<std::byte> ConstraintBytes(const engine::scene::Constraint &joint) {
			const engine::ecs::TypeDescriptor &type =
				engine::ecs::Components::Describe(engine::ecs::Components::Of<engine::scene::Constraint>());
			engine::core::ByteWriter writer;
			type.Write(writer, &joint, 1);
			return writer.TakeBytes();
		}
	}

	void Editor::DrawPhysicsOverlay(size_t viewport, const PanelProjection &panel) {
		const PhysicsOverlayWants wants{
			ShowPhysicsContacts,
			ShowPhysicsJoints,
			ShowPhysicsMass,
			ShowPhysicsSleep,
			ShowPhysicsVehicles,
			ShowPhysicsRagdolls,
		};
		if (!(wants.Contacts || wants.Joints || wants.Mass || wants.Sleep || wants.Vehicles ||
			  wants.Ragdolls) ||
			Universe == nullptr)
			return;
		ImDrawList *list = Overlays[viewport].List;
		if (list == nullptr) return;
		std::vector<OverlayLine> lines;
		Universe->Enter(ViewportWorld(viewport), [&](engine::ecs::Store &store) {
			lines = PhysicsOverlayLines(store, wants, panel.Eye, OVERLAY_REACH, OVERLAY_LINES);
		});
		for (const OverlayLine &line : lines) {
			glm::vec2 a{}, b{};
			if (panel.ProjectSegment(line.From, line.To, a, b))
				list->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), line.Colour, 1.5f);
		}
	}

	bool Editor::DrawLimitHandles(size_t viewport, const PanelProjection &panel) {
		const WorldId world = ViewportWorld(viewport);
		const std::vector<Entity> &chosen = Selection;
		ImDrawList *list = Overlays[viewport].List;
		if (!ShowPhysicsJoints || Universe == nullptr || list == nullptr || chosen.size() != 1 ||
			SelectionWorld != world) {
			LimitDrag = {};
			return false;
		}
		const Entity joint = chosen.front();
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		bool over = false;
		std::optional<std::pair<std::vector<std::byte>, std::vector<std::byte>>> finished;

		Universe->Enter(world, [&](engine::ecs::Store &store) {
			const engine::scene::Constraint *held =
				store.Alive(joint) ? store.Get<engine::scene::Constraint>(joint) : nullptr;
			if (held == nullptr || !store.Alive(held->Attachment0)) {
				LimitDrag = {};
				return;
			}
			const engine::core::CFrame frame = engine::scene::ResolveAttachment(store, held->Attachment0);
			const std::vector<LimitHandle> handles = LimitHandles(*held, frame);
			int hovered = -1;
			for (size_t at = 0; at < handles.size(); at++) {
				glm::vec2 point{};
				if (!panel.WorldToPanel(handles[at].Position, point)) continue;
				const bool lit =
					LimitDrag.Handle == static_cast<int>(at) ||
					(LimitDrag.Handle < 0 && std::hypot(point.x - mouse.x, point.y - mouse.y) <= GRAB_PIXELS);
				if (lit && hovered < 0) hovered = static_cast<int>(at);
				list->AddCircleFilled(
					ImVec2(point.x, point.y),
					lit ? 6.0f : 4.5f,
					lit ? IM_COL32(255, 235, 140, 255) : IM_COL32(240, 90, 240, 255)
				);
			}

			if (LimitDrag.Handle < 0) {
				if (hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
					LimitDrag = {
						joint,
						hovered,
						handles[static_cast<size_t>(hovered)].Value,
						{mouse.x, mouse.y},
						ConstraintBytes(*held)
					};
				}
				over = hovered >= 0;
				return;
			}
			over = true;
			if (LimitDrag.Joint != joint || static_cast<size_t>(LimitDrag.Handle) >= handles.size()) {
				LimitDrag = {};
				return;
			}
			const LimitHandle &handle = handles[static_cast<size_t>(LimitDrag.Handle)];
			glm::vec2 from{}, to{};
			if (panel.WorldToPanel(handle.Position, from) &&
				panel.WorldToPanel(handle.Position + handle.Direction, to)) {
				const glm::vec2 way = to - from;
				const float unit = std::sqrt(way.x * way.x + way.y * way.y);
				const float along =
					unit < 1.0f
						? 0.0f
						: ((mouse.x - LimitDrag.Mouse[0]) * way.x + (mouse.y - LimitDrag.Mouse[1]) * way.y) /
							  unit;
				if (const auto edited =
						WithLimit(*held, handle, LimitDrag.From + LimitDragDelta(along, unit)))
					store.Set(joint, *edited);
			}
			if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				finished.emplace(
					std::move(LimitDrag.Before), ConstraintBytes(*store.Get<engine::scene::Constraint>(joint))
				);
				LimitDrag = {};
			}
		});

		if (finished && finished->first != finished->second && Commands != nullptr)
			Commands->RecordComponent(
				world,
				joint,
				engine::core::Name("scene.Constraint"),
				std::move(finished->first),
				std::move(finished->second),
				"Constraint Limit"
			);
		return over;
	}
}
