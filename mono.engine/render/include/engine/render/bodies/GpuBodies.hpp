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
#include <engine/scene/environment/GpuBodyField.hpp>

#include <cstdint>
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
		// Simulated time thrown away because frames came too slowly.
		double DroppedSeconds = 0.0;
		// Device bytes of one body at rest, and of everything the field holds.
		uint32_t StateBytes = 0;
		uint64_t DeviceBytes = 0;
	};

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
	bool StepGpuBodies(
		Renderer &renderer, const GpuBodyWorld &world, std::span<const GpuBodyFieldView> fields, float seconds
	);

	// Copies out the fields a world has, in the store's order, taking a definition
	// again only when one changed. `fields` is the list this filled last time.
	void CollectGpuBodyFields(ecs::Store &store, std::vector<GpuBodyFieldView> &fields);

	// The last report that reached the host, without waiting for the device.
	GpuBodyReport GpuBodyReportOf(const Renderer &renderer, const GpuBodyWorld &world, ecs::Entity field);

	// Waits for the device and reads every body alive. For tests and tools.
	std::vector<GpuBodyPose> ReadGpuBodies(Renderer &renderer, const GpuBodyWorld &world, ecs::Entity field);
}
