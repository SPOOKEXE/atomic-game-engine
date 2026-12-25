#pragma once

// The rivers and ponds of smooth ground where they are too far off to have water of
// their own: `terrain-rivers.glsl` paints them on the ground, each pixel by the share
// of it that lies in the water. So a stream thinner than a pixel is a faint line that
// lies still, and it follows the ground however coarse that is drawn.

#include <engine/scene/terrain/RiverNetwork.hpp>

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace engine::render {
	// The most metres from the eye at which a river is painted on the ground and has no water
	// of its own any more, as `river-switch.glsl` has it. See `scene::RiverSwitchMetres`.
	inline constexpr float RIVER_SWITCH_LAST = 3720.0f;

	// A network as the shader reads it, in words of 32 bits.
	struct TerrainRiverTable {
		// First `SquareStarts`, whose numbers count from the first entry, then the entries
		// and then rows of four floats: one for each point, then two for each pond. An
		// entry is the number of a row, and its top bit marks a pond.
		std::vector<uint32_t> Words;
		uint32_t FirstEntry = 0;
		// A multiple of four.
		uint32_t FirstRow = 0;
		// Metres across the narrowest water in it.
		float Narrowest = 0.0f;
	};

	TerrainRiverTable PackTerrainRivers(const scene::RiverNetwork &network);

	// The tables of the networks that are looked at, on the device.
	class TerrainRivers {
	  public:
		struct Bound {
			SDL_GPUBuffer *Rows = nullptr;
			uint32_t FirstEntry = 0, FirstRow = 0;
			float Narrowest = 0.0f;
		};

		// The table of a network, sent the first time it is asked for. Between passes.
		//
		// @return A buffer without rivers for no network, and nothing only when the device
		//         has no room for that.
		Bound
		Get(SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			const std::shared_ptr<const scene::RiverNetwork> &network,
			uint64_t frame);
		// Lets go of the tables that nobody asked for in `kept` frames.
		void Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept);
		void Release(SDL_GPUDevice *device);

	  private:
		struct Held {
			// Keeps its address from being another network's.
			std::shared_ptr<const scene::RiverNetwork> Of;
			Bound Table;
			uint64_t Seen = 0;
		};
		std::vector<Held> Tables;
		SDL_GPUBuffer *None = nullptr;
	};
}
