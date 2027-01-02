#pragma once

// From `scene::EditableMesh` attributes to resident imagegraph data sources.
//
// The GPU evaluator samples textures, so a host names each `image.mesh_attribute`
// and `image.mesh_capsules` node as a data `image.source` before `SetImageGraph` and provides the
// tile when an evaluation needs it. The name hashes the node's properties, the mesh
// entity and its revision, so it identifies the pixels: an unchanged mesh is not
// rasterized while its outputs stand, and a tile may be dropped once it has been read.
//
// @tier L12 · client

#include <engine/assets/Texture.hpp>
#include <engine/core/Name.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/ImageGraphBinding.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct EditableMesh;
}

namespace engine::render {
	class Renderer;

	// Copies positions, UVs, triangles and one free attribute channel (empty when the mesh
	// has none there); false only for a channel past the last.
	bool CopyMeshAttribute(const scene::EditableMesh &, uint32_t channel, imagegraph::MeshAttributeData &out);

	// Resolves `editable-mesh://` references in one world for CPU evaluation.
	imagegraph::MeshResolver EditableMeshResolver(const ecs::Store &);

	// Names, rasterizes and uploads mesh attribute tiles for graph evaluations. Large
	// tiles rasterize on a worker. A tile leaves when a newer revision of its mesh replaces it;
	// past BUDGET the least recent leave first.
	class ImageGraphMeshUploader {
	  public:
		// Resident tile bytes kept for graphs that may be edited and evaluated again.
		static constexpr size_t BUDGET = size_t(2048) * 1024 * 1024;
		// Bytes of a large tile uploaded per call.
		static constexpr size_t BAND_BYTES = size_t(16) * 1024 * 1024;
		// Largest tile rasterized inside Provide rather than on a worker: under a millisecond of a
		// frame that has other work to do.
		static constexpr size_t INLINE_PIXELS = size_t(128) * 128;

		// Inside the owning world. Rewrites every mesh-reading node of a resolved graph
		// as a data source in owner's namespace and appends its content-addressed binding.
		// Refusal leaves resolved partly rewritten.
		bool Lower(
			const ecs::Store &,
			core::Name owner,
			imagegraph::Document &resolved,
			std::vector<ImageGraphSourceBinding> &bindings,
			imagegraph::Diagnostic &
		);
		// Inside the owning world. Folds what lowering a resolved graph that reads `meshes` (the
		// references of its mesh nodes) depends on besides the graph: each mesh's entity and
		// revision, and the names Lower has made. Equal values mean an unchanged graph would be
		// lowered exactly as last time, so a host may keep the result.
		uint64_t LoweringSignature(const ecs::Store &, std::span<const std::string> meshes) const;
		// Inside the owning world. Works toward the tile `ImageGraphNeededSource`
		// named for this graph; call again each frame until the evaluation stops asking.
		// One tile is made at a time. False with a diagnostic when it cannot be made.
		bool
		Provide(const ecs::Store &, Renderer &, core::Name owner, core::Name tile, imagegraph::Diagnostic &);
		// Drops every tile in a namespace that is no longer evaluated.
		void Forget(Renderer &, core::Name owner);

	  private:
		struct RasterResult {
			assets::TextureData Texture;
			core::ChannelLayout Layout;
			imagegraph::Diagnostic Diagnostic;
		};
		struct Tile {
			// A mesh attribute or mesh capsules operation.
			imagegraph::Operation Node;
			bool Wide = false;
		};
		struct Upload {
			core::Name Owner;
			core::Name Texture;
			size_t Bytes = 0;
			// The tile this is one mesh revision of.
			uint64_t Slot = 0;
		};
		struct Raster {
			core::Name Owner;
			core::Name Texture;
			uint64_t Slot = 0;
			parallel::Arrival<RasterResult> Result;
		};
		struct Finished {
			core::Name Owner;
			core::Name Texture;
			uint64_t Slot = 0;
			RasterResult Result;
		};
		// Uploads the next band of a finished raster; false with a diagnostic on refusal.
		bool Advance(Renderer &, imagegraph::Diagnostic &);
		// Least recently uploaded first.
		std::vector<Upload> Uploads;
		std::optional<Raster> Running;
		std::optional<Finished> Uploading;
		// The node each name Lower produced rasterizes.
		std::unordered_map<uint64_t, Tile> Named;
		// Counts every time Named was emptied, so LoweringSignature changes with it.
		uint64_t Forgotten = 0;
		// Rasterizes, and frees the pixels of an uploaded tile, off the calling thread.
		parallel::TaskScope Work{
			"render.mesh-tile", parallel::TaskLane::Background, core::ProfileCategory::Render
		};
	};

	// Whether any node of a document reads a host mesh (mesh attribute or mesh capsules).
	bool HasMeshAttributes(const imagegraph::Document &);
}
