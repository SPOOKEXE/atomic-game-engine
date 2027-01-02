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
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <glm/mat4x4.hpp>

#include <algorithm>
#include <cmath>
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
	// @param sizes     How many sizes the map has between one radius and twice that. Zero
	//                  has one for each texel, which suits bounds of a fixed size. For
	//                  bounds that things move in, see `DIRECTIONAL_SHADOW_SIZES`.
	// @return `Projection * View` for the light.
	glm::mat4 FitDirectionalLight(
		const core::AABB &bounds, const core::Vector3 &direction, uint32_t texels = 0, uint32_t sizes = 0
	);

	// The sizes a map of a whole world has. Another size is another raster, and with it the
	// edge of every shadow lies elsewhere. One thing that walks along the edge of a world, or
	// falls off it, would change a map with a size for each texel in every frame. With these
	// the texels are 4.5 % wider at most, and the map changes a few times in such a fall.
	constexpr uint32_t DIRECTIONAL_SHADOW_SIZES = 16;

	// How far from the eye a focused directional shadow map reaches, in studs.
	// `FitDirectionalLight` over the matching domain is a map `2 * reach` wide,
	// so a 2048 map has texels of about a tenth of a stud.
	constexpr float DIRECTIONAL_SHADOW_REACH = 96.0f;

	// The box a view's directional shadow map is fitted to.
	//
	// A whole-world fit gives a world 1200 studs across texels of 0.6 studs, which
	// is too coarse for feet to cast at all. A world whose bounding sphere is wider
	// than twice `reach` therefore gets a cube centred on the eye instead, sized so
	// the fitted map is exactly `reach` either side of it. The cube is never clipped to the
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

	// Whether a thing can darken a map of `FitDirectionalLight`: it is within the
	// map's four sides, and spans at least so many texels of it one way or the other.
	// What lies nearer the light than the map or beyond it still counts, because the
	// shadow pipeline clamps depth.
	class ShadowCasterTest {
	  public:
		// @param light  The map's view-projection, which has to be a directional one.
		// @param texels Width of the map.
		// @param least  Texels a thing must span. Zero lets any size through.
		ShadowCasterTest(const glm::mat4 &light, uint32_t texels, float least);

		bool Casts(const scene::DrawInstance &instance) const;

		// The same for a list that keeps the boxes and not the rows.
		//
		// @param radius Half the box from corner to corner.
		bool Casts(const core::CFrame &frame, const core::Vector3 &half, float radius) const {
			// The sphere around the box first, which needs no rotation. It answers for
			// nearly everything.
			if (radius * Longest < Least || !Within(Across, frame.Position, radius) ||
				!Within(Up, frame.Position, radius))
				return false;
			return std::min({half.X, half.Y, half.Z}) * Shortest >= Least || Spans(frame, half);
		}

		// Whether anything inside a box may cast into the map, of whatever size it is. A box
		// that holds one this is true of has it true as well.
		bool Reaches(const core::AABB &box) const {
			const core::Vector3 middle = (box.Minimum + box.Maximum) * 0.5f;
			const core::Vector3 half = (box.Maximum - box.Minimum) * 0.5f;
			const auto in = [&](const Axis &axis) {
				const float at = axis.Way.Dot(middle) + axis.Offset;
				const float wide = std::abs(axis.Way.X) * half.X + std::abs(axis.Way.Y) * half.Y +
								   std::abs(axis.Way.Z) * half.Z;
				// A little more, for the rounding of what is far from the middle of the world.
				return !(std::abs(at) > 1.001f + wide);
			};
			return in(Across) && in(Up);
		}

	  private:
		struct Axis {
			core::Vector3 Way;
			float Length = 0.0f, Offset = 0.0f;
		};
		// Across the map and up it, where the map is one either side of zero.
		Axis Across, Up;
		// The least half width of a thing on that scale, and the lengths of the two axes.
		float Least = 0.0f, Shortest = 0.0f, Longest = 0.0f;

		// Whether the box is wide enough along either axis.
		bool Spans(const core::CFrame &frame, const core::Vector3 &half) const;

		static bool Within(const Axis &axis, const core::Vector3 &at, float radius) {
			const float middle = axis.Way.X * at.X + axis.Way.Y * at.Y + axis.Way.Z * at.Z + axis.Offset;
			return !(std::abs(middle) > 1.0f + radius * axis.Length);
		}
	};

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
