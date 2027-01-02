#pragma once

// Which lakes of a planet a view may see, and the picture of each that tells where its water is.
//
// Workers find the lakes of a map once and paint the pictures of those that come into sight. A lake
// is drawn from the frame its picture is there.
//
// @tier L12 · client

#include <engine/parallel/Tasks.hpp>
#include <engine/water/RoundLakes.hpp>

#include <SDL3/SDL_gpu.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::render {
	class LakeMasks {
	  public:
		explicit LakeMasks(SDL_GPUDevice *device) : Device(device) {}
		LakeMasks(const LakeMasks &) = delete;
		LakeMasks &operator=(const LakeMasks &) = delete;
		~LakeMasks();

		// The lakes of some land, the largest first, or none while they are being looked for.
		std::span<const water::RoundLake>
		LakesOf(const std::shared_ptr<const scene::PlanetGround> &land, uint64_t frame);
		// The picture of one of them, or null while it is painted. Between passes, or with a null
		// `command`, which brings no new one to the device.
		SDL_GPUTexture *
		MaskOf(SDL_GPUCommandBuffer *command, const scene::PlanetGround *land, uint32_t lake, uint64_t frame);
		// Whether something is still on its way.
		[[nodiscard]] bool Arriving() const;
		// Lets go of what no view asked for in a while.
		void Sweep(uint64_t frame);

	  private:
		struct Mask {
			uint32_t Lake = 0, Side = 0;
			std::vector<uint8_t> Texels;
			std::atomic<bool> Painted{false};
			SDL_GPUTexture *Texture = nullptr;
			bool Refused = false;
			uint64_t Seen = 0;
		};
		struct Ground {
			std::shared_ptr<const scene::PlanetGround> Land;
			std::vector<water::RoundLake> Lakes;
			std::atomic<bool> Found{false};
			std::vector<std::unique_ptr<Mask>> Masks;
			uint64_t Seen = 0;
			// Last, so that its tasks end before what they write to.
			parallel::TaskScope Scope{
				"planet lakes", parallel::TaskLane::Background, core::ProfileCategory::Terrain
			};
		};
		void Drop(Ground &ground);

		SDL_GPUDevice *Device;
		std::vector<std::unique_ptr<Ground>> Grounds;
	};
}
