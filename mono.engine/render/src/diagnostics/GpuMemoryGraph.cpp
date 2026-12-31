#include "resources/GpuHeap.hpp"

#include <engine/render/Renderer.hpp>
#include <engine/render/diagnostics/GpuMemoryGraph.hpp>

namespace engine::render {
	void AddGpuMemory(const Renderer &renderer, bool precise, std::vector<core::MemoryRow> &rows) {
		if (auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device); device != nullptr)
			gpu::AddMemoryRows(device, precise, rows);
	}
}
