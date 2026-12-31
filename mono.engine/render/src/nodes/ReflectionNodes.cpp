// The `screen-space-reflections` node: a nearest-depth pyramid over linear
// depth (the culling pyramid's `hzb-reduce.comp` in nearest mode), a
// hierarchical trace (`ssr-trace.comp`) and an additive composite through
// Fresnel (`ssr-composite.frag`). `Lighting.ScreenSpaceReflections` picks off, half
// or full resolution for the trace. Baked `ReflectionProbe`s give what a ray does not find on the
// screen, and with the screen off they are all there is.

#include "NearestBoxes.hpp"
#include "ReflectionBoxes.hpp"
#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"
#include "weather/RainGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/raytrace/ReflectionPicture.hpp>

#include <algorithm>
#include <array>
#include <span>

namespace engine::render {
	namespace {
		// Pyramid levels at most; past this the coarsest level is a few texels.
		constexpr uint32_t REFLECTION_LEVELS = 10;
		// Trace steps a ray may take.
		constexpr float REFLECTION_STEPS = 128.0f;
		// The ray's allowance behind a surface, per metre of its depth.
		constexpr float REFLECTION_THICKNESS = 0.02f;

		struct ScreenTraceUniforms {
			glm::mat4 ViewProjection{1.0f};
			PassUnclip InverseViewProjection;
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
			PassUnclip InverseViewProjection;
			glm::vec4 CameraDepth{};
			glm::vec4 Eye{};
			glm::vec4 Geometry{};
		};
	}

	SDL_GPUTexture *ReflectionPictureFor(
		const RendererAccess::Impl &state, const scene::ReflectionProbeState &probe, uint32_t &side
	) {
		SDL_GPUTexture *const picture = state.Textures.Find(probe.Baked, state.ActiveContentOwner);
		uint32_t width = 0, height = 0;
		if (picture == nullptr ||
			!state.Textures.SizeOf(probe.Baked, width, height, state.ActiveContentOwner))
			return nullptr;
		side = height > 2 * ReflectionPicture::BORDER ? height - 2 * ReflectionPicture::BORDER : 0;
		return side >= scene::MINIMUM_REFLECTION_RESOLUTION && ReflectionPictureOf(side).Width == width
				   ? picture
				   : nullptr;
	}

	ReflectionBoxRow ReflectionRowOf(const scene::ReflectionProbeState &probe, uint32_t side) {
		const auto row = [&probe](const core::Vector3 &axis) {
			const core::Vector3 out = probe.Frame.VectorToWorldSpace(axis);
			return glm::vec4(out.X, out.Y, out.Z, -out.Dot(probe.Frame.Position));
		};
		const ReflectionPicture picture = ReflectionPictureOf(side);
		return {
			row({1, 0, 0}),
			row({0, 1, 0}),
			row({0, 0, 1}),
			{probe.Size.X * 0.5f, probe.Size.Y * 0.5f, probe.Size.Z * 0.5f, probe.Fade},
			{probe.Offset.X, probe.Offset.Y, probe.Offset.Z, probe.Intensity},
			{1.0f / float(picture.Width),
			 1.0f / float(picture.Height),
			 float(side),
			 float(picture.Levels - 1)}
		};
	}

