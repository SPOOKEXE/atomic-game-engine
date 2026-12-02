#pragma once

// Where a directional light has to look from, and how wide.
//
// **A directional light has no position, and that is the whole problem.** The
// sun is a direction; a shadow map is a rendered image, and an image needs a
// camera. So one has to be invented - placed far enough back to see everything
// that casts, and framed tightly enough that the texels are not wasted on empty
// space.
//
// The trade is the only tuning decision here: a map fitted loosely wastes
// resolution and gives soft, blocky shadows; one fitted tightly clips casters
// that are outside the view but still shadow into it. `FitDirectionalLight`
// fits whatever box it is given; `DirectionalShadowDomain` picks that box. A
// small world is fitted whole. A large one is fitted to a fixed-size cube
// around the eye, snapped to the texel grid so the edges do not crawl.
//
// Arithmetic, so it lives in `graph` and is tested rather than looked at.
//
// @tier L9 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <glm/mat4x4.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::graph {

	// The view-projection a shadow map is rendered with.
	//
	// **Orthographic, because the light's rays are parallel.** A perspective
	// projection here would make shadows converge toward a point the sun does
	// not have, and the error grows with distance from the middle of the map -
	// which reads as shadows that are right in the centre of a scene and wrong
	// at its edges.
	//
	// The box is fitted to `bounds` in the light's own space, so a scene that is
	// long in one direction gets a map that is long in that direction rather
	// than a square one sized to its diagonal.
	//
	// @param bounds    What the light must be able to see, in world space.
	// @param direction Which way the light travels. Need not be normalised;
	//                  a zero direction yields the identity, which shadows
	//                  nothing rather than shadowing everything.
	// @param texels    Width of the shadow map. A non-zero value snaps its
	//                  light-space centre and quantises its radius so movement
	//                  below one texel cannot make the map crawl. Zero keeps an
	//                  exact fit for callers that do not own a raster target.
	// @return `Projection * View` for the light.
	glm::mat4
	FitDirectionalLight(const core::AABB &bounds, const core::Vector3 &direction, uint32_t texels = 0);

	// How far from the eye a focused directional shadow map reaches, in studs.
	// `FitDirectionalLight` over the matching domain is a map `2 * reach` wide,
	// so a 2048 map has texels of about a tenth of a stud.
	constexpr float DIRECTIONAL_SHADOW_REACH = 96.0f;

	// The box a view's directional shadow map is fitted to.
	//
	// A whole-world fit gives a world 1200 studs across texels of 0.6 studs, and
	// the shadow bias is a fixed fraction of the fitted depth range, so feet stop
	// casting at all. A world whose bounding sphere is wider than twice `reach`
	// therefore gets a cube centred on the eye instead, sized so the fitted map
	// is exactly `reach` either side of it. The cube is never clipped to the
	// world: a constant size keeps the map radius constant, and the texel snap in
	// `FitDirectionalLight` then keeps the raster still while the eye moves.
	// This is the near cascade: the renderer keeps the whole-world fit as a far
	// cascade for receivers past the cube. Casters closer to the sun than the
	// cube's near plane rely on the shadow pipeline's depth clamp.
	//
	// @param world The whole-world shadow domain.
	// @param eye   Where the view stands.
	// @param reach Half-width of the focused map.
	// @return `world` for a small world, otherwise the eye-centred cube.
	core::AABB DirectionalShadowDomain(
		const core::AABB &world, const core::Vector3 &eye, float reach = DIRECTIONAL_SHADOW_REACH
	);

	// The same, for the beam of light that gets through one hole.
	//
	// **The frustum is the aperture, and that is the whole trick.** Light does
	// not cross a portal everywhere - it crosses through the rectangle and
	// nowhere else - so a shadow map for a hole has to answer only for the
	// fragments that rectangle's beam reaches. Fitting the sides of the box to
	// the pane's own rectangle makes the map *be* the mask: anything outside the
	// beam projects outside `0..1` and the lookup already reads that as lit.
	//
	// **Fitted to the rectangle across the light and to `bounds` along it.** A
	// beam is as wide as its hole and as long as the room, and the two halves
	// come from different places: the sides are the pane, and the depth has to
	// cover every caster between the sun and the rectangle *and* every receiver
	// the beam reaches, which is the scene.
	//
	// `docs/retired/NON-EUCLIDEAN.md` Part V.3 is the derivation, and the surprising half of
	// it is which way the map goes: the near room's casters are left where they
	// are and the far-side *fragment* is mapped back, so this matrix is built in
	// the near room's own coordinates. Caster positions stay untouched, but the
	// caller must rotate the far room's light direction through that same back
	// map before passing it here.
	//
	// @param bounds    What the light must be able to see, in world space. Only
	//                  its extent along `direction` is used.
	// @param centre    The middle of the pane's rectangle.
	// @param first     One half-axis of it, as a vector.
	// @param second    The other.
	// @param direction Which way the light travels in the pane's coordinate
	//                  chart. A zero direction, or a degenerate rectangle,
	//                  yields the identity, which shadows nothing rather than
	//                  shadowing everything.
	// @return `Projection * View` for the beam.
	// @since v0.15
	glm::mat4 FitPortalLight(
		const core::AABB &bounds,
		const core::Vector3 &centre,
		const core::Vector3 &first,
		const core::Vector3 &second,
		const core::Vector3 &direction
	);

	// The box every instance in a draw list occupies.
	//
	// What `FitDirectionalLight` is fitted to. Separate because a caller may
	// have a better answer - a world's authored `WorldBounds`, say - and
	// deriving one per frame from the draw list is the fallback rather than the
	// intent.
	//
	// **A caller that also culls the same list should call `CullAndBound`
	// instead**, which is this walk and that one fused. This one stays for the
	// caller that only wants the bound: a shadow-only pass, a headless host
	// sizing a light, and the tests that pin the empty-list answer.
	//
	// @param instances The draw list.
	// @return The union of every instance's world box, or a unit box at the
	//         origin for an empty list.
	core::AABB BoundsOfAll(std::span<const scene::DrawInstance> instances);

	// `Cull` and `BoundsOfAll` over one walk of the draw list.
	//
	// **The two used to be two passes over the same span, and the bound is the
	// expensive half of both.** `BoundsOf` is three quaternion rotations and
	// nine abs-mul-adds - `benchmarks/Cull.cpp` measured nine of the seventeen
	// nanoseconds an instance at it, against eight for the six planes - so
	// deriving it twice cost more than the frustum test it was paid for. Fused,
	// the union is six float comparisons on a box the culler had already built.
	//
	// It is one function rather than a bound cached on the side because the
	// cache is the thing that goes stale: the bound is a function of `Frame`
	// and `HalfExtent`, and nothing here is told when a world changes those.
	// `ecs::ChangeChannel` is what a real cache would hang on, and it does not
	// exist yet.
	//
	// **`visible` comes out exactly as `Cull` fills it** - ascending, one entry
	// per survivor - and that is not an implementation detail. It is the order
	// the world produced, which `scene::OrderForDrawing` then keeps for the
	// opaque head so that a recording of a frame replays as that frame. A pass
	// that filled this list in any other order would be right on screen and
	// wrong on replay. Neither is the bound narrowed to the survivors: a
	// caster outside the view still shadows into it, which is why the light is
	// fitted to the whole list.
	//
	// @param instances The draw list.
	// @param frustum   The view.
	// @param visible   Filled in with indices into `instances`. Cleared first.
	// @param bounds    Set to the union of every instance's world box - the
	//                  whole list, not the survivors - or to a unit box at the
	//                  origin for an empty list.
	// @return How many are visible.
	size_t CullAndBound(
		std::span<const scene::DrawInstance> instances,
		const Frustum &frustum,
		std::vector<uint32_t> &visible,
		core::AABB &bounds
	);
}
