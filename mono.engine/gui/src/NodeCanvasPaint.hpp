#pragma once

// What a NodeCanvas adds to the compiled list beyond its children's own
// rectangles: the grid, the wires, the wire being pulled with its port hints,
// and each node's selection, state, progress and status overlay.
//
// Everything is emitted in the canvas's layout space, the space its children
// resolve in, and `TransformNodeCanvasContent` then applies the pan and zoom to
// the whole run at once. Strokes that should stay a constant number of screen
// pixels divide by the zoom before that transform multiplies it back.

#include <engine/core/types/Rect.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/DrawList.hpp>

#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::gui::detail {

	// --- drawing pieces shared by the canvas paint and the node chrome -----

	// A command with its source, collector, spatial flag and clip filled in.
	DrawCommand NodeCanvasCommand(DrawKind kind, ecs::Entity source, ecs::Entity collector, bool spatial,
								  const core::Rect &clip);

	// One straight stroke: a rotated rectangle, lengthened by its own
	// thickness so neighbouring strokes overlap at a bend.
	void NodeCanvasSegment(DrawList &out, DrawCommand piece, core::Vector2 from, core::Vector2 to,
						   float thickness);

	// A polyline of strokes.
	void NodeCanvasPolyline(DrawList &out, const DrawCommand &piece, std::span<const core::Vector2> points,
							float thickness);

	// A circle outline as a ring of strokes, or part of one from `start` for
	// `sweep` radians.
	void NodeCanvasArc(DrawList &out, const DrawCommand &piece, core::Vector2 centre, float radius,
					   float start, float sweep, float thickness);

	// One line of text inside `box`, shaped when the request has fonts. Not
	// drawn when the canvas zoom makes it too small to read.
	void NodeCanvasText(
		DrawList &out,
		const CompileRequest &request,
		DrawCommand run,
		const core::Rect &box,
		std::string_view text,
		const core::Color3 &colour,
		float size,
		FontFace font,
		TextXAlignment alignment,
		float zoom,
		float transparency = 0.0f
	);

	// How wide one line of text is, in the same units as `size`.
	float NodeCanvasTextWidth(const CompileRequest &request, std::string_view text, float size, FontFace font);

	core::Rect NodeCanvasInflate(const core::Rect &rect, float by);

	// A canvas's pan and zoom, with its on-screen rectangle and clip.
	struct NodeCanvasViewport {
		core::Rect Bounds;
		core::Rect Clip;
		core::Vector2 Pan;
		float Zoom = 1.0f;
	};

	// False when the canvas has an unusable pan or zoom, or is clipped away.
	bool NodeCanvasViewportOf(const NodeCanvas &canvas, const Resolved &resolved, NodeCanvasViewport &out);

	// Where a layout-space point shows on screen.
	core::Vector2 NodeCanvasPoint(const NodeCanvasViewport &view, core::Vector2 point);

	// Whether a layout-space rectangle shows on screen at all.
	bool NodeCanvasShows(const NodeCanvasViewport &view, const core::Rect &layout);

	// The canvas's node entities by id, built once per compile of the canvas so
	// each wire finds its ends without walking the tree. A repeated id keeps the
	// first node in tree order, as `ConnectNodePorts` does.
	class NodeCanvasIndex {
	  public:
		NodeCanvasIndex(const ecs::Store &store, ecs::Entity canvas);

		ecs::Entity Node(core::Name id) const;

		// The port of `node` with this id and direction, or null.
		ecs::Entity Port(core::Name node, core::Name port, NodePortDirection direction) const;

	  private:
		struct PortEntry {
			core::Name Id;
			NodePortDirection Direction;
			ecs::Entity Port;
		};
		struct NodeEntry {
			ecs::Entity Node;
			std::vector<PortEntry> Ports;
		};
		std::unordered_map<core::Name, NodeEntry> Nodes;
	};

	// Background grid, dots or lines, every fourth mark stronger, clipped to
	// the canvas. `style` may be null, which is a canvas saved before styles.
	void EmitNodeCanvasGrid(
		const NodeCanvas &canvas,
		const NodeCanvasStyle *style,
		const NodeCanvasViewport &view,
		ecs::Entity source,
		ecs::Entity collector,
		bool spatial,
		DrawList &out
	);

	// The points a wire is drawn along, in canvas layout space: from its
	// output port, through its waypoints, to its input port, following its
	// route. False when either end is missing or not drawn. An end on a node
	// or group a drag is moving is taken at the drag's offset.
	bool NodeCanvasLinkPath(
		const ecs::Store &store,
		const NodeCanvasIndex &index,
		ecs::Entity link,
		const std::unordered_set<ecs::Entity> &moving,
		core::Vector2 offset,
		std::vector<core::Vector2> &points
	);

	// The key on the draw commands of a wire's `+` button, so a press can be
	// told from a press on the wire.
	inline constexpr std::string_view NODE_CANVAS_INSERT_KEY = "NodeCanvasInsert";

	// Which half of the wires a pass draws: the strokes, under the nodes, or
	// their waypoints, value tags and insert buttons, over them.
	enum class NodeCanvasLinkPass : uint8_t { Wires, Furniture };

	// Every wire of the canvas along its route, coloured from port to port,
	// or its waypoints, value tags and insert button, by `pass`. Wires wholly
	// off screen emit nothing. Ports at either end of a drawn wire are added
	// to `linked`, which the port chrome reads to fill a connected dot.
	void EmitNodeCanvasLinks(
		const ecs::Store &store,
		const CompileRequest &request,
		ecs::Entity canvas,
		const NodeCanvasIndex &index,
		ecs::Entity collector,
		const NodeCanvasViewport &view,
		const std::unordered_set<ecs::Entity> &moving,
		core::Vector2 offset,
		const core::Color3 &groupTint,
		float groupOpacity,
		std::unordered_set<ecs::Entity> &linked,
		NodeCanvasLinkPass pass,
		DrawList &out
	);

	// The selection box being swept, an open dropdown, the wire being pulled,
	// the compatible-port hints and, over a refusing port, the reason. Drawn
	// after the nodes so it is on top of them.
	void EmitNodeCanvasPullOverlay(
		const ecs::Store &store,
		const CompileRequest &request,
		ecs::Entity canvas,
		ecs::Entity collector,
		const NodeCanvasViewport &view,
		DrawList &out
	);

	// A node's disabled veil, bypass route (or invalid-bypass outline),
	// selection outline, state outline, progress bar, status text, resize grip
	// and hovered-port ring. Emitted after the node's own children.
	void EmitNodeCanvasNodeOverlay(
		const ecs::Store &store,
		const CompileRequest &request,
		const std::unordered_set<ecs::Entity> &selected,
		ecs::Entity node,
		ecs::Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	);

	// A group's title along the top of its frame, in the overlay's small
	// type. Emitted before the group's nodes, so a node dragged over it covers it.
	void EmitNodeCanvasGroupTitle(
		const ecs::Store &store,
		const CompileRequest &request,
		ecs::Entity group,
		ecs::Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	);

	// Applies the canvas pan and zoom to everything emitted since `commandStart`,
	// scaling shaped text with it, and drops commands the canvas clips away.
	void TransformNodeCanvasContent(
		DrawList &out, size_t commandStart, size_t gradientStart, const NodeCanvasViewport &view
	);

	// The outline colour for a node state.
	core::Color3 NodeStateColour(NodeState state);
}
