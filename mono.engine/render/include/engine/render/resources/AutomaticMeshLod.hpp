#pragma once

// Automatic mesh LOD artifacts built from authored scene policy and published
// through renderer residency.
//
// @tier L12 · client

#include <engine/assets/MeshDecimate.hpp>
#include <engine/core/Name.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/world/Universe.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct EditableMesh;
	struct EditableMeshFit;
}

namespace engine::render {
	class Renderer;
	enum class MeshCopyStatus : uint8_t;

	// One derived mesh level and the worlds that requested it.
	struct AutomaticMeshLodArtifact {
		// Content name shared by matching source meshes.
		core::Name Name;
		// Host-side mesh bytes awaiting renderer upload.
		assets::MeshData Data;
		// Worlds that should retain this derived level.
		std::vector<world::WorldId> Worlds;
		// Which source vertices each level vertex blends. Filled only for an
		// editable source, so the level can follow its stream edits.
		assets::MeshVertexSources Sources;
	};

	// Builds every missing automatic level requested by the selected worlds.
	//
	// Matching inputs share one artifact. This function only reads world state
	// and builds host data, so callers can test planning without a GPU.
	//
	// @param store The world containing LOD policy and mesh data.
	// @param base The source mesh name.
	// @param mesh The authored source mesh data.
	// @return Derived artifacts grouped by matching requested level.
	std::vector<AutomaticMeshLodArtifact>
	BuildAutomaticMeshLods(ecs::Store &store, const core::Name &base, const assets::MeshData &mesh);

	// Builds missing automatic levels for selected worlds from one source mesh.
	//
	// @param universe The universe whose world state supplies LOD policy.
	// @param worlds The worlds to include in the build.
	// @param base The source mesh name.
	// @param mesh The authored source mesh data.
	// @param elsewhere Asked for each level by its artifact name. True means
	//        somebody else supplies it, such as a manifest that holds it cooked,
	//        and it is not built.
	// @return Derived artifacts grouped by matching requested level.
	std::vector<AutomaticMeshLodArtifact> BuildAutomaticMeshLods(
		world::Universe &universe,
		std::span<const world::WorldId> worlds,
		const core::Name &base,
		const assets::MeshData &mesh,
		const std::function<bool(const core::Name &)> &elsewhere = {}
	);

	// Uploads a built batch and records each admitted artifact in its worlds.
	//
	// Returns the number of artifacts admitted by at least one content owner.
	//
	// @param universe The universe whose worlds retain the artifacts.
	// @param renderer The renderer receiving the mesh uploads.
	// @param owners Content owners allowed to retain artifacts.
	// @param artifacts Built mesh levels to upload.
	// @return The number of artifacts admitted by at least one owner.
	size_t PublishAutomaticMeshLods(
		world::Universe &universe,
		Renderer &renderer,
		std::span<const core::Name> owners,
		std::span<const AutomaticMeshLodArtifact> artifacts
	);

	// Tracks asynchronous automatic LOD builds and publishes completed artifacts.
	class AutomaticMeshLodUploader {
	  public:
		// Refreshes automatic levels requested by a world and uploads them.
		//
		// @param store The world containing LOD policy and mesh data.
		// @param renderer The renderer receiving completed mesh levels.
		// @param owner The content owner retaining uploaded artifacts.
		// @param includeEditable Whether editable meshes participate.
		// @return The number of artifacts admitted by at least one owner.
		size_t
		Refresh(ecs::Store &store, Renderer &renderer, core::Name owner = {}, bool includeEditable = true);
		// Refreshes automatic levels for an explicitly supplied source mesh.
		//
		// @param store The world containing LOD policy.
		// @param renderer The renderer receiving completed mesh levels.
		// @param base The source mesh name.
		// @param mesh The authored source mesh data.
		// @param owner The content owner retaining uploaded artifacts.
		// @param welds Empty, or one canonical point per source vertex.
		// @return The number of artifacts admitted by at least one owner.
		size_t RefreshSource(
			ecs::Store &store,
			Renderer &renderer,
			const core::Name &base,
			const assets::MeshData &mesh,
			core::Name owner = {},
			std::span<const uint32_t> welds = {}
		);
		// Moves the vertices of an editable source's resident levels to match
		// its current streams, without reducing again.
		//
		// Positions and texture coordinates come out exactly as a rebuild
		// would make them; normals are the normalised blend of the source
		// normals. A level still being built is left to its completion, which
		// reads the current streams before it uploads.
		//
		// @param base The source mesh name.
		// @param mesh The editable source, unchanged in topology since its
		//        levels were requested.
		// @param fit The box the source is placed by, or null for its own.
		// @param patched Incremented per level moved.
		// @return `false` when a level cannot follow and the caller must call
		//         `RefreshSource` instead.
		bool FollowSource(
			ecs::Store &store,
			Renderer &renderer,
			const core::Name &base,
			const scene::EditableMesh &mesh,
			const scene::EditableMeshFit *fit,
			core::Name owner,
			size_t &patched
		);
		// Drops all pending and retained work for one world.
		//
		// @param identity The stable world identity to forget.
		void ForgetWorld(uint64_t identity);
		// Drops all pending and retained work for one content owner.
		//
		// @param owner The content owner to forget.
		void ForgetOwner(core::Name owner);

