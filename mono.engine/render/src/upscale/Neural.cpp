// The engine's own network as a method of the `upscale` node.
//
// It takes the place of `temporal-upscale.comp`: the same hints about what moved and
// what came into sight go in, and what comes out are the weights by which each output
// pixel is mixed from its history and the drawn samples around it. Four compute passes,
// whose weights are numbers in the shaders; `neural-common.glsl` names them, and
// `scripts/neural-upscaler` trains the network and writes them.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "upscale/TemporalViews.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>

namespace engine::render {
	namespace {
		// The passes, by their place in `TemporalResources::Neural`.
		enum NeuralPass : size_t { GATHER, FIRST, MIDDLE, RESOLVE };

		constexpr auto FORMAT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		constexpr uint32_t LAYERS = NeuralImages::LAYERS;

		// The `Neural` block of `neural-common.glsl`.
		struct NeuralUniforms {
			glm::ivec4 Drawn{0};
			glm::vec4 Jitter{0.0f};
			glm::mat4 Reprojection{1.0f};
			glm::vec4 Eye{0.0f};
		};
	}

	bool TemporalResources::EnsureNeural() {
		if (!NeuralTried) {
			NeuralTried = true;
			Neural[GATHER] = State.LoadComputePipeline("neural-gather.comp", 7, 0, 8, 0, 8, 8);
			Neural[FIRST] = State.LoadComputePipeline("neural-first.comp", 6, 0, LAYERS, 0, 8, 8);
			Neural[MIDDLE] = State.LoadComputePipeline("neural-middle.comp", LAYERS, 0, LAYERS, 0, 8, 8);
			Neural[RESOLVE] = State.LoadComputePipeline("neural-resolve.comp", 4 + LAYERS, 0, 4, 0, 8, 8);
		}
		return std::ranges::all_of(Neural, [](const auto *pipeline) { return pipeline != nullptr; });
	}

	bool ViewRecording::RecordNeural(
		const graph::RunContext &context, const Impl::NamedTexture &source, SDL_GPUTexture *&result
	) {
		const uint32_t width = Prepared.SceneWidth, height = Prepared.SceneHeight;
		// Four output pixels for each drawn one, which `OpenTarget` sees to.
		if (Prepared.UpscaledWidth != 2 * width || Prepared.UpscaledHeight != 2 * height) return false;
		TemporalResources &temporal = *State->Temporal;
		if (Prepared.Temporal == nullptr || State->Backend == "webgpu" || !temporal.EnsureNeural())
			return false;
		TemporalView &view = *Prepared.Temporal;
		NeuralImages &images = temporal.Network;
		temporal.NetworkFrame = State->FrameCounter;
		for (auto &pair : view.NeuralState)
			for (TemporalImage &image : pair)
				if (!temporal.Ensure(image, width, height, FORMAT)) return false;
		for (TemporalImage &image : view.Colour)
			if (!temporal.Ensure(image, 2 * width, 2 * height, FORMAT)) return false;
		// Only this frame's, so all views share those of the largest.
		const auto shared = [&](TemporalImage &image, uint32_t wide, uint32_t high) {
			return temporal.Ensure(image, std::max(image.Width, wide), std::max(image.Height, high), FORMAT);
		};
		if (!shared(images.History, 2 * width, 2 * height)) return false;
		for (TemporalImage &image : images.Features)
			if (!shared(image, width, height)) return false;
		for (TemporalImage &image : images.Box)
			if (!shared(image, width, height)) return false;
		for (auto &layer : images.Layers)
			for (TemporalImage &image : layer)
				if (!shared(image, width, height)) return false;

		const bool history = view.Ready && view.KeptPhase + 1 == view.Phase;
		const size_t now = view.Phase & 1, before = 1 - now;
		if (!RecordUpscaleHints(context, source, history)) return false;
		const NeuralUniforms uniforms{
			{int(width), int(height), 0, 0},
			{view.Jitter.x, view.Jitter.y, history ? 1.0f : 0.0f, 0.0f},
			view.Reprojection(),
			// A metre away, half the picture is one over this part of the projection high.
			{2.0f / (std::abs(view.Projection[1][1]) * float(height)), 0.0f, 0.0f, 0.0f}
		};
		SDL_PushGPUComputeUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));

		const auto run = [&](NeuralPass which,
							 std::span<SDL_GPUTexture *const> reads,
							 std::span<SDL_GPUTexture *const> writes) {
			std::array<SDL_GPUStorageTextureReadWriteBinding, 8> targets{};
			std::ranges::transform(writes, targets.begin(), [](SDL_GPUTexture *texture) {
				return SDL_GPUStorageTextureReadWriteBinding{texture, 0, 0, true, 0, 0, 0};
			});
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(
				Live.Command, targets.data(), static_cast<uint32_t>(writes.size()), nullptr, 0
			);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, temporal.Neural[which]);
			std::array<SDL_GPUTextureSamplerBinding, 4 + LAYERS> samplers{};
			std::ranges::transform(reads, samplers.begin(), [&](SDL_GPUTexture *texture) {
				return SDL_GPUTextureSamplerBinding{texture, Live.Sampler};
			});
			SDL_BindGPUComputeSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(reads.size()));
			SDL_DispatchGPUCompute(pass, (width + 7) / 8, (height + 7) / 8, 1);
			SDL_EndGPUComputePass(pass);
			Result.ComputeDispatches++;
			return true;
		};
		SDL_GPUTexture *const blank = State->FallbackTexture;
		const auto &features = images.Features;
		std::array<std::array<SDL_GPUTexture *, LAYERS>, 2> layers{};
		std::array<SDL_GPUTexture *, 4 + LAYERS> answers{
			images.History.Texture, features[0].Texture, images.Box[0].Texture, images.Box[1].Texture
		};
		for (size_t index = 0; index < LAYERS; ++index) {
			for (size_t layer = 0; layer < 2; ++layer)
				layers[layer][index] = images.Layers[layer][index].Texture;
			answers[4 + index] = layers[1][index];
		}
		const std::array gathered{
			images.History.Texture,
			features[0].Texture,
			features[1].Texture,
			features[2].Texture,
			features[3].Texture,
			features[4].Texture,
			images.Box[0].Texture,
			images.Box[1].Texture
		};
		const std::array last{
			source.Texture,
			view.Hints[now].Texture,
			view.Surface[now].Texture,
			history ? view.Colour[before].Texture : blank,
			history ? view.NeuralState[before][0].Texture : blank,
			history ? view.NeuralState[before][1].Texture : blank,
			history ? view.NeuralState[before][2].Texture : blank
		};
		const std::array kept{
			view.Colour[now].Texture,
			view.NeuralState[now][0].Texture,
			view.NeuralState[now][1].Texture,
			view.NeuralState[now][2].Texture
		};
		if (!run(GATHER, last, gathered) || !run(FIRST, std::span(gathered).first(6), layers[0]) ||
			!run(MIDDLE, layers[0], layers[1]) || !run(RESOLVE, answers, kept))
			return false;
		view.KeptPhase = view.Phase;
		result = view.Colour[now].Texture;
		return true;
	}
}
