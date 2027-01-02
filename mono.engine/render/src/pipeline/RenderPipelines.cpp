// Building a device pipeline, and installing an authored graph.
//
// **The two halves belong together because a graph is only accepted once every
// node in it has a backend.** `CompileRenderPipeline` refuses a document whose
// resources do not resolve or whose shaders do not build, and it refuses it at
// `SetPipeline` rather than in a frame - so the failure names the node and the
// reason instead of appearing as a black screen. `tests/Passes.cpp` is the
// suite that holds that line.

#include "DisplayColour.hpp"
#include "RenderSettings.hpp"
#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "SceneDepth.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "pipeline/RenderCounters.hpp"
#include "pipeline/StartupPipelines.hpp"
#include "resources/BuiltInShaders.hpp"
#include "resources/DeviceShaders.hpp"
#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ShaderAdmission.hpp"
#include "resources/ShaderBinary.hpp"
#include "resources/StartupCompilation.hpp"
#include "upscale/TemporalViews.hpp"
#include "water/WaterGpu.hpp"

#include <engine/core/Assert.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/capture/DataFactoryHookBind.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/scene/environment/Sunlight.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace engine::render {

	namespace {
		using Vertex = assets::MeshVertex;
	}

	SDL_GPUShader *Renderer::Impl::LoadShader(
		std::string_view name,
		SDL_GPUShaderStage stage,
		uint32_t samplers,
		uint32_t uniformBuffers,
		uint32_t storageBuffers
	) const {
		if (Compilation) Compilation->Operation(name);
		const std::vector<uint8_t> code = BuiltInShaderCode(name);
		if (code.empty()) return nullptr;

		SDL_GPUShaderCreateInfo info{};
		info.code = code.data();
		info.code_size = code.size();
		info.entrypoint = Binary.EntryPoint;
		info.format = Binary.Format;
		info.stage = stage;
		info.num_samplers = samplers;
		info.num_uniform_buffers = uniformBuffers;
		info.num_storage_buffers = storageBuffers;

		SDL_GPUShader *shader = CreateDeviceShader(Device, info);
		if (!shader) {
			ENGINE_ERROR("SDL_CreateGPUShader failed for {}: {}", name, SDL_GetError());
		}
		if (shader && StartupShaders) {
			try {
				StartupShaders->push_back(shader);
			} catch (...) {
				// Tracking failure must not orphan the native shader.
				SDL_ReleaseGPUShader(Device, shader);
				throw;
			}
		}
		return shader;
	}

	SDL_GPUComputePipeline *Renderer::Impl::LoadComputePipeline(
		std::string_view name,
		uint32_t samplers,
		uint32_t readStorageBuffers,
		uint32_t writeStorageTextures,
		uint32_t writeStorageBuffers,
		uint32_t threadsX,
		uint32_t threadsY,
		uint32_t uniformBuffers
	) const {
		return LoadComputePipeline(
			{name,
			 samplers,
			 readStorageBuffers,
			 writeStorageTextures,
			 writeStorageBuffers,
			 threadsX,
			 threadsY,
			 uniformBuffers}
		);
	}

	SDL_GPUComputePipeline *Renderer::Impl::LoadComputePipeline(const ComputeShape &shape) const {
		if (Ahead != nullptr)
			if (SDL_GPUComputePipeline *const made = Ahead->Take(shape); made != nullptr) return made;
		return MakeComputePipeline(shape);
	}

	void Renderer::Impl::ReadyAhead() {
		if (std::exchange(AheadTried, true) || !Caps.HasCompute || parallel::Jobs::WorkerCount() == 0) return;
		Ahead = std::make_unique<AheadPipelines>(
			Device, AheadPipelines::Slowest(), [this](const ComputeShape &shape) {
				return MakeComputePipeline(shape);
			}
		);
		AheadHeldAt = core::Clock::Seconds();
	}

	bool Renderer::Impl::MakesBehind() const {
		return Ahead != nullptr;
	}

	void Renderer::Impl::HoldAhead() {
		AheadGoes = false;
		AheadHeldAt = core::Clock::Seconds();
		if (Ahead != nullptr) Ahead->Hold();
	}

	void Renderer::Impl::LookAhead() {
		// Seconds without a wait after which no more of a new world's shaders are expected.
		constexpr double CALM = 0.5;
		if (Ahead != nullptr && !AheadGoes && core::Clock::Seconds() - AheadHeldAt >= CALM) StartAhead();
	}

	void Renderer::Impl::StartAhead() {
		AheadGoes = true;
		Ahead->Resume();
		if (std::exchange(WaterTried, true) || (Water != nullptr && Water->PipelinesTried)) return;
		WaterAhead = std::make_shared<WaterBuild>(*this);
		ShaderBuild::RunBehind(Ahead->Tasks(), {WaterAhead, &WaterAhead->Build});
	}

	void Renderer::Impl::EndAhead() {
		Ahead.reset();
		WaterAhead.reset();
		AheadTried = WaterTried = AheadGoes = false;
	}

	SDL_GPUComputePipeline *Renderer::Impl::MakeComputePipeline(const ComputeShape &shape) const {
		// `RecordRayLighting` leaves the rasteriser's own light where a program that traces is missing. Only
		// there: the programs around these have nothing to stand in for them.
		if (std::string_view(shape.Name).starts_with("ray-lighting-") &&
			!core::Config::Read(settings::TRACED_LIGHT).Boolean)
			return nullptr;
		const std::vector<uint8_t> code = BuiltInShaderCode(shape.Name);
		if (code.empty()) return nullptr;

		SDL_GPUComputePipelineCreateInfo info{};
		info.code = code.data();
		info.code_size = code.size();
		info.entrypoint = Binary.EntryPoint;
		info.format = Binary.Format;
		info.num_samplers = shape.Samplers;
		info.num_readonly_storage_buffers = shape.ReadBuffers;
		info.num_readwrite_storage_textures = shape.WriteImages;
		info.num_readwrite_storage_buffers = shape.WriteBuffers;
		info.num_uniform_buffers = shape.Uniforms;
		info.threadcount_x = shape.ThreadsX;
		info.threadcount_y = shape.ThreadsY;
		info.threadcount_z = 1;

		SDL_GPUComputePipeline *pipeline = CreateDeviceCompute(Device, info);
		if (!pipeline) {
			// The page's driver says so of a program that needs more storage than the device allows.
			if (const std::string_view why = SDL_GetError(); why.starts_with("not supported here"))
				ENGINE_INFO("{} is {}", shape.Name, why);
			else
				ENGINE_ERROR("SDL_CreateGPUComputePipeline failed for {}: {}", shape.Name, why);
		}
		return pipeline;
	}

	bool Renderer::Impl::DeferPipeline(
		TargetPipeline &slot,
		const SDL_GPUGraphicsPipelineCreateInfo &info,
		std::string_view name,
		bool twoSided,
		bool optional
	) {
		if (!info.vertex_shader || !info.fragment_shader ||
			(info.vertex_input_state.num_vertex_buffers &&
			 !info.vertex_input_state.vertex_buffer_descriptions) ||
			(info.vertex_input_state.num_vertex_attributes && !info.vertex_input_state.vertex_attributes) ||
			(info.target_info.num_color_targets && !info.target_info.color_target_descriptions))
			return false;
		DeferredPipeline pending;
		pending.Slot = &slot;
		pending.Info = info;
		pending.Name = name;
		pending.TwoSided = twoSided;
		pending.Optional = optional;
		if (info.vertex_input_state.num_vertex_buffers)
			pending.Buffers.assign(
				info.vertex_input_state.vertex_buffer_descriptions,
				info.vertex_input_state.vertex_buffer_descriptions +
					info.vertex_input_state.num_vertex_buffers
			);
		if (info.vertex_input_state.num_vertex_attributes)
			pending.Attributes.assign(
				info.vertex_input_state.vertex_attributes,
				info.vertex_input_state.vertex_attributes + info.vertex_input_state.num_vertex_attributes
			);
		if (info.target_info.num_color_targets)
			pending.Targets.assign(
				info.target_info.color_target_descriptions,
				info.target_info.color_target_descriptions + info.target_info.num_color_targets
			);
		pending.Info.vertex_input_state.vertex_buffer_descriptions = nullptr;
		pending.Info.vertex_input_state.vertex_attributes = nullptr;
		pending.Info.target_info.color_target_descriptions = nullptr;
		DeferredPipelines.push_back(std::move(pending));
		return true;
	}

	bool Renderer::Impl::DeferredPipelineReady(const TargetPipeline &slot) const {
		if (slot) return true;
		return std::any_of(DeferredPipelines.begin(), DeferredPipelines.end(), [&](const auto &pending) {
			return !pending.TwoSided && pending.Slot == &slot;
		});
	}

	TargetPipeline Renderer::Impl::CreateDeferredPipeline(DeferredPipeline &pending, TargetFormats formats) {
		if (pending.Attempted) return pending.Pipeline;
		pending.Attempted = true;
		ENGINE_PROFILE_CAT("renderer.create deferred pipeline", core::ProfileCategory::Render);
		ENGINE_DELTA("render.pipelines.create");
		pending.Info.vertex_input_state.vertex_buffer_descriptions = pending.Buffers.data();
		pending.Info.vertex_input_state.vertex_attributes = pending.Attributes.data();
		pending.Info.target_info.color_target_descriptions = pending.Targets.data();
		if (test_support::DeferredPipelineFailure.Armed()) {
			SDL_SetError("deferred pipeline refused by a test hook");
		} else {
			pending.Pipeline = Graphics.Create(pending.Info, formats);
		}
		if (pending.Pipeline) {
			Count(RenderCounter::PipelineDeferredCreates, 1);
		} else {
			Count(RenderCounter::PipelineDeferredFailures, 1);
			if (pending.Optional)
				ENGINE_WARN("{} pipeline unavailable: {}", pending.Name, SDL_GetError());
			else
				ENGINE_ERROR("{} pipeline unavailable: {}", pending.Name, SDL_GetError());
		}
		return pending.Pipeline;
	}

	TargetPipeline Renderer::Impl::EnsureDeferredPipeline(TargetPipeline &slot, TargetFormats formats) {
		if (slot) return slot;
		for (auto &pending : DeferredPipelines)
			if (!pending.TwoSided && pending.Slot == &slot)
				return slot = CreateDeferredPipeline(pending, formats);
		return {};
	}

	TargetPipeline Renderer::Impl::TwoSidedFor(const TargetPipeline &culled, TargetFormats formats) {
		for (auto &pending : DeferredPipelines)
			if (pending.TwoSided && *pending.Slot == culled) return CreateDeferredPipeline(pending, formats);
		return {};
	}

	bool Renderer::Impl::CreatePipelines(SDL_GPUTextureFormat swapchainFormat) {
		ENGINE_PROFILE_CAT("Renderer startup pipelines", core::ProfileCategory::Render);
		std::vector<SDL_GPUShader *> temporaryShaders;
		temporaryShaders.reserve(64);
		StartupShaders = &temporaryShaders;
		struct ShaderCleanup {
			Impl &State;
			std::vector<SDL_GPUShader *> &Shaders;
			~ShaderCleanup() {
				State.StartupShaders = nullptr;
				for (auto *shader : Shaders)
					State.Graphics.ReleaseShader(shader);
			}
		} cleanup{*this, temporaryShaders};

		// Asked for below, and built together at the end.
		StartupPipelines startup(Graphics, Device, Compilation);

		SDL_GPUShader *opaqueVertex = LoadShader("opaque.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
		SDL_GPUShader *packedOpaqueVertex =
			LoadShader("packed-opaque.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);

		// Sixteen samplers include material/transmission inputs, reserved layer
		// bounds and the cloud optical-depth atlas. The count is
		// part of the shader object rather than of the pipeline, so a mismatch
		// with the `layout(set = 2, binding = n)` declarations is a bind that
		// silently reads nothing rather than a validation error.
		SDL_GPUShader *opaqueFragment = LoadShader(
			// **Two uniform buffers now, not one.** The count is part of the
			// shader object rather than of the pipeline, so a mismatch with the
			// `layout(set = 3, binding = n)` declarations is a push that lands
			// nowhere rather than a validation error - the same trap the sampler
			// count above records.
			"opaque.frag",
			SDL_GPU_SHADERSTAGE_FRAGMENT,
			SURFACE_FRAGMENT_SLOTS.Samplers,
			SURFACE_FRAGMENT_SLOTS.Uniforms,
			SURFACE_FRAGMENT_SLOTS.StorageBuffers
		);

		SDL_GPUShader *shadowVertex = LoadShader("shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
		SDL_GPUShader *packedShadowVertex =
			LoadShader("packed-shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
		SDL_GPUShader *shadowFragment = LoadShader("shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		SDL_GPUShader *solidShadowFragment =
			LoadShader("terrain-shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
		SDL_GPUShader *bakeVertex = LoadShader("bake.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 5);
		SDL_GPUShader *overlayVertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		SDL_GPUShader *imageFragment = LoadShader("image.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		SDL_GPUShader *overlayFragment = LoadShader("overlay.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0);
		SDL_GPUShader *gbufferFragment = LoadShader("gbuffer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 12, 3);
		SDL_GPUShader *depthPeelFragment = LoadShader("depth-peel.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 11, 2);
		SDL_GPUShader *depthLinearFragment =
			LoadShader("depth-linearise.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		SDL_GPUShader *cameraMotionFragment =
			LoadShader("camera-motion.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		SDL_GPUShader *ssaoFragment = LoadShader("ssao.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		SDL_GPUShader *ssaoUpsampleFragment =
			LoadShader("ssao-upsample.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		SDL_GPUShader *packChannelsFragment =
			LoadShader("pack-channels.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 1);
		// Eleven samplers include G-buffer inputs, solid/portal shadows and
		// the independent weather optical-depth atlas.
		SDL_GPUShader *deferredLightingFragment =
			LoadShader("deferred-lighting.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 11, 4);
		SDL_GPUShader *skyFragment = LoadShader("sky.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
		SDL_GPUShader *weatherFallbackFragment =
			LoadShader("weather-fallback.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 9, 3);
		// Depth, the local shadow atlas and the weather. The buffers are the cloud nodes and the lamp glow.
		SDL_GPUShader *volumeFragment = LoadShader("volume.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 4, 2);
		// The half-size media image, the lit image and depth.
		SDL_GPUShader *volumeCompositeFragment =
			LoadShader("volume-composite.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
		SDL_GPUShader *bloomFragment = LoadShader("bloom.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		SDL_GPUShader *depthOfFieldFragment = LoadShader("dof.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		SDL_GPUShader *godRaysFragment = LoadShader("god-rays.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		SDL_GPUShader *tonemapFragment = LoadShader("tonemap.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		// Scene colour, linear depth, both mouths' cube strips and the lens table.
		SDL_GPUShader *wormholeFragment = LoadShader("wormhole.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 10, 1);
		// Scene colour, linear depth and the far mouth's cube strip.
		SDL_GPUShader *wormholeAmbientFragment =
			LoadShader("wormhole-ambient.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
		// Linear depth, the world drawn through the doorway, the environment and four images
		// of what rays saw there.
		SDL_GPUShader *wormholeDoorwayFragment =
			LoadShader("wormhole-doorway.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 7, 1);
		for (auto *shader :
			 {opaqueVertex,
			  packedOpaqueVertex,
			  opaqueFragment,
			  shadowVertex,
			  packedShadowVertex,
			  shadowFragment,
			  solidShadowFragment,
			  bakeVertex,
			  gbufferFragment,
			  depthPeelFragment}) {
			if (!shader) continue;
			if (std::find(PipelineShaders.begin(), PipelineShaders.end(), shader) == PipelineShaders.end())
				PipelineShaders.push_back(shader);
			std::erase(temporaryShaders, shader);
		}

		if (!opaqueVertex || !packedOpaqueVertex || !opaqueFragment || !shadowVertex || !packedShadowVertex ||
			!shadowFragment || !solidShadowFragment || !overlayVertex || !imageFragment || !overlayFragment ||
			!gbufferFragment || !depthPeelFragment || !depthLinearFragment || !cameraMotionFragment ||
			!ssaoFragment || !ssaoUpsampleFragment || !packChannelsFragment || !deferredLightingFragment ||
			!skyFragment || !volumeFragment || !volumeCompositeFragment || !bloomFragment ||
			!depthOfFieldFragment || !godRaysFragment || !tonemapFragment) {
			return false;
		}

		// --- compute --------------------------------------------------------
		//
		// Asked for first: the clouds take 1.35 s with a cold driver cache, longer
		// than any other pipeline and so as long as the whole batch.
		//
		// None is in the conjunction at the end but the level selection, for the
		// particle pipelines' reason: a build these failed on still draws a world, and
		// the validation path refuses `culling = "occlusion"` documents with the
		// failure named rather than the client dying here.
		if (Caps.HasCompute) {
			const auto compute =
				[&]<class... Shape>(SDL_GPUComputePipeline *&slot, std::string_view name, Shape... shape) {
					startup.Add(name, [this, &slot, name, shape...] {
						slot = LoadComputePipeline(name, static_cast<uint32_t>(shape)...);
					});
				};
			compute(WeatherRaysCompute, "weather-clouds.comp", 7, 5, 2, 0, 8, 8, 3);
			compute(WeatherPrecipitationCompute, "weather-precipitation.comp", 0, 4, 0, 1, 64, 1);
			compute(WeatherFieldCompute, "weather-generate.comp", 0, 2, 0, 1, 64, 1);
			compute(WeatherEvolutionCompute, "weather-evolve.comp", 0, 7, 0, 6, 64, 1);
			compute(WeatherBakeCompute, "weather-bake.comp", 0, 5, 1, 0, 8, 8);
			compute(WeatherSummaryCompute, "weather-summary.comp", 0, 3, 0, 1, 64, 1);
			compute(WeatherClockCompute, "weather-clock.comp", 0, 0, 0, 1, 1, 1);
			compute(WeatherDetailCompute, "weather-detail.comp", 1, 0, 1, 0, 8, 8);
			compute(WeatherTemporalCompute, "weather-temporal.comp", 4, 0, 1, 0, 8, 8);
			compute(WeatherReconstructCompute, "weather-reconstruct.comp", 4, 0, 1, 0, 8, 8);
			compute(EnvironmentSkyCompute, "environment.comp", 6, 0, 1, 0, 8, 8);
			compute(EnvironmentCloudCompute, "environment-clouds.comp", 1, 0, 1, 0, 8, 8);

			compute(Lod.Select, "lod-select.comp", 0, 2, 0, 1, 64, 1);
			compute(Occlusion.Seed, "hzb-seed.comp", 1, 0, 1, 0, 8, 8);
			compute(Occlusion.Reduce, "hzb-reduce.comp", 1, 0, 1, 0, 8, 8);
			compute(Occlusion.Cull, "occlusion-cull.comp", PYRAMID_LEVEL_LIMIT, 2, 0, 2, 64, 1);
			compute(Occlusion.Args, "occlusion-args.comp", 0, 2, 0, 1, 64, 1);

			// The particle simulation. Emission reads the resident work and parameter
			// tables, then writes newborn state and per-emitter counters. Integration
			// reads those plus curves and portal panes, then writes the state pool and
			// instance stream. The scatter updates changed parameter or curve rows.
			compute(ParticleStep, "particle-step.comp", 0, 4, 0, 2, 64, 1);
			compute(ParticleEmit, "particle-emission.comp", 0, 3, 0, 2, 64, 1);
			compute(ParticleScatter, "particle-scatter.comp", 0, 1, 0, 1, 64, 1);
			compute(ParticleMove, "particle-move.comp", 0, 0, 0, 1, 64, 1);
			compute(GpuParticleFieldStep, "gpu-particle-field.comp", 1, 2, 0, 2, 256, 1);
		}

		// --- opaque ---------------------------------------------------------

		const SDL_GPUVertexBufferDescription vertexBuffers[] = {
			{0, sizeof(Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
		};

		// Only mesh vertices are attributes. Packed instance rows and the view's
		// ordered resident-slot indices arrive through vertex storage buffers, so
		// another camera can reorder the same rows without re-uploading them.
		const SDL_GPUVertexAttribute attributes[] = {
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, Position)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, Normal)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, TexCoord)},
			{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT4, offsetof(Vertex, Joints)},
			{4, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT4_NORM, offsetof(Vertex, Weights)},
		};

		SDL_GPUColorTargetDescription opaqueTarget{};
		opaqueTarget.format = swapchainFormat;

		SDL_GPUGraphicsPipelineCreateInfo opaque{};
		opaque.vertex_shader = opaqueVertex;
		opaque.fragment_shader = opaqueFragment;
		opaque.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		opaque.vertex_input_state.vertex_buffer_descriptions = vertexBuffers;
		opaque.vertex_input_state.num_vertex_buffers = 1;
		opaque.vertex_input_state.vertex_attributes = attributes;
		opaque.vertex_input_state.num_vertex_attributes = 5;
		opaque.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		opaque.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
		// The cube winds counter-clockwise when seen from outside.
		opaque.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;

		// **Clip against the near plane rather than clamping to it, which a
		// portal depends on and everything else quietly wanted.** SDL zeroes
		// this field, and false means *clamp*: a fragment in front of the near
		// plane is not discarded, it is pushed to depth zero and drawn. For an
		// ordinary camera that is a wall you have walked into filling the screen
		// instead of vanishing, which reads as a bug nobody files.
		//
		// For a portal it is the whole feature failing. The oblique clip works
		// by skewing the near plane onto the destination's pane, so *everything
		// the hole should not show is behind the near plane* - the wall the
		// destination is set into, its back face, and the room behind it.
		// Clamped, all of it draws at depth zero and fills the hole with the
		// wall it leads through. The matrix was right, the placement was right,
		// and the picture was a flat grey wall. See `scene::SurfaceLens`.
		opaque.rasterizer_state.enable_depth_clip = true;
		opaque.depth_stencil_state.enable_depth_test = true;
		opaque.depth_stencil_state.enable_depth_write = true;
		opaque.depth_stencil_state.compare_op = SceneDepth::NEARER;
		opaque.target_info.color_target_descriptions = &opaqueTarget;
		opaque.target_info.num_color_targets = 1;
		opaque.target_info.depth_stencil_format = DepthFormat;
		opaque.target_info.has_depth_stencil_target = true;

		startup.Add(OpaquePipeline, "OpaquePipeline", opaque);
		// A surface's part is drawn from inside when the camera stands in it,
		// which a pane with thickness allows. Culled, its far face vanishes and
		// the world behind the pane shows through the hole.
		const auto twoSided = [this](TargetPipeline &culled, SDL_GPUGraphicsPipelineCreateInfo info) {
			if (info.rasterizer_state.cull_mode == SDL_GPU_CULLMODE_NONE) return;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			DeferPipeline(culled, info, "two-sided surface", true, true);
		};
		twoSided(OpaquePipeline, opaque);
		SDL_GPUColorTargetDescription forwardTarget{};
		forwardTarget.format = SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
		SDL_GPUGraphicsPipelineCreateInfo forward = opaque;
		forward.target_info.color_target_descriptions = &forwardTarget;
		startup.Add(ForwardPipeline, "ForwardPipeline", forward);
		twoSided(ForwardPipeline, forward);

		// --- wireframe view mode ----------------------------------------------
		//
		// **A second pipeline rather than a bindable state, because SDL_GPU has
		// no bindable state for it.** `rasterizer_state.fill_mode` is baked into
		// the pipeline object at creation, the same way `cull_mode` is for
		// `TransparentPipeline` above - there is no `SDL_SetGPU...FillMode` to
		// call between draws. So a toggle here means a second object with
		// everything else unchanged, exactly the shape `TransparentPipeline`
		// already is relative to `OpaquePipeline`.
		//
		// **Culling off, so a wireframe view shows every edge and not only the
		// ones facing the eye.** A wireframe box with back-face culling on
		// draws as three visible faces and reads as broken geometry; a
		// developer reaching for this view wants the far side of the mesh
		// too.
		//
		// **Bound in `BindPipeline`, not at each of the dozens of call sites
		// that ask for `OpaquePipeline` or `TransparentPipeline`.** Every one
		// of them already funnels through that one function to keep
		// `ActivePipeline` and `ActiveFamily` correct for `DrawSlots`'
		// restore - see its own header - so a family-keyed substitution there
		// reaches the screen pass, the surface pass and every mirror without
		// a second line anywhere else. `DrawSlots` also suppresses authored
		// shader variants while this mode is active. Wireframe is a geometry
		// inspection view, so a material shader must not fill the triangles the
		// view is meant to expose.
		//
		// **Failure here is a diagnostic and a feature quietly unavailable,
		// never a reason `CreatePipelines` itself fails.** `fillModeNonSolid`
		// is an optional device feature on some backends; a machine without it
		// still renders every ordinary frame correctly and only loses a debug
		// toggle, which is not worth the whole renderer refusing to start
		// over.
		SDL_GPUGraphicsPipelineCreateInfo wireframeOpaque = opaque;
		wireframeOpaque.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
		wireframeOpaque.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		DeferPipeline(WireframeOpaquePipeline, wireframeOpaque, "wireframe opaque", false, true);

		// --- default PBR graph -----------------------------------------------
		const auto hasFormat = [this](graph::ResourceFormat format) {
			return std::find(Caps.Formats.begin(), Caps.Formats.end(), format) != Caps.Formats.end();
		};
		const bool pbrFormatsSupported =
			hasFormat(graph::ResourceFormat::RGBA16F) && hasFormat(graph::ResourceFormat::RG16F) &&
			hasFormat(graph::ResourceFormat::R32F) && hasFormat(graph::ResourceFormat::R32U);
		const bool hdrSupported = hasFormat(graph::ResourceFormat::RGBA16F);
		SDL_GPUColorTargetDescription hdrTarget = opaqueTarget;
		hdrTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		if (hdrSupported) {
			SDL_GPUGraphicsPipelineCreateInfo hdrOpaque = opaque;
			hdrOpaque.target_info.color_target_descriptions = &hdrTarget;
			startup.Add(HdrOpaquePipeline, "HdrOpaquePipeline", hdrOpaque);
			twoSided(HdrOpaquePipeline, hdrOpaque);
			hdrOpaque.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
			hdrOpaque.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			DeferPipeline(HdrWireframeOpaquePipeline, hdrOpaque, "wireframe HDR opaque", false, true);
		}

		SDL_GPUColorTargetDescription gbufferTargets[8]{};
		for (size_t index = 0; index < std::size(gbufferTargets); ++index)
			gbufferTargets[index].format = GBufferTargets({})[index];

		std::copy(std::begin(gbufferTargets), std::end(gbufferTargets), VariantGBufferTargets.begin());
		SDL_GPUGraphicsPipelineCreateInfo gbuffer = opaque;
		gbuffer.fragment_shader = gbufferFragment;
		gbuffer.target_info.color_target_descriptions = gbufferTargets;
		gbuffer.target_info.num_color_targets = 8;
		if (pbrFormatsSupported) {
			const bool forceFailure = test_support::GBufferPipelineFailure.Armed();
			if (forceFailure) {
				ENGINE_INFO("gbuffer pipeline probe forced unavailable for test");
			} else {
				// Built before the batch, because what else is asked for depends on it.
				// It takes 42 ms with a cold driver cache.
				if (Compilation) Compilation->Operation("GBufferPipeline");
				GBufferPipeline = Graphics.Create(gbuffer);
				twoSided(GBufferPipeline, gbuffer);
			}
			if (GBufferPipeline == nullptr) {
				if (forceFailure) {
					ENGINE_WARN("gbuffer pipeline unavailable: test fault injection");
				} else {
					ENGINE_WARN("gbuffer pipeline unavailable: {}", SDL_GetError());
				}
			} else {
				// This is the only portable proof that all eight formats bind together.
				Caps.MaxColourTargets = 8;

				SDL_GPUGraphicsPipelineCreateInfo wireframeGBuffer = gbuffer;
				wireframeGBuffer.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
				wireframeGBuffer.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				DeferPipeline(WireframeGBufferPipeline, wireframeGBuffer, "wireframe G-buffer", false, true);
			}
		}
		const bool pbrSupported = GBufferPipeline != nullptr;
		if (pbrSupported) {
			SDL_GPUGraphicsPipelineCreateInfo transparentGBuffer = gbuffer;
			transparentGBuffer.depth_stencil_state.enable_depth_write = false;
			transparentGBuffer.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			startup.Add(GBufferTransparentPipeline, "GBufferTransparentPipeline", transparentGBuffer);
		}
		const bool packChannelsSupported = SDL_GPUTextureSupportsFormat(
			Device,
			SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,
			SDL_GPU_TEXTURETYPE_2D,
			SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET
		);

		SDL_GPUColorTargetDescription depthPeelTargets[2]{};
		depthPeelTargets[0].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		depthPeelTargets[1].format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
		SDL_GPUGraphicsPipelineCreateInfo depthPeel = opaque;
		depthPeel.fragment_shader = depthPeelFragment;
		depthPeel.target_info.color_target_descriptions = depthPeelTargets;
		depthPeel.target_info.num_color_targets = 2;
		if (pbrSupported) {
			startup.Add(DepthPeelPipeline, "DepthPeelPipeline", depthPeel);
			twoSided(DepthPeelPipeline, depthPeel);
		}

		const auto fullscreen = [&](TargetPipeline &slot,
									std::string_view name,
									SDL_GPUShader *fragment,
									SDL_GPUTextureFormat format,
									const SDL_GPUColorTargetBlendState &blend = {}) {
			SDL_GPUColorTargetDescription target{};
			target.format = format;
			target.blend_state = blend;

			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = overlayVertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			startup.Add(slot, name, info);
		};

		if (pbrSupported) {
			fullscreen(
				DepthLinearPipeline,
				"DepthLinearPipeline",
				depthLinearFragment,
				SDL_GPU_TEXTUREFORMAT_R32_FLOAT
			);
			fullscreen(
				DepthValidityPipeline,
				"DepthValidityPipeline",
				depthLinearFragment,
				SDL_GPU_TEXTUREFORMAT_R8_UNORM
			);
			fullscreen(
				CameraMotionPipeline,
				"CameraMotionPipeline",
				cameraMotionFragment,
				SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT
			);
			fullscreen(SsaoPipeline, "SsaoPipeline", ssaoFragment, SDL_GPU_TEXTUREFORMAT_R8_UNORM);
			fullscreen(
				SsaoUpsamplePipeline,
				"SsaoUpsamplePipeline",
				ssaoUpsampleFragment,
				SDL_GPU_TEXTUREFORMAT_R8_UNORM
			);
			if (packChannelsSupported)
				fullscreen(
					PackChannelsPipeline,
					"PackChannelsPipeline",
					packChannelsFragment,
					SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT
				);
			fullscreen(
				DeferredLightingPipeline,
				"DeferredLightingPipeline",
				deferredLightingFragment,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			fullscreen(SkyPipeline, "SkyPipeline", skyFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
			fullscreen(
				WeatherFallbackPipeline,
				"WeatherFallbackPipeline",
				weatherFallbackFragment,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			fullscreen(
				VolumePipeline, "VolumePipeline", volumeFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			fullscreen(
				VolumeCompositePipeline,
				"VolumeCompositePipeline",
				volumeCompositeFragment,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			fullscreen(
				BloomPipeline, "BloomPipeline", bloomFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			fullscreen(
				DepthOfFieldPipeline,
				"DepthOfFieldPipeline",
				depthOfFieldFragment,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			fullscreen(
				GodRaysPipeline, "GodRaysPipeline", godRaysFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			fullscreen(TonemapPipeline, "TonemapPipeline", tonemapFragment, swapchainFormat);
			fullscreen(
				WormholePipeline,
				"WormholePipeline",
				wormholeFragment,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			// Adds each mouth's light and keeps the target's alpha.
			SDL_GPUColorTargetBlendState add{};
			add.enable_blend = true;
			add.color_blend_op = SDL_GPU_BLENDOP_ADD;
			add.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
			add.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			add.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			add.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			add.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			fullscreen(
				WormholeAmbientPipeline,
				"WormholeAmbientPipeline",
				wormholeAmbientFragment,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
				add
			);
			fullscreen(
				WormholeDoorwayPipeline,
				"WormholeDoorwayPipeline",
				wormholeDoorwayFragment,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
		}

		// --- shadow ---------------------------------------------------------
		//
		// The opaque pipeline with **no colour target at all** and neither face
		// culled, for the maps of the sun, lamps and the rain. The side towards the
		// light counts: with the far side alone a wall and the roof it stands
		// under meet at one depth, and a line of light runs along the joint. A
		// lit surface meets its own depth, which `sun-margin.glsl` clears, and
		// `LocalShadowMapVisibility` for lamps.
		SDL_GPUGraphicsPipelineCreateInfo shadow = opaque;
		shadow.vertex_shader = shadowVertex;
		shadow.fragment_shader = shadowFragment;
		shadow.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		// Depth clamp rather than clip: an eye-focused sun map starts its depth
		// range near the eye, and a caster closer to the sun than that must
		// still land in the map at depth zero instead of vanishing.
		shadow.rasterizer_state.enable_depth_clip = false;
		shadow.depth_stencil_state.compare_op = OwnDepth::NEARER;
		shadow.target_info.color_target_descriptions = nullptr;
		shadow.target_info.num_color_targets = 0;

		startup.Add(ShadowPipeline, "ShadowPipeline", shadow);
		SDL_GPUGraphicsPipelineCreateInfo solidShadow = shadow;
		solidShadow.fragment_shader = solidShadowFragment;
		startup.Add(SolidShadowPipeline, "SolidShadowPipeline", solidShadow);

		// --- transparent ----------------------------------------------------
		//
		// The opaque pipeline with two changes, and each one is the whole
		// reason a second pipeline exists:
		//
		// - **Blending on**, source alpha over one-minus-source-alpha. Not
		//   premultiplied, unlike the overlay below: these instances carry a
		//   straight `Color3` from `Visual::Tint`, and premultiplying it in the
		//   producer would make the same colour mean two things depending on
		//   which pass read it.
		// - **Depth writes off, depth *test* on.** A transparent pane must be
		//   hidden by an opaque wall in front of it, so the test stays; but it
		//   must not stop the pane behind it from being drawn, so the write
		//   goes. Leaving the write on is the classic version of this bug - the
		//   nearest pane silently erases everything behind it and the scene
		//   looks like the sort failed.
		SDL_GPUColorTargetDescription blendedTarget{};
		blendedTarget.format = swapchainFormat;
		blendedTarget.blend_state.enable_blend = true;
		blendedTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
		blendedTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		blendedTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
		blendedTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		blendedTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		blendedTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;

		SDL_GPUGraphicsPipelineCreateInfo transparent = opaque;
		transparent.depth_stencil_state.enable_depth_write = false;
		transparent.target_info.color_target_descriptions = &blendedTarget;

		// **Back faces are drawn too.** A cube with see-through walls shows its
		// own far side, and culling it leaves a shape that reads as hollow
		// rather than as glass.
		transparent.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;

		startup.Add(TransparentPipeline, "TransparentPipeline", transparent);
		if (hdrSupported) {
			SDL_GPUColorTargetDescription hdrBlended = blendedTarget;
			hdrBlended.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo hdrTransparent = transparent;
			hdrTransparent.target_info.color_target_descriptions = &hdrBlended;
			startup.Add(HdrTransparentPipeline, "HdrTransparentPipeline", hdrTransparent);
			hdrTransparent.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
			DeferPipeline(
				HdrWireframeTransparentPipeline, hdrTransparent, "wireframe HDR transparent", false, true
			);
		}

		// **The grid, which is the transparent state with no vertex input and
		// no depth test.** It blends like a transparent surface and writes no
		// depth, but draws over every opaque part. `grid.frag` carries why.
		{
			SDL_GPUGraphicsPipelineCreateInfo grid = transparent;
			grid.vertex_shader = overlayVertex;
			grid.fragment_shader = LoadShader("grid.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1);
			grid.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

			// No vertex buffer: the triangle is three indices, exactly as
			// every other fullscreen pass in this file draws it.
			grid.vertex_input_state = SDL_GPUVertexInputState{};
			grid.depth_stencil_state.enable_depth_test = false;
			grid.depth_stencil_state.enable_depth_write = false;

			startup.Add(GridPipeline, "GridPipeline", grid, true);
			if (hdrSupported) {
				SDL_GPUColorTargetDescription hdrGridTarget = blendedTarget;
				hdrGridTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				grid.target_info.color_target_descriptions = &hdrGridTarget;
				startup.Add(HdrGridPipeline, "HdrGridPipeline", grid, true);
			}
		}

		// Grid-only tails blend into a new image without copying their input first.
		if (hdrSupported) {
			SDL_GPUColorTargetDescription target{};
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo composite = transparent;
			composite.vertex_shader = overlayVertex;
			composite.fragment_shader = LoadShader("grid-composite.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
			composite.vertex_input_state = {};
			composite.depth_stencil_state = {};
			composite.target_info.has_depth_stencil_target = false;
			composite.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
			composite.target_info.color_target_descriptions = &target;
			startup.Add(HdrGridCompositePipeline, "HdrGridCompositePipeline", composite);
		}

		// The wireframe twin, for `WireframeOpaquePipeline`'s own reason.
		// Culling is already off on `transparent`, so only the fill mode
		// changes.
		SDL_GPUGraphicsPipelineCreateInfo wireframeTransparent = transparent;
		wireframeTransparent.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
		DeferPipeline(
			WireframeTransparentPipeline, wireframeTransparent, "wireframe transparent", false, true
		);

		const auto packedPipeline = [&](TargetPipeline &slot,
										SDL_GPUGraphicsPipelineCreateInfo info,
										SDL_GPUShader *vertex,
										std::string_view name) {
			info.vertex_shader = vertex;
			info.vertex_input_state = SDL_GPUVertexInputState{};
			if (DeferPipeline(slot, info, name)) twoSided(slot, info);
		};
		packedPipeline(PackedOpaquePipeline, opaque, packedOpaqueVertex, "PackedOpaquePipeline");
		packedPipeline(PackedForwardPipeline, forward, packedOpaqueVertex, "PackedForwardPipeline");
		packedPipeline(
			PackedWireframeOpaquePipeline,
			wireframeOpaque,
			packedOpaqueVertex,
			"PackedWireframeOpaquePipeline"
		);
		packedPipeline(
			PackedTransparentPipeline, transparent, packedOpaqueVertex, "PackedTransparentPipeline"
		);
		packedPipeline(
			PackedWireframeTransparentPipeline,
			wireframeTransparent,
			packedOpaqueVertex,
			"PackedWireframeTransparentPipeline"
		);
		packedPipeline(PackedMeshShadowPipeline, shadow, packedShadowVertex, "PackedMeshShadowPipeline");
		packedPipeline(
			PackedMeshSolidShadowPipeline, solidShadow, packedShadowVertex, "PackedMeshSolidShadowPipeline"
		);
		if (hdrSupported) {
			SDL_GPUGraphicsPipelineCreateInfo packedHdrOpaque = opaque;
			packedHdrOpaque.target_info.color_target_descriptions = &hdrTarget;
			packedPipeline(
				PackedHdrOpaquePipeline, packedHdrOpaque, packedOpaqueVertex, "PackedHdrOpaquePipeline"
			);
			packedHdrOpaque.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
			packedHdrOpaque.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			packedPipeline(
				PackedHdrWireframeOpaquePipeline,
				packedHdrOpaque,
				packedOpaqueVertex,
				"PackedHdrWireframeOpaquePipeline"
			);
			SDL_GPUColorTargetDescription packedHdrBlended = blendedTarget;
			packedHdrBlended.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo packedHdrTransparent = transparent;
			packedHdrTransparent.target_info.color_target_descriptions = &packedHdrBlended;
			packedPipeline(
				PackedHdrTransparentPipeline,
				packedHdrTransparent,
				packedOpaqueVertex,
				"PackedHdrTransparentPipeline"
			);
			packedHdrTransparent.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
			packedPipeline(
				PackedHdrWireframeTransparentPipeline,
				packedHdrTransparent,
				packedOpaqueVertex,
				"PackedHdrWireframeTransparentPipeline"
			);
		}
		if (pbrSupported) {
			packedPipeline(PackedGBufferPipeline, gbuffer, packedOpaqueVertex, "PackedGBufferPipeline");
			SDL_GPUGraphicsPipelineCreateInfo packedTransparentGBuffer = gbuffer;
			packedTransparentGBuffer.depth_stencil_state.enable_depth_write = false;
			packedTransparentGBuffer.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			packedPipeline(
				PackedGBufferTransparentPipeline,
				packedTransparentGBuffer,
				packedOpaqueVertex,
				"PackedGBufferTransparentPipeline"
			);
			SDL_GPUGraphicsPipelineCreateInfo packedWireframeGBuffer = gbuffer;
			packedWireframeGBuffer.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
			packedWireframeGBuffer.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			packedPipeline(
				PackedWireframeGBufferPipeline,
				packedWireframeGBuffer,
				packedOpaqueVertex,
				"PackedWireframeGBufferPipeline"
			);
			packedPipeline(PackedDepthPeelPipeline, depthPeel, packedOpaqueVertex, "PackedDepthPeelPipeline");
		}
		if (!DeferredPipelineReady(PackedOpaquePipeline) || !DeferredPipelineReady(PackedForwardPipeline) ||
			!DeferredPipelineReady(PackedTransparentPipeline) ||
			!DeferredPipelineReady(PackedMeshShadowPipeline) ||
			!DeferredPipelineReady(PackedMeshSolidShadowPipeline) ||
			(pbrSupported && (!DeferredPipelineReady(PackedGBufferPipeline) ||
							  !DeferredPipelineReady(PackedGBufferTransparentPipeline) ||
							  !DeferredPipelineReady(PackedDepthPeelPipeline))) ||
			(hdrSupported && (!DeferredPipelineReady(PackedHdrOpaquePipeline) ||
							  !DeferredPipelineReady(PackedHdrTransparentPipeline)))) {
			ENGINE_ERROR("packed editable mesh pipeline: {}", SDL_GetError());
		}

		// --- what a variant is derived from ---------------------------------
		//
		// The two descriptors above, copied whole with their arrays, so a shader
		// arriving later builds a pipeline that differs from these in exactly
		// one field. Copied rather than rebuilt: a second description of the
		// vertex layout is a second thing to keep in step, and the one that
		// would be missed is this one - it is only read when somebody selects a
		// custom shader.
		std::memcpy(VariantBuffers, vertexBuffers, sizeof(VariantBuffers));
		std::memcpy(VariantAttributes, attributes, sizeof(VariantAttributes));
		VariantOpaqueTarget = opaqueTarget;
		VariantBlendedTarget = blendedTarget;

		VariantOpaqueInfo = opaque;
		VariantOpaqueInfo.vertex_input_state.vertex_buffer_descriptions = VariantBuffers;
		VariantOpaqueInfo.vertex_input_state.vertex_attributes = VariantAttributes;
		VariantOpaqueInfo.target_info.color_target_descriptions = &VariantOpaqueTarget;

		VariantBlendedInfo = transparent;
		VariantBlendedInfo.vertex_input_state.vertex_buffer_descriptions = VariantBuffers;
		VariantBlendedInfo.vertex_input_state.vertex_attributes = VariantAttributes;
		VariantBlendedInfo.target_info.color_target_descriptions = &VariantBlendedTarget;

		VariantShadowInfo = shadow;
		VariantShadowInfo.vertex_input_state.vertex_buffer_descriptions = VariantBuffers;
		VariantShadowInfo.vertex_input_state.vertex_attributes = VariantAttributes;
		ShadowFragmentShader = shadowFragment;
		BakeVertexShader = bakeVertex;

		// Authored variants borrow the same retained vertex stages as deferred built-ins.
		OpaqueVertexShader = opaqueVertex;
		PackedOpaqueVertexShader = packedOpaqueVertex;
		VariantsReady = true;

		// --- particles ------------------------------------------------------
		//
		// **No vertex buffer for the quad and no index buffer at all.** The
		// billboard's four corners come out of `gl_VertexIndex` in the shader, and
		// the primitive is a triangle strip - so one particle is one instance of
		// four vertices with nothing fetched. At half a million particles that is
		// half a million cache lines never read.
		//
		// Slot 0 is the per-instance particle, which is why the descriptions below
		// name one buffer where the opaque pipeline names two.

		SDL_GPUShader *particleVertex = LoadShader("particle.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		SDL_GPUShader *particleFragment = LoadShader("particle.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 3);

		if (particleVertex != nullptr && particleFragment != nullptr) {
			const SDL_GPUVertexBufferDescription particleBuffers[] = {
				{0, sizeof(effects::ParticleInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
			};

			// **Three of the five are unsigned integers rather than floats**,
			// because that is what they are: a packed size, a packed rotation and
			// cell, and an RGBA8 colour. Declaring them as floats would make the
			// driver convert bits that are not a float, which is not a slow path -
			// it is a different number.
			const SDL_GPUVertexAttribute particleAttributes[] = {
				{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(effects::ParticleInstance, Position)},
				{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Size)},
				{2,
				 0,
				 SDL_GPU_VERTEXELEMENTFORMAT_UINT,
				 offsetof(effects::ParticleInstance, RotationAndCell)},
				{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Colour)},
				{4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT, offsetof(effects::ParticleInstance, Glow)},
			};

			SDL_GPUColorTargetDescription particleTarget{};
			particleTarget.format = swapchainFormat;
			particleTarget.blend_state.enable_blend = true;
			particleTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
			particleTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
			particleTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			particleTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
			particleTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			particleTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;

			SDL_GPUGraphicsPipelineCreateInfo particle{};
			particle.vertex_shader = particleVertex;
			particle.fragment_shader = particleFragment;
			particle.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
			particle.vertex_input_state.vertex_buffer_descriptions = particleBuffers;
			particle.vertex_input_state.num_vertex_buffers = 1;
			particle.vertex_input_state.vertex_attributes = particleAttributes;
			particle.vertex_input_state.num_vertex_attributes = 5;
			particle.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;

			// **Nothing is culled.** A billboard is a flat quad turned to face the
			// eye, so which way it winds depends on where the camera is - and a
			// cull mode would make half the particles in a scene vanish depending
			// on which side of the emitter you stood.
			particle.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;

			// **Depth tested and not depth written**, which is the same pair the
			// transparent pipeline has and for the same reason: a particle must be
			// hidden by the wall in front of it, and must not hide the particle
			// behind it.
			particle.depth_stencil_state.enable_depth_test = true;
			particle.depth_stencil_state.enable_depth_write = false;
			particle.depth_stencil_state.compare_op = SceneDepth::NEARER;
			particle.target_info.color_target_descriptions = &particleTarget;
			particle.target_info.num_color_targets = 1;
			particle.target_info.depth_stencil_format = DepthFormat;
			particle.target_info.has_depth_stencil_target = true;

			startup.Add(ParticlePipeline, "ParticlePipeline", particle);

			// The additive twin. **One destination factor apart**, and that one
			// factor is what makes the blend commutative and therefore
			// order-independent - which is why an additive emitter needs no sort.
			SDL_GPUColorTargetDescription additiveTarget = particleTarget;
			additiveTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			additiveTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;

			SDL_GPUGraphicsPipelineCreateInfo additive = particle;
			additive.target_info.color_target_descriptions = &additiveTarget;

			startup.Add(AdditiveParticlePipeline, "AdditiveParticlePipeline", additive);

			// Kept for content hook variants, which swap the fragment stage.
			std::copy_n(particleBuffers, 1, ContentParticleBuffers);
			std::copy_n(particleAttributes, 5, ContentParticleAttributes);
			ContentParticleTargets[0] = particleTarget;
			ContentParticleTargets[1] = additiveTarget;
			ContentParticleInfo = particle;
			ContentParticleInfo.vertex_input_state.vertex_buffer_descriptions = ContentParticleBuffers;
			ContentParticleInfo.vertex_input_state.vertex_attributes = ContentParticleAttributes;
			ContentParticleInfo.target_info.color_target_descriptions = ContentParticleTargets;
			ParticleVertexShader = particleVertex;
			if (std::find(PipelineShaders.begin(), PipelineShaders.end(), particleVertex) ==
				PipelineShaders.end())
				PipelineShaders.push_back(particleVertex);
			std::erase(temporaryShaders, particleVertex);

			particleTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			additiveTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			startup.Add(HdrParticlePipeline, "HdrParticlePipeline", particle);
			startup.Add(HdrAdditiveParticlePipeline, "HdrAdditiveParticlePipeline", additive);
		}

		// The analytical field uses its simulation row as the vertex stream. It
		// deliberately has a separate vertex program: allocating the ordinary
		// particle instance stream as well would double the 50M preset's memory.
		auto *fieldVertex = LoadShader("gpu-particle-field.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		auto *fieldFragment = LoadShader("gpu-particle-field.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 3);
		if (fieldVertex != nullptr && fieldFragment != nullptr) {
			const SDL_GPUVertexBufferDescription buffers[] = {
				{0, sizeof(glm::vec4) * 2, SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
			};
			const SDL_GPUVertexAttribute fieldAttributes[] = {
				{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0},
				{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, sizeof(glm::vec4)},
			};
			SDL_GPUColorTargetDescription colour{};
			colour.format = swapchainFormat;
			colour.blend_state.enable_blend = true;
			colour.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
			colour.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
			colour.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			colour.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
			colour.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			colour.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
			SDL_GPUGraphicsPipelineCreateInfo field{};
			field.vertex_shader = fieldVertex;
			field.fragment_shader = fieldFragment;
			field.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
			field.vertex_input_state.vertex_buffer_descriptions = buffers;
			field.vertex_input_state.num_vertex_buffers = 1;
			field.vertex_input_state.vertex_attributes = fieldAttributes;
			field.vertex_input_state.num_vertex_attributes = 2;
			field.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			field.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			field.depth_stencil_state.enable_depth_test = true;
			field.depth_stencil_state.enable_depth_write = false;
			field.depth_stencil_state.compare_op = SceneDepth::NEARER;
			field.target_info.color_target_descriptions = &colour;
			field.target_info.num_color_targets = 1;
			field.target_info.depth_stencil_format = DepthFormat;
			field.target_info.has_depth_stencil_target = true;
			startup.Add(GpuParticleFieldPipeline, "GpuParticleFieldPipeline", field, true);
			// Kept for content hook variants, as the particle description is.
			std::copy_n(buffers, 1, ContentFieldBuffers);
			std::copy_n(fieldAttributes, 2, ContentFieldAttributes);
			ContentFieldTarget = colour;
			ContentFieldInfo = field;
			ContentFieldInfo.vertex_input_state.vertex_buffer_descriptions = ContentFieldBuffers;
			ContentFieldInfo.vertex_input_state.vertex_attributes = ContentFieldAttributes;
			ContentFieldInfo.target_info.color_target_descriptions = &ContentFieldTarget;
			FieldVertexShader = fieldVertex;
			if (std::find(PipelineShaders.begin(), PipelineShaders.end(), fieldVertex) ==
				PipelineShaders.end())
				PipelineShaders.push_back(fieldVertex);
			std::erase(temporaryShaders, fieldVertex);
			colour.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			startup.Add(HdrGpuParticleFieldPipeline, "HdrGpuParticleFieldPipeline", field, true);
		}

		// --- ribbons --------------------------------------------------------
		//
		// A triangle strip over a real vertex buffer, where the particle pass has
		// no buffer at all. `ribbon.vert` says why the geometry is built on the
		// CPU rather than expanded here.

		SDL_GPUShader *ribbonVertex = LoadShader("ribbon.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		SDL_GPUShader *ribbonFragment = LoadShader("ribbon.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);

		if (ribbonVertex != nullptr && ribbonFragment != nullptr) {
			const SDL_GPUVertexBufferDescription ribbonBuffers[] = {
				{0, sizeof(effects::RibbonVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
			};

			const SDL_GPUVertexAttribute ribbonAttributes[] = {
				{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(effects::RibbonVertex, Position)},
				{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(effects::RibbonVertex, Coordinate)},
				{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::RibbonVertex, Colour)},
			};

			SDL_GPUColorTargetDescription ribbonTarget{};
			ribbonTarget.format = swapchainFormat;
			ribbonTarget.blend_state.enable_blend = true;
			ribbonTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
			ribbonTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
			ribbonTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
			ribbonTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
			ribbonTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			ribbonTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;

			SDL_GPUGraphicsPipelineCreateInfo ribbon{};
			ribbon.vertex_shader = ribbonVertex;
			ribbon.fragment_shader = ribbonFragment;
			ribbon.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
			ribbon.vertex_input_state.vertex_buffer_descriptions = ribbonBuffers;
			ribbon.vertex_input_state.num_vertex_buffers = 1;
			ribbon.vertex_input_state.vertex_attributes = ribbonAttributes;
			ribbon.vertex_input_state.num_vertex_attributes = 3;
			ribbon.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;

			// **Nothing is culled**, for the billboard's reason: a camera-facing
			// strip's winding depends on where the camera is, so a cull mode
			// would make a beam vanish from one side.
			ribbon.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			ribbon.depth_stencil_state.enable_depth_test = true;
			ribbon.depth_stencil_state.enable_depth_write = false;
			ribbon.depth_stencil_state.compare_op = SceneDepth::NEARER;
			ribbon.target_info.color_target_descriptions = &ribbonTarget;
			ribbon.target_info.num_color_targets = 1;
			ribbon.target_info.depth_stencil_format = DepthFormat;
			ribbon.target_info.has_depth_stencil_target = true;

			startup.Add(RibbonPipeline, "RibbonPipeline", ribbon);

			SDL_GPUColorTargetDescription additiveRibbon = ribbonTarget;
			additiveRibbon.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			additiveRibbon.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;

			SDL_GPUGraphicsPipelineCreateInfo additive = ribbon;
			additive.target_info.color_target_descriptions = &additiveRibbon;

			startup.Add(AdditiveRibbonPipeline, "AdditiveRibbonPipeline", additive);

			ribbonTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			additiveRibbon.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			startup.Add(HdrRibbonPipeline, "HdrRibbonPipeline", ribbon);
			startup.Add(HdrAdditiveRibbonPipeline, "HdrAdditiveRibbonPipeline", additive);
		}

		// --- image and overlay ----------------------------------------------

		SDL_GPUColorTargetDescription imageTarget{};
		imageTarget.format = swapchainFormat;

		SDL_GPUGraphicsPipelineCreateInfo image{};
		image.vertex_shader = overlayVertex;
		image.fragment_shader = imageFragment;
		image.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		image.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		image.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		image.target_info.color_target_descriptions = &imageTarget;
		image.target_info.num_color_targets = 1;

		startup.Add(ImagePipeline, "ImagePipeline", image);

		SDL_GPUColorTargetDescription overlayTarget{};
		overlayTarget.format = swapchainFormat;
		overlayTarget.blend_state.enable_blend = true;
		overlayTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
		overlayTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		// OverlayImage stores premultiplied RGB, so multiplying by source alpha
		// here would apply alpha twice and darken every translucent panel pixel.
		overlayTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		overlayTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		overlayTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		overlayTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;

		SDL_GPUGraphicsPipelineCreateInfo overlay{};
		overlay.vertex_shader = overlayVertex;
		overlay.fragment_shader = overlayFragment;
		overlay.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		overlay.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		overlay.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		// No depth: the overlay is on top of everything by definition.
		overlay.target_info.color_target_descriptions = &overlayTarget;
		overlay.target_info.num_color_targets = 1;

		startup.Add(OverlayPipeline, "OverlayPipeline", overlay);

		startup.Build(Binary.Form == resources::ShaderForm::Msl);

		// **The particle pipelines are deliberately not in this conjunction.** A
		// build whose particle shaders failed to compile still draws a world, and
		// failing initialisation over an effect would take the whole client down
		// for something a scene may not even use. `DrawParticles` checks for null
		// and draws nothing, with the error already in the log above.
		// Environment and weather compute are optional too: the sky handler uses
		// the fragment approximation when those products cannot be published.
		return OpaquePipeline != nullptr && ForwardPipeline != nullptr && TransparentPipeline != nullptr &&
			   DeferredPipelineReady(PackedOpaquePipeline) && DeferredPipelineReady(PackedForwardPipeline) &&
			   DeferredPipelineReady(PackedTransparentPipeline) &&
			   DeferredPipelineReady(PackedMeshShadowPipeline) &&
			   DeferredPipelineReady(PackedMeshSolidShadowPipeline) &&
			   (!hdrSupported || (HdrOpaquePipeline != nullptr && HdrTransparentPipeline != nullptr)) &&
			   ShadowPipeline != nullptr && SolidShadowPipeline != nullptr && ImagePipeline != nullptr &&
			   OverlayPipeline != nullptr &&
			   (!pbrSupported ||
				(GBufferPipeline != nullptr && GBufferTransparentPipeline != nullptr &&
				 DepthPeelPipeline != nullptr && DepthLinearPipeline != nullptr &&
				 DepthValidityPipeline != nullptr && CameraMotionPipeline != nullptr &&
				 SsaoPipeline != nullptr && SsaoUpsamplePipeline != nullptr &&
				 DeferredLightingPipeline != nullptr && SkyPipeline != nullptr && VolumePipeline != nullptr &&
				 VolumeCompositePipeline != nullptr && TonemapPipeline != nullptr)) &&
			   (!Caps.HasCompute || Lod.Select != nullptr);
	}

	// The transparent layer's three particle pipelines over one fragment
	// stage: nearest depth, blended colour and additive colour. The engine's
	// program and every `Content` hook's share these descriptions.
	std::array<TargetPipeline, 3> Renderer::Impl::ParticleLayerPipelines(
		SDL_GPUShader *vertex,
		SDL_GPUShader *fragment,
		SDL_GPUTextureFormat colour,
		SDL_GPUTextureFormat depth
	) {
		const SDL_GPUVertexBufferDescription particleBuffers[] = {
			{0, sizeof(effects::ParticleInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
		};
		const SDL_GPUVertexAttribute particleAttributes[] = {
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(effects::ParticleInstance, Position)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Size)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, RotationAndCell)},
			{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Colour)},
			{4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT, offsetof(effects::ParticleInstance, Glow)},
		};
		SDL_GPUColorTargetDescription particleTarget{};
		particleTarget.format = colour;
		SDL_GPUGraphicsPipelineCreateInfo particle{};
		particle.vertex_shader = vertex;
		particle.fragment_shader = fragment;
		particle.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
		particle.vertex_input_state.vertex_buffer_descriptions = particleBuffers;
		particle.vertex_input_state.num_vertex_buffers = 1;
		particle.vertex_input_state.vertex_attributes = particleAttributes;
		particle.vertex_input_state.num_vertex_attributes = 5;
		particle.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		particle.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		particle.depth_stencil_state.enable_depth_test = true;
		particle.depth_stencil_state.enable_depth_write = true;
		particle.depth_stencil_state.compare_op = SceneDepth::NEARER;
		particle.target_info.color_target_descriptions = &particleTarget;
		particle.target_info.num_color_targets = 1;
		particle.target_info.depth_stencil_format = depth;
		particle.target_info.has_depth_stencil_target = true;
		const TargetPipeline particleNearest = Graphics.Create(particle);

		particleTarget.blend_state.enable_blend = true;
		particleTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
		particleTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		particleTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		particleTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		particleTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		particleTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		particle.target_info.has_depth_stencil_target = false;
		particle.depth_stencil_state.enable_depth_test = false;
		particle.depth_stencil_state.enable_depth_write = false;
		const TargetPipeline particleColour = particleNearest ? Graphics.Create(particle) : TargetPipeline{};
		particleTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		particleTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		const TargetPipeline particleAdditive = particleColour ? Graphics.Create(particle) : TargetPipeline{};

		return {particleNearest, particleColour, particleAdditive};
	}

	bool Renderer::Impl::EnsureTransparentLayer(SDL_GPUTextureFormat colour, SDL_GPUTextureFormat depth) {
		if (TransparentLayerPipeline && TransparentLayerColourPipeline && PackedTransparentLayerPipeline &&
			PackedTransparentLayerColourPipeline && ParticleLayerPipeline && ParticleLayerColourPipeline &&
			AdditiveParticleLayerColourPipeline && RibbonLayerPipeline && RibbonLayerColourPipeline &&
			AdditiveRibbonLayerColourPipeline)
			return true;
		auto *fragment = LoadShader("transparent-layer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 16, 4, 1);
		auto *particleVertex = LoadShader("particle.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		auto *particleFragment = LoadShader("particle-layer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 4);
		auto *ribbonVertex = LoadShader("ribbon.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		auto *ribbonFragment = LoadShader("ribbon-layer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 2);
		if (!fragment || !particleVertex || !particleFragment || !ribbonVertex || !ribbonFragment) {
			for (auto *shader : {fragment, particleVertex, particleFragment, ribbonVertex, ribbonFragment})
				Graphics.ReleaseShader(shader);
			return false;
		}
		auto info = VariantOpaqueInfo;
		info.vertex_shader = OpaqueVertexShader;
		info.fragment_shader = fragment;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		SDL_GPUColorTargetDescription targets[1]{};
		targets[0].format = colour;
		info.target_info.color_target_descriptions = targets;
		info.target_info.num_color_targets = 1;
		info.target_info.depth_stencil_format = depth;
		const TargetPipeline nearest = Graphics.Create(info);
		// Replay every fragment at the chosen depth with the ordinary blend state.
		// No depth attachment may suppress coincident fragments in this pass.
		targets[0].blend_state = VariantBlendedTarget.blend_state;
		info.target_info.num_color_targets = 1;
		info.target_info.has_depth_stencil_target = false;
		info.depth_stencil_state.enable_depth_test = false;
		info.depth_stencil_state.enable_depth_write = false;
		const TargetPipeline blended = nearest ? Graphics.Create(info) : TargetPipeline{};
		info.vertex_shader = PackedOpaqueVertexShader;
		info.vertex_input_state = SDL_GPUVertexInputState{};
		const TargetPipeline packedColour = blended ? Graphics.Create(info) : TargetPipeline{};
		targets[0].blend_state = {};
		info.target_info.has_depth_stencil_target = true;
		info.depth_stencil_state.enable_depth_test = true;
		info.depth_stencil_state.enable_depth_write = true;
		const TargetPipeline packedNearest = packedColour ? Graphics.Create(info) : TargetPipeline{};

		const auto particleLayers =
			packedNearest ? ParticleLayerPipelines(particleVertex, particleFragment, colour, depth)
						  : std::array<TargetPipeline, 3>{};
		const TargetPipeline particleNearest = particleLayers[0];
		const TargetPipeline particleColour = particleLayers[1];
		const TargetPipeline particleAdditive = particleLayers[2];

		const SDL_GPUVertexBufferDescription ribbonBuffers[] = {
			{0, sizeof(effects::RibbonVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
		};
		const SDL_GPUVertexAttribute ribbonAttributes[] = {
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(effects::RibbonVertex, Position)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(effects::RibbonVertex, Coordinate)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::RibbonVertex, Colour)},
		};
		SDL_GPUColorTargetDescription ribbonTarget{};
		ribbonTarget.format = colour;
		SDL_GPUGraphicsPipelineCreateInfo ribbon{};
		ribbon.vertex_shader = ribbonVertex;
		ribbon.fragment_shader = ribbonFragment;
		ribbon.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
		ribbon.vertex_input_state.vertex_buffer_descriptions = ribbonBuffers;
		ribbon.vertex_input_state.num_vertex_buffers = 1;
		ribbon.vertex_input_state.vertex_attributes = ribbonAttributes;
		ribbon.vertex_input_state.num_vertex_attributes = 3;
		ribbon.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		ribbon.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		ribbon.depth_stencil_state.enable_depth_test = true;
		ribbon.depth_stencil_state.enable_depth_write = true;
		ribbon.depth_stencil_state.compare_op = SceneDepth::NEARER;
		ribbon.target_info.color_target_descriptions = &ribbonTarget;
		ribbon.target_info.num_color_targets = 1;
		ribbon.target_info.depth_stencil_format = depth;
		ribbon.target_info.has_depth_stencil_target = true;
		const TargetPipeline ribbonNearest = particleAdditive ? Graphics.Create(ribbon) : TargetPipeline{};

		ribbonTarget.blend_state.enable_blend = true;
		ribbonTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
		ribbonTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		ribbonTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
		ribbonTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		ribbonTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		ribbonTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		ribbon.target_info.has_depth_stencil_target = false;
		ribbon.depth_stencil_state.enable_depth_test = false;
		ribbon.depth_stencil_state.enable_depth_write = false;
		const TargetPipeline ribbonColour = ribbonNearest ? Graphics.Create(ribbon) : TargetPipeline{};
		ribbonTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		ribbonTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		const TargetPipeline ribbonAdditive = ribbonColour ? Graphics.Create(ribbon) : TargetPipeline{};

		for (auto *shader : {fragment, particleVertex, particleFragment, ribbonVertex, ribbonFragment})
			Graphics.ReleaseShader(shader);
		std::array built{
			nearest,
			blended,
			packedNearest,
			packedColour,
			particleNearest,
			particleColour,
			particleAdditive,
			ribbonNearest,
			ribbonColour,
			ribbonAdditive
		};
		if (std::ranges::any_of(built, [](const auto &pipeline) { return pipeline == nullptr; })) {
			for (auto &pipeline : built)
				Graphics.Release(pipeline);
			return false;
		}
		TransparentLayerPipeline = nearest;
		TransparentLayerColourPipeline = blended;
		PackedTransparentLayerPipeline = packedNearest;
		PackedTransparentLayerColourPipeline = packedColour;
		ParticleLayerPipeline = particleNearest;
		ParticleLayerColourPipeline = particleColour;
		AdditiveParticleLayerColourPipeline = particleAdditive;
		RibbonLayerPipeline = ribbonNearest;
		RibbonLayerColourPipeline = ribbonColour;
		AdditiveRibbonLayerColourPipeline = ribbonAdditive;
		return true;
	}

	bool Renderer::Impl::EnsureInterfaceLayer(SDL_GPUTextureFormat colour, SDL_GPUTextureFormat depth) {
		if (InterfaceLayerPipeline && InterfaceLayerColourPipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("interface-layer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 1);
		TargetPipeline nearest, blended;
		if (vertex && fragment) {
			SDL_GPUColorTargetDescription targets[1]{};
			targets[0].format = colour;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets;
			info.target_info.num_color_targets = 1;
			info.target_info.has_depth_stencil_target = true;
			info.target_info.depth_stencil_format = depth;
			info.depth_stencil_state.enable_depth_test = true;
			info.depth_stencil_state.enable_depth_write = true;
			info.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
			nearest = Graphics.Create(info);
			targets[0].blend_state = VariantBlendedTarget.blend_state;
			targets[0].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			info.target_info.num_color_targets = 1;
			info.target_info.has_depth_stencil_target = false;
			info.depth_stencil_state.enable_depth_test = false;
			info.depth_stencil_state.enable_depth_write = false;
			if (nearest) blended = Graphics.Create(info);
		}
		Graphics.ReleaseShader(vertex);
		Graphics.ReleaseShader(fragment);
		if (!nearest || !blended) {
			Graphics.Release(nearest);
			return false;
		}
		InterfaceLayerPipeline = nearest;
		InterfaceLayerColourPipeline = blended;
		return true;
	}

	bool Renderer::Impl::EnsureDepthFit(SDL_GPUTextureFormat depth) {
		if (DepthFitPipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("depth-fit.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		if (vertex && fragment) {
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.has_depth_stencil_target = true;
			info.target_info.depth_stencil_format = depth;
			info.depth_stencil_state.enable_depth_test = true;
			info.depth_stencil_state.enable_depth_write = true;
			info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
			DepthFitPipeline = Graphics.Create(info);
		}
		Graphics.ReleaseShader(vertex);
		Graphics.ReleaseShader(fragment);
		return bool(DepthFitPipeline);
	}

	bool Renderer::Impl::EnsureFullscreen(
		TargetPipeline &pipeline,
		std::string_view shader,
		uint32_t samplers,
		uint32_t uniforms,
		std::span<const SDL_GPUTextureFormat> formats,
		const SDL_GPUColorTargetBlendState &blend
	) {
		if (pipeline != nullptr) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader(shader, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, uniforms);
		if (vertex != nullptr && fragment != nullptr) {
			std::array<SDL_GPUColorTargetDescription, MAXIMUM_TARGET_COLOURS> targets{};
			for (size_t index = 0; index < formats.size(); ++index)
				targets[index] = {.format = formats[index], .blend_state = blend};
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets.data();
			info.target_info.num_color_targets = static_cast<Uint32>(formats.size());
			pipeline = Graphics.Create(info);
			if (pipeline == nullptr) ENGINE_ERROR("pipeline for '{}': {}", shader, SDL_GetError());
		}
		Graphics.ReleaseShader(vertex);
		Graphics.ReleaseShader(fragment);
		return pipeline != nullptr;
	}

	void Renderer::Impl::BindPipeline(
		SDL_GPURenderPass *pass, const TargetPipeline &wanted, PipelineFamily family, TargetFormats formats
	) {
		TargetPipeline pipeline = wanted;
		// **The one substitution point for the whole renderer.** Every caller
		// still names `OpaquePipeline` or `TransparentPipeline`, exactly as
		// before wireframe existed - this is where that request becomes a
		// line-drawing one, so the screen pass, the surface pass and every
		// mirror get it with nothing edited at their own call sites. See
		// `WireframeOpaquePipeline`'s own header for the rest of the argument.
		if (WireframeMode) {
			TargetPipeline *wireframe = nullptr;
			switch (family) {
			case PipelineFamily::Opaque:
				wireframe = &WireframeOpaquePipeline;
				break;
			case PipelineFamily::Transparent:
				wireframe = &WireframeTransparentPipeline;
				break;
			case PipelineFamily::HdrOpaque:
				wireframe = &HdrWireframeOpaquePipeline;
				break;
			case PipelineFamily::HdrTransparent:
				wireframe = &HdrWireframeTransparentPipeline;
				break;
			case PipelineFamily::GBuffer:
				wireframe = &WireframeGBufferPipeline;
				break;
			default:
				break;
			}
			if (wireframe)
				if (const TargetPipeline drawn = EnsureDeferredPipeline(*wireframe, formats))
					pipeline = drawn;
		}

		Graphics.Bind(pass, pipeline, formats);
		ActivePipeline = pipeline;
		ActiveFormats = formats;
		ActiveFamily = family;
	}

	void Renderer::Impl::ReleaseVariant(ShaderVariant &variant) {
		if (variant.Users.use_count() <= 1)
			for (TargetPipeline *pipeline : variant.Pipelines())
				Graphics.Release(*pipeline);
		variant = {};
	}

	std::optional<ShaderBuild> Renderer::Impl::DescribeVariant(
		ShaderVariant &variant,
		const core::Name &name,
		std::span<const uint32_t> spirv,
		std::span<const uint32_t> gbufferWords,
		std::span<const std::vector<uint32_t>> vertexWords,
		bool material
	) {
		if (!name.IsValid() || spirv.empty() || !VariantsReady || OpaqueVertexShader == nullptr ||
			PackedOpaqueVertexShader == nullptr) {
			return {};
		}
		// A `Vertex` hook replaces the engine's vertex stages. Each keeps the
		// storage it reads and adds the material's values after its own uniforms.
		constexpr std::array<uint32_t, VERTEX_STAGE_COUNT> UNIFORMS{2, 3, 2, 3, 2, 3, 2, 3};
		// The full-format stages also read the post-skin stage's rows, the fins the mesh
		// itself and the motion stages where everything was.
		constexpr std::array<uint32_t, VERTEX_STAGE_COUNT> STORAGE{6, 5, 6, 5, 8, 8, 8, 8};
		constexpr std::array<const char *, VERTEX_STAGE_COUNT> PROGRAMS{
			" vertex stage",
			" packed vertex stage",
			" shadow vertex stage",
			" packed shadow vertex stage",
			" fin vertex stage",
			" packed fin vertex stage",
			" motion vertex stage",
			" packed motion vertex stage"
		};
		const bool hookFits = vertexWords.empty() || (vertexWords.size() == PROGRAMS.size() &&
													  Binary.Form != resources::ShaderForm::Msl);

		// **The same counts `opaque.frag` declares, and they are the interface.**
		// That is why a `ShaderScript` is a fragment shader written against
		// `opaque.frag`'s slots and not against a blank page.
		//
		// A failure is a log line and a refused variant rather than a fatal, for
		// the reason `ShaderLibrary` gives about a compile failure: the part
		// keeps the engine's own shader and the world keeps running.
		ShaderBuild made(Device, Binary, "shader '" + std::string(name.Text()) + "'");
		const auto fragmentProgram = [&](std::span<const uint32_t> words, bool points = false) {
			return made.AddProgram(
				{.Words = words, .Slots = SURFACE_FRAGMENT_SLOTS, .Material = material, .Points = points}
			);
		};
		// What the fin stages draw with: the same text, or the program of the pieces alone, which
		// takes a third of the time.
		const auto finProgram = [&](std::span<const uint32_t> words, size_t whole) {
			return variant.Shells.Points ? fragmentProgram(words, true) : whole;
		};
		const size_t fragment = fragmentProgram(spirv);
		variant.ArraySlots = MaterialArraySlots(spirv);
		variant.Moves = !vertexWords.empty();
		constexpr auto MOTION = size_t(VertexStage::Velocity);
		const bool moves = hookFits && variant.Moves && !vertexWords[MOTION].empty();
		variant.Places = moves || !hookFits;
		std::array<size_t, VERTEX_STAGE_COUNT> vertex{};
		if (!hookFits) vertex.fill(made.AddProgram({.Error = "a Vertex hook needs all its SPIR-V stages"}));
		const size_t stages = moves ? vertexWords.size() : hookFits && variant.Moves ? MOTION : 0;
		const bool fins = stages != 0 && !vertexWords[size_t(VertexStage::Fin)].empty();
		for (size_t stage = 0; stage < stages; ++stage)
			if (!vertexWords[stage].empty())
				vertex[stage] = made.AddProgram(
					{.Words = vertexWords[stage],
					 .Stage = ShaderStage::Vertex,
					 .Slots = {.StorageBuffers = STORAGE[stage], .Uniforms = UNIFORMS[stage]},
					 .Suffix = PROGRAMS[stage]}
				);
		const auto engine = [&](SDL_GPUShader *shader) {
			return made.AddProgram({.Shader = shader, .Shared = true});
		};
		const size_t opaqueVertex = variant.Moves ? vertex[0] : engine(OpaqueVertexShader);
		const size_t packedVertex = variant.Moves ? vertex[1] : engine(PackedOpaqueVertexShader);

		// A pipeline and its twin for packed meshes, which reads no vertex input.
		const auto add = [&](TargetPipeline &whole,
							 TargetPipeline &packed,
							 SDL_GPUGraphicsPipelineCreateInfo info,
							 std::array<size_t, 2> vertices,
							 size_t pixels) {
			made.AddPipeline(whole, info, vertices[0], pixels);
			info.vertex_input_state = SDL_GPUVertexInputState{};
			made.AddPipeline(packed, info, vertices[1], pixels);
		};
		const std::array drawn{opaqueVertex, packedVertex};
		// A fin has two sides and reads the mesh as storage.
		const auto addFins = [&](TargetPipeline &whole,
								 TargetPipeline &packed,
								 SDL_GPUGraphicsPipelineCreateInfo info,
								 size_t pixels) {
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.vertex_input_state = SDL_GPUVertexInputState{};
			made.AddPipeline(whole, info, vertex[size_t(VertexStage::Fin)], pixels);
			made.AddPipeline(packed, info, vertex[size_t(VertexStage::PackedFin)], pixels);
		};
		if (HdrOpaquePipeline != nullptr && HdrTransparentPipeline != nullptr) {
			SDL_GPUColorTargetDescription target = VariantOpaqueTarget;
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info = VariantOpaqueInfo;
			info.target_info.color_target_descriptions = &target;
			add(variant.HdrOpaque, variant.PackedHdrOpaque, info, drawn, fragment);
			if (fins) addFins(variant.Fin, variant.PackedFin, info, finProgram(spirv, fragment));
			target = VariantBlendedTarget;
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			info = VariantBlendedInfo;
			info.target_info.color_target_descriptions = &target;
			add(variant.HdrTransparent, variant.PackedHdrTransparent, info, drawn, fragment);
		} else {
			add(variant.Opaque, variant.PackedOpaque, VariantOpaqueInfo, drawn, fragment);
			if (fins) addFins(variant.Fin, variant.PackedFin, VariantOpaqueInfo, finProgram(spirv, fragment));
			add(variant.Transparent, variant.PackedTransparent, VariantBlendedInfo, drawn, fragment);
		}
		if (!gbufferWords.empty() && GBufferPipeline != nullptr) {
			SDL_GPUGraphicsPipelineCreateInfo info = VariantOpaqueInfo;
			info.target_info.color_target_descriptions = VariantGBufferTargets.data();
			info.target_info.num_color_targets = static_cast<Uint32>(VariantGBufferTargets.size());
			const size_t gbuffer = fragmentProgram(gbufferWords);
			add(variant.GBuffer, variant.PackedGBuffer, info, drawn, gbuffer);
			if (fins)
				addFins(
					variant.FinGBuffer, variant.PackedFinGBuffer, info, finProgram(gbufferWords, gbuffer)
				);
		}
		variant.Outlines = variant.Moves && (!hookFits || !vertexWords[size_t(VertexStage::Shadow)].empty());
		if (variant.Outlines && ShadowFragmentShader != nullptr)
			add(variant.Shadow,
				variant.PackedShadow,
				VariantShadowInfo,
				{vertex[2], vertex[3]},
				engine(ShadowFragmentShader));
		if (moves) {
			if (!Temporal) Temporal = std::make_shared<TemporalResources>(*this);
			if (const SDL_GPUGraphicsPipelineCreateInfo *const rows = Temporal->RowsInfo())
				add(variant.Velocity,
					variant.PackedVelocity,
					*rows,
					{vertex[MOTION], vertex[MOTION + 1]},
					engine(rows->fragment_shader));
		}
		AddTwins(made);
		return made;
	}

	bool Renderer::Impl::InstallVariant(
		Renderer &renderer, uint64_t key, ShaderVariant &variant, ShaderBuild &build
	) {
		// All supported families or none: a partial variant would change the
		// material when it becomes transparent or appears through a portal.
		if (!build.Take(Graphics)) return false;
		PutVariant(renderer, key, std::move(variant));
		return true;
	}

	void Renderer::Impl::PutVariant(Renderer &renderer, uint64_t key, ShaderVariant variant) {
		// Replacing is the ordinary case: an author editing a `ShaderScript` bumps
		// its revision every keystroke that lands. **A frame is waited for first**,
		// because the one in flight may still draw through what is released.
		if (const auto held = ShaderVariants.find(key); held != ShaderVariants.end()) {
			(void)renderer.WaitForFrame();
			ReleaseVariant(held->second);
		}
		ShaderVariants[key] = std::move(variant);
		WarmInstalled();
		++ResourceEpoch;
	}

	void Renderer::Impl::DropShaderVariant(const core::Name &name, core::Name owner) {
		const auto found = ShaderVariants.find(ShaderVariantKey(name, owner));
		if (found == ShaderVariants.end()) {
			return;
		}

		// **Ordered after the last frame that could have bound it**, which is
		// what `WaitForFrame` in `Renderer::DropShader` is for: releasing a
		// pipeline a command buffer in flight still references is a use after
		// free inside the driver.
		ReleaseVariant(found->second);
		ShaderVariants.erase(found);
	}

	void Renderer::Impl::ReleaseShaderVariants() {
		// What the pool still makes is waited for, and released with the rest.
		ShaderTasks.reset();
		for (ShaderEditTable &edits : ShaderEditTables)
			edits.clear();
		for (auto &[key, variant] : ShaderVariants)
			ReleaseVariant(variant);
		ShaderVariants.clear();
		for (auto &[key, variant] : ContentVariants)
			ReleaseContentVariant(variant);
		ContentVariants.clear();
		ParticleVertexShader = nullptr;
		FieldVertexShader = nullptr;

		OpaqueVertexShader = nullptr;
		PackedOpaqueVertexShader = nullptr;
		ShadowFragmentShader = nullptr;
		BakeVertexShader = nullptr;
		for (auto &[key, bake] : BakePipelines)
			Graphics.Release(bake.Pipeline);
		BakePipelines.clear();
		VariantsReady = false;
	}

	TargetPipeline Renderer::Impl::VariantFor(const core::Name &shader, core::Name owner) const {
		if (!shader.IsValid() || ShaderVariants.empty()) {
			return {};
		}

		// **An unknown name draws with the engine's shader rather than not at
		// all**, which is `MeshTable::Resolve`'s rule: a shader that has not
		// arrived is the ordinary state of a world still loading, and a part
		// that vanished until it did would be a worse symptom than one drawn
		// plainly. The name being wrong rather than late is reported by
		// `ShaderLibrary`, where the world can still be asked about it.
		const auto found = ShaderVariants.find(ShaderVariantKey(shader, owner));
		if (found == ShaderVariants.end()) {
			return {};
		}

		switch (ActiveFamily) {
		case PipelineFamily::Opaque:
			// The twin for the pass's formats, see `ShaderVariant::Opaque`.
			if (!found->second.Opaque) return found->second.HdrOpaque;
			return found->second.Opaque;
		case PipelineFamily::Transparent:
			if (!found->second.Transparent) return found->second.HdrTransparent;
			return found->second.Transparent;
		case PipelineFamily::HdrOpaque:
			return found->second.HdrOpaque;
		case PipelineFamily::HdrTransparent:
			return found->second.HdrTransparent;
		case PipelineFamily::GBuffer:
			return found->second.GBuffer;
		case PipelineFamily::Shadow:
			// Only a surface that moves its vertices casts with its own pipeline.
			return found->second.Shadow;
		case PipelineFamily::Velocity:
			return found->second.Velocity;
		case PipelineFamily::Other:
		case PipelineFamily::DepthPeel:
			break;
		}
		return {};
	}

	TargetPipeline Renderer::Impl::PackedVariantFor(const core::Name &shader, core::Name owner) const {
		if (!shader.IsValid()) return {};
		const auto found = ShaderVariants.find(ShaderVariantKey(shader, owner));
		if (found == ShaderVariants.end()) return {};
		switch (ActiveFamily) {
		case PipelineFamily::Opaque:
			if (!found->second.PackedOpaque) return found->second.PackedHdrOpaque;
			return found->second.PackedOpaque;
		case PipelineFamily::Transparent:
			if (!found->second.PackedTransparent) return found->second.PackedHdrTransparent;
			return found->second.PackedTransparent;
		case PipelineFamily::HdrOpaque:
			return found->second.PackedHdrOpaque;
		case PipelineFamily::HdrTransparent:
			return found->second.PackedHdrTransparent;
		case PipelineFamily::GBuffer:
			return found->second.PackedGBuffer;
		case PipelineFamily::Shadow:
			return found->second.PackedShadow;
		case PipelineFamily::Velocity:
			return found->second.PackedVelocity;
		case PipelineFamily::Other:
		case PipelineFamily::DepthPeel:
			return {};
		}
		return {};
	}

	bool Renderer::Impl::GraphShaderCode(
		const graph::Node &node,
		ShaderStage stage,
		const ShaderSlots &slots,
		std::vector<uint8_t> &bytes,
		std::string &entryPoint
	) const {
		bytes.clear();
		entryPoint = Binary.EntryPoint;
		const std::string *source = node.Parameter(core::Name("source"));
		if (source == nullptr || source->empty()) {
			const std::string *shader = node.Parameter(core::Name("shader"));
			std::string_view shaderName = shader != nullptr ? std::string_view(*shader) : std::string_view{};
			if (shaderName.empty()) {
				const graph::NodeKindSpec *spec = graph::NodeCatalogue::Find(node.Kind);
				if (spec != nullptr) {
					shaderName = spec->DefaultShader;
				}
			}
			if (shaderName.empty()) {
				ENGINE_WARN("'{}' has no shader or GLSL source, so it records no work", node.Name.Text());
				return false;
			}
			// A registered graph shader asset wins over a staged module of the
			// same name, which is what lets published content drive a pass.
			if (const auto held = GraphShaders.find(std::string(shaderName)); held != GraphShaders.end()) {
				for (const GraphShaderModule &module : held->second) {
					if (module.Stage != stage) continue;
					std::vector<uint32_t> words(module.SpirV.size() / sizeof(uint32_t));
					std::memcpy(words.data(), module.SpirV.data(), words.size() * sizeof(uint32_t));
					if (const auto refused = AdmitShaderSlots(words, stage, slots)) {
						ENGINE_WARN("graph shader '{}' for '{}': {}", shaderName, node.Name.Text(), *refused);
						return false;
					}
					if (Binary.Form == resources::ShaderForm::Msl) {
						msl::Translation translated = msl::Translate(words);
						if (translated.Failed) {
							ENGINE_WARN(
								"graph shader '{}' cannot be translated to MSL: {}",
								shaderName,
								translated.Error
							);
							return false;
						}
						bytes.assign(translated.Source.begin(), translated.Source.end());
					} else {
						bytes = module.SpirV;
						entryPoint = module.EntryPoint;
					}
					return !bytes.empty();
				}
				ENGINE_WARN(
					"'{}' names graph shader '{}', which has no variant for this stage",
					node.Name.Text(),
					shaderName
				);
				return false;
			}
			bytes = BuiltInShaderCode(shaderName);
			if (bytes.empty()) {
				ENGINE_WARN("'{}' names shader '{}', which has no program", node.Name.Text(), shaderName);
				return false;
			}
			return true;
		}

		ShaderCompiler compiler;
		const ShaderCompilation compiled = compiler.Compile(*source, stage, node.Name.Text());
		if (compiled.Failed) {
			ENGINE_WARN("shader for '{}': {}", node.Name.Text(), compiled.Error);
			return false;
		}
		if (const auto refused = AdmitShaderSlots(compiled.SpirV, stage, slots)) {
			ENGINE_WARN("shader for '{}': {}", node.Name.Text(), *refused);
			return false;
		}

		if (Binary.Form == resources::ShaderForm::Msl) {
			msl::Translation translated = msl::Translate(compiled.SpirV);
			if (translated.Failed) {
				ENGINE_WARN(
					"shader for '{}' cannot be translated to MSL: {}", node.Name.Text(), translated.Error
				);
				return false;
			}
			bytes.assign(translated.Source.begin(), translated.Source.end());
			return true;
		}

		const auto *first = reinterpret_cast<const uint8_t *>(compiled.SpirV.data());
		bytes.assign(first, first + compiled.SpirV.size() * sizeof(uint32_t));
		return true;
	}

	SDL_GPUGraphicsPipeline *Renderer::Impl::GraphRasterFor(
		const InstalledPipeline &pipeline,
		const graph::Node &node,
		std::span<const SDL_GPUTextureFormat> formats,
		uint32_t samplers
	) {
		for (const GraphRasterPipeline &entry : GraphRasterPipelines) {
			if (entry.Pipeline == pipeline.Name && entry.Node == node.Name &&
				entry.Formats.size() == formats.size() &&
				std::equal(entry.Formats.begin(), entry.Formats.end(), formats.begin()) &&
				entry.Samplers == samplers) {
				return entry.Handle;
			}
		}

		// **Past the cache scan, so this reads zero on every frame but one.** A
		// miss compiles GLSL through shaderc and builds a device pipeline, in
		// the middle of the frame that first drew the node - tens to hundreds of
		// milliseconds, with nothing naming it. A hitch the first time a graph
		// node is used is not a mystery once it has a bar.
		ENGINE_PROFILE_CAT("compile graph pipeline", core::ProfileCategory::Render);

		SDL_GPUShader *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		std::vector<uint8_t> bytes;
		std::string entryPoint;
		SDL_GPUShader *fragment = nullptr;
		const ShaderSlots slots{.Samplers = samplers, .Uniforms = 1};
		if (GraphShaderCode(node, ShaderStage::Fragment, slots, bytes, entryPoint)) {
			SDL_GPUShaderCreateInfo shader{};
			shader.code = bytes.data();
			shader.code_size = bytes.size();
			shader.entrypoint = entryPoint.c_str();
			shader.format = Binary.Format;
			shader.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
			shader.num_samplers = slots.Samplers;
			shader.num_uniform_buffers = slots.Uniforms;
			fragment = CreateDeviceShader(Device, shader);
			if (fragment == nullptr) {
				ENGINE_WARN("fragment shader for '{}': {}", node.Name.Text(), SDL_GetError());
			}
		}

		SDL_GPUGraphicsPipeline *built = nullptr;
		if (vertex != nullptr && fragment != nullptr && !formats.empty()) {
			std::vector<SDL_GPUColorTargetDescription> targets(formats.size());
			for (size_t index = 0; index < formats.size(); ++index) {
				targets[index].format = formats[index];
			}
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets.data();
			info.target_info.num_color_targets = static_cast<uint32_t>(targets.size());
			built = SDL_CreateGPUGraphicsPipeline(Device, &info);
			if (built == nullptr) {
				ENGINE_WARN("raster pipeline for '{}': {}", node.Name.Text(), SDL_GetError());
			}
		}
		if (vertex != nullptr) {
			SDL_ReleaseGPUShader(Device, vertex);
		}
		if (fragment != nullptr) {
			SDL_ReleaseGPUShader(Device, fragment);
		}
		GraphRasterPipelines.push_back(
			{pipeline.Name, node.Name, std::vector(formats.begin(), formats.end()), samplers, {built}}
		);
		return built;
	}

	SDL_GPUComputePipeline *Renderer::Impl::GraphComputeFor(
		const InstalledPipeline &pipeline,
		const graph::Node &node,
		uint32_t samplers,
		uint32_t storage,
		uint32_t readStorage,
		uint32_t uniforms,
		uint32_t localX,
		uint32_t localY,
		uint32_t localZ
	) {
		for (const GraphComputePipeline &entry : GraphComputePipelines) {
			if (entry.Pipeline == pipeline.Name && entry.Node == node.Name && entry.Samplers == samplers &&
				entry.Storage == storage && entry.ReadStorage == readStorage && entry.Uniforms == uniforms &&
				entry.LocalX == localX && entry.LocalY == localY && entry.LocalZ == localZ) {
				return entry.Handle;
			}
		}

		// Past the cache scan, exactly as `GraphRasterFor` above. See its note.
		ENGINE_PROFILE_CAT("compile graph pipeline", core::ProfileCategory::Render);

		std::vector<uint8_t> bytes;
		std::string entryPoint;
		SDL_GPUComputePipeline *built = nullptr;
		const ShaderSlots slots{
			.Samplers = samplers,
			.StorageBuffers = readStorage,
			.Uniforms = uniforms,
			.WrittenImages = storage
		};
		if (GraphShaderCode(node, ShaderStage::Compute, slots, bytes, entryPoint)) {
			SDL_GPUComputePipelineCreateInfo info{};
			info.code = bytes.data();
			info.code_size = bytes.size();
			info.entrypoint = entryPoint.c_str();
			info.format = Binary.Format;
			info.num_samplers = samplers;
			info.num_readonly_storage_buffers = readStorage;
			info.num_readwrite_storage_textures = storage;
			info.num_uniform_buffers = uniforms;
			info.threadcount_x = localX;
			info.threadcount_y = localY;
			info.threadcount_z = localZ;
			built = CreateDeviceCompute(Device, info);
			if (built == nullptr) {
				ENGINE_WARN("compute pipeline for '{}': {}", node.Name.Text(), SDL_GetError());
			}
		}
		GraphComputePipelines.push_back(
			{pipeline.Name,
			 node.Name,
			 samplers,
			 storage,
			 readStorage,
			 uniforms,
			 localX,
			 localY,
			 localZ,
			 built}
		);
		return built;
	}

	Renderer::Impl::KeptGraphState
	Renderer::Impl::KeptAcross(const InstalledPipeline &before, const InstalledPipeline &after) {
		KeptGraphState kept;
		const std::vector<core::Name> unchanged = graph::UnchangedResources(before.Graph, after.Graph);
		std::unordered_set<uint32_t> same;
		for (const core::Name name : unchanged)
			same.insert(name.Id());

		// The weather's world passes share one baked volume and one clock, so they are
		// kept together or not at all.
		std::unordered_set<uint32_t> weather;
		bool field = false;
		bool fieldSame = true;
		for (uint32_t value = 1; value <= after.Graph.Count(); ++value) {
			const graph::Node &node = *after.Graph.Find(graph::NodeId{value});
			if (!node.Enabled || !node.Kind.Text().starts_with("weather-")) continue;
			bool writesSame = true;
			for (const graph::ResourceId written : node.Writes) {
				const core::Name name = after.Graph.FindResourceDesc(written)->Name;
				writesSame = writesSame && same.contains(name.Id());
				if (node.Scope == graph::NodeScope::World) weather.insert(name.Id());
			}
			if (node.Scope == graph::NodeScope::World) {
				field = true;
				fieldSame = fieldSame && writesSame;
			} else if (node.Kind == core::Name("weather-reconstruct")) {
				kept.WeatherHistory = writesSame;
			}
		}
		kept.WeatherField = field && fieldSame;
		kept.WeatherHistory = kept.WeatherHistory && kept.WeatherField;
		for (const core::Name name : unchanged) {
			if (weather.contains(name.Id()) && !kept.WeatherField) continue;
			for (uint32_t value = 1; value <= after.Graph.ResourceCount(); ++value) {
				const graph::ResourceDesc &desc = *after.Graph.FindResourceDesc(graph::ResourceId{value});
				if (desc.Name == name && desc.Lifetime == graph::ResourceLifetime::History)
					kept.History.push_back(name);
			}
		}
		return kept;
	}

	void Renderer::Impl::ReleaseGraphState(core::Name pipeline, const KeptGraphState &kept) {
		for (auto &slot : SceneSlots) {
			if (slot.ForwardWorking.Pipeline == pipeline) slot.ForwardWorking = {};
			if (slot.ForwardPipeline != pipeline) continue;
			slot.ForwardedTextures.clear();
			slot.ForwardPipeline = {};
			slot.Activity = {};
		}
		std::erase_if(GraphCaptureReceipts, [pipeline](const GraphCaptureReceipt &receipt) {
			return receipt.Pipeline == pipeline;
		});
		if (!kept.WeatherHistory) ForgetWeatherTemporalPipeline(pipeline);
		if (!kept.WeatherField) ForgetWeatherPipeline(pipeline);
		for (size_t index = GraphResources.Targets.size(); index > 0; index--) {
			GraphTarget &target = GraphResources.Targets[index - 1];
			if (target.Pipeline != pipeline || kept.Keeps(target.Resource)) {
				continue;
			}
			ForgetEnvironmentTexture(target.Texture);
			if (target.Texture != nullptr && Device != nullptr) {
				gpu::ReleaseTexture(Device, target.Texture);
			}
			GraphResources.Targets.erase(GraphResources.Targets.begin() + static_cast<ptrdiff_t>(index - 1));
		}
		for (size_t index = GraphResources.Buffers.size(); index > 0; index--) {
			GraphBuffer &buffer = GraphResources.Buffers[index - 1];
			if (buffer.Pipeline != pipeline || kept.Keeps(buffer.Resource)) continue;
			if (buffer.Buffer != nullptr && Device != nullptr) gpu::ReleaseBuffer(Device, buffer.Buffer);
			GraphResources.Buffers.erase(GraphResources.Buffers.begin() + static_cast<ptrdiff_t>(index - 1));
		}
		for (size_t index = GraphRasterPipelines.size(); index > 0; index--) {
			GraphRasterPipeline &entry = GraphRasterPipelines[index - 1];
			if (entry.Pipeline != pipeline) {
				continue;
			}
			if (entry.Handle != nullptr && Device != nullptr) {
				SDL_ReleaseGPUGraphicsPipeline(Device, entry.Handle);
			}
			GraphRasterPipelines.erase(GraphRasterPipelines.begin() + static_cast<ptrdiff_t>(index - 1));
		}
		for (size_t index = GraphComputePipelines.size(); index > 0; index--) {
			GraphComputePipeline &entry = GraphComputePipelines[index - 1];
			if (entry.Pipeline != pipeline) {
				continue;
			}
			if (entry.Handle != nullptr && Device != nullptr) {
				SDL_ReleaseGPUComputePipeline(Device, entry.Handle);
			}
			GraphComputePipelines.erase(GraphComputePipelines.begin() + static_cast<ptrdiff_t>(index - 1));
		}
	}

	void Renderer::Impl::ReleaseGraphPipelines() {
		for (const GraphRasterPipeline &entry : GraphRasterPipelines)
			if (entry.Handle != nullptr && Device != nullptr)
				SDL_ReleaseGPUGraphicsPipeline(Device, entry.Handle);
		for (const GraphComputePipeline &entry : GraphComputePipelines)
			if (entry.Handle != nullptr && Device != nullptr)
				SDL_ReleaseGPUComputePipeline(Device, entry.Handle);
		GraphRasterPipelines.clear();
		GraphComputePipelines.clear();
	}

	bool
	Renderer::AddGraphShader(const core::Name &name, const assets::ShaderData &data, std::string &failure) {
		if (State == nullptr || !name.IsValid()) {
			failure = "no renderer or no name";
			return false;
		}
		std::vector<Impl::GraphShaderModule> modules;
		for (const assets::ShaderVariant &variant : data.Variants) {
			Impl::GraphShaderModule module;
			if (variant.Stage == "vertex") {
				module.Stage = ShaderStage::Vertex;
			} else if (variant.Stage == "fragment") {
				module.Stage = ShaderStage::Fragment;
			} else if (variant.Stage == "compute") {
				module.Stage = ShaderStage::Compute;
			} else {
				continue;
			}
			// One module per stage: the first variant in the asset's sorted
			// order is the one a node gets.
			if (std::any_of(modules.begin(), modules.end(), [&](const auto &held) {
					return held.Stage == module.Stage;
				}))
				continue;
			// Only the SPIR-V is taken. It can be checked, and a Metal device gets
			// the engine's own translation of it: Metal source from an asset is
			// text nothing here can vouch for.
			for (const assets::ShaderPayload &payload : variant.Payloads) {
				if (payload.Backend != "spirv") continue;
				const auto *first = reinterpret_cast<const uint8_t *>(payload.Bytes.data());
				module.SpirV.assign(first, first + payload.Bytes.size());
				module.EntryPoint = payload.EntryPoint;
			}
			if (module.SpirV.empty() || module.SpirV.size() % sizeof(uint32_t) != 0) continue;
			std::vector<uint32_t> words(module.SpirV.size() / sizeof(uint32_t));
			std::memcpy(words.data(), module.SpirV.data(), module.SpirV.size());
			if (const auto refused = AdmitShaderModule(words, module.Stage, module.EntryPoint)) {
				failure = variant.Stage + " variant '" + variant.Name + "' " + *refused;
				return false;
			}
			modules.push_back(std::move(module));
		}
		if (modules.empty()) {
			failure = "no vertex, fragment or compute variant with a SPIR-V payload";
			return false;
		}
		(void)WaitForFrame();
		State->ReleaseGraphPipelines();
		State->GraphShaders[std::string(name.Text())] = std::move(modules);
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::DropGraphShader(const core::Name &name) {
		if (State == nullptr || !State->GraphShaders.contains(std::string(name.Text()))) return false;
		(void)WaitForFrame();
		State->ReleaseGraphPipelines();
		State->GraphShaders.erase(std::string(name.Text()));
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::HasGraphShader(const core::Name &name) const {
		return State != nullptr && name.IsValid() && State->GraphShaders.contains(std::string(name.Text()));
	}

	void Renderer::Impl::ReleaseAllGraphState() {
		GraphResources.WorldNames.clear();
		if (Tessellation.Plans != nullptr) gpu::ReleaseBuffer(Device, Tessellation.Plans);
		if (Tessellation.Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, Tessellation.Transfer);
		if (Tessellation.Compute != nullptr) SDL_ReleaseGPUComputePipeline(Device, Tessellation.Compute);
		Tessellation = {};
		while (!GraphResources.Targets.empty()) {
			ReleaseGraphState(GraphResources.Targets.back().Pipeline);
		}
		while (!GraphResources.Buffers.empty()) {
			ReleaseGraphState(GraphResources.Buffers.back().Pipeline);
		}
		while (!GraphRasterPipelines.empty()) {
			ReleaseGraphState(GraphRasterPipelines.back().Pipeline);
		}
		while (!GraphComputePipelines.empty()) {
			ReleaseGraphState(GraphComputePipelines.back().Pipeline);
		}
		GraphCaptureReceipts.clear();
		GraphCaptureFrames.clear();
	}

	Renderer::Renderer()
		: State(std::make_unique<Impl>()), HookBind(std::make_unique<DataFactoryHookBind>(*this)),
		  Owner(std::this_thread::get_id()) {
		(void)InstallEngineDefault(graph::DefaultPbrDocument());
		HookBind->RegisterBuiltInDataCaptureHooks();
		HookBind->RegisterBuiltInViewMutationHooks();
	}

	Renderer::~Renderer() {
		Shutdown();
	}

	DataFactoryHookBind &Renderer::Hooks() {
		return *HookBind;
	}
}