	  private:
		struct Request {
			core::Name Name;
			float Ratio = 0.0f;
			scene::LodStrategy Strategy = scene::LodStrategy::None;
			bool operator==(const Request &) const = default;
		};
		struct Job {
			uint64_t World = 0;
			core::Name Owner;
			core::Name Base;
			uint64_t Generation = 0;
			uint64_t SourceRevision = 0;
			parallel::Arrival<std::vector<AutomaticMeshLodArtifact>> Result{"mesh levels"};
			parallel::TaskScope Work{
				"render.mesh-lod", parallel::TaskLane::Background, core::ProfileCategory::Assets
			};
		};
		struct Queued {
			uint64_t Ticket = 0;
			uint64_t Generation = 0;
			uint64_t SourceRevision = 0;
			assets::MeshData Mesh;
			std::vector<Request> Requests;
			std::vector<uint32_t> Welds;
			bool Blend = false;
		};
		// A resident level of an editable source and how to re-derive it.
		struct Followed {
			core::Name Name;
			assets::MeshVertexSources Sources;
		};
		struct Source {
			core::Name Base;
			std::vector<core::Name> Artifacts;
			std::vector<Followed> Levels;
			std::vector<Request> Requested;
			bool Changed = true;
			bool UsesProvidedMesh = false;
			uint64_t Generation = 0;
			uint64_t SourceRevision = 0;
			std::unique_ptr<Queued> Next;
		};
		struct Scope {
			uint64_t World = 0;
			core::Name Owner;
			std::vector<Source> Sources;
		};
		static std::vector<Request> Requests(ecs::Store &store, core::Name base);
		static std::vector<AutomaticMeshLodArtifact> Build(
			const assets::MeshData &mesh,
			std::span<const Request> requests,
			assets::MeshDecimationCancelToken cancel,
			std::span<const uint32_t> welds,
			bool blend
		);
		void Start(uint64_t world, core::Name owner, Source &source);
		size_t Collect(ecs::Store &store, Renderer &renderer);
		size_t RefreshStored(
			ecs::Store &store,
			Renderer &renderer,
			Source &source,
			const std::vector<Request> &wanted,
			core::Name owner,
			const assets::MeshData *provided = nullptr,
			std::span<const uint32_t> welds = {}
		);
		MeshCopyStatus ResolveSource(
			ecs::Store &store,
			Renderer &renderer,
			const Source &source,
			core::Name owner,
			assets::MeshData &out
		);
		bool SourceRevision(
			ecs::Store &store, Renderer &renderer, const Source &source, core::Name owner, uint64_t &out
		);
		void InvalidateSource(ecs::Store &store, Renderer &renderer, Source &source, core::Name owner);
		bool RetainsArtifact(core::Name owner, core::Name artifact) const;
		bool RetainsArtifact(uint64_t world, core::Name owner, core::Name artifact) const;
		void ReleaseArtifacts(
			ecs::Store &store, Renderer &renderer, core::Name owner, std::span<const core::Name> artifacts
		);
		std::vector<Scope> Scopes;
		std::unique_ptr<Job> Active;
		std::vector<std::unique_ptr<Job>> Completed;
		uint64_t NextTicket = 0;
	};
}
