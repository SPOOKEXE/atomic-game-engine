// The `screen-space-reflections` node: a nearest-depth pyramid over linear
// depth (the culling pyramid's `hzb-reduce.comp` in nearest mode), a
// hierarchical trace (`ssr-trace.comp`) and an additive composite through
// Fresnel (`ssr-composite.frag`). `Lighting.ScreenSpaceReflections` picks off, half
// or full resolution for the trace.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"
#include "weather/RainGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <array>

namespace engine::render {
	namespace {
		// Pyramid levels at most; past this the coarsest level is a few texels.
		constexpr uint32_t REFLECTION_LEVELS = 10;
		// Roughness past which a surface reflects nothing on screen.
		constexpr float REFLECTION_ROUGHNESS_CUTOFF = 0.6f;
		// Trace steps a ray may take.
		constexpr float REFLECTION_STEPS = 128.0f;
		// The ray's allowance behind a surface, per metre of its depth.
		constexpr float REFLECTION_THICKNESS = 0.02f;

		struct TraceUniforms {
			glm::mat4 ViewProjection{1.0f};
			glm::mat4 InverseViewProjection{1.0f};
			glm::vec4 CameraDepth{};
			glm::vec4 Eye{};
			glm::vec4 Target{};
			glm::vec4 Geometry{};
			glm::vec4 Pyramid{};
			glm::vec4 Options{};
			std::array<glm::vec4, 3> RainMap{};
			glm::vec4 RainState{};
		};

		struct CompositeUniforms {
			glm::mat4 InverseViewProjection{1.0f};
			glm::vec4 CameraDepth{};
			glm::vec4 Eye{};
			glm::vec4 Geometry{};
		};
	}

	// What the stage keeps between frames.
	struct ReflectionResources {
		SDL_GPUDevice *Device = nullptr;
		std::array<SDL_GPUTexture *, REFLECTION_LEVELS> Levels{};
		SDL_GPUTexture *Pyramid = nullptr;
		SDL_GPUTexture *Reflection = nullptr;
		uint32_t Width = 0;
		uint32_t Height = 0;
		uint32_t LevelCount = 0;
		uint32_t ReflectionWidth = 0;
		uint32_t ReflectionHeight = 0;
		SDL_GPUComputePipeline *Seed = nullptr;
		SDL_GPUComputePipeline *Reduce = nullptr;
		SDL_GPUComputePipeline *Trace = nullptr;
		TargetPipeline Composite;
		bool PipelinesTried = false;

		ReflectionResources() = default;
		ReflectionResources(const ReflectionResources &) = delete;
		ReflectionResources &operator=(const ReflectionResources &) = delete;
		~ReflectionResources() {
			if (Device == nullptr) return;
			ReleaseTargets();
			if (Seed != nullptr) SDL_ReleaseGPUComputePipeline(Device, Seed);
			if (Reduce != nullptr) SDL_ReleaseGPUComputePipeline(Device, Reduce);
			if (Trace != nullptr) SDL_ReleaseGPUComputePipeline(Device, Trace);
		}

		void ReleaseTargets() {
			for (SDL_GPUTexture *&level : Levels) {
				if (level != nullptr) gpu::ReleaseTexture(Device, level);
				level = nullptr;
			}
			if (Pyramid != nullptr) gpu::ReleaseTexture(Device, Pyramid);
			if (Reflection != nullptr) gpu::ReleaseTexture(Device, Reflection);
			Pyramid = Reflection = nullptr;
			Width = Height = LevelCount = ReflectionWidth = ReflectionHeight = 0;
		}

