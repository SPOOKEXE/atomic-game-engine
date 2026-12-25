#pragma once

// Bakes what a streamed world shows of a cell that is not loaded.
//
// Each cell gets one coarse mesh with one picture (`assets::BuildProxyMesh`), and
// every block of cells gets a coarser one for further away. They are ordinary
// always-loaded parts in a folder of their own, named by the cell's `Placeholder`
// and `FarPlaceholder`, so saving, replication, shadows and mirrors need nothing
// new. Their `Visible` is off: only a viewer that streams the world draws them,
// and only while the cell itself is not there. `CellStreamer` decides that.
//
// A bake keeps every proxy whose cell has not changed since, and never touches a
// placeholder somebody made by hand.
//
// @tier L12 · shared

#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/CellGrid.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::game {

	// The limits of the proxies a world is baked with.
	struct CellProxyOptions {
		// The most triangles and the longest picture side of one cell's proxy.
		uint32_t CellTriangles = 4096;
		uint32_t CellSide = 512;
		// The same of a block's, which has sixteen times as much in it.
		uint32_t FarTriangles = 8192;
		uint32_t FarSide = 512;
		// Cells along each side of a block. One bakes no blocks.
		int32_t FarCells = 4;
		// How large a proxy is drawn at the distance it takes over, in texels to a
		// pixel. The picture is made that sharp and no sharper.
		float TexelsPerPixel = 1.0f;
		// Makes every proxy again, for when a mesh or texture changed under its
		// name.
		bool All = false;
	};

	// Where a bake reads what the parts are made of. Null for a name it does not
	// have. What it answers stays put until the bake is over.
	struct CellProxySources {
		std::function<const assets::MeshData *(core::Name)> Mesh;
		std::function<const assets::TextureData *(core::Name)> Texture;
		// Whether a proxy baked before still has this file. One that lost a file is
		// made again. Empty believes they are all there.
		std::function<bool(std::string_view)> Exists = {};
	};

	// The changes a bake makes to the world, for an editor that records them. A
	// null one is made on the store directly.
	struct CellProxyEdits {
		std::function<void(ecs::Entity)> Created;
		std::function<void(ecs::Entity)> Destroy;
		std::function<void(ecs::Entity row, core::Name property, ecs::Entity target)> Refer;
	};

	// One proxy a bake made.
	struct BakedProxy {
		// The names its mesh and picture are published under, and their bytes.
		std::string MeshContent;
		std::string PictureContent;
		std::vector<std::byte> MeshBytes;
		std::vector<std::byte> PictureBytes;
		// What it was made from, so the next bake knows whether that changed.
		assets::ContentHash Source;
		// The cell, or the block's place in blocks.
		world::CellCoordinate Coordinate;
		bool Far = false;
		// The part's box.
		core::Vector3 Centre;
		core::Vector3 Size;
		bool HasHoles = false;
		uint32_t Pieces = 0;
		uint32_t Triangles = 0;
		uint32_t SourceTriangles = 0;
		uint32_t Side = 0;
	};

	// What a proxy bake made, kept and could not make.
	struct CellProxyReport {
		std::vector<BakedProxy> Baked;
		// Proxies that still stand for what is in their cells.
		uint32_t Unchanged = 0;
		// Cells left alone because their placeholder was made by hand.
		uint32_t ByHand = 0;
		// Proxies taken away because their cells are gone or empty.
		uint32_t Removed = 0;
		// Every byte written, and every triangle the proxies stand for.
		uint64_t Bytes = 0;
		uint64_t SourceTriangles = 0;
		// Meshes and textures no source has. Such a mesh is left out and such a
		// texture is plain colour.
		std::vector<core::Name> Missing;
	};

	// Bakes a world's proxies a few at a time, on every core.
	//
	// Reads the tree once, when it is made, so the cells have to be declared
	// before and the world left alone until `Finish`.
	class CellProxyBaker {
	  public:
		// @param world The name the world's content is published under.
		CellProxyBaker(
			ecs::Store &store,
			std::string_view world,
			CellProxySources sources,
			const CellProxyOptions &options = {}
		);
		~CellProxyBaker();
		CellProxyBaker(const CellProxyBaker &) = delete;
		CellProxyBaker &operator=(const CellProxyBaker &) = delete;

		// Proxies that have to be made, and how many are.
		//@{
		size_t Total() const;
		size_t Done() const;
		//@}

		void Advance(size_t proxies);

		const CellProxyReport &Report() const;

		// Puts the parts in the world and names them by their cells. Write the
		// content first (`WriteBakedProxies`).
		//
		// @return False with `error` set when some are left to make, or the world
		//         changed meanwhile.
		bool Finish(ecs::Store &store, const CellProxyEdits &edits, std::string &error);

	  private:
		struct State;
		std::unique_ptr<State> Held;
	};

	// Writes the proxies' meshes and pictures below a content store's `baked/`
	// folder, where the publisher reads. A name follows from the bytes, so a changed
	// proxy has a new one. The old files stay, because a world saved earlier, an undo
	// step or another game with a world of this name may still ask for them.
	bool
	WriteBakedProxies(const std::filesystem::path &baked, const CellProxyReport &report, std::string &error);

	// The meshes and pictures of a world's baked proxies that `exists` does not
	// have, sorted. Without them those cells are holes until they load.
	std::vector<std::string>
	MissingProxyContent(const ecs::Store &store, const std::function<bool(std::string_view)> &exists);

	// The folder a world's baked proxies are in, or null.
	ecs::Entity CellProxyFolder(const ecs::Store &store);

	// The cells whose proxy a bake with these options would make again: they have
	// none, or their contents, the options or the world's streaming ranges are not
	// what it was baked from. Reads no content.
	std::vector<world::CellCoordinate>
	StaleCellProxies(ecs::Store &store, const CellProxyOptions &options = {});
}
