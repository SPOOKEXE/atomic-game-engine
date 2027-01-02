#pragma once

// The climates of a world's round bodies on the device, as `scene/planets/PlanetPicture.hpp` has them.
//
// Workers paint a small picture first, which is there within some frames, and then the whole one,
// a few rows at a time so that the ground itself is not kept waiting.
//
// @tier L12 · client

#include <engine/parallel/Tasks.hpp>
#include <engine/scene/planets/PlanetPicture.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace engine::render {
	class PlanetClimates {
	  public:
		struct Bound {
			// A cube array, one cube for each body with a `PlanetPictureSide`, in the order of
			// `RoundGround::Bodies`.
			SDL_GPUTexture *Cubes = nullptr;
			// Texels a face is long, or zero while there is no picture of these bodies yet.
			uint32_t Side = 0;
			// Whether a better one is on its way.
			bool Arriving = false;
		};

		// The pictures of some bodies, or a grey one for null. Between passes.
		Bound
		Get(SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			const std::shared_ptr<const scene::RoundGround> &round,
			uint64_t frame);
		// How many texels of a picture `side` wide a face of one land really is, which has no finer
		// ones to show.
		static uint32_t SideFor(const scene::PlanetGround &land, uint32_t side);
		// Lets go of the pictures that nobody asked for in `kept` frames.
		void Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept);
		void Release(SDL_GPUDevice *device);

	  private:
		// A picture that workers paint.
		struct Work {
			explicit Work(std::shared_ptr<const scene::RoundGround> of, uint32_t side);
			std::shared_ptr<const scene::RoundGround> Of;
			// Those of its lands that are painted, no finer than each has something to show.
			struct Painted {
				const scene::PlanetGround *Ground = nullptr;
				uint32_t Side = 0;
				size_t First = 0;
			};
			std::vector<Painted> Lands;
			uint32_t Side = 0;
			std::vector<scene::PlanetTexel> Texels;
			// The land whose rows are handed out and how many of them are, faces sent, and what they
			// were sent to.
			size_t Land = 0;
			uint32_t Rows = 0, Faces = 0;
			SDL_GPUTexture *Cubes = nullptr;
			// Last, so that its tasks end before what they write to.
			parallel::TaskScope Scope;
		};
		struct Held {
			uint64_t Signature = 0, Seen = 0;
			SDL_GPUTexture *Cubes = nullptr;
			uint32_t Side = 0;
			std::unique_ptr<Work> Next;
			// The device refused one, so none is asked for again.
			bool Refused = false;
		};

		// Whether the picture is whole on the device.
		static bool Step(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, Held &held);
		static void Drop(SDL_GPUDevice *device, Held &held);

		std::vector<Held> Pictures;
		SDL_GPUTexture *None = nullptr;
	};
}