	ReflectionBoxes ReflectionBoxesFor(const RendererAccess::Impl &state, const core::Vector3 &eye) {
		uint32_t side = 0;
		std::array<size_t, MOST_REFLECTION_BOXES> nearest{};
		ReflectionBoxes seen;
		seen.Count = NearestBoxes(
			std::span<const scene::ReflectionProbeState>(
				state.ReflectionProbes.data(), state.ReflectionProbeCount
			),
			eye,
			[&](const scene::ReflectionProbeState &probe) {
				return ReflectionPictureFor(state, probe, side) != nullptr;
			},
			nearest
		);
		for (size_t index = 0; index < seen.Count; ++index) {
			const scene::ReflectionProbeState &probe = state.ReflectionProbes[nearest[index]];
			seen.Pictures[index] = ReflectionPictureFor(state, probe, side);
			seen.Uniforms.Boxes[index] = ReflectionRowOf(probe, side);
		}
		seen.Uniforms.Count = {float(seen.Count), REFLECTION_ROUGHNESS_CUTOFF, 0.0f, 0.0f};
		return seen;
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
				if (level != nullptr) gpu::ParkTarget(Device, level);
				level = nullptr;
			}
			if (Pyramid != nullptr) gpu::ParkTarget(Device, Pyramid);
			if (Reflection != nullptr) gpu::ParkTarget(Device, Reflection);
			Pyramid = Reflection = nullptr;
			Width = Height = LevelCount = ReflectionWidth = ReflectionHeight = 0;
		}

		// @param image The format of the lit image the reflections go over.
		bool EnsurePipelines(RendererAccess::Impl &state, SDL_GPUTextureFormat image) {
			if (PipelinesTried) return Seed && Reduce && Trace && Composite;
			PipelinesTried = true;
			Seed = state.LoadComputePipeline("hzb-seed.comp", 1, 0, 1, 0, 8, 8);
			Reduce = state.LoadComputePipeline("hzb-reduce.comp", 1, 0, 1, 0, 8, 8);
			Trace = state.LoadComputePipeline(
				"ssr-trace.comp", 6 + uint32_t(MOST_REFLECTION_BOXES), 0, 1, 0, 8, 8, 2
			);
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

		// @param walks Whether rays look at the screen, which takes the pyramid.
		bool EnsureTargets(
			uint32_t width, uint32_t height, uint32_t traceWidth, uint32_t traceHeight, bool walks
		) {
			if (Width == width && Height == height && ReflectionWidth == traceWidth &&
				ReflectionHeight == traceHeight && Reflection != nullptr && (Pyramid != nullptr) == walks)
				return true;
			ReleaseTargets();
			uint32_t levelWidth = width, levelHeight = height, count = 0;
			while (walks && count < REFLECTION_LEVELS) {
				SDL_GPUTextureCreateInfo info{};
				info.type = SDL_GPU_TEXTURETYPE_2D;
				info.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
				info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
				info.width = levelWidth;
				info.height = levelHeight;
				info.layer_count_or_depth = 1;
				info.num_levels = 1;
				Levels[count] = gpu::TakeTarget(Device, &info);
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
			if (walks) Pyramid = gpu::TakeTarget(Device, &pyramid);
			SDL_GPUTextureCreateInfo reflection{};
			reflection.type = SDL_GPU_TEXTURETYPE_2D;
			reflection.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			reflection.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			reflection.width = traceWidth;
			reflection.height = traceHeight;
			reflection.layer_count_or_depth = 1;
			reflection.num_levels = 1;
			Reflection = gpu::TakeTarget(Device, &reflection);
			if ((walks && Pyramid == nullptr) || Reflection == nullptr) {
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

	bool ViewRecording::ReflectionsIdle() const {
		if (!State->Caps.HasCompute) return true;
		return State->ScreenSpaceReflections == scene::ScreenSpaceReflectionsQuality::Off && !ProbesReflect();
	}

	bool ViewRecording::ProbesReflect() const {
		if (!State->Caps.HasCompute || Prepared.Refuses(scene::RenderFeature::Reflections)) return false;
		uint32_t side = 0;
		return std::any_of(
			State->ReflectionProbes.begin(),
			State->ReflectionProbes.begin() + std::ptrdiff_t(State->ReflectionProbeCount),
			[&](const scene::ReflectionProbeState &probe) {
				return ReflectionPictureFor(*State, probe, side) != nullptr;
			}
		);
	}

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
		const bool walks = quality != scene::ScreenSpaceReflectionsQuality::Off;
		const uint32_t divisor = quality == scene::ScreenSpaceReflectionsQuality::Half ? 2u : 1u;
		const uint32_t traceWidth = std::max(litWidth / divisor, 1u),
					   traceHeight = std::max(litHeight / divisor, 1u);
		if (!reflections.EnsureTargets(width, height, traceWidth, traceHeight, walks)) {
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
		if (walks) {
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
		ScreenTraceUniforms trace;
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
			walks ? REFLECTION_STEPS : 0.0f
		};
		trace.Pyramid = glm::vec4{float(width), float(height), 0.0f, 0.0f};
		trace.Options = glm::vec4{
			0.0f, REFLECTION_THICKNESS, environment.IsValid() ? 1.0f : 0.0f, Prepared.Uniforms.Planes.x
		};
		if (rainMap) {
			trace.RainMap = rain->Rows;
			trace.RainState =
				glm::vec4{0.0f, 0.0f, 1.0f / float(RAIN_MAP_RESOLUTION), rain->DepthUnitsPerMetre};
		}
		const ReflectionBoxes boxes = ReflectionBoxesFor(*State, {trace.Eye.x, trace.Eye.y, trace.Eye.z});
		{
			const SDL_GPUStorageTextureReadWriteBinding output{reflections.Reflection, 0, 0, true, 0, 0, 0};
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Live.Command, &output, 1, nullptr, 0);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, reflections.Trace);
			SDL_GPUSampler *const linear = State->Textures.Sampler();
			std::array<SDL_GPUTextureSamplerBinding, 6 + MOST_REFLECTION_BOXES> samplers{
				SDL_GPUTextureSamplerBinding{lit.Texture, linear},
				// The pyramid's first level is the depth itself.
				SDL_GPUTextureSamplerBinding{walks ? reflections.Pyramid : depth.Texture, nearest},
				SDL_GPUTextureSamplerBinding{normal.Texture, nearest},
				SDL_GPUTextureSamplerBinding{material.Texture, nearest},
				SDL_GPUTextureSamplerBinding{
					environment.IsValid() ? environment.Texture : State->FallbackTexture, linear
				},
				SDL_GPUTextureSamplerBinding{rainMap ? rain->Depth : State->FallbackTexture, linear},
			};
			for (size_t box = 0; box < MOST_REFLECTION_BOXES; ++box)
				samplers[6 + box] = {
					box < boxes.Count ? boxes.Pictures[box] : State->FallbackTexture, linear
				};
			SDL_BindGPUComputeSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(samplers.size()));
			SDL_PushGPUComputeUniformData(Live.Command, 0, &trace, sizeof(trace));
			SDL_PushGPUComputeUniformData(Live.Command, 1, &boxes.Uniforms, sizeof(boxes.Uniforms));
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
		Count(RenderCounter::ReflectionsTraces, walks ? 1 : 0);
		Count(RenderCounter::ReflectionsProbes, boxes.Count);
		return true;
	}
}
