// The viewport's physics overlay, the handles of a selected constraint or
// attachment, and joining two selected parts with a constraint.
//
// What is drawn and made comes from `PhysicsOverlayLines`, `ConstraintHandles`,
// `AttachmentHandles` and `ConnectParts`, which are tested without a window;
// this file only projects, drags and records. A handle drag edits the component
// live and lands as one undo entry when the button is let go.

#include "PhysicsInspection.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>

#include <cmath>
#include <imgui.h>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/Viewports.hpp>
#include <utility>

namespace studio {
	namespace {
		// How far from the eye the overlay draws, and how much of it.
		constexpr float OVERLAY_REACH = 120.0f;
		constexpr size_t OVERLAY_LINES = 40000;
		constexpr size_t OVERLAY_LABELS = 64;

		// How near the pointer must be to take a handle, in pixels.
		constexpr float GRAB_PIXELS = 8.0f;

		// A component's registered bytes, as `RecordComponent` takes them.
		template <class T> std::vector<std::byte> BytesOf(const T &value) {
			const engine::ecs::TypeDescriptor &type =
				engine::ecs::Components::Describe(engine::ecs::Components::Of<T>());
			engine::core::ByteWriter writer;
			type.Write(writer, &value, 1);
			return writer.TakeBytes();
		}

		// How a handle is drawn: by what it edits.
		uint32_t HandleColour(const ConstraintHandle &handle) {
			switch (handle.Kind) {
			case HandleKind::Limit:
				return IM_COL32(240, 90, 240, 255);
			case HandleKind::Target:
				return IM_COL32(60, 220, 255, 255);
			case HandleKind::Speed:
				return IM_COL32(80, 255, 120, 255);
			case HandleKind::BreakForce:
			case HandleKind::BreakTorque:
				return IM_COL32(255, 70, 70, 255);
			}
			return IM_COL32(255, 255, 255, 255);
		}

		constexpr uint32_t AXIS_COLOURS[3] = {
			IM_COL32(220, 80, 85, 255), IM_COL32(115, 215, 105, 255), IM_COL32(85, 130, 235, 255)
		};
	}

