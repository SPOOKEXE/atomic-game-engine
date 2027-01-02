#include "PipelineProfileSource.hpp"

#include <engine/graph/PipelineDocument.hpp>

#include <string>
#include <string_view>
#include <utility>

namespace studio {

	namespace {
		// The profile name of an installed key, which is `<profile>#<world>`.
		engine::core::Name DocumentOf(engine::core::Name installed) {
			const std::string_view key = installed.Text();
			return engine::core::Name(key.substr(0, key.rfind('#')));
		}
	}

	std::optional<size_t> ChooseProfiledViewport(std::span<const ProfiledViewport> viewports) {
		std::optional<size_t> chosen;
		for (size_t index = 0; index < viewports.size(); index++) {
			const ProfiledViewport &viewport = viewports[index];
			if (!viewport.Drawn) continue;
			if (viewport.Focused) return index;
			if (!chosen || (viewport.Client && !viewports[*chosen].Client)) chosen = index;
		}
		return chosen;
	}

	void PipelineProfileSource::Aim(
		const PipelineProfileTarget &target,
		const engine::render::WorldFrame &asked,
		const engine::graph::PipelineSet &profiles
	) {
		const bool moved = target.Installed != Aimed.Installed;
		if (moved || target.View != Aimed.View || target.World != Aimed.World) AskForFrames();
		Aimed = target;
		if (!target.Installed.IsValid()) {
			Pipelines = {};
			Options.reset();
			return;
		}

		const engine::core::Name document = DocumentOf(target.Installed);
		static const engine::core::Name RAYTRACED("RaytraceOptions");
		const bool traced = document == RAYTRACED && asked.Raytrace;
		if (traced || asked.Upscale) {
			if (!moved && Options == asked && OptionsRevision == profiles.Revision()) return;
			engine::graph::PipelineSet with = profiles;
			std::optional<engine::graph::PipelineDocument> made;
			if (traced)
				made = engine::render::RaytraceDocument(*asked.Raytrace);
			else if (const auto *found = engine::graph::FindFrame(profiles, document))
				made = *found;
			std::string why;
			if (made && asked.Upscale)
				made = engine::render::DocumentUpscaledHere(profiles, Renderer, *made, *asked.Upscale, why);
			if (made) with.Set(document, *std::move(made));
			Options = asked;
			OptionsRevision = profiles.Revision();
			(void)Pipelines.Open(with, document);
			return;
		}
		const bool made = Options.has_value();
		Options.reset();
		if (moved || made || Pipelines.Shown() != document)
			(void)Pipelines.Open(profiles, document);
		else
			(void)Pipelines.Follow(profiles);
	}

	engine::graph::PipelineProfile PipelineProfileSource::Profile() const {
		const RenderPipelineTrace *trace = Pipelines.Trace();
		if (trace == nullptr) return {};
		engine::graph::PipelineProfile profile =
			engine::graph::ProfilePipeline(trace->Graph, trace->Compiled, Aimed.Width, Aimed.Height);
		Frames.Time(profile);
		return profile;
	}

	bool PipelineProfileSource::WantsFrame(bool measured) {
		if (measured || FramesLeft == 0) return false;
		FramesLeft--;
		return true;
	}
}
