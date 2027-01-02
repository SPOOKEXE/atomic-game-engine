#include "weather/WeatherCapture.hpp"

#include "EnvironmentModes.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"
#include "weather/WeatherFallback.hpp"

#include <engine/weather/Clock.hpp>

#include <algorithm>
#include <array>
#include <bit>

namespace engine::render {
	void ReleaseWeatherCapture(SDL_GPUDevice *device, WeatherCaptureScratch &scratch) {
		for (auto *texture :
			 {scratch.Clouds, scratch.Depth, scratch.Resolved, scratch.Composite, scratch.HardwareDepth})
			if (texture) gpu::ReleaseTexture(device, texture);
		if (scratch.Bindings) gpu::ReleaseBuffer(device, scratch.Bindings);
		scratch = {};
	}

	namespace {
		bool EnsureScratch(
			SDL_GPUDevice *device,
			WeatherCaptureScratch &scratch,
			uint32_t width,
			uint32_t height,
			bool compute,
			SDL_GPUTextureFormat depthFormat,
			bool cropped
		) {
			if (scratch.Width == width && scratch.Height == height && scratch.Composite &&
				(!compute || (scratch.Clouds && scratch.Depth && scratch.Resolved && scratch.Bindings)) &&
				(!cropped || scratch.HardwareDepth))
				return true;
			WeatherCaptureScratch made;
			SDL_GPUTextureCreateInfo image{};
			image.type = SDL_GPU_TEXTURETYPE_2D;
			image.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			image.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			if (compute) image.usage |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			image.width = (width + 1) / 2;
			image.height = (height + 1) / 2;
			image.layer_count_or_depth = image.num_levels = 1;
			image.sample_count = SDL_GPU_SAMPLECOUNT_1;
			const auto makeImage = [&] {
				auto *texture = gpu::CreateTexture(device, &image);
				if (texture) Count(RenderCounter::WeatherCaptureScratchImageCreations, 1);
				return texture;
			};
			if (compute) {
				made.Clouds = makeImage();
				made.Depth = makeImage();
				made.Resolved = makeImage();
			}
			image.width = width;
			image.height = height;
			made.Composite = makeImage();
			if (cropped) {
				image.format = depthFormat;
				image.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
				made.HardwareDepth = makeImage();
			}
			SDL_GPUBufferCreateInfo buffer{};
			buffer.size = 32;
			buffer.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
			if (compute) made.Bindings = gpu::CreateBuffer(device, &buffer);
			if (!made.Composite || (cropped && !made.HardwareDepth) ||
				(compute && (!made.Clouds || !made.Depth || !made.Resolved || !made.Bindings))) {
				ReleaseWeatherCapture(device, made);
				return false;
			}
			made.Width = width;
			made.Height = height;
			ReleaseWeatherCapture(device, scratch);
			scratch = made;
			return true;
		}
	}

	bool ViewRecording::CaptureWeatherVisible(const scene::WorldLighting &lighting) {
		const auto &environment = lighting.EnvironmentState;
		if (EnvironmentModesOf(environment).PlanetClouds) return true;
		return VisibleWeatherMedium(environment) && scene::ValidWeatherCompute(environment.Weather) &&
			   !(environment.Weather.Mode == scene::WeatherMode::Procedural &&
				 environment.Weather.Coverage == 0);
	}

	bool ViewRecording::CaptureSkyFallback(const scene::WorldLighting &lighting) const {
		const graph::Node *capture = GraphNode(core::Name("surface-capture"));
		if (capture == nullptr ||
			std::find(capture->ReadPorts.begin(), capture->ReadPorts.end(), core::Name("environment")) !=
				capture->ReadPorts.end())
			return false;
		const auto modes = EnvironmentModesOf(lighting.EnvironmentState);
		return modes.Skybox != 0 || modes.Atmosphere != 0;
	}

