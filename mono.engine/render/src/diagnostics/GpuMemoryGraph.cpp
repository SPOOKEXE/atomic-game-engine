#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/render/Renderer.hpp>
#include <engine/render/diagnostics/GpuMemoryGraph.hpp>

namespace engine::render {
	void AddGpuMemory(const Renderer &renderer, bool precise, std::vector<core::MemoryRow> &rows) {
		if (auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device); device != nullptr)
			gpu::AddMemoryRows(device, precise, rows);
	}

	void AddMeshCopies(const Renderer &renderer, std::vector<core::MemoryRow> &rows) {
		const auto &state = RendererAccess::State(renderer);
		if (state == nullptr) return;
		rows.push_back(
			{.Name = "mesh copies",
			 .System = core::ProfileCategory::Render,
			 .Bytes = state->Meshes.HostHeldBytes(),
			 .Count = state->Meshes.Count()}
		);
	}
}