	void Editor::DrawPhysicsOverlay(size_t viewport, const PanelProjection &panel) {
		PhysicsOverlayWants wants;
		wants.Contacts = ShowPhysicsContacts;
		wants.Joints = ShowPhysicsJoints;
		wants.Mass = ShowPhysicsMass;
		wants.Sleep = ShowPhysicsSleep;
		wants.Vehicles = ShowPhysicsVehicles;
		wants.Ragdolls = ShowPhysicsRagdolls;
		wants.Inertia = ShowPhysicsInertia;
		wants.Assemblies = ShowPhysicsAssemblies;
		wants.Continuous = ShowPhysicsContinuous;
		wants.Triggers = ShowPhysicsTriggers;
		wants.Owners = ShowPhysicsOwners;
		wants.Impulses = ShowPhysicsImpulses;
		if (!wants.Any() || Universe == nullptr) return;
		ImDrawList *list = Overlays[viewport].List;
		if (list == nullptr) return;
		std::vector<OverlayLine> lines;
		std::vector<OverlayLabel> labels;
		Universe->Enter(ViewportWorld(viewport), [&](engine::ecs::Store &store) {
			lines = PhysicsOverlayLines(store, wants, panel.Around(), OVERLAY_REACH, OVERLAY_LINES);
			labels = PhysicsOverlayLabels(store, wants, panel.Around(), OVERLAY_REACH, OVERLAY_LABELS);
		});
		for (const OverlayLine &line : lines) {
			glm::vec2 a{}, b{};
			if (panel.ProjectSegment(line.From, line.To, a, b))
				list->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), line.Colour, 1.5f);
		}
		for (const OverlayLabel &label : labels) {
			glm::vec2 at{};
			if (panel.WorldToPanel(label.At, at))
				list->AddText(
					ImVec2(at.x + 8.0f, at.y - 6.0f), IM_COL32(255, 255, 255, 255), label.Text.c_str()
				);
		}
	}

	void Editor::FinishHandleDrag() {
		PhysicsHandleDrag drag = std::exchange(HandleDrag, {});
		if (drag.Handle < 0 || Universe == nullptr || Commands == nullptr) return;
		std::vector<std::byte> after;
		Universe->Enter(drag.World, [&](engine::ecs::Store &store) {
			if (!store.Alive(drag.Target)) return;
			if (drag.Point) {
				if (const auto *point = store.Get<engine::scene::Attachment>(drag.Target))
					after = BytesOf(*point);
			} else if (const auto *joint = store.Get<engine::scene::Constraint>(drag.Target)) {
				after = BytesOf(*joint);
			}
		});
		if (after.empty() || after == drag.Before) return;
		Commands->RecordComponent(
			drag.World,
			drag.Target,
			engine::core::Name(drag.Point ? "scene.Attachment" : "scene.Constraint"),
			std::move(drag.Before),
			std::move(after),
			drag.Point ? "Move Attachment" : "Constraint Handle"
		);
		MarkModified();
	}

	bool Editor::DrawPhysicsHandles(size_t viewport, const PanelProjection &panel) {
		const WorldId world = ViewportWorld(viewport);
		ImDrawList *list = Overlays[viewport].List;
		const bool elsewhere = HandleDrag.Handle >= 0 && HandleDrag.Viewport != viewport;
		const auto stop = [&] {
			if (!elsewhere) FinishHandleDrag();
		};
		if (!ShowPhysicsJoints || Universe == nullptr || list == nullptr || Selection.size() != 1 ||
			SelectionWorld != world) {
			stop();
			return false;
		}
		const Entity chosen = Selection.front();
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		bool over = false;
		// Ended after the world is left, because recording enters it again.
		bool ended = false;

		Universe->Enter(world, [&](engine::ecs::Store &store) {
			using engine::scene::Attachment;
			using engine::scene::Constraint;
			if (!store.Alive(chosen)) {
				ended = true;
				return;
			}
			// A constraint's own handles, then its first attachment's turn rings;
			// or an attachment's arrows and rings.
			const Constraint *held = store.Get<Constraint>(chosen);
			std::vector<ConstraintHandle> joints;
			std::vector<AttachmentHandle> points;
			Entity point = store.Has<Attachment>(chosen) ? chosen : engine::ecs::NULL_ENTITY;
			if (held != nullptr) {
				point = store.Alive(held->Attachment0) && store.Has<Attachment>(held->Attachment0)
							? held->Attachment0
							: engine::ecs::NULL_ENTITY;
				if (point != engine::ecs::NULL_ENTITY)
					joints = ConstraintHandles(*held, engine::scene::ResolveAttachment(store, point));
			}
			engine::core::CFrame pointFrame;
			if (point != engine::ecs::NULL_ENTITY) {
				pointFrame = engine::scene::ResolveAttachment(store, point);
				for (const AttachmentHandle &handle : AttachmentHandles(pointFrame))
					if (held == nullptr || handle.Turn) points.push_back(handle);
			}
			const size_t count = joints.size() + points.size();
			if (count == 0) {
				ended = true;
				return;
			}

			int hovered = -1;
			for (size_t at = 0; at < count; at++) {
				const bool joint = at < joints.size();
				const engine::core::Vector3 position =
					joint ? joints[at].Position : points[at - joints.size()].Position;
				glm::vec2 spot{};
				if (!panel.WorldToPanel(position, spot)) continue;
				const bool lit =
					(!elsewhere && HandleDrag.Handle == static_cast<int>(at)) ||
					(HandleDrag.Handle < 0 && std::hypot(spot.x - mouse.x, spot.y - mouse.y) <= GRAB_PIXELS);
				if (lit && hovered < 0) hovered = static_cast<int>(at);
				uint32_t colour = 0;
				if (joint) {
					colour = HandleColour(joints[at]);
				} else {
					const AttachmentHandle &handle = points[at - joints.size()];
					colour = AXIS_COLOURS[handle.Axis];
					glm::vec2 origin{};
					if (!handle.Turn && panel.WorldToPanel(pointFrame.Position, origin))
						list->AddLine(ImVec2(origin.x, origin.y), ImVec2(spot.x, spot.y), colour, 2.0f);
				}
				list->AddCircleFilled(
					ImVec2(spot.x, spot.y), lit ? 6.0f : 4.5f, lit ? IM_COL32(255, 235, 140, 255) : colour
				);
			}

			if (elsewhere) return;
			if (HandleDrag.Handle < 0) {
				if (hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
					const size_t at = static_cast<size_t>(hovered);
					PhysicsHandleDrag drag;
					drag.Handle = hovered;
					drag.Viewport = viewport;
					drag.World = world;
					drag.Mouse[0] = mouse.x;
					drag.Mouse[1] = mouse.y;
					if (at < joints.size()) {
						drag.Target = chosen;
						drag.Position = joints[at].Position;
						drag.Direction = joints[at].Direction;
						drag.From = joints[at].Value;
						drag.Before = BytesOf(*held);
					} else {
						const Attachment &placed = *store.Get<Attachment>(point);
						drag.Target = point;
						drag.Point = true;
						drag.Position = points[at - joints.size()].Position;
						drag.Direction = points[at - joints.size()].Direction;
						drag.Start = placed.Frame;
						drag.Before = BytesOf(placed);
					}
					HandleDrag = std::move(drag);
					// The press is the handle's, so it neither drags the part behind it
					// nor opens a selection box.
					SurfaceGesture = ViewportGesture{};
				}
				over = hovered >= 0;
				return;
			}
			over = true;
			const size_t at = static_cast<size_t>(HandleDrag.Handle);
			const bool valid = at < count && (at >= joints.size()) == HandleDrag.Point &&
							   HandleDrag.Target == (HandleDrag.Point ? point : chosen);
			if (!valid) {
				ended = true;
				return;
			}
			glm::vec2 from{}, to{};
			if (panel.WorldToPanel(HandleDrag.Position, from) &&
				panel.WorldToPanel(HandleDrag.Position + HandleDrag.Direction, to)) {
				const glm::vec2 way = to - from;
				const float unit = std::sqrt(way.x * way.x + way.y * way.y);
				const float along = unit < 1.0f ? 0.0f
												: ((mouse.x - HandleDrag.Mouse[0]) * way.x +
												   (mouse.y - HandleDrag.Mouse[1]) * way.y) /
													  unit;
				const float delta = HandleDragDelta(along, unit);
				if (HandleDrag.Point) {
					if (const auto moved =
							MovedAttachment(HandleDrag.Start, points[at - joints.size()], delta)) {
						Attachment placed = *store.Get<Attachment>(point);
						placed.Frame = *moved;
						store.Set(point, placed);
					}
				} else if (const auto edited = WithHandle(*held, joints[at], HandleDrag.From + delta)) {
					store.Set(chosen, *edited);
				}
			}
			ended = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
		});
		if (ended) stop();
		return over;
	}

	void Editor::ConnectSelection(engine::ecs::ClassId klass) {
		const WorldId world = SelectionWorld;
		if (Selection.size() != 2 || !world.IsValid() || Universe == nullptr ||
			AuthorityOf(world) != EditAuthority::Authoritative)
			return;
		const Entity first = Selection[0], second = Selection[1];
		std::vector<Entity> made;
		{
			std::optional<CommandLog::Batch> batch;
			if (Commands != nullptr) batch.emplace(*Commands, true);
			Universe->Enter(world, [&](engine::ecs::Store &store) {
				made = ConnectParts(store, first, second, klass);
				if (Commands == nullptr || made.empty()) return;
				const std::string label =
					"Connect with " + std::string(engine::ecs::Classes::Describe(klass).Name.Text());
				for (const Entity instance : made)
					Commands->RecordCreate(store, world, instance, label);
				// A create record keeps only what is inside its own subtree, and the
				// ends are not under the joint, so a redo needs them as edits.
				const bool welds = store.Has<engine::scene::WeldConstraint>(made.back());
				const std::pair<const char *, Entity> ends[2] = {
					{welds ? "Part0" : "Attachment0", welds ? first : made[0]},
					{welds ? "Part1" : "Attachment1", welds ? second : made[welds ? 0 : 1]},
				};
				for (const auto &[property, end] : ends) {
					engine::game::PropertyValue before, after;
					before.Type = after.Type = engine::ecs::PropertyType::Reference;
					after.Reference = end;
					Commands->RecordProperty(
						world, made.back(), engine::core::Name(property), before, after, label
					);
				}
			});
		}
		if (made.empty()) {
			Say("select two parts to connect");
			return;
		}
		MarkModified();
		Select(world, made.back(), false);
		SelectionAnchor = made.back();
		OpenPathTo(world, made.back());
	}

	void Editor::DrawConnectMenu() {
		if (!ImGui::BeginMenu("Constraint")) return;
		const bool ready = Selection.size() == 2;
		if (!ready) ImGui::TextDisabled("select two parts");
		for (const char *name :
			 {"WeldConstraint",
			  "HingeConstraint",
			  "BallSocketConstraint",
			  "PrismaticConstraint",
			  "CylindricalConstraint",
			  "RopeConstraint",
			  "SpringConstraint"}) {
			const engine::ecs::ClassId klass = engine::ecs::Classes::Find(engine::core::Name(name));
			if (ImGui::MenuItem(name, nullptr, false, ready && klass.IsValid())) ConnectSelection(klass);
		}
		ImGui::EndMenu();
	}
}
