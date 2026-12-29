#include "UpscaleWidgets.hpp"

#include <format>
#include <imgui.h>
#include <string>

namespace studio {
	using engine::scene::Upscaler;

	bool DrawRenderScale(
		const char *label, float &scale, Upscaler upscaler, int32_t targetLines, client::PixelSize view
	) {
		const bool open = upscaler == Upscaler::Default;
		// Temporal takes every size that any of them does.
		const Upscaler listed = open ? Upscaler::Temporal : upscaler;
		const auto named = [&](float size) {
			// Without an upscaler the usual size is not known.
			if (open && size <= 0.0f) return std::string("auto");
			const std::string drawn = client::RenderSizeText(listed, size, targetLines, view);
			return size <= 0.0f ? "auto, " + drawn : drawn;
		};
		const float held = scale <= 0.0f ? 0.0f : engine::scene::FittedRenderScale(listed, scale);
		if (!ImGui::BeginCombo(label, named(held).c_str())) return false;
		bool changed = false;
		const auto offer = [&](float size) {
			if (!ImGui::Selectable(named(size).c_str(), size == held)) return;
			scale = size;
			changed = true;
		};
		offer(0.0f);
		for (const float size : engine::scene::RenderScalesOf(listed))
			offer(size);
		ImGui::EndCombo();
		return changed;
	}

	bool DrawUpscaleTarget(const char *label, int32_t &lines, client::PixelSize view) {
		if (!ImGui::BeginCombo(label, client::TargetSizeText(lines, view).c_str())) return false;
		bool changed = false;
		for (const int32_t target : engine::scene::UpscaleTargets()) {
			if (!ImGui::Selectable(client::TargetSizeText(target, view).c_str(), target == lines)) continue;
			lines = target;
			changed = true;
		}
		ImGui::EndCombo();
		return changed;
	}

	bool DrawUpscaleSettings(
		engine::scene::UpscaleOptions &options,
		std::span<const client::UpscalerChoice> choices,
		client::PixelSize view,
		const char *decider
	) {
		const auto named = [&](Upscaler upscaler) {
			const std::string name(engine::scene::NameOf(upscaler));
			return upscaler == Upscaler::Default ? std::format("{}, as {} says", name, decider) : name;
		};
		bool changed = false;
		const std::string *refusal = nullptr;
		if (ImGui::BeginCombo("Upscaler", named(options.Method).c_str())) {
			for (const client::UpscalerChoice &choice : choices) {
				ImGui::BeginDisabled(!choice.Refusal.empty());
				if (ImGui::Selectable(named(choice.Method).c_str(), choice.Method == options.Method)) {
					options.Method = choice.Method;
					changed = true;
				}
				ImGui::EndDisabled();
				if (!choice.Refusal.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("%s", choice.Refusal.c_str());
			}
			ImGui::EndCombo();
		}
		for (const client::UpscalerChoice &choice : choices)
			if (choice.Method == options.Method && !choice.Refusal.empty()) refusal = &choice.Refusal;
		// One that was chosen on another machine, or before its library went away.
		if (refusal != nullptr) ImGui::TextWrapped("The next best draws in its place: %s", refusal->c_str());

		ImGui::BeginDisabled(options.Method == Upscaler::Default);
		changed |=
			DrawRenderScale("Render size", options.RenderScale, options.Method, options.TargetLines, view);
		changed |= DrawUpscaleTarget("Upscale to", options.TargetLines, view);
		ImGui::EndDisabled();
		ImGui::BeginDisabled(options.Method <= Upscaler::None);
		changed |= ImGui::SliderFloat(
			"Sharpness", &options.Sharpness, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp
		);
		ImGui::EndDisabled();
		return changed;
	}
}
