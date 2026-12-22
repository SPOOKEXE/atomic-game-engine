#pragma once

// The named sets a 2D thing's properties come in.
//
// **Roblox's names and Roblox's ordinals**, both, and the second is the half
// that is easy to get wrong. Every enum here is stored as its ordinal in a
// trivially-copied component, so the *number* is the format: an `Alignment` of
// 2 has to mean `Right` in a game file this engine wrote and in one it did not.
// Reordering any of these is a format change, and there is nothing at load time
// that could catch it - a wrongly-ordered set loads cleanly and lays everything
// out somewhere plausible.
//
// That is why the values are written out below rather than left to the
// compiler, and why `gui/tests/Enums.cpp` pins the spelling of every member in
// order. `scene/Enums.hpp` makes the same argument for `NormalId` and for the
// same reason.
//
// **They live here rather than beside the component that holds them**, which is
// `scene/Enums.hpp`'s rule restated: an enum next to one struct reads as that
// struct's private business, and the moment a second thing needs an alignment -
// a list layout, a grid layout, a text label - it is either included through a
// component header that has nothing to do with it, or copied.
//
// @tier L7 · shared

#include <cstdint>

namespace engine::gui {

	// Which axis a `UDim2`'s scale resolves against.
	//
	// The default is the obvious one - X against the parent's width, Y against
	// its height. The other two exist so a square element stays square as its
	// parent changes shape, which is what `RelativeXX` on a size means: both
	// axes resolve against the parent's *width*.
	//
	// @since v0.8
	enum class SizeConstraint : uint8_t {
		RelativeXY = 0,
		RelativeXX = 1,
		RelativeYY = 2,
	};

	// Which axes an element grows along to fit what is inside it.
	//
	// @since v0.8
	enum class AutomaticSize : uint8_t {
		None = 0,
		X = 1,
		Y = 2,
		XY = 3,
	};

	// Where the border sits relative to the element's own rectangle.
	//
	// `Outline` grows the drawn box outwards, `Inset` eats into it, `Middle`
	// straddles the edge. Three answers rather than one because the choice
	// decides whether two elements sized to touch overlap by a pixel.
	//
	// @since v0.8
	enum class BorderMode : uint8_t {
		Outline = 0,
		Middle = 1,
		Inset = 2,
	};

	// How an image fills the rectangle it is drawn into.
	//
	// `Slice` is nine-slice: the four corners keep their size, the four edges
	// stretch along one axis and the middle stretches along both - which is the
	// only one of these that needs a second rectangle (`SliceCenter`) to mean
	// anything.
	//
	// @since v0.8
	enum class ScaleType : uint8_t {
		Stretch = 0,
		Slice = 1,
		Tile = 2,
		Fit = 3,
		Crop = 4,
	};

	// How an image's texels are filtered when it is not drawn at its own size.
	//
	// `Default` is linear, which is what a photograph or an icon wants;
	// `Pixelated` is nearest, which is the only one that keeps pixel art looking
	// like pixel art rather than like a blurred photograph of pixel art.
	//
	// @since v0.18
	enum class ResampleMode : uint8_t {
		Default = 0,
		Pixelated = 1,
	};

	// Horizontal placement of text inside its element.
	//
	// @since v0.8
	enum class TextXAlignment : uint8_t {
		Left = 0,
		Center = 1,
		Right = 2,
	};

	// Vertical placement of text inside its element.
	//
	// **`Top` is 0 and `Center` is 1**, which is not the same order as
	// `TextXAlignment`'s. That is Roblox's numbering and it is kept rather than
	// tidied, because the ordinal is the format - see this file's opening.
	//
	// @since v0.8
	enum class TextYAlignment : uint8_t {
		Top = 0,
		Center = 1,
		Bottom = 2,
	};

	// What happens to text too long for its element.
	//
	// @since v0.8
	enum class TextTruncate : uint8_t {
		None = 0,
		AtEnd = 1,
	};

	// The base direction of a text paragraph.
	//
	// `Automatic` takes it from the first strong character, by the Unicode
	// bidirectional algorithm. Described as Roblox's `Auto`.
	//
	// @since v0.27
	enum class TextDirection : uint8_t {
		Automatic = 0,
		LeftToRight = 1,
		RightToLeft = 2,
	};

