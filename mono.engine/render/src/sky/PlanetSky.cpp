// The sky of a world with round bodies, as the world's environment image and behind a view.

#include "../EnvironmentModes.hpp"
#include "../RendererState.hpp"
#include "AirModel.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::render {
	namespace {
		// Of all that the image is made from, as coarse as nobody sees: a hundredth of the height,
		// a fifth of a degree along the ground and a tenth in the way of the sun.
		uint64_t SignatureOf(const PlaceRows &rows) {
			uint64_t signature = 0x5a11e7;
			const auto put = [&](double value) {
				signature = scene::MixSignature(signature, uint64_t(int64_t(std::llround(value))));
			};
			for (int axis = 0; axis < 3; ++axis) {
				put(double(rows.Head[0][axis]) * 300.0);
				put(double(rows.Head[7][axis]) * 600.0);
			}
			put(std::log2(1.0 + std::max(double(rows.Head[1].w), 0.0) / 20.0) * 70.0);
			// The tables follow from these.
			for (const size_t row : {2, 3, 4, 5, 6, 8, 9})
				for (int part = 0; part < 4; ++part)
					signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(rows.Head[row][part]));
			return scene::MixSignature(signature, std::bit_cast<uint32_t>(rows.Head[0].w));
		}
	}

	bool Renderer::Impl::RecordPlanetEnvironment(
		const PlaceRows &place,
		SDL_GPUCommandBuffer *command,
		SDL_GPUTexture *space,
		SDL_GPUTexture *destinationTexture,
		uint32_t width,
		uint32_t height,
		uint32_t &dispatches,
		const std::function<void()> &beginWork
	) {
		ENGINE_PROFILE_CAT("planet environment compute", core::ProfileCategory::Render);
		if (command == nullptr || space == nullptr || destinationTexture == nullptr) return false;
		if (PlanetEnvironmentCompute == nullptr) {
			PlanetEnvironmentCompute = LoadComputePipeline("planet-environment.comp", 1, 0, 1, 0, 8, 8);
			if (PlanetEnvironmentCompute == nullptr) return false;
		}
		auto held = std::ranges::find(Environments, destinationTexture, &EnvironmentTarget::CloudTarget);
		if (held == Environments.end()) {
			Environments.emplace_back().CloudTarget = destinationTexture;
			held = std::prev(Environments.end());
		}
		uint64_t signature = SignatureOf(place);
		signature = scene::MixSignature(signature, EnvironmentSignature(command, space));
		signature = scene::MixSignature(signature, uint64_t(reinterpret_cast<uintptr_t>(space)));
		held->Space = space;
		if (held->Cloud.Matches(signature, command)) return true;
		beginWork();
		SDL_GPUStorageTextureReadWriteBinding destination{};
		destination.texture = destinationTexture;
		// An earlier command buffer may still read it.
		destination.cycle = true;
		SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, &destination, 1, nullptr, 0);
		if (pass == nullptr) return false;
		SDL_BindGPUComputePipeline(pass, PlanetEnvironmentCompute);
		const SDL_GPUTextureSamplerBinding source{space, Textures.Sampler()};
		SDL_BindGPUComputeSamplers(pass, 0, &source, 1);
		SDL_PushGPUComputeUniformData(command, 0, &place, sizeof(place));
		SDL_DispatchGPUCompute(pass, (width + 7) / 8, (height + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		held->Cloud.Stage(signature, command);
		++dispatches;
		return true;
	}

	SDL_GPUTexture *Renderer::Impl::SpaceOf(SDL_GPUTexture *environment) const {
		const auto held = std::ranges::find(Environments, environment, &EnvironmentTarget::CloudTarget);
		return environment != nullptr && held != Environments.end() ? held->Space : nullptr;
	}
}
