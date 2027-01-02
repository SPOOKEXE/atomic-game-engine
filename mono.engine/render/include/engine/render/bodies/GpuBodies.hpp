#pragma once

// Device bodies: debris the graphics device simulates, for a `GpuBodyField`.
//
// They are a picture and nothing else. Gameplay does not feel them, no tick may
// read anything declared here, and two viewers of one world see different heaps.
// What comes back from the device comes frames late and is for a panel, a sound
// or a test.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;

	// One field as a frame sees it.
	struct GpuBodyFieldView {
		scene::GpuBodyField Field;
		core::CFrame Frame;
		// The world's, in its own axes. `Field.GravityScale` is not in it yet.
		core::Vector3 Gravity;
		ecs::Entity Source = ecs::NULL_ENTITY;
		// Changes whenever `Field` does.
		uint64_t DefinitionRevision = 0;
	};

	// The corners of a collider's baked shape, in its own space. A hull's are its
	// points alone; a mesh has three indices a triangle.
	struct GpuBodyGeometry {
		std::vector<core::Vector3> Points;
		std::vector<uint32_t> Indices;
	};

	// One of the world's colliders that bodies rest on, as the last tick left it.
	struct GpuBodyObstacle {
		ecs::Entity Source = ecs::NULL_ENTITY;
		// Which hull of a compound, or zero.
		uint32_t Part = 0;
		// `Box`, `Sphere`, `Cylinder`, `Capsule`, `Hull` or `Mesh`; a compound is a
		// hull for each part.
		scene::ShapeKind Shape = scene::ShapeKind::Box;
		core::CFrame Frame;
		// `Collider::Extent`. Not read for a hull or a mesh.
		core::Vector3 Extent;
		// How fast it moves and turns, in the world's axes. An anchored part moved
		// by a script moves as fast as it went between the last two ticks.
		core::Vector3 Linear;
		core::Vector3 Angular;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		uint32_t Layer = 1;
		// A hull's or a mesh's corners, shared by every row of the same shape.
		std::shared_ptr<const GpuBodyGeometry> Geometry;

		// The order `GpuBodyObstacles::Rows` keeps: by source, then part.
		bool Before(const GpuBodyObstacle &other) const {
			return Source.Id != other.Source.Id ? Source.Id < other.Source.Id : Part < other.Part;
		}
	};

	// Most colliders one world hands its bodies.
	inline constexpr uint32_t MAXIMUM_GPU_BODY_OBSTACLES = 16'384;

	// The colliders inside any field of a world that collides with the world.
	struct GpuBodyObstacles {
		// By source, then part.
		std::vector<GpuBodyObstacle> Rows;
		// Changes whenever a row does.
		uint64_t Revision = 0;
		// Colliders turned away past `MAXIMUM_GPU_BODY_OBSTACLES`, this time.
		uint32_t Refused = 0;

		// What the last collection read, so a quiet one reads nothing.
		//@{
		uint64_t Tick = ~0ull;
		uint64_t Changes = 0;
		uint64_t Regions = 0;

		// A shape already turned into geometry, so it is not built twice: which
		// bake it was, and which hull of a compound.
		struct Held {
			uint64_t Edition = 0;
			uint32_t Part = 0;
			std::shared_ptr<const GpuBodyGeometry> Geometry;
		};
		std::vector<Held> Shapes;
		//@}
	};

	// The world a field belongs to.
	struct GpuBodyWorld {
		uint64_t Id = 0;
		core::Name Name;

		bool operator==(const GpuBodyWorld &) const = default;
	};

	// What the device last said of one field, some frames ago. The counts marked
	// "since it was made" only grow.
	struct GpuBodyReport {
		// Steps taken when this was true.
		uint64_t Steps = 0;
		uint32_t Alive = 0;
		// Bodies not asleep, and how many of those were over
		// `MAXIMUM_ACTIVE_GPU_BODIES` and waited in place.
		uint32_t Awake = 0;
		uint32_t Waiting = 0;
		uint32_t Pairs = 0;
		uint32_t Contacts = 0;
		// Bodies that found no colour of their own in the last step.
		uint32_t Uncoloured = 0;
		// Since it was made: pairs and contacts a full buffer turned away, cells
		// too many for one body to search, and bodies removed for leaving the
		// bounds.
		//@{
		uint32_t LostPairs = 0;
		uint32_t LostContacts = 0;
		uint32_t LostCells = 0;
		uint32_t Left = 0;
		//@}
		// Commands missed because more came than the field lists.
		uint32_t MissedCommands = 0;
		// The world's colliders the field was given, pairs of a body and one of
		// them in the last step, and since it was made the pairs a full buffer
		// turned away.
		uint32_t Obstacles = 0;
		uint32_t WorldPairs = 0;
		uint32_t LostWorld = 0;
		// Contact events that reached the host, and the ones a full list turned
		// away on the device, since it was made.
		uint64_t Events = 0;
		uint32_t LostEvents = 0;
		// Simulated time thrown away because frames came too slowly.
		double DroppedSeconds = 0.0;
		// Device bytes of one body at rest, and of everything the field holds.
		uint32_t StateBytes = 0;
		uint64_t DeviceBytes = 0;
	};

	// What a contact event says happened.
	enum class GpuBodyTouch : uint8_t {
		// The two came within a millimetre, and had pushed as hard as was asked.
		Enter,
		// They still touch, a step later.
		Stay,
		// They are 5 mm apart, or one of them is gone.
		Exit,
	};

	// What a body touched.
	enum class GpuBodyPartner : uint8_t {
		Body,
		Collider,
		// A side of the field's own box.
		Wall,
	};

	// One contact event of a field whose shapes ask for them.
	struct GpuBodyEvent {
		// Counts up by one with each event of the field.
		uint64_t Sequence = 0;
		// The step it happened in. Who touches is told by the poses that step
		// started from.
		uint64_t Step = 0;
		GpuBodyTouch Kind = GpuBodyTouch::Enter;
		GpuBodyPartner Partner = GpuBodyPartner::Body;
		// The body and, with `GpuBodyPartner::Body`, the other one. A pair is told
		// of once, either way round.
		uint32_t Body = 0;
		uint32_t OtherBody = 0;
		uint8_t Shape = 0;
		uint8_t OtherShape = 0;
		// The instance of the collider, or null for anything else and for one
		// already gone.
		ecs::Entity Collider = ecs::NULL_ENTITY;
		// How hard they pushed in that step, in newton seconds. An `Enter` has the
		// push that stopped them, and an `Exit` none.
		float Impulse = 0.0f;
		// In the world; the normal runs from `Body` to what it touched.
		core::Vector3 Position;
		core::Vector3 Normal;
	};

	// Events the device lists between two readbacks, and the latest ones the host
	// keeps for each field. Past the first they are lost and counted.
	inline constexpr uint32_t MAXIMUM_GPU_BODY_EVENTS = 4096;
	inline constexpr size_t KEPT_GPU_BODY_EVENTS = size_t(MAXIMUM_GPU_BODY_EVENTS) * 4;

	// One body as it was read back, in the field's frame.
	struct GpuBodyPose {
		uint32_t Slot = 0;
		uint8_t Shape = 0;
		bool Asleep = false;
		float Scale = 1.0f;
		// The centre of mass, and the principal axes.
		core::CFrame Frame;
		core::Vector3 Velocity;
		core::Vector3 AngularVelocity;
	};

	// Most bodies simulated at once. More than that may be alive and asleep.
	inline constexpr uint32_t MAXIMUM_ACTIVE_GPU_BODIES = 131'072;
	// Fields of one world the device holds.
	inline constexpr size_t MAXIMUM_GPU_BODY_FIELDS = 8;
	inline constexpr float GPU_BODY_STEP_SECONDS = 1.0f / 60.0f;
	// Steps one call takes at most. Time past that is dropped and counted.
	inline constexpr uint32_t MAXIMUM_GPU_BODY_STEPS = 2;

	// Advances a world's fields by `seconds` in command buffers of its own,
	// and lets go of fields no longer listed. False when a field was refused.
	// Fields that collide with the world rest on `obstacles`.
	bool StepGpuBodies(
		Renderer &renderer,
		const GpuBodyWorld &world,
		std::span<const GpuBodyFieldView> fields,
		float seconds,
		const GpuBodyObstacles *obstacles = nullptr
	);

	// Copies out the fields a world has, in the store's order, taking a definition
	// again only when one changed. `fields` is the list this filled last time.
	void CollectGpuBodyFields(ecs::Store &store, std::vector<GpuBodyFieldView> &fields);

	// Copies out the solid colliders inside the fields that collide with the
	// world, reading the world again only when a tick has written to it.
	// `obstacles` is the list this filled last time.
	void CollectGpuBodyObstacles(
		ecs::Store &store, std::span<const GpuBodyFieldView> fields, GpuBodyObstacles &obstacles
	);

	// The last report that reached the host, without waiting for the device.
	GpuBodyReport GpuBodyReportOf(const Renderer &renderer, const GpuBodyWorld &world, ecs::Entity field);

	// The latest contact events that reached the host, oldest first, some frames
	// after they happened. Each reader keeps the last `Sequence` it saw. The span
	// lasts until the field is stepped again.
	std::span<const GpuBodyEvent>
	GpuBodyEventsOf(const Renderer &renderer, const GpuBodyWorld &world, ecs::Entity field);

	// Waits for the device and reads every body alive. For tests and tools.
	std::vector<GpuBodyPose> ReadGpuBodies(Renderer &renderer, const GpuBodyWorld &world, ecs::Entity field);
}