	// What the local viewer's pointer is doing to an element.
	//
	// @since v0.27
	enum class GuiState : uint8_t {
		Idle = 0,
		Hover = 1,
		Press = 2,
		NonInteractable = 3,
	};

	// The value representation an authored localized label argument carries.
	//
	// This is deliberately distinct from a property type. A localized message
	// accepts only the three forms the formatter can format deterministically.
	//
	// @since v0.25
	enum class LocalizedArgumentType : uint8_t {
		String = 0,
		Number = 1,
		Date = 2,
	};

	// The typeface a label asks for, by role.
	//
	// **By role and not by family**, which is `ui/Fonts.hpp`'s rule one module
	// over: swapping what `Code` looks like is a line in one table rather than a
	// search. The four here are the four faces already vendored for Dear ImGui,
	// because the atlas is shared - a second rasteriser over the same four files
	// would be two answers to what a glyph looks like.
	//
	// @since v0.8
	enum class FontFace : uint8_t {
		Regular = 0,
		Bold = 1,
		Italic = 2,
		Code = 3,
	};

	// Which way a list layout stacks its children.
	//
	// @since v0.8
	enum class FillDirection : uint8_t {
		Horizontal = 0,
		Vertical = 1,
	};

	// Where a layout puts its content along the horizontal axis.
	//
	// @since v0.8
	enum class HorizontalAlignment : uint8_t {
		Left = 0,
		Center = 1,
		Right = 2,
	};

	// Where a layout puts its content along the vertical axis.
	//
	// @since v0.8
	enum class VerticalAlignment : uint8_t {
		Top = 0,
		Center = 1,
		Bottom = 2,
	};

	// What order a layout visits its children in.
	//
	// @since v0.8
	enum class SortOrder : uint8_t {
		Name = 0,
		Custom = 1,
		LayoutOrder = 2,
	};

	// Which corner a grid layout fills from.
	//
	// @since v0.8
	enum class StartCorner : uint8_t {
		TopLeft = 0,
		TopRight = 1,
		BottomLeft = 2,
		BottomRight = 3,
	};

	// Which of an aspect ratio constraint's extents is the one that is obeyed.
	//
	// @since v0.8
	enum class AspectType : uint8_t {
		FitWithinMaxSize = 0,
		ScaleWithParentSize = 1,
	};

	// Which axis an aspect ratio constraint derives the other from.
	//
	// @since v0.8
	enum class DominantAxis : uint8_t {
		Width = 0,
		Height = 1,
	};

	// Which axes a scrolling frame may be scrolled along.
	//
	// @since v0.8
	enum class ScrollingDirection : uint8_t {
		X = 1,
		Y = 2,
		XY = 3,
	};

	// Which end of a node wire a port owns. A connection always starts at an
	// output and ends at an input, so one enum makes invalid directions a
	// refusal at the graph boundary instead of a renderer special case.
	//
	// @since v0.23
	enum class NodePortDirection : uint8_t {
		Input = 0,
		Output = 1,
	};

	// How a node behaves when its evaluator is not used. `Enabled` is separate:
	// disabling a node is execution policy, while `Bypass` names the compatible
	// input and output the graph runtime should pass through.
	//
	// @since v0.23
	enum class NodeBypassMode : uint8_t {
		None = 0,
		Bypass = 1,
	};

	// Which edge an automatically-positioned terminal occupies. Connection role
	// remains `NodePortDirection`; an edge is presentation only and must never
	// change whether a port may be linked.
	//
	// `Rows` layout reads only `Bottom`: every other edge puts the port on its
	// direction's side, inputs left and outputs right.
	//
	// @since v0.23
	enum class NodePortEdge : uint8_t {
		Top = 0,
		Bottom = 1,
		Corner = 2,
		Left = 3,
		Right = 4,
	};

	// How a node places its ports that do not have manually-authored
	// positions. `Separate` spreads input ports across their requested edge,
	// and `Squash` packs them from that edge's first corner.
	//
	// `Rows` is the node editor arrangement: header, subtitle, one row per
	// port pair with inputs on the left and outputs on the right, one row per
	// widget, progress and footer. It places every port and widget each layout
	// and grows the node to fit, so a node made by hand needs no positions.
	//
	// @since v0.23
	enum class InputPortLayout : uint8_t {
		Manual = 0,
		Separate = 1,
		Squash = 2,
		Rows = 3,
	};

