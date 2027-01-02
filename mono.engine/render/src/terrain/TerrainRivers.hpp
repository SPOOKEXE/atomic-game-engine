#pragma once

// The rivers and ponds of smooth ground where they are too far off to have water of
// their own: `terrain-rivers.glsl` paints them on the ground, each pixel by the share
// of it that lies in the water. So a stream thinner than a pixel is a faint line that
// lies still, and it follows the ground however coarse that is drawn.
//
// The roads and pads of the ground come behind them in the same buffer, for
// `terrain-works.glsl`, near and far.

#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>
#include <engine/water/RiverChannels.hpp>

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <memory>
#include <span>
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
	// How many metres past its banks a square of the second `PackTerrainRivers` lists a river, for pixels
	// that reach far out of theirs. `terrain-rivers.glsl` has the same.
	inline constexpr float RIVERS_BESIDE = 192.0f;

	// The same of rivers that no network has. What lies outside its squares is left out.
	TerrainRiverTable PackTerrainRivers(
		std::span<const water::ChannelPoint> points, std::span<const scene::RiverStretch> stretches
	);

	// Copies the words of such a table to a new buffer that fragments read. Between passes.
	//
	// @return Null when there is no room, and SDL has the reason.
	SDL_GPUBuffer *
	SendTerrainWords(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, std::span<const uint32_t> words);

	// Appends the roads and pads that have a layer, and brings the words to a multiple of
	// four first. Eight words lead them: how many squares lie along x and along z, the low
	// corner's x and z, metres along a square, and the first word of the squares' starts, of
	// their entries and of the rows. An entry is the number of a row, and its top bit marks a
	// pad. A row is four floats: one for each point of a road, then two for each pad.
	//
	// @return The first of those eight words, or zero when no work has a layer.
	uint32_t PackTerrainWorks(const scene::TerrainWorks &works, std::vector<uint32_t> &words);

	// The tables of the networks that are looked at, on the device.
	class TerrainRivers {
	  public:
		struct Bound {
			SDL_GPUBuffer *Rows = nullptr;
			uint32_t FirstEntry = 0, FirstRow = 0;
			float Narrowest = 0.0f;
			// Zero for no roads and pads.
			uint32_t FirstWork = 0;
		};

		// The table of a network and of roads and pads, sent the first time it is asked for. Between passes.
		//
		// @return A buffer without rivers for neither, and nothing only when the device
		//         has no room for that.
		Bound
		Get(SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			const std::shared_ptr<const scene::RiverNetwork> &network,
			const std::shared_ptr<const scene::TerrainWorks> &works,
			uint64_t frame);
		// Lets go of the tables that nobody asked for in `kept` frames.
		void Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept);
		void Release(SDL_GPUDevice *device);

	  private:
		struct Held {
			// Keeps its address from being another network's.
			std::shared_ptr<const scene::RiverNetwork> Of;
			std::shared_ptr<const scene::TerrainWorks> Works;
			Bound Table;
			uint64_t Seen = 0;
		};
		std::vector<Held> Tables;
		SDL_GPUBuffer *None = nullptr;
	};
}
