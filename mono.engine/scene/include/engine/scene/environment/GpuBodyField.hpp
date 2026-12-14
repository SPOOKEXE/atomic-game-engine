#pragma once

// Rigid debris simulated and drawn on the viewer's device.
//
//     SetGpuBodyShape(store, field, 0, {.Kind = GpuBodyShapeKind::Box, .HalfExtent = {.2f, .1f, .1f}});
//     BurstGpuBodies(store, field, {.Count = 5000, .Frame = blast, .Region = {2, 2, 2}});
//     PushGpuBodies(store, field, blast.Position, 8.0f, 12.0f);
//
// **The store holds what was asked for, never where a body is.** The component
// is a field's shapes and a short list of commands; the bodies those make exist
// only on the device that draws them. Nothing in a tick can read one back, so a
// field decides nothing in gameplay, gameplay bodies do not feel it, and a
// replay stays byte-identical with or without it.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Most bodies one field holds.
	inline constexpr uint32_t MAX_GPU_BODIES = 1u << 20;
	// Shapes one field's bodies choose from.
	inline constexpr size_t MAX_GPU_BODY_SHAPES = 8;
	// Corners of one hull.
	inline constexpr size_t MAX_GPU_BODY_HULL_POINTS = 24;
	// Smallest and largest half extent of a shape, in metres.
	inline constexpr float MINIMUM_GPU_BODY_EXTENT = 0.01f;
	inline constexpr float MAXIMUM_GPU_BODY_EXTENT = 32.0f;
	// Largest half extent of a field, in metres.
	inline constexpr float MAX_GPU_BODY_FIELD_EXTENT = 8192.0f;
	// Commands one field keeps. One is dropped for a newer one only once it is
	// `GPU_BODY_COMMAND_SECONDS` old, by when every viewer has run it.
	inline constexpr size_t MAX_GPU_BODY_COMMANDS = 64;
	inline constexpr double GPU_BODY_COMMAND_SECONDS = 1.0;
	// "Any shape the field has", for a command's `Shape`.
	inline constexpr uint8_t ANY_GPU_BODY_SHAPE = 255;

	// What a body collides and draws as.
	enum class GpuBodyShapeKind : uint8_t {
		// No shape: the slot is free.
		None = 0,
		// Radius in `HalfExtent.X`.
		Sphere = 1,
		Box = 2,
		// About local Y: radius in `HalfExtent.X`, half the whole height in Y.
		Capsule = 3,
		// The convex hull of `Points`.
		Hull = 4,
	};

	// Which contacts of a shape are reported, as bits of `GpuBodyShape::Events`.
	namespace gpu_body_event {
		inline constexpr uint8_t ENTER = 1;
		inline constexpr uint8_t STAY = 2;
		inline constexpr uint8_t EXIT = 4;
		inline constexpr uint8_t ALL = 7;
	}

	// One kind of body.
	struct GpuBodyShape {
		GpuBodyShapeKind Kind = GpuBodyShapeKind::None;
		// Contact reports wanted, as `gpu_body_event` bits.
		uint8_t Events = 0;
		// Which of 32 layers the shape is in, as bits, and which it reports
		// touching. Layers pick reports only; every body collides.
		uint32_t Layer = 1;
		uint32_t EventMask = ~0u;
		// A contact is reported once it pushes at least this hard, in newton seconds.
		float ImpulseThreshold = 0.0f;
		core::Vector3 HalfExtent{0.25f, 0.25f, 0.25f};
		// In kilograms per cubic metre.
		float Density = 1000.0f;
		// Smallest size a body may be made at, as a share of the shape's.
		float MinimumScale = 1.0f;
		core::Color3 Colour{0.6f, 0.6f, 0.6f};
		// A hull's corners, at most `MAX_GPU_BODY_HULL_POINTS`.
		std::vector<core::Vector3> Points;

		bool operator==(const GpuBodyShape &) const = default;
	};

	enum class GpuBodyCommandKind : uint8_t {
		// Makes `Count` bodies inside the box `Frame` and `Region` describe.
		Burst = 0,
		// Pushes bodies within `Region.X` metres of `Frame.Position` away from it,
		// by `Velocity.X` metres a second there and less further out.
		Impulse = 1,
	};

	// One thing a script asked of a field. A viewer that arrives late makes the
	// bodies of every burst still listed and skips the pushes.
	struct GpuBodyCommand {
		GpuBodyCommandKind Kind = GpuBodyCommandKind::Burst;
		uint8_t Shape = ANY_GPU_BODY_SHAPE;
		uint32_t Count = 0;
		// Counts up by one with every command of the field. A viewer runs the ones
		// past the last it ran, and can tell when it missed any.
		uint32_t Sequence = 0;
		// Chooses sizes, shapes and the spread of velocities.
		uint32_t Seed = 0;
		// World seconds when it was asked for.
		double Seconds = 0.0;
		core::CFrame Frame;
		// Half extents of the box the bodies start in. Bodies that do not fit are
		// stacked on top of it.
		core::Vector3 Region;
		core::Vector3 Velocity;
		core::Vector3 AngularVelocity;
		// Most extra speed a body gets, in a direction of its own.
		float Spread = 0.0f;
		// Seconds the bodies last, or zero until they are cleared or replaced.
		float Lifetime = 0.0f;

		bool operator==(const GpuBodyCommand &) const;
	};

	// A placed volume of device bodies. They live in the field's own frame, so one
	// that moves carries them.
	struct GpuBodyField {
		// Whether the field is simulated and drawn.
		bool Enabled = true;
		// Whether the sides of the bounds are walls. Otherwise a body that leaves
		// the bounds is removed.
		bool SolidBounds = false;
		// Whether bodies rest on the world's colliding parts, meshes and terrain.
		bool CollideWithWorld = true;
		// Whether a body at rest stops being simulated until something disturbs it.
		bool CanSleep = true;
		bool CastShadow = true;
		// Keeps positions and velocities as full floats rather than 32 bytes a
		// body, for a field too large for the packed form.
		bool FullPrecision = false;
		// Most bodies alive at once, 1 to `MAX_GPU_BODIES`. Past it the oldest
		// bodies make room.
		uint32_t MaxBodies = 16'384;
		// Half size of the field's box in metres, about its transform.
		core::Vector3 HalfExtent{64.0f, 64.0f, 64.0f};
		// Multiplies the world's gravity.
		float GravityScale = 1.0f;
		float Friction = 0.6f;
		// Bounce, 0 for none to 1 for no speed lost.
		float Restitution = 0.1f;
		// Drag per second.
		float LinearDamping = 0.02f;
		float AngularDamping = 0.1f;
		// Solver sweeps a step, 1 to 16. More hold taller piles.
		uint32_t Iterations = 6;

		// Set through the functions below.
		//@{
		std::array<GpuBodyShape, MAX_GPU_BODY_SHAPES> Shapes{};
		std::vector<GpuBodyCommand> Commands;
		// The sequence the next command takes.
		uint32_t NextCommand = 1;
		// Bodies made by commands before this one are gone.
		uint32_t ClearedBefore = 1;
		// Commands turned away because `Commands` was full of newer ones.
		uint32_t RefusedCommands = 0;
		//@}
	};

	// Whether a shape is finite, in range and has a volume.
	[[nodiscard]] bool ValidGpuBodyShape(const GpuBodyShape &shape);
	// Whether every setting, shape and command of a field is in range.
	[[nodiscard]] bool ValidGpuBodyField(const GpuBodyField &field);

	// All of these change one field and return false, changing nothing, when an
	// argument is out of range or a replica may not change the field.
	//@{
	// Gives shape slot `index` a shape, or frees it with `GpuBodyShapeKind::None`.
	// Bodies already made follow the slot.
	bool SetGpuBodyShape(ecs::Store &store, ecs::Entity field, uint32_t index, GpuBodyShape shape);
	// Makes bodies. `Kind`, `Sequence` and `Seconds` are filled in here, and a
	// zero `Seed` is replaced by one of its own. Refused, and counted in
	// `RefusedCommands`, while the command list is full of recent ones.
	bool BurstGpuBodies(ecs::Store &store, ecs::Entity field, GpuBodyCommand command);
	// Pushes bodies away from a point: by `speed` metres a second there, falling
	// to nothing `radius` metres out. Refused as `BurstGpuBodies` is.
	bool PushGpuBodies(
		ecs::Store &store, ecs::Entity field, const core::Vector3 &centre, float radius, float speed
	);
	// Removes every body.
	bool ClearGpuBodies(ecs::Store &store, ecs::Entity field);
	//@}

	// A field's shapes and commands as text, for authored worlds, and back.
	// Reading leaves `field` alone when the text is not a valid definition.
	//@{
	std::string GpuBodyDefinition(const GpuBodyField &field);
	bool ReadGpuBodyDefinition(std::string_view text, GpuBodyField &field);
	//@}

	// Registers `scene.GpuBodyField`, and the `GpuBodyField` class under
	// `PVInstance` with its properties.
	//@{
	void RegisterGpuBodyFieldComponent();
	void RegisterGpuBodyFieldClass();
	//@}
}
