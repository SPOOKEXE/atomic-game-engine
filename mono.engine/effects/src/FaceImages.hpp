#pragma once

// The `Decal` and `Texture` rows of one world as quads, kept from picture to
// picture.
//
// A place imported from elsewhere can have 160,000 of them on parts that never
// move. So the store is asked what was written and what came or went, and only
// that is looked at. A look compares what the quad was made from, so a write
// that says nothing new makes nothing again.
//
// **The parts are kept beside the images**, because a part that moves takes all
// of its images along and is asked for once.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/effects/Ribbon.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::effects {

	// A world resource, never saved: a load makes the quads again from their rows.
	struct FaceImages {
		static constexpr uint32_t NONE = 0xFFFF'FFFFu;

		// A part with images on it, and what they were last made from.
		struct Carrier {
			ecs::Entity Part;
			core::CFrame Drawn;
			core::Vector3 HalfExtent;

			// The first of its images.
			uint32_t First = NONE;

			// Whether it has a size and a place at all.
			bool Placed = false;

			// Drawn between two ticks, so the clock alone moves it. In `Between`.
			bool Moving = false;

			// A limb of a character, as no write tells of a pose. In `Posed`.
			bool Posed = false;
			bool Touched = false;
		};

		// One row that shows an image. Its vertices are at four times its index
		// for as long as it lives, wherever its row and its run go.
		struct Image {
			ecs::Entity Instance;
			uint32_t Carrier = NONE;

			// The other images of the same part.
			uint32_t Next = NONE;
			uint32_t Previous = NONE;

			// Which run draws it, if one does.
			uint32_t Run = NONE;
			bool Tiled = false;
			bool Drawn = false;
			bool Placed = false;
			bool Touched = false;
		};

		// The rows of one component in the order the store walks them, which is
		// the order they are drawn in.
		struct Rows {
			std::vector<ecs::Entity> Instances;
			std::vector<uint32_t> Images;
			std::unordered_map<uint64_t, uint32_t> ImageOf;
		};

		// What the store said when it was last asked.
		struct Look {
			uint64_t Identity = 0;
			uint64_t Layout = 0;
			uint64_t Decals = 0;
			uint64_t Textures = 0;
			uint64_t Transforms = 0;
			uint64_t Previous = 0;
			uint64_t Bounds = 0;
			uint64_t Tree = 0;
			uint64_t Tick = 0;
			float Alpha = 0.0f;
			bool AdoptOnly = false;
			ecs::Entity PosedRoot;
		};

		std::vector<Carrier> Carriers;
		std::vector<Image> Images;
		std::vector<uint32_t> FreeCarriers;
		std::vector<uint32_t> FreeImages;
		std::unordered_map<uint64_t, uint32_t> CarrierOf;
		Rows Decals;
		Rows Textures;

		// The carriers the clock moves, and those that follow a pose.
		std::vector<uint32_t> Between;
		std::vector<uint32_t> Posed;

		std::vector<RibbonVertex> Vertices;
		std::vector<RibbonRun> Runs;
		std::vector<uint64_t> VertexRevisions;
		std::vector<FaceRunChunk> RunChunks;
		Look Seen;

		// How many quads the last sync made, and how many parts it looked at.
		size_t Made = 0;
		size_t Looked = 0;
	};

	// Gives a world what its quads are kept in and followed by.
	void WatchFaceImages(ecs::Store &store);

	// Brings a world's quads up to date.
	//
	// @param store The world.
	// @return What it keeps, or null in a world that never had an image.
	const FaceImages *SyncFaceImages(ecs::Store &store);

	// Makes the vertices of the quads the whole of a stream, copying only the
	// chunks it does not hold already.
	//
	// @param faces  What the world keeps, or null for no images.
	// @param output The stream.
	void CarryFaceVertices(const FaceImages *faces, RibbonBuffer &output);

	// Makes some runs and those of the quads behind them all the runs there are,
	// on the same terms.
	//
	// @param before The runs to be drawn first.
	void CarryFaceRuns(const FaceImages *faces, std::span<const RibbonRun> before, RibbonBuffer &output);
}
