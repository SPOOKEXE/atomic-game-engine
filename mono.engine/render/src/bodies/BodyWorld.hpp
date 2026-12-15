#pragma once

// The world's colliders as device bodies meet them (X3).
//
// They live in the R08 scene rays trace, so there is one structure and not two:
// a mesh collider's triangles get a tree of their own there, and every convex
// collider stands in the instance tree as a unit cube stretched over its box.
// Each is marked `ray_mask::COLLIDES`, which no ray of a picture sees. Beside
// the trees go a row for each collider, by instance slot, and the convex shapes
// colliders stretch. Only rows that changed are sent.
//
// Private to the renderer.

#include "BodyShapes.hpp"
#include "RendererAccess.hpp"

#include <engine/render/bodies/GpuBodies.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace engine::render {
	class RayScene;

	// Kinds of `BodyCollider::Info[0]`, matched by `body-world.glsl`.
	inline constexpr uint32_t BODY_COLLIDER_NONE = 0;
	inline constexpr uint32_t BODY_COLLIDER_SPHERE = 1;
	inline constexpr uint32_t BODY_COLLIDER_CONVEX = 2;
	inline constexpr uint32_t BODY_COLLIDER_CAPSULE = 3;
	inline constexpr uint32_t BODY_COLLIDER_MESH = 5;

	// One collider, in the world's axes, as `body-world.glsl` reads it.
	struct BodyCollider {
		// W the friction.
		glm::vec4 Position{0.0f};
		glm::vec4 Rotation{0.0f, 0.0f, 0.0f, 1.0f};
		// What stretches the shape along its own axes: a box's or a cylinder's
		// half extents, a ball's radius, a capsule's radius and half its core. W
		// the restitution.
		glm::vec4 Scale{1.0f};
		glm::vec4 Linear{0.0f};
		glm::vec4 Angular{0.0f};
		// Kind, row of the world's shapes, layer, unused.
		std::array<uint32_t, 4> Info{};
	};
	static_assert(sizeof(BodyCollider) == 96);

	// Bits of a collider triangle's material run. Its edges, in order, that a
	// body may touch from the front, then from the back with the corners turned
	// round; and whether every edge of its mesh has one neighbour.
	inline constexpr uint32_t BODY_EDGES_BACK_SHIFT = 3;
	inline constexpr uint32_t BODY_MESH_CLOSED = 64;

	// The material run of each triangle of a mesh collider.
	std::vector<uint32_t> BodyEdgeBits(std::span<const glm::vec3> points, std::span<const uint32_t> indices);

	// A box of the world in which sleeping bodies wake.
	struct BodyWake {
		glm::vec3 Low{0.0f};
		glm::vec3 High{0.0f};
	};

	class BodyWorld {
	  public:
		BodyWorld() = default;
		BodyWorld(const BodyWorld &) = delete;
		BodyWorld &operator=(const BodyWorld &) = delete;

		// Brings the scene up to `obstacles` and sends what changed, in a command
		// buffer of its own. False when there is nothing to collide with this
		// frame: the device refused a buffer.
		bool Sync(RendererAccess::Impl &state, const GpuBodyWorld &world, const GpuBodyObstacles &obstacles);

		// Sends what changed since and brings `Buffers` up to date, in `command`:
		// the scene may have grown for something else meanwhile. False when
		// nothing is held or the device refused a buffer.
		bool Lend(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// Takes the colliders out of the scene and lets go of the buffers.
		void Release(RendererAccess::Impl &state);

		// The instance tree, instances, mesh trees, triangles, collider rows and
		// shapes, after a good `Sync` or `Lend`.
		std::array<SDL_GPUBuffer *, 6> Buffers{};
		// Rows held, and the fastest any collider's surface moves.
		uint32_t Count = 0;
		float Fastest = 0.0f;
		// The instance behind each collider slot. A slot keeps its last one until
		// another collider takes it.
		std::shared_ptr<const std::vector<ecs::Entity>> Sources;
		// Where colliders came, went or moved at the last `Sync`.
		std::vector<BodyWake> Wakes;

	  private:
		struct Held {
			GpuBodyObstacle Row;
			uint32_t Slot = ~0u;
			const GpuBodyGeometry *Mesh = nullptr;
			const GpuBodyGeometry *Shape = nullptr;
			BodyWake Box;
		};
		struct HeldMesh {
			uint32_t Slot = ~0u;
			uint32_t Users = 0;
			std::shared_ptr<const GpuBodyGeometry> Source;
		};
		struct HeldShape {
			uint32_t Row = 0;
			uint32_t Users = 0;
			std::shared_ptr<const GpuBodyGeometry> Source;
		};

		RayScene *Scene(RendererAccess::Impl &state, const GpuBodyWorld &world, bool make);
		// The row of the world's shapes a hull takes, shared by its users.
		uint32_t ShapeOf(const GpuBodyObstacle &row);
		void Write(const Held &held);
		bool Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		GpuBodyWorld World;
		uint64_t Serial = 0;
		uint64_t Revision = ~0ull;
		uint32_t Cube = ~0u;
		std::vector<Held> Rows;
		std::map<const GpuBodyGeometry *, HeldMesh> Meshes;
		std::map<const GpuBodyGeometry *, HeldShape> HeldShapes;

		std::vector<BodyCollider> Colliders;
		std::vector<BodyShapeRow> Shapes;
		std::vector<uint32_t> FreeShapes;
		std::vector<std::pair<uint32_t, uint32_t>> DirtyColliders, DirtyShapes;
		SDL_GPUBuffer *ColliderBuffer = nullptr, *ShapeBuffer = nullptr;
		uint32_t ColliderCapacity = 0, ShapeCapacity = 0;
	};
}
