// The parts of the editor that bake `LightProbeVolume`s and `ReflectionProbe`s: the button in Properties, the
// step in the view of their world, and the edit that puts a picture in.

#include "EditorState.hpp"
#include "LightProbeBaking.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/View.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <imgui.h>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>

namespace studio {
	using engine::ecs::Store;

	void Editor::StepLightProbes(WorldId world, const engine::render::View &view) {
		LightProbeBaking &baking = State->LightProbes;
		if (baking.Queue.empty()) return;
		const auto worlds = Universe->Worlds();
		if (std::ranges::find(worlds, baking.Queue.front().World) == worlds.end()) {
			baking.Drop("not baked: the world is gone");
			return;
		}
		if (!baking.Wants(world) || IsRunning(world)) return;
		const std::string name(Universe->NameOf(world).Text());
		Universe->Enter(world, [&](Store &store) { baking.Step(Renderer, store, name, view); });
		if (baking.Bytes.empty()) return;
		const auto recording = Commands->TryBeginRecording("Bake light probes");
		if (!recording) {
			baking.Drop("not baked: finish the active edit first");
			return;
		}
		bool landed = false;
		std::string error = "the world is busy";
		const std::string content = baking.Content;
		const std::vector<std::byte> bytes = baking.Bytes;
		Universe->Enter(world, [&](Store &store) {
			error.clear();
			landed = baking.Land(store, *Commands, engine::assets::DefaultLocalPaths().Baked, error);
		});
		FinishRecording(*recording, landed ? FinishOperation::Commit : FinishOperation::Cancel);
		if (landed) {
			RegisterBakedAsset(bytes, content);
			MarkModified();
		} else if (!error.empty() && !baking.Bytes.empty()) {
			baking.Drop("not baked: " + error);
		}
	}

	void Editor::DrawLightProbeBake(const Store &store, engine::ecs::Entity volume) {
		const auto *probes = store.Get<engine::scene::LightProbes>(volume);
		const auto *reflection = store.Get<engine::scene::ReflectionProbe>(volume);
		if (probes == nullptr && reflection == nullptr) return;
		LightProbeBaking &baking = State->LightProbes;
		if (probes != nullptr) {
			const engine::scene::ProbeGrid grid = engine::scene::ProbeGridOf(probes->Size, probes->Spacing);
			ImGui::TextDisabled(
				"%u probes, %u x %u x %u", grid.Total(), grid.Counts[0], grid.Counts[1], grid.Counts[2]
			);
		}
		const bool running = IsRunning(SelectionWorld);
		if (baking.Queue.empty()) {
			ImGui::BeginDisabled(running);
			if (ImGui::Button(reflection != nullptr ? "Bake reflections" : "Bake light"))
				baking.Ask(SelectionWorld, volume);
			ImGui::SetItemTooltip(
				running					? "Stop first: a bake is of the world as it is edited"
				: reflection != nullptr ? "Traces a picture of everything that stands still round this probe"
										: "Traces the light of everything that stands still into this box"
			);
			ImGui::SameLine();
			if (ImGui::Button("Bake all")) (void)baking.AskAll(SelectionWorld, store);
			ImGui::SetItemTooltip("Every LightProbeVolume and ReflectionProbe of this world");
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::Checkbox("Show all", &ShowProbes);
			ImGui::SetItemTooltip("Balls with the light of every probe, and not of the selected one alone");
		} else {
			ImGui::ProgressBar(baking.Progress(), ImVec2(engine::ui::Scaled(180.0f), 0.0f));
			ImGui::SameLine();
			if (ImGui::Button("Stop")) baking.Cancel();
			if (baking.Queue.size() > 1) ImGui::TextDisabled("%zu more after it", baking.Queue.size() - 1);
		}
		if (!baking.Status.empty()) ImGui::TextWrapped("%s", baking.Status.c_str());
		ImGui::Separator();
	}
}
