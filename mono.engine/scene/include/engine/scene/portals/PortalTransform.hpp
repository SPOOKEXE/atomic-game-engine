#pragma once

// The map a body, camera or ray takes from one side of a portal to the other.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

namespace engine::scene {
	// A similarity from a source portal's space into its destination's: a rigid
	// placement plus a uniform scale about `Origin`. Wormhole pairs and the
	// cross-world transfer protocol carry one per crossing; for a wormhole it is
	// `destination * source^-1` with no scale.
	//
	// Four ways to apply it, because four things go through and they are not
	// the same kind of thing: a position moves and scales, a velocity or offset
	// rotates and scales, a unit direction only rotates, and a placement is a
	// position and a rotation.
	struct PortalTransform {
		// The rigid half.
		core::CFrame Frame;

		// The point the scale is about.
		core::Vector3 Origin;

		// Uniform scale, 1 for a matched pair.
		float Scale = 1.0f;

		// Where a point in this space lands in the far one.
		core::Vector3 Point(const core::Vector3 &at) const {
			return Frame.PointToWorldSpace(Origin + (at - Origin) * Scale);
		}

		// Where a direction points in the far space, keeping its length. For
		// anything that must stay unit: a ray's direction, a normal.
		core::Vector3 Rotate(const core::Vector3 &of) const {
			return Frame.VectorToWorldSpace(of);
		}

		// The same, taking the scale with it. For anything that is a length: a
		// velocity, an offset, a half-extent.
		core::Vector3 Carry(const core::Vector3 &of) const {
			return Frame.VectorToWorldSpace(of * Scale);
		}

		// Where a placement ends up: its position mapped, its rotation turned.
		core::CFrame Place(const core::CFrame &frame) const {
			return core::CFrame{Point(frame.Position), Frame.Rotation() * frame.Rotation()};
		}

		// How long a distance measured in this space is in the far one.
		float Length(float of) const {
			return of * Scale;
		}
	};
}
