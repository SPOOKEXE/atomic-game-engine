#include "MemoryGraphs.hpp"

#include "EditorState.hpp"
#include "ScriptProfileModel.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/diagnostics/GpuMemoryGraph.hpp>
#include <engine/world/Universe.hpp>

#include <client/MemorySources.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <studio/Editor.hpp>
#include <utility>
#include <vector>

namespace studio {
	void Editor::DrawMemoryGraph(bool gpu) {
		MemoryGraphs &graphs = State->Memory;
		bool &open = gpu ? graphs.ShowGpu : graphs.ShowCpu;
		if (!open) return;
		// A layout saved before these panels existed opens them beside the frame graphs.
		if (const ImGuiWindowSettings *beside = ImGui::FindWindowSettingsByID(ImHashStr("GPU FrameGraph"));
			beside != nullptr && beside->DockId != 0)
			ImGui::SetNextWindowDockID(beside->DockId, ImGuiCond_FirstUseEver);
		if (BeginPanel(gpu ? "GPU Memory Graph" : "CPU Memory Graph", &open))
			(gpu ? graphs.Gpu : graphs.Cpu).Draw();
		ImGui::End();
	}

	void Editor::AddCpuMemory(std::vector<engine::core::MemoryRow> &rows) {
		if (!client::HeapTagsCountAll()) {
			if (Universe != nullptr) {
				for (const WorldId world : Universe->Worlds()) {
					if (Universe->IsRemote(world)) continue;
					const std::string_view name = Universe->NameOf(world).Text();
					Universe->Enter(world, [&](engine::ecs::Store &store) {
						client::AddWorldMemory(store, name, rows);
					});
				}
			}
			client::AddSoundMemory(State->Sounds.Catalogue, rows);
			client::AddVideoMemory(State->Videos.Catalogue(), rows);
		}
		engine::render::AddMeshCopies(Renderer, rows);
		for (const ProfiledRuntime &run : ProfiledRuntimes())
			client::AddScriptMemory(*run.Runtime, run.Client ? run.Name + " (client)" : run.Name, rows);
	}

	void Editor::SampleMemoryGraphs() {
		MemoryGraphs &graphs = State->Memory;
		const double now = engine::core::Clock::Seconds();
		if (graphs.Cpu.Due(now)) {
			ENGINE_PROFILE_CAT("memory graph.cpu", engine::core::ProfileCategory::Engine);
			std::vector<engine::core::MemoryRow> rows;
			AddCpuMemory(rows);
			graphs.Cpu.Model.Take(client::ReadCpuMemory("studio", std::move(rows), graphs.Cpu.IsPrecise()));
		}
		if (graphs.Gpu.Due(now)) {
			ENGINE_PROFILE_CAT("memory graph.gpu", engine::core::ProfileCategory::Render);
			std::vector<engine::core::MemoryRow> rows;
			const bool precise = graphs.Gpu.IsPrecise();
			engine::render::AddGpuMemory(Renderer, precise, rows);
			graphs.Gpu.Model.Take(engine::core::BuildMemoryReading("graphics card", 0, rows, precise));
		}
	}
}
