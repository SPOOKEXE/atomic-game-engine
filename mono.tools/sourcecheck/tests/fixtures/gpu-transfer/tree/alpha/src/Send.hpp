#pragma once

#include <SDL3/SDL_gpu.h>

namespace alpha {
	inline void Send(
		SDL_GPUCopyPass *copy, const SDL_GPUTransferBufferLocation &from, const SDL_GPUBufferRegion &to
	) {
		SDL_UploadToGPUBuffer(copy, &from, &to, false);
	}
}
