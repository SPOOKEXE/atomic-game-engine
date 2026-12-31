#pragma once

// The pieces of a stack of biomes on one mesh, found once by a compute pass.
//
// Cut from slices alone, every pixel of every slice looks up which seats are near and which
// biomes lie there. Neither changes from frame to frame. So `scatter-points.glsl` asks both once
// for a mesh, a stack and a size, and writes a point for each piece that grows. A slice is then
// one small quad for each piece that reaches it, and its pixels work out one piece and no more.
//
// The first pass counts, and a few frames later its counts come back and a buffer that fits is
// filled. Until then, and for a part with too many pieces, the slices look them up themselves.
//
// @tier L12 · client

#include "RendererAccess.hpp"

#include <engine/scene/materials/ScatterStyle.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>

namespace engine::render {
	struct MeshEntry;

	// A piece is told apart until a pixel is this share of what has to be told apart of it:
	// `ScatterSeen` in engine-scatter.glsl.
	inline constexpr float SCATTER_TOLD_APART = 0.9f;

	// One piece in the buffer; `fin-corner.glsl` takes it apart.
	struct ScatterPoint {
		// Where it stands, in the space of the mesh times the scale of the instance.
		std::array<float, 3> Root{};
		// The skin's normal there, octahedral.
		uint32_t Normal = 0;
		// The row of its pictures, how it is turned, its tint and how much light reaches it.
		std::array<uint32_t, 2> Own{};
		// How wide its quads are, and how high it is.
		std::array<uint32_t, 2> Extent{};
	};
	static_assert(sizeof(ScatterPoint) == 32, "two rows of four words in scatter-points.glsl");

	// What the renderer keeps of a stack's texels.
	struct ScatterStack {
		uint32_t Pieces = 0;
		// Whether a biome asks which way the skin faces, so that turning a part moves pieces.
		bool Faces = false;
		// Of each piece, tallest first: its share of the height, how far apart they stand, and how
		// large what has to be told apart of it is, both as shares of the size.
		std::array<float, scene::MAXIMUM_SCATTER_PIECES> Tall{}, Spacing{}, Feature{};
		// And a number for all that says what it looks like, whatever stack it is in: equal ones share
		// their pictures. What says where it stands is left out.
		std::array<uint64_t, scene::MAXIMUM_SCATTER_PIECES> Look{};
		// Between which heights the surface of a piece lies over the middle of its tile, and how much
		// higher that is at the end of the tile along x, as shares of the piece's height. The depth of
		// its quads goes by it: no pixel of them writes one.
		std::array<glm::vec3, scene::MAXIMUM_SCATTER_PIECES> Surface{};
		// Whether it is a tuft, and whether it wears one of the Material's pictures.
		std::array<bool, scene::MAXIMUM_SCATTER_PIECES> Tuft{}, Pictured{};

		static ScatterStack Of(std::span<const float> texels);
	};

	class ScatterPoints {
	  public:
		// More pieces than these on one part are left to the slices.
		static constexpr uint32_t MOST_POINTS = 1u << 18;
		// More passes than these in one frame would hold it up when many new parts come into view.
		static constexpr uint32_t MOST_PASSES = 24;

		struct Ask {
			const MeshEntry &Mesh;
			glm::vec3 Scale{1.0f};
			glm::vec3 Place{0.0f};
			glm::quat Turn{1.0f, 0.0f, 0.0f, 0.0f};
			// Whether the stack lies over the world. Its pieces are then found again wherever
			// the part comes to rest, and left to the slices while it moves.
			bool World = false;
			// Metres a length of 1 is.
			float Size = 1.0f;
			// The name of the stack's text, its texels and what is known of them.
			uint32_t Text = 0;
			SDL_GPUTexture *Texels = nullptr;
			const ScatterStack &Stack;
		};

		struct Set {
			SDL_GPUBuffer *Points = nullptr;
			// Where the points of each piece end. They lie tallest piece first.
			std::array<uint32_t, scene::MAXIMUM_SCATTER_PIECES> Ends{};
			ScatterStack Stack;
		};

		// The pieces of a part, or null while they are looked for or when there are too many.
		// May be called while a pass is recorded: it submits commands of its own.
		const Set *Find(RendererAccess::Impl &state, const Ask &ask);

		void Release(SDL_GPUDevice *device);

	  private:
		enum class Phase : uint8_t { Asked, Counting, Ready, Refused };
		struct Entry {
			Phase Stage = Phase::Asked;
			Set Found;
			uint64_t Asked = 0, Used = 0;
			SDL_GPUBuffer *Counts = nullptr;
			SDL_GPUTransferBuffer *Readback = nullptr;
			SDL_GPUFence *Fence = nullptr;
		};

		// Runs the pass over the mesh. With no points it counts and asks for the counts back.
		bool Run(RendererAccess::Impl &state, const Ask &ask, Entry &entry, uint32_t points);
		void Collect(RendererAccess::Impl &state, const Ask &ask, Entry &entry);
		static void Drop(SDL_GPUDevice *device, Entry &entry);
		// Whether this frame may have one more pass.
		bool Affords(uint64_t frame);
		// Forgets what no picture has worn for some seconds.
		void Trim(RendererAccess::Impl &state);

		std::unordered_map<uint64_t, Entry> Entries;
		// For plain vertices and for packed ones.
		std::array<SDL_GPUComputePipeline *, 2> Pipelines{};
		uint64_t Trimmed = 0;
		// How many passes the last frame that had one had.
		uint64_t PassFrame = 0;
		uint32_t Passes = 0;
		bool Broken = false;
	};
}
