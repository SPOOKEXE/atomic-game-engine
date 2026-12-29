// AMD FidelityFX Super Resolution 2.2 as a method of the `upscale` node.
//
// The shaders are AMD's own, vendored under `resources/shaders/fidelityfx/` and
// built by our compiler from the `fsr2-*.comp` wrappers beside them. This file
// is what `ffx_fsr2.cpp` is to the SDK: the images, the constants and the order
// of the passes. `fsr2-callbacks.glsl` says where the port differs.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/core/Log.hpp>

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <span>

namespace engine::render {
	namespace {
		// The passes, by their place in `TemporalResources::Fsr2`.
		enum Pass : size_t {
			LUMINANCE,
			EXPOSURE,
			RECONSTRUCT,
			DEPTH_CLIP,
			LOCK,
			ACCUMULATE,
		};

		// The `Fsr2` block of `fsr2-callbacks.glsl`.
		struct Fsr2Uniforms {
			glm::ivec4 Sizes{0};
			glm::ivec4 Frame{0};
			glm::vec4 DeviceToView{0.0f};
			glm::vec4 Jitter{0.0f};
		};

		// Drawn pixels one texel of the luminance image stands for.
		constexpr uint32_t LUMINANCE_BLOCK = 32;

		// How device depth gives distance: `y / (depth - x)`, and the tangents of
		// the half angles. A flat projection has no distance in its depth, so it
		// is given one far away that hardly changes.
		glm::vec4 DeviceToView(const glm::mat4 &projection) {
			const glm::mat4 inverse = PassUnclip::OfScene(projection).Matrix();
			float slope = inverse[2][3];
			if (std::abs(slope) < 1e-9f) slope = -1e-9f;
			return {
				-inverse[3][3] / slope,
				1.0f / slope,
				1.0f / std::abs(projection[0][0]),
				1.0f / std::abs(projection[1][1])
			};
		}
	}

	bool TemporalResources::EnsureFsr2() {
		if (!Fsr2Tried) {
			Fsr2Tried = true;
			Fsr2[LUMINANCE] = State.LoadComputePipeline("fsr2-luminance.comp", 1, 0, 1, 1, 8, 8);
			Fsr2[EXPOSURE] = State.LoadComputePipeline("fsr2-exposure.comp", 2, 0, 1, 0, 1, 1);
			Fsr2[RECONSTRUCT] = State.LoadComputePipeline("fsr2-reconstruct.comp", 4, 0, 3, 1, 8, 8);
			Fsr2[DEPTH_CLIP] = State.LoadComputePipeline("fsr2-depth-clip.comp", 10, 1, 2, 0, 8, 8);
			Fsr2[LOCK] = State.LoadComputePipeline("fsr2-lock.comp", 1, 0, 1, 0, 8, 8);
			Fsr2[ACCUMULATE] = State.LoadComputePipeline("fsr2-accumulate.comp", 9, 0, 3, 0, 8, 8);
		}
		return std::all_of(Fsr2.begin(), Fsr2.end(), [](const SDL_GPUComputePipeline *pipeline) {
			return pipeline != nullptr;
		});
	}

