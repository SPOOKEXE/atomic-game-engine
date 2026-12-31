#pragma once

// One look drawn at a great many places, from one instance.
//
//     InstancePoint point;
//     point.Position = {0, 1, 0};
//     SetInstancePoints(store, group, {point});
//
// An `InstanceGroup` holds packed points: a place, a turn, a size, a colour and
// which mesh. Its `InstanceMesh` children say what stands there, each through a
// `Template`, an ordinary part that may live in storage. So a mesh has all a part
// has: its materials, its shader, its levels of detail and its shadow.
//
// The points are 48 bytes each with no entity of their own. The renderer keeps
// them on the device and writes the part's own instance rows from them there, so
// a group costs a few draws however many points it has. Nothing here collides.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Bytes of one point, in a script's buffer, in a file, on the wire and on the device.
	inline constexpr size_t INSTANCE_POINT_BYTES = 48;
	// The most points one group holds.
	inline constexpr size_t MAX_INSTANCE_POINTS = size_t(1) << 20;
	// Points that are copied and uploaded together, so changing a few in a large
	// group touches little.
	inline constexpr size_t INSTANCE_BLOCK_POINTS = 4096;
	// The most meshes one group draws.
	inline constexpr size_t MAX_INSTANCE_MESHES = 32;
	// `InstancePoint::Mesh` of a point that is not drawn.
	inline constexpr uint32_t HIDDEN_INSTANCE_POINT = 0xFFFFFFFFu;

	// One place. A point of nought but a position is a whole one, so a script need
	// write no more of a fresh buffer.
	struct InstancePoint {
		// Metres, in the group's frame.
		core::Vector3 Position;
		// The x, y and z of a unit quaternion whose w is not negative.
		core::Vector3 Turn;
		// Multiplies the template's size. All nought is one.
		core::Vector3 Scale;
		// RGBA8 with red in the lowest byte, multiplied into the template's colour.
		// Nought is white, and the alpha is not read.
		uint32_t Colour = 0;
		// Nought for any of the group's meshes, by their weights. Otherwise the
		// `InstanceMesh::Index` of the one it is, or `HIDDEN_INSTANCE_POINT`.
		uint32_t Mesh = 0;
		// 0 to 1, for the `Value` an authored `Vertex` reads.
		float Value = 0.0f;

		bool operator==(const InstancePoint &) const = default;
	};
	static_assert(sizeof(InstancePoint) == INSTANCE_POINT_BYTES);

	// A point at a frame. `scale` multiplies the template's size.
	InstancePoint MakeInstancePoint(
		const core::CFrame &frame,
		const core::Vector3 &scale = {1.0f, 1.0f, 1.0f},
		const core::Color3 &colour = {1.0f, 1.0f, 1.0f},
		uint32_t mesh = 0,
		float value = 0.0f
	);

	// Where a point stands, in its group's frame.
	core::CFrame InstancePointFrame(const InstancePoint &point);

	// Points that are copied and uploaded together. The list never changes, so a copy
	// of a group, or a frame's view of it, copies a handle.
	struct InstanceBlock {
		std::shared_ptr<const std::vector<InstancePoint>> Points;
		// The box round their positions, and the largest scale on any axis.
		core::Vector3 Minimum;
		core::Vector3 Maximum;
		float LargestScale = 0.0f;
		// Moves when any point does. Never zero.
		uint64_t Key = 0;

		size_t Count() const {
			return Points ? Points->size() : 0;
		}
	};

	// On an `InstanceGroup`.
	struct InstanceGroup {
		// Whether its points are drawn.
		bool Enabled = true;
		// Chooses the mesh, the size and the shade of points that leave them to chance.
		uint32_t Seed = 0;
		// Metres from the eye past which a point is not drawn. Zero never hides one.
		float CullDistance = 0.0f;
		// Every block but the last is full. Changed by the functions below.
		std::vector<InstanceBlock> Blocks;
	};

	// On an `InstanceMesh`, a child of a group.
	struct InstanceMesh {
		// The part whose mesh, size, material and shadow this is.
		ecs::Entity Template = ecs::NULL_ENTITY;
		// What a point's `Mesh` calls it. Points can not name one of zero, which
		// still takes its share of the mixed ones.
		int32_t Index = 0;
		// Its share of the points that name no mesh, against the others' weights.
		float Weight = 1.0f;
		// The range a point's size is multiplied by, by chance.
		//@{
		float MinimumScale = 1.0f;
		float MaximumScale = 1.0f;
		//@}
		// How far a point's colour strays from its own, 0 to 1.
		float ColourVariation = 0.0f;
		// Keeps the saved row free of padding.
		uint32_t Reserved = 0;
	};
	static_assert(sizeof(InstanceMesh) == 32);

	// --- Chance, as `group-common.glsl` has it --------------------------------

	// What chance decides of a point. Each is a stream of its own.
	enum class InstanceChance : uint32_t { Mesh = 0, Scale = 1, Shade = 2, Own = 3 };

	// A random word that is the same for the same point on every machine.
	constexpr uint32_t InstanceRandom(uint32_t point, uint32_t seed, InstanceChance what) {
		uint32_t word =
			point * 0x9E3779B1u ^ (seed + static_cast<uint32_t>(what) * 0x632BE5ABu) * 0x85EBCA77u;
		word = (word ^ (word >> 15)) * 0x2C1B3C6Du;
		word = (word ^ (word >> 12)) * 0x297A2D39u;
		return word ^ (word >> 15);
	}

	// Its first 24 bits as a share, 0 to just under 1.
	constexpr float InstanceShare(uint32_t word) {
		return static_cast<float>(word >> 8) * (1.0f / 16777216.0f);
	}

	// One of a group's meshes, as a point picks among them.
	struct InstanceChoice {
		uint32_t Index = 0;
		// The end of its part of 0 to 1. The last with a weight ends at 1.
		float Ends = 0.0f;
	};
	// Fills `Ends` from the weights, which follow the same order.
	void ShareInstanceMeshes(std::span<const float> weights, std::span<InstanceChoice> choices);
	// Which of `choices` a point is, or their number for none.
	size_t PickInstanceMesh(
		const InstancePoint &point, uint32_t at, uint32_t seed, std::span<const InstanceChoice> choices
	);

	// --- Changing the points ---------------------------------------------------

	// All of these return false and change nothing for a group that is not there, for
	// more than `MAX_INSTANCE_POINTS`, for a point that is not finite or lies more than
	// a million metres off, or on a replica that may not change it.
	//@{
	// Replaces every point.
	bool SetInstancePoints(ecs::Store &store, ecs::Entity group, std::span<const InstancePoint> points);
	// Writes points over those from `first` on, and past the end adds them. `first`
	// is at most the number there are.
	bool WriteInstancePoints(
		ecs::Store &store, ecs::Entity group, size_t first, std::span<const InstancePoint> points
	);
	//@}

	// How many points a group has.
	size_t InstancePointCount(const InstanceGroup &group);
	// All its points in order.
	std::vector<InstancePoint> InstancePointsOf(const InstanceGroup &group);

	// Raw bytes as points. False when they are not a whole number of them.
	bool ReadInstancePoints(std::span<const std::byte> bytes, std::vector<InstancePoint> &points);

	// The group's meshes in the order they are drawn: by `Index`, then as they were made.
	// Those without a template are left out, as is what is past `MAX_INSTANCE_MESHES`.
	std::vector<InstanceMesh> InstanceMeshesOf(const ecs::Store &store, ecs::Entity group);

	// Registers the components, and the `InstanceGroup` and `InstanceMesh` classes.
	//@{
	void RegisterInstanceGroupComponents();
	void RegisterInstanceGroupClasses(ecs::ClassId instance, ecs::ClassId pvInstance);
	//@}
}
