#include "EditorState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/render/diagnostics/GpuMemoryGraph.hpp>
#include <engine/world/Universe.hpp>

#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <utility>

namespace studio {
	void Editor::SampleDashboard() {
		ENGINE_PROFILE("dashboard.sample");
		const engine::dashboard::Wants wants = State->Web.Wanted();
		engine::dashboard::HostSample sample;
		if (Universe != nullptr) {
			sample.Worlds = engine::dashboard::ReadWorlds(*Universe, wants.WorldDetails);
			const auto name = [&](WorldId world, const char *role) {
				if (!world.IsValid()) return;
				const std::string_view wanted = Universe->NameOf(world).Text();
				for (engine::dashboard::WorldRow &row : sample.Worlds)
					if (row.Name == wanted) row.Role += row.Role.empty() ? role : ", " + std::string(role);
			};
			for (const WorldRun &run : Runs) {
				name(run.World, "playing");
				for (const std::unique_ptr<PlayLink> &link : run.Links) {
					if (link == nullptr || !link->IsRunning()) continue;
					const WorldId replica = link->ReplicaWorld();
					name(replica, "client");
					// Totals of the newest sample. A play link without a simulated network has only those.
					if (link->History().Size() > 0)
						sample.Links.push_back(
							engine::dashboard::ReadLink(
								std::string(Universe->NameOf(replica).Text()), link->History().Ago(0).Link
							)
						);
				}
			}
			name(Active, "shown");
		}
		sample.ImagesShown = static_cast<uint64_t>(FramesDrawn);
		sample.HasGpu = true;
		const engine::render::GpuMemoryStatistics gpu = Renderer.MemoryStatistics();
		sample.Gpu = {
			.LiveBytes = gpu.LiveBytes,
			.BufferBytes = gpu.BufferBytes,
			.TransferBufferBytes = gpu.TransferBufferBytes,
			.TextureBytes = gpu.TextureBytes,
			.DrawCalls = LastFrame.DrawCalls,
			.Triangles = LastFrame.Triangles,
		};
		if (wants.Memory) {
			AddCpuMemory(sample.CpuMemory);
			engine::render::AddGpuMemory(Renderer, wants.PreciseMemory, sample.GpuMemory);
			sample.PreciseMemory = wants.PreciseMemory;
		}
		State->Web.Give(std::move(sample));
	}
}