	// The dot a node port draws.
	//
	// @since v0.26
	enum class NodePortShape : uint8_t {
		Circle = 0,
		Square = 1,
		Diamond = 2,
	};

	// How a wire travels between its ends and through its waypoints.
	//
	// @since v0.26
	enum class NodeLinkRoute : uint8_t {
		Bezier = 0,
		Straight = 1,
		Orthogonal = 2,
	};

	// What a `NodeCanvasWidget` edits and how it draws.
	//
	// `Number`, `Text` and `Color` are typed into; `Slider` and `Number` are
	// also dragged; `Toggle` flips on a click; `Dropdown` opens its options.
	// `Step` is a read-only row of a node's work: a dot coloured by `Value`
	// (0 pending, 1 running, 2 done, 3 failed), `Caption` and `Text` as a note.
	// `Image` is a thumbnail of the content id in `Text`, `Caption` its badge
	// (such as a resolution), and `Value` its height when above zero.
	// A colour's swatch opens a palette; its hex can be typed.
	//
	// @since v0.26
	enum class NodeWidgetKind : uint8_t {
		Slider = 0,
		Number = 1,
		Toggle = 2,
		Dropdown = 3,
		Text = 4,
		Color = 5,
		Step = 6,
		Image = 7,
	};

	// What a node canvas draws as its background grid.
	//
	// @since v0.26
	enum class NodeGridStyle : uint8_t {
		Lines = 0,
		Dots = 1,
	};

	// How a group derives its rectangle from the nodes it directly contains.
	//
	// `AroundEdge` preserves an authored margin around the outermost nodes.
	// `SmallestSpace` removes that margin, which is useful when a graph editor
	// is compacting an automatically-made group.
	//
	// @since v0.23
	enum class NodeGroupLayout : uint8_t {
		Manual = 0,
		AroundEdge = 1,
		SmallestSpace = 2,
	};

	// What a node's work last did, drawn by its canvas as the outline colour.
	// `Idle` draws no state outline, so an author's own border shows.
	//
	// @since v0.26
	enum class NodeState : uint8_t {
		Idle = 0,
		Running = 1,
		Succeeded = 2,
		Warning = 3,
		Failed = 4,
		Bypassed = 5,
	};

	// Whether a scrolling frame lets a drag pull the canvas past its end.
	//
	// All three members are consumed by the input router and spring motion.
	// `Scrolling::Elastic` states when each one permits overscroll.
	//
	// @since v0.18
	enum class ElasticBehavior : uint8_t {
		WhenScrollable = 0,
		Always = 1,
		Never = 2,
	};

	// Whether a scrolling frame's bar eats into the room its content gets.
	//
	// `None` draws the bar over the content, `ScrollBar` reserves the strip only
	// while a bar is showing, and `Always` reserves it whether or not one is -
	// which is what stops a list jumping sideways the moment it grows past the
	// frame.
	//
	// @since v0.18
	enum class ScrollBarInset : uint8_t {
		None = 0,
		ScrollBar = 1,
		Always = 2,
	};

	// Which side of a scrolling frame the vertical bar sits on.
	//
	// @since v0.18
	enum class BarPosition : uint8_t {
		Right = 0,
		Left = 1,
	};

	// What a `UIStroke` outlines.
	//
	// `Border` draws around the element's own rectangle. `Contextual` draws
	// around whatever the element's *content* is - which on a text element means
	// around the glyphs, and on everything else is the rectangle again. That is
	// Roblox's rule and it is the reason the set is not a boolean: a stroke on a
	// `TextLabel` is almost always meant for the letters.
	//
	// @since v0.18
	enum class StrokeMode : uint8_t {
		Contextual = 0,
		Border = 1,
	};

	// How a `UIStroke` turns the square corners of the element it outlines.
	//
	// The inner edge follows the element. `Round` gives the outer edge an arc as
	// wide as the stroke, `Bevel` cuts straight across that arc and `Miter`
	// leaves the corner sharp. An element a `UICorner` rounds has no corner to
	// turn, so its stroke follows the arc whichever is set.
	//
	// @since v0.17
	enum class LineJoin : uint8_t {
		Round = 0,
		Bevel = 1,
		Miter = 2,
	};

