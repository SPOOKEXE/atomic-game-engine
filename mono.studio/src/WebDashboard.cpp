#include "EditorState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/render/diagnostics/GpuMemoryGraph.hpp>
#include <engine/world/Universe.hpp>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_misc.h>

#include <algorithm>
#include <imgui.h>
#include <string>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <utility>

namespace studio {
	bool Editor::StartDashboard(uint16_t port) {
		State->WebFailure.clear();
		const bool started = State->Web.Start({
			.Port = port,
			.Program = "studio",
			.Unit = "frame",
			.BudgetMilliseconds = 1000.0f / 60.0f,
		});
		if (!started)
			State->WebFailure =
				"Port " + std::to_string(port) + " cannot be opened. Another program may have it.";
		return started;
	}

	void Editor::DrawDashboard() {
		if (!State->ShowWeb) return;
		if (!BeginPanel("Web Dashboard", &State->ShowWeb)) {
			ImGui::End();
			return;
		}

		engine::dashboard::Dashboard &web = State->Web;
		const bool running = web.IsRunning();
		if (running) {
			ImGui::TextColored(ImVec4(0.4f, 0.8f, 0.4f, 1.0f), "running");
			ImGui::SameLine();
			ImGui::Text("at %s", web.Address().c_str());
		} else {
			ImGui::TextDisabled("stopped");
		}

		// The field is what the next start opens. While the page runs it may show another
		// port than the one that is open, so it cannot be changed then.
		ImGui::BeginDisabled(running);
		ImGui::SetNextItemWidth(120.0f);
		if (ImGui::InputInt("Port", &State->WebPort, 0))
			State->WebPort = std::clamp(State->WebPort, 0, 65535);
		ImGui::EndDisabled();
		ImGui::SetItemTooltip("0 takes any free port. Only programs on this machine can reach it.");

		if (ImGui::Button(running ? "Stop###toggle" : "Start###toggle", ImVec2(120.0f, 0.0f))) {
			if (running) {
				web.Stop();
				State->WebFailure.clear();
			} else {
				StartDashboard(static_cast<uint16_t>(State->WebPort));
			}
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(!web.IsRunning());
		if (ImGui::Button("Open in Browser")) {
			State->WebFailure = SDL_OpenURL(web.Address().c_str())
									? std::string()
									: std::string("No browser was opened: ") + SDL_GetError();
		}
		ImGui::SameLine();
		if (ImGui::Button("Copy Address")) ImGui::SetClipboardText(web.Address().c_str());
		ImGui::EndDisabled();

		if (!State->WebFailure.empty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.9f, 0.45f, 0.4f, 1.0f));
			ImGui::TextWrapped("%s", State->WebFailure.c_str());
			ImGui::PopStyleColor();
		}

		ImGui::Spacing();
		ImGui::TextWrapped(
			"The CPU and GPU frame graphs, the memory graphs, every world with its tick rate, the threads "
			"and "
			"the network as a page in a browser."
		);
		ImGui::TextDisabled("The profilers record while it runs, so Studio is a little slower.");
		ImGui::End();
	}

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
