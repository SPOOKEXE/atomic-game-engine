// Building a device pipeline, and installing an authored graph.
//
// **The two halves belong together because a graph is only accepted once every
// node in it has a backend.** `CompileRenderPipeline` refuses a document whose
// resources do not resolve or whose shaders do not build, and it refuses it at
// `SetPipeline` rather than in a frame - so the failure names the node and the
// reason instead of appearing as a black screen. `tests/Passes.cpp` is the
// suite that holds that line.

#include "DisplayColour.hpp"
#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ShaderBinary.hpp"
#include "resources/StartupCompilation.hpp"

#include <engine/core/Assert.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/capture/DataFactoryHookBind.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/scene/environment/Sunlight.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace engine::render {

	namespace {
		std::atomic_bool ForceGBufferPipelineFailureForTests = false;
#if ENGINE_ASSERTS_ENABLED
		std::atomic_bool ForceDeferredPipelineFailureForTests = false;
#endif

		using Vertex = assets::MeshVertex;
	}

	SDL_GPUShader *Renderer::Impl::LoadShader(
		std::string_view name,
		SDL_GPUShaderStage stage,
		uint32_t samplers,
		uint32_t uniformBuffers,
		uint32_t storageBuffers
	) const {
		// Staged under the owning module's name, so that two modules cannot
		// collide on a common file name like fullscreen.vert. The built-in GLSL
		// is `Engine::resources`, which is what that name is.
		//
		// The form comes from the device: the build stages a `.spv` and a `.msl`
		// for every shader, and which of them SDL will accept is what
		// `SDL_GetGPUShaderFormats` answered.
		if (Compilation) Compilation->Operation(name);
		const auto path = resources::Shader(name, Binary.Form);

		const auto code = ReadFile(path);
		if (code.empty()) {
			ENGINE_ERROR("shader not found or empty: {}", path.string());
			return nullptr;
		}

		SDL_GPUShaderCreateInfo info{};
		info.code = code.data();
		info.code_size = code.size();
		info.entrypoint = Binary.EntryPoint;
		info.format = Binary.Format;
		info.stage = stage;
		info.num_samplers = samplers;
		info.num_uniform_buffers = uniformBuffers;
		info.num_storage_buffers = storageBuffers;

		SDL_GPUShader *shader = SDL_CreateGPUShader(Device, &info);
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
		uint32_t threadsY
	) const {
		if (Compilation) Compilation->Operation(name);
		const auto path = resources::Shader(name, Binary.Form);
		const auto code = ReadFile(path);
		if (code.empty()) {
			ENGINE_ERROR("shader not found or empty: {}", path.string());
			return nullptr;
		}

		SDL_GPUComputePipelineCreateInfo info{};
		info.code = code.data();
		info.code_size = code.size();
		info.entrypoint = Binary.EntryPoint;
		info.format = Binary.Format;
		info.num_samplers = samplers;
		info.num_readonly_storage_buffers = readStorageBuffers;
		info.num_readwrite_storage_textures = writeStorageTextures;
		info.num_readwrite_storage_buffers = writeStorageBuffers;
		info.num_uniform_buffers = 1;
		info.threadcount_x = threadsX;
		info.threadcount_y = threadsY;
		info.threadcount_z = 1;

		SDL_GPUComputePipeline *pipeline = SDL_CreateGPUComputePipeline(Device, &info);
		if (!pipeline) {
			ENGINE_ERROR("SDL_CreateGPUComputePipeline failed for {}: {}", name, SDL_GetError());
		}
		return pipeline;
	}

	bool Renderer::Impl::DeferPipeline(
		SDL_GPUGraphicsPipeline *&slot,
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

	bool Renderer::Impl::DeferredPipelineReady(SDL_GPUGraphicsPipeline *const &slot) const {
		if (slot) return true;
		return std::any_of(DeferredPipelines.begin(), DeferredPipelines.end(), [&](const auto &pending) {
			return !pending.TwoSided && pending.Slot == &slot;
		});
	}

	SDL_GPUGraphicsPipeline *Renderer::Impl::CreateDeferredPipeline(DeferredPipeline &pending) {
		if (pending.Attempted) return pending.Pipeline;
		pending.Attempted = true;
		ENGINE_PROFILE_CAT("renderer.create deferred pipeline", core::ProfileCategory::Render);
		pending.Info.vertex_input_state.vertex_buffer_descriptions = pending.Buffers.data();
		pending.Info.vertex_input_state.vertex_attributes = pending.Attributes.data();
		pending.Info.target_info.color_target_descriptions = pending.Targets.data();
#if ENGINE_ASSERTS_ENABLED
		if (ForceDeferredPipelineFailureForTests.load(std::memory_order_relaxed)) {
			SDL_SetError("deferred pipeline refusal forced for test");
		} else
#endif
		{
			pending.Pipeline = SDL_CreateGPUGraphicsPipeline(Device, &pending.Info);
		}
		if (pending.Pipeline) {
			core::Metrics::Count("render.pipeline.deferred.creates", 1);
		} else {
			core::Metrics::Count("render.pipeline.deferred.failures", 1);
			if (pending.Optional)
				ENGINE_WARN("{} pipeline unavailable: {}", pending.Name, SDL_GetError());
			else
				ENGINE_ERROR("{} pipeline unavailable: {}", pending.Name, SDL_GetError());
		}
		return pending.Pipeline;
	}

	SDL_GPUGraphicsPipeline *Renderer::Impl::EnsureDeferredPipeline(SDL_GPUGraphicsPipeline *&slot) {
		if (slot) return slot;
		for (auto &pending : DeferredPipelines)
			if (!pending.TwoSided && pending.Slot == &slot) return slot = CreateDeferredPipeline(pending);
		return nullptr;
	}

	SDL_GPUGraphicsPipeline *Renderer::Impl::TwoSidedFor(SDL_GPUGraphicsPipeline *culled) {
		for (auto &pending : DeferredPipelines)
			if (pending.TwoSided && *pending.Slot == culled) return CreateDeferredPipeline(pending);
		return nullptr;
	}

	bool Renderer::Impl::CreatePipelines(SDL_GPUTextureFormat swapchainFormat) {
		ENGINE_PROFILE_CAT("Renderer startup pipelines", core::ProfileCategory::Render);
		enum class ShaderGroup {
			Modules,
			Opaque,
			Wireframe,
			Deferred,
			Shadow,
			Transparent,
			PackedMesh,
			Particle,
			ParticleField,
			Ribbon,
			Image,
			Overlay,
			VisibilityCompute,
			ParticleCompute,
			EnvironmentCompute,
			WeatherCompute
		};
		struct Group {
			ShaderGroup Id;
			bool Enabled;
		};
		const auto groups = std::to_array<Group>({
			{ShaderGroup::Modules, true},
			{ShaderGroup::Opaque, true},
			{ShaderGroup::Wireframe, true},
			{ShaderGroup::Deferred, true},
			{ShaderGroup::Shadow, true},
			{ShaderGroup::Transparent, true},
			{ShaderGroup::PackedMesh, true},
			{ShaderGroup::Particle, true},
			{ShaderGroup::ParticleField, true},
			{ShaderGroup::Ribbon, true},
			{ShaderGroup::Image, true},
			{ShaderGroup::Overlay, true},
			{ShaderGroup::VisibilityCompute, Caps.HasCompute},
			{ShaderGroup::ParticleCompute, Caps.HasCompute},
			{ShaderGroup::EnvironmentCompute, Caps.HasCompute},
			{ShaderGroup::WeatherCompute, Caps.HasCompute},
		});
		if (Compilation)
			Compilation->Plan(std::count_if(std::begin(groups), std::end(groups), [](auto group) {
				return group.Enabled;
			}));
		const auto beginGroup = [&](ShaderGroup id) {
			if (!Compilation) return;
			const auto group = std::find_if(std::begin(groups), std::end(groups), [&](auto planned) {
				return planned.Id == id;
			});
			if (group != std::end(groups) && group->Enabled) Compilation->BeginGroup();
		};

		std::vector<SDL_GPUShader *> temporaryShaders;
		temporaryShaders.reserve(64);
		StartupShaders = &temporaryShaders;
		struct ShaderCleanup {
			Impl &State;
			std::vector<SDL_GPUShader *> &Shaders;
			~ShaderCleanup() {
				State.StartupShaders = nullptr;
				for (auto *shader : Shaders)
					SDL_ReleaseGPUShader(State.Device, shader);
			}
		} cleanup{*this, temporaryShaders};
		const auto releaseShader = [&](SDL_GPUDevice *device, SDL_GPUShader *shader) {
			if (!shader) return;
			std::erase(temporaryShaders, shader);
			SDL_ReleaseGPUShader(device, shader);
		};
		const auto graphics = [&](std::string_view name, const SDL_GPUGraphicsPipelineCreateInfo *info) {
			if (Compilation) Compilation->Operation(name);
			return SDL_CreateGPUGraphicsPipeline(Device, info);
		};

		beginGroup(ShaderGroup::Modules);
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
			SURFACE_FRAGMENT_SAMPLERS,
			3
		);

		SDL_GPUShader *shadowVertex = LoadShader("shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
		SDL_GPUShader *packedShadowVertex =
			LoadShader("packed-shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
		SDL_GPUShader *shadowFragment = LoadShader("shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		SDL_GPUShader *bakeVertex = LoadShader("bake.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 5);
		SDL_GPUShader *overlayVertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		SDL_GPUShader *imageFragment = LoadShader("image.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		SDL_GPUShader *overlayFragment = LoadShader("overlay.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0);
		SDL_GPUShader *gbufferFragment = LoadShader("gbuffer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 11, 1);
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
			LoadShader("deferred-lighting.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 9, 4);
		SDL_GPUShader *skyFragment = LoadShader("sky.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
		SDL_GPUShader *weatherFallbackFragment =
			LoadShader("weather-fallback.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 9, 2);
		SDL_GPUShader *volumeFragment = LoadShader("volume.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 4, 1);
		SDL_GPUShader *bloomFragment = LoadShader("bloom.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		SDL_GPUShader *depthOfFieldFragment = LoadShader("dof.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		SDL_GPUShader *godRaysFragment = LoadShader("god-rays.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		SDL_GPUShader *tonemapFragment = LoadShader("tonemap.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
		// Scene colour, linear depth, both mouths' cube strips and the lens table.
		SDL_GPUShader *wormholeFragment = LoadShader("wormhole.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 9, 1);
		// Scene colour, linear depth and the far mouth's cube strip.
		SDL_GPUShader *wormholeAmbientFragment =
			LoadShader("wormhole-ambient.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
		for (auto *shader :
			 {opaqueVertex,
			  packedOpaqueVertex,
			  opaqueFragment,
			  shadowVertex,
			  packedShadowVertex,
			  shadowFragment,
			  bakeVertex,
			  gbufferFragment,
			  depthPeelFragment}) {
			if (!shader) continue;
			if (std::find(PipelineShaders.begin(), PipelineShaders.end(), shader) == PipelineShaders.end())
				PipelineShaders.push_back(shader);
			std::erase(temporaryShaders, shader);
		}

		if (!opaqueVertex || !packedOpaqueVertex || !opaqueFragment || !shadowVertex || !packedShadowVertex ||
			!shadowFragment || !overlayVertex || !imageFragment || !overlayFragment || !gbufferFragment ||
			!depthPeelFragment || !depthLinearFragment || !cameraMotionFragment || !ssaoFragment ||
			!ssaoUpsampleFragment || !packChannelsFragment || !deferredLightingFragment || !skyFragment ||
			!volumeFragment || !bloomFragment || !depthOfFieldFragment || !godRaysFragment ||
			!tonemapFragment) {
			return false;
		}

		beginGroup(ShaderGroup::Opaque);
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
		opaque.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
		opaque.target_info.color_target_descriptions = &opaqueTarget;
		opaque.target_info.num_color_targets = 1;
		opaque.target_info.depth_stencil_format = DepthFormat;
		opaque.target_info.has_depth_stencil_target = true;

		OpaquePipeline = graphics("OpaquePipeline", &opaque);
		// A surface's part is drawn from inside when the camera stands in it,
		// which a pane with thickness allows. Culled, its far face vanishes and
		// the world behind the pane shows through the hole.
		const auto twoSided = [this](
								  SDL_GPUGraphicsPipeline *&culled, SDL_GPUGraphicsPipelineCreateInfo info
							  ) {
			if (!DeferredPipelineReady(culled) || info.rasterizer_state.cull_mode == SDL_GPU_CULLMODE_NONE)
				return;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			DeferPipeline(culled, info, "two-sided surface", true, true);
		};
		twoSided(OpaquePipeline, opaque);
		if (!OpaquePipeline) {
			ENGINE_ERROR("opaque pipeline: {}", SDL_GetError());
		}
		SDL_GPUColorTargetDescription forwardTarget{};
		forwardTarget.format = SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
		SDL_GPUGraphicsPipelineCreateInfo forward = opaque;
		forward.target_info.color_target_descriptions = &forwardTarget;
		ForwardPipeline = graphics("ForwardPipeline", &forward);
		twoSided(ForwardPipeline, forward);
		if (ForwardPipeline == nullptr) {
			ENGINE_ERROR("forward pipeline: {}", SDL_GetError());
		}

		beginGroup(ShaderGroup::Wireframe);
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

		beginGroup(ShaderGroup::Deferred);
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
			HdrOpaquePipeline = graphics("HdrOpaquePipeline", &hdrOpaque);
			twoSided(HdrOpaquePipeline, hdrOpaque);
			hdrOpaque.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
			hdrOpaque.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			DeferPipeline(HdrWireframeOpaquePipeline, hdrOpaque, "wireframe HDR opaque", false, true);
		}

		SDL_GPUColorTargetDescription gbufferTargets[8]{};
		gbufferTargets[0].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
		gbufferTargets[1].format = SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
		gbufferTargets[2].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		gbufferTargets[3].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		gbufferTargets[4].format = SDL_GPU_TEXTUREFORMAT_R32_UINT;
		gbufferTargets[5].format = SDL_GPU_TEXTUREFORMAT_R32_UINT;
		gbufferTargets[6].format = SDL_GPU_TEXTUREFORMAT_R32_UINT;
		gbufferTargets[7].format = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;

		std::copy(std::begin(gbufferTargets), std::end(gbufferTargets), VariantGBufferTargets.begin());
		SDL_GPUGraphicsPipelineCreateInfo gbuffer = opaque;
		gbuffer.fragment_shader = gbufferFragment;
		gbuffer.target_info.color_target_descriptions = gbufferTargets;
		gbuffer.target_info.num_color_targets = 8;
		if (pbrFormatsSupported) {
			const bool forceFailure = ForceGBufferPipelineFailureForTests.load(std::memory_order_relaxed);
			if (forceFailure) {
				ENGINE_INFO("gbuffer pipeline probe forced unavailable for test");
			} else {
				GBufferPipeline = graphics("GBufferPipeline", &gbuffer);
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
			GBufferTransparentPipeline = graphics("GBufferTransparentPipeline", &transparentGBuffer);
			if (GBufferTransparentPipeline == nullptr)
				ENGINE_ERROR("transparent G-buffer pipeline: {}", SDL_GetError());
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
			DepthPeelPipeline = graphics("DepthPeelPipeline", &depthPeel);
			twoSided(DepthPeelPipeline, depthPeel);
			if (DepthPeelPipeline == nullptr) {
				ENGINE_ERROR("depth peel pipeline: {}", SDL_GetError());
			}
		}

		const auto fullscreen =
			[&](std::string_view name, SDL_GPUShader *fragment, SDL_GPUTextureFormat format) {
				SDL_GPUColorTargetDescription target{};
				target.format = format;

				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = overlayVertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				return graphics(name, &info);
			};

		if (pbrSupported) {
			DepthLinearPipeline =
				fullscreen("DepthLinearPipeline", depthLinearFragment, SDL_GPU_TEXTUREFORMAT_R32_FLOAT);
			DepthValidityPipeline =
				fullscreen("DepthValidityPipeline", depthLinearFragment, SDL_GPU_TEXTUREFORMAT_R8_UNORM);
			CameraMotionPipeline =
				fullscreen("CameraMotionPipeline", cameraMotionFragment, SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT);
			SsaoPipeline = fullscreen("SsaoPipeline", ssaoFragment, SDL_GPU_TEXTUREFORMAT_R8_UNORM);
			SsaoUpsamplePipeline =
				fullscreen("SsaoUpsamplePipeline", ssaoUpsampleFragment, SDL_GPU_TEXTUREFORMAT_R8_UNORM);
			if (packChannelsSupported)
				PackChannelsPipeline = fullscreen(
					"PackChannelsPipeline", packChannelsFragment, SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT
				);
			DeferredLightingPipeline = fullscreen(
				"DeferredLightingPipeline", deferredLightingFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			SkyPipeline = fullscreen("SkyPipeline", skyFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
			if (weatherFallbackFragment)
				WeatherFallbackPipeline = fullscreen(
					"WeatherFallbackPipeline",
					weatherFallbackFragment,
					SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
				);
			VolumePipeline =
				fullscreen("VolumePipeline", volumeFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
			BloomPipeline =
				fullscreen("BloomPipeline", bloomFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
			DepthOfFieldPipeline = fullscreen(
				"DepthOfFieldPipeline", depthOfFieldFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			GodRaysPipeline =
				fullscreen("GodRaysPipeline", godRaysFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
			TonemapPipeline = fullscreen("TonemapPipeline", tonemapFragment, swapchainFormat);
			if (wormholeFragment) {
				WormholePipeline = fullscreen(
					"WormholePipeline", wormholeFragment, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
				);
			}
			if (WormholePipeline == nullptr) ENGINE_ERROR("wormhole pipeline: {}", SDL_GetError());
			if (wormholeAmbientFragment) {
				WormholeAmbientPipeline = fullscreen(
					"WormholeAmbientPipeline",
					wormholeAmbientFragment,
					SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
				);
			}
			if (WormholeAmbientPipeline == nullptr)
				ENGINE_ERROR("wormhole ambient pipeline: {}", SDL_GetError());
			if (DepthLinearPipeline == nullptr || DepthValidityPipeline == nullptr ||
				CameraMotionPipeline == nullptr || SsaoPipeline == nullptr ||
				SsaoUpsamplePipeline == nullptr || DeferredLightingPipeline == nullptr ||
				SkyPipeline == nullptr || VolumePipeline == nullptr || BloomPipeline == nullptr ||
				DepthOfFieldPipeline == nullptr || GodRaysPipeline == nullptr || TonemapPipeline == nullptr) {
				ENGINE_ERROR("default PBR fullscreen pipeline: {}", SDL_GetError());
			}
		}

		beginGroup(ShaderGroup::Shadow);
		// --- shadow ---------------------------------------------------------
		//
		// The opaque pipeline with **no colour target at all** and the other
		// face culled. Front-face culling is the classic trick: rendering back
		// faces into the map moves the recorded depth to the far side of each
		// object, which pushes self-shadowing acne behind the surface that would
		// have shown it. It costs a little peter-panning on thin geometry, which
		// the slope-scaled bias in the fragment shader is sized against.
		SDL_GPUGraphicsPipelineCreateInfo shadow = opaque;
		shadow.vertex_shader = shadowVertex;
		shadow.fragment_shader = shadowFragment;
		shadow.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_FRONT;
		// Depth clamp rather than clip: an eye-focused sun map starts its depth
		// range near the eye, and a caster closer to the sun than that must
		// still land in the map at depth zero instead of vanishing.
		shadow.rasterizer_state.enable_depth_clip = false;
		shadow.target_info.color_target_descriptions = nullptr;
		shadow.target_info.num_color_targets = 0;

		ShadowPipeline = graphics("ShadowPipeline", &shadow);
		// The rain map draws both faces: there is no acne to hide in it, and a
		// one-sided sheet or floor must still shelter what is under it.
		SDL_GPUGraphicsPipelineCreateInfo rainCaster = shadow;
		rainCaster.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		RainCasterPipeline = graphics("RainCasterPipeline", &rainCaster);
		if (!ShadowPipeline) {
			ENGINE_ERROR("shadow pipeline: {}", SDL_GetError());
		}

		beginGroup(ShaderGroup::Transparent);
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

		TransparentPipeline = graphics("TransparentPipeline", &transparent);
		if (!TransparentPipeline) {
			ENGINE_ERROR("transparent pipeline: {}", SDL_GetError());
		}
		if (hdrSupported) {
			SDL_GPUColorTargetDescription hdrBlended = blendedTarget;
			hdrBlended.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo hdrTransparent = transparent;
			hdrTransparent.target_info.color_target_descriptions = &hdrBlended;
			HdrTransparentPipeline = graphics("HdrTransparentPipeline", &hdrTransparent);
			hdrTransparent.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
			DeferPipeline(
				HdrWireframeTransparentPipeline, hdrTransparent, "wireframe HDR transparent", false, true
			);
			if (HdrOpaquePipeline == nullptr || HdrTransparentPipeline == nullptr) {
				ENGINE_ERROR("HDR scene pipeline: {}", SDL_GetError());
			}
		}

		// **The grid, which is the transparent state with no vertex input and
		// no depth test.** It blends like a transparent surface and writes no
		// depth, but draws over every opaque part. `grid.frag` carries why.
		{
			SDL_GPUShader *gridFragment = LoadShader("grid.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1);
			if (gridFragment == nullptr) {
				ENGINE_WARN("ground grid unavailable: {}", SDL_GetError());
			} else {
				SDL_GPUGraphicsPipelineCreateInfo grid = transparent;
				grid.vertex_shader = overlayVertex;
				grid.fragment_shader = gridFragment;
				grid.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

				// No vertex buffer: the triangle is three indices, exactly as
				// every other fullscreen pass in this file draws it.
				grid.vertex_input_state = SDL_GPUVertexInputState{};
				grid.depth_stencil_state.enable_depth_test = false;
				grid.depth_stencil_state.enable_depth_write = false;

				GridPipeline = graphics("GridPipeline", &grid);
				if (GridPipeline == nullptr) {
					ENGINE_WARN("ground grid pipeline unavailable: {}", SDL_GetError());
				}
				if (hdrSupported) {
					SDL_GPUColorTargetDescription hdrGridTarget = blendedTarget;
					hdrGridTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
					grid.target_info.color_target_descriptions = &hdrGridTarget;
					HdrGridPipeline = graphics("HdrGridPipeline", &grid);
					if (HdrGridPipeline == nullptr) {
						ENGINE_WARN("HDR ground grid pipeline unavailable: {}", SDL_GetError());
					}
				}
				releaseShader(Device, gridFragment);
			}
		}

		// Grid-only tails blend into a new image without copying their input first.
		if (hdrSupported) {
			auto *fragment = LoadShader("grid-composite.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
			if (fragment != nullptr) {
				SDL_GPUColorTargetDescription target{};
				target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo composite = transparent;
				composite.vertex_shader = overlayVertex;
				composite.fragment_shader = fragment;
				composite.vertex_input_state = {};
				composite.depth_stencil_state = {};
				composite.target_info.has_depth_stencil_target = false;
				composite.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
				composite.target_info.color_target_descriptions = &target;
				HdrGridCompositePipeline = graphics("HdrGridCompositePipeline", &composite);
				releaseShader(Device, fragment);
			}
		}

		// The wireframe twin, for `WireframeOpaquePipeline`'s own reason.
		// Culling is already off on `transparent`, so only the fill mode
		// changes.
		SDL_GPUGraphicsPipelineCreateInfo wireframeTransparent = transparent;
		wireframeTransparent.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
		DeferPipeline(
			WireframeTransparentPipeline, wireframeTransparent, "wireframe transparent", false, true
		);

		beginGroup(ShaderGroup::PackedMesh);
		const auto packedPipeline = [&](SDL_GPUGraphicsPipeline *&slot,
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

		beginGroup(ShaderGroup::Particle);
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
		SDL_GPUShader *particleFragment = LoadShader("particle.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 3);

		if (particleVertex != nullptr && particleFragment != nullptr) {
			const SDL_GPUVertexBufferDescription particleBuffers[] = {
				{0, sizeof(effects::ParticleInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
			};

			// **Three of the four are unsigned integers rather than floats**,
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
				{4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Slot)},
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
			particle.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
			particle.target_info.color_target_descriptions = &particleTarget;
			particle.target_info.num_color_targets = 1;
			particle.target_info.depth_stencil_format = DepthFormat;
			particle.target_info.has_depth_stencil_target = true;

			ParticlePipeline = graphics("ParticlePipeline", &particle);
			if (ParticlePipeline == nullptr) {
				ENGINE_ERROR("particle pipeline: {}", SDL_GetError());
			}

			// The additive twin. **One destination factor apart**, and that one
			// factor is what makes the blend commutative and therefore
			// order-independent - which is why an additive emitter needs no sort.
			SDL_GPUColorTargetDescription additiveTarget = particleTarget;
			additiveTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			additiveTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;

			SDL_GPUGraphicsPipelineCreateInfo additive = particle;
			additive.target_info.color_target_descriptions = &additiveTarget;

			AdditiveParticlePipeline = graphics("AdditiveParticlePipeline", &additive);
			if (AdditiveParticlePipeline == nullptr) {
				ENGINE_ERROR("additive particle pipeline: {}", SDL_GetError());
			}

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
			HdrParticlePipeline = graphics("HdrParticlePipeline", &particle);
			HdrAdditiveParticlePipeline = graphics("HdrAdditiveParticlePipeline", &additive);

			releaseShader(Device, particleFragment);
		} else {
			releaseShader(Device, particleVertex);
			releaseShader(Device, particleFragment);
		}

		beginGroup(ShaderGroup::ParticleField);
		// The analytical field uses its simulation row as the vertex stream. It
		// deliberately has a separate vertex program: allocating the ordinary
		// particle instance stream as well would double the 50M preset's memory.
		auto *fieldVertex = LoadShader("gpu-particle-field.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		auto *fieldFragment = LoadShader("gpu-particle-field.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 3);
		if (fieldVertex != nullptr && fieldFragment != nullptr) {
			const SDL_GPUVertexBufferDescription buffers[] = {
				{0, sizeof(glm::vec4) * 2, SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
			};
			const SDL_GPUVertexAttribute attributes[] = {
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
			field.vertex_input_state.vertex_attributes = attributes;
			field.vertex_input_state.num_vertex_attributes = 2;
			field.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			field.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			field.depth_stencil_state.enable_depth_test = true;
			field.depth_stencil_state.enable_depth_write = false;
			field.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
			field.target_info.color_target_descriptions = &colour;
			field.target_info.num_color_targets = 1;
			field.target_info.depth_stencil_format = DepthFormat;
			field.target_info.has_depth_stencil_target = true;
			GpuParticleFieldPipeline = graphics("GpuParticleFieldPipeline", &field);
			// Kept for content hook variants, as the particle description is.
			std::copy_n(buffers, 1, ContentFieldBuffers);
			std::copy_n(attributes, 2, ContentFieldAttributes);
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
			fieldVertex = nullptr;
			colour.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			HdrGpuParticleFieldPipeline = graphics("HdrGpuParticleFieldPipeline", &field);
			if (GpuParticleFieldPipeline == nullptr || HdrGpuParticleFieldPipeline == nullptr) {
				ENGINE_WARN("GPU particle field pipeline unavailable: {}", SDL_GetError());
			}
		}
		if (fieldVertex != nullptr) releaseShader(Device, fieldVertex);
		if (fieldFragment != nullptr) releaseShader(Device, fieldFragment);

		beginGroup(ShaderGroup::Ribbon);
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
			ribbon.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
			ribbon.target_info.color_target_descriptions = &ribbonTarget;
			ribbon.target_info.num_color_targets = 1;
			ribbon.target_info.depth_stencil_format = DepthFormat;
			ribbon.target_info.has_depth_stencil_target = true;

			RibbonPipeline = graphics("RibbonPipeline", &ribbon);
			if (RibbonPipeline == nullptr) {
				ENGINE_ERROR("ribbon pipeline: {}", SDL_GetError());
			}

			SDL_GPUColorTargetDescription additiveRibbon = ribbonTarget;
			additiveRibbon.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			additiveRibbon.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;

			SDL_GPUGraphicsPipelineCreateInfo additive = ribbon;
			additive.target_info.color_target_descriptions = &additiveRibbon;

			AdditiveRibbonPipeline = graphics("AdditiveRibbonPipeline", &additive);
			if (AdditiveRibbonPipeline == nullptr) {
				ENGINE_ERROR("additive ribbon pipeline: {}", SDL_GetError());
			}

			ribbonTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			additiveRibbon.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			HdrRibbonPipeline = graphics("HdrRibbonPipeline", &ribbon);
			HdrAdditiveRibbonPipeline = graphics("HdrAdditiveRibbonPipeline", &additive);

			releaseShader(Device, ribbonVertex);
			releaseShader(Device, ribbonFragment);
		}

		beginGroup(ShaderGroup::Image);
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

		ImagePipeline = graphics("ImagePipeline", &image);
		if (!ImagePipeline) {
			ENGINE_ERROR("image pipeline: {}", SDL_GetError());
		}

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

		beginGroup(ShaderGroup::Overlay);
		SDL_GPUGraphicsPipelineCreateInfo overlay{};
		overlay.vertex_shader = overlayVertex;
		overlay.fragment_shader = overlayFragment;
		overlay.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		overlay.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		overlay.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		// No depth: the overlay is on top of everything by definition.
		overlay.target_info.color_target_descriptions = &overlayTarget;
		overlay.target_info.num_color_targets = 1;

		OverlayPipeline = graphics("OverlayPipeline", &overlay);
		if (!OverlayPipeline) {
			ENGINE_ERROR("overlay pipeline: {}", SDL_GetError());
		}

		// Deferred states retain their shared shader stages until shutdown.
		// Stages used only by eager pipelines can be released now.
		releaseShader(Device, depthLinearFragment);
		releaseShader(Device, cameraMotionFragment);
		releaseShader(Device, ssaoFragment);
		releaseShader(Device, ssaoUpsampleFragment);
		releaseShader(Device, packChannelsFragment);
		releaseShader(Device, deferredLightingFragment);
		releaseShader(Device, skyFragment);
		if (weatherFallbackFragment) releaseShader(Device, weatherFallbackFragment);
		releaseShader(Device, volumeFragment);
		releaseShader(Device, bloomFragment);
		releaseShader(Device, depthOfFieldFragment);
		releaseShader(Device, godRaysFragment);
		releaseShader(Device, tonemapFragment);
		if (wormholeFragment) releaseShader(Device, wormholeFragment);
		if (wormholeAmbientFragment) releaseShader(Device, wormholeAmbientFragment);
		releaseShader(Device, overlayVertex);
		releaseShader(Device, imageFragment);
		releaseShader(Device, overlayFragment);

		// The occlusion culling compute set. Not in the conjunction below for
		// the particle pipelines' reason: a build these failed on still draws a
		// world, and the validation path refuses `culling = "occlusion"`
		// documents with the failure named rather than the client dying here.
		if (Caps.HasCompute) {
			beginGroup(ShaderGroup::VisibilityCompute);
			Lod.Select = LoadComputePipeline("lod-select.comp", 0, 2, 0, 1, 64, 1);
			Occlusion.Seed = LoadComputePipeline("hzb-seed.comp", 1, 0, 1, 0, 8, 8);
			Occlusion.Reduce = LoadComputePipeline("hzb-reduce.comp", 1, 0, 1, 0, 8, 8);
			Occlusion.Cull = LoadComputePipeline("occlusion-cull.comp", PYRAMID_LEVEL_LIMIT, 2, 0, 2, 64, 1);
			Occlusion.Args = LoadComputePipeline("occlusion-args.comp", 0, 2, 0, 1, 64, 1);

			// The particle simulation. Emission reads the resident work and parameter
			// tables, then writes newborn state and per-emitter counters. Integration
			// reads those plus curves and portal panes, then writes the state pool and
			// instance stream. The scatter updates changed parameter or curve rows.
			beginGroup(ShaderGroup::ParticleCompute);
			ParticleStep = LoadComputePipeline("particle-step.comp", 0, 4, 0, 2, 64, 1);
			ParticleEmit = LoadComputePipeline("particle-emission.comp", 0, 2, 0, 2, 64, 1);
			ParticleScatter = LoadComputePipeline("particle-scatter.comp", 0, 1, 0, 1, 64, 1);
			GpuParticleFieldStep = LoadComputePipeline("gpu-particle-field.comp", 1, 2, 0, 2, 256, 1);
			beginGroup(ShaderGroup::EnvironmentCompute);
			EnvironmentSkyCompute = LoadComputePipeline("environment.comp", 6, 0, 1, 0, 8, 8);
			EnvironmentCloudCompute = LoadComputePipeline("environment-clouds.comp", 1, 0, 1, 0, 8, 8);
			beginGroup(ShaderGroup::WeatherCompute);
			WeatherClockCompute = LoadComputePipeline("weather-clock.comp", 0, 0, 0, 1, 1, 1);
			WeatherFieldCompute = LoadComputePipeline("weather-generate.comp", 0, 2, 0, 1, 64, 1);
			WeatherSummaryCompute = LoadComputePipeline("weather-summary.comp", 0, 3, 0, 1, 64, 1);
			WeatherRaysCompute = LoadComputePipeline("weather-clouds.comp", 6, 5, 2, 0, 8, 8);
			WeatherBakeCompute = LoadComputePipeline("weather-bake.comp", 0, 5, 1, 0, 8, 8);
			WeatherDetailCompute = LoadComputePipeline("weather-detail.comp", 1, 0, 1, 0, 8, 8);
			WeatherTemporalCompute = LoadComputePipeline("weather-temporal.comp", 4, 0, 1, 0, 8, 8);
			WeatherReconstructCompute = LoadComputePipeline("weather-reconstruct.comp", 4, 0, 1, 0, 8, 8);
			WeatherEvolutionCompute = LoadComputePipeline("weather-evolve.comp", 0, 7, 0, 6, 64, 1);
			WeatherPrecipitationCompute = LoadComputePipeline("weather-precipitation.comp", 0, 4, 0, 1, 64, 1);
		}

		// **The particle pipelines are deliberately not in this conjunction.** A
		// build whose particle shaders failed to compile still draws a world, and
		// failing initialisation over an effect would take the whole client down
		// for something a scene may not even use. `DrawParticles` checks for null
		// and draws nothing, with the error already in the log above.
		// Environment and weather compute are optional too: the sky handler uses
		// the fragment approximation when those products cannot be published.
		const bool ready =
			OpaquePipeline != nullptr && ForwardPipeline != nullptr && TransparentPipeline != nullptr &&
			DeferredPipelineReady(PackedOpaquePipeline) && DeferredPipelineReady(PackedForwardPipeline) &&
			DeferredPipelineReady(PackedTransparentPipeline) &&
			DeferredPipelineReady(PackedMeshShadowPipeline) &&
			(!hdrSupported || (HdrOpaquePipeline != nullptr && HdrTransparentPipeline != nullptr)) &&
			ShadowPipeline != nullptr && ImagePipeline != nullptr && OverlayPipeline != nullptr &&
			(!pbrSupported || (GBufferPipeline != nullptr && GBufferTransparentPipeline != nullptr &&
							   DepthPeelPipeline != nullptr && DepthLinearPipeline != nullptr &&
							   DepthValidityPipeline != nullptr && CameraMotionPipeline != nullptr &&
							   SsaoPipeline != nullptr && SsaoUpsamplePipeline != nullptr &&
							   DeferredLightingPipeline != nullptr && SkyPipeline != nullptr &&
							   VolumePipeline != nullptr && TonemapPipeline != nullptr)) &&
			(!Caps.HasCompute || Lod.Select != nullptr);
		if (ready && Compilation) Compilation->Complete();
		return ready;
	}

	// The transparent layer's three particle pipelines over one fragment
	// stage: nearest depth, blended colour and additive colour. The engine's
	// program and every `Content` hook's share these descriptions.
	std::array<SDL_GPUGraphicsPipeline *, 3>
	Renderer::Impl::ParticleLayerPipelines(SDL_GPUShader *vertex, SDL_GPUShader *fragment) const {
		const SDL_GPUVertexBufferDescription particleBuffers[] = {
			{0, sizeof(effects::ParticleInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
		};
		const SDL_GPUVertexAttribute particleAttributes[] = {
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(effects::ParticleInstance, Position)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Size)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, RotationAndCell)},
			{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Colour)},
			{4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Slot)},
		};
		SDL_GPUColorTargetDescription particleTarget{};
		particleTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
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
		particle.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
		particle.target_info.color_target_descriptions = &particleTarget;
		particle.target_info.num_color_targets = 1;
		particle.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
		particle.target_info.has_depth_stencil_target = true;
		auto *particleNearest = SDL_CreateGPUGraphicsPipeline(Device, &particle);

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
		auto *particleColour = particleNearest ? SDL_CreateGPUGraphicsPipeline(Device, &particle) : nullptr;
		particleTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		particleTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		auto *particleAdditive = particleColour ? SDL_CreateGPUGraphicsPipeline(Device, &particle) : nullptr;

		return {particleNearest, particleColour, particleAdditive};
	}

	bool Renderer::Impl::EnsureTransparentLayer() {
		if (TransparentLayerPipeline && TransparentLayerColourPipeline && PackedTransparentLayerPipeline &&
			PackedTransparentLayerColourPipeline && ParticleLayerPipeline && ParticleLayerColourPipeline &&
			AdditiveParticleLayerColourPipeline && RibbonLayerPipeline && RibbonLayerColourPipeline &&
			AdditiveRibbonLayerColourPipeline)
			return true;
		auto *fragment = LoadShader("transparent-layer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 16, 4);
		auto *particleVertex = LoadShader("particle.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		auto *particleFragment = LoadShader("particle-layer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 4);
		auto *ribbonVertex = LoadShader("ribbon.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		auto *ribbonFragment = LoadShader("ribbon-layer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 2);
		if (!fragment || !particleVertex || !particleFragment || !ribbonVertex || !ribbonFragment) {
			for (auto *shader : {fragment, particleVertex, particleFragment, ribbonVertex, ribbonFragment})
				if (shader) SDL_ReleaseGPUShader(Device, shader);
			return false;
		}
		auto info = VariantOpaqueInfo;
		info.vertex_shader = OpaqueVertexShader;
		info.fragment_shader = fragment;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		SDL_GPUColorTargetDescription targets[1]{};
		targets[0].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		info.target_info.color_target_descriptions = targets;
		info.target_info.num_color_targets = 1;
		auto *nearest = SDL_CreateGPUGraphicsPipeline(Device, &info);
		// Replay every fragment at the chosen depth with the ordinary blend state.
		// No depth attachment may suppress coincident fragments in this pass.
		targets[0].blend_state = VariantBlendedTarget.blend_state;
		info.target_info.num_color_targets = 1;
		info.target_info.has_depth_stencil_target = false;
		info.depth_stencil_state.enable_depth_test = false;
		info.depth_stencil_state.enable_depth_write = false;
		auto *colour = nearest ? SDL_CreateGPUGraphicsPipeline(Device, &info) : nullptr;
		info.vertex_shader = PackedOpaqueVertexShader;
		info.vertex_input_state = SDL_GPUVertexInputState{};
		auto *packedColour = colour ? SDL_CreateGPUGraphicsPipeline(Device, &info) : nullptr;
		targets[0].blend_state = {};
		info.target_info.has_depth_stencil_target = true;
		info.depth_stencil_state.enable_depth_test = true;
		info.depth_stencil_state.enable_depth_write = true;
		auto *packedNearest = packedColour ? SDL_CreateGPUGraphicsPipeline(Device, &info) : nullptr;

		const auto particleLayers = packedNearest ? ParticleLayerPipelines(particleVertex, particleFragment)
												  : std::array<SDL_GPUGraphicsPipeline *, 3>{};
		auto *particleNearest = particleLayers[0];
		auto *particleColour = particleLayers[1];
		auto *particleAdditive = particleLayers[2];

		const SDL_GPUVertexBufferDescription ribbonBuffers[] = {
			{0, sizeof(effects::RibbonVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
		};
		const SDL_GPUVertexAttribute ribbonAttributes[] = {
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(effects::RibbonVertex, Position)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(effects::RibbonVertex, Coordinate)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::RibbonVertex, Colour)},
		};
		SDL_GPUColorTargetDescription ribbonTarget{};
		ribbonTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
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
		ribbon.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
		ribbon.target_info.color_target_descriptions = &ribbonTarget;
		ribbon.target_info.num_color_targets = 1;
		ribbon.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
		ribbon.target_info.has_depth_stencil_target = true;
		auto *ribbonNearest = particleAdditive ? SDL_CreateGPUGraphicsPipeline(Device, &ribbon) : nullptr;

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
		auto *ribbonColour = ribbonNearest ? SDL_CreateGPUGraphicsPipeline(Device, &ribbon) : nullptr;
		ribbonTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		ribbonTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		auto *ribbonAdditive = ribbonColour ? SDL_CreateGPUGraphicsPipeline(Device, &ribbon) : nullptr;

		for (auto *shader : {fragment, particleVertex, particleFragment, ribbonVertex, ribbonFragment})
			SDL_ReleaseGPUShader(Device, shader);
		const std::array built{
			nearest,
			colour,
			packedNearest,
			packedColour,
			particleNearest,
			particleColour,
			particleAdditive,
			ribbonNearest,
			ribbonColour,
			ribbonAdditive
		};
		if (std::any_of(built.begin(), built.end(), [](auto *pipeline) { return pipeline == nullptr; })) {
			for (auto *pipeline : built)
				if (pipeline) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
			return false;
		}
		TransparentLayerPipeline = nearest;
		TransparentLayerColourPipeline = colour;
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

	bool Renderer::Impl::EnsureInterfaceLayer() {
		if (InterfaceLayerPipeline && InterfaceLayerColourPipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("interface-layer.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 1);
		SDL_GPUGraphicsPipeline *nearest = nullptr, *colour = nullptr;
		if (vertex && fragment) {
			SDL_GPUColorTargetDescription targets[1]{};
			targets[0].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets;
			info.target_info.num_color_targets = 1;
			info.target_info.has_depth_stencil_target = true;
			info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
			info.depth_stencil_state.enable_depth_test = true;
			info.depth_stencil_state.enable_depth_write = true;
			info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
			nearest = SDL_CreateGPUGraphicsPipeline(Device, &info);
			targets[0].blend_state = VariantBlendedTarget.blend_state;
			targets[0].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			info.target_info.num_color_targets = 1;
			info.target_info.has_depth_stencil_target = false;
			info.depth_stencil_state.enable_depth_test = false;
			info.depth_stencil_state.enable_depth_write = false;
			colour = nearest ? SDL_CreateGPUGraphicsPipeline(Device, &info) : nullptr;
		}
		if (vertex) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment) SDL_ReleaseGPUShader(Device, fragment);
		if (!nearest || !colour) {
			if (nearest) SDL_ReleaseGPUGraphicsPipeline(Device, nearest);
			if (colour) SDL_ReleaseGPUGraphicsPipeline(Device, colour);
			return false;
		}
		InterfaceLayerPipeline = nearest;
		InterfaceLayerColourPipeline = colour;
		return true;
	}

	bool Renderer::Impl::EnsureDeferredLightingBaseline() {
		if (DeferredLightingBaselinePipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("deferred-lighting-baseline.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 9, 4);
		if (vertex && fragment) {
			SDL_GPUColorTargetDescription targets[2]{};
			targets[0].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			targets[1].format = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets;
			info.target_info.num_color_targets = 2;
			DeferredLightingBaselinePipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
			if (DeferredLightingBaselinePipeline == nullptr) {
				ENGINE_ERROR("deferred lighting baseline pipeline: {}", SDL_GetError());
			}
		}
		if (vertex) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment) SDL_ReleaseGPUShader(Device, fragment);
		return DeferredLightingBaselinePipeline != nullptr;
	}

	bool Renderer::Impl::EnsureDeferredLightingDirectional() {
		if (DeferredLightingDirectionalPipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("deferred-lighting-directional.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 9, 4);
		if (vertex && fragment) {
			SDL_GPUColorTargetDescription targets[3]{};
			targets[0].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			targets[1].format = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
			targets[2].format = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets;
			info.target_info.num_color_targets = 3;
			DeferredLightingDirectionalPipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
			if (DeferredLightingDirectionalPipeline == nullptr) {
				ENGINE_ERROR("deferred lighting directional pipeline: {}", SDL_GetError());
			}
		}
		if (vertex) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment) SDL_ReleaseGPUShader(Device, fragment);
		return DeferredLightingDirectionalPipeline != nullptr;
	}

	bool Renderer::Impl::EnsureDeferredLocalLight() {
		if (DeferredLocalLightPipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("deferred-local-light.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 8, 3);
		if (vertex && fragment) {
			SDL_GPUColorTargetDescription targets[2]{};
			targets[0].format = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
			targets[1].format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
			// Point-light capture renders one dominant-axis face at a time. Additive
			// blending keeps the six mutually exclusive face responses in one plane.
			for (auto &target : targets) {
				target.blend_state.enable_blend = true;
				target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
				target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
				target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			}
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets;
			info.target_info.num_color_targets = 2;
			DeferredLocalLightPipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
			if (DeferredLocalLightPipeline == nullptr)
				ENGINE_ERROR("deferred local light pipeline: {}", SDL_GetError());
		}
		if (vertex) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment) SDL_ReleaseGPUShader(Device, fragment);
		return DeferredLocalLightPipeline != nullptr;
	}

	bool Renderer::Impl::EnsureDeferredLocalLightAccumulation() {
		if (DeferredLocalLightAccumulationPipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("deferred-local-light-delta.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 8, 3);
		if (vertex && fragment) {
			SDL_GPUColorTargetDescription target{};
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			target.blend_state.enable_blend = true;
			target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
			target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
			target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			DeferredLocalLightAccumulationPipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
		}
		if (vertex) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment) SDL_ReleaseGPUShader(Device, fragment);
		return DeferredLocalLightAccumulationPipeline != nullptr;
	}

	bool Renderer::Impl::EnsureLightingEffectPipeline(
		SDL_GPUGraphicsPipeline *&pipeline, std::string_view shader, uint32_t samplers
	) {
		if (pipeline != nullptr) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader(shader, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, 1);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUColorTargetDescription target{};
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			pipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
			if (pipeline == nullptr)
				ENGINE_ERROR("lighting effect pipeline '{}': {}", shader, SDL_GetError());
		}
		if (vertex != nullptr) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment != nullptr) SDL_ReleaseGPUShader(Device, fragment);
		return pipeline != nullptr;
	}

	bool Renderer::Impl::EnsureDirectionalCorrection() {
		if (DirectionalCorrectPipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("ambient-directional-correct.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 7, 1);
		if (vertex && fragment) {
			SDL_GPUColorTargetDescription target{};
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			DirectionalCorrectPipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
		}
		if (vertex) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment) SDL_ReleaseGPUShader(Device, fragment);
		return DirectionalCorrectPipeline != nullptr;
	}

	bool Renderer::Impl::EnsureAmbientComposition() {
		if (AmbientResponsePipeline && AmbientMergePipeline && AmbientCorrectPipeline) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		if (!vertex) return false;
		const auto make = [&](const char *shader,
							  uint32_t samplers,
							  uint32_t uniforms,
							  std::span<const SDL_GPUTextureFormat> formats) {
			auto *fragment = LoadShader(shader, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, uniforms);
			if (!fragment) return static_cast<SDL_GPUGraphicsPipeline *>(nullptr);
			std::array<SDL_GPUColorTargetDescription, 2> targets{};
			for (size_t index = 0; index < formats.size(); ++index)
				targets[index].format = formats[index];
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets.data();
			info.target_info.num_color_targets = formats.size();
			auto *pipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
			SDL_ReleaseGPUShader(Device, fragment);
			return pipeline;
		};
		const std::array responseFormats{SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT};
		const std::array mergeFormats{
			SDL_GPU_TEXTUREFORMAT_R32_FLOAT, SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM
		};
		const std::array colourFormats{SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT};
		auto *response = make("ambient-response.frag", 5, 1, responseFormats);
		auto *merge = make("ambient-merge.frag", 4, 1, mergeFormats);
		auto *correct = make("ambient-correct.frag", 3, 0, colourFormats);
		SDL_ReleaseGPUShader(Device, vertex);
		if (!response || !merge || !correct) {
			for (auto *pipeline : {response, merge, correct})
				if (pipeline) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
			return false;
		}
		AmbientResponsePipeline = response;
		AmbientMergePipeline = merge;
		AmbientCorrectPipeline = correct;
		return true;
	}

	bool Renderer::Impl::EnsureDepthCompose() {
		if (DepthComposePipeline != nullptr) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("depth-compose.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 1);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUColorTargetDescription targets[2]{};
			targets[0].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			targets[1].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets;
			info.target_info.num_color_targets = 2;
			DepthComposePipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
		}
		if (vertex != nullptr) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment != nullptr) SDL_ReleaseGPUShader(Device, fragment);
		return DepthComposePipeline != nullptr;
	}

	bool Renderer::Impl::EnsureColourCompose() {
		if (ColourComposePipeline != nullptr) return true;
		auto *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		auto *fragment = LoadShader("colour-compose.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 0);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUColorTargetDescription targets[1]{};
			targets[0].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = targets;
			info.target_info.num_color_targets = 1;
			ColourComposePipeline = SDL_CreateGPUGraphicsPipeline(Device, &info);
		}
		if (vertex != nullptr) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment != nullptr) SDL_ReleaseGPUShader(Device, fragment);
		return ColourComposePipeline != nullptr;
	}

	void Renderer::Impl::BindPipeline(
		SDL_GPURenderPass *pass, SDL_GPUGraphicsPipeline *pipeline, PipelineFamily family
	) {
		// **The one substitution point for the whole renderer.** Every caller
		// still names `OpaquePipeline` or `TransparentPipeline`, exactly as
		// before wireframe existed - this is where that request becomes a
		// line-drawing one, so the screen pass, the surface pass and every
		// mirror get it with nothing edited at their own call sites. See
		// `WireframeOpaquePipeline`'s own header for the rest of the argument.
		if (WireframeMode) {
			SDL_GPUGraphicsPipeline **wireframe = nullptr;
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
				if (auto *variant = EnsureDeferredPipeline(*wireframe)) pipeline = variant;
		}

		SDL_BindGPUGraphicsPipeline(pass, pipeline);
		ActivePipeline = pipeline;
		ActiveFamily = family;
	}

	void Renderer::Impl::ReleaseVariantVertex(ShaderVariant &variant) {
		for (auto *pipeline : {variant.Shadow, variant.PackedShadow})
			if (pipeline != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
		for (auto *shader : variant.Vertex)
			if (shader != nullptr) SDL_ReleaseGPUShader(Device, shader);
		variant.Shadow = variant.PackedShadow = nullptr;
		variant.Vertex = {};
	}

	bool Renderer::Impl::AddShaderVariant(
		const core::Name &name,
		std::span<const uint32_t> spirv,
		core::Name owner,
		std::span<const uint32_t> gbufferWords,
		std::span<const std::vector<uint32_t>> vertexWords
	) {
		if (!name.IsValid() || spirv.empty() || !VariantsReady || OpaqueVertexShader == nullptr ||
			PackedOpaqueVertexShader == nullptr) {
			return false;
		}

		// **The same counts `opaque.frag` declares, and they are the interface.**
		// A shader object carries its sampler and uniform-buffer counts rather
		// than the pipeline doing so, so a module declaring different ones binds
		// and silently reads nothing - the trap `CreatePipelines` already records
		// for the built-in fragment shader. That is why a `ShaderScript` is a
		// fragment shader written against `opaque.frag`'s slots and not against
		// a blank page.
		// **The runtime half of the translation, and it is the half a build step
		// cannot do.** A `ShaderScript` does not exist when the shaders are
		// compiled, so a device that takes MSL gets nothing at all unless the
		// engine can translate one while it runs. Same function as
		// `mono.tools/shadercross` calls, so a script and a built-in land on the
		// same Metal indices.
		//
		// A failure is a log line and a refused variant rather than a fatal, for
		// the reason `ShaderLibrary` gives about a compile failure: the part
		// keeps the engine's own shader and the world keeps running.
		const bool toMsl = Binary.Form == resources::ShaderForm::Msl;
		const auto create = [&](std::span<const uint32_t> words) -> SDL_GPUShader * {
			std::string translated;
			if (toMsl) {
				msl::Translation result = msl::Translate(words);
				if (result.Failed) {
					ENGINE_ERROR("shader '{}' cannot be translated to MSL: {}", name.Text(), result.Error);
					return nullptr;
				}
				translated = std::move(result.Source);
			}

			SDL_GPUShaderCreateInfo info{};
			// Metal's backend reads the source with `initWithBytes:length:`, so the
			// length is the text and not the text plus its terminator.
			info.code = toMsl ? reinterpret_cast<const Uint8 *>(translated.data())
							  : reinterpret_cast<const Uint8 *>(words.data());
			info.code_size = toMsl ? translated.size() : words.size() * sizeof(uint32_t);
			info.entrypoint = Binary.EntryPoint;
			info.format = Binary.Format;
			info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
			info.num_samplers = SURFACE_FRAGMENT_SAMPLERS;
			info.num_uniform_buffers = 3;
			SDL_GPUShader *shader = SDL_CreateGPUShader(Device, &info);
			if (shader == nullptr) ENGINE_ERROR("shader '{}': {}", name.Text(), SDL_GetError());
			return shader;
		};
		SDL_GPUShader *fragment = create(spirv);
		if (fragment == nullptr) return false;

		// A `Vertex` hook replaces the engine's vertex stages. Each keeps the
		// storage it reads and adds the material's values after its own uniforms.
		ShaderVariant variant;
		if (!vertexWords.empty()) {
			if (vertexWords.size() != variant.Vertex.size() || toMsl) {
				ENGINE_ERROR("shader '{}': a Vertex hook needs all four SPIR-V stages", name.Text());
				SDL_ReleaseGPUShader(Device, fragment);
				return false;
			}
			constexpr std::array<uint32_t, 4> UNIFORMS{2, 3, 2, 3};
			// The full-format stages also read the post-skin stage's rows.
			constexpr std::array<uint32_t, 4> STORAGE{6, 5, 6, 5};
			for (size_t stage = 0; stage < variant.Vertex.size(); ++stage) {
				SDL_GPUShaderCreateInfo info{};
				info.code = reinterpret_cast<const Uint8 *>(vertexWords[stage].data());
				info.code_size = vertexWords[stage].size() * sizeof(uint32_t);
				info.entrypoint = Binary.EntryPoint;
				info.format = Binary.Format;
				info.stage = SDL_GPU_SHADERSTAGE_VERTEX;
				info.num_storage_buffers = STORAGE[stage];
				info.num_uniform_buffers = UNIFORMS[stage];
				variant.Vertex[stage] = SDL_CreateGPUShader(Device, &info);
				if (variant.Vertex[stage] == nullptr) {
					ENGINE_ERROR("shader '{}' vertex stage: {}", name.Text(), SDL_GetError());
					ReleaseVariantVertex(variant);
					SDL_ReleaseGPUShader(Device, fragment);
					return false;
				}
			}
		}
		SDL_GPUShader *const opaqueVertex = variant.Deformed() ? variant.Vertex[0] : OpaqueVertexShader;
		SDL_GPUShader *const packedVertex = variant.Deformed() ? variant.Vertex[1] : PackedOpaqueVertexShader;

		// Every pipeline the variant needs is described first and created
		// together below. The infos point at locals of this function.
		struct PipelineBuild {
			SDL_GPUGraphicsPipeline **Slot = nullptr;
			SDL_GPUGraphicsPipelineCreateInfo Info{};
			std::string Error;
		};
		std::vector<PipelineBuild> builds;
		builds.reserve(12);
		const auto build = [&](SDL_GPUGraphicsPipeline *&slot,
							   const SDL_GPUGraphicsPipelineCreateInfo &info) {
			builds.push_back({&slot, info, {}});
		};

		SDL_GPUGraphicsPipelineCreateInfo opaque = VariantOpaqueInfo;
		opaque.vertex_shader = opaqueVertex;
		opaque.fragment_shader = fragment;

		SDL_GPUGraphicsPipelineCreateInfo blended = VariantBlendedInfo;
		blended.vertex_shader = opaqueVertex;
		blended.fragment_shader = fragment;

		variant.Fragment = fragment;
		variant.ArraySlots = MaterialArraySlots(spirv);
		build(variant.Opaque, opaque);
		build(variant.Transparent, blended);
		SDL_GPUGraphicsPipelineCreateInfo packedOpaque = opaque;
		packedOpaque.vertex_shader = packedVertex;
		packedOpaque.vertex_input_state = SDL_GPUVertexInputState{};
		SDL_GPUGraphicsPipelineCreateInfo packedBlended = blended;
		packedBlended.vertex_shader = packedVertex;
		packedBlended.vertex_input_state = SDL_GPUVertexInputState{};
		build(variant.PackedOpaque, packedOpaque);
		build(variant.PackedTransparent, packedBlended);
		SDL_GPUColorTargetDescription hdrOpaque = VariantOpaqueTarget;
		hdrOpaque.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		SDL_GPUColorTargetDescription hdrBlended = VariantBlendedTarget;
		hdrBlended.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		if (HdrOpaquePipeline != nullptr && HdrTransparentPipeline != nullptr) {
			for (auto *info : {&opaque, &packedOpaque})
				info->target_info.color_target_descriptions = &hdrOpaque;
			for (auto *info : {&blended, &packedBlended})
				info->target_info.color_target_descriptions = &hdrBlended;
			build(variant.HdrOpaque, opaque);
			build(variant.HdrTransparent, blended);
			build(variant.PackedHdrOpaque, packedOpaque);
			build(variant.PackedHdrTransparent, packedBlended);
		}

		if (!gbufferWords.empty() && GBufferPipeline != nullptr) {
			variant.GBufferFragment = create(gbufferWords);
			if (variant.GBufferFragment != nullptr) {
				SDL_GPUGraphicsPipelineCreateInfo info = VariantOpaqueInfo;
				info.vertex_shader = opaqueVertex;
				info.fragment_shader = variant.GBufferFragment;
				info.target_info.color_target_descriptions = VariantGBufferTargets.data();
				info.target_info.num_color_targets = static_cast<Uint32>(VariantGBufferTargets.size());
				build(variant.GBuffer, info);
				info.vertex_shader = packedVertex;
				info.vertex_input_state = SDL_GPUVertexInputState{};
				build(variant.PackedGBuffer, info);
			}
		}
		if (variant.Deformed() && ShadowFragmentShader != nullptr) {
			SDL_GPUGraphicsPipelineCreateInfo info = VariantShadowInfo;
			info.vertex_shader = variant.Vertex[2];
			info.fragment_shader = ShadowFragmentShader;
			build(variant.Shadow, info);
			info.vertex_shader = variant.Vertex[3];
			info.vertex_input_state = SDL_GPUVertexInputState{};
			build(variant.PackedShadow, info);
		}

		// **Created side by side on the job pool.** Each one is a driver
		// compile, so a cold driver cache costs one pipeline's wait instead of
		// a dozen in a row. Vulkan pipeline creation is free-threaded and SDL
		// locks the layout cache it shares; the Metal path keeps one thread.
		// SDL's error string is per thread, so each failure keeps its own.
		parallel::Jobs::For(
			toMsl ? parallel::JobContext::Serial : parallel::JobContext::Threaded,
			builds.size(),
			1,
			[&](size_t first, size_t last) {
				for (size_t index = first; index < last; ++index) {
					auto &pending = builds[index];
					*pending.Slot = SDL_CreateGPUGraphicsPipeline(Device, &pending.Info);
					if (*pending.Slot == nullptr) pending.Error = SDL_GetError();
				}
			},
			2
		);
		std::string pipelineError;
		for (const auto &pending : builds)
			if (pipelineError.empty()) pipelineError = pending.Error;
		if (pipelineError.empty()) pipelineError = SDL_GetError();
		const bool shadowRefused =
			variant.Deformed() && (variant.Shadow == nullptr || variant.PackedShadow == nullptr);
		const bool gbufferRefused = !gbufferWords.empty() && GBufferPipeline != nullptr &&
									(variant.GBuffer == nullptr || variant.PackedGBuffer == nullptr);

		// All supported families or none: a partial variant would change the
		// material when it becomes transparent or appears through a portal.
		if (variant.Opaque == nullptr || variant.Transparent == nullptr || variant.PackedOpaque == nullptr ||
			variant.PackedTransparent == nullptr || gbufferRefused || shadowRefused ||
			(HdrOpaquePipeline != nullptr &&
			 (variant.HdrOpaque == nullptr || variant.HdrTransparent == nullptr ||
			  variant.PackedHdrOpaque == nullptr || variant.PackedHdrTransparent == nullptr))) {
			ENGINE_ERROR("shader '{}' pipeline: {}", name.Text(), pipelineError);
			if (variant.Opaque != nullptr) {
				SDL_ReleaseGPUGraphicsPipeline(Device, variant.Opaque);
			}
			if (variant.Transparent != nullptr) {
				SDL_ReleaseGPUGraphicsPipeline(Device, variant.Transparent);
			}
			if (variant.HdrOpaque != nullptr) {
				SDL_ReleaseGPUGraphicsPipeline(Device, variant.HdrOpaque);
			}
			if (variant.HdrTransparent != nullptr) {
				SDL_ReleaseGPUGraphicsPipeline(Device, variant.HdrTransparent);
			}
			for (auto *pipeline :
				 {variant.PackedOpaque,
				  variant.PackedTransparent,
				  variant.PackedHdrOpaque,
				  variant.PackedHdrTransparent,
				  variant.GBuffer,
				  variant.PackedGBuffer})
				if (pipeline != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
			if (variant.GBufferFragment != nullptr) SDL_ReleaseGPUShader(Device, variant.GBufferFragment);
			ReleaseVariantVertex(variant);
			SDL_ReleaseGPUShader(Device, fragment);
			return false;
		}

		// Replacing is the ordinary case: an author editing a `ShaderScript`
		// bumps its revision every keystroke that lands, and the library hands
		// the new words straight back here.
		DropShaderVariant(name, owner);
		// The same identity `Renderer::AddShader` compares against.
		assets::Hasher hasher;
		hasher.Update(std::as_bytes(spirv));
		for (const auto &stage : vertexWords)
			hasher.Update(std::as_bytes(std::span(stage)));
		variant.CodeHash = vertexWords.empty() ? assets::Hasher::Of(std::as_bytes(spirv)) : hasher.Finish();
		ShaderVariants[ShaderVariantKey(name, owner)] = variant;
		return true;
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
		SDL_ReleaseGPUGraphicsPipeline(Device, found->second.Opaque);
		SDL_ReleaseGPUGraphicsPipeline(Device, found->second.Transparent);
		SDL_ReleaseGPUGraphicsPipeline(Device, found->second.PackedOpaque);
		SDL_ReleaseGPUGraphicsPipeline(Device, found->second.PackedTransparent);
		if (found->second.HdrOpaque != nullptr) {
			SDL_ReleaseGPUGraphicsPipeline(Device, found->second.HdrOpaque);
		}
		if (found->second.HdrTransparent != nullptr) {
			SDL_ReleaseGPUGraphicsPipeline(Device, found->second.HdrTransparent);
		}
		if (found->second.PackedHdrOpaque != nullptr)
			SDL_ReleaseGPUGraphicsPipeline(Device, found->second.PackedHdrOpaque);
		if (found->second.PackedHdrTransparent != nullptr)
			SDL_ReleaseGPUGraphicsPipeline(Device, found->second.PackedHdrTransparent);
		if (found->second.GBuffer != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, found->second.GBuffer);
		if (found->second.PackedGBuffer != nullptr)
			SDL_ReleaseGPUGraphicsPipeline(Device, found->second.PackedGBuffer);
		if (found->second.GBufferFragment != nullptr)
			SDL_ReleaseGPUShader(Device, found->second.GBufferFragment);
		ReleaseVariantVertex(found->second);
		SDL_ReleaseGPUShader(Device, found->second.Fragment);
		ShaderVariants.erase(found);
	}

	void Renderer::Impl::ReleaseShaderVariants() {
		for (auto &entry : ShaderVariants) {
			SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.Opaque);
			SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.Transparent);
			SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.PackedOpaque);
			SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.PackedTransparent);
			if (entry.second.HdrOpaque != nullptr) {
				SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.HdrOpaque);
			}
			if (entry.second.HdrTransparent != nullptr) {
				SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.HdrTransparent);
			}
			if (entry.second.PackedHdrOpaque != nullptr)
				SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.PackedHdrOpaque);
			if (entry.second.PackedHdrTransparent != nullptr)
				SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.PackedHdrTransparent);
			if (entry.second.GBuffer != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.GBuffer);
			if (entry.second.PackedGBuffer != nullptr)
				SDL_ReleaseGPUGraphicsPipeline(Device, entry.second.PackedGBuffer);
			if (entry.second.GBufferFragment != nullptr)
				SDL_ReleaseGPUShader(Device, entry.second.GBufferFragment);
			ReleaseVariantVertex(entry.second);
			SDL_ReleaseGPUShader(Device, entry.second.Fragment);
		}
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
			if (bake.Pipeline != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, bake.Pipeline);
		BakePipelines.clear();
		VariantsReady = false;
	}

	SDL_GPUGraphicsPipeline *Renderer::Impl::VariantFor(const core::Name &shader, core::Name owner) const {
		if (!shader.IsValid() || ShaderVariants.empty()) {
			return nullptr;
		}

		// **An unknown name draws with the engine's shader rather than not at
		// all**, which is `MeshTable::Resolve`'s rule: a shader that has not
		// arrived is the ordinary state of a world still loading, and a part
		// that vanished until it did would be a worse symptom than one drawn
		// plainly. The name being wrong rather than late is reported by
		// `ShaderLibrary`, where the world can still be asked about it.
		const auto found = ShaderVariants.find(ShaderVariantKey(shader, owner));
		if (found == ShaderVariants.end()) {
			return nullptr;
		}

		switch (ActiveFamily) {
		case PipelineFamily::Opaque:
			return found->second.Opaque;
		case PipelineFamily::Transparent:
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
		case PipelineFamily::Other:
		case PipelineFamily::DepthPeel:
			break;
		}
		return nullptr;
	}

	SDL_GPUGraphicsPipeline *
	Renderer::Impl::PackedVariantFor(const core::Name &shader, core::Name owner) const {
		if (!shader.IsValid()) return nullptr;
		const auto found = ShaderVariants.find(ShaderVariantKey(shader, owner));
		if (found == ShaderVariants.end()) return nullptr;
		switch (ActiveFamily) {
		case PipelineFamily::Opaque:
			return found->second.PackedOpaque;
		case PipelineFamily::Transparent:
			return found->second.PackedTransparent;
		case PipelineFamily::HdrOpaque:
			return found->second.PackedHdrOpaque;
		case PipelineFamily::HdrTransparent:
			return found->second.PackedHdrTransparent;
		case PipelineFamily::GBuffer:
			return found->second.PackedGBuffer;
		case PipelineFamily::Shadow:
			return found->second.PackedShadow;
		case PipelineFamily::Other:
		case PipelineFamily::DepthPeel:
			return nullptr;
		}
		return nullptr;
	}

	bool Renderer::Impl::GraphShaderCode(
		const graph::Node &node, ShaderStage stage, std::vector<uint8_t> &bytes, std::string &entryPoint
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
					if (Binary.Form == resources::ShaderForm::Msl) {
						if (!module.Msl.empty()) {
							bytes = module.Msl;
						} else {
							std::vector<uint32_t> words(module.SpirV.size() / sizeof(uint32_t));
							std::memcpy(words.data(), module.SpirV.data(), words.size() * sizeof(uint32_t));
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
						}
					} else {
						bytes = module.SpirV;
					}
					if (!module.EntryPoint.empty()) entryPoint = module.EntryPoint;
					return !bytes.empty();
				}
				ENGINE_WARN(
					"'{}' names graph shader '{}', which has no variant for this stage",
					node.Name.Text(),
					shaderName
				);
				return false;
			}
			bytes = ReadFile(resources::Shader(shaderName, Binary.Form));
			if (bytes.empty()) {
				ENGINE_WARN(
					"'{}' names shader '{}' but no staged module exists", node.Name.Text(), shaderName
				);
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
		if (GraphShaderCode(node, ShaderStage::Fragment, bytes, entryPoint)) {
			SDL_GPUShaderCreateInfo shader{};
			shader.code = bytes.data();
			shader.code_size = bytes.size();
			shader.entrypoint = entryPoint.c_str();
			shader.format = Binary.Format;
			shader.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
			shader.num_samplers = samplers;
			shader.num_uniform_buffers = 1;
			fragment = SDL_CreateGPUShader(Device, &shader);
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
			{pipeline.Name, node.Name, std::vector(formats.begin(), formats.end()), samplers, built}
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
		if (GraphShaderCode(node, ShaderStage::Compute, bytes, entryPoint)) {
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
			built = SDL_CreateGPUComputePipeline(Device, &info);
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

	void Renderer::Impl::ReleaseGraphState(core::Name pipeline) {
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
		ForgetWeatherPipeline(pipeline);
		for (size_t index = GraphResources.Targets.size(); index > 0; index--) {
			GraphTarget &target = GraphResources.Targets[index - 1];
			if (target.Pipeline != pipeline) {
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
			if (buffer.Pipeline != pipeline) continue;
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
			for (const assets::ShaderPayload &payload : variant.Payloads) {
				const auto *first = reinterpret_cast<const uint8_t *>(payload.Bytes.data());
				if (payload.Backend == "spirv") {
					module.SpirV.assign(first, first + payload.Bytes.size());
					module.EntryPoint = payload.EntryPoint;
				} else if (payload.Backend == "msl") {
					module.Msl.assign(first, first + payload.Bytes.size());
				}
			}
			if (module.SpirV.empty() || module.SpirV.size() % sizeof(uint32_t) != 0) continue;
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

	void test_support::SetForceGBufferPipelineFailure(bool enabled) {
		ForceGBufferPipelineFailureForTests.store(enabled, std::memory_order_relaxed);
	}

	void test_support::SetForceDeferredPipelineFailure(bool enabled) {
#if ENGINE_ASSERTS_ENABLED
		ForceDeferredPipelineFailureForTests.store(enabled, std::memory_order_relaxed);
#else
		(void)enabled;
#endif
	}

	Renderer::~Renderer() {
		Shutdown();
	}

	DataFactoryHookBind &Renderer::Hooks() {
		return *HookBind;
	}
	const DataFactoryHookBind &Renderer::Hooks() const {
		return *HookBind;
	}
}