	bool ViewRecording::RecordCaptureWeather(
		const graph::RunContext &context,
		SDL_GPUTexture *colour,
		SDL_GPUTexture *depth,
		const glm::mat4 &viewProjection,
		const core::CFrame &camera,
		uint32_t width,
		uint32_t height,
		const scene::WorldLighting &lighting,
		uint32_t backingWidth,
		uint32_t backingHeight
	) {
		const auto &environment = lighting.EnvironmentState;
		const bool planet = State->Caps.HasCompute && State->WeatherTemporalCompute &&
							State->WeatherReconstructCompute &&
							CloudedPlanet(environment, camera.Position) != nullptr;
		const bool weather = !EnvironmentModesOf(environment).PlanetClouds && CaptureWeatherVisible(lighting);
		const bool sky = CaptureSkyFallback(lighting);
		if (!weather && !sky && !planet) return true;
		if (!colour || !depth || !width || !height) return false;
		const bool cropped =
			(backingWidth && backingWidth != width) || (backingHeight && backingHeight != height);
		auto &scratch = Prepared.Bank->WeatherCapture;
		const auto found = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		const bool resident = found != nullptr && WeatherProductsReady(found, Live.Command) &&
							  &lighting == &Prepared.CurrentLighting;
		std::optional<WeatherGpuInputs> canonical;
		const WeatherGpuInputs *inputs = resident ? found->InputsFor(Live.Command) : nullptr;
		if (!inputs && environment.Weather.Mode == scene::WeatherMode::Procedural) {
			const auto compiled = weather::Compile(environment.Weather);
			const auto grid = WeatherGridOf(environment.Weather);
			const auto time = environment.HasWeatherClock ? weather::WeatherTimeOf(environment.Clock)
							  : compiled
								  ? weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 0)
								  : std::nullopt;
			if (compiled && grid && time) {
				canonical = WeatherGpuInputs{
					WeatherUniformsOf(compiled->Definition, *time, *grid), *compiled, *time, false
				};
				canonical->Uniforms.Origin.w = 0;
				canonical->Uniforms.Bricks = {};
				canonical->Uniforms.Phase.w = 0;
				inputs = &*canonical;
			}
		}
		const bool compute = weather && State->Caps.HasCompute && State->WeatherRaysCompute &&
							 State->WeatherTemporalCompute && State->WeatherReconstructCompute && inputs;
		if (!EnsureScratch(
				State->Device, scratch, width, height, compute || planet, State->DepthFormat, cropped
			))
			return false;
		if (cropped) {
			// Legacy portal targets may be larger than their rendered viewport. The
			// ray shader must see this capture's active depth rectangle, not the padding.
			auto *copy = SDL_BeginGPUCopyPass(Live.Command);
			if (!copy) return false;
			const SDL_GPUTextureLocation from{depth, 0, 0, 0, 0, 0};
			const SDL_GPUTextureLocation to{scratch.HardwareDepth, 0, 0, 0, 0, 0};
			SDL_CopyGPUTextureToTexture(copy, &from, &to, width, height, 1, true);
			SDL_EndGPUCopyPass(copy);
			depth = scratch.HardwareDepth;
		}
		const auto present = [&] {
			if (Prepared.Bank->Format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT) {
				auto *copy = SDL_BeginGPUCopyPass(Live.Command);
				if (!copy) return false;
				const SDL_GPUTextureLocation source{scratch.Composite, 0, 0, 0, 0, 0};
				const SDL_GPUTextureLocation destination{colour, 0, 0, 0, 0, 0};
				SDL_CopyGPUTextureToTexture(copy, &source, &destination, width, height, 1, false);
				SDL_EndGPUCopyPass(copy);
			} else {
				// A copy needs equal formats, so a capture of another width is drawn.
				SDL_GPUBlitInfo blit{};
				blit.source = {scratch.Composite, 0, 0, 0, 0, width, height};
				blit.destination = {colour, 0, 0, 0, 0, width, height};
				blit.load_op = SDL_GPU_LOADOP_LOAD;
				blit.filter = SDL_GPU_FILTER_NEAREST;
				SDL_BlitGPUTexture(Live.Command, &blit);
			}
			return true;
		};
		if (planet && !sky) {
			// No picture of the weather yet is a clear sky.
			if (RecordPlanetCaptureClouds(
					lighting, camera.Position, viewProjection, colour, depth, width, height
				) &&
				!present())
				return false;
			Count(RenderCounter::WeatherCaptureViews, 1);
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		if (sky || !compute) {
			const glm::vec4 eye{camera.Position.X, camera.Position.Y, camera.Position.Z, 0};
			SkyUniforms capture = SkyUniformsOf(
				Prepared.Uniforms,
				PassUnclip::OfScene(viewProjection, glm::vec3(eye)),
				scene::StarsEffect{.Enabled = false},
				scene::AuroraEffect{.Enabled = false},
				0
			);
			capture.Eye = eye;
			capture.Target = {
				float(width),
				float(height),
				backingWidth ? float(width) / float(backingWidth) : 1,
				backingHeight ? float(height) / float(backingHeight) : 1
			};
			const auto forward = camera.LookVector();
			capture.CameraDepth = {forward.X, forward.Y, forward.Z, -forward.Dot(camera.Position)};
			if (!RecordWeatherFallback(
					context,
					{colour, width, height, Prepared.Bank->Format},
					{depth, width, height, State->DepthFormat},
					{scratch.Composite, width, height, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT},
					{},
					sky,
					weather && !compute,
					false,
					&capture,
					&lighting
				))
				return false;
			if ((compute || planet) && !present()) return false;
			if (planet && !RecordPlanetCaptureClouds(
							  lighting, camera.Position, viewProjection, colour, depth, width, height
						  ))
				return true;
		}
		if (compute) {
			auto *cells = resident ? found->Cells : scratch.Bindings;
			auto *summaries = resident ? found->Summaries : scratch.Bindings;
			auto *pages = resident ? found->Pages : scratch.Bindings;
			auto *previous = resident ? found->PreviousPages : scratch.Bindings;
			if (!resident) {
				// Zero page count selects canonical reconstruction. Initialize every bound
				// placeholder anyway so speculative device reads never see unwritten bytes.
				const std::array<glm::ivec4, 2> empty{};
				if (!RecordWeatherPages(State->Device, Live.Command, scratch.Bindings, empty)) return false;
				Count(RenderCounter::WeatherCaptureCanonicalFallbacks, 1);
			}
			const auto &controls = environment.Weather;
			const auto &appearance = environment.CloudLayer;
			const auto light = WeatherLightingOf(LightingHere(lighting, State->Place));
			WeatherRayUniforms rays;
			// z selects the preset's presentation profile in weather-clouds.comp.
			const glm::uvec2 marched = WeatherRayExtent((width + 1) / 2, (height + 1) / 2);
			rays.ImageExtent = {
				width,
				height,
				static_cast<uint32_t>(environment.CloudVolume.Shader),
				marched.x | (marched.y << 16)
			};
			rays.Eye = {camera.Position.X, camera.Position.Y, camera.Position.Z, 0};
			rays.ClipToEye = PassUnclip::OfScene(viewProjection, glm::vec3(rays.Eye));
			const glm::vec4 span = WeatherHorizontalSpan(controls, glm::vec3(rays.Eye));
			rays.Minimum = {span.x, controls.BaseHeightMetres, span.y, controls.CellSizeMetres};
			rays.Maximum = {span.z, controls.BaseHeightMetres + controls.ThicknessMetres, span.w, 0};
			rays.Maximum.w = glm::length(glm::vec3(rays.Maximum - rays.Minimum)) +
							 glm::length(glm::vec3(rays.Eye - rays.Minimum));
			rays.ColourExtinction = {
				appearance.Colour.R,
				appearance.Colour.G,
				appearance.Colour.B,
				weather::ExtinctionPerMetre(controls.CondensateScale) * appearance.Density *
					std::clamp(appearance.Cover, 0.0f, 1.0f)
			};
			rays.Sun = light.Direction;
			rays.SunColour = light.Direct;
			rays.Ambient = light.Ambient;
			rays.Quality = {
				std::clamp(environment.CloudVolume.Steps, 2u, 64u) * 4u,
				std::bit_cast<uint32_t>(controls.LodError),
				resident ? found->PreviousPageCount : 0,
				std::bit_cast<uint32_t>(resident ? found->TransitionAlpha : 1.0f)
			};
			rays.Field = inputs->Uniforms;
			ApplyWeatherLook(rays, WeatherLookOf(environment, controls));
			// The same cached sun transmittance the main view lights clouds with.
			SDL_GPUTexture *sunShadow = nullptr;
			if (resident && controls.ShadowsEnabled && found->Shadows.Texture != nullptr)
				if (const auto *sunLighting = found->Shadows.LightingFor(Live.Command)) {
					rays.SunShadow = *sunLighting;
					sunShadow = found->Shadows.Texture;
				}
			// Captures bake and march exactly as the main view does, so a cloud
			// seen through a portal matches the same cloud seen directly. Each
			// march bakes just before it runs, so views can share one texture.
			WeatherBake &bake = resident ? found->Bake : State->WeatherFallbackBake;
			PlanWeatherBake(rays);
			if (!EnsureWeatherBake(State->Device, bake, rays)) return false;
			// The canonical fallback's scratch bindings name no field contents.
			Result.ComputeDispatches += static_cast<uint32_t>(PrepareWeatherBake(
				Live.Command,
				State->WeatherBakeCompute,
				State->WeatherDetailCompute,
				cells,
				summaries,
				pages,
				previous,
				bake,
				State->WeatherSampler,
				rays,
				resident ? found->Clock.Buffer : nullptr,
				resident ? WeatherBakeFieldSignature(
							   *found,
							   *inputs,
							   environment.HasWeatherClock ? environment.Clock.Tick : inputs->Time.PhaseTick,
							   Live.Command
						   )
						 : 0
			));
			if (!RecordWeatherRays(
					Live.Command,
					State->WeatherRaysCompute,
					cells,
					summaries,
					pages,
					previous,
					depth,
					scratch.Clouds,
					scratch.Depth,
					State->WeatherSampler,
					marched.x,
					marched.y,
					rays,
					resident ? found->Clock.Buffer : nullptr,
					sunShadow,
					bake.Texture,
					bake.Detail,
					{&Prepared.SceneLights, &State->LocalShadowReads, State->LocalShadowAtlasBinding()}
				))
				return false;
			WeatherReconstructionUniforms reconstruction;
			reconstruction.ClipToEye = rays.ClipToEye;
			reconstruction.Eye = rays.Eye;
			reconstruction.Limits.x = 0;
			reconstruction.Extents = {width, height, marched.x, marched.y};
			reconstruction.CloudDisplacement.w = static_cast<float>(environment.CloudEffect);
			WeatherTemporalHistory noHistory;
			if (!RecordWeatherReconstruction(
					Live.Command,
					State->WeatherTemporalCompute,
					State->WeatherReconstructFor(environment.CloudShader),
					colour,
					depth,
					scratch.Clouds,
					scratch.Depth,
					scratch.Resolved,
					scratch.Composite,
					noHistory,
					State->WeatherSampler,
					reconstruction,
					false
				))
				return false;
			Result.ComputeDispatches += 3;
		}
		if (!present()) return false;
		Count(RenderCounter::WeatherCaptureViews, 1);
		StageHistoryWrites(context, Live.Command);
		return true;
	}
}
