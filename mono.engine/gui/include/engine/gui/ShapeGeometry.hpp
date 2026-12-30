#pragma once

// The one answer to where the edge of a rounded fill or an outline is.
//
// Every painter asks here: the GPU interface mesh, Studio's painter and the
// reference raster. Two of them draw triangles, so they share one tessellation.
// The raster asks for a distance instead. A second copy of this arithmetic is
// how an outline stops meeting the corner it goes round.
//
// Nothing here knows a tint, a texture or a device.
//
// @tier L7 · shared

#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/gui/DrawList.hpp>
#include <engine/gui/Enums.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::gui {

	// A filled or outlined rectangle, as a painter reads it off a `DrawCommand`.
	//
	// @since v0.27
	struct ShapeRequest {
		// The outer edge, in the units the painter draws in.
		core::Rect Bounds;

		// The radius of the outer edge.
		float Radius = 0.0f;

		// How far the band reaches inwards from `Bounds`. Zero fills the shape.
		float Thickness = 0.0f;

		// How far a rounded fill runs on under the outline round it, so the two
		// soft edges leave no seam. See `DrawCommand::Underlap`.
		float Underlap = 0.0f;

		// How the outer corners turn.
		LineJoin Join = LineJoin::Round;

		// Whether the shape is drawn at an angle. A turned edge is softened and
		// never moved onto whole pixels.
		bool Turned = false;

		// Whether straight edges go onto whole units, as an unsoftened rectangle
		// beside this one does. False where a unit is not a pixel.
		bool Snap = true;
	};

	// The two edges a request comes to.
	//
	// @since v0.27
	struct ShapeEdges {
		// The outside of the shape and the radius of its corners.
		//@{
		core::Rect Outer;
		float OuterRadius = 0.0f;
		//@}

		// The hole, read while `Hollow` is set.
		//@{
		core::Rect Inner;
		float InnerRadius = 0.0f;
		//@}

		// How both edges turn a corner.
		LineJoin Join = LineJoin::Round;

		// Whether there is a hole. A band as thick as half the shorter side has none.
		bool Hollow = false;

		// Which edges fade over a pixel. A square edge does not, so it meets the
		// unsoftened rectangle beside it exactly.
		//@{
		bool SoftOuter = false;
		bool SoftInner = false;
		//@}
	};

	// Works out both edges: the radius is held to half the shorter side, and the
	// inner radius is the outer less the thickness, which keeps a band even.
	//
	// @param request The shape.
	// @return The edges every painter draws.
	ShapeEdges ResolveShapeEdges(const ShapeRequest &request);

	// How much of the pixel centred on a point a shape covers.
	//
	// @param edges The resolved shape, in pixels.
	// @param point The pixel's centre, turned back into the shape's own space.
	// @return 0 to 1.
	float ShapeCoverage(const ShapeEdges &edges, const core::Vector2 &point);

	// How many marks a `DrawKind::Marks` command has each way.
	//
	// @since v0.28
	struct MarkCount {
		uint32_t Columns = 0;
		uint32_t Rows = 0;
	};

	// The most marks one command may ask a painter for. One that asks for more has none.
	inline constexpr uint32_t MAXIMUM_MARKS = 16384;

	// Counts the marks of a command. None for one that is malformed.
	//
	// @since v0.28
	MarkCount MarksOf(const DrawCommand &command);

	// Where one mark is, in canvas pixels.
	//
	// @since v0.28
	inline core::Rect MarkAt(const DrawCommand &command, uint32_t column, uint32_t row) {
		const core::Vector2 corner{
			command.Bounds.Min.X + static_cast<float>(column) * command.Tile.X,
			command.Bounds.Min.Y + static_cast<float>(row) * command.Tile.Y,
		};
		return {corner, {corner.X + command.Thickness, corner.Y + command.Thickness}};
	}

	// One corner of a tessellated shape.
	//
	// @since v0.27
	struct ShapeVertex {
		// Where it is.
		core::Vector2 Point;

		// How far inside the nearest softened edge it is, negative outside. It
		// runs evenly between vertices, so a painter turns it into coverage at
		// whatever size the shape reaches the screen.
		float Inside = 1.0f;
	};

	// Triangles of a tessellated shape. Kept by the caller, so a frame of shapes
	// reuses one allocation.
	//
	// @since v0.27
	struct ShapeTriangles {
		std::vector<ShapeVertex> Vertices;
		std::vector<uint32_t> Indices;

		// Empties both lists and keeps their capacity.
		void Clear();
	};

	// Appends a shape as triangles that never overlap, so a translucent one
	// blends once.
	//
	// @param edges  The resolved shape.
	// @param fringe How far past a softened edge the triangles reach, in the
	//        shape's units. Half a pixel is exact at one pixel a unit. A whole one
	//        leaves room for a surface seen from further off.
	// @param out    Appended to.
	void TessellateShape(const ShapeEdges &edges, float fringe, ShapeTriangles &out);

	// Appends a convex polygon cut where a ramp changes slope, so interpolating
	// between vertices is exact in every piece.
	//
	// @param polygon  The shape, convex, wound either way.
	// @param gradient The ramp.
	// @param out      Appended to.
	void
	SplitAtGradient(std::span<const ShapeVertex> polygon, const DrawGradient &gradient, ShapeTriangles &out);
}
