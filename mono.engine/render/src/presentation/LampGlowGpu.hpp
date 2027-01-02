#pragma once

// The device's copy of a view's `LampGlow`, which `volume.frag` reads.

#include <engine/render/presentation/Media.hpp>

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <memory>

namespace engine::render {
	struct LampGlowGpu {
		// Null until a view first has a glow. Every grid is the same size, so it never grows.
		SDL_GPUBuffer *Buffer = nullptr;

		// Puts `glow` on the device unless it is there already. A null one changes nothing.
		//
		// @param uploadedBytes Grows by what was sent.
		// @return False when the device refused.
		bool Upload(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			const std::shared_ptr<const LampGlow> &glow,
			uint64_t &uploadedBytes
		);

		void Release(SDL_GPUDevice *device);

	  private:
		SDL_GPUTransferBuffer *Transfer = nullptr;
		// Held, so that a new grid never has the address of the one that is up there.
		std::shared_ptr<const LampGlow> Resident;
	};
}
