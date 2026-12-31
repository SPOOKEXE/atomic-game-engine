#pragma once

// From `scene::EditableMesh`'s raw arrays to `render::MeshTable`, the
// conversion `scene` cannot make itself.
//
// **The identical split `ShaderLibrary` draws**, one door along: a world holds
// words a script wrote and a device turns them into something it can draw. The
// render module already owns both device tables and is the lowest client-tier
// layer allowed to combine scene rows with baked asset layouts.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/render/resources/AutomaticMeshLod.hpp>
#include <engine/render/resources/MeshTable.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::assets {
	struct MeshData;
}

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;
}

namespace engine::scene {
	struct EditableMesh;
	struct MorphTargets;
}

namespace engine::render {
	// Converts the raw arrays into the format `render::MeshTable::Add`
	// takes.
	//
	// Conversion is device-free and covered by host tests. Upload ownership
	// is checked separately with a real renderer and device.
	//
	// @param mesh The world's own copy.
	// @return The converted geometry. `IsValid()` is false for a mesh with
	//         vertices and no triangle yet, which is the ordinary state
	//         right after `Instance.new("EditableMesh")`.
	// @since v0.18
	//
	// `fit`, when given, is the box the mesh is placed by in place of its own,
	// and `morphs` the targets beside it.
	engine::assets::MeshData BuildMeshData(
		const engine::scene::EditableMesh &mesh,
		const engine::scene::EditableMeshFit *fit = nullptr,
		const engine::scene::MorphTargets *morphs = nullptr
	);
	// Packs the editable mesh streams for GPU upload without a device.
	PackedMeshData BuildPackedMeshData(const engine::scene::EditableMesh &mesh);
	class EditableConversions;
	struct EditableConversion;

	// How much one `EditableMeshUploader::Refresh` of a program that somebody plays may
	// do at once. What does not fit comes in the next ones, the largest on the screen
	// first, and is not drawn or keeps its last shape until then.
	//
	// @since v0.28
	struct EditableMeshPacing {
		// Vertex and index bytes given to the renderer in one call. One mesh always goes.
		size_t UploadBytes = size_t{8} << 20;
		// How long the finished ones may take to go in.
		std::chrono::microseconds Time{2000};
		// How many vertices of meshes that are drawn already may be converted inside the
		// call after an edit, so a small mesh a script rebuilds every frame is not late.
		size_t EditVertices = 32768;
		// How many conversions may be under way or wait to go in.
		size_t Conversions = 64;
		// How much finished work to hold for a second world with the same meshes, for a
		// program that plays a server and its client together. Zero holds none.
		size_t KeptBytes = 0;
		// Where the picture is taken from. Without it only the size of a thing counts.
		std::optional<core::Vector3> Eye;
	};

	// Uploads every `scene::EditableMesh` whose revision has moved since the
	// last call.
	//
	// One instance per renderer tracks revisions separately for each store and
	// owner, so switching presented worlds preserves their upload stamps.
	class EditableMeshUploader {
	  public:
		EditableMeshUploader();
		~EditableMeshUploader();
		EditableMeshUploader(EditableMeshUploader &&) noexcept;
		EditableMeshUploader &operator=(EditableMeshUploader &&) noexcept;

		// Walks every `EditableMesh` and uploads whichever have changed. A world that
		// observes them and had none written since the last call is not walked.
		//
		// A mesh whose revisions since the last upload only rewrote existing
		// position, normal, texture or channel values (see
		// `scene::EditableStreamChanges`) is patched in place, along with its
		// automatic levels, instead of being rebuilt.
		//
		// One that has triangles and a vertex that is not finite is refused whole, with
		// one warning that names the mesh and counts the vertices, until it is mended.
		// What was uploaded of it before stays.
		//
		// The owner scopes the generated content names as well as upload tracking.
		// Use distinct owners for worlds whose editable entity handles can collide.
		// A mesh whose entity is gone leaves the device on the refresh after the one that
		// missed it, once nothing in the world draws it: a part, a level of detail, a
		// plant or a particle that still names it keeps it.
		//
		// A mesh the renderer has no room for is offered again after a while, longer each
		// time, without converting it anew.
		//
		// @param store    The world being drawn.
		// @param renderer The device to upload to.
		// @param owner The residency namespace for generated content names.
		// @param pacing Null to have every mesh on the device when this returns, as a
		//        picture that somebody asked for needs. With it, conversions run on
		//        workers over several calls, and a mesh that nothing draws waits until
		//        something does or until it has stood still for a second.
		// @return How many meshes were handed to the renderer.
		size_t Refresh(
			engine::ecs::Store &store,
			engine::render::Renderer &renderer,
			core::Name owner = {},
			const EditableMeshPacing *pacing = nullptr
		);
		// Refreshes automatic LODs for built-in and resident mesh sources.
		size_t
		RefreshLods(engine::ecs::Store &store, engine::render::Renderer &renderer, core::Name owner = {});

