#pragma once

// What traversal needs beyond the rider step: where a moving point is
// captured, the solid frame around a doorway's opening, and the orientation a
// rider carries through the throat.
//
// Capture. A thick mouth (sphere, cylinder, torus, thick box or prism) captures
// a point anywhere the surface stops being flat: within Softness of the shape.
// A thin mouth (a doorway: Disc always, Box and Prism when their Z half depth
// is at most a quarter of the opening's smaller half size) captures only
// through its opening: inside the opening outline in XY and within the slab
// |z| <= Z + Softness. Everything else near a doorway is its frame.
//
// Frame. A doorway's frame is a band of solid boxes around the opening outline,
// from FrameClearance outside the outline outward by FrameWidth, as thick as
// the capture slab. It covers the rim blend except that clearance, so no body
// can reach bent space except through the opening or by skimming the outline.
// The clearance keeps the frame's inner faces off a floor, wall or ceiling
// flush with the opening's edge: a body resting on such a floor sits a
// millimetre or so into it, and a frame face flush with the floor would stop
// it at the doorway. Disc frames are FRAME_DISC_PIECES boxes on the
// outline's chords (the opening is the inscribed polygon), Box frames four,
// Prism frames three. The caller places them in each world through its mouth.
//
// Orientation. A rider carries three tangent axes, the images of the entry
// mouth's local X, Y and Z. They are re-projected onto the tangent space and
// re-orthonormalised after every substep (first-order parallel transport), so
// on a flat sheet their XYZ parts are the rotation the throat applied.
//
// @tier L2 · shared

#include <engine/wormhole/Rider.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <span>

namespace engine::wormhole {

	// The reflection side B's chart applies to mouth B's frame: world on side B
	// is `FrameB * (ChartReflection * p)`. Crossing the surface reverses the
	// tangent space's orientation, and this reflection undoes it, so a trip is
	// a proper rotation. Every shape reflects across its mouth plane (Z), so a
	// pair with two equal frames is a straight pass along Z and keeps up up.
	// A sphere entered from the side (X or Y) sends the rider back out of the
	// same side of B: reflecting through the centre instead would pass every
	// direction straight, but turns the view through it upside down.
	Double3 ChartReflection(ShapeKind kind);

	// Boxes in a disc frame.
	inline constexpr size_t FRAME_DISC_PIECES = 16;
	// The most frame boxes any shape has.
	inline constexpr size_t MAX_FRAME_PIECES = FRAME_DISC_PIECES;

	// Whether the shape is a doorway with an opening and a frame.
	bool IsThinShape(const WormholeShape &shape);
	// Signed distance to the capture region (negative inside). A lower bound of
	// the Euclidean distance, so it can be sphere traced.
	double CaptureDistance(const WormholeShape &shape, Double3 point);
	// The fraction along the segment where it first enters the capture region,
	// 0 when `from` is already inside, empty when it never does.
	std::optional<double> FirstCapture(const WormholeShape &shape, Double3 from, Double3 to);

	// The most a doorway frame box reaches along the mouth normal from the
	// doorway plane, unless the capture slab is deeper.
	inline constexpr double FRAME_MAXIMUM_HALF_DEPTH = 0.5;
	// How far a doorway's frame reaches out from its inner faces.
	double FrameWidth(const WormholeShape &shape);
	// The gap between the opening outline and the frame's inner faces: 1 cm, or
	// a tenth of the opening's inradius for a smaller opening.
	double FrameClearance(const WormholeShape &shape);
	// One frame box in mouth-local coordinates, turned by TurnZ radians about Z.
	struct FramePiece {
		Double3 Centre;
		Double3 HalfExtent;
		double TurnZ = 0.0;
	};
	// Writes a doorway's frame boxes. Zero for thick shapes.
	size_t FramePieces(const WormholeShape &shape, std::span<FramePiece, MAX_FRAME_PIECES> out);

	// Three tangent axes a rider carries: the images of its entry mouth's local axes.
	struct RiderAxes {
		std::array<Double4, 3> Axes{
			Double4{1.0, 0.0, 0.0, 0.0}, Double4{0.0, 1.0, 0.0, 0.0}, Double4{0.0, 0.0, 1.0, 0.0}
		};
	};
	// Projects the axes onto the tangent space at `state` and re-orthonormalises them.
	void TransportAxes(const WormholeShape &shape, const SurfaceState &state, RiderAxes &axes);
	// A mouth-local 3D vector carried onto the surface through the axes.
	Double4 AlongAxes(const RiderAxes &axes, Double3 local);
	// The 3x3 rotation (columns) the axes' XYZ parts describe once on a flat
	// sheet: where the entry mouth's X, Y and Z ended up, orthonormalised. Its
	// determinant is -1 after a trip to the other sheet (the surface's parity),
	// which the caller's side B chart reflection cancels.
	std::array<Double3, 3> AxesRotation(const RiderAxes &axes);

	// Smallest scale a rider is drawn at, so its draw never degenerates.
	inline constexpr double MINIMUM_APPARENT_SCALE = 0.02;
	// How big an observer outside the mouth sees a rider at `point`, against its
	// real size: |w| over the effective depth, so 1 on and beyond a flat sheet,
	// shrinking monotonically toward the throat centre, floored at
	// MINIMUM_APPARENT_SCALE. The caller scales the rider's draw about the
	// centre of the mouth on its side (`SideOf`) by this, so a body sinks into
	// the throat as it shrinks and is drawn once, never at both mouths.
	double ApparentScale(const WormholeShape &shape, Double4 point);

	// Points the rider along `wanted` projected onto the tangent space. False,
	// with the rider unchanged, when `wanted` is normal to the surface.
	bool SteerRider(const WormholeShape &shape, WormholeRider &rider, Double4 wanted);
	// Advances a rider by `seconds`, transporting `axes` after every substep.
	// MarchSettings bound the substep length; MaximumSteps caps substeps per call.
	// A rider with zero speed does not move. It leaves as soon as it is on a flat
	// sheet outside the capture region, rather than at the lens radius: from there
	// physics carries it, and the segment test captures it again if it turns round.
	RiderStep AdvanceOrientedRider(
		const WormholeShape &shape,
		WormholeRider &rider,
		RiderAxes &axes,
		double seconds,
		const MarchSettings &settings
	);
}