		// @param image The format of the lit image the reflections go over.
		bool EnsurePipelines(RendererAccess::Impl &state, SDL_GPUTextureFormat image) {
			if (PipelinesTried) return Seed && Reduce && Trace && Composite;
			PipelinesTried = true;
			Seed = state.LoadComputePipeline("hzb-seed.comp", 1, 0, 1, 0, 8, 8);
			Reduce = state.LoadComputePipeline("hzb-reduce.comp", 1, 0, 1, 0, 8, 8);
			Trace = state.LoadComputePipeline("ssr-trace.comp", 6, 0, 1, 0, 8, 8);
			// The reflection adds to the lit image and leaves its alpha.
			state.EnsureFullscreen(
				Composite,
				"ssr-composite.frag",
				5,
				1,
				std::array{image},
				{
					.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
					.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
					.color_blend_op = SDL_GPU_BLENDOP_ADD,
					.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO,
					.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
					.alpha_blend_op = SDL_GPU_BLENDOP_ADD,
					.color_write_mask = 0,
					.enable_blend = true,
					.enable_color_write_mask = false,
					.padding1 = 0,
					.padding2 = 0,
				}
			);
			return Seed && Reduce && Trace && Composite;
		}

		bool EnsureTargets(uint32_t width, uint32_t height, uint32_t traceWidth, uint32_t traceHeight) {
			if (Width == width && Height == height && ReflectionWidth == traceWidth &&
				ReflectionHeight == traceHeight && Pyramid != nullptr)
				return true;
			ReleaseTargets();
			uint32_t levelWidth = width, levelHeight = height, count = 0;
			while (count < REFLECTION_LEVELS) {
				SDL_GPUTextureCreateInfo info{};
				info.type = SDL_GPU_TEXTURETYPE_2D;
				info.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
				info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
				info.width = levelWidth;
				info.height = levelHeight;
				info.layer_count_or_depth = 1;
				info.num_levels = 1;
				Levels[count] = gpu::CreateTexture(Device, &info);
				if (Levels[count] == nullptr) return false;
				++count;
				if (levelWidth == 1 && levelHeight == 1) break;
				levelWidth = std::max(levelWidth / 2, 1u);
				levelHeight = std::max(levelHeight / 2, 1u);
			}
			SDL_GPUTextureCreateInfo pyramid{};
			pyramid.type = SDL_GPU_TEXTURETYPE_2D;
			pyramid.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
			pyramid.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			pyramid.width = width;
			pyramid.height = height;
			pyramid.layer_count_or_depth = 1;
			pyramid.num_levels = count;
			Pyramid = gpu::CreateTexture(Device, &pyramid);
			SDL_GPUTextureCreateInfo reflection{};
			reflection.type = SDL_GPU_TEXTURETYPE_2D;
			reflection.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			reflection.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			reflection.width = traceWidth;
			reflection.height = traceHeight;
			reflection.layer_count_or_depth = 1;
			reflection.num_levels = 1;
			Reflection = gpu::CreateTexture(Device, &reflection);
			if (Pyramid == nullptr || Reflection == nullptr) {
				ReleaseTargets();
				return false;
			}
			Width = width;
			Height = height;
			LevelCount = count;
			ReflectionWidth = traceWidth;
			ReflectionHeight = traceHeight;
			return true;
		}
	};

	bool ViewRecording::RecordNodeScreenSpaceReflections(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || OverpaintIdle(*node)) return true;
		const scene::ScreenSpaceReflectionsQuality quality = State->ScreenSpaceReflections;
		const Impl::NamedTexture lit = ReadPort(context, core::Name("colour"));
		const Impl::NamedTexture depth = ReadPort(context, core::Name("depth"));
		const Impl::NamedTexture normal = ReadPort(context, core::Name("normal"));
		const Impl::NamedTexture material = ReadPort(context, core::Name("material"));
		const Impl::NamedTexture albedo = ReadPort(context, core::Name("albedo"));
		if (!lit.IsValid() || !depth.IsValid() || !normal.IsValid() || !material.IsValid() ||
			!albedo.IsValid())
			return true;
		ENGINE_PROFILE_CAT("screen-space reflections", core::ProfileCategory::Render);
		if (!State->Reflections) {
			State->Reflections = std::make_shared<ReflectionResources>();
			State->Reflections->Device = State->Device;
		}
		ReflectionResources &reflections = *State->Reflections;
		if (!reflections.EnsurePipelines(*State, lit.Format)) return true;
		const uint32_t width = depth.Width, height = depth.Height;
		const uint32_t litWidth = lit.Width, litHeight = lit.Height;
		const uint32_t divisor = quality == scene::ScreenSpaceReflectionsQuality::Half ? 2u : 1u;
		const uint32_t traceWidth = std::max(litWidth / divisor, 1u),
					   traceHeight = std::max(litHeight / divisor, 1u);
		if (!reflections.EnsureTargets(width, height, traceWidth, traceHeight)) {
			ENGINE_ERROR("screen-space reflections: could not allocate {}x{} targets", width, height);
			return true;
		}
		InvalidateBackgroundTexture(lit.Texture, context.Kind);
		EnterNamedPass(context.Name);