	// Whether a `UIStroke`'s thickness is pixels or a fraction of what it is on.
	//
	// `ScaledSize` measures against the smaller of the element's two sides, and
	// against the text size when the stroke is outlining glyphs - Roblox's rule.
	// It is what keeps an outline in proportion on an element sized in `Scale`,
	// where a fixed pixel thickness is hairline on one screen and a slab on the
	// next.
	//
	// @since v0.17
	enum class StrokeSizing : uint8_t {
		FixedSize = 0,
		ScaledSize = 1,
	};

	// What a drag does to the element it is attached to.
	//
	// **Five members because five is the format**, and three of them do
	// something here. `TranslateLineOrPlane` is Roblox's "a line if an axis was
	// set, a plane otherwise" and is exactly that; `Scriptable` moves nothing and
	// leaves a script to read the events and decide, which is what the name says
	// and is a complete implementation of it.
	//
	// @since v0.18
	enum class DragStyle : uint8_t {
		TranslatePlane = 0,
		TranslateLine = 1,
		TranslateLineOrPlane = 2,
		Rotate = 3,
		Scriptable = 4,
	};

	// Which half of a `UDim2` a drag writes.
	//
	// `Offset` moves the element in pixels and `Scale` in fractions of its
	// parent, which is the difference between a panel that stays put as a window
	// resizes and one that moves with it. The two `Custom` members write nothing
	// and hand the drag to a script, which is Roblox's meaning of the word.
	//
	// @since v0.18
	enum class DragResponse : uint8_t {
		Offset = 0,
		Scale = 1,
		CustomOffset = 2,
		CustomScale = 3,
	};

	// How a list layout distributes spare room along one axis.
	//
	// Roblox's `UIFlexAlignment`, and it is asked twice per layout - once per
	// axis - so which axis it governs is the property's business
	// (`HorizontalFlex`, `VerticalFlex`) rather than the set's. On the fill
	// axis `Fill` grows the children and the spacing members spread them; on
	// the cross axis `Fill` stretches lines and the spacing members spread
	// them, which is CSS's `justify-content`/`align-content` pair under one
	// name.
	//
	// @since v0.17
	enum class FlexAlignment : uint8_t {
		None = 0,
		Fill = 1,
		SpaceAround = 2,
		SpaceBetween = 3,
		SpaceEvenly = 4,
	};

	// Where a child sits across its own line, in a wrapped or flexed list.
	//
	// `Automatic` defers to the layout's cross-axis alignment - unless the
	// cross axis is flexed at all, in which case Roblox stretches, and so does
	// this engine.
	//
	// @since v0.17
	enum class ItemLineAlignment : uint8_t {
		Automatic = 0,
		Start = 1,
		Center = 2,
		End = 3,
		Stretch = 4,
	};

	// How one child trades size for spare room in a flexed list.
	//
	// Roblox's `UIFlexMode`. The first four are fixed grow:shrink ratios -
	// `Grow` is 1:0, `Shrink` 0:1, `Fill` 1:1 - and `Custom` reads the two
	// ratio fields beside it on `FlexItem`.
	//
	// @since v0.17
	enum class FlexMode : uint8_t {
		None = 0,
		Grow = 1,
		Shrink = 2,
		Fill = 3,
		Custom = 4,
	};

	// Which edges an element holds back by itself.
	//
	// @since v0.27
	enum class PaddingMode : uint8_t {
		// No padding of its own; a `UIPadding` child counts.
		None = 0,
		// One amount on all four edges.
		All = 1,
		// Each edge has its own amount.
		Sides = 2,
	};

	// How an element places its own children without a layout child.
	//
	// @since v0.27
	enum class ArrangeMode : uint8_t {
		// Children place themselves, or a layout child places them.
		None = 0,
		// One below the other.
		Vertical = 1,
		// One beside the other.
		Horizontal = 2,
		// Cells of one size, wrapped into rows or columns.
		Grid = 3,
	};

	// How an element keeps its width to height ratio.
	//
	// @since v0.27
	enum class AspectMode : uint8_t {
		// No ratio of its own; a `UIAspectRatioConstraint` child counts.
		None = 0,
		// The largest box of that ratio inside the authored size.
		Fit = 1,
		// The parent's size on the dominant axis decides the other.
		FillParent = 2,
	};