		// How many meshes the last `Refresh` looked at.
		size_t Looked() const {
			return LookedAt;
		}

		// How many meshes were converted since the beginning, whatever their world.
		// @since v0.28
		size_t Converted() const;

		// How many meshes wait for their upload, over all worlds.
		// @since v0.28
		size_t Waiting() const;

		// Forget device upload stamps when a world or residency owner retires.
		// This does not release resources; Renderer owns their lifetime.
		void ForgetWorld(uint64_t identity);
		// Forgets upload stamps for one residency owner without releasing meshes.
		void ForgetOwner(core::Name owner);

	  private:
		struct UploadScope;
		struct Pending;
		UploadScope &ScopeOf(uint64_t world, core::Name owner);
		// Patches what a patch can bring up to date and lists the rest in `scope.Queue`.
		// @return How many meshes went to the renderer.
		size_t Walk(UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, size_t &live);
		// Converts and uploads all of the queue, or as much as the pacing allows.
		//@{
		size_t DrainAll(UploadScope &scope, engine::ecs::Store &store, Renderer &renderer);
		size_t DrainPaced(
			UploadScope &scope,
			engine::ecs::Store &store,
			Renderer &renderer,
			const EditableMeshPacing &pacing
		);
		//@}
		// Hands a finished conversion to the renderer and takes it off the queue, unless
		// the mesh was edited again meanwhile or the renderer has no room.
		size_t Commit(UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, uint64_t entity);
		// Finds out which queued meshes something draws, and how large.
		void
		MeasureDrawn(UploadScope &scope, engine::ecs::Store &store, const std::optional<core::Vector3> &eye);
		// Takes the meshes that are gone and named by nothing off the device, then notes
		// those gone since. `live` is how many noted meshes the world still has.
		void ReleaseGone(UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, size_t live);

		// A mesh whose present state is not on the device.
		struct Pending {
			core::Name Name;
			// The revisions the last walk saw, and the refresh that first saw them.
			uint32_t Mesh = 0;
			uint32_t Packing = 0;
			uint64_t Since = 0;
			// The conversion under way, and what revisions of the mesh it is of.
			std::shared_ptr<EditableConversion> Work;
			uint32_t WorkMesh = 0;
			uint32_t WorkPacking = 0;
			// The refresh that last found something drawing it, and its size over its
			// distance there, squared.
			uint64_t Drawn = 0;
			float Size = 0.0f;
			// When to offer it again after the renderer had no room, and how long the
			// next wait is.
			uint64_t RetryAt = 0;
			uint32_t Backoff = 0;
		};

		struct UploadScope {
			uint64_t World = 0;
			core::Name Owner;
			// Source revisions that jointly determine the uploaded mesh bytes.
			struct Revision {
				// Editable vertex and index revision last uploaded.
				uint32_t Mesh = 0;
				// Mesh packing policy revision last uploaded.
				uint32_t Packing = 0;
				// What it was uploaded as, to take it back once its entity is gone.
				core::Name Name;
				// Whether the resident copy is the full unpacked format with
				// unquantised streams, which a stream edit can patch in place.
				bool Patchable = false;
				// Whether this revision has triangles and could not be drawn, which was said.
				bool Refused = false;
				// How many vertices the resident copy has, zero with none.
				size_t Vertices = 0;
			};
			std::unordered_map<uint64_t, Revision> Revisions;
			// Entities that are gone with their meshes still on the device.
			std::vector<std::pair<uint64_t, core::Name>> Gone;
			// When the rows that may name a mesh last changed, kept while one of `Gone`
			// is still named. Zero looks again.
			uint64_t Naming = 0;
			// The write epochs at which every mesh was done, zero for one that is not known.
			// With the epoch of `Visual` while ground is left out because it is not seen.
			std::array<uint64_t, 3> Settled{};
			bool Hidden = false;
			// What is not on the device in its present state, by entity, and the entity
			// behind each content name in it.
			std::unordered_map<uint64_t, Pending> Queue;
			std::unordered_map<uint32_t, uint64_t> QueuedNames;
			// Counts the refreshes, for what waits a number of them.
			uint64_t Refreshes = 0;
			// The refresh that last looked which queued meshes are drawn.
			uint64_t Measured = 0;
		};
		// A resident mesh of which numbers moved and nothing else.
		struct Moved {
			engine::ecs::Entity Entity;
			const engine::scene::EditableMesh *Mesh = nullptr;
			UploadScope::Revision *Resident = nullptr;
			bool Done = false;
		};
		static bool MayPatch(const UploadScope::Revision &resident, const engine::scene::EditableMesh &mesh);
		size_t
		Patch(UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, std::span<Moved> moved);
		std::vector<UploadScope> Scopes;
		size_t LookedAt = 0;
		std::unique_ptr<EditableConversions> Conversions;
		AutomaticMeshLodUploader Lods;
	};
}
