#pragma once

// What passes between `deform`, which decides what a cloth group does, and a
// presenting host whose graphics device solves it.
//
// A renderer that can solve cloth offers to, for one world, once a frame. While
// the offer stands, `deform` hands the groups nothing else depends on to the
// device: a `DeviceClothSheet` a group, with the steps it has taken lately. The
// sheet travels in the `MeshDeformRow` of each of its lattices, so it reaches
// the device by the path every deformer does. Where the particles went comes
// back some frames later, for the lattice's bounds and so the CPU can carry on
// from there. With no offer the CPU solves every group.
//
// Kept per world (by `Store::Identity`) outside the store: none of it is state
// of the world.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The most shapes one group meets on the device in a step.
	inline constexpr uint32_t MAXIMUM_DEVICE_CLOTH_COLLIDERS = 32;
	// Steps a sheet carries: a renderer further behind than this loses some.
	inline constexpr size_t DEVICE_CLOTH_STEPS = 8;

	// Holds two particles `Rest` apart.
	struct DeviceClothLink {
		uint32_t A = 0;
		uint32_t B = 0;
		float Rest = 0.0f;
		float Compliance = 0.0f;
		// How fast it loses its stretching speed, per second: a Spring
		// lattice's `SpringDamping`, 0 for none.
		float Damping = 0.0f;
	};

	// What a group is made of, and where it was when the device took it.
	struct DeviceClothShape {
		std::vector<core::Vector3> Positions, Previous;
		std::vector<float> InverseMasses;
		// Per particle, its row of every step's `Anchors`, or ~0.
		std::vector<uint32_t> Anchors;
		// Per particle, whether colliders push it.
		std::vector<uint8_t> Collides;
		// By colour: no two links of a colour share a particle, so a colour is
		// solved at once. `ColourEnds` has the end of each.
		std::vector<DeviceClothLink> Links;
		std::vector<uint32_t> ColourEnds;
		// From a held particle `A` to a free `B`, at most one each.
		std::vector<DeviceClothLink> Tethers;
		// With `CollisionMode` Edge, the Stretch links kept off shapes as
		// segments, by colour as `Links` are; empty otherwise.
		std::vector<DeviceClothLink> Edges;
		std::vector<uint32_t> EdgeColourEnds;
	};

	// Where one anchored particle is held in a step.
	struct DeviceClothAnchor {
		// Where the step begins and ends.
		core::Vector3 From;
		core::Vector3 Target;
		// 1 pins, less pulls; below 0, its target is gone and it holds nothing.
		float Strength = -1.0f;
	};

	// A shape as `deform::Collider` has it, its frame at the step's two ends.
	struct DeviceClothCollider {
		uint32_t Shape = 0;
		core::CFrame From;
		core::CFrame Frame;
		core::Vector3 Size;
		float Friction = 0.0f;
	};

	// One simulated step of a group.
	struct DeviceClothStep {
		// Counts up by one a step.
		uint64_t Sequence = 0;
		float Seconds = 0.0f;
		// Each goes over every link once.
		uint32_t Substeps = 1;
		core::Vector3 Gravity;
		core::Vector3 Wind;
		float WindDrag = 0.0f;
		float Damping = 1.0f;
		float Thickness = 0.0f;
		// How far the world's origin has carried the group since its `Build`.
		core::Vector3 Shift;
		std::vector<DeviceClothAnchor> Anchors;
		std::vector<DeviceClothCollider> Colliders;
	};

	// A group as the device is given it.
	struct DeviceClothSheet {
		uint64_t Group = 0;
		// Changes when `Shape`'s particles or links do, and the device then
		// starts from the shape's particles; a new `Shape` of the same build
		// only retunes its links. Never the same for two groups of one process.
		uint64_t Build = 0;
		std::shared_ptr<const DeviceClothShape> Shape;
		// The latest steps, oldest first.
		std::vector<std::shared_ptr<const DeviceClothStep>> Steps;
	};

	// A lattice's part of a sheet. Its mesh is the particles twice over, front
	// and back, then with `ShowParticles` twelve corners a particle: an
	// octahedron of `ParticleRadius` round it (+X, -X, +Y, -Y, +Z, -Z), and
	// six more on its centre.
	struct DeviceClothPart {
		std::shared_ptr<const DeviceClothSheet> Sheet;
		uint32_t First = 0;
		uint32_t Count = 0;
		float ParticleRadius = 0.0f;
	};

	// Where a group's particles were after step `Sequence`.
	struct DeviceClothReturn {
		uint64_t Group = 0;
		uint64_t Build = 0;
		uint64_t Sequence = 0;
		core::Vector3 Shift;
		std::vector<core::Vector3> Positions, Previous;
	};

	// The device's side.
	//@{
	void OfferDeviceCloth(const ecs::Store &store);
	void ReturnDeviceCloth(const ecs::Store &store, DeviceClothReturn &&moved);
	//@}

	// `deform`'s side.
	//@{
	// Whether an offer stands, counting this as a step taken since: one no
	// renderer renewed for half a second of steps has lapsed.
	bool TakeDeviceClothOffer(const ecs::Store &store);
	std::vector<DeviceClothReturn> TakeDeviceClothReturns(const ecs::Store &store);
	// Replaces what the device solves in this world, by lattice entity id.
	void SetDeviceCloth(const ecs::Store &store, std::map<uint64_t, DeviceClothPart> &&parts);
	void ForgetDeviceCloth(uint64_t storeIdentity);
	//@}

	// What the device solves in this world, by lattice entity id.
	std::map<uint64_t, DeviceClothPart> DeviceClothOf(const ecs::Store &store);
}
