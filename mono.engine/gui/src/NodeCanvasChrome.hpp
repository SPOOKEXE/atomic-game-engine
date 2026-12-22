#pragma once

// The built-in look of a node canvas: the rows a node is laid out in, and what
// a node, a port and a widget draw of their own.
//
// Layout and paint both read `MeasureNodeRows`, so a port lands in the row its
// label is drawn in and a widget in the row its chrome is drawn behind. Every
// measure here is in canvas pixels; the canvas transform scales the result.

#include <engine/core/types/Rect.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/DrawList.hpp>

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace engine::gui::detail {

	// Where each band of a node sits, measured from the node's top edge.
	// A band a node does not have is negative.
	struct NodeRows {
		float Header = 0.0f;
		float SubtitleCentre = -1.0f;
		float PortsTop = 0.0f;
		size_t PortRows = 0;
		float WidgetsTop = 0.0f;
		float ProgressCentre = -1.0f;
		float FooterCentre = -1.0f;
		float Height = 0.0f;
	};

	// The bands of `node` at `size`. A `Rows` node's height comes out of its
	// content; any other node keeps `size.Y` and anchors its progress and
	// footer to the bottom edge.
	NodeRows MeasureNodeRows(const ecs::Store &store, ecs::Entity node, core::Vector2 size);

	// A widget row's height for its kind.
	float NodeCanvasWidgetHeight(NodeWidgetKind kind);

	// Lays out every `Rows` node in the store, keeps every widget's label
	// showing its value, and commits a widget edit once its field loses the
	// keyboard. Writes only what changed, so a still canvas costs a read.
	void ArrangeNodeCanvases(ecs::Store &store);

	// The body corner radius: the node's own `CornerMode`, else a `UICorner`
	// child's, else the node style's.
	float NodeCanvasNodeRadius(const ecs::Store &store, ecs::Entity node, core::Vector2 size);

	// The colour a node draws its accents in.
	core::Color3 NodeCanvasAccentOf(const ecs::Store &store, ecs::Entity node);

	// The drop shadow, and the glow a selected or running node casts. Drawn
	// before the body, so it sits behind it.
	void EmitNodeCanvasNodeBackdrop(
		const ecs::Store &store,
		const std::unordered_set<ecs::Entity> &selected,
		ecs::Entity node,
		ecs::Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	);

	// The header (icon chip, title, badge, state glyph), subtitle, progress
	// row and footer. Drawn over the body and under the node's children.
	void EmitNodeCanvasNodeChrome(
		const ecs::Store &store,
		const CompileRequest &request,
		ecs::Entity node,
		ecs::Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	);

	// A port's ring, its hollow centre when no wire reaches it, and its label
	// inside the node. Drawn after the port's own dot.
	void EmitNodeCanvasPortChrome(
		const ecs::Store &store,
		const CompileRequest &request,
		const std::unordered_set<ecs::Entity> &linked,
		ecs::Entity port,
		ecs::Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	);

	// A widget's caption, track, box, switch, swatch or chevron. Drawn under
	// the label that shows its value.
	void EmitNodeCanvasWidgetChrome(
		const ecs::Store &store,
		const CompileRequest &request,
		ecs::Entity widget,
		ecs::Entity collector,
		const Resolved &resolved,
		float zoom,
		DrawList &out
	);

	// Where a widget's value text goes inside its bounds. Empty for a toggle.
	core::Rect NodeCanvasWidgetValueRect(const NodeCanvasWidget &widget, const core::Rect &bounds);

	// One option row of a dropdown's open menu, or one swatch of a colour's
	// palette: under the widget's box, or over it when the menu would run past
	// the bottom of what the canvas shows.
	core::Rect NodeCanvasMenuRow(const ecs::Store &store, ecs::Entity widget, size_t index);

	// How many rows or swatches a widget's menu has: a dropdown's options or
	// a colour's palette.
	size_t NodeCanvasMenuCount(const NodeCanvasWidget &widget);

	// The palette colour at `index`.
	core::Color3 NodeCanvasSwatch(size_t index);

	// Where a colour widget's swatch sits: a press there opens its palette.
	core::Rect NodeCanvasSwatchRect(const core::Rect &widgetBounds);

	// An open dropdown's options, drawn over everything else on the canvas.
	void EmitNodeCanvasMenu(
		const ecs::Store &store,
		const CompileRequest &request,
		ecs::Entity collector,
		float zoom,
		DrawList &out
	);

	// The slider track of a slider widget, for the drag that sets it.
	core::Rect NodeCanvasSliderTrack(const core::Rect &bounds);

	// What a widget shows as its value when nobody is typing into it.
	std::string FormatNodeCanvasWidget(const NodeCanvasWidget &widget);

	// Takes typed text into the widget's value. False when the text does not
	// read as one, which leaves the value as it was.
	bool CommitNodeCanvasWidgetText(NodeCanvasWidget &widget, std::string_view text);

	// `value` clamped to the widget's range and snapped to its step.
	double FitNodeCanvasWidgetValue(const NodeCanvasWidget &widget, double value);

	// A dropdown's options, one per line, blanks dropped.
	std::vector<std::string_view> NodeCanvasWidgetOptions(const NodeCanvasWidget &widget);

	// Draws a built-in icon into `box`. False when `name` is not one, which
	// a caller takes to mean an image content id.
	bool EmitNodeCanvasIcon(
		DrawList &out, const DrawCommand &style, std::string_view name, const core::Rect &box, float thickness
	);
}
