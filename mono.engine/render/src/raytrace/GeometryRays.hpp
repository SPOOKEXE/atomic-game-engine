#pragma once

// Rays traced against a world's real geometry on the device, a batch at a time
// (R08), for tools and presentation.
//
//     const GeometryRayTicket ticket = render::QueueGeometryRays(renderer, view, rays);
//     // some frames later
//     std::vector<GeometryRayResult> results;
//     if (render::CollectGeometryRays(renderer, ticket, results) == GeometryRayStatus::Ready) ...
//
// **Nothing here waits for the device**, so an answer arrives some frames after
// its question and describes the world as it was then. The simulation must not
// ask: this module is `client` tier, which a server cannot link, and physics has
// its own queries that answer within the tick.
//
// `TraceGeometryRays` answers at once on the CPU from the same trees, for a tool
// that wants an answer now.
//
// @tier L12 · client

#include "raytrace/Bvh.hpp"

#include <engine/core/Name.hpp>

#include <glm/vec3.hpp>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace engine::render {
	class Renderer;
	struct View;

	// Most rays in one batch, and most batches waiting at once. Past either a
	// batch is refused, so a caller in a loop cannot pile up device work.
	inline constexpr size_t MAXIMUM_GEOMETRY_RAYS = 65536;
	inline constexpr size_t MAXIMUM_GEOMETRY_RAY_BATCHES = 8;

	// What traces the rays. Hardware ray tracing would be a second answer here.
	enum class RayBackend : uint8_t {
		// Compute shaders walking `GeometryScene`'s trees.
		Software = 0,
		// The device's own acceleration structures and traversal.
		Hardware = 1,
	};

	// Whether a backend can trace on this renderer, and why not.
	struct RayCapability {
		bool Available = false;
		// Empty when available.
		std::string_view Reason;
	};
	RayCapability RayCapabilityOf(const Renderer &renderer, RayBackend backend);

	// Which surfaces a batch sees, and whether the first one will do.
	struct GeometryRayOptions {
		// Any hit at all rather than the nearest, which is cheaper. The result then
		// names one surface on the ray and not which comes first.
		bool AnyHit = false;
		// Surfaces that are partly see-through.
		bool Blended = true;
		// Only what casts shadows.
		bool ShadowCasters = false;
		// Builds whatever the world still lacks first, however long that takes.
		// Without it each call does a frame's worth of that work.
		bool Whole = false;
	};

	// Names a queued batch. Zero is no batch.
	struct GeometryRayTicket {
		uint64_t Id = 0;
		bool IsValid() const {
			return Id != 0;
		}
	};

	enum class GeometryRayStatus : uint8_t {
		Pending = 0,
		Ready = 1,
		// Never queued, already collected, or lost with the device.
		Unknown = 2,
	};

	// What one ray found.
	struct GeometryRayResult {
		bool Found = false;
		// Along the ray, in lengths of its direction.
		float Distance = 0.0f;
		// The draw row: its entity in its own world, and which copy of it.
		uint64_t Source = 0;
		uint64_t Variant = 0;
		core::Name SourceWorld;
		core::Name Mesh;
		// The triangle in the mesh's index list, counted over its material runs, and
		// the run it belongs to.
		uint32_t Triangle = 0;
		uint32_t MaterialRun = 0;
		// Weights of the triangle's second and third corners.
		float U = 0.0f, V = 0.0f;
		// The triangle's own normal in the world, on its front side.
		glm::vec3 Normal{0.0f};
		// The surface turned towards the ray was its back.
		bool BackFace = false;
		// How many nodes of the trees the device read for it, found or not. Zero from
		// `TraceGeometryRays`.
		uint32_t Steps = 0;
	};

	// Answers for one batch, in the order asked.
	struct GeometryRayBatch {
		std::vector<GeometryRayResult> Results;
		// The scene held every row and the latest pose of each when it was traced.
		// Otherwise something may have been missed that was still on its way.
		bool Complete = false;
	};

	// Queues `rays` against what `view` draws. An invalid ticket when there are no
	// rays or too many, one is not finite, points nowhere or has no range, too many
	// batches wait, or the renderer has no device.
	GeometryRayTicket QueueGeometryRays(
		Renderer &renderer,
		const View &view,
		std::span<const Ray> rays,
		const GeometryRayOptions &options = {}
	);

	// Takes a batch's answers when they have arrived, after which the ticket is
	// spent. Leaves `batch` alone otherwise. Never waits.
	GeometryRayStatus
	CollectGeometryRays(Renderer &renderer, GeometryRayTicket ticket, GeometryRayBatch &batch);

	// Gives up a batch.
	void DropGeometryRays(Renderer &renderer, GeometryRayTicket ticket);

	// Answers now, on the CPU. A cutout's holes are honoured while its texture's
	// pixels are kept on the host, and taken as solid otherwise. No results when
	// `QueueGeometryRays` would refuse the rays.
	GeometryRayBatch TraceGeometryRays(
		Renderer &renderer,
		const View &view,
		std::span<const Ray> rays,
		const GeometryRayOptions &options = {}
	);
}