	// Which ends of an element's size are limited.
	//
	// @since v0.27
	enum class SizeLimitMode : uint8_t {
		// No limit of its own; a `UISizeConstraint` child counts.
		None = 0,
		// Never smaller than the least size.
		Minimum = 1,
		// Never larger than the largest size.
		Maximum = 2,
		// Both.
		Range = 3,
	};

	// How an element's corners are drawn.
	//
	// @since v0.27
	enum class CornerMode : uint8_t {
		// Square, or what a `UICorner` child says.
		None = 0,
		// An authored radius.
		Rounded = 1,
		// Half the shorter side.
		Pill = 2,
	};

	// What an element's own outline goes around.
	//
	// @since v0.27
	enum class OutlineMode : uint8_t {
		// No outline of its own; `UIStroke` children still draw.
		None = 0,
		// The element's box.
		Border = 1,
		// The glyphs, or the box of an element with no text.
		Text = 2,
	};

	// What a label does with text longer than its box.
	//
	// @since v0.27
	enum class TextFitMode : uint8_t {
		// One line at the authored size.
		Overflow = 0,
		// Further lines at the authored size.
		Wrap = 1,
		// Further lines, and a smaller size until it fits.
		Scale = 2,
	};

	// Whether a layer collector's `ZIndex` values are compared across the whole
	// collector or only among siblings.
	//
	// `Sibling` is Roblox's modern default and the one this engine implements:
	// a child is drawn after its parent whatever its `ZIndex`, and `ZIndex`
	// orders siblings. `Global` is the legacy behaviour where the number is
	// compared across the whole tree.
	//
	// @since v0.8
	enum class ZIndexBehavior : uint8_t {
		Global = 0,
		Sibling = 1,
	};

	// Which part of the screen a `ScreenGui` covers, Roblox's `Enum.ScreenInsets`.
	//
	// The engine draws no bar of its own, so `DeviceSafeInsets` and
	// `CoreUISafeInsets` differ only where a host reserves one
	// (`DisplayProfile::TopInset`) or an overlay such as a keyboard covers an edge.
	//
	// @since v0.27
	enum class ScreenInsets : uint8_t {
		// The whole screen, under cutouts and rounded corners.
		None = 0,
		// Clear of the device's own cutouts.
		DeviceSafeInsets = 1,
		// Clear of those and of everything the host covers. The default.
		CoreUISafeInsets = 2,
		// The strip along the safe area's top where a top bar sits.
		TopbarSafeInsets = 3,
	};

	// Whether a `ScreenGui` hides the strips beside a screen's cutouts, Roblox's
	// `Enum.SafeAreaCompatibility`.
	//
	// @since v0.27
	enum class SafeAreaCompatibility : uint8_t {
		// Every element draws where it is laid out.
		None = 0,
		// An element covering the device's safe area draws its background, image or
		// video over the whole screen. Its size and its children stay where they are.
		FullscreenExtension = 1,
	};

	// How a collector's authored reference canvas reaches its presentation area.
	// `Stretch` preserves the existing independent X and Y scaling; the other
	// policies retain aspect ratio except `None`, which presents authored pixels
	// one for one.
	enum class CollectorScaleMode : uint8_t {
		Stretch = 0,
		Fit = 1,
		Fill = 2,
		Integer = 3,
		None = 4,
	};

	// How a surface gui decides how many pixels of canvas it has.
	//
	// @since v0.8
	enum class SurfaceSizingMode : uint8_t {
		FixedSize = 0,
		PixelsPerStud = 1,
	};

	// When a ViewportFrame asks its retained scene target for new pixels.
	//
	// The ordinal is authored data. Keep these values explicit so a saved
	// `Manual` frame cannot become an every-frame render after a later edit.
	//
	// @since v0.23
	enum class ViewportUpdateMode : uint8_t {
		OnChange = 0,
		EveryFrame = 1,
		FixedRate = 2,
		Manual = 3,
	};

	// Whether a `Highlight` draws over the world or is hidden by what stands in
	// front of its adornee.
	//
	// Roblox's `HighlightDepthMode`, in Roblox's order. The ordinal is stored in
	// `Highlight::DepthMode`, so it is the save format.
	enum class HighlightDepthMode : uint8_t {
		AlwaysOnTop = 0,
		Occluded = 1,
	};

