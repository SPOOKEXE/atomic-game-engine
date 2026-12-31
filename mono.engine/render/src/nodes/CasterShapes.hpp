#pragma once

// Coarse copies of heavy meshes, which cast in their place into a map of the sun where
// they are a few texels wide.
//
// A copy is the mesh with its corners merged in a grid (`CoarsenMesh`), so a ring keeps
// its hole and a tree its trunk, and it counts only when its outline is about as large as
// the mesh's. A background task makes it from the table's own copy of the mesh; until it
// is there, or when none is both true and cheap, the mesh casts itself. So does one that
// moves, as cloth does: its copy would be of a shape it no longer has.

#include "RendererAccess.hpp"
#include "raytrace/GeometryScene.hpp"

#include <engine/parallel/Tasks.hpp>
#include <engine/render/resources/MeshTable.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// What a mesh covers seen along each of its three axes, added up, in its own units.
	//
	// @param low    The least corner of the box around it.
	// @param across That box's longest side.
	float CasterOutline(const GeometryMesh &mesh, const glm::vec3 &low, float across);

	// A mesh of at most a quarter of the triangles whose outline is about as large, or an
	// empty one when there is none.
	//
	// @param cells Along its longest side to begin with. A thin shape takes more.
	GeometryMesh CoarseCaster(const GeometryMesh &mesh, uint32_t cells);

	class CasterShapes {
	  public:
		// Cells along a mesh's longest side to begin with, for each level.
		static constexpr std::array<uint32_t, 3> CELLS{2, 4, 6};
		// The most texels a thing may span for each level, corner to corner. A cell is three
		// to five of them at most, and the grown triangles bring the outline back.
		static constexpr std::array<float, 3> TEXELS{6.0f, 14.0f, 28.0f};
		// A mesh of fewer triangles is not worth a copy.
		static constexpr uint32_t HEAVY = 128;
		// Updates a mesh keeps its shape for before it has a copy again. Cloth has another
		// shape every tick, and some four frames are drawn to a tick.
		static constexpr uint64_t RESTED = 60;

		// The corners of a copy, three for each triangle.
		struct Shape {
			uint32_t First = 0, Count = 0;
		};

		CasterShapes() = default;
		CasterShapes(const CasterShapes &) = delete;
		CasterShapes &operator=(const CasterShapes &) = delete;
		~CasterShapes();

		// Takes in the copies that are done and sends them. Outside any pass, before `Find`.
		void Update(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// The copy of a mesh, or null while the mesh has to cast itself. Starts one that is
		// not made yet, a few in a frame.
		const Shape *Find(const RendererAccess::Impl &state, const MeshEntry &mesh, size_t level);

		SDL_GPUBuffer *Corners() const {
			return Buffer;
		}
		// Keeps every copy though nobody asks for one, as while a map is left as it was drawn.
		void KeepAll() {
			for (auto &[mesh, held] : Meshes)
				held.Used = Count;
		}
		// Counts how often the corners were sent, after which a `Shape` may lie elsewhere.
		uint64_t Edition() const {
			return Sent;
		}
		// Copies asked for that are not there yet.
		size_t Waiting() const;
		// Counts the copies begun.
		uint64_t Begun() const {
			return Started;
		}

	  private:
		struct Copy {
			std::optional<parallel::Arrival<GeometryMesh>> Making;
			std::vector<glm::vec3> Corners;
			Shape At;
			// Tried, and without corners when the mesh has to go on casting itself.
			bool Made = false;
			bool Asked = false;
		};
		struct Held {
			// What the entry was when it was read. A name's entry is replaced in place.
			uint64_t Revision = 0;
			uint32_t FirstIndex = 0, IndexCount = 0;
			uint64_t Used = 0;
			// The update from which a copy may be made.
			uint64_t From = 0;
			std::array<Copy, CELLS.size()> Levels;
		};

		void Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		std::unordered_map<const MeshEntry *, Held> Meshes;
		std::vector<glm::vec3> All;
		uint64_t Count = 0, Sent = 0, Started = 0;
		// Vertices read since the last update.
		size_t Read = 0;
		bool Dirty = false;

		SDL_GPUDevice *Device = nullptr;
		SDL_GPUBuffer *Buffer = nullptr;
		uint32_t Capacity = 0;

		// Last, so it is drained before what its tasks write to is gone.
		parallel::TaskScope Making{"sun caster shapes", parallel::TaskLane::Background};
	};
}
