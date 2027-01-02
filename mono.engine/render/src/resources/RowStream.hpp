#pragma once

// An index stream of rows for draws whose parts are no neighbours in the draw order.
//
// A pass finds out what goes together while it is being recorded, too late to copy anything in the
// commands it is in. The rows go in commands of their own, which run before those.
//
// @tier L12 · client

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <span>

namespace engine::render {
	class RowStream {
	  public:
		RowStream() = default;
		RowStream(const RowStream &) = delete;
		RowStream &operator=(const RowStream &) = delete;
		~RowStream() {
			Release();
		}
		// To be called before the device goes.
		void Release();

		// @param rows What `gl_InstanceIndex` counts in. May be sent any number of times a frame: what is
		//             bound already keeps its own rows.
		// @return The buffer to hand to `BindInstanceBuffers`, or null when it cannot be had.
		SDL_GPUBuffer *Send(SDL_GPUDevice *device, std::span<const uint32_t> rows);
		// The same within a frame's own commands, for rows that are known before a pass is open.
		SDL_GPUBuffer *
		Send(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, std::span<const uint32_t> rows);

	  private:
		bool Reserve(SDL_GPUDevice *device, uint32_t rows);
		// Writes the rows where the copy takes them from.
		bool Fill(SDL_GPUDevice *device, std::span<const uint32_t> rows);
		bool Copy(SDL_GPUCommandBuffer *command, std::span<const uint32_t> rows);

		SDL_GPUDevice *Device = nullptr;
		SDL_GPUBuffer *Buffer = nullptr;
		SDL_GPUTransferBuffer *Transfer = nullptr;
		uint32_t Capacity = 0;
	};
}