		// The nearest-depth pyramid: separate levels, then one mipped image.
		SDL_GPUSampler *const nearest = State->Textures.PixelSampler();
		uint32_t sourceWidth = width, sourceHeight = height;
		for (uint32_t level = 0; level < reflections.LevelCount; ++level) {
			const uint32_t destinationWidth = level == 0 ? width : std::max(sourceWidth / 2, 1u);
			const uint32_t destinationHeight = level == 0 ? height : std::max(sourceHeight / 2, 1u);
			const SDL_GPUStorageTextureReadWriteBinding destination{
				reflections.Levels[level], 0, 0, true, 0, 0, 0
			};
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Live.Command, &destination, 1, nullptr, 0);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, level == 0 ? reflections.Seed : reflections.Reduce);
			const SDL_GPUTextureSamplerBinding source{
				level == 0 ? depth.Texture : reflections.Levels[level - 1], nearest
			};
			SDL_BindGPUComputeSamplers(pass, 0, &source, 1);
			const int32_t sizes[8] = {
				static_cast<int32_t>(level == 0 ? destinationWidth : sourceWidth),
				static_cast<int32_t>(level == 0 ? destinationHeight : sourceHeight),
				static_cast<int32_t>(destinationWidth),
				static_cast<int32_t>(destinationHeight),
				1,
				0,
				0,
				0,
			};
			SDL_PushGPUComputeUniformData(Live.Command, 0, sizes, sizeof(sizes));
			SDL_DispatchGPUCompute(pass, (destinationWidth + 7) / 8, (destinationHeight + 7) / 8, 1);
			SDL_EndGPUComputePass(pass);
			sourceWidth = destinationWidth;
			sourceHeight = destinationHeight;
		}
		{
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Live.Command);
			uint32_t levelWidth = width, levelHeight = height;
			for (uint32_t level = 0; level < reflections.LevelCount; ++level) {
				const SDL_GPUTextureLocation from{reflections.Levels[level], 0, 0, 0, 0, 0};
				const SDL_GPUTextureLocation to{reflections.Pyramid, level, 0, 0, 0, 0};
				SDL_CopyGPUTextureToTexture(copy, &from, &to, levelWidth, levelHeight, 1, false);
				levelWidth = std::max(levelWidth / 2, 1u);
				levelHeight = std::max(levelHeight / 2, 1u);
			}
			SDL_EndGPUCopyPass(copy);
		}

		// The trace.
		const Impl::NamedTexture environment = ReadPort(context, core::Name("environment"));
		const bool rainWired =
			std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name("rain")) !=
			node->ReadPorts.end();
		const RainWorld *rain = rainWired ? State->ActiveRain : nullptr;
		const bool rainMap = rain != nullptr && rain->Valid && rain->Depth != nullptr;
		TraceUniforms trace;
		trace.ViewProjection = Prepared.Matrices.ViewProjection;
		trace.InverseViewProjection = Prepared.Uniforms.InverseViewProjection;
		trace.CameraDepth = Prepared.Uniforms.CameraDepth;
		trace.Eye = glm::vec4{
			Prepared.Uniforms.Eye.x,
			Prepared.Uniforms.Eye.y,
			Prepared.Uniforms.Eye.z,
			Prepared.Uniforms.Planes.y
		};
		trace.Target = glm::vec4{
			float(traceWidth), float(traceHeight), 1.0f / float(traceWidth), 1.0f / float(traceHeight)
		};
		// The view fills part of its own G-buffer and the whole of any other image.
		const bool own = Prepared.Pbr != nullptr && normal.Texture == Prepared.Pbr->Normal.Texture;
		trace.Geometry = glm::vec4{
			own ? Prepared.Uniforms.Target.z : 1.0f,
			own ? Prepared.Uniforms.Target.w : 1.0f,
			float(reflections.LevelCount),
			REFLECTION_STEPS
		};
		trace.Pyramid = glm::vec4{float(width), float(height), 0.0f, 0.0f};
		trace.Options = glm::vec4{
			REFLECTION_ROUGHNESS_CUTOFF,
			REFLECTION_THICKNESS,
			environment.IsValid() ? 1.0f : 0.0f,
			Prepared.Uniforms.Planes.x
		};
		if (rainMap) {
			trace.RainMap = rain->Rows;
			trace.RainState =
				glm::vec4{0.0f, 0.0f, 1.0f / float(RAIN_MAP_RESOLUTION), rain->DepthUnitsPerMetre};
		}
		{
			const SDL_GPUStorageTextureReadWriteBinding output{reflections.Reflection, 0, 0, true, 0, 0, 0};
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Live.Command, &output, 1, nullptr, 0);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, reflections.Trace);
			SDL_GPUSampler *const linear = State->Textures.Sampler();
			const std::array<SDL_GPUTextureSamplerBinding, 6> samplers{
				SDL_GPUTextureSamplerBinding{lit.Texture, linear},
				SDL_GPUTextureSamplerBinding{reflections.Pyramid, nearest},
				SDL_GPUTextureSamplerBinding{normal.Texture, nearest},
				SDL_GPUTextureSamplerBinding{material.Texture, nearest},
				SDL_GPUTextureSamplerBinding{
					environment.IsValid() ? environment.Texture : State->FallbackTexture, linear
				},
				SDL_GPUTextureSamplerBinding{rainMap ? rain->Depth : State->FallbackTexture, linear},
			};
			SDL_BindGPUComputeSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(samplers.size()));
			SDL_PushGPUComputeUniformData(Live.Command, 0, &trace, sizeof(trace));
			SDL_DispatchGPUCompute(pass, (traceWidth + 7) / 8, (traceHeight + 7) / 8, 1);
			SDL_EndGPUComputePass(pass);
			Result.ComputeDispatches += reflections.LevelCount + 1;
		}

		// Over the lit image.
		CompositeUniforms composite;
		composite.InverseViewProjection = Prepared.Uniforms.InverseViewProjection;
		composite.CameraDepth = Prepared.Uniforms.CameraDepth;
		composite.Eye = trace.Eye;
		composite.Geometry = trace.Geometry;
		SDL_GPUColorTargetInfo target{};
		target.texture = lit.Texture;
		target.load_op = SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
		if (pass == nullptr) return false;
		State->Graphics.Bind(pass, reflections.Composite, PackTargetFormats(lit.Format));
		SDL_GPUSampler *const linear = State->Textures.Sampler();
		const std::array<SDL_GPUTextureSamplerBinding, 5> samplers{
			SDL_GPUTextureSamplerBinding{reflections.Reflection, linear},
			SDL_GPUTextureSamplerBinding{normal.Texture, nearest},
			SDL_GPUTextureSamplerBinding{material.Texture, nearest},
			SDL_GPUTextureSamplerBinding{albedo.Texture, nearest},
			SDL_GPUTextureSamplerBinding{depth.Texture, nearest},
		};
		SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(samplers.size()));
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &composite, sizeof(composite));
		const SDL_GPUViewport viewport{0, 0, float(litWidth), float(litHeight), 0, 1};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		Count(RenderCounter::ReflectionsTraces, 1);
		return true;
	}
}