	// A face of a box, for a surface gui.
	//
	// **The same six names in the same six positions as `scene::NormalId`**,
	// and this is a deliberate second declaration rather than an edge from
	// `gui` to `scene`. Both are L7 and neither may depend on the other; a UI
	// tree that had to link the 3D component set to say which face it is on
	// would be the inversion `scene/AGENTS.md` refuses in the other direction.
	//
	// `ecs::EnumTable` takes a second declaration of an existing member as
	// agreement rather than conflict, so both modules registering `NormalId`
	// is legal - and it is legal precisely as long as the *orders* match, since
	// the ordinal is what a game file carries. `gui/tests/Enums.cpp` pins this
	// list; `scene/tests/Enums.cpp` pins the other. Two tests holding one order
	// is the arrangement this repository already uses for `DefaultMaterial`.
	//
	// @since v0.8
	enum class Face : uint8_t {
		Right = 0,
		Top = 1,
		Back = 2,
		Left = 3,
		Bottom = 4,
		Front = 5,
	};

	// The member name of a value, for a registration or a log.
	//
	// **Every one of these round-trips**, unlike `scene`'s pair that are for
	// logs only: the class registration builds each enum's member list by
	// walking the range and calling these, so a name here is the name a script
	// spells and a game file carries. That is what makes the list one
	// declaration instead of two that agree until they do not.
	//@{
	const char *Describe(SizeConstraint value);
	const char *Describe(AutomaticSize value);
	const char *Describe(BorderMode value);
	const char *Describe(ScaleType value);
	const char *Describe(ResampleMode value);
	const char *Describe(TextXAlignment value);
	const char *Describe(TextYAlignment value);
	const char *Describe(TextTruncate value);
	const char *Describe(TextDirection value);
	const char *Describe(GuiState value);
	const char *Describe(LocalizedArgumentType value);
	const char *Describe(FontFace value);
	const char *Describe(FillDirection value);
	const char *Describe(HorizontalAlignment value);
	const char *Describe(VerticalAlignment value);
	const char *Describe(SortOrder value);
	const char *Describe(StartCorner value);
	const char *Describe(AspectType value);
	const char *Describe(DominantAxis value);
	const char *Describe(ScrollingDirection value);
	const char *Describe(NodePortDirection value);
	const char *Describe(NodeBypassMode value);
	const char *Describe(NodePortEdge value);
	const char *Describe(InputPortLayout value);
	const char *Describe(NodeGroupLayout value);
	const char *Describe(NodeState value);
	const char *Describe(NodePortShape value);
	const char *Describe(NodeLinkRoute value);
	const char *Describe(NodeWidgetKind value);
	const char *Describe(NodeGridStyle value);
	const char *Describe(StrokeMode value);

	// **No nested `//@{` here, and that is not a style choice.** Doxygen's member
	// groups do not nest: an inner `//@}` closes the outer one, so a group
	// around the v0.17 pair silently ended the group this whole list is in and
	// left every overload below it undocumented.
	//
	// @since v0.17
	const char *Describe(LineJoin value);
	const char *Describe(StrokeSizing value);

	const char *Describe(DragStyle value);
	const char *Describe(DragResponse value);
	const char *Describe(ElasticBehavior value);
	const char *Describe(ScrollBarInset value);
	const char *Describe(BarPosition value);
	const char *Describe(FlexAlignment value);
	const char *Describe(ItemLineAlignment value);
	const char *Describe(FlexMode value);
	const char *Describe(PaddingMode value);
	const char *Describe(ArrangeMode value);
	const char *Describe(AspectMode value);
	const char *Describe(SizeLimitMode value);
	const char *Describe(CornerMode value);
	const char *Describe(OutlineMode value);
	const char *Describe(TextFitMode value);
	const char *Describe(ZIndexBehavior value);
	const char *Describe(ScreenInsets value);
	const char *Describe(SafeAreaCompatibility value);
	const char *Describe(CollectorScaleMode value);
	const char *Describe(SurfaceSizingMode value);
	const char *Describe(ViewportUpdateMode value);
	const char *Describe(Face value);
	const char *Describe(HighlightDepthMode value);
	//@}
}
