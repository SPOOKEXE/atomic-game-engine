#pragma once

// The rivers of round bodies where they are too far off to have water of their own, for the paint of
// `terrain-rivers.glsl`.
//
// A worker lays those round an eye out in a wide window of the ground, and the next before the eye
// has gone far in it.
//
// @tier L12 · client

#include "TerrainRivers.hpp"

#include <engine/parallel/Tasks.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/water/RoundRivers.hpp>

#include <SDL3/SDL_gpu.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace engine::render {
	class RoundRiverPaint {
	  public:
		struct Bound {
			// Null while there is nothing to paint.
			SDL_GPUBuffer *Rows = nullptr;
			uint32_t FirstEntry = 0, FirstRow = 0;
			float Narrowest = 0.0f;
			// Metres from the eye that they are painted to.
			float Fades = 0.0f;
			// Whose X and Z the table is in. Until the next `Get` or `Sweep`.
			const water::RiverWindow *Window = nullptr;
			// Whether a window that the eye needs is on its way.
			bool Arriving = false;
		};

		// The rivers round an eye. Between passes.
		//
		// @param from The eye from the middle of the body, in metres.
		Bound
		Get(SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			const scene::RoundGround::Body &body,
			const scene::PlanetPlace &from,
			uint64_t frame);
		// Lets go of the bodies that nobody asked for in `kept` frames.
		void Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept);
		void Release(SDL_GPUDevice *device);

	  private:
		struct Ground {
			std::shared_ptr<const scene::PlanetGround> Land;
			water::RiverWindow Window, NextWindow;
			// On the device, and what the worker made for the next one.
			TerrainRiverTable Table, Next;
			SDL_GPUBuffer *Rows = nullptr;
			bool Any = false, Asked = false;
			std::atomic<bool> Done{false};
			uint64_t Seen = 0;
			// Last, so that its task ends before what it writes to.
			parallel::TaskScope Scope{
				"far rivers", parallel::TaskLane::Background, core::ProfileCategory::Terrain
			};
		};
		std::vector<std::unique_ptr<Ground>> Grounds;
	};
}