	bool ViewRecording::RecordFsr2(
		const graph::RunContext &context, const Impl::NamedTexture &source, SDL_GPUTexture *&result
	) {
		const auto depth = ReadPort(context, core::Name("depth"));
		const auto velocity = ReadPort(context, core::Name("velocity"));
		const auto opaque = ReadPort(context, core::Name("opaque"));
		const auto mark = ReadPort(context, core::Name("mark"));
		const auto glass = Live.GlassTraced ? ReadPort(context, core::Name("glass")) : Impl::NamedTexture{};
		if (Prepared.Temporal == nullptr || !depth.IsValid() || !velocity.IsValid()) return false;
		TemporalView &view = *Prepared.Temporal;
		TemporalResources &temporal = *State->Temporal;
		Fsr2Images &images = view.Fsr;
		const uint32_t width = Prepared.SceneWidth, height = Prepared.SceneHeight;
		const uint32_t outWidth = Prepared.UpscaledWidth, outHeight = Prepared.UpscaledHeight;
		const uint32_t blocksWide = (width + LUMINANCE_BLOCK - 1) / LUMINANCE_BLOCK;
		const uint32_t blocksHigh = (height + LUMINANCE_BLOCK - 1) / LUMINANCE_BLOCK;
		constexpr auto HALF = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		constexpr auto SINGLE = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		constexpr auto BYTES = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		if (!temporal.EnsureFsr2()) return false;
		for (size_t index = 0; index < 2; ++index)
			if (!temporal.Ensure(view.Colour[index], outWidth, outHeight, HALF) ||
				!temporal.Ensure(images.LockStatus[index], outWidth, outHeight, HALF) ||
				!temporal.Ensure(images.LumaHistory[index], outWidth, outHeight, BYTES) ||
				!temporal.Ensure(images.Velocity[index], width, height, HALF) ||
				!temporal.Ensure(images.Exposure[index], 1, 1, SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT))
				return false;
		if (!temporal.Ensure(images.Luminance, blocksWide, blocksHigh, HALF) ||
			!temporal.Ensure(images.Depth, width, height, SINGLE) ||
			!temporal.Ensure(images.LockLuma, width, height, SINGLE) ||
			!temporal.Ensure(images.Locks, width, height, SINGLE) ||
			!temporal.Ensure(images.Reactive, width, height, BYTES) ||
			!temporal.Ensure(images.Prepared, width, height, HALF) ||
			!temporal.Reserve(
				images.PreviousDepth,
				images.PreviousDepthCapacity,
				width * height * static_cast<uint32_t>(sizeof(uint32_t)),
				SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE
			))
			return false;

		const bool history = view.Ready && view.KeptPhase + 1 == view.Phase;
		const size_t now = view.Phase & 1, before = 1 - now;
		const Fsr2Uniforms uniforms{
			{int(width), int(height), int(outWidth), int(outHeight)},
			{int(blocksWide),
			 int(blocksHigh),
			 history ? int(view.Phase) : 0,
			 (opaque.IsValid() ? 1 : 0) | (mark.IsValid() ? 2 : 0) | (Live.LightTraced ? 4 : 0) |
				 (glass.IsValid() ? 8 : 0)},
			DeviceToView(Prepared.OutputMatrices.Projection),
			{view.Jitter.x,
			 view.Jitter.y,
			 float(JitterPhases(Prepared.Pipeline->Upscale.Scale)),
			 view.SinceLast}
		};
		SDL_PushGPUComputeUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));

		const auto run = [&](Pass which,
							 std::initializer_list<SDL_GPUTexture *> reads,
							 std::initializer_list<SDL_GPUTexture *> writes,
							 bool writesDepth,
							 uint32_t groupsWide,
							 uint32_t groupsHigh) {
			std::array<SDL_GPUStorageTextureReadWriteBinding, 3> targets{};
			std::transform(writes.begin(), writes.end(), targets.begin(), [](SDL_GPUTexture *texture) {
				return SDL_GPUStorageTextureReadWriteBinding{texture, 0, 0, true, 0, 0, 0};
			});
			const SDL_GPUStorageBufferReadWriteBinding depths{
				// The reconstruction adds to what the luminance pass emptied.
				images.PreviousDepth,
				which == LUMINANCE,
				0,
				0,
				0
			};
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(
				Live.Command,
				targets.data(),
				static_cast<uint32_t>(writes.size()),
				writesDepth ? &depths : nullptr,
				writesDepth ? 1 : 0
			);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, temporal.Fsr2[which]);
			std::array<SDL_GPUTextureSamplerBinding, 10> samplers{};
			std::transform(reads.begin(), reads.end(), samplers.begin(), [&](SDL_GPUTexture *texture) {
				return SDL_GPUTextureSamplerBinding{texture, Live.Sampler};
			});
			SDL_BindGPUComputeSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(reads.size()));
			if (which == DEPTH_CLIP) SDL_BindGPUComputeStorageBuffers(pass, 0, &images.PreviousDepth, 1);
			SDL_DispatchGPUCompute(pass, groupsWide, groupsHigh, 1);
			SDL_EndGPUComputePass(pass);
			Result.ComputeDispatches++;
			return true;
		};
		const uint32_t wide = (width + 7) / 8, high = (height + 7) / 8;
		SDL_GPUTexture *const blank = State->FallbackTexture;
		const auto previous = [&](const std::array<TemporalImage, 2> &pair) {
			return history ? pair[before].Texture : blank;
		};
		const bool ran =
			run(LUMINANCE, {source.Texture}, {images.Luminance.Texture}, true, blocksWide, blocksHigh) &&
			run(EXPOSURE,
				{images.Luminance.Texture, previous(images.Exposure)},
				{images.Exposure[now].Texture},
				false,
				1,
				1) &&
			run(RECONSTRUCT,
				{source.Texture, depth.Texture, velocity.Texture, images.Exposure[now].Texture},
				{images.Velocity[now].Texture, images.Depth.Texture, images.LockLuma.Texture},
				true,
				wide,
				high) &&
			run(DEPTH_CLIP,
				{source.Texture,
				 opaque.IsValid() ? opaque.Texture : source.Texture,
				 depth.Texture,
				 velocity.Texture,
				 images.Exposure[now].Texture,
				 images.Velocity[now].Texture,
				 previous(images.Velocity),
				 images.Depth.Texture,
				 mark.IsValid() ? mark.Texture : blank,
				 glass.IsValid() ? glass.Texture : blank},
				{images.Reactive.Texture, images.Prepared.Texture},
				false,
				wide,
				high) &&
			run(LOCK, {images.LockLuma.Texture}, {images.Locks.Texture}, false, wide, high) &&
			run(ACCUMULATE,
				{images.Exposure[now].Texture,
				 images.Reactive.Texture,
				 images.Velocity[now].Texture,
				 previous(view.Colour),
				 previous(images.LockStatus),
				 images.Prepared.Texture,
				 images.Luminance.Texture,
				 previous(images.LumaHistory),
				 images.Locks.Texture},
				{view.Colour[now].Texture, images.LockStatus[now].Texture, images.LumaHistory[now].Texture},
				false,
				(outWidth + 7) / 8,
				(outHeight + 7) / 8);
		if (!ran) return false;
		view.KeptPhase = view.Phase;
		result = view.Colour[now].Texture;
		return true;
	}
}
