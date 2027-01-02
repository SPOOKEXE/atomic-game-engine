// The screen-space chain over the material head: linear depth, the hierarchy
// built from it, ambient occlusion, the deferred lighting resolve, and the
// grade that turns the result into a display image.
//
// Fullscreen effects share pass setup through `ViewRecording::Fullscreen`.
// Inactive effects publish their outputs with copies or clears, preserving
// graph resources without running a shader over every pixel.

#include "../EnvironmentModes.hpp"
#include "../RendererTestHooks.hpp"
#include "../SecondSurfaceDepth.hpp"
#include "../SsaoSettings.hpp"
#include "capture/LocalShadowFaces.hpp"
#include "capture/ViewRecording.hpp"
#include "nodes/LampCasters.hpp"
#include "pipeline/RenderCounters.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "upscale/TemporalViews.hpp"
#include "weather/DomeCloudShadows.hpp"
#include "weather/WeatherFallback.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/weather/Runtime.hpp>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <tuple>
#include <type_traits>
#include <utility>

namespace engine::render {

	namespace {
		// Adds every channel to what the target holds.
		constexpr SDL_GPUColorTargetBlendState ADDS{
			.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
			.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
			.color_blend_op = SDL_GPU_BLENDOP_ADD,
			.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
			.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
			.alpha_blend_op = SDL_GPU_BLENDOP_ADD,
			.color_write_mask = 0,
			.enable_blend = true,
			.enable_color_write_mask = false,
			.padding1 = 0,
			.padding2 = 0,
		};

		// The clock weather transitions present by, in seconds.
		double WeatherPresentationSeconds() {
			if (test_support::WeatherPresentationClock.Armed())
				return double(test_support::WeatherPresentationClock.Value()) * 1e-9;
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}
	}

	// Whether a lens effect can read its distances from `depth`: the depth is read
	// by its place in the image, so after an upscale it may be the smaller one.
	bool ViewRecording::DepthServes(const Impl::NamedTexture &depth, const Impl::NamedTexture &target) const {
		const bool whole = depth.Width == target.Width && depth.Height == target.Height;
		return whole || (depth.Width == Prepared.SceneWidth && depth.Height == Prepared.SceneHeight &&
						 target.Width == Prepared.OutputWidth && target.Height == Prepared.OutputHeight);
	}

	void ViewRecording::RegisterShadingNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		RegisterWeatherShadowNodes(frameNodes);
		for (const auto kind :
			 {core::Name("ambient-response"), core::Name("ambient-merge"), core::Name("ambient-correct")}) {
			frameNodes.Set(kind, &ViewRecording::RecordNodeAmbientComposition);
		}

		frameNodes.Set(core::Name("colour-compose"), &ViewRecording::RecordNodeColourCompose);

		frameNodes.Set(core::Name("depth-compose"), &ViewRecording::RecordNodeDepthCompose);

		frameNodes.Set(core::Name("last-frame"), &ViewRecording::RecordNodeLastFrame);

		frameNodes.Set(core::Name("pack-channels"), &ViewRecording::RecordNodePackChannels);

		frameNodes.Set(core::Name("blit"), &ViewRecording::RecordNodeBlit);

		frameNodes.Set(core::Name("depth-linearise"), &ViewRecording::RecordNodeDepthLinearise);

		frameNodes.Set(core::Name("depth-validity"), &ViewRecording::RecordNodeDepthValidity);

		frameNodes.Set(core::Name("camera-motion"), &ViewRecording::RecordNodeCameraMotion);

		frameNodes.Set(core::Name("velocity"), &ViewRecording::RecordNodeVelocity);

		frameNodes.Set(core::Name("upscale"), &ViewRecording::RecordNodeUpscale);
		frameNodes.Set(core::Name("ray-trace"), &ViewRecording::RecordNodeRayTrace);
		frameNodes.Set(core::Name("path-trace"), &ViewRecording::RecordNodePathTrace);

		// The authored depth hierarchy: the same pyramid the occlusion cull
		// seeds mid-gbuffer, rebuilt here over the *finished* depth so
		// screen-space consumers walk a pyramid that saw every opaque draw.
		// When the cull also ran this frame, this is a rebuild rather than a
		// duplicate resource - the levels are reused, and the cull already
		// consumed the version it made.
		frameNodes.Set(core::Name("hzb"), &ViewRecording::RecordNodeHzb);

		frameNodes.Set(core::Name("ssao"), &ViewRecording::RecordNodeSsao);

		frameNodes.Set(core::Name("ssao-upsample"), &ViewRecording::RecordNodeSsaoUpsample);

		frameNodes.Set(core::Name("deferred-lighting"), &ViewRecording::RecordNodeDeferredLighting);

		frameNodes.Set(core::Name("bounced-light"), &ViewRecording::RecordNodeBouncedLight);

		frameNodes.Set(
			core::Name("screen-space-reflections"), &ViewRecording::RecordNodeScreenSpaceReflections
		);

		frameNodes.Set(core::Name("authored-passes"), &ViewRecording::RecordNodeAuthoredPasses);

		frameNodes.Set(core::Name("water-simulate"), &ViewRecording::RecordNodeWaterSimulate);

		frameNodes.Set(core::Name("water-surface"), &ViewRecording::RecordNodeWaterSurface);

		frameNodes.Set(core::Name("water-motion"), &ViewRecording::RecordNodeWaterMotion);

		frameNodes.Set(core::Name("water-underwater"), &ViewRecording::RecordNodeWaterUnderwater);

		frameNodes.Set(core::Name("weather-residency"), &ViewRecording::RecordNodeWeatherResidency);

		frameNodes.Set(core::Name("weather-field"), &ViewRecording::RecordNodeWeatherField);

		frameNodes.Set(core::Name("weather-summary"), &ViewRecording::RecordNodeWeatherSummary);

		frameNodes.Set(core::Name("weather-integrate"), &ViewRecording::RecordNodeWeatherIntegrate);

		frameNodes.Set(core::Name("weather-history"), &ViewRecording::RecordNodeWeatherHistory);

		frameNodes.Set(core::Name("weather-reconstruct"), &ViewRecording::RecordNodeWeatherReconstruct);

		frameNodes.Set(core::Name("skybox-compute"), &ViewRecording::RecordNodeSkyboxCompute);

		frameNodes.Set(core::Name("clouds-compute"), &ViewRecording::RecordNodeCloudsCompute);

		frameNodes.Set(core::Name("sky"), &ViewRecording::RecordNodeSky);

		frameNodes.Set(core::Name("fog"), &ViewRecording::RecordNodeFog);

		frameNodes.Set(core::Name("shader-lenses"), &ViewRecording::RecordNodeShaderLenses);

		frameNodes.Set(core::Name("bloom"), &ViewRecording::RecordNodeBloom);

		frameNodes.Set(core::Name("dof"), &ViewRecording::RecordNodeDof);

		frameNodes.Set(core::Name("god-rays"), &ViewRecording::RecordNodeGodRays);

		frameNodes.Set(core::Name("tonemap"), &ViewRecording::RecordNodeTonemap);

