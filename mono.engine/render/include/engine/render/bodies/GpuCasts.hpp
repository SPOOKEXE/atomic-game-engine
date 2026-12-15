#pragma once

// arch-waiver public-header: forward API. Effects and game hosts cast at device
// bodies through it; the module's own tests and bench are its callers so far.

// Rays and swept balls cast at device bodies and the colliders they rest on, a
// batch at a time on the device.
//
//     const GpuCastTicket ticket = QueueGpuCasts(renderer, world, field, casts);
//     // some frames later
//     GpuCastBatch batch;
//     if (CollectGpuCasts(renderer, ticket, batch) == GpuCastStatus::Ready) ...
//
// **Nothing here waits for the device**, so an answer arrives some frames after
// its question, and device bodies are nowhere else to be asked after. It is for
// sparks, decals, sounds and tools. The simulation must not ask: physics has its
// own queries, which answer within the tick and see no device body.
//
// `GeometryRays` asks after what a view draws instead.
//
// @tier L12 · client

#include <engine/render/bodies/GpuBodies.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	// Most casts in one batch, and most batches waiting at once. Past either a
	// batch is refused, so a caller in a loop cannot pile up device work.
	inline constexpr size_t MAXIMUM_GPU_CASTS = 65536;
	inline constexpr size_t MAXIMUM_GPU_CAST_BATCHES = 8;
	// The widest ball a cast may sweep, in metres.
	inline constexpr float MAXIMUM_GPU_CAST_RADIUS = 8.0f;

	// One ray, or with a radius one ball, moved in a straight line.
	struct GpuCast {
		core::Vector3 From;
		// How far and which way, in metres.
		core::Vector3 Motion;
		float Radius = 0.0f;
	};

	// What a batch of casts may hit.
	struct GpuCastOptions {
		// What may stop a cast.
		bool Bodies = true;
		bool Colliders = true;
		// Which layers of bodies and colliders may, as `GpuBodyShape::Layer` and
		// `GpuBodyObstacle::Layer` have them.
		uint32_t Layers = ~0u;
	};

	// Names a queued batch. Zero is no batch.
	struct GpuCastTicket {
		uint64_t Id = 0;
		bool IsValid() const {
			return Id != 0;
		}
	};

	enum class GpuCastStatus : uint8_t {
		Pending,
		Ready,
		// Never queued, already collected, or lost with the device.
		Unknown,
	};

	// The first thing one cast met.
	struct GpuCastHit {
		bool Found = false;
		// False when the cast gave up among too many cells of bodies, and there may
		// be something nearer. A wide ball through a field of gravel does.
		bool Complete = true;
		// `Body` or `Collider`.
		GpuBodyPartner Partner = GpuBodyPartner::Body;
		uint8_t Shape = 0;
		uint32_t Body = 0;
		ecs::Entity Collider = ecs::NULL_ENTITY;
		// How far the ray or the ball went, in metres. Zero when it started
		// touching.
		float Distance = 0.0f;
		// Where the surface was met, and its normal there, towards the cast.
		core::Vector3 Position;
		core::Vector3 Normal;
	};

	// Answers for one batch, in the order asked.
	struct GpuCastBatch {
		std::vector<GpuCastHit> Hits;
		// Steps the field had taken when it was asked.
		uint64_t Steps = 0;
	};

	// Queues `casts` at a field's bodies and the colliders inside the fields of its
	// world, where the last `StepGpuBodies` left them. A cylinder answers as the
	// twelve-sided prism bodies rest on. An invalid ticket when there are no casts
	// or too many, one is not finite, goes nowhere or is too wide, too many batches
	// wait, or the device does not hold the field.
	GpuCastTicket QueueGpuCasts(
		Renderer &renderer,
		const GpuBodyWorld &world,
		ecs::Entity field,
		std::span<const GpuCast> casts,
		const GpuCastOptions &options = {}
	);

	// Takes a batch's answers when they have arrived, after which the ticket is
	// spent. Leaves `batch` alone otherwise. Never waits.
	GpuCastStatus CollectGpuCasts(Renderer &renderer, GpuCastTicket ticket, GpuCastBatch &batch);

	// Gives up a batch.
	void DropGpuCasts(Renderer &renderer, GpuCastTicket ticket);
}
