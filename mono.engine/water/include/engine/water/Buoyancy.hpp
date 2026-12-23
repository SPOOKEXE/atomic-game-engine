#pragma once

// How hard water pushes a body.
//
// A shape is cut into a few cells. Each cell under the surface holds up its share
// of the shape's volume, and a cell the surface crosses holds up the part below
// it, so the push changes smoothly as a body bobs. Drag pulls the body toward the
// motion of the water its wet cells sit in.
//
// Both are integrated implicitly: the change of motion takes into account that a
// rising body loses push and a slowing body loses drag. A box light enough to be
// thrown out of the water by an explicit step settles instead, and nothing here
// adds energy.
//
// @tier L9 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/Components.hpp>
#include <engine/water/WaterField.hpp>

#include <span>
#include <vector>

namespace engine::scene {
	class ColliderShapes;
}

namespace engine::water {
	// One cell of a shape, in the shape's frame.
	struct FloatCell {
		core::Vector3 Centre;
		core::Vector3 HalfSize;
		// Cubic metres of the shape inside it.
		float Volume = 0.0f;
	};

	// The cells of a collider, which together hold exactly the volume
	// `scene::VolumeOf` gives it.
	//
	// @param shapes The world's baked shapes, placed as their parts draw them.
	// @param owner  The part, or null for a collider that is no part's.
	void CutIntoCells(
		const scene::Collider &collider,
		const scene::ColliderShapes &shapes,
		ecs::Entity owner,
		std::vector<FloatCell> &cells
	);

	// What the water does to one part, summed over its cells.
	struct WetPart {
		// The volume the shape has, and the volume of it under water, in cubic
		// metres.
		//@{
		float Volume = 0.0f;
		float Submerged = 0.0f;
		//@}
		// Middle of the submerged volume, in world metres.
		core::Vector3 Centre;
		// The mean motion of the water in it.
		core::Vector3 WaterVelocity;
		// Kilograms of water pushed aside.
		float DisplacedMass = 0.0f;
		// The area the surface cuts, and its second moments about the X and Z
		// axes through `Centre`, times density: what the push loses per metre
		// of rise and per radian of tilt, before gravity.
		//@{
		float SurfaceArea = 0.0f;
		float RollMoment = 0.0f;
		float PitchMoment = 0.0f;
		//@}
		// World Y of the surface over the part's middle, and the body of water.
		//@{
		float SurfaceY = 0.0f;
		ecs::Entity Body;
		//@}
	};

	// Lays a part's cells in the water. Zero `Submerged` when it is dry.
	//
	// @param cells From `CutIntoCells`.
	[[nodiscard]] WetPart
	Submerge(const WaterField &field, const core::CFrame &frame, std::span<const FloatCell> cells);

	// Square metres a part shows the water, seen along `direction` (unit).
	[[nodiscard]] float
	FrontalArea(const scene::Collider &collider, const core::CFrame &frame, const core::Vector3 &direction);

	// Everything the water does to one moving body, added up over its parts.
	struct WaterLoad {
		// Newtons up, and their moment about the body's centre of mass.
		//@{
		float Lift = 0.0f;
		core::Vector3 LiftMoment;
		//@}
		// Newtons per metre of rise, and newton metres per radian about X and Z.
		//@{
		float Stiffness = 0.0f;
		float RollStiffness = 0.0f;
		float PitchStiffness = 0.0f;
		//@}
		// Kilograms a second: drag over relative speed.
		float Drag = 0.0f;
		// Where drag acts, from the centre of mass, and the water's motion there.
		//@{
		core::Vector3 DragArm;
		core::Vector3 WaterVelocity;
		//@}
		// Share of the spin lost per second.
		float SpinDrag = 0.0f;
	};

	// A change of motion.
	struct MotionChange {
		core::Vector3 Linear;
		core::Vector3 Angular;
	};

	// What `load` does over `seconds` to a body of `mass` moving at `linear` and
	// spinning at `angular`, weight of this step already in `linear`.
	//
	// @param inverseInertia The body's inverse inertia tensor in world axes: xx,
	//                       yy, zz, xy, xz, yz.
	[[nodiscard]] MotionChange IntegrateLoad(
		const WaterLoad &load,
		float mass,
		const float (&inverseInertia)[6],
		const core::Vector3 &linear,
		const core::Vector3 &angular,
		float seconds
	);
}
