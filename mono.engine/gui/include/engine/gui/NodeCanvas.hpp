#pragma once

// The saveable graph relations behind the NodeCanvas GUI objects.
//
// Drawing a node graph and deciding whether its graph is legal are separate
// jobs. This file owns the latter, so a headless host can validate the same
// graph a client renders without learning about a device or a script VM.
//
// @tier L7 · shared

#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::core {
	class Name;
}

namespace engine::gui {

	// A wire being pulled across a NodeCanvas, drawn but not yet a link.
	//
	// Router state, like the hover and the press, so it travels in the request
	// rather than in a component: nothing about a half-made wire is saved or
	// replicated. Points are in the canvas's layout space, the same space its
	// children resolve in, before the canvas pan and zoom.
	//
	// @since v0.26
	struct NodeCanvasWire {
		// The canvas being wired, or null when no wire is pulled.
		ecs::Entity Canvas;
		// The output end and the input end. One is a port and the other is
		// the pointer; the curve leaves `From` to the right and enters `To`
		// from the left, as a finished wire does.
		core::Vector2 From;
		core::Vector2 To;
		// Whether the wire was pulled from an output, so the pointer is `To`.
		bool PulledFromOutput = true;
		// Whether the pointer is over a port, and whether that port takes the wire.
		bool OverPort = false;
		bool Accepts = false;
		// The port under the pointer, and why it refuses the wire when it does.
		ecs::Entity Target;
		std::string Reason;
		// Ports whose direction and value type could take this wire, decided once
		// when the wire is picked up. The compile rings them as a hint; the
		// cycle and limit checks still run against the port under the pointer.
		std::vector<ecs::Entity> Compatible;

		friend bool operator==(const NodeCanvasWire &, const NodeCanvasWire &) = default;
	};

	// Nodes or a group being dragged across a NodeCanvas, drawn where the
	// pointer has them but not yet moved.
	//
	// Router state like the wire: the elements keep their positions until the
	// drag is let go, so a drag costs a redraw rather than a layout of the whole
	// interface, and nothing about a drag in progress is saved or replicated.
	//
	// @since v0.26
	struct NodeCanvasDrag {
		// The canvas, or null when nothing is being dragged.
		ecs::Entity Canvas;
		// The nodes, or the one group, under the pointer.
		std::vector<ecs::Entity> Moving;
		// How far they have come, in the canvas's node coordinates.
		core::Vector2 Offset;
		// The box a selection drag has swept, in canvas layout space, when one
		// is being swept.
		bool Boxing = false;
		core::Rect Box;

		friend bool operator==(const NodeCanvasDrag &, const NodeCanvasDrag &) = default;
	};

	// A widget's dropdown open on a NodeCanvas: its options drawn under it
	// until one is picked or a press lands elsewhere.
	//
	// Router state like the wire, so it travels in the request.
	//
	// @since v0.26
	struct NodeCanvasMenu {
		// The canvas, or null when no menu is open.
		ecs::Entity Canvas;
		// The dropdown widget the options belong to.
		ecs::Entity Widget;
		// The option under the pointer, or -1.
		int32_t Hovered = -1;

		friend bool operator==(const NodeCanvasMenu &, const NodeCanvasMenu &) = default;
	};

	// Why a request to make a wire was refused.
	enum class NodeLinkResult : uint8_t {
		Made,
		NotInCanvas,
		NotAPort,
		WrongDirection,
		MissingId,
		TypeMismatch,
		InvalidConnectionLimit,
		InputFull,
		WouldCycle,
	};

	// Why a configured pass-through mapping cannot be used.
	enum class NodeBypassResult : uint8_t {
		Valid,
		NotANode,
		NotBypassing,
		MissingPort,
		WrongDirection,
		TypeMismatch,
	};

	// Explains a link result in text suitable for a script error or a tool tip.
	const char *Describe(NodeLinkResult result);

	// Explains a bypass mapping result in text suitable for a script error or a
	// tool tip.
	const char *Describe(NodeBypassResult result);

	// Validates the input and output a bypassing node declares directly beneath
	// it. This is structural validation only: a graph runtime still validates an
	// `any` source against its value at evaluation time.
	NodeBypassResult ValidateNodeCanvasBypass(const ecs::Store &store, ecs::Entity node);

	// Connects an output port to an input port under one `NodeCanvas`.
	//
	// `MaxConnections == 0` accepts every wire. Negative limits are refused. A one-wire input replaces its
	// old wire, exactly as dropping a new cable onto a socket does in a node editor; higher finite limits
	// refuse a wire once full.
	//
	// @param store  The graph's world.
	// @param canvas The NodeCanvas owning both ports.
	// @param output The output NodeCanvasPort.
	// @param input  The input NodeCanvasPort.
	// @param link   Filled with the new NodeCanvasLink instance on success.
	// @return Why the request was made or refused.
	NodeLinkResult ConnectNodePorts(
		ecs::Store &store, ecs::Entity canvas, ecs::Entity output, ecs::Entity input, ecs::Entity &link
	);

	// Removes the wire ending at `input` in `canvas`.
	//
	// @return `true` when a connection was removed.
	bool DisconnectNodeInput(ecs::Store &store, ecs::Entity canvas, ecs::Entity input);

	// Finds every wire instance owned by `canvas`.
	//
	// @param store  The graph's world.
	// @param canvas The NodeCanvas to inspect.
	// @param out    Cleared and filled in tree order.
	// @return The number of links found.
	size_t NodeCanvasLinks(const ecs::Store &store, ecs::Entity canvas, std::vector<ecs::Entity> &out);

	// Updates the non-manual groups directly below `canvas` from their direct
	// node children. Nodes and groups must use offset-only positions and sizes.
	//
	// The operation preserves each node's absolute location while moving it into
	// the group's local space. It returns how many groups changed.
	size_t LayoutNodeCanvasGroups(ecs::Store &store, ecs::Entity canvas);

	// The built-in icons a `NodeCanvasNode.Icon` may name. Any other text is
	// read as an image content id.
	std::span<const std::string_view> NodeCanvasIconNames();

	// Updates the non-manual input-port layout on every node below `canvas`.
	// Nodes and ports must use offset-only sizes and top-left anchors.
	//
	// `Separate` distributes each edge's ports, and `Squash` packs them from its
	// first corner. The return value is the number of ports repositioned.
	size_t LayoutNodeCanvasPorts(ecs::Store &store, ecs::Entity canvas);
}
