#pragma once

// When two moving shapes first touch within a step, and where.
//
// `SweepConvexMotion` answers where a fast body must stop. This answers the
// moment a contact begins closely enough to solve it there and go on: the
// normal, the point, and paths that started at different times of the step. It
// reads both rotations, so a spinning blade is met where its edge arrives.
//
// @tier L8 · shared

#include "ShapeSupport.hpp"

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/physics/Shapes.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::physics {

	// How many distance queries one convex pair may take. A search that has not
	// closed in by then answers the last time it proved free of contact.
	inline constexpr size_t IMPACT_ADVANCES = 64;

	// The gap left between two shapes at their impact, in metres.
	inline constexpr float IMPACT_SKIN = 0.00025f;

	// Shapes no further apart than this already touch, in metres.
	inline constexpr float IMPACT_TOUCH = 0.001f;

	// How much deeper a resting contact may get before it counts as an impact,
	// in metres. It keeps a body that slides over the seams of a floor from
	// hitting the edge of the next triangle or tile.
	inline constexpr float IMPACT_SINK = 0.01f;

	// A shape carried along one segment of its step.
	struct ImpactPath {
		// Placed where the segment starts.
		ShapeInstance Shape{};

		// The point it turns about at the start, and how that point moves.
		core::Vector3 Centre{};
		core::Vector3 Linear{};
		core::Vector3 Angular{};

		// When the segment starts, in seconds into the step.
		float Start = 0.0f;

		// Its thinnest half-extent, which bounds how deep a contact may get.
		float Thinnest = 0.0f;

		core::CFrame FrameAt(float seconds) const;
		ShapeInstance At(float seconds) const;

		// The velocity of the material at a world point.
		core::Vector3 VelocityAt(const core::Vector3 &point, float seconds) const;
	};

	// One first touch.
	struct ImpactTime {
		bool Hit = false;

		// The search ran out of advances. `Seconds` is still free of contact.
		bool Unresolved = false;

		// Seconds into the step.
		float Seconds = 0.0f;

		// From the second shape toward the first, unit length.
		core::Vector3 Normal;
		core::Vector3 Position;

		// How far apart the shapes are at `Seconds`; negative when the contact
		// was one already touching that got deeper.
		float Gap = 0.0f;

		// The hull of a compound or the triangle of a mesh that met, zero for
		// any other shape.
		uint32_t PieceFirst = 0;
		uint32_t PieceSecond = 0;
	};

	// How many seconds until two balls in straight motion come close, infinity
	// when they never do. Well outside `IMPACT_TOUCH`, so a pair skipped ahead
	// to it does not read as already touching.
	//
	// @param reach The two radii together.
	float BallsMeet(const core::Vector3 &apart, const core::Vector3 &speed, float reach);

	// Everything the shape touches between two times, grown for the arc its
	// corners take between them.
	core::AABB ImpactReach(const ImpactPath &path, float begin, float end);

	// Whether both shapes have something to hit. A hull, mesh or compound whose
	// geometry was never baked has nothing, here or in the narrow phase.
	bool ImpactPossible(const ShapeInstance &first, const ShapeInstance &second);

	// Whether the pair can be searched for a time. Two meshes cannot.
	bool ImpactSupported(const ShapeInstance &first, const ShapeInstance &second);

	// What a shape already rests on, so that the next tile of a floor is not
	// taken for a wall.
	struct ImpactRest {
		static constexpr size_t MAXIMUM_SIDES = 4;

		// Toward the resting shape, and how deep it lies there.
		core::Vector3 Normals[MAXIMUM_SIDES];
		float Depths[MAXIMUM_SIDES] = {};
		size_t Count = 0;

		// Keeps one depth a side, and the deepest sides when there are too many.
		void Add(const core::Vector3 &normal, float depth);
		float Deepest() const;
	};

	// Adds each place the first shape rests in the second at `seconds`. A pair
	// that is apart or parting adds none.
	void AddRests(const ImpactPath &first, const ImpactPath &second, float seconds, ImpactRest &rest);

	// The first impact in `[begin, end]`. Compounds and meshes answer with the
	// earliest of their pieces, the lowest index on a tie.
	//
	// @param rest What the first shape rests on. A second shape that stands no
	// higher than that is a seam, and an impact with it has to be deeper.
	ImpactTime TimeOfImpact(
		const ImpactPath &first, const ImpactPath &second, float begin, float end, const ImpactRest &rest
	);

	// Where a convex shape moving in a straight line first touches one that stands
	// still, with no skin and nothing allowed for rest. Shapes whose surfaces come
	// within `FIRST_TOUCH` of each other on the way count as touching.
	//
	// A pair that already touches is the caller's to settle: one that starts inside
	// is answered at zero or not at all, by which way it goes.
	//
	// @param direction Of unit length. `Seconds` of the answer is metres along it.
	ImpactTime FirstTouch(
		const ShapeInstance &moving,
		const core::Vector3 &direction,
		float distance,
		const ShapeInstance &fixed
	);
	inline constexpr float FIRST_TOUCH = 1e-5f;

	// Where the two shapes press on each other at an impact.
	struct ImpactContacts {
		static constexpr size_t MAXIMUM_POINTS = 16;

		core::Vector3 Points[MAXIMUM_POINTS];
		size_t Count = 0;
	};

	ImpactContacts ContactsAt(const ImpactPath &first, const ImpactPath &second, const ImpactTime &impact);
}
