#include <engine/core/Assert.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/UpscaledFrame.hpp>
#include <engine/render/presentation/WorldFrame.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Services.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <algorithm>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		const core::Name &OptionsFrame() {
			static const core::Name name("RaytraceOptions");
			return name;
		}

		const char *SizeText(scene::RaytraceResolution size) {
			switch (size) {
			case scene::RaytraceResolution::Off:
				return "off";
			case scene::RaytraceResolution::Quarter:
				return "quarter";
			case scene::RaytraceResolution::Half:
				return "half";
			case scene::RaytraceResolution::Full:
				break;
			}
			return "full";
		}

		const char *MethodText(scene::RaytraceUpscaler upscaler) {
			switch (upscaler) {
			case scene::RaytraceUpscaler::None:
				return "none";
			case scene::RaytraceUpscaler::Temporal:
				return "temporal";
			case scene::RaytraceUpscaler::FSR1:
				return "fsr1";
			case scene::RaytraceUpscaler::FSR2:
				break;
			}
			return "fsr2";
		}

		// The settings one node of a frame gets.
		struct NodeSettings {
			// The frame's node, and the node inside it that takes them, if it is a composite.
			core::Name Node, Inner;
			std::vector<std::pair<core::Name, std::string>> Values;

			void Set(const char *key, std::string value) {
				Values.emplace_back(core::Name(key), std::move(value));
			}
			void Set(const char *key, auto number) {
				Set(key, std::format("{}", number));
			}
			bool Holds(const graph::Edit &edit) const {
				return edit.Kind == graph::EditKind::Set && edit.Name == Inner &&
					   std::ranges::any_of(Values, [&](const auto &value) {
						   return value.first == edit.Key;
					   });
			}
		};
	}

	WorldFrame
	WorldFrameOf(const ecs::Store &store, core::Name setting, const scene::UpscaleOptions &player) {
		const core::Name authored = scene::RenderingProfileOf(store);
		return {
			authored.IsValid() ? authored : setting,
			scene::RaytraceOptionsOf(store),
			player.Method != scene::Upscaler::Default ? std::optional(scene::ClampedUpscaleOptions(player))
													  : scene::UpscaleOptionsOf(store),
		};
	}

	graph::PipelineDocument RaytraceDocument(const scene::RaytraceOptions &asked) {
		using scene::RaytraceResolution;
		const scene::RaytraceOptions options = scene::ClampedRaytraceOptions(asked);
		const bool paths = options.Mode == scene::RaytraceMode::PathTraced;
		NodeSettings light{core::Name("lighting"), core::Name(paths ? "path-trace" : "ray-trace"), {}};
		if (paths) {
			light.Set("scale", SizeText(std::max(options.GlobalIllumination, RaytraceResolution::Quarter)));
			light.Set("rays", options.IndirectRays);
			// Counted there with the surface seen.
			light.Set("bounces", options.Bounces + 1);
		} else {
			light.Set("shadows", SizeText(options.Shadows));
			light.Set("shadow-rays", options.ShadowRays);
			light.Set("indirect", SizeText(options.GlobalIllumination));
			light.Set("indirect-kind", options.OcclusionOnly ? "occlusion" : "bounce");
			light.Set("indirect-rays", options.IndirectRays);
			light.Set("bounces", options.Bounces);
			light.Set("bounce-steps", options.BounceSteps);
			light.Set("occlusion-distance", options.OcclusionDistance);
			light.Set("reflections", SizeText(options.Reflections));
			light.Set("reflection-rays", options.ReflectionRays);
			light.Set("reflection-roughness", options.ReflectionRoughness);
		}
		light.Set("light-cache", options.LightCache ? "on" : "off");
		light.Set("refraction", SizeText(options.Refraction));
		light.Set("refraction-rays", options.RefractionRays);
		light.Set("sun-size", options.SunSize);
		light.Set("distance", options.MaxDistance);
		light.Set("rest-distance", options.RestDistance);
		light.Set("far-detail", options.Detail);
		light.Set("most-triangles", options.MaxTriangles);
		light.Set("brightest-ray", options.BrightestRay);
		light.Set("history", options.HistoryFrames);
		light.Set("blur", options.DenoisePasses);

		NodeSettings upscale{core::Name("upscale"), {}, {}};
		upscale.Set("method", MethodText(options.Upscaler));
		upscale.Set("scale", options.ResolutionScale);
		upscale.Set("sharpness", options.Sharpness);

		const graph::PipelineDocument *base = graph::BuiltinFrame(
			world::FrameName(
				paths ? world::RenderingProfile::PathTraced : world::RenderingProfile::RayTracedQuality
			)
		);
		ENGINE_ASSERT(base != nullptr);
		graph::PipelineDocument document;
		// The node whose lines go by. Its settings go right behind the line that adds it.
		const NodeSettings *open = nullptr;
		for (const graph::Edit &edit : base->Edits()) {
			if (edit.Kind == graph::EditKind::AddNode)
				open = edit.Name == light.Node ? &light : edit.Name == upscale.Node ? &upscale : nullptr;
			if (open != nullptr && open->Holds(edit)) continue;
			document.Record(edit);
			if (open == nullptr || edit.Kind != graph::EditKind::AddNode) continue;
			for (const auto &[key, value] : open->Values)
				document.Record(
					{.Kind = graph::EditKind::Set, .Name = open->Inner, .Key = key, .Value = value}
				);
		}
		return document;
	}

	graph::PipelineDocument DocumentUpscaledHere(
		const graph::PipelineSet &profiles,
		Renderer &renderer,
		const graph::PipelineDocument &document,
		const scene::UpscaleOptions &upscale,
		std::string &why
	) {
		ENGINE_PROFILE_CAT("upscaled frame", core::ProfileCategory::Render);
		ENGINE_DELTA("render.pipelines.upscale");
		std::optional<graph::PipelineDocument> made =
			UpscaledDocument(document, UpscaleHere(renderer, upscale).Options, why, &profiles);
		if (!made) return document;
		// Asked first, because a refused install would leave the frame before in place.
		if (const auto checked = renderer.ValidatePipelineDocument(*made, &profiles); !checked) {
			why = checked.Failure->Reason;
			return document;
		}
		return *std::move(made);
	}

	core::Name InstallWorldFrame(
		const graph::PipelineSet &profiles, Renderer &renderer, uint64_t world, const WorldFrame &frame
	) {
		std::optional<UpscaleAnswer> upscale;
		if (frame.Upscale) {
			upscale = UpscaleHere(renderer, *frame.Upscale);
			if (!upscale->Reason.empty())
				ENGINE_INFO(
					"world {} is upscaled with {}: {}",
					world,
					scene::NameOf(upscale->Options.Method),
					upscale->Reason
				);
		}
		// The document upscaled as asked, or itself with the reason in the log.
		const auto upscaled = [&](core::Name name, const graph::PipelineDocument &document) {
			if (!upscale) return document;
			std::string why;
			graph::PipelineDocument made =
				DocumentUpscaledHere(profiles, renderer, document, upscale->Options, why);
			if (!why.empty())
				ENGINE_WARN("world {}: '{}' is drawn as it is and not upscaled: {}", world, name.Text(), why);
			return made;
		};
		if (frame.Raytrace) {
			ENGINE_PROFILE_CAT("raytrace options", core::ProfileCategory::Render);
			ENGINE_DELTA("render.pipelines.raytrace");
			graph::PipelineSet with = profiles;
			with.Set(OptionsFrame(), upscaled(OptionsFrame(), RaytraceDocument(*frame.Raytrace)));
			const core::Name key = InstallWorldPipeline(with, renderer, world, OptionsFrame());
			if (key == WorldPipelineKey(OptionsFrame(), world)) return key;
			ENGINE_WARN("world {} cannot be drawn with its RaytraceOptions here", world);
		}
		if (upscale) {
			// The name `InstallWorldPipeline` would settle on, whose key the frame keeps.
			const core::Name name = graph::FindFrame(profiles, frame.Profile) != nullptr
										? frame.Profile
										: world::FrameName(world::RenderingProfile::DefaultPBR);
			if (const graph::PipelineDocument *document = graph::FindFrame(profiles, name)) {
				graph::PipelineSet with = profiles;
				with.Set(name, upscaled(name, *document));
				return InstallWorldPipeline(with, renderer, world, frame.Profile);
			}
		}
		return InstallWorldPipeline(profiles, renderer, world, frame.Profile);
	}
}
