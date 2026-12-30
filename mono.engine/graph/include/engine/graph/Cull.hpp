#pragma once

// Which of a world's draw instances a view can actually see.
//
// **The cheapest frame is the one that draws less.** A world of ten thousand
// parts seen through a seventy-degree field of view usually has a few hundred on
// screen, and every one of the rest costs a matrix, eighty bytes of transfer and
// a vertex-shader invocation per vertex before the rasteriser throws it away.
//
// The result is an **index list**, for the reason `scene::OrderForDrawing`
// produces one: the draw list is a `span` of something the consumer does not
// own, four bytes an instance beats moving eighty, and the two lists compose -
// cull first, order second, over the survivors.
//
// @tier L9 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::graph {

	// The world-space box a draw instance occupies.
	//
	// **`core::OrientedBoxBounds`, not a centre and the half-extent.** A rotated
	// cube reaches further on every axis than its own half-extent, and a bound
	// smaller than the shape is a part that vanishes as it turns near the screen
	// edge - the exact bug the box test is written to be conservative against,
	// arriving through the bound instead of the test.
	//
	// @param instance The instance to bound.
	// @return Its world-space box.
	core::AABB BoundsOf(const scene::DrawInstance &instance);

	// Whether a frustum may see an instance whose `BoundsOf` is `box`.
	//
	// The box of a skinned one is that of its mesh at rest, and bones move it out of that:
	// a raised arm is above it. A limb turned about any joint in the box stays within twice
	// the box's own half diagonal of its middle, so that is the room it gets.
	bool MaySee(const Frustum &frustum, const scene::DrawInstance &instance, const core::AABB &box);

	// How many pixels across a thing has to look for `cull-frustum` to keep it, where the
	// node does not say. Under this it covers one sample of the picture in five at the most.
	inline constexpr float SMALLEST_PIXELS = 0.6f;

	// How small a thing may look before a view leaves it out.
	//
	// An imported place holds a hundred thousand parts, and seen from its edge most of them
	// are smaller than a pixel: they cover no sample, or one by luck, and cost what any
	// other part costs.
	//
	// @since v0.28
	struct SmallestSeen {
		// How deep a point lies in the view: the last row of the view-projection.
		glm::vec4 Depth{0.0f};

		// The widest box left out at a depth of one, in world units. Zero leaves nothing out.
		float Width = 0.0f;

		// @param viewProjection What the view sees through.
		// @param height         How many pixels high its picture is.
		// @param pixels         What looks smaller across than this is left out. Zero or less,
		//                       or a picture of no height, leaves nothing out.
		static SmallestSeen Of(const glm::mat4 &viewProjection, float height, float pixels);

		bool operator==(const SmallestSeen &) const = default;

		// Whether a box looks smaller than the smallest one kept, by its diagonal, so from
		// no side is it larger. A box beside or behind the eye never does.
		bool LeavesOut(const core::AABB &box) const {
			const core::Vector3 middle = (box.Minimum + box.Maximum) * 0.5f;
			const float least =
				Width * (Depth.x * middle.X + Depth.y * middle.Y + Depth.z * middle.Z + Depth.w);
			return least > 0.0f && (box.Maximum - box.Minimum).MagnitudeSquared() < least * least;
		}

		// Whether every box inside `bounds` whose diagonal is at most `widest` is left out.
		bool LeavesOutAll(const core::AABB &bounds, float widest) const;
	};

	// Whether a row shows more than its box does, so that no size on screen leaves it out:
	// what glows shows through bloom, and bones, effects and its own shader may draw outside.
	bool ShowsWhenSmall(const scene::DrawInstance &instance);

	// Fills `visible` with the indices of the instances a frustum may see.
	//
	// **The ascending order of `visible` is part of the contract.** It is the
	// world's own order, and `scene::OrderForDrawing` leaves the opaque head in
	// it so that a recorded frame replays as itself. A pass that filled this
	// list in any other order would be correct on screen and wrong on replay.
	//
	// A caller that also needs the whole list's bound - the shadow fit does -
	// should call `Shadow.hpp`'s `CullAndBound` rather than this and
	// `BoundsOfAll`. Both walks derive the same `BoundsOf` per instance, and
	// that bound is the expensive half of either.
	//
	// @param instances The draw list.
	// @param frustum   The view.
	// @param visible   Filled in with indices into `instances`. Cleared first.
	// @return How many are visible.
	size_t Cull(
		std::span<const scene::DrawInstance> instances, const Frustum &frustum, std::vector<uint32_t> &visible
	);

	// Whether one rectangle is in front of one camera at all.
	//
	// **The nested capture cull, asked per pane per level.** A mirror's or a
	// portal's child camera is derived from whichever camera the tree is at, so
	// "can this pane be seen" has a new answer at every level, and answering it
	// is what stops the cost being `panes ^ depth` scene renders in a scene where
	// most panes are behind you. CodeParade's demo spends a GPU occlusion query
	// per portal per level on exactly this; this is the same question asked on
	// the CPU.
	//
	// **A rectangle rather than a draw instance**, because at depth the pane is
	// not where the draw list says it is: the sub-camera lives in the warped
	// space, and what has to be tested there is the *mapped* rectangle. The
	// caller maps it and hands over four corners' worth of description.
	//
	// **The rectangle itself, clipped in clip space.** A box around it passed
	// panes beside and behind a turned camera that no plane alone excluded. A
	// hair of slack keeps the error towards drawing, which is the direction
	// culling has to err in, since a pane wrongly dropped is a hole that goes
	// black for a frame.
	//
	// @param camera The camera's world-to-clip matrix.
	// @param centre The rectangle's middle, in world space.
	// @param first  One half-axis, so `centre ± first ± second` is the corners.
	// @param second The other.
	// @return Whether any of it may be on screen.
	// @since v0.15
	bool VisiblePane(
		const glm::mat4 &camera,
		const core::Vector3 &centre,
		const core::Vector3 &first,
		const core::Vector3 &second
	);
}
