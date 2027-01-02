#include <engine/core/Assert.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/Capabilities.hpp>
#include <engine/render/presentation/UpscaledFrame.hpp>
#include <engine/render/presentation/WorldFrame.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/RenderingFallback.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <unordered_set>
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

		bool IsTracingKind(core::Name kind) {
			static const core::Name TRACE("ray-trace"), PATHS("path-trace");
			return kind == TRACE || kind == PATHS;
		}

		// `seen` ends two frames that name each other for their cameras.
		bool TracesRays(
			const graph::PipelineDocument &document,
			const graph::PipelineSet *library,
			std::vector<core::Name> &seen
		) {
			graph::RenderGraph built;
			graph::PipelineDocumentError error;
			if (graph::ReplayDocument(document, library, built, error) != graph::PipelineDocumentStatus::Ok)
				return true;
			for (uint32_t value = 1; value <= built.Count(); ++value)
				if (const graph::Node &node = *built.Find({value}); node.Enabled && IsTracingKind(node.Kind))
					return true;
			for (const graph::RecursionSettings &inner : graph::RecursionOf(built)) {
				if (!inner.Graph.IsValid() || std::ranges::find(seen, inner.Graph) != seen.end()) continue;
				seen.push_back(inner.Graph);
				const graph::PipelineDocument *frame =
					library != nullptr ? graph::FindFrame(*library, inner.Graph)
									   : graph::BuiltinFrame(inner.Graph);
				if (frame != nullptr && TracesRays(*frame, library, seen)) return true;
			}
			return false;
		}

		// Whether a frame by this name is the engine's ordinary view of a 3D world, which another of
		// them may stand in for. A game that keeps an edited frame under such a name agrees to that.
		bool IsEngineFrame(core::Name name) {
			using world::RenderingProfile;
			static constexpr std::array FRAMES{
				RenderingProfile::DefaultPBR,
				RenderingProfile::RasterUpscaled,
				RenderingProfile::RayTracedPerformance,
				RenderingProfile::RayTracedQuality,
				RenderingProfile::PathTraced,
			};
			return std::ranges::any_of(FRAMES, [&](RenderingProfile frame) {
				return name == world::FrameName(frame);
			});
		}

		// The frame a tracing choice stands for, or none.
		core::Name TracedFrameOf(scene::RayTracingChoice choice) {
			switch (choice) {
			case scene::RayTracingChoice::Performance:
				return world::FrameName(world::RenderingProfile::RayTracedPerformance);
			case scene::RayTracingChoice::Quality:
				return world::FrameName(world::RenderingProfile::RayTracedQuality);
			case scene::RayTracingChoice::PathTraced:
				return world::FrameName(world::RenderingProfile::PathTraced);
			case scene::RayTracingChoice::Game:
			case scene::RayTracingChoice::Off:
				break;
			}
			return {};
		}

		// The game's own frame that a traced one would take the place of, or none. A name nobody
		// has is drawn with the default frame.
		core::Name OwnFrameOf(const graph::PipelineSet &profiles, const WorldFrame &frame) {
			if (frame.Raytrace || IsEngineFrame(frame.Profile)) return {};
			return graph::FindFrame(profiles, frame.Profile) == nullptr ? core::Name{} : frame.Profile;
		}
	}

	bool TracesRays(const graph::PipelineDocument &document, const graph::PipelineSet *library) {
		ENGINE_PROFILE_CAT("traces rays", core::ProfileCategory::Render);
		graph::RegisterRenderNodeKinds();
		std::vector<core::Name> seen;
		return TracesRays(document, library, seen);
	}

	std::string WhyNoRays(const Renderer &renderer) {
		// Without a device nothing is drawn, and what would be is asked for by tests and tools.
		if (renderer.Backend().Device == nullptr) return {};
		graph::RegisterRenderNodeKinds();
		for (const char *kind : {"ray-trace", "path-trace"}) {
			const graph::NodeKindSpec *spec = graph::FindNodeKind(core::Name(kind));
			if (spec == nullptr) continue;
			const CapabilityCheck check = CheckCapabilities(renderer.Capabilities(), spec->Needs);
			if (!check.Accepted())
				return std::format("This graphics card cannot trace rays: {}.", Describe(check.Status));
		}
		return {};
	}

	std::vector<RayTracingAnswer> RayTracingChoicesOf(
		const Renderer &renderer, const graph::PipelineSet &profiles, const WorldFrame &frame
	) {
		std::string refusal = WhyNoRays(renderer);
		if (const core::Name own = OwnFrameOf(profiles, frame); refusal.empty() && own.IsValid())
			refusal = std::format("This game has a picture of its own, '{}', which rays would replace.", own.Text());
		std::vector<RayTracingAnswer> answers;
		for (const scene::RayTracingChoice choice : scene::RayTracingChoices())
			answers.push_back({choice, TracedFrameOf(choice).IsValid() ? refusal : std::string{}});
		return answers;
	}

	WorldFrame DrawnWorldFrame(
		const graph::PipelineSet &profiles,
		const WorldFrame &asked,
		const std::string &noRays,
		std::string *passed
	) {
		WorldFrame drawn{asked.Profile, asked.Raytrace, asked.Upscale};
		if (const core::Name traced = TracedFrameOf(asked.RayTracing);
			traced.IsValid() && noRays.empty() && !OwnFrameOf(profiles, asked).IsValid()) {
			drawn.Profile = traced;
			drawn.Raytrace.reset();
			return drawn;
		}
		if (asked.RayTracing != scene::RayTracingChoice::Off && noRays.empty()) return drawn;

		const auto fits = [&](core::Name name) {
			const graph::PipelineDocument *document = graph::FindFrame(profiles, name);
			return document != nullptr && !TracesRays(*document, &profiles);
		};
		// A name nobody has is drawn with the default frame, which a game may have given rays.
		const core::Name usual = world::FrameName(world::RenderingProfile::DefaultPBR);
		const core::Name own = graph::FindFrame(profiles, asked.Profile) != nullptr ? asked.Profile : usual;
		if (!drawn.Raytrace && fits(own)) return drawn;
		drawn.Raytrace.reset();
		if (asked.Fallback.IsValid()) {
			if (fits(asked.Fallback)) {
				drawn.Profile = asked.Fallback;
				return drawn;
			}
			if (passed != nullptr)
				*passed = std::format(
					"Lighting.RenderingFallback '{}' is passed over, because {}",
					asked.Fallback.Text(),
					graph::FindFrame(profiles, asked.Fallback) == nullptr ? "there is no frame of that name"
																		  : "it traces rays itself"
				);
		}
		if (asked.Raytrace && !IsEngineFrame(own) && fits(own)) return drawn;
		drawn.Profile = world::FrameName(world::RenderingProfile::RasterUpscaled);
		return drawn;
	}

	core::Name FrameOfWorldKey(core::Name key) {
		const std::string_view text = key.Text();
		return key.IsValid() ? core::Name(text.substr(0, text.rfind('#'))) : key;
	}

	WorldFrame
	WorldFrameOf(const ecs::Store &store, core::Name setting, const scene::UpscaleOptions &player) {
		const core::Name authored = scene::RenderingProfileOf(store);
		const auto *graphics = store.Resource<scene::PlayerGraphics>();
		return {
			authored.IsValid() ? authored : setting,
			scene::RaytraceOptionsOf(store),
			player.Method != scene::Upscaler::Default ? std::optional(scene::ClampedUpscaleOptions(player))
													  : scene::UpscaleOptionsOf(store),
			graphics != nullptr ? graphics->RayTracing : scene::RayTracingChoice::Game,
			scene::RenderingFallbackOf(store),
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

	// `InstallWorldFrame` for a frame whose `RayTracing` and `Fallback` are settled.
	static core::Name InstallDrawn(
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
			return key;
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

	core::Name InstallWorldFrame(
		const graph::PipelineSet &profiles, Renderer &renderer, uint64_t world, const WorldFrame &asked
	) {
		const auto withoutRays = [&](const WorldFrame &frame, const std::string &noRays) {
			std::string passed;
			const WorldFrame drawn = DrawnWorldFrame(profiles, frame, noRays, &passed);
			// Once, and not for each time a player turns the rays off.
			static std::unordered_set<std::string> warned;
			if (!passed.empty() && warned.insert(passed).second) ENGINE_WARN("{}", passed);
			// Whatever the installer falls back on has no rays either.
			graph::PipelineSet quiet = profiles;
			for (const core::Name name : graph::FrameNames(profiles))
				if (TracesRays(*profiles.Find(name), &profiles)) quiet.Remove(name);
			return InstallDrawn(quiet, renderer, world, drawn);
		};
		const std::string noRays = WhyNoRays(renderer);
		if (asked.RayTracing == scene::RayTracingChoice::Off || !noRays.empty())
			return withoutRays(asked, noRays);

		const WorldFrame drawn = DrawnWorldFrame(profiles, asked, noRays);
		const core::Name key = InstallDrawn(profiles, renderer, world, drawn);
		const core::Name wanted = drawn.Raytrace ? OptionsFrame() : drawn.Profile;
		if (key == WorldPipelineKey(wanted, world)) return key;
		const graph::PipelineDocument *refused = graph::FindFrame(profiles, wanted);
		if (!drawn.Raytrace && (refused == nullptr || !TracesRays(*refused, &profiles))) return key;
		// The renderer refused the traced frame, though the card has what the nodes need.
		ENGINE_WARN("world {}: '{}' is refused here, so it is drawn without rays", world, wanted.Text());
		WorldFrame plain = asked;
		plain.RayTracing = scene::RayTracingChoice::Off;
		return withoutRays(plain, noRays);
	}
}
