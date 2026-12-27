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
#include <engine/render/resources/AutomaticMeshLod.hpp>
#include <engine/render/resources/MeshTable.hpp>

#include <array>
#include <cstddef>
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
	// Uploads every `scene::EditableMesh` whose revision has moved since the
	// last call.
	//
	// One instance per renderer tracks revisions separately for each store and
	// owner, so switching presented worlds preserves their upload stamps.
	class EditableMeshUploader {
	  public:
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
		// @param store    The world being drawn.
		// @param renderer The device to upload to.
		// @param owner The residency namespace for generated content names.
		// @return How many meshes were built and handed to the renderer.
		size_t Refresh(engine::ecs::Store &store, engine::render::Renderer &renderer, core::Name owner = {});
		// Refreshes automatic LODs for built-in and resident mesh sources.
		size_t
		RefreshLods(engine::ecs::Store &store, engine::render::Renderer &renderer, core::Name owner = {});

		// How many meshes the last `Refresh` looked at.
		size_t Looked() const {
			return LookedAt;
		}

		// Forget device upload stamps when a world or residency owner retires.
		// This does not release resources; Renderer owns their lifetime.
		void ForgetWorld(uint64_t identity);
		// Forgets upload stamps for one residency owner without releasing meshes.
		void ForgetOwner(core::Name owner);

	  private:
		struct UploadScope;
		// Takes the meshes that are gone and named by nothing off the device, then notes
		// those gone since. `live` is how many noted meshes the world still has.
		void ReleaseGone(UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, size_t live);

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

				// Compares both upload-relevant revisions.
				bool operator==(const Revision &other) const {
					return Mesh == other.Mesh && Packing == other.Packing;
				}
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
		};
		std::vector<UploadScope> Scopes;
		size_t LookedAt = 0;
		AutomaticMeshLodUploader Lods;
	};
}
