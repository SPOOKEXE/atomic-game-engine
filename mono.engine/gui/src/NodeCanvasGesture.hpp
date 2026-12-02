#pragma once

// A NodeCanvas seen as an ang graph, for link checks and for pointer gestures.
//
// The ECS entities stay the saved and replicated form. Everything here is a
// transient copy built when it is needed and dropped straight after: a link
// check builds one and throws it away, and a gesture keeps one only from press
// to release. Edits the angview interaction makes are written back to the
// entities, so the store is still the one place the graph lives.

#include <engine/ang/Compile.hpp>
#include <engine/angview/View.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>

#include <memory>
#include <optional>
#include <unordered_map>

namespace engine::gui::detail {

	// A canvas mirrored into ang: one node definition per canvas node, built
	// from its port children, and one data type per distinct port value type.
	struct CanvasGraph {
		ang::Registry Types;
		ang::Graph Document;
		// Node id text to its entity.
		std::unordered_map<std::string, ecs::Entity> Nodes;
	};

	// Mirrors the canvas's nodes (at any depth) and links. Ports with an
	// unusable connection limit are mirrored as single-link inputs.
	CanvasGraph MirrorCanvas(const ecs::Store &store, ecs::Entity canvas);

	// The two halves of `MirrorCanvas`: the nodes by id and position, which a
	// press needs, then their port types as node definitions and the wires,
	// which only a wire pull needs.
	void MirrorNodes(const ecs::Store &store, ecs::Entity canvas, CanvasGraph &mirror);
	void MirrorTypesAndLinks(const ecs::Store &store, ecs::Entity canvas, CanvasGraph &mirror);

	// Whether two port value types may be wired, under ang's rule: exact, or `any` at either end.
	bool PortTypesConnect(std::string_view output, std::string_view input);

	// A request for the insert menu: where the new node goes, in the canvas's
	// node coordinates, and the port a dropped wire came from, if any.
	struct NodeInsertRequest {
		core::Vector2 Position;
		ecs::Entity Port;
	};

	// One press-to-release pointer gesture on a NodeCanvas.
	//
	// A press only records a candidate. Past a few pixels it becomes a node
	// move, a resize, a group move, a pan, a box selection or a wire pull and
	// claims the pointer; a press released in place stays an ordinary click,
	// so a script's click handlers keep working. A secondary-button press only
	// ever pans.
	class NodeCanvasGesture {
	  public:
		// `point` is the logical pointer where the press landed on `canvas`.
		// `selection` holds the selected nodes' ids, which a node drag moves together.
		NodeCanvasGesture(
			ecs::Store &store,
			ecs::Entity canvas,
			core::Vector2 point,
			angview::Modifiers modifiers,
			bool secondary,
			const std::vector<std::string> &selection
		);

		ecs::Entity Canvas() const {
			return Target;
		}
		bool Active() const {
			return Claimed;
		}
		bool Secondary() const {
			return SecondaryButton;
		}

		// Follows a held pointer. Returns true once the gesture owns it.
		bool Move(ecs::Store &store, core::Vector2 point);

		// Finishes: a pulled wire dropped on a compatible port becomes a link,
		// and one dropped on empty canvas asks for the insert menu.
		std::optional<NodeInsertRequest> Release(ecs::Store &store, core::Vector2 point);

		// Puts back what the gesture moved, for Escape or a withdrawn contact.
		void Cancel(ecs::Store &store);

		// What a press released in place landed on.
		angview::Hit ClickHit();

		// The selection after a box select or a node drag that changed it.
		const std::vector<std::string> &Selection() const {
			return Interaction->Selection();
		}

		// The wire being pulled, for the compile, in canvas layout space.
		NodeCanvasWire Wire() const;

		// The nodes or group being dragged and how far, for the compile. Their
		// elements are written only when the gesture is released.
		NodeCanvasDrag Drag() const;

		// Stable summary of the gesture for router continuity checks.
		uint64_t Digest() const;

		// The entity a mirrored node id names, or null.
		ecs::Entity NodeEntity(const std::string &id) const;

	  private:
		enum class Mode : uint8_t { View, Pan, Resize, Group };

		void WriteBack(ecs::Store &store);
		// Writes the dragged nodes' or group's positions, at release.
		void Place(ecs::Store &store);
		// `raw` moved so `start` lands on the grid when the canvas snaps.
		core::Vector2 SnapOffset(const ecs::Store &store, core::UDim2 start, core::Vector2 raw) const;
		void AutoPan(ecs::Store &store, core::Vector2 point);
		core::Vector2 Snap(const ecs::Store &store, core::Vector2 offset) const;
		void ComputeCompatible(const ecs::Store &store);

		ecs::Entity Target;
		CanvasGraph Mirror;
		std::unique_ptr<angview::View> Interaction;
		angview::Modifiers Keys;
		bool SecondaryButton = false;
		Mode Kind = Mode::View;
		core::Vector2 Origin{};
		core::Vector2 CanvasSize{};
		core::Vector2 Start{};
		core::Vector2 Pointer{};
		bool Claimed = false;
		// The canvas view at the press, and how far auto-pan has scrolled it
		// since, in node coordinates.
		core::Vector2 StartPan{};
		float Zoom = 1.0f;
		core::Vector2 AutoPanned{};
		// Node positions at the press, written back with the drag offset.
		std::unordered_map<std::string, core::UDim2> StartPositions;
		// What a node or group drag is moving, the node the press landed on,
		// and the offset so far in node coordinates.
		std::vector<ecs::Entity> Moving;
		std::string Anchor;
		core::Vector2 Offset{};
		// The node a corner press resizes or the group a background press moves,
		// with its rectangle at the press.
		ecs::Entity Held;
		core::UDim2 HeldPosition{};
		core::UDim2 HeldSize{};
		core::Vector2 HeldMinimum{};
		// Ports a pulled wire could reach by direction and type, worked out
		// once when the wire starts.
		std::vector<ecs::Entity> Compatible;
		bool CompatibleKnown = false;
		// Port entities by `PortKey`, for naming the port under a wire.
		std::unordered_map<std::string, ecs::Entity> PortEntities;
		// Port centres in the view's graph space, by the same key.
		std::unordered_map<std::string, core::Vector2> PortCentres;
	};
}