		frameNodes.Set(core::Name("adornments"), &ViewRecording::RecordNodeAdornments);
	}

	bool ViewRecording::RefuseWeather() {
		for (auto &generation : State->WeatherGenerations)
			if (generation.World == Input.World && generation.Pipeline == Prepared.Pipeline->Name)
				RefuseWeatherPublication(generation);
		Count(RenderCounter::WeatherProductRefusals, 1);
		return true;
	}

	std::optional<WeatherGpuInputs> ViewRecording::WeatherInputs() {
		if (!State->Caps.HasCompute || !State->WeatherClockCompute || !State->WeatherFieldCompute ||
			!State->WeatherSummaryCompute)
			return std::nullopt;
		const auto &environment = Prepared.CurrentLighting.EnvironmentState;
		if (environment.CloudLayer.Enabled && (!State->WeatherRaysCompute || !State->WeatherTemporalCompute ||
											   !State->WeatherReconstructCompute))
			return std::nullopt;
		const bool visibleMedium =
			environment.CloudLayer.Cover > 0 && environment.CloudLayer.Density > 0 &&
			(environment.CloudLayer.Enabled ||
			 (environment.Weather.ShadowsEnabled && environment.Weather.ShadowStrength > 0 &&
			  environment.Weather.ShadowDistanceMetres > 0));
		const bool stateful = environment.Weather.Mode == scene::WeatherMode::Stateful;
		// Precipitation falls from the resident solver cells whether or not their cloud is drawn.
		const bool falls = stateful && Input.Source != nullptr &&
						   std::ranges::any_of(Input.Source->WeatherParticles, [](const auto &packet) {
							   return packet.Precipitation.BoundMillimetresPerHour > 0;
						   });
		if (!environment.HasWeatherCompute || !environment.Weather.Enabled || !environment.HasClouds ||
			(!visibleMedium && !falls))
			return std::nullopt;
		if (stateful && !State->WeatherEvolutionCompute) return std::nullopt;
		const auto cached = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		std::optional<weather::CompiledWeather> compiled;
		const auto grid =
			stateful
				? (cached != nullptr && cached->PhysicalOwner && cached->PhysicalOwner->ExpectedDefinition &&
						   cached->PhysicalOwner->RecipeSignature == WeatherPhysicalSignature(
																		 environment,
																		 Input.Source->WeatherSimulationLayer,
																		 Input.Source->WeatherTerrainRevision
																	 )
					   ? WeatherSimulationGridOf(*cached->PhysicalOwner->ExpectedDefinition)
					   : WeatherSimulationGridOf(environment.Weather))
				: WeatherGridOf(environment.Weather);
		if (!grid) return std::nullopt;
		if (stateful) {
			compiled.emplace();
			compiled->Definition.Seed = environment.Weather.Seed;
			compiled->Definition.LayerKey = weather::WeatherLayerKey(environment.Weather.LayerName.Text());
			compiled->Definition.Revision = environment.Weather.DefinitionRevision;
			compiled->Definition.BaseCell = grid->Origin.Y;
			compiled->Definition.ThicknessCells = grid->Dimensions.y;
			compiled->Profile = WeatherEncodingOf(environment.Weather);
		} else {
			compiled = weather::Compile(environment.Weather);
		}
		if (!compiled) return std::nullopt;
		const auto time = environment.HasWeatherClock
							  ? weather::WeatherTimeOf(environment.Clock)
							  : weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 0);
		if (!time) return std::nullopt;
		WeatherGpuInputs inputs{
			WeatherUniformsOf(compiled->Definition, *time, *grid), *compiled, *time, stateful
		};
		if (!stateful && cached != nullptr && !cached->Topology.PageKeys.empty()) {
			const uint32_t count = static_cast<uint32_t>(cached->Topology.PageKeys.size());
			inputs.Uniforms.Grid = {8, 8, 8, count * 512};
			inputs.Uniforms.Origin.w = 0;
			inputs.Uniforms.Bricks = {0, 0, 0, count};
			inputs.Uniforms.Phase.w = static_cast<uint32_t>(cached->Topology.PageKeys.back().w);
		}
		if (stateful) {
			inputs.Uniforms.Time = {};
			const bool published =
				cached != nullptr && cached->PhysicalOwner && cached->PhysicalOwner->Physical.Published &&
				cached->PhysicalOwner->PhysicalRecipeSignature == WeatherPhysicalSignature(
																	  environment,
																	  Input.Source->WeatherSimulationLayer,
																	  Input.Source->WeatherTerrainRevision
																  ) &&
				cached->PhysicalOwner->Physical.Tick <= inputs.Time.PhaseTick &&
				cached->PhysicalOwner->Physical.Definition.Grid.CellSizeMetres ==
					environment.Weather.CellSizeMetres &&
				cached->PhysicalOwner->Physical.Definition.TickRate == environment.Weather.TickRate &&
				(!environment.HasWeatherClock ||
				 cached->PhysicalOwner->Physical.Definition.WorldEpoch == environment.Clock.Epoch) &&
				cached->PhysicalOwner->Physical.Definition.Grid.Cells ==
					std::array<uint32_t, 3>{grid->Dimensions.x, grid->Dimensions.y, grid->Dimensions.z} &&
				cached->PhysicalOwner->Physical.Definition.Grid.Origin ==
					std::array<int32_t, 3>{grid->Origin.X, grid->Origin.Y, grid->Origin.Z} &&
				cached->PhysicalOwner->EncodingSignature == WeatherEncodingSignature(inputs.Compiled.Profile);
			inputs.Uniforms.Phase = published
					? glm::uvec4{uint32_t(cached->PhysicalOwner->Physical.Tick), uint32_t(cached->PhysicalOwner->Physical.Tick >> 32), 0, 0}
					: glm::uvec4{0, 0, UINT32_MAX, 0};
			inputs.Time.DisplacementQ8 = {};
			if (published) {
				inputs.Time.PhaseTick = cached->PhysicalOwner->Physical.Tick;
				inputs.Compiled.Definition.Revision = cached->PhysicalOwner->Physical.Definition.Revision;
				inputs.Uniforms.Identity.z = cached->PhysicalOwner->Physical.Definition.Revision;
			}
		}
		return inputs;
	}

	bool ViewRecording::RecordNodeAmbientComposition(const graph::RunContext &context) {
		const auto kind = context.Kind;
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (!node) return false;
		const bool response = kind == core::Name("ambient-response");
		const bool merge = kind == core::Name("ambient-merge");
		const bool directional = !response && !merge && context.Reads.size() > 3;
		const std::array<const char *, 7> ports =
			response ? std::array<const char *, 7>{"albedo", "normal", "material", "depth", "occlusion"}
			: merge	 ? std::array<const char *, 7>{"body-depth", "body-normal", "room-depth", "room-normal"}
					 : std::array<const char *, 7>{
						   "lighting-baseline",
						   "response",
						   "occlusion",
						   "directional-response",
						   "room-depth",
						   "room-normal",
						   "shadow"
					   };
		const size_t inputCount = response ? 5 : merge ? 4 : directional ? 7 : 3;
		if (context.Reads.size() != inputCount || context.Writes.size() != (merge ? 2u : 1u)) return false;
		std::array<Impl::NamedTexture, 7> inputs;
		std::array<SDL_GPUTextureSamplerBinding, 7> bindings;
		for (size_t index = 0; index < inputCount; ++index) {
			const auto found =
				std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name(ports[index]));
			if (found == node->ReadPorts.end()) return false;
			inputs[index] = GraphTexture(context.Reads[found - node->ReadPorts.begin()], context, false);
			if (!inputs[index].IsValid()) return false;
			// AO uses the native linear sampler; matched geometry uses nearest surface selection.
			bindings[index] = {inputs[index].Texture, merge ? State->OverlaySampler : Live.Sampler};
			if (directional && index == 6)
				bindings[index].sampler = State->ShadowSampler ? State->ShadowSampler : Live.Sampler;
		}
		// The response has the crowns after its images.
		const size_t samplerCount = inputCount + (response ? 1 : 0);
		if (response) bindings[inputCount] = CrownBinding();
		const auto output = [&](const char *port) {
			const auto found = std::find(node->WritePorts.begin(), node->WritePorts.end(), core::Name(port));
			return found == node->WritePorts.end()
					   ? Impl::NamedTexture{}
					   : GraphTexture(context.Writes[found - node->WritePorts.begin()], context, true);
		};
		const auto first = output(response ? "response" : merge ? "depth" : "colour");
		const auto second = merge ? output("normal") : Impl::NamedTexture{};
		if (!first.IsValid() || !(merge ? HoldsDistance(first.Format) : HoldsLight(first.Format)) ||
			(merge && (!second.IsValid() || !HoldsSurface(second.Format) || first.Width != second.Width ||
					   first.Height != second.Height)))
			return false;
		if (merge && (!HoldsDistance(inputs[0].Format) || !HoldsSurface(inputs[1].Format) ||
					  !HoldsDistance(inputs[2].Format) || !HoldsSurface(inputs[3].Format)))
			return false;
		if (!response && !merge &&
			(!HoldsLightAndAlpha(inputs[0].Format) || !HoldsLightAndAlpha(inputs[1].Format) ||
			 !HoldsMask(inputs[2].Format)))
			return false;
		if (response && (!HoldsSurface(inputs[0].Format) || !HoldsSurface(inputs[1].Format) ||
						 !HoldsSurface(inputs[2].Format) || !HoldsDistance(inputs[3].Format) ||
						 !HoldsMask(inputs[4].Format)))
			return false;
		const auto matchesOutput = [&](const Impl::NamedTexture &input) {
			return input.Width == first.Width && input.Height == first.Height;
		};
		if (merge && (!matchesOutput(inputs[0]) || !matchesOutput(inputs[2]) || !matchesOutput(inputs[3])))
			return false;
		if (!merge && !response && (!matchesOutput(inputs[0]) || !matchesOutput(inputs[1]))) return false;
		if (directional && (!HoldsLightAndAlpha(inputs[3].Format) || !HoldsDistance(inputs[4].Format) ||
							!HoldsSurface(inputs[5].Format) || !HoldsDepth(inputs[6].Format) ||
							inputs[6].Width != inputs[6].Height || !matchesOutput(inputs[3]) ||
							!matchesOutput(inputs[4]) || !matchesOutput(inputs[5])))
			return false;
		for (size_t index = 0; index < inputCount; ++index)
			if (inputs[index].Texture == first.Texture || (merge && inputs[index].Texture == second.Texture))
				return false;
		if (response && !GraphEnabled(core::Name("ssao"))) {
			const uint32_t resolved = scene::ResolveRenderFeatures(
										  scene::ALL_RENDER_FEATURES,
										  Prepared.CurrentLighting.RenderFeatures,
										  Prepared.DrawCamera.RenderFeatures,
										  {},
										  SupportedRenderFeatures(State->Caps)
			)
										  .Enabled;
			ClearOcclusion(
				AmbientOcclusionSourceState::ClearedNoPass,
				(resolved & scene::FeatureBit(scene::RenderFeature::AmbientOcclusion)) != 0u
			);
		}
		TargetPipeline &pipeline = response		 ? State->AmbientResponsePipeline
								   : merge		 ? State->AmbientMergePipeline
								   : directional ? State->DirectionalCorrectPipeline
												 : State->AmbientCorrectPipeline;
		const std::array formats{first.Format, second.Format};
		if (!State->EnsureFullscreen(
				pipeline,
				response	  ? "ambient-response.frag"
				: merge		  ? "ambient-merge.frag"
				: directional ? "ambient-directional-correct.frag"
							  : "ambient-correct.frag",
				static_cast<uint32_t>(samplerCount),
				response			   ? 2
				: merge || directional ? 1
									   : 0,
				std::span(formats).first(merge ? 2 : 1)
			))
			return false;
		EnterNamedPass(context.Name);
		SDL_GPUColorTargetInfo targets[2]{};
		targets[0].texture = first.Texture;
		targets[1].texture = second.Texture;
		for (auto &target : targets) {
			target.load_op = SDL_GPU_LOADOP_DONT_CARE;
			target.store_op = SDL_GPU_STOREOP_STORE;
			target.cycle = true;
		}
		auto *pass = SDL_BeginGPURenderPass(Live.Command, targets, merge ? 2 : 1, nullptr);
		if (!pass) return false;
		if (response) {
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &Prepared.Uniforms, sizeof(Prepared.Uniforms));
			SDL_PushGPUFragmentUniformData(Live.Command, 1, &Prepared.Place, sizeof(Prepared.Place));
		}
		if (directional) {
			struct CorrectionUniforms {
				PassUnclip InverseViewProjection;
				glm::mat4 LightViewProjection;
				glm::vec4 CameraDepth, Direction, Shadow, Lens;
			} correction{
				Prepared.Uniforms.InverseViewProjection,
				Prepared.Uniforms.LightViewProjection,
				Prepared.Uniforms.CameraDepth,
				Prepared.Uniforms.Direction,
				glm::vec4{1, 1.0f / float(inputs[6].Width), 0, 0},
				glm::vec4{LensMiddle(Prepared.Matrices.ViewProjection), 0, 0}
			};
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &correction, sizeof(correction));
		}
		if (merge) {
			const glm::vec4 parameters{
				Prepared.Uniforms.Planes.y, Prepared.Uniforms.Target.z, Prepared.Uniforms.Target.w, 0
			};
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &parameters, sizeof(parameters));
		}
		State->Graphics.Bind(pass, pipeline, PackTargetFormats(std::span(formats).first(merge ? 2 : 1)));
		SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(samplerCount));
		const SDL_GPUViewport viewport{0, 0, float(first.Width), float(first.Height), 0, 1};
		const SDL_Rect scissor{0, 0, int(first.Width), int(first.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		Count(RenderCounter::AmbientOutputBytes, first.Bytes());
		return true;
	}

	bool ViewRecording::RecordNodeColourCompose(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (!node || context.Reads.size() != 2 || context.Writes.size() != 1) return false;
		std::array<Impl::NamedTexture, 2> inputs;
		const std::array ports{core::Name("foreground"), core::Name("background")};
		for (size_t i = 0; i < inputs.size(); ++i) {
			const auto found = std::find(node->ReadPorts.begin(), node->ReadPorts.end(), ports[i]);
			if (found == node->ReadPorts.end()) return false;
			inputs[i] = GraphTexture(context.Reads[found - node->ReadPorts.begin()], context, false);
			if (!inputs[i].IsValid() || !HoldsLight(inputs[i].Format)) return false;
		}
		const auto output = GraphTexture(context.Writes[0], context, true);
		if (!output.IsValid() || !HoldsLight(output.Format) ||
			!State->EnsureFullscreen(
				State->ColourComposePipeline, "colour-compose.frag", 2, 0, std::array{output.Format}
			))
			return false;
		EnterNamedPass(context.Name);
		SDL_GPUColorTargetInfo target{};
		target.texture = output.Texture;
		target.load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = true;
		auto *pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
		if (!pass) return false;
		const SDL_GPUTextureSamplerBinding bindings[2]{
			{inputs[0].Texture, State->OverlaySampler}, {inputs[1].Texture, State->OverlaySampler}
		};
		State->Graphics.Bind(pass, State->ColourComposePipeline, PackTargetFormats(output.Format));
		SDL_BindGPUFragmentSamplers(pass, 0, bindings, 2);
		const SDL_GPUViewport viewport{0, 0, float(output.Width), float(output.Height), 0, 1};
		const SDL_Rect scissor{0, 0, int(output.Width), int(output.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		Count(RenderCounter::ColourComposeOutputBytes, output.Bytes());
		return true;
	}

	bool ViewRecording::RecordNodeDepthCompose(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || context.Reads.size() != 4 || context.Writes.size() != 2) return false;
		const auto resolve = [&](std::span<const graph::ResourceId> resources,
								 std::span<const core::Name> ports,
								 core::Name port,
								 size_t index,
								 bool create) {
			if (!ports.empty()) index = std::find(ports.begin(), ports.end(), port) - ports.begin();
			return index < resources.size() ? GraphTexture(resources[index], context, create)
											: Impl::NamedTexture{};
		};
		std::array<Impl::NamedTexture, 4> inputs;
		const std::array ports{"foreground", "foreground-depth", "background", "background-depth"};
		for (size_t i = 0; i < inputs.size(); ++i) {
			inputs[i] = resolve(context.Reads, node->ReadPorts, core::Name(ports[i]), i, false);
			if (!inputs[i].IsValid() ||
				!(i % 2 ? HoldsDistance(inputs[i].Format) : HoldsLight(inputs[i].Format)))
				return false;
		}
		for (const size_t first : {size_t(0), size_t(2)}) {
			if (inputs[first].Width != inputs[first + 1].Width ||
				inputs[first].Height != inputs[first + 1].Height)
				return false;
		}
		const auto colour = resolve(context.Writes, node->WritePorts, core::Name("colour"), 0, true);
		const auto depth = resolve(context.Writes, node->WritePorts, core::Name("depth"), 1, true);
		if (!colour.IsValid() || !depth.IsValid() || !HoldsLight(colour.Format) ||
			!HoldsDistance(depth.Format) || colour.Width != depth.Width || colour.Height != depth.Height ||
			!State->EnsureFullscreen(
				State->DepthComposePipeline,
				"depth-compose.frag",
				4,
				1,
				std::array{colour.Format, depth.Format}
			))
			return false;
		EnterNamedPass(context.Name);
		SDL_GPUColorTargetInfo targets[2]{};
		targets[0].texture = colour.Texture;
		targets[1].texture = depth.Texture;
		for (auto &target : targets) {
			target.load_op = SDL_GPU_LOADOP_DONT_CARE;
			target.store_op = SDL_GPU_STOREOP_STORE;
			target.cycle = true;
		}
		auto *pass = SDL_BeginGPURenderPass(Live.Command, targets, 2, nullptr);
		if (pass == nullptr) return false;
		std::array<SDL_GPUTextureSamplerBinding, 4> bindings;
		for (size_t i = 0; i < inputs.size(); ++i)
			bindings[i] = {inputs[i].Texture, State->OverlaySampler};
		const auto *mode = node->Parameter(core::Name("mode"));
		const uint32_t foregroundMode = mode && *mode == "transparent"	   ? 1
										: mode && *mode == "premultiplied" ? 2
																		   : 0;
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &foregroundMode, sizeof(foregroundMode));
		State->Graphics.Bind(
			pass, State->DepthComposePipeline, PackTargetFormats(std::array{colour.Format, depth.Format})
		);
		SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(bindings.size()));
		const SDL_GPUViewport viewport{0, 0, float(colour.Width), float(colour.Height), 0, 1};
		const SDL_Rect scissor{0, 0, int(colour.Width), int(colour.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		Count(RenderCounter::DepthComposeOutputBytes, colour.Bytes() + depth.Bytes());
		return true;
	}

	bool ViewRecording::RecordNodeLastFrame(const graph::RunContext &context) {

		// `output-image` copies the completed graph output into renderer-owned
		// history. This node is the dependency and profile boundary at which the
		// following frame may sample that image.
		EnterNamedPass(context.Name);
		return true;
	}

	bool ViewRecording::RecordNodePackChannels(const graph::RunContext &context) {
		if (context.Reads.size() != 4 || context.Writes.size() != 1) return false;
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr) return false;
		const std::array ports{"r", "g", "b", "a"};
		std::array<Impl::NamedTexture, 4> inputs;
		std::array<uint32_t, 4> components{};
		for (size_t index = 0; index < ports.size(); ++index) {
			const auto found =
				std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name(ports[index]));
			if (found == node->ReadPorts.end()) return false;
			inputs[index] = GraphTexture(context.Reads[found - node->ReadPorts.begin()], context, false);
			const std::string *value = node->Parameter(core::Name(std::string(ports[index]) + "-component"));
			if (value != nullptr && (value->size() != 1 || (*value)[0] < '0' || (*value)[0] > '3'))
				return false;
			components[index] = value == nullptr ? 0 : uint32_t((*value)[0] - '0');
			if (!inputs[index].IsValid()) return false;
		}
		const auto output = GraphTexture(context.Writes.front(), context, true);
		if (!output.IsValid() || output.Format != SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT ||
			output.Width != inputs.front().Width || output.Height != inputs.front().Height ||
			State->PackChannelsPipeline == nullptr)
			return false;
		for (const Impl::NamedTexture &input : inputs)
			if (input.Texture == output.Texture) return false;
		std::array<SDL_GPUTextureSamplerBinding, 4> bindings;
		for (size_t index = 0; index < inputs.size(); ++index)
			bindings[index] = {inputs[index].Texture, Live.Sampler};
		Fullscreen(
			context.Name,
			State->PackChannelsPipeline,
			output,
			bindings,
			nullptr,
			nullptr,
			SDL_FColor{0, 0, 0, 0},
			components.data(),
			sizeof(components)
		);
		return true;
	}

	bool ViewRecording::RecordNodeBlit(const graph::RunContext &context) {
		if (context.Reads.size() != 1 || context.Writes.size() != 1) {
			return false;
		}
		const Impl::NamedTexture source = GraphTexture(context.Reads.front(), context, false);
		const Impl::NamedTexture target = GraphTexture(context.Writes.front(), context, true);
		if (!source.IsValid() || !target.IsValid()) {
			return false;
		}

		EnterNamedPass(context.Name);
		SDL_GPUBlitInfo blit{};
		blit.source.texture = source.Texture;
		blit.source.w = source.Width;
		blit.source.h = source.Height;
		blit.destination.texture = target.Texture;
		blit.destination.w = target.Width;
		blit.destination.h = target.Height;
		blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
		blit.filter = SDL_GPU_FILTER_LINEAR;
		blit.cycle = true;
		SDL_BlitGPUTexture(Live.Command, &blit);
		return true;
	}

	bool ViewRecording::RecordNodeDepthLinearise(const graph::RunContext &context) {
		if (context.Writes.size() != 1) return false;
		const auto target = GraphTexture(context.Writes.front(), context, true);
		if (!target.IsValid() || !HoldsDistance(target.Format)) return false;
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		const auto *background = node ? node->Parameter(core::Name("background")) : nullptr;
		const bool zeroBackground = background && *background == "zero";
		PbrUniforms uniforms = Prepared.Uniforms;
		uniforms.Target.x = static_cast<float>(target.Width);
		uniforms.Target.y = static_cast<float>(target.Height);
		uniforms.Direction.w = zeroBackground ? 1.f : 0.f;
		if (Live.EmptyHardwareDepth != nullptr &&
			Prepared.DepthBindings.front().texture == Live.EmptyHardwareDepth) {
			if (!ClearImage(
					context.Name,
					target,
					SDL_FColor{zeroBackground ? 0.f : Prepared.DrawCamera.FarPlane, 0.f, 0.f, 0.f}
				))
				return false;
			if (!zeroBackground) Live.FarLinearDepth = target.Texture;
			Count(RenderCounter::EmptyDepthClears, 1);
			return true;
		}

		Fullscreen(
			context.Name,
			State->DepthLinearPipeline,
			target,
			Prepared.DepthBindings,
			&uniforms,
			nullptr,
			SDL_FColor{zeroBackground ? 0.f : Prepared.DrawCamera.FarPlane, 0.0f, 0.0f, 0.0f}
		);
		return true;
	}

	bool ViewRecording::RecordNodeDepthValidity(const graph::RunContext &context) {
		if (context.Reads.size() != 1 || context.Writes.size() != 1) return false;
		const auto depth = GraphTexture(context.Reads.front(), context, false);
		const auto target = GraphTexture(context.Writes.front(), context, true);
		if (!depth.IsValid() || !target.IsValid() || !HoldsDepth(depth.Format) || !HoldsMask(target.Format) ||
			depth.Width != target.Width || depth.Height != target.Height ||
			State->DepthValidityPipeline == nullptr)
			return false;

		PbrUniforms uniforms = Prepared.Uniforms;
		// The shared depth shader writes zero or one when this mode is selected.
		// G-buffer depth omits blended draws, so the plane remains honest about its scope.
		uniforms.Target.x = static_cast<float>(target.Width);
		uniforms.Target.y = static_cast<float>(target.Height);
		uniforms.Direction.w = 2.0f;
		Fullscreen(
			context.Name,
			State->DepthValidityPipeline,
			target,
			Prepared.DepthBindings,
			&uniforms,
			nullptr,
			SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f}
		);
		return true;
	}

	bool ViewRecording::RecordNodeCameraMotion(const graph::RunContext &context) {
		if (context.Reads.size() != 1 || context.Writes.size() != 1 || Prepared.Pbr == nullptr) return false;
		const auto depth = GraphTexture(context.Reads.front(), context, false);
		const auto target = GraphTexture(context.Writes.front(), context, true);
		if (!depth.IsValid() || !target.IsValid() || !HoldsDepth(depth.Format) ||
			!HoldsMotion(target.Format) || depth.Width != target.Width || depth.Height != target.Height)
			return false;
		Impl::PbrSlot &pbr = *Prepared.Pbr;
		const bool validIdentity = Input.Source != nullptr && !Input.Source->CameraTemporalId.empty() &&
								   Input.Source->CameraTemporalId.size() <= 256 &&
								   Input.Source->CameraTemporalId.find('\0') == std::string::npos &&
								   Input.Source->CameraTemporalSequence != 0;
		const bool history = validIdentity && !Prepared.CameraCut && pbr.CameraMotionHistory &&
							 pbr.PreviousCameraMotionWorld == Input.Source->World &&
							 pbr.PreviousCameraMotionWorldName == Input.Source->WorldName &&
							 pbr.PreviousCameraTemporalId == Input.Source->CameraTemporalId &&
							 pbr.PreviousCameraTemporalSequence + 1 == Input.Source->CameraTemporalSequence;
		CameraMotionUniforms uniforms{
			Prepared.Uniforms.InverseViewProjection,
			history ? pbr.PreviousCameraMotionViewProjection : Prepared.OutputMatrices.ViewProjection,
			glm::vec4{float(target.Width), float(target.Height), 0.0f, 0.0f}
		};
		const SDL_GPUTextureSamplerBinding binding{depth.Texture, Live.Sampler};
		Fullscreen(
			context.Name,
			State->CameraMotionPipeline,
			target,
			std::span(&binding, 1),
			nullptr,
			nullptr,
			SDL_FColor{0, 0, 0, 0},
			&uniforms,
			sizeof(uniforms)
		);
		pbr.CameraMotionProduced = history;
		pbr.CameraMotionSourceFrame = history ? pbr.PreviousCameraMotionFrame : 0;
		pbr.PreviousCameraMotionViewProjection = Prepared.OutputMatrices.ViewProjection;
		pbr.PreviousCameraMotionFrame = State->FrameCounter;
		pbr.PreviousCameraMotionWorld = Input.Source != nullptr ? Input.Source->World : 0;
		pbr.PreviousCameraMotionWorldName = Input.Source != nullptr ? Input.Source->WorldName : core::Name{};
		pbr.PreviousCameraTemporalId = validIdentity ? Input.Source->CameraTemporalId : "";
		pbr.PreviousCameraTemporalSequence = validIdentity ? Input.Source->CameraTemporalSequence : 0;
		pbr.CameraMotionHistory = true;
		return true;
	}

	bool ViewRecording::RecordNodeHzb(const graph::RunContext &context) {

		EnterNamedPass(context.Name);
		if (State->Occlusion.Seed == nullptr || State->Occlusion.Reduce == nullptr) {
			// The compute shaders failed at startup; the log already
			// carries the reason, and a missing pyramid only disables what
			// reads it.
			return true;
		}
		if (!State->EnsurePyramid(Prepared.SceneWidth, Prepared.SceneHeight)) {
			return false;
		}
		State->BuildPyramid(Live.Command, Live.DepthTarget.texture);
		return true;
	}

	bool ViewRecording::RecordNodeSsao(const graph::RunContext &context) {
		const uint32_t resolved = scene::ResolveRenderFeatures(
									  scene::ALL_RENDER_FEATURES,
									  Prepared.CurrentLighting.RenderFeatures,
									  Prepared.DrawCamera.RenderFeatures,
									  {},
									  SupportedRenderFeatures(State->Caps)
		)
									  .Enabled;
		if ((resolved & scene::FeatureBit(scene::RenderFeature::AmbientOcclusion)) == 0u) {
			// Not entered as a pass: a view without occlusion does not say it ran.
			State->TimeDeviceWork("occlusion-clear", Live.Command, Live.TimingSlot, [&] {
				ClearOcclusion(AmbientOcclusionSourceState::ClearedDisabled, false);
			});
			return true;
		}
		Impl::PbrSlot &pbr = *Prepared.Pbr;
		SDL_GPUSampler *const sampler = Live.Sampler;
		const auto fullscreen = [this](
									core::Name name,
									const TargetPipeline &pipeline,
									const Impl::NamedTexture &target,
									std::span<const SDL_GPUTextureSamplerBinding> bindings,
									const PbrUniforms *passUniforms,
									const LightUniforms *passLights,
									SDL_FColor clear,
									const BeamUniforms *passBeams = nullptr
								) {
			Fullscreen(
				name, pipeline, target, bindings, passUniforms, passLights, clear, nullptr, 0, passBeams
			);
		};

		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (!node) {
			ENGINE_ERROR("deferred lighting '{}' has no graph node", context.Name.Text());
			return false;
		}
		const auto read = [&](const char *port) {
			const auto found = std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name(port));
			return found == node->ReadPorts.end()
					   ? Impl::NamedTexture{}
					   : GraphTexture(context.Reads[found - node->ReadPorts.begin()], context, false);
		};
		const auto depth = read("depth"), normal = read("normal");
		if (!depth.IsValid() || !normal.IsValid()) return false;
		if (Live.EmptyGBufferNormals && normal.Texture == pbr.Normal.Texture) {
			EnterNamedPass(context.Name);
			ClearOcclusion(AmbientOcclusionSourceState::ClearedNoPass, true);
			return true;
		}
		const std::array aoBindings = {
			SDL_GPUTextureSamplerBinding{depth.Texture, sampler},
			SDL_GPUTextureSamplerBinding{normal.Texture, sampler},
		};
		auto aoUniforms = Prepared.Uniforms;
		if (normal.Texture != pbr.Normal.Texture) {
			aoUniforms.Target.z = 1;
			aoUniforms.Target.w = 1;
		}

		// `Lighting.AmbientOcclusionQuality = Half` traces a quarter of the pixels
		// into a half-size image, which `ssao-upsample` widens.
		fullscreen(
			context.Name,
			State->SsaoPipeline,
			pbr.HalfOcclusion.IsValid() ? pbr.HalfOcclusion : pbr.Occlusion,
			aoBindings,
			&aoUniforms,
			nullptr,
			SDL_FColor{1.0f, 1.0f, 1.0f, 1.0f}
		);
		pbr.OcclusionProvenance = {
			.SourceState = AmbientOcclusionSourceState::Estimated,
			.ProducerFrame = State->FrameCounter,
			.Enabled = true,
			.SampleCount = SSAO_SAMPLE_COUNT,
			.RadiusWorldUnits = SSAO_RADIUS_WORLD_UNITS,
			.Denoiser = AmbientOcclusionDenoiser::None,
			.TemporalHistory = AmbientOcclusionTemporalHistory::Disabled,
			.BackgroundValue = 1.0f,
			.BackgroundClassification = AmbientOcclusionBackgroundClassification::Unavailable
		};
		return true;
	}

	// Widens a half-resolution trace into the plane lighting reads. A frame that
	// traced at full resolution, or cleared the plane instead, has nothing to do.
	bool ViewRecording::RecordNodeSsaoUpsample(const graph::RunContext &context) {
		Impl::PbrSlot &pbr = *Prepared.Pbr;
		const bool traced = pbr.OcclusionProvenance.SourceState == AmbientOcclusionSourceState::Estimated &&
							pbr.OcclusionProvenance.ProducerFrame == State->FrameCounter;
		if (!pbr.HalfOcclusion.IsValid() || !traced) return true;
		ENGINE_PROFILE_CAT("ssao upsample", core::ProfileCategory::Render);
		if (context.Reads.size() != 2 || context.Writes.size() != 1) return false;
		const auto occlusion = GraphTexture(context.Reads[0], context, false);
		const auto depth = GraphTexture(context.Reads[1], context, false);
		const auto target = GraphTexture(context.Writes[0], context, true);
		if (!occlusion.IsValid() || !depth.IsValid() || !target.IsValid()) return false;
		const std::array bindings{
			SDL_GPUTextureSamplerBinding{occlusion.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{depth.Texture, Live.Sampler},
		};
		auto uniforms = Prepared.Uniforms;
		// Depth that is not the view's own fills its whole image.
		if (depth.Texture != pbr.LinearDepth.Texture) {
			uniforms.Target.z = 1;
			uniforms.Target.w = 1;
		}
		Fullscreen(
			context.Name,
			State->SsaoUpsamplePipeline,
			target,
			bindings,
			&uniforms,
			nullptr,
			SDL_FColor{1.0f, 1.0f, 1.0f, 1.0f}
		);
		pbr.OcclusionProvenance.Denoiser = AmbientOcclusionDenoiser::DepthAwareUpsample;
		return true;
	}

	bool ViewRecording::RecordNodeDeferredLighting(const graph::RunContext &context) {
		Impl::PbrSlot &pbr = *Prepared.Pbr;
		SDL_GPUSampler *const sampler = Live.Sampler;
		WeatherShadowLightingUniforms weatherShadowLighting;
		// w: the `quantum` of `DepthSlack` for the image the depth came from.
		PbrUniforms uniforms = Prepared.Uniforms;
		const auto stored = SecondSurfaceRule(Live.DepthFormat);
		uniforms.Planes.w = stored ? stored->SourceQuantum : 0.0f;
		const auto clearOcclusion = [this] {
			const uint32_t resolved = scene::ResolveRenderFeatures(
										  scene::ALL_RENDER_FEATURES,
										  Prepared.CurrentLighting.RenderFeatures,
										  Prepared.DrawCamera.RenderFeatures,
										  {},
										  SupportedRenderFeatures(State->Caps)
			)
										  .Enabled;
			ClearOcclusion(
				AmbientOcclusionSourceState::ClearedNoPass,
				(resolved & scene::FeatureBit(scene::RenderFeature::AmbientOcclusion)) != 0u
			);
		};
		const auto fullscreen = [this, &weatherShadowLighting](
									core::Name name,
									const TargetPipeline &pipeline,
									const Impl::NamedTexture &target,
									std::span<const SDL_GPUTextureSamplerBinding> bindings,
									const PbrUniforms *passUniforms,
									const LightUniforms *passLights,
									SDL_FColor clear,
									const BeamUniforms *passBeams = nullptr
								) {
			Fullscreen(
				name,
				pipeline,
				target,
				bindings,
				passUniforms,
				passLights,
				clear,
				nullptr,
				0,
				passBeams,
				nullptr,
				&weatherShadowLighting
			);
		};

		if (!GraphEnabled(core::Name("ssao"))) {
			clearOcclusion();
		}

		// **The size comes from the type, not from `lightingBindings.size()`.**
		// That call is `constexpr` and never reads the object, so GCC and
		// Clang fold it - but the object itself cannot be `constexpr`, since
		// its elements are this frame's textures and samplers. MSVC requires
		// the object and refuses: `error C2975: '_Size': invalid template
		// argument for 'std::array', expected compile-time constant
		// expression`. `tuple_size_v` asks the type and never mentions the
		// object at all.
		constexpr size_t SPILL_BINDINGS =
			std::tuple_size_v<std::remove_cvref_t<decltype(Prepared.LightingBindings)>> + 4;
		std::array<SDL_GPUTextureSamplerBinding, SPILL_BINDINGS> spillBindings{};
		std::copy(Prepared.LightingBindings.begin(), Prepared.LightingBindings.end(), spillBindings.begin());

		spillBindings[7] = SDL_GPUTextureSamplerBinding{
			State->BeamTexture != nullptr ? State->BeamTexture : State->FallbackTexture,
			State->ShadowSampler != nullptr ? State->ShadowSampler : sampler,
		};

		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (!node) return false;
		spillBindings[8] = {State->FallbackTexture, sampler};
		spillBindings[9] = CrownBinding();
		spillBindings[10] = SunTintBinding();
		const auto cloudShadowPort =
			std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name("weather-shadow"));
		const auto cloudGeneration = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		const auto &weatherEnvironment = Prepared.CurrentLighting.EnvironmentState;
		if (cloudShadowPort != node->ReadPorts.end() && CloudCastsShadow(weatherEnvironment) &&
			cloudGeneration != nullptr) {
			const auto *shadowLighting = cloudGeneration->Shadows.LightingFor(Live.Command);
			const auto shadowMap =
				GraphTexture(context.Reads[cloudShadowPort - node->ReadPorts.begin()], context, false);
			if (shadowLighting && shadowMap.IsValid() &&
				shadowMap.Texture == cloudGeneration->Shadows.Texture) {
				weatherShadowLighting = *shadowLighting;
				spillBindings[8] = {shadowMap.Texture, State->WeatherSampler};
			}
		}
		const auto baselinePort =
			std::find(node->WritePorts.begin(), node->WritePorts.end(), core::Name("lighting-baseline"));
		const auto directionalPort =
			std::find(node->WritePorts.begin(), node->WritePorts.end(), core::Name("directional-response"));
		const bool directionalRequested = directionalPort != node->WritePorts.end();
		const bool emptyLighting =
			Live.FarLinearDepth != nullptr && Prepared.LightingBindings[4].texture == Live.FarLinearDepth;
		const bool blackSkyLit = [&] {
			if (!emptyLighting || Live.EmptyHardwareDepth == nullptr ||
				Live.EmptyHardwareDepth != Live.DepthTarget.texture || !Prepared.Damage.Scene ||
				!State->Caps.HasCompute || !GraphEnabled(core::Name("sky")) || State->Inspected.IsValid() ||
				State->StageProbe.Enabled(State->FrameCounter, Input.TargetSlot))
				return false;
			const auto colourPort =
				std::find(node->WritePorts.begin(), node->WritePorts.end(), core::Name("colour"));
			if (colourPort == node->WritePorts.end() ||
				static_cast<size_t>(colourPort - node->WritePorts.begin()) >= context.Writes.size())
				return false;
			const graph::ResourceId lit = context.Writes[colourPort - node->WritePorts.begin()];
			const auto *litDesc = Prepared.Pipeline->Graph.FindResourceDesc(lit);
			if (litDesc == nullptr ||
				FixedTexture(litDesc->Name, Input.TargetSlot).Texture != pbr.Lit.Texture)
				return false;
			auto next = std::find(
				Prepared.Pipeline->Compiled.PerView.begin(),
				Prepared.Pipeline->Compiled.PerView.end(),
				context.Node
			);
			const graph::Node *sky = nullptr;
			// What draws over the lit image draws nothing over an empty scene.
			do {
				if (next == Prepared.Pipeline->Compiled.PerView.end() ||
					++next == Prepared.Pipeline->Compiled.PerView.end())
					return false;
				sky = Prepared.Pipeline->Graph.Find(*next);
			} while (sky != nullptr && OverpaintIdle(*sky));
			if (sky == nullptr || !sky->Enabled || sky->Kind != core::Name("sky") || sky->Reads.size() != 3 ||
				sky->Reads[0] != lit || sky->Writes.size() != 1)
				return false;
			const auto depth = ResourceTexture(sky->Reads[1], Input.TargetSlot, false);
			const auto environment = ResourceTexture(sky->Reads[2], Input.TargetSlot, false);
			if (depth.Texture != Live.EmptyHardwareDepth ||
				!State->IsBlackEnvironment(
					Prepared.CurrentLighting.EnvironmentState, Live.Command, environment.Texture
				))
				return false;
			const auto observesLit = [&](graph::NodeId id) {
				const auto *later = Prepared.Pipeline->Graph.Find(id);
				if (later == nullptr) return false;
				return std::any_of(later->Reads.begin(), later->Reads.end(), [&](graph::ResourceId read) {
					const auto *desc = Prepared.Pipeline->Graph.FindResourceDesc(read);
					return read == lit ||
						   (desc != nullptr &&
							FixedTexture(desc->Name, Input.TargetSlot).Texture == pbr.Lit.Texture);
				});
			};
			for (++next; next != Prepared.Pipeline->Compiled.PerView.end(); ++next) {
				if (observesLit(*next)) return false;
				const auto *later = Prepared.Pipeline->Graph.Find(*next);
				if (later == nullptr || !later->Enabled) continue;
				const bool republishesLit =
					std::any_of(later->Writes.begin(), later->Writes.end(), [&](graph::ResourceId write) {
						const auto *desc = Prepared.Pipeline->Graph.FindResourceDesc(write);
						return desc != nullptr &&
							   FixedTexture(desc->Name, Input.TargetSlot).Texture == pbr.Lit.Texture;
					});
				if (republishesLit) return true;
			}
			return std::none_of(
				Prepared.Pipeline->Compiled.Final.begin(),
				Prepared.Pipeline->Compiled.Final.end(),
				observesLit
			);
		}();
		if (directionalRequested && baselinePort == node->WritePorts.end()) {
			ENGINE_ERROR(
				"deferred lighting '{}' requires lighting-baseline when directional-response is "
				"requested",
				context.Name.Text()
			);
			return false;
		}

		const auto applyLocalShadowCorrections = [&]() {
			bool anyShadow = false;
			for (uint32_t index = 0; index < static_cast<uint32_t>(Prepared.SceneLights.Count.x); ++index)
				anyShadow = anyShadow || Prepared.SceneLightShadows[index];
			if (!anyShadow) return true;
			// Adds to the colour and keeps the alpha.
			SDL_GPUColorTargetBlendState add = ADDS;
			add.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			if (!State->EnsureFullscreen(
					State->DeferredLocalLightAccumulationPipeline,
					"deferred-local-light-delta.frag",
					8,
					3,
					std::array{pbr.Lit.Format},
					add
				))
				return false;
			const SDL_GPUViewport viewport{
				0, 0, float(Prepared.PbrDimensions.LitWidth), float(Prepared.PbrDimensions.LitHeight), 0, 1
			};
			for (uint32_t lightRow = 0; lightRow < static_cast<uint32_t>(Prepared.SceneLights.Count.x);
				 ++lightRow) {
				if (!Prepared.SceneLightShadows[lightRow]) continue;
				LightUniforms selected{};
				selected.Position[0] = Prepared.SceneLights.Position[lightRow];
				selected.Colour[0] = Prepared.SceneLights.Colour[lightRow];
				selected.Direction[0] = Prepared.SceneLights.Direction[lightRow];
				selected.Count.x = 1.0f;
				const bool point = selected.Direction[0].w <= -1.0f;
				const uint32_t faceCount = LocalShadowFaceCount(selected, 0);
				LampCasters casters = CastersOf(selected.Position[0], SHADOW_RESOLUTION);
				for (uint32_t face = 0; face < faceCount; ++face) {
					// A face that lights nothing in the picture needs no map, and others few pixels.
					const PictureBox box =
						LocalShadowFaceBox(selected, 0, face, Prepared.Matrices.ViewProjection);
					if (!box.Any) continue;
					const glm::vec2 size{viewport.w, viewport.h};
					const glm::ivec2 low = glm::max(glm::ivec2(box.Low * size) - 2, glm::ivec2(0));
					const glm::ivec2 high = glm::min(glm::ivec2(box.High * size) + 3, glm::ivec2(size));
					const SDL_Rect scissor{low.x, low.y, high.x - low.x, high.y - low.y};
					const glm::mat4 faceViewProjection =
						LocalShadowFace(selected, 0, face, Prepared.SceneLightShadowNear[lightRow]);
					if (!RecordLocalLightShadow(
							faceViewProjection, Prepared.SceneLightHousing[lightRow], casters
						))
						return false;
					PbrUniforms localUniforms = Prepared.Uniforms;
					localUniforms.LightViewProjection = faceViewProjection;
					localUniforms.Shadow =
						glm::vec4{1.0f, 1.0f / float(SHADOW_RESOLUTION), point ? float(face) : -1.0f, 0.0f};
					spillBindings[6] =
						SDL_GPUTextureSamplerBinding{State->ShadowTexture, State->ShadowSampler};
					SDL_GPUColorTargetInfo target{};
					target.texture = pbr.Lit.Texture;
					target.load_op = SDL_GPU_LOADOP_LOAD;
					target.store_op = SDL_GPU_STOREOP_STORE;
					auto *pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
					if (!pass) return false;
					State->Graphics.Bind(
						pass, State->DeferredLocalLightAccumulationPipeline, PackTargetFormats(pbr.Lit.Format)
					);
					SDL_BindGPUFragmentSamplers(
						pass, 0, spillBindings.data(), static_cast<uint32_t>(spillBindings.size())
					);
					SDL_PushGPUFragmentUniformData(Live.Command, 0, &localUniforms, sizeof(localUniforms));
					SDL_PushGPUFragmentUniformData(Live.Command, 1, &selected, sizeof(selected));
					SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
					SDL_SetGPUViewport(pass, &viewport);
					SDL_SetGPUScissor(pass, &scissor);
					SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
					SDL_EndGPURenderPass(pass);
					++Result.DrawCalls;
				}
			}
			return true;
		};

		if (baselinePort != node->WritePorts.end()) {
			const auto baseline =
				GraphTexture(context.Writes[baselinePort - node->WritePorts.begin()], context, true);
			if (!baseline.IsValid()) {
				ENGINE_ERROR(
					"deferred lighting '{}' could not allocate its lighting-baseline target",
					context.Name.Text()
				);
				return false;
			}
			if (!HoldsLight(baseline.Format)) {
				ENGINE_ERROR(
					"deferred lighting '{}' requires a float lighting-baseline target", context.Name.Text()
				);
				return false;
			}
			if (baseline.Width != Prepared.PbrDimensions.LitWidth ||
				baseline.Height != Prepared.PbrDimensions.LitHeight) {
				ENGINE_ERROR(
					"deferred lighting '{}' requires lighting-baseline extent {}x{}, got {}x{}",
					context.Name.Text(),
					Prepared.PbrDimensions.LitWidth,
					Prepared.PbrDimensions.LitHeight,
					baseline.Width,
					baseline.Height
				);
				return false;
			}
			Impl::NamedTexture directional;
			if (directionalRequested) {
				directional =
					GraphTexture(context.Writes[directionalPort - node->WritePorts.begin()], context, true);
				if (!directional.IsValid()) {
					ENGINE_ERROR(
						"deferred lighting '{}' could not allocate its directional-response target",
						context.Name.Text()
					);
					return false;
				}
				if (!HoldsLight(directional.Format)) {
					ENGINE_ERROR(
						"deferred lighting '{}' requires a float directional-response target",
						context.Name.Text()
					);
					return false;
				}
				if (directional.Width != Prepared.PbrDimensions.LitWidth ||
					directional.Height != Prepared.PbrDimensions.LitHeight) {
					ENGINE_ERROR(
						"deferred lighting '{}' requires directional-response extent {}x{}, got {}x{}",
						context.Name.Text(),
						Prepared.PbrDimensions.LitWidth,
						Prepared.PbrDimensions.LitHeight,
						directional.Width,
						directional.Height
					);
					return false;
				}
			}
			const std::array formats{pbr.Lit.Format, baseline.Format, directional.Format};
			TargetPipeline &pipeline = directionalRequested ? State->DeferredLightingDirectionalPipeline
															: State->DeferredLightingBaselinePipeline;
			if (!State->EnsureFullscreen(
					pipeline,
					directionalRequested ? "deferred-lighting-directional.frag"
										 : "deferred-lighting-baseline.frag",
					11,
					4,
					std::span(formats).first(directionalRequested ? 3 : 2)
				))
				return false;
			EnterNamedPass(context.Name);
			SDL_GPUColorTargetInfo targets[3]{};
			targets[0].texture = pbr.Lit.Texture;
			targets[1].texture = baseline.Texture;
			targets[2].texture = directional.Texture;
			for (auto &target : targets) {
				target.load_op = SDL_GPU_LOADOP_CLEAR;
				target.store_op = SDL_GPU_STOREOP_STORE;
				target.cycle = true;
			}
			if (emptyLighting) {
				const SDL_FColor background{
					Prepared.Uniforms.FogColour.r,
					Prepared.Uniforms.FogColour.g,
					Prepared.Uniforms.FogColour.b,
					1.f
				};
				targets[0].clear_color = blackSkyLit ? SDL_FColor{0.f, 0.f, 0.f, 1.f} : background;
				targets[1].clear_color = background;
				targets[2].clear_color = SDL_FColor{0.f, 0.f, 0.f, 1.f};
			}
			auto *pass = SDL_BeginGPURenderPass(Live.Command, targets, directionalRequested ? 3 : 2, nullptr);
			if (!pass) return false;
			const SDL_GPUViewport viewport{0, 0, float(baseline.Width), float(baseline.Height), 0, 1};
			const SDL_Rect scissor{0, 0, int(baseline.Width), int(baseline.Height)};
			if (emptyLighting) {
				SDL_EndGPURenderPass(pass);
				Count(RenderCounter::EmptyLightingClears, 1);
				Count(RenderCounter::ColourClearCommands, 1);
				Count(
					RenderCounter::ColourClearBytes, pbr.Lit.Bytes() + baseline.Bytes() + directional.Bytes()
				);
			} else {
				State->Graphics.Bind(pass, pipeline, PackTargetFormats(formats));
				SDL_BindGPUFragmentSamplers(
					pass, 0, spillBindings.data(), static_cast<uint32_t>(spillBindings.size())
				);
				SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
				SDL_PushGPUFragmentUniformData(
					Live.Command, 1, &Prepared.SceneLights, sizeof(Prepared.SceneLights)
				);
				SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
				SDL_PushGPUFragmentUniformData(
					Live.Command, 3, &weatherShadowLighting, sizeof(weatherShadowLighting)
				);
				SDL_SetGPUViewport(pass, &viewport);
				SDL_SetGPUScissor(pass, &scissor);
				SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
				SDL_EndGPURenderPass(pass);
				++Result.DrawCalls;
			}
			Count(RenderCounter::LightingBaselineOutputBytes, baseline.Bytes());
			if (directionalRequested)
				Count(RenderCounter::DirectionalResponseOutputBytes, directional.Bytes());
			// Each capture target is rendered with exactly one source row. It is
			// not a copy of the summed local-light result.
			for (uint32_t index = 0; index < 4; ++index) {
				const core::Name requested = Live.LocalLightCaptureIds[index];
				if (!requested.IsValid()) continue;
				const auto activeLightEnd =
					Prepared.SceneLightIds.begin() + static_cast<size_t>(Prepared.SceneLights.Count.x);
				const auto row = std::find(Prepared.SceneLightIds.begin(), activeLightEnd, requested);
				Live.LocalLightCaptureMatched[index] = row != activeLightEnd;
				Live.LocalLightShadowCaptureAvailable[index] =
					Live.LocalLightCaptureMatched[index] &&
					Prepared.SceneLightShadows[static_cast<size_t>(row - Prepared.SceneLightIds.begin())];
				const core::Name port(std::string("local-light-response-") + std::to_string(index));
				auto found = std::find(node->WritePorts.begin(), node->WritePorts.end(), port);
				if (found == node->WritePorts.end()) continue;
				const auto target =
					GraphTexture(context.Writes[found - node->WritePorts.begin()], context, true);
				if (!target.IsValid() || !HoldsLight(target.Format)) {
					ENGINE_ERROR(
						"deferred local light capture target {} invalid={} format={} extent={}x{}",
						index,
						!target.IsValid(),
						static_cast<int>(target.Format),
						target.Width,
						target.Height
					);
					return false;
				}
				const core::Name visibilityPort(
					std::string("local-light-shadow-visibility-") + std::to_string(index)
				);
				auto visibilityFound =
					std::find(node->WritePorts.begin(), node->WritePorts.end(), visibilityPort);
				if (visibilityFound == node->WritePorts.end()) return false;
				const auto visibilityTarget =
					GraphTexture(context.Writes[visibilityFound - node->WritePorts.begin()], context, true);
				if (!visibilityTarget.IsValid() || !HoldsMask(visibilityTarget.Format) ||
					visibilityTarget.Width != target.Width || visibilityTarget.Height != target.Height)
					return false;
				if (emptyLighting || !Live.LocalLightCaptureMatched[index]) {
					SDL_GPUColorTargetInfo emptyTargets[2]{};
					emptyTargets[0].texture = target.Texture;
					emptyTargets[1].texture = visibilityTarget.Texture;
					for (auto &emptyTarget : emptyTargets) {
						emptyTarget.load_op = SDL_GPU_LOADOP_CLEAR;
						emptyTarget.store_op = SDL_GPU_STOREOP_STORE;
						emptyTarget.cycle = true;
					}
					auto *emptyPass = SDL_BeginGPURenderPass(Live.Command, emptyTargets, 2, nullptr);
					if (!emptyPass) return false;
					SDL_EndGPURenderPass(emptyPass);
					Count(RenderCounter::ColourClearCommands, 1);
					Count(RenderCounter::ColourClearBytes, target.Bytes() + visibilityTarget.Bytes());
					continue;
				}
				const uint32_t lightRow = static_cast<uint32_t>(row - Prepared.SceneLightIds.begin());
				// Point-light capture renders one dominant-axis face at a time. Additive
				// blending keeps the six mutually exclusive face responses in one plane.
				if (!State->EnsureFullscreen(
						State->DeferredLocalLightPipeline,
						"deferred-local-light.frag",
						8,
						3,
						std::array{target.Format, visibilityTarget.Format},
						ADDS
					))
					return false;
				LightUniforms selected{};
				selected.Position[0] = Prepared.SceneLights.Position[lightRow];
				selected.Colour[0] = Prepared.SceneLights.Colour[lightRow];
				selected.Direction[0] = Prepared.SceneLights.Direction[lightRow];
				selected.Count.x = 1.0f;
				const bool shadows = Prepared.SceneLightShadows[lightRow];
				const bool point = selected.Direction[0].w <= -1.0f;
				const uint32_t faceCount = shadows && point ? 6u : 1u;
				LampCasters casters =
					CastersOf(shadows ? selected.Position[0] : glm::vec4{0.0f}, SHADOW_RESOLUTION);
				for (uint32_t face = 0; face < faceCount; ++face) {
					PbrUniforms localUniforms = Prepared.Uniforms;
					localUniforms.Shadow = glm::vec4{0.0f, 0.0f, -1.0f, 0.0f};
					if (shadows) {
						const glm::mat4 faceViewProjection =
							LocalShadowFace(selected, 0, face, Prepared.SceneLightShadowNear[lightRow]);
						if (point) localUniforms.Shadow.z = static_cast<float>(face);
						if (!RecordLocalLightShadow(
								faceViewProjection, Prepared.SceneLightHousing[lightRow], casters
							))
							return false;
						localUniforms.LightViewProjection = faceViewProjection;
						localUniforms.Shadow.x = 1.0f;
						localUniforms.Shadow.y = 1.0f / float(SHADOW_RESOLUTION);
						spillBindings[6] =
							SDL_GPUTextureSamplerBinding{State->ShadowTexture, State->ShadowSampler};
					}
					SDL_GPUColorTargetInfo targetInfos[2]{};
					targetInfos[0].texture = target.Texture;
					targetInfos[1].texture = visibilityTarget.Texture;
					for (auto &targetInfo : targetInfos) {
						targetInfo.load_op = face == 0 ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
						targetInfo.store_op = SDL_GPU_STOREOP_STORE;
						targetInfo.cycle = face == 0;
					}
					auto *localPass = SDL_BeginGPURenderPass(Live.Command, targetInfos, 2, nullptr);
					if (!localPass) return false;
					State->Graphics.Bind(
						localPass,
						State->DeferredLocalLightPipeline,
						PackTargetFormats(std::array{target.Format, visibilityTarget.Format})
					);
					SDL_BindGPUFragmentSamplers(
						localPass, 0, spillBindings.data(), static_cast<uint32_t>(spillBindings.size())
					);
					SDL_PushGPUFragmentUniformData(Live.Command, 0, &localUniforms, sizeof(localUniforms));
					SDL_PushGPUFragmentUniformData(Live.Command, 1, &selected, sizeof(selected));
					SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
					SDL_SetGPUViewport(localPass, &viewport);
					SDL_SetGPUScissor(localPass, &scissor);
					SDL_DrawGPUPrimitives(localPass, 3, 1, 0, 0);
					SDL_EndGPURenderPass(localPass);
				}
			}
			if (!emptyLighting && !applyLocalShadowCorrections()) return false;
			if (emptyLighting && blackSkyLit) Live.BlackSkyLit = pbr.Lit.Texture;
			return true;
		}

		if (emptyLighting) {
			if (!ClearImage(
					context.Name,
					pbr.Lit,
					blackSkyLit ? SDL_FColor{0.f, 0.f, 0.f, 1.f}
								: SDL_FColor{
									  Prepared.Uniforms.FogColour.r,
									  Prepared.Uniforms.FogColour.g,
									  Prepared.Uniforms.FogColour.b,
									  1.f
								  }
				))
				return false;
			Count(RenderCounter::EmptyLightingClears, 1);
			if (blackSkyLit) Live.BlackSkyLit = pbr.Lit.Texture;
			return true;
		}

		// The compiler wires the ray images all together or not at all.
		const Impl::NamedTexture traced[]{
			ReadPort(context, core::Name("ray-visibility")),
			ReadPort(context, core::Name("ray-bounce")),
			ReadPort(context, core::Name("ray-reflections")),
		};
		if (std::ranges::all_of(traced, &Impl::NamedTexture::IsValid)) {
			// They take the place of the crowns and of the sun's colour.
			std::array<SDL_GPUTextureSamplerBinding, SPILL_BINDINGS - 2 + std::size(traced)> bindings{};
			const auto rays = std::copy_n(spillBindings.begin(), SPILL_BINDINGS - 2, bindings.begin());
			std::ranges::transform(traced, rays, [sampler](const Impl::NamedTexture &image) {
				return SDL_GPUTextureSamplerBinding{image.Texture, sampler};
			});
			if (!State->EnsureFullscreen(
					State->DeferredLightingRaysPipeline,
					"deferred-lighting-rays.frag",
					static_cast<uint32_t>(bindings.size()),
					4,
					std::array{pbr.Lit.Format}
				))
				return false;
			fullscreen(
				context.Name,
				State->DeferredLightingRaysPipeline,
				pbr.Lit,
				bindings,
				&uniforms,
				&Prepared.SceneLights,
				SDL_FColor{State->FogColour.r, State->FogColour.g, State->FogColour.b, 1.0f},
				&State->Beams
			);
			return applyLocalShadowCorrections();
		}

		fullscreen(
			context.Name,
			State->DeferredLightingPipeline,
			pbr.Lit,
			spillBindings,
			&uniforms,
			&Prepared.SceneLights,
			SDL_FColor{State->FogColour.r, State->FogColour.g, State->FogColour.b, 1.0f},
			&State->Beams
		);
		return applyLocalShadowCorrections();
	}

	bool ViewRecording::RecordNodeWeatherResidency(const graph::RunContext &context) {
		if (context.Writes.size() != 2 || !context.Reads.empty()) return false;
		const auto inputs = WeatherInputs();
		if (!State->Caps.HasCompute || !State->WeatherFieldCompute || !inputs) return true;
		auto *pages = GraphBuffer(context.Writes[0], context, true);
		auto *previousPages = GraphBuffer(context.Writes[1], context, true);
		if (!pages || !previousPages) return RefuseWeather();
		// This weather replaces the shadow map a painted cloud left.
		std::erase_if(State->WeatherGenerations, [this](const WeatherGpuGeneration &generation) {
			if (generation.World != Input.World || generation.Pipeline != Prepared.Pipeline->Name ||
				generation.Pages != nullptr)
				return false;
			// The one in use is filled again in place.
			for (const WeatherShadowCache &map : generation.OtherShadows)
				State->ReleaseGraphTarget(map.Texture);
			return true;
		});
		auto found = std::find_if(
			State->WeatherGenerations.begin(),
			State->WeatherGenerations.end(),
			[this, pages](const WeatherGpuGeneration &generation) {
				return generation.World == Input.World && generation.Pages == pages;
			}
		);
		if (found == State->WeatherGenerations.end()) {
			State->WeatherGenerations.emplace_back();
			found = std::prev(State->WeatherGenerations.end());
			found->World = Input.World;
			found->Pipeline = Prepared.Pipeline->Name;
			found->Pages = pages;
		}
		found->PreviousPages = previousPages;
		if (inputs->Stateful) {
			const glm::ivec4 key{
				inputs->Uniforms.Origin.x, inputs->Uniforms.Origin.y, inputs->Uniforms.Origin.z, 0
			};
			const uint64_t signature = WeatherSignature(inputs->Uniforms);
			if (found->Residency.Matches(signature, Live.Command)) return true;
			EnterNamedPass(context.Name);
			if (!RecordWeatherPages(State->Device, Live.Command, pages, std::span(&key, 1)))
				return RefuseWeather();
			if (!RecordWeatherPages(State->Device, Live.Command, previousPages, std::span(&key, 1)))
				return RefuseWeather();
			found->Residency.Stage(signature, Live.Command);
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		std::array<WeatherResidencyView, weather::MAXIMUM_RESIDENCY_VIEWS> views{};
		size_t viewCount = 0;
		for (const auto &view : State->WeatherViews)
			if (view.World == Input.World) {
				if (viewCount < views.size())
					views[viewCount++] = view.Demand;
				else
					Count(RenderCounter::WeatherRefusedViewDemands, 1);
			}
		WeatherResidencyView currentView;
		currentView.View.Key = scene::MixSignature(
			Input.TargetSlot, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(Input.Target))
		);
		currentView.View.CameraPositionMetres = Input.CameraFrame.Position;
		currentView.ProjectionPixelsPerRadian =
			Prepared.SceneHeight / std::max(Prepared.DrawCamera.FieldOfViewRadians, .01f);
		currentView.View.PortalRevision = WeatherViewRevision(
			Input.Source->CameraCut ? Input.Source->CameraTemporalSequence : 0,
			currentView.ProjectionPixelsPerRadian
		);
		currentView.MaximumDistanceMetres = Prepared.DrawCamera.FarPlane;
		const auto sameCamera = std::find_if(
			views.begin(),
			views.begin() + static_cast<ptrdiff_t>(viewCount),
			[&](const WeatherResidencyView &view) {
				return view.View.CameraPositionMetres == currentView.View.CameraPositionMetres &&
					   view.ProjectionPixelsPerRadian == currentView.ProjectionPixelsPerRadian;
			}
		);
		if (sameCamera == views.begin() + static_cast<ptrdiff_t>(viewCount)) {
			if (viewCount < views.size())
				views[viewCount++] = currentView;
			else {
				// Every refused refinement still samples the guaranteed whole-world coarse field.
				views[viewCount - 1] = currentView;
				Count(RenderCounter::WeatherRefusedViewDemands, 1);
			}
		}
		const auto shadowPlan = BuildWeatherShadowPlan(
			Prepared.CurrentLighting.EnvironmentState.Weather,
			*inputs,
			{State->Sun.x, State->Sun.y, State->Sun.z},
			Prepared.CurrentLighting.EnvironmentState.CloudLayer.Density *
				std::clamp(Prepared.CurrentLighting.EnvironmentState.CloudLayer.Cover, 0.0f, 1.0f),
			scene::MixSignature(
				Prepared.CurrentLighting.EnvironmentState.Clock.Epoch,
				Prepared.CurrentLighting.EnvironmentState.WeatherHistoryRevision
			),
			std::span(views.data(), viewCount),
			WeatherLookOf(
				Prepared.CurrentLighting.EnvironmentState, Prepared.CurrentLighting.EnvironmentState.Weather
			)
		);
		viewCount =
			AppendWeatherShadowDemand(views, viewCount, shadowPlan, inputs->Compiled.Definition.LayerKey);
		const auto plan = BuildWeatherResidency(
			found->Topology,
			Prepared.CurrentLighting.EnvironmentState.Weather,
			inputs->Compiled,
			inputs->Time,
			scene::MixSignature(
				Prepared.CurrentLighting.EnvironmentState.Clock.Epoch,
				Prepared.CurrentLighting.EnvironmentState.WeatherHistoryRevision
			),
			std::span(views.data(), viewCount),
			State->FrameCounter + 1,
			WeatherPresentationSeconds()
		);
		if (!plan) return RefuseWeather();
		found->FieldWords = plan->FieldWords;
		found->TransitionAlpha = plan->TransitionAlpha;
		found->PreviousPageCount = static_cast<uint32_t>(plan->PreviousPages.size());
		if (found->Residency.Matches(plan->Signature, Live.Command)) {
			Count(RenderCounter::WeatherResidencyCacheHits, 1);
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		EnterNamedPass(context.Name);
		std::array<glm::ivec4, WEATHER_MAX_BRICKS> descriptors{};
		uint32_t offsetWords = 0;
		for (size_t index = 0; index < plan->Pages.size(); ++index) {
			descriptors[index] = plan->Pages[index];
			const uint32_t kind = plan->PageKinds[index];
			descriptors[index].w = (plan->Pages[index].w & 31) | static_cast<int32_t>(kind << 5) |
								   static_cast<int32_t>(offsetWords << 7);
			offsetWords += kind == 2 ? 0 : kind == 1 ? 512 : 1024;
		}
		if (!RecordWeatherPages(
				State->Device, Live.Command, pages, std::span(descriptors.data(), plan->Pages.size())
			))
			return RefuseWeather();
		const glm::ivec4 emptyKey{};
		if (!RecordWeatherPages(
				State->Device,
				Live.Command,
				previousPages,
				plan->PreviousPages.empty() ? std::span(&emptyKey, 1) : plan->PreviousPages
			))
			return RefuseWeather();
		found->Residency.Stage(plan->Signature, Live.Command);
		Count(RenderCounter::WeatherRefusedRefinements, plan->RefusedRefinements);
		core::Metrics::SetGauge("render.weather.maintenance_age_ticks", plan->MaintenanceAgeTicks);
		core::Metrics::SetGauge("render.weather.coarse_pages", plan->CoarsePages);
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordNodeWeatherField(const graph::RunContext &context) {
		if (context.Writes.size() != 1 || context.Reads.size() != 1) return false;
		auto inputs = WeatherInputs();
		if (!State->Caps.HasCompute || !State->WeatherFieldCompute || !inputs) {
			// A painted cloud keeps the generation that holds its shadow map, and so does a planet.
			const auto *held = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
			const auto &clouded = Prepared.CurrentLighting.EnvironmentState;
			if ((!DomeCloudCastsShadow(clouded) && !EnvironmentModesOf(clouded).PlanetClouds) ||
				(held != nullptr && held->Pages != nullptr))
				State->ForgetWeatherWorld(Input.World);
			return true;
		}
		auto *pages = GraphBuffer(context.Reads[0], context, false);
		if (!pages) return RefuseWeather();
		auto found = std::find_if(
			State->WeatherGenerations.begin(),
			State->WeatherGenerations.end(),
			[this, pages](const WeatherGpuGeneration &generation) {
				return generation.World == Input.World && generation.Pages == pages;
			}
		);
		if (found == State->WeatherGenerations.end()) {
			State->WeatherGenerations.emplace_back();
			found = std::prev(State->WeatherGenerations.end());
			found->World = Input.World;
			found->Pipeline = Prepared.Pipeline->Name;
			found->Pages = pages;
		}
		if (found->Residency.SignatureFor(Live.Command) == 0) return RefuseWeather();
		const uint64_t physicalBytes =
			inputs->Stateful ? uint64_t(inputs->Uniforms.Grid.w) * 8 : uint64_t(found->FieldWords) * 4;
		auto *cells = GraphBuffer(context.Writes[0], context, true, std::max(uint64_t{8}, physicalBytes));
		if (!cells) return RefuseWeather();
		if (found->Cells != cells) {
			found->Field = {};
			found->Summary = {};
		}
		found->Cells = cells;
		found->PhysicalOwner = inputs->Stateful ? &State->WeatherPhysicalFor(
													  Input.World,
													  WeatherPhysicalSignature(
														  Prepared.CurrentLighting.EnvironmentState,
														  Input.Source->WeatherSimulationLayer,
														  Input.Source->WeatherTerrainRevision
													  )
												  )
												: nullptr;
		if (inputs->Stateful) {
			const auto &source = *Input.Source;
			const bool hadFence = found->PhysicalOwner->Physical.Fence != nullptr;
			const uint64_t submissions = found->PhysicalOwner->Physical.Submissions;
			const bool accepted = PollWeatherSimulationGpu(
				State->Device, State->WeatherEvolutionCompute, found->PhysicalOwner->Physical
			);
			if (found->PhysicalOwner->Physical.Submissions != submissions) {
				Result.ComputeDispatches += found->PhysicalOwner->Physical.LastSubmittedDispatches;
				++Result.AsyncComputeCommandBuffers;
			}
			if (accepted) {
				found->PhysicalOwner->CheckpointSignature = found->PhysicalOwner->PendingCheckpointSignature;
				found->PhysicalOwner->EncodingSignature = found->PhysicalOwner->PendingEncodingSignature;
				found->PhysicalOwner->PhysicalRecipeSignature =
					found->PhysicalOwner->PendingPhysicalRecipeSignature;
			} else if (hadFence && !found->PhysicalOwner->Physical.Fence) {
				found->PhysicalOwner->RefusedStageSignature = found->PhysicalOwner->PendingStageSignature;
				found->PhysicalOwner->CatchupPending = false;
			}
			uint64_t checkpointSignature = 0;
			if (!source.WeatherCheckpoint.empty()) {
				checkpointSignature =
					scene::MixSignature(source.WeatherCheckpointVersion, source.WeatherCheckpointTick);
				checkpointSignature = scene::MixSignature(checkpointSignature, source.WeatherCheckpointEpoch);
				checkpointSignature =
					scene::MixSignature(checkpointSignature, source.WeatherCheckpointRevision);
				if (!source.WeatherCheckpointVersion)
					for (std::byte byte : source.WeatherCheckpoint)
						checkpointSignature =
							scene::MixSignature(checkpointSignature, std::to_integer<uint8_t>(byte));
			}
			if (!found->PhysicalOwner->Physical.Fence) {
				auto &definition = found->PhysicalOwner->ExpectedDefinition;
				if (!definition) {
					auto physicalControls = Prepared.CurrentLighting.EnvironmentState.Weather;
					physicalControls.Paused = false;
					physicalControls.TimeScale = 1;
					definition = weather::MakeSimulationDefinition(
						physicalControls,
						source.WeatherSimulationLayer.IsValid()
							? std::string(source.WeatherSimulationLayer.Text())
							: "weather"
					);
					if (definition) {
						definition->WorldEpoch = Prepared.CurrentLighting.EnvironmentState.Clock.Epoch;
						definition->TerrainRevision = source.WeatherTerrainRevision;
					}
				}
				// Revisions carry forcing edits too. Retain the compatible resident model while
				// requiring the new checkpoint revision before another physical step.
				if (definition)
					definition->Revision =
						Prepared.CurrentLighting.EnvironmentState.Weather.DefinitionRevision;
				if (definition && found->PhysicalOwner->Physical.CellCount &&
					definition->Grid != found->PhysicalOwner->Physical.Definition.Grid) {
					ReleaseWeatherSimulationGpu(State->Device, found->PhysicalOwner->Physical);
					found->PhysicalOwner->CheckpointSignature = 0;
					found->PhysicalOwner->EncodingSignature = 0;
				}
				const auto checkpoint = checkpointSignature != found->PhysicalOwner->CheckpointSignature
											? source.WeatherCheckpoint
											: std::span<const std::byte>{};
				if (found->PhysicalOwner->Physical.Published || !checkpoint.empty()) {
					const auto targetTime =
						weather::WeatherTimeOf(Prepared.CurrentLighting.EnvironmentState.Clock);
					const uint64_t stageSignature = scene::MixSignature(
						scene::MixSignature(
							scene::MixSignature(checkpointSignature, targetTime ? targetTime->PhaseTick : 0),
							Prepared.CurrentLighting.EnvironmentState.Weather.DefinitionRevision
						),
						WeatherEncodingSignature(inputs->Compiled.Profile)
					);
					const bool refused = found->PhysicalOwner->RefusedStageSignature == stageSignature;
					const bool staged = !refused && targetTime && definition &&
										StageWeatherSimulationGpu(
											State->Device,
											State->WeatherEvolutionCompute,
											found->PhysicalOwner->Physical,
											targetTime->PhaseTick,
											inputs->Compiled.Profile,
											checkpoint,
											128,
											&*definition,
											true
										);
					found->PhysicalOwner->CatchupPending =
						staged && targetTime &&
						(found->PhysicalOwner->Physical.Fence
							 ? found->PhysicalOwner->Physical.Run->TargetTick
							 : found->PhysicalOwner->Physical.Tick) < targetTime->PhaseTick;
					if (staged && found->PhysicalOwner->Physical.Fence) {
						found->PhysicalOwner->PendingStageSignature = stageSignature;
						found->PhysicalOwner->PendingCheckpointSignature =
							checkpointSignature ? checkpointSignature
												: found->PhysicalOwner->CheckpointSignature;
						found->PhysicalOwner->PendingEncodingSignature =
							WeatherEncodingSignature(inputs->Compiled.Profile);
						found->PhysicalOwner->PendingPhysicalRecipeSignature = WeatherPhysicalSignature(
							Prepared.CurrentLighting.EnvironmentState,
							Input.Source->WeatherSimulationLayer,
							Input.Source->WeatherTerrainRevision
						);
						Result.ComputeDispatches += found->PhysicalOwner->Physical.LastSubmittedDispatches;
						++Result.AsyncComputeCommandBuffers;
					} else if (!staged && !refused) {
						found->PhysicalOwner->RefusedStageSignature = stageSignature;
						Count(RenderCounter::WeatherStatefulFallbacks, 1);
					}
				}
			}
			inputs = WeatherInputs();
			if (!inputs) return RefuseWeather();
		}
		const auto &environment = Prepared.CurrentLighting.EnvironmentState;
		const WeatherGpuClockSample clockSample{
			.Time = inputs->Time,
			.SourceTick = environment.HasWeatherClock ? environment.Clock.Tick : inputs->Time.PhaseTick,
			.TickRate = environment.Weather.TickRate,
			.Identity = scene::MixSignature(
				scene::MixSignature(environment.CloudProvider.Id, environment.Clock.Epoch),
				environment.WeatherHistoryRevision
			)
		};
		// The shared field stage advances once per logical sample, including batches with many views.
		const auto clockPlan = PlanWeatherGpuClock(found->Clock, clockSample, Live.Command);
		if (!clockPlan) return RefuseWeather();
		if (clockPlan->Action != WeatherGpuClockAction::Reuse) EnterNamedPass(core::Name("weather-clock"));
		if (!RecordWeatherGpuClock(
				State->Device, Live.Command, State->WeatherClockCompute, found->Clock, clockSample
			))
			return RefuseWeather();
		if (clockPlan->Action != WeatherGpuClockAction::Reuse) {
			++Result.ComputeDispatches;
			ClosePass();
		}
		auto fieldIdentity = inputs->Uniforms;
		if (!inputs->Stateful && physicalBytes == 0) {
			fieldIdentity.Time = {};
			fieldIdentity.Phase.x = 0;
			fieldIdentity.Phase.y = 0;
			fieldIdentity.Phase.z = 0;
		}
		const uint64_t signature = scene::MixSignature(
			scene::MixSignature(WeatherSignature(fieldIdentity), found->Residency.SignatureFor(Live.Command)),
			Prepared.CurrentLighting.EnvironmentState.CloudProvider.Id
		);
		if (found->Field.Matches(signature, Live.Command)) {
			if (found->Field.Pending && found->Field.PendingCommand == GpuCommandIdentity(Live.Command))
				found->PendingRenderInputs = *inputs;
			else
				found->RenderInputs = *inputs;
			Count(RenderCounter::WeatherFieldCacheHits, 1);
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		EnterNamedPass(context.Name);
		if (!inputs->Stateful && physicalBytes == 0) {
			if (!found->Field.Ready && !RecordWeatherEmptyField(State->Device, Live.Command, cells))
				return RefuseWeather();
			Count(RenderCounter::WeatherCertifiedEmptyFieldSkips, 1);
		} else if (inputs->Stateful && inputs->Uniforms.Phase.z != UINT32_MAX) {
			auto *copy = SDL_BeginGPUCopyPass(Live.Command);
			if (!copy) return RefuseWeather();
			const SDL_GPUBufferLocation from{found->PhysicalOwner->Physical.PublishedPacked, 0};
			const SDL_GPUBufferLocation to{cells, 0};
			SDL_CopyGPUBufferToBuffer(copy, &from, &to, found->PhysicalOwner->Physical.CellCount * 8, true);
			SDL_EndGPUCopyPass(copy);
			Count(
				RenderCounter::WeatherStatefulPackedCopyBytes, found->PhysicalOwner->Physical.CellCount * 8
			);
		} else {
			if (!RecordWeatherField(
					Live.Command,
					State->WeatherFieldCompute,
					cells,
					pages,
					inputs->Uniforms,
					physicalBytes,
					found->Clock.Buffer
				))
				return RefuseWeather();
			++Result.ComputeDispatches;
		}
		found->Field.Stage(signature, Live.Command);
		found->PendingRenderInputs = *inputs;
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordNodeWeatherSummary(const graph::RunContext &context) {
		if (context.Reads.size() != 2 || context.Writes.size() != 1) return false;
		const auto inputs = WeatherInputs();
		if (!State->Caps.HasCompute || !State->WeatherSummaryCompute || !inputs) return true;
		auto *cells = GraphBuffer(context.Reads[0], context, false);
		auto *summaries = GraphBuffer(context.Writes[0], context, true);
		if (!cells || !summaries) return RefuseWeather();
		const auto found = std::find_if(
			State->WeatherGenerations.begin(),
			State->WeatherGenerations.end(),
			[this, cells](const WeatherGpuGeneration &generation) {
				return generation.World == Input.World && generation.Cells == cells;
			}
		);
		if (found == State->WeatherGenerations.end()) return RefuseWeather();
		const uint64_t signature =
			!inputs->Stateful && found->FieldWords == 0
				? found->Field.SignatureFor(Live.Command)
				: scene::MixSignature(
					  scene::MixSignature(
						  WeatherSignature(inputs->Uniforms), found->Residency.SignatureFor(Live.Command)
					  ),
					  Prepared.CurrentLighting.EnvironmentState.CloudProvider.Id
				  );
		if (!found->Field.Matches(signature, Live.Command)) return RefuseWeather();
		if (found->Summaries == summaries && found->Summary.Matches(signature, Live.Command)) {
			Count(RenderCounter::WeatherSummaryCacheHits, 1);
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		EnterNamedPass(context.Name);
		if (!RecordWeatherSummary(
				Live.Command,
				State->WeatherSummaryCompute,
				cells,
				found->Pages,
				summaries,
				inputs->Uniforms,
				found->Clock.Buffer
			))
			return RefuseWeather();
		found->Summaries = summaries;
		found->Summary.Stage(signature, Live.Command);
		++Result.ComputeDispatches;
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordNodeWeatherIntegrate(const graph::RunContext &context) {
		// The atlas of local light shadows is an optional seventh read.
		if (context.Reads.size() < 6 || context.Reads.size() > 7 || context.Writes.size() != 2) return false;
		if (PlanetCloudsHere()) return RecordPlanetClouds(context);
		const auto inputs = WeatherInputs();
		if (Live.WeatherFallbackApplied || !State->Caps.HasCompute || !State->WeatherRaysCompute || !inputs ||
			!VisibleWeatherMedium(Prepared.CurrentLighting.EnvironmentState))
			return true;
		const auto generation = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		if (generation == nullptr || !WeatherProductsReady(generation, Live.Command)) return true;
		if (!inputs->Stateful && generation->FieldWords == 0) return true;
		const auto depth = GraphTexture(context.Reads[1], context, false);
		const auto target = GraphTexture(context.Writes[0], context, true);
		const auto cloudDepth = GraphTexture(context.Writes[1], context, true);
		auto *cells = GraphBuffer(context.Reads[2], context, false);
		auto *summaries = GraphBuffer(context.Reads[3], context, false);
		auto *pages = GraphBuffer(context.Reads[4], context, false);
		auto *previousPages = GraphBuffer(context.Reads[5], context, false);
		if (!depth.IsValid() || !target.IsValid() || !cloudDepth.IsValid() || !cells || !summaries ||
			!pages || !previousPages || target.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT ||
			cloudDepth.Format != target.Format || cloudDepth.Width != target.Width ||
			cloudDepth.Height != target.Height)
			return true;
		const auto &environment = Prepared.CurrentLighting.EnvironmentState;
		const auto &controls = environment.Weather;
		const auto &appearance = environment.CloudLayer;
		WeatherRayUniforms uniforms;
		uniforms.ClipToEye = PassUnclip::OfScene(Prepared.SkyViewProjection, glm::vec3(Prepared.CameraEye));
		// z selects the preset's presentation profile in weather-clouds.comp.
		// w packs the budgeted ray extent the integrator marches, x | y << 16.
		const glm::uvec2 rays = WeatherRayExtent(target.Width, target.Height);
		uniforms.ImageExtent = {
			depth.Width,
			depth.Height,
			static_cast<uint32_t>(environment.CloudVolume.Shader),
			rays.x | (rays.y << 16)
		};
		uniforms.Eye = Prepared.CameraEye;
		const glm::vec4 span = WeatherHorizontalSpan(controls, glm::vec3(uniforms.Eye));
		uniforms.Minimum = {span.x, controls.BaseHeightMetres, span.y, controls.CellSizeMetres};
		uniforms.Maximum = {span.z, controls.BaseHeightMetres + controls.ThicknessMetres, span.w, 0};
		uniforms.Maximum.w = glm::length(glm::vec3(uniforms.Maximum - uniforms.Minimum)) +
							 glm::length(glm::vec3(uniforms.Eye - uniforms.Minimum));
		uniforms.ColourExtinction = {
			appearance.Colour.R,
			appearance.Colour.G,
			appearance.Colour.B,
			weather::ExtinctionPerMetre(controls.CondensateScale) * appearance.Density *
				std::clamp(appearance.Cover, 0.0f, 1.0f)
		};
		const auto cloudLighting = WeatherLightingOf(LightingHere(Prepared.CurrentLighting, State->Place));
		uniforms.Sun = cloudLighting.Direction;
		uniforms.SunColour = cloudLighting.Direct;
		uniforms.Ambient = cloudLighting.Ambient;
		if (generation->Pages != pages) return true;
		uniforms.Quality = {
			std::clamp(environment.CloudVolume.Steps, 2u, 64u) * 4u,
			std::bit_cast<uint32_t>(controls.LodError),
			generation->PreviousPageCount,
			std::bit_cast<uint32_t>(generation->TransitionAlpha)
		};
		uniforms.Field = inputs->Uniforms;
		ApplyWeatherLook(uniforms, WeatherLookOf(environment, controls));
		// A fresh ray position inside each pixel every frame the temporal
		// pass accumulates; see `WeatherTemporalHistory::JitterFrame`.
		uniforms.Frame.x =
			State->WeatherTemporalAt(Input.TargetSlot, Input.World, Prepared.Pipeline->Name).JitterFrame;
		EnterNamedPass(context.Name);
		// Light each cloud sample by the sun transmittance the world's cloud
		// shadow map cached this frame, when it has one for this command.
		SDL_GPUTexture *sunShadow = nullptr;
		if (environment.Weather.ShadowsEnabled && generation->Shadows.Texture != nullptr)
			if (const auto *sunLighting = generation->Shadows.LightingFor(Live.Command)) {
				uniforms.SunShadow = *sunLighting;
				sunShadow = generation->Shadows.Texture;
			}
		// Bake the field into the 3D texture the march reads, then march.
		PlanWeatherBake(uniforms);
		if (!EnsureWeatherBake(State->Device, generation->Bake, uniforms)) return true;
		Result.ComputeDispatches += static_cast<uint32_t>(PrepareWeatherBake(
			Live.Command,
			State->WeatherBakeCompute,
			State->WeatherDetailCompute,
			cells,
			summaries,
			pages,
			previousPages,
			generation->Bake,
			State->WeatherSampler,
			uniforms,
			generation->Clock.Buffer,
			WeatherBakeFieldSignature(
				*generation,
				*inputs,
				environment.HasWeatherClock ? environment.Clock.Tick : inputs->Time.PhaseTick,
				Live.Command
			)
		));
		ReadLocalShadows(context);
		if (!RecordWeatherRays(
				Live.Command,
				State->WeatherRaysCompute,
				cells,
				summaries,
				pages,
				previousPages,
				depth.Texture,
				target.Texture,
				cloudDepth.Texture,
				State->WeatherSampler,
				rays.x,
				rays.y,
				uniforms,
				generation->Clock.Buffer,
				sunShadow,
				generation->Bake.Texture,
				generation->Bake.Detail,
				{&Prepared.SceneLights, &State->LocalShadowReads, State->LocalShadowAtlasBinding()}
			))
			return true;
		++Result.ComputeDispatches;
		Live.WeatherIntegrationRecorded = true;
		Live.WeatherBefore = [this,
							  uniforms,
							  cells,
							  summaries,
							  pages,
							  previousPages,
							  sunShadow,
							  clock = generation->Clock.Buffer,
							  baked = generation->Bake.Texture,
							  detail = generation->Bake.Detail](
								 SDL_GPUTexture *before,
								 glm::uvec2 size,
								 SDL_GPUTexture *light,
								 SDL_GPUTexture *depths
							 ) mutable {
			const glm::uvec2 marched = WeatherRayExtent(size.x, size.y);
			uniforms.ImageExtent = {size.x, size.y, uniforms.ImageExtent.z, marched.x | (marched.y << 16)};
			// No history smooths this one, so every ray goes through the middle of its texel.
			uniforms.Frame.x = 0;
			if (!RecordWeatherRays(
					Live.Command,
					State->WeatherRaysCompute,
					cells,
					summaries,
					pages,
					previousPages,
					before,
					light,
					depths,
					State->WeatherSampler,
					marched.x,
					marched.y,
					uniforms,
					clock,
					sunShadow,
					baked,
					detail,
					{&Prepared.SceneLights, &State->LocalShadowReads, State->LocalShadowAtlasBinding()}
				))
				return glm::vec2(0.0f);
			++Result.ComputeDispatches;
			return glm::vec2(marched) / glm::vec2(size);
		};
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordNodeWeatherHistory(const graph::RunContext &context) {
		if (!context.Reads.empty() || context.Writes.size() != 2) return false;
		if (PlanetCloudsHere()) return true;
		const auto inputs = WeatherInputs();
		const auto generation = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		const bool empty =
			inputs && !inputs->Stateful && generation != nullptr && generation->FieldWords == 0;
		if (!inputs || !Prepared.CurrentLighting.EnvironmentState.CloudLayer.Enabled || empty)
			State->ReleaseWeatherTemporalSlot(Input.TargetSlot);
		// Previous images are optional on the first frame. Reconstruction binds
		// initialized current samples until a submitted history is available.
		EnterNamedPass(context.Name);
		return true;
	}

	bool ViewRecording::RecordNodeWeatherReconstruct(const graph::RunContext &context) {
		if (context.Reads.size() != 6 || context.Writes.size() != 2) return false;
		if (PlanetCloudsHere()) return RecordPlanetCloudReconstruct(context);
		const auto inputs = WeatherInputs();
		const auto generation = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		const bool empty =
			inputs && !inputs->Stateful && generation != nullptr && generation->FieldWords == 0;
		const auto fallback = [&]() {
			State->ReleaseWeatherTemporalSlot(Input.TargetSlot);
			if (!Live.WeatherFallbackApplied && !empty && WeatherVolumeAvailable() &&
				VisibleWeatherMedium(Prepared.CurrentLighting.EnvironmentState)) {
				const auto source = GraphTexture(context.Reads[0], context, false);
				const auto depth = GraphTexture(context.Reads[1], context, false);
				const auto target = GraphTexture(context.Writes[1], context, true);
				if (RecordWeatherFallback(context, source, depth, target, {}, false, true, true)) {
					Live.WeatherFallbackApplied = true;
					return true;
				}
			}
			return PublishIdentity(context, context.Reads[0], context.Writes[1]);
		};
		if (!Live.WeatherIntegrationRecorded || !inputs || !State->WeatherTemporalCompute ||
			!State->WeatherReconstructCompute ||
			!Prepared.CurrentLighting.EnvironmentState.CloudLayer.Enabled || empty) {
			return fallback();
		}
		const auto source = GraphTexture(context.Reads[0], context, false);
		const auto depth = GraphTexture(context.Reads[1], context, false);
		const auto clouds = GraphTexture(context.Reads[2], context, false);
		const auto cloudDepth = GraphTexture(context.Reads[3], context, false);
		const auto resolved = GraphTexture(context.Writes[0], context, true);
		const auto target = GraphTexture(context.Writes[1], context, true);
		if (!source.IsValid() || !depth.IsValid() || !clouds.IsValid() || !cloudDepth.IsValid() ||
			!resolved.IsValid() || !target.IsValid() || source.Width != target.Width ||
			source.Height != target.Height || depth.Width != target.Width || depth.Height != target.Height ||
			clouds.Width != resolved.Width || clouds.Height != resolved.Height ||
			cloudDepth.Width != resolved.Width || cloudDepth.Height != resolved.Height ||
			!HoldsLight(source.Format) || target.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT ||
			clouds.Format != target.Format || cloudDepth.Format != target.Format ||
			resolved.Format != target.Format)
			return fallback();
		auto &history = State->WeatherTemporalAt(Input.TargetSlot, Input.World, Prepared.Pipeline->Name);
		if (!EnsureWeatherTemporalHistory(State->Device, history, resolved.Width, resolved.Height))
			return fallback();
		const auto &environment = Prepared.CurrentLighting.EnvironmentState;
		auto identity = inputs->Uniforms;
		identity.Time = {};
		identity.Phase.x = 0;
		identity.Phase.y = 0;
		identity.Phase.z = 0;
		uint64_t content = WeatherSignature(identity);
		content = scene::MixSignature(content, environment.CloudVolume.Steps);
		// The preset's body and whether clouds are lit through their shadow map
		// both change what is drawn, so a switch must not blend old frames.
		content = scene::MixSignature(content, static_cast<uint32_t>(environment.CloudVolume.Shader));
		content = scene::MixSignature(content, environment.Weather.ShadowsEnabled ? 1u : 0u);
		for (float value :
			 {environment.CloudLayer.Colour.R,
			  environment.CloudLayer.Colour.G,
			  environment.CloudLayer.Colour.B,
			  environment.CloudLayer.Density,
			  environment.CloudLayer.Cover,
			  environment.CloudVolume.Scattering,
			  environment.Weather.CondensateScale,
			  State->Sun.x,
			  State->Sun.y,
			  State->Sun.z})
			content = scene::MixSignature(content, std::bit_cast<uint32_t>(value));
		const auto cloudLighting = WeatherLightingOf(LightingHere(Prepared.CurrentLighting, State->Place));
		for (const auto colour : {cloudLighting.Direct, cloudLighting.Ambient, cloudLighting.Direction})
			for (glm::length_t lane = 0; lane < 3; ++lane)
				content = scene::MixSignature(content, std::bit_cast<uint32_t>(colour[lane]));
		WeatherTemporalFrame current;
		current.Key.World = Input.World;
		current.Key.Provider = environment.CloudProvider.Id;
		current.Key.Content = content;
		current.Key.Epoch = environment.Clock.Epoch;
		current.Key.TimelineRevision =
			scene::MixSignature(environment.Clock.DefinitionRevision, environment.WeatherHistoryRevision);
		current.Key.Tick =
			inputs->Stateful ? uint64_t(inputs->Uniforms.Phase.x) | (uint64_t(inputs->Uniforms.Phase.y) << 32)
							 : inputs->Time.PhaseTick;
		current.Key.TickRate = environment.Weather.TickRate;
		// The integrator marched only the budgeted corner of the cloud images.
		const glm::uvec2 rays = WeatherRayExtent(resolved.Width, resolved.Height);
		current.Key.Width = rays.x;
		current.Key.Height = rays.y;
		current.Key.CellSizeMetres = environment.Weather.CellSizeMetres;
		current.Key.DisplacementQ8 = inputs->Time.DisplacementQ8;
		current.Key.CameraCut = Prepared.CameraCut;
		current.ViewProjection = Prepared.SkyViewProjection;
		current.Eye = glm::vec3(Prepared.CameraEye);
		WeatherReconstructionUniforms uniforms;
		uniforms.ClipToEye = PassUnclip::OfScene(Prepared.SkyViewProjection, glm::vec3(Prepared.CameraEye));
		uniforms.PreviousViewProjection = history.Accepted.ViewProjection;
		uniforms.Eye = Prepared.CameraEye;
		uniforms.PreviousEye = glm::vec4(history.Accepted.Eye, 0);
		uniforms.Extents = {target.Width, target.Height, rays.x, rays.y};
		uniforms.CloudDisplacement.w =
			static_cast<float>(Prepared.CurrentLighting.EnvironmentState.CloudEffect);
		const bool compatible = history.Ready && !history.PendingCommand &&
								inputs->Uniforms.Phase.z != UINT32_MAX &&
								WeatherTemporalCompatible(history.Accepted, current);
		if (compatible) {
			uniforms.CloudDisplacement = glm::vec4(
				WeatherCloudDisplacement(history.Accepted.Key, current.Key), uniforms.CloudDisplacement.w
			);
			history.JitterFrame = history.JitterFrame + 1 == 0 ? 1 : history.JitterFrame + 1;
		} else {
			uniforms.Limits.x = 0;
			history.JitterFrame = 0;
			Count(RenderCounter::WeatherHistoryResets, 1);
		}
		history.Stage(current, Live.Command);
		EnterNamedPass(context.Name);
		if (!RecordWeatherReconstruction(
				Live.Command,
				State->WeatherTemporalCompute,
				State->WeatherReconstructFor(Prepared.CurrentLighting.EnvironmentState.CloudShader),
				source.Texture,
				depth.Texture,
				clouds.Texture,
				cloudDepth.Texture,
				resolved.Texture,
				target.Texture,
				history,
				State->WeatherSampler,
				uniforms
			))
			return fallback();
		Result.ComputeDispatches += 2;
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordNodeSkyboxCompute(const graph::RunContext &context) {
		// Tier B intentionally retains the sky draw but omits this compute-only
		// producer. Its sky handler binds the procedural fallback below.
		if (!State->Caps.HasCompute) return true;
		if (context.Reads.size() != 0 || context.Writes.size() != 1) return false;
		const Impl::NamedTexture target = GraphTexture(context.Writes.front(), context, true);
		if (!target.IsValid()) return Prepared.CurrentLighting.EnvironmentState.HasWeatherCompute;
		if (target.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT) return false;
		const bool recorded = State->RecordEnvironmentSkybox(
			Prepared.CurrentLighting.EnvironmentState,
			Live.Command,
			target.Texture,
			target.Width,
			target.Height,
			Result.ComputeDispatches,
			[this, name = context.Name] { EnterNamedPass(name); }
		);
		if (recorded) {
			Live.OpaqueSkyTexture = target.Texture;
			StageHistoryWrites(context, Live.Command);
		}
		return recorded || Prepared.CurrentLighting.EnvironmentState.HasWeatherCompute;
	}

	bool ViewRecording::RecordNodeCloudsCompute(const graph::RunContext &context) {
		if (!State->Caps.HasCompute) return true;
		if (context.Reads.size() != 1 || context.Writes.size() != 1) {
			ENGINE_ERROR(
				"clouds compute '{}' requires one sky input and one clouds output, got {} and {}",
				context.Name.Text(),
				context.Reads.size(),
				context.Writes.size()
			);
			return false;
		}
		const Impl::NamedTexture source = GraphTexture(context.Reads.front(), context, false);
		const Impl::NamedTexture target = GraphTexture(context.Writes.front(), context, true);
		if (!source.IsValid()) {
			ENGINE_ERROR("clouds compute '{}' could not allocate environment-sky", context.Name.Text());
			return Prepared.CurrentLighting.EnvironmentState.HasWeatherCompute;
		}
		if (!target.IsValid()) {
			ENGINE_ERROR("clouds compute '{}' could not allocate environment-clouds", context.Name.Text());
			return Prepared.CurrentLighting.EnvironmentState.HasWeatherCompute;
		}
		if (source.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT || target.Format != source.Format) {
			ENGINE_ERROR(
				"clouds compute '{}' requires matching RGBA16F sky and clouds textures", context.Name.Text()
			);
			return false;
		}
		if (target.Width != source.Width || target.Height != source.Height) {
			ENGINE_ERROR(
				"clouds compute '{}' requires matching sky and clouds extents, got {}x{} and {}x{}",
				context.Name.Text(),
				source.Width,
				source.Height,
				target.Width,
				target.Height
			);
			return false;
		}
		if (EnvironmentModesOf(Prepared.CurrentLighting.EnvironmentState).Planet) {
			const bool made = State->RecordPlanetEnvironment(
				Prepared.Place,
				Live.Command,
				source.Texture,
				target.Texture,
				target.Width,
				target.Height,
				Result.ComputeDispatches,
				[this, name = context.Name] { EnterNamedPass(name); }
			);
			if (made) StageHistoryWrites(context, Live.Command);
			return made;
		}
		const bool recorded = State->RecordEnvironmentClouds(
			Prepared.CurrentLighting.EnvironmentState,
			Live.Command,
			source.Texture,
			target.Texture,
			target.Width,
			target.Height,
			Result.ComputeDispatches,
			Live.OpaqueSkyTexture == source.Texture,
			[this, name = context.Name] { EnterNamedPass(name); },
			WeatherVolumeAvailable()
		);
		if (!recorded) {
			ENGINE_ERROR("clouds compute '{}' could not record its compute pass", context.Name.Text());
		}
		if (recorded) StageHistoryWrites(context, Live.Command);
		if (!recorded && Prepared.CurrentLighting.EnvironmentState.HasWeatherCompute)
			return PublishIdentity(context, context.Reads[0], context.Writes[0]);
		return recorded;
	}

	glm::vec2 LensMiddle(const glm::mat4 &viewProjection) {
		const glm::dmat4 rows = glm::transpose(glm::dmat4(viewProjection));
		const glm::dvec3 ahead(rows[3]);
		const double along = glm::dot(ahead, ahead);
		if (along < 1e-12) return glm::vec2{0.0f};
		return glm::vec2(
			glm::dvec2(glm::dot(glm::dvec3(rows[0]), ahead), glm::dot(glm::dvec3(rows[1]), ahead)) / along
		);
	}

	PassRays PassRaysOf(const glm::mat4 &viewProjection, const glm::vec3 &eye) {
		// From clip space to places relative to the eye. The third column is the way through depth.
		const glm::dmat4 place =
			glm::inverse(glm::translate(SceneDepth::Turned(viewProjection), glm::dvec3(eye)));
		const glm::dvec3 forward(glm::transpose(glm::dmat4(viewProjection))[3]);
		PassRays rays;
		rays.Eye = glm::vec4(eye, 1.0f);
		// Clip coordinates run from -1 to 1, and up where a UV runs down.
		const auto spread = [](glm::vec4(&into)[3], glm::dvec3 middle, glm::dvec3 right, glm::dvec3 up) {
			into[0] = glm::vec4(glm::vec3(middle - right + up), 0.0f);
			into[1] = glm::vec4(glm::vec3(2.0 * right), 0.0f);
			into[2] = glm::vec4(glm::vec3(-2.0 * up), 0.0f);
		};
		if (glm::dot(forward, forward) < 1e-12) {
			const double scale = 1.0 / place[3].w;
			const glm::dvec3 middle = glm::dvec3(eye) + glm::dvec3(place[3] + place[2]) * scale;
			spread(rays.Start, middle, glm::dvec3(place[0]) * scale, glm::dvec3(place[1]) * scale);
			rays.Direction[0] = glm::vec4(glm::vec3(-glm::normalize(glm::dvec3(place[2]))), 0.0f);
			return rays;
		}
		// Every ray of a lens goes through the one point that no depth moves.
		const glm::dvec3 centre = glm::dvec3(place[2]) / place[2].w;
		const auto along = [&](const glm::dvec4 &column) { return glm::dvec3(column) - column.w * centre; };
		const glm::dvec3 middle = along(place[3]);
		const double scale = 1.0 / glm::length(middle);
		spread(rays.Direction, middle * scale, along(place[0]) * scale, along(place[1]) * scale);
		rays.Start[0] = rays.Eye;
		return rays;
	}

	SkyUniforms SkyUniformsOf(
		const PbrUniforms &pass,
		const PassUnclip &clipToEye,
		const scene::StarsEffect &stars,
		const scene::AuroraEffect &aurora,
		double seconds
	) {
		SkyUniforms sky{
			.ClipToEye = clipToEye,
			.ClipToScene = clipToEye,
			.Planes = pass.Planes,
			.Target = pass.Target,
			.Direction = pass.Direction,
			.Ambient = pass.Ambient,
			.OutdoorAmbient = pass.OutdoorAmbient,
			.Direct = pass.Direct,
			.Eye = pass.Eye,
			.CameraDepth = pass.CameraDepth,
			.FogColour = pass.FogColour,
			.Fog = pass.Fog,
			.Shadow = pass.Shadow,
			.Crowns = pass.Crowns,
		};
		if (aurora.Enabled) {
			sky.AuroraFoot = {aurora.Color.R, aurora.Color.G, aurora.Color.B, aurora.Brightness};
			sky.AuroraCrown = {aurora.CrownColor.R, aurora.CrownColor.G, aurora.CrownColor.B, aurora.Cover};
			// Its patterns repeat nowhere, so the clock starts over only after a day, while a
			// float still tells thousandths apart.
			const double drift = std::fmod(std::max(seconds, 0.0) * aurora.Speed, 86400.0);
			// A thousand layouts, none so far out that the noise loses its detail.
			sky.AuroraMotion = {
				static_cast<float>(drift), static_cast<float>(aurora.Seed % 1000u), 0.0f, 0.0f
			};
		}
		if (!stars.Enabled) return sky;
		sky.StarShape = {stars.Density, stars.Size, stars.Brightness, std::bit_cast<float>(stars.Seed)};
		sky.StarColour = {stars.Color.R, stars.Color.G, stars.Color.B, stars.ColorVariation};
		// The shader's twinkle rates are whole cycles per hour, so wrapping the
		// clock to one hour keeps it precise in float without a visible jump.
		const double wrapped = std::fmod(std::max(seconds, 0.0), 3600.0);
		sky.StarMotion = {stars.Twinkle, stars.HorizonFade, static_cast<float>(wrapped), 1.0f};
		return sky;
	}

	bool ViewRecording::RecordNodeSky(const graph::RunContext &context) {
		if ((context.Reads.size() != 2 && context.Reads.size() != 3) || context.Writes.size() != 1)
			return false;
		const auto environment =
			context.Reads.size() == 3 ? GraphTexture(context.Reads[2], context, false) : Impl::NamedTexture{};
		const auto source = GraphTexture(context.Reads[0], context, false);
		const auto depth = GraphTexture(context.Reads[1], context, false);
		const bool blackSky = source.IsValid() && source.Texture == Live.BlackSkyLit &&
							  depth.Texture == Live.EmptyHardwareDepth &&
							  State->IsBlackEnvironment(
								  Prepared.CurrentLighting.EnvironmentState, Live.Command, environment.Texture
							  );
		const auto &authored = Prepared.CurrentLighting.EnvironmentState;
		const bool volume = WeatherVolumeAvailable();
		const auto generation = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		const bool products = generation != nullptr && WeatherProductsReady(generation, Live.Command);
		const bool legacyClouds =
			!volume &&
			std::any_of(State->Environments.begin(), State->Environments.end(), [&](const auto &entry) {
				return entry.CloudTarget == environment.Texture &&
					   entry.Cloud.SignatureFor(Live.Command) != 0;
			});
		const bool cloudFallback = VisibleWeatherMedium(authored) && !(volume && products) && !legacyClouds;
		const auto modes = EnvironmentModesOf(authored);
		const bool skyFallback =
			!environment.IsValid() && (modes.Skybox != 0 || modes.Atmosphere != 0 || cloudFallback);
		// Stars and an aurora need the sky pass even over an otherwise black environment.
		const bool empty = Input.Source != nullptr && Input.Source->TransparentBackground;
		Live.Activity.Sky =
			empty ||
			(environment.IsValid() && (!blackSky || State->Stars.Enabled || State->Aurora.Enabled)) ||
			skyFallback || cloudFallback || modes.Planet;
		if (!Live.Activity.Sky) return PublishIdentity(context, context.Reads[0], context.Writes[0]);
		const auto target = GraphTexture(context.Writes[0], context, true);
		if (!source.IsValid() || !target.IsValid() || source.Texture == target.Texture) return false;
		if (!modes.Planet && (skyFallback || cloudFallback)) {
			if (RecordWeatherFallback(
					context, source, depth, target, environment, true, cloudFallback, false
				)) {
				Live.WeatherFallbackApplied = cloudFallback;
				return true;
			}
			return PublishIdentity(context, context.Reads[0], context.Writes[0]);
		}
		const std::array bindings{
			SDL_GPUTextureSamplerBinding{source.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{Live.DepthTarget.texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{
				environment.IsValid() ? environment.Texture : State->FallbackTexture, Live.Sampler
			},
		};
		SkyUniforms sky = SkyUniformsOf(
			Prepared.Uniforms,
			PassUnclip::OfScene(Prepared.SkyViewProjection, glm::vec3(Prepared.CameraEye)),
			State->Stars,
			State->Aurora,
			State->AnimationSeconds
		);
		// The shader has no use for the fog's own range. X and Y are the edge fade,
		// and W is one to draw the sky behind everything, two to leave it empty.
		sky.ClipToScene =
			PassUnclip::OfScene(Prepared.Matrices.ViewProjection, glm::vec3(Prepared.CameraEye));
		const glm::vec2 fade = Input.Source != nullptr ? Input.Source->EdgeFade : glm::vec2(0.0f);
		sky.Fog = {fade, 0.0f, empty ? 2.0f : 1.0f};
		if (modes.Planet) {
			// An eye thousands of kilometres from the world's zero is so far that floats lose the near
			// plane beside its place, so a matrix is made round the eye.
			const glm::vec3 aside =
				glm::vec3(Prepared.CameraEye) -
				glm::vec3(
					Input.CameraFrame.Position.X, Input.CameraFrame.Position.Y, Input.CameraFrame.Position.Z
				);
			const PassUnclip roundEye = PassUnclip::OfScene(
				Prepared.Matrices.Projection *
					glm::translate(glm::mat4(glm::mat3(Prepared.Matrices.View)), aside),
				glm::vec3(0.0f)
			);
			// Depth is turned back by the matrix it was drawn with: one whose near plane is rounded half a
			// percent otherwise puts a sea 1,000 km off 5 km too high or low, another way in each frame, and
			// the air before it blinks. Only one that lost its near plane says nothing about depth.
			const glm::dvec3 eye(Prepared.CameraEye);
			const double drawn =
				(SceneDepth::Turned(Prepared.Matrices.ViewProjection) * glm::dvec4(eye, 1.0)).z;
			if (!(drawn > 0.0)) sky.ClipToScene = roundEye;
			if (!(Input.Viewer.Back > 0.0f)) sky.ClipToEye = roundEye;
			return RecordPlanetSky(context, source, target, environment, sky);
		}
		Fullscreen(
			context.Name,
			State->SkyPipeline,
			target,
			bindings,
			nullptr,
			nullptr,
			SDL_FColor{},
			&sky,
			sizeof(sky)
		);
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordPlanetSky(
		const graph::RunContext &context,
		const Impl::NamedTexture &lit,
		const Impl::NamedTexture &target,
		const Impl::NamedTexture &environment,
		const SkyUniforms &sky
	) {
		const std::array formats{target.Format};
		if (!State->EnsureFullscreen(State->PlanetSkyPipeline, "planet-sky.frag", 4, 3, formats))
			return PublishIdentity(context, context.Reads[0], context.Writes[0]);
		SDL_GPUTexture *const space = State->SpaceOf(environment.Texture);
		// The shadows of the clouds lie in the air as well.
		const auto weather = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		const WeatherShadowLightingUniforms *const clouds =
			weather != nullptr && weather->Shadows.Texture != nullptr &&
					PlanetCloudCastsShadow(Prepared.CurrentLighting.EnvironmentState)
				? weather->Shadows.LightingFor(Live.Command)
				: nullptr;
		const std::array bindings{
			SDL_GPUTextureSamplerBinding{lit.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{Live.DepthTarget.texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{space != nullptr ? space : State->FallbackTexture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{
				clouds != nullptr ? weather->Shadows.Texture : State->FallbackTexture, State->WeatherSampler
			},
		};
		PlaceRows place = Prepared.Place;
		place.Head[9].w = space != nullptr ? 1.0f : 0.0f;
		SDL_PushGPUFragmentUniformData(Live.Command, 1, &place, sizeof(place));
		const WeatherShadowLightingUniforms shades =
			clouds != nullptr ? *clouds : WeatherShadowLightingUniforms{};
		SDL_PushGPUFragmentUniformData(Live.Command, 2, &shades, sizeof(shades));
		Fullscreen(
			context.Name,
			State->PlanetSkyPipeline,
			target,
			bindings,
			nullptr,
			nullptr,
			SDL_FColor{},
			&sky,
			sizeof(sky)
		);
		StageHistoryWrites(context, Live.Command);
		// All that is drawn after this lays the air before itself.
		State->UsePlace(Prepared.Place.WithAirBefore());
		return true;
	}

	bool ViewRecording::FogDraws() const {
		if (Prepared.Uniforms.CloudCentreEnabled.w >= 0.5f) return true;
		const scene::WorldLighting &lighting = Prepared.CurrentLighting;
		const auto volumes =
			std::span(lighting.Volumes).first(std::min(lighting.VolumeCount, lighting.Volumes.size()));
		if (volumes.empty()) return false;
		// Those out of view still shade the ones in it, so either all are marched or none.
		const graph::Frustum frustum = graph::Frustum::FromViewProjection(Prepared.Matrices.ViewProjection);
		return std::ranges::any_of(volumes, [&](const scene::VolumeState &volume) {
			return frustum.Intersects(volume.Frame.Position, volume.HalfExtent.Magnitude());
		});
	}

	bool ViewRecording::MarchFog(
		const Impl::NamedTexture &medium,
		SDL_GPUTexture *depth,
		const PbrUniforms &uniforms,
		SDL_GPUTexture *weather
	) {
		const std::array marchBindings{
			SDL_GPUTextureSamplerBinding{depth, Live.Sampler},
			State->LocalShadowAtlasBinding(),
			SDL_GPUTextureSamplerBinding{
				weather != nullptr ? weather : State->FallbackTexture, State->Textures.Sampler()
			},
		};
		SDL_GPUColorTargetInfo half{};
		half.texture = medium.Texture;
		half.load_op = SDL_GPU_LOADOP_DONT_CARE;
		half.store_op = SDL_GPU_STOREOP_STORE;
		half.cycle = true;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &half, 1, nullptr);
		if (pass == nullptr) return false;
		State->Graphics.Bind(pass, State->VolumePipeline, State->VolumePipeline.Formats);
		// The march does not read a grid of lamps it has no cells of, but the slot must hold something.
		const std::array<SDL_GPUBuffer *, 2> fields{
			State->CloudDensityBuffer,
			State->Glow.Buffer != nullptr ? State->Glow.Buffer : State->CloudDensityBuffer,
		};
		SDL_BindGPUFragmentStorageBuffers(pass, 0, fields.data(), static_cast<uint32_t>(fields.size()));
		SDL_BindGPUFragmentSamplers(
			pass, 0, marchBindings.data(), static_cast<uint32_t>(marchBindings.size())
		);
		PbrUniforms here = uniforms;
		here.Direct *= State->Place.SunHere();
		here.OutdoorAmbient *= State->Place.SkyHere();
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &here, sizeof(here));
		SDL_PushGPUFragmentUniformData(Live.Command, 1, &Prepared.SceneLights, sizeof(Prepared.SceneLights));
		SDL_PushGPUFragmentUniformData(
			Live.Command, 2, &State->LocalShadowReads, sizeof(State->LocalShadowReads)
		);
		SDL_PushGPUFragmentUniformData(
			Live.Command, 3, Prepared.VolumeVortices.data(), sizeof(Prepared.VolumeVortices)
		);
		const SDL_GPUViewport halfViewport{0, 0, float(medium.Width), float(medium.Height), 0, 1};
		const SDL_Rect halfScissor{0, 0, int(medium.Width), int(medium.Height)};
		SDL_SetGPUViewport(pass, &halfViewport);
		SDL_SetGPUScissor(pass, &halfScissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		return true;
	}

	SDL_GPUTexture *ViewRecording::RecordHazeBefore(SDL_GPUTexture *takes) {
		if (takes == nullptr || Prepared.Pbr == nullptr || (!Live.Activity.Fog && !Live.WeatherBefore))
			return nullptr;
		ENGINE_PROFILE_CAT("haze before glass", core::ProfileCategory::Render);
		const uint32_t width = (Prepared.SceneWidth + 1) / 2, height = (Prepared.SceneHeight + 1) / 2;
		auto &[nearest, weather, depths, medium] = Prepared.Pbr->HazeImages;
		constexpr SDL_GPUTextureFormat DEPTH = SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
		if (!UploadCloudDensity() || !State->EnsureNodeImage(nearest, width, height, DEPTH) ||
			!State->EnsureNodeImage(medium, width, height) ||
			!State->EnsureFullscreen(State->GlassNearPipeline, "glass-near.frag", 2, 0, std::array{DEPTH}))
			return nullptr;
		SDL_GPUColorTargetInfo target{};
		target.texture = nearest.Texture;
		target.load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = true;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
		if (pass == nullptr) return nullptr;
		State->Graphics.Bind(pass, State->GlassNearPipeline, PackTargetFormats(DEPTH));
		const std::array from{
			SDL_GPUTextureSamplerBinding{takes, Live.Sampler},
			SDL_GPUTextureSamplerBinding{Live.DepthTarget.texture, Live.Sampler},
		};
		SDL_BindGPUFragmentSamplers(pass, 0, from.data(), uint32_t(from.size()));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;

		PbrUniforms uniforms = Prepared.Uniforms;
		uniforms.VolumeCount.w = 1.0f;
		if (Live.WeatherBefore) {
			constexpr SDL_GPUTextureFormat LIGHT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			constexpr SDL_GPUTextureUsageFlags WRITTEN = SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			if (!State->EnsureNodeImage(weather, width, height, LIGHT, WRITTEN) ||
				!State->EnsureNodeImage(depths, width, height, LIGHT, WRITTEN))
				return nullptr;
			const glm::vec2 filled =
				Live.WeatherBefore(nearest.Texture, {width, height}, weather.Texture, depths.Texture);
			uniforms.VolumeCount.y = filled.x;
			uniforms.VolumeCount.z = filled.y;
		}
		return MarchFog(medium, nearest.Texture, uniforms, weather.Texture) ? medium.Texture : nullptr;
	}

	// Fog marches its media at half resolution into `PbrSlot::FogMedium`, then
	// lays that over the lit image at full size. At 1280 by 720 on an RTX 4090
	// this took the lamp field of Lighting from 6.3 to 2.7 ms of device time and TornadoSim
	// from 3.1 to 1.3 ms; the composite costs about 0.02 ms.
	bool ViewRecording::RecordNodeFog(const graph::RunContext &context) {
		if (context.Reads.empty() || context.Writes.size() != 1) return false;
		Live.Activity.Fog = FogDraws();
		if (!Live.Activity.Fog) return PublishIdentity(context, context.Reads[0], context.Writes[0]);
		const auto source = GraphTexture(context.Reads[0], context, false);
		const auto target = GraphTexture(context.Writes[0], context, true);
		if (!source.IsValid() || !target.IsValid() || source.Texture == target.Texture ||
			Prepared.Pbr == nullptr || !UploadCloudDensity() ||
			!State->Glow.Upload(State->Device, Live.Command, Input.Source->Glow, Result.UploadedBytes))
			return false;
		// The march covers the scene's pixels, which the uniforms' `Target`
		// names, not the possibly larger target.
		const uint32_t sceneWidth = std::min(Prepared.SceneWidth, target.Width);
		const uint32_t sceneHeight = std::min(Prepared.SceneHeight, target.Height);
		if (!State->EnsureNodeImage(Prepared.Pbr->FogMedium, (sceneWidth + 1) / 2, (sceneHeight + 1) / 2))
			return false;
		const auto &medium = Prepared.Pbr->FogMedium;
		ReadLocalShadows(context);
		EnterNamedPass(context.Name);

		if (!MarchFog(medium, Live.DepthTarget.texture, Prepared.Uniforms)) return false;

		const std::array compositeBindings{
			SDL_GPUTextureSamplerBinding{medium.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{source.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{Live.DepthTarget.texture, Live.Sampler},
		};
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.load_op = SDL_GPU_LOADOP_CLEAR;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		colour.cycle = true;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		if (pass == nullptr) return false;
		State->Graphics.Bind(pass, State->VolumeCompositePipeline, PackTargetFormats(target.Format));
		SDL_BindGPUFragmentSamplers(
			pass, 0, compositeBindings.data(), static_cast<uint32_t>(compositeBindings.size())
		);
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &Prepared.Uniforms, sizeof(Prepared.Uniforms));
		const SDL_GPUViewport viewport{0, 0, float(target.Width), float(target.Height), 0, 1};
		const SDL_Rect scissor{0, 0, int(target.Width), int(target.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordNodeShaderLenses(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (!node || context.Reads.size() != 2 || context.Writes.size() != 2) return false;
		const auto resolve = [&](bool write, core::Name port) {
			const auto &ports = write ? node->WritePorts : node->ReadPorts;
			const auto resources = write ? context.Writes : context.Reads;
			const auto found = std::find(ports.begin(), ports.end(), port);
			const auto index = static_cast<size_t>(found - ports.begin());
			if (found == ports.end() || index >= resources.size()) return Impl::NamedTexture{};
			return GraphTexture(resources[index], context, write);
		};
		const auto input = resolve(false, core::Name("colour"));
		const auto depth = resolve(false, core::Name("depth"));
		struct LensPass {
			const PreparedView::LensGroup *Group = nullptr;
			TargetPipeline Pipeline;
		};
		std::array<LensPass, PreparedView::MAX_LENS_SHADER_RUNS> passes{};
		if (Prepared.LensGroupCount > passes.size()) return false;
		size_t passCount = 0;

		for (size_t index = 0; index < Prepared.LensGroupCount; index++) {
			const PreparedView::LensGroup &group = Prepared.LensGroups[index];
			TargetPipeline pipeline;
			const auto &view = *Input.Source;
			if (view.LensPrograms != 0) {
				const auto programs = std::find_if(
					State->PortalLensPrograms.begin(),
					State->PortalLensPrograms.end(),
					[&](const auto &candidate) { return candidate.Token == view.LensPrograms; }
				);
				if (programs == State->PortalLensPrograms.end()) return false;
				const auto binding = std::find_if(
					programs->Bindings.begin(), programs->Bindings.end(), [&](const auto &candidate) {
						return candidate.Shader == group.Shader;
					}
				);
				if (binding == programs->Bindings.end()) return false;
				pipeline = binding->Pipeline;
			} else {
				const auto authored = State->LensPipelines.find(
					Impl::ShaderVariantKey(
						group.Shader, view.LensContentOwner.value_or(State->ShaderOwnerOf(view, {}))
					)
				);
				if (authored != State->LensPipelines.end()) pipeline = authored->second.Pipeline;
			}
			if (!pipeline || group.Count == 0) continue;
			passes[passCount++] = LensPass{&group, pipeline};
		}

		Live.Activity.ShaderLenses = passCount != 0;
		const auto sourceId = detail::IdentityPort(*node, false);
		const auto targetId = detail::IdentityPort(*node, true);
		if (passCount == 0) return PublishIdentity(context, sourceId, targetId);
		const auto output = resolve(true, core::Name("colour"));
		const auto scratch = resolve(true, core::Name("scratch"));
		if (!input.IsValid() || !depth.IsValid() || !output.IsValid() || !scratch.IsValid() ||
			!HoldsLight(input.Format) || !HoldsDistance(depth.Format) || !HoldsLight(output.Format) ||
			!HoldsLight(scratch.Format) || output.Width != scratch.Width || output.Height != scratch.Height ||
			input.Texture == output.Texture || input.Texture == scratch.Texture ||
			output.Texture == scratch.Texture)
			return false;
		SDL_GPUTexture *source = input.Texture;
		// Select the first target so the last effective pass always publishes
		// directly to output.
		Impl::NamedTexture target = passCount % 2 == 0 ? scratch : output;
		for (size_t index = 0; index < passCount; ++index) {
			const LensPass &pass = passes[index];
			const PreparedView::LensGroup &group = *pass.Group;
			LensPassUniforms uniforms = Prepared.LensPassData;
			std::copy_n(Prepared.LensEntries.begin() + group.First, group.Count, uniforms.Lenses);
			uniforms.TimeCount.y = static_cast<float>(group.Count);
			const std::array bindings{
				SDL_GPUTextureSamplerBinding{source, Live.Sampler},
				SDL_GPUTextureSamplerBinding{depth.Texture, Live.Sampler},
			};
			Fullscreen(
				context.Name,
				pass.Pipeline,
				target,
				bindings,
				nullptr,
				nullptr,
				SDL_FColor{},
				&uniforms,
				sizeof(uniforms)
			);
			source = target.Texture;
			target = target.Texture == scratch.Texture ? output : scratch;
		}

		auto history = context;
		if (passCount == 1) history.Writes = std::span<const graph::ResourceId>(&targetId, 1);
		StageHistoryWrites(history, Live.Command);
		return true;
	}

	bool ViewRecording::RecordNodeDof(const graph::RunContext &context) {
		if (context.Reads.size() != 2 || context.Writes.size() != 1) return false;
		Live.Activity.DepthOfField = GraphEnabled(core::Name("dof")) && State->DepthOfFieldIntensity > 0.0f &&
									 State->DepthOfFieldRadius > 0.0f;
		if (!Live.Activity.DepthOfField) return PublishIdentity(context, context.Reads[0], context.Writes[0]);
		if (Live.Sampler == nullptr && !State->EnsureSurfaceSampler()) return false;
		Live.Sampler = State->SurfaceSampler;
		const Impl::NamedTexture colour = GraphTexture(context.Reads[0], context, false);
		const Impl::NamedTexture depth = GraphTexture(context.Reads[1], context, false);
		const Impl::NamedTexture target = GraphTexture(context.Writes.front(), context, true);
		if (!colour.IsValid() || !depth.IsValid() || !target.IsValid() || !HoldsLight(colour.Format) ||
			!HoldsDistance(depth.Format) || !HoldsLight(target.Format) || colour.Width != target.Width ||
			colour.Height != target.Height || !DepthServes(depth, target))
			return false;
		if (!State->EnsureFullscreen(
				State->DepthOfFieldPipeline, "dof.frag", 2, 1, std::array{target.Format}
			))
			return false;
		const LightingEffectsUniforms uniforms{
			.DepthOfField =
				glm::vec4{
					State->DepthOfFieldIntensity,
					State->DepthOfFieldFocusDistance,
					State->DepthOfFieldFocusRange,
					State->DepthOfFieldRadius,
				},
			.Target = glm::vec4{
				0.0f,
				0.0f,
				1.0f / static_cast<float>(target.Width),
				1.0f / static_cast<float>(target.Height),
			},
		};
		const std::array bindings{
			SDL_GPUTextureSamplerBinding{colour.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{depth.Texture, Live.Sampler},
		};
		Fullscreen(
			context.Name,
			State->DepthOfFieldPipeline,
			target,
			bindings,
			nullptr,
			nullptr,
			SDL_FColor{},
			&uniforms,
			sizeof(uniforms)
		);
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordNodeGodRays(const graph::RunContext &context) {
		if (context.Reads.size() != 2 || context.Writes.size() != 1) return false;
		if (!Live.Activity.GodRays) return PublishIdentity(context, context.Reads[0], context.Writes[0]);
		if (Live.Sampler == nullptr && !State->EnsureSurfaceSampler()) return false;
		Live.Sampler = State->SurfaceSampler;
		const Impl::NamedTexture source = GraphTexture(context.Reads[0], context, false);
		const Impl::NamedTexture depth = GraphTexture(context.Reads[1], context, false);
		const Impl::NamedTexture target = GraphTexture(context.Writes.front(), context, true);
		if (!source.IsValid() || !depth.IsValid() || !target.IsValid() || !HoldsLight(source.Format) ||
			!HoldsDistance(depth.Format) || !HoldsLight(target.Format) || source.Width != target.Width ||
			source.Height != target.Height || !DepthServes(depth, target))
			return false;

		if (!State->EnsureFullscreen(
				State->GodRaysPipeline, "god-rays.frag", 2, 1, std::array{target.Format}
			))
			return false;
		const auto clip = Live.GodRayClip;
		const float reciprocalW = 1.0f / clip.w;
		const LightingEffectsUniforms uniforms{
			// Standard linear-depth clears to FarPlane. Keep that value with the
			// effect so the shader can distinguish sky from an opaque sample.
			.DepthOfField = glm::vec4{Prepared.DrawCamera.FarPlane},
			.GodRays =
				glm::vec4{
					State->GodRayIntensity,
					State->GodRayThreshold,
					State->GodRayRadius,
					Live.GodRayShare,
				},
			.Target = glm::vec4{
				clip.x * reciprocalW * 0.5f + 0.5f,
				0.5f - clip.y * reciprocalW * 0.5f,
				1.0f / static_cast<float>(target.Width),
				1.0f / static_cast<float>(target.Height),
			},
		};
		const std::array bindings{
			SDL_GPUTextureSamplerBinding{source.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{depth.Texture, Live.Sampler},
		};
		Fullscreen(
			context.Name,
			State->GodRaysPipeline,
			target,
			bindings,
			nullptr,
			nullptr,
			SDL_FColor{},
			&uniforms,
			sizeof(uniforms)
		);
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	const Renderer::Impl::PostProcessVariant *ViewRecording::GradeOfWorld() const {
		if (Prepared.Refuses(scene::RenderFeature::PostProcessing)) return nullptr;
		const auto found = State->PostProcessPipelines.find(
			State->ShaderOwnerOf(*Input.Source, Input.Source->ImageGraphWorldName).Id()
		);
		return found != State->PostProcessPipelines.end() ? &found->second : nullptr;
	}

	bool ViewRecording::RecordNodeTonemap(const graph::RunContext &context) {
		if (context.Reads.empty()) return false;
		const auto source = GraphTexture(context.Reads.front(), context, false);
		if (!source.IsValid()) return false;

		Impl::NamedTexture target;
		for (const graph::ResourceId resource : context.Writes) {
			target = GraphTexture(resource, context, true);
			if (target.IsValid()) {
				break;
			}
		}
		if (!target.IsValid()) return false;
		// Portal previews retain their plain tonemap; this grade belongs to the view.
		if (const auto *const grade = GradeOfWorld()) {
			const std::array bindings{SDL_GPUTextureSamplerBinding{source.Texture, Live.Sampler}};
			Fullscreen(
				context.Name,
				grade->Pipeline,
				target,
				bindings,
				nullptr,
				nullptr,
				Live.ColourTarget.clear_color,
				nullptr,
				0,
				nullptr,
				nullptr,
				nullptr,
				// The near plane of a scene, which a `ShaderScript` reads as 0.
				1.0f
			);
		} else {
			const Impl::NamedTexture bloom = context.Reads.size() > 1
												 ? GraphTexture(context.Reads[1], context, false)
												 : Impl::NamedTexture{};
			const bool useBloom =
				bloom.IsValid() && bloom.Width == source.Width && bloom.Height == source.Height;
			const BloomUniforms uniforms{
				.Settings =
					glm::vec4{
						useBloom ? BloomStrength() : 0.0f,
						State->BloomThreshold,
						State->BloomRadius,
						0.0f,
					},
				.Target = glm::vec4{
					static_cast<float>(target.Width),
					static_cast<float>(target.Height),
					1.0f / static_cast<float>(target.Width),
					1.0f / static_cast<float>(target.Height),
				},
			};
			const std::array bindings{
				SDL_GPUTextureSamplerBinding{source.Texture, Live.Sampler},
				SDL_GPUTextureSamplerBinding{useBloom ? bloom.Texture : source.Texture, Live.Sampler},
			};
			Fullscreen(
				context.Name,
				State->TonemapPipeline,
				target,
				bindings,
				nullptr,
				nullptr,
				Live.ColourTarget.clear_color,
				&uniforms,
				sizeof(uniforms)
			);
		}

		Live.SnapshotNodeOutput = target.Texture;

		// The forward tail consumes both completed attachments.
		Live.ColourTarget.load_op = SDL_GPU_LOADOP_LOAD;
		Live.DepthTarget.load_op = SDL_GPU_LOADOP_LOAD;
		// An offscreen slot exposes this attachment through `ResourceTexture`
		// after the graph finishes, including the profiler's stage thumbnails.
		// Discarding it here returned a valid texture handle holding undefined
		// pixels. A window render has no later depth consumer and may still skip
		// the final store.
		Live.DepthTarget.store_op = Prepared.Offscreen ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
		// Cycling selects fresh backing storage, which cannot contain the depth
		// this pass explicitly loads from the G-buffer pass.
		Live.DepthTarget.cycle = false;
		return true;
	}

	bool ViewRecording::RecordNodeAuthoredPasses(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (Prepared.Pbr == nullptr || node == nullptr || OverpaintIdle(*node)) return true;
		const scene::PassStage stage = StageOf(*node);
		const Impl::NamedTexture image = ReadPort(context, core::Name("colour"));
		const Impl::NamedTexture depth = ReadPort(context, core::Name("depth"));
		if (!image.IsValid() || !depth.IsValid()) return true;
		Impl::PbrSlot &pbr = *Prepared.Pbr;
		const size_t count =
			std::min(Prepared.CurrentLighting.PassCount, Prepared.CurrentLighting.Passes.size());
		// Named images belong to the frame: its first pass starts them over.
		if (!std::exchange(Live.PassImagesCleared, true))
			for (auto &[name, held] : pbr.PassImages)
				held.Scale = {0.0f, 0.0f};
		// The passes and the grade come with the lighting, which in Play is the shown client's.
		const core::Name owner = State->ShaderOwnerOf(*Input.Source, Input.Source->ImageGraphWorldName);
		const auto drawn = [&](core::Name shader) {
			if (!shader.IsValid()) return true;
			// A layer stack is named for the base it covers.
			const std::string stack = "layers/" + std::string(shader.Text()) + "/";
			for (uint32_t slot = Prepared.SceneCount;
				 slot < Prepared.SceneCount + Prepared.PlainOpaque && slot < State->SlotShader.size();
				 ++slot) {
				const core::Name held = State->SlotShader[slot];
				if (held == shader || (held.IsValid() && held.Text().starts_with(stack))) return true;
			}
			return false;
		};
		// What stays with the screen waits for the upscaler, if one is still to run on
		// this image: its history would drag such a thing along with the world behind.
		const TemporalView *const temporal = Prepared.Temporal;
		const bool upscaled = temporal != nullptr && Prepared.Pipeline->Upscale.Temporal &&
							  temporal->KeptPhase != temporal->Phase && image.Width == Prepared.SceneWidth &&
							  image.Height == Prepared.SceneHeight;
		std::vector<RecordingState::AuthoredPass> runs;
		const size_t waiting = Live.LatePasses.size();
		for (size_t index = 0; index < count; ++index) {
			const scene::ResolvedPass &pass = Prepared.CurrentLighting.Passes[index];
			if (pass.Stage != stage) continue;
			const auto found = State->PassPipelines.find(Impl::ShaderVariantKey(pass.Shader, owner));
			if (found != State->PassPipelines.end() && drawn(pass.Demand))
				(upscaled && pass.ScreenFixed ? Live.LatePasses : runs).push_back({&pass, &found->second});
		}
		// A plane the document leaves out reads as the fallback texture.
		const PassSurfaces surfaces{
			depth,
			ReadPort(context, core::Name("normal")),
			ReadPort(context, core::Name("albedo")),
			ReadPort(context, core::Name("emissive"))
		};
		if (Live.LatePasses.size() > waiting && !KeepPassSurfaces(context, surfaces)) return false;
		return runs.empty() || DrawAuthoredPasses(context, runs, image, surfaces, false);
	}

	bool ViewRecording::KeepPassSurfaces(const graph::RunContext &context, const PassSurfaces &surfaces) {
		LatePassImages &late = Prepared.Temporal->Late;
		for (const auto &[from, into] :
			 {std::pair(&surfaces.Depth, &late.Depth),
			  {&surfaces.Normal, &late.Normal},
			  {&surfaces.Albedo, &late.Albedo},
			  {&surfaces.Emissive, &late.Emissive}}) {
			if (!from->IsValid()) continue;
			if (!State->Temporal->Ensure(*into, from->Width, from->Height, from->Format, false, false) ||
				!CopyImage(context.Name, *from, {into->Texture, into->Width, into->Height, into->Format}))
				return false;
		}
		return true;
	}

	bool ViewRecording::DrawLatePasses(const graph::RunContext &context, const Impl::NamedTexture &image) {
		LatePassImages &late = Prepared.Temporal->Late;
		if (Live.LatePasses.empty()) {
			if (late.Colour.Texture != nullptr) State->Temporal->ReleaseLate(*Prepared.Temporal);
			return true;
		}
		const auto held = [](const TemporalImage &kept) {
			return Impl::NamedTexture{kept.Texture, kept.Width, kept.Height, kept.Format};
		};
		return DrawAuthoredPasses(
			context,
			Live.LatePasses,
			image,
			{held(late.Depth), held(late.Normal), held(late.Albedo), held(late.Emissive)},
			true
		);
	}

	bool ViewRecording::DrawAuthoredPasses(
		const graph::RunContext &context,
		std::span<const RecordingState::AuthoredPass> passes,
		const Impl::NamedTexture &image,
		const PassSurfaces &surfaces,
		bool late
	) {
		ENGINE_PROFILE_CAT("authored passes", core::ProfileCategory::Render);
		const auto plane = [&](const Impl::NamedTexture &surface) {
			return surface.IsValid() ? surface.Texture : State->FallbackTexture;
		};
		const uint32_t width = image.Width, height = image.Height;
		Impl::PbrSlot &pbr = *Prepared.Pbr;
		SDL_GPUSampler *const sampler = Live.Sampler;
		InvalidateBackgroundTexture(image.Texture, context.Kind);
		// Pass images are kept at the lit size; a stage over a larger scene
		// image is sampled into them.
		const uint32_t litWidth = Prepared.PbrDimensions.LitWidth,
					   litHeight = Prepared.PbrDimensions.LitHeight;
		const auto make = [&](SDL_GPUTexture *&texture) {
			if (texture != nullptr) return true;
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER |
						 SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			info.width = litWidth;
			info.height = litHeight;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			texture = gpu::TakeTarget(State->Device, &info);
			return texture != nullptr;
		};
		for (SDL_GPUTexture **texture : {&pbr.PassColour, &pbr.PassScratch[0], &pbr.PassScratch[1]})
			if (!make(*texture)) return true;
		// What `Colour` reads. Over the upscaled picture it is as large as that one.
		Impl::NamedTexture before{
			pbr.PassColour, litWidth, litHeight, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
		};
		if (late) {
			TemporalImage &kept = Prepared.Temporal->Late.Colour;
			if (!State->Temporal->Ensure(kept, width, height, before.Format, true, false)) return false;
			before = {kept.Texture, width, height, kept.Format};
		}
		struct PassUniforms {
			glm::vec4 Target;
			glm::vec4 Scale;
			glm::vec4 View;
			glm::vec4 Parameters[4];
			glm::vec4 ParameterState;
			glm::vec4 ImageScale[2];
			glm::vec4 Output;
			PassRays Rays;
		} values{};
		values.Target = {float(width), float(height), 1.0f / float(width), 1.0f / float(height)};
		values.Scale = {1.0f, 1.0f, Prepared.Uniforms.Target.z, Prepared.Uniforms.Target.w};
		values.View = {
			static_cast<float>(std::fmod(State->AnimationSeconds, 1000.0)),
			float(height) * 0.5f * Prepared.Matrices.Projection[1][1],
			Prepared.Uniforms.Planes.y,
			0.0f
		};
		// The matrix the scene under the passes was drawn with, in this frame and this view.
		const core::Vector3 &eye = Input.CameraFrame.Position;
		values.Rays = PassRaysOf(Prepared.Matrices.ViewProjection, glm::vec3(eye.X, eye.Y, eye.Z));
		bool colourCurrent = false;
		size_t previous = 0;
		bool havePrevious = false;
		for (const RecordingState::AuthoredPass &run : passes) {
			if (!colourCurrent) {
				EnterNamedPass(context.Name);
				SDL_GPUBlitInfo copy{};
				copy.source.texture = image.Texture;
				copy.source.w = width;
				copy.source.h = height;
				copy.destination.texture = before.Texture;
				copy.destination.w = before.Width;
				copy.destination.h = before.Height;
				copy.load_op = SDL_GPU_LOADOP_DONT_CARE;
				copy.filter = width == before.Width && height == before.Height ? SDL_GPU_FILTER_NEAREST
																			   : SDL_GPU_FILTER_LINEAR;
				SDL_BlitGPUTexture(Live.Command, &copy);
				colourCurrent = true;
			}
			const scene::ResolvedPass &pass = *run.Pass;
			// A compute pass writes its own image; it never draws over the scene.
			const bool compute = run.Variant->Compute != nullptr;
			const bool composite = pass.Composite && !compute;
			const float scale = composite ? 1.0f : std::clamp(pass.Scale, 0.125f, 1.0f);
			const uint32_t outWidth = composite ? width : litWidth;
			const uint32_t outHeight = composite ? height : litHeight;
			const uint32_t drawWidth = std::max(1u, uint32_t(std::ceil(float(outWidth) * scale)));
			const uint32_t drawHeight = std::max(1u, uint32_t(std::ceil(float(outHeight) * scale)));
			std::copy(
				pass.Parameters.begin(), pass.Parameters.end(), reinterpret_cast<float *>(values.Parameters)
			);
			values.ParameterState.x = static_cast<float>(pass.ParameterMask);
			std::array<SDL_GPUTexture *, scene::MAX_PASS_IMAGES> images{};
			for (size_t index = 0; index < images.size(); ++index) {
				images[index] = State->FallbackTexture;
				glm::vec2 drawnPart{0.0f};
				if (index < run.Variant->Images.size()) {
					const auto held = pbr.PassImages.find(run.Variant->Images[index].Id());
					if (held != pbr.PassImages.end() && held->second.Texture != nullptr &&
						held->second.Scale.x > 0.0f) {
						images[index] = held->second.Texture;
						drawnPart = held->second.Scale;
					}
				}
				float *const into = reinterpret_cast<float *>(values.ImageScale) + index * 2;
				into[0] = drawnPart.x;
				into[1] = drawnPart.y;
			}
			// An output image is drawn into; it cannot be read in the same pass.
			Impl::PbrSlot::PassImage *output = nullptr;
			if (!composite && pass.Output.IsValid()) {
				output = &pbr.PassImages[pass.Output.Id()];
				if (!make(output->Texture)) return true;
				for (size_t index = 0; index < images.size(); ++index)
					if (images[index] == output->Texture) images[index] = State->FallbackTexture;
			}
			const size_t next = havePrevious ? 1 - previous : 0;
			SDL_GPUTexture *const target = composite		   ? image.Texture
										   : output != nullptr ? output->Texture
															   : pbr.PassScratch[next];
			const SDL_GPUTextureSamplerBinding bindings[]{
				{before.Texture, sampler},
				{havePrevious ? pbr.PassScratch[previous] : State->FallbackTexture, sampler},
				{surfaces.Depth.Texture, sampler},
				{plane(surfaces.Normal), sampler},
				{plane(surfaces.Albedo), sampler},
				{plane(surfaces.Emissive), sampler},
				{images[0], sampler},
				{images[1], sampler},
				{images[2], sampler},
				{images[3], sampler},
			};
			values.Output = {float(drawWidth), float(drawHeight), 0.0f, 0.0f};
			EnterNamedPass(context.Name);
			SDL_GPUColorTargetInfo colour{};
			colour.texture = target;
			colour.load_op = composite ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
			colour.store_op = SDL_GPU_STOREOP_STORE;
			SDL_GPURenderPass *draw = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
			if (draw == nullptr) return false;
			if (compute) {
				// The clear above starts the image empty; the dispatch writes what it stores.
				SDL_EndGPURenderPass(draw);
				const SDL_GPUStorageTextureReadWriteBinding written{
					.texture = target,
					.mip_level = 0,
					.layer = 0,
					.cycle = false,
					.padding1 = 0,
					.padding2 = 0,
					.padding3 = 0
				};
				SDL_GPUComputePass *dispatch = SDL_BeginGPUComputePass(Live.Command, &written, 1, nullptr, 0);
				if (dispatch == nullptr) return false;
				SDL_BindGPUComputePipeline(dispatch, run.Variant->Compute);
				SDL_BindGPUComputeSamplers(dispatch, 0, bindings, std::size(bindings));
				SDL_PushGPUComputeUniformData(Live.Command, 0, &values, sizeof(values));
				SDL_DispatchGPUCompute(dispatch, (drawWidth + 7) / 8, (drawHeight + 7) / 8, 1);
				SDL_EndGPUComputePass(dispatch);
			} else {
				const TargetPipeline &pipeline = composite ? run.Variant->Composite : run.Variant->Scratch;
				State->Graphics.Bind(
					draw, pipeline, composite ? PackTargetFormats(image.Format) : pipeline.Formats
				);
				SDL_BindGPUFragmentSamplers(draw, 0, bindings, std::size(bindings));
				SDL_PushGPUFragmentUniformData(Live.Command, 0, &values, sizeof(values));
				const SDL_GPUViewport viewport{0.0f, 0.0f, float(drawWidth), float(drawHeight), 0.0f, 1.0f};
				const SDL_Rect scissor{0, 0, int(drawWidth), int(drawHeight)};
				SDL_SetGPUViewport(draw, &viewport);
				SDL_SetGPUScissor(draw, &scissor);
				SDL_DrawGPUPrimitives(draw, 3, 1, 0, 0);
				SDL_EndGPURenderPass(draw);
			}
			Count(RenderCounter::AuthoredPasses, 1);
			const glm::vec2 drawnPart{
				float(drawWidth) / float(litWidth), float(drawHeight) / float(litHeight)
			};
			if (composite) {
				colourCurrent = false;
			} else if (output != nullptr) {
				output->Scale = drawnPart;
			} else {
				previous = next;
				havePrevious = true;
				values.Scale.x = drawnPart.x;
				values.Scale.y = drawnPart.y;
			}
		}
		return true;
	}
}
