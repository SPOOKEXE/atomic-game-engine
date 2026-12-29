#include "scatter/ScatterShapes.hpp"

#include "RendererState.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <bit>
#include <utility>

namespace engine::render {
	namespace {
		constexpr uint64_t SHAPE_IDLE_FRAMES = 600;

		// `Job` in scatter-shapes.comp.
		struct ShapeJob {
			float Height, Tile, Level;
			int32_t Plant, Pictured, Look;
		};

		// A plant is 128 texels wide where the stack has room for that. The sheets of six plants
		// take 42 MB, those of one take 7.
		uint32_t ShapeTile(uint32_t plants) {
			constexpr uint32_t WIDEST = 128, NARROWEST = 48, HIGHEST = 1536, STEP = 16;
			return std::clamp(HIGHEST / (plants * ScatterShapes::VARIANTS) / STEP * STEP, NARROWEST, WIDEST);
		}

		uint64_t ShapeKey(const ScatterShapes::Ask &ask) {
			uint64_t key = 0x84222325cbf29ce4ull;
			for (const uint64_t value :
				 {uint64_t(ask.Text),
				  uint64_t(std::bit_cast<uint32_t>(ask.Height)),
				  uint64_t(std::bit_cast<uintptr_t>(ask.Pictures)),
				  ask.PictureRevision}) {
				key = (key ^ value) * 0x9e3779b97f4a7c15ull;
				key ^= key >> 29;
			}
			return key;
		}
	}

	const ScatterShapes::Sheets *ScatterShapes::Find(RendererAccess::Impl &state, const Ask &ask) {
		if (ask.Plants == 0 || ask.Texels == nullptr) return nullptr;
		Trim(state);
		const auto [found, fresh] = Entries.try_emplace(ShapeKey(ask));
		Entry &entry = found->second;
		entry.Used = state.FrameCounter;
		// The texels came to the device with the frame that asked first, and more views may ask in
		// one frame.
		if (fresh) entry.Asked = state.FrameCounter;
		if (entry.Baked < ask.Plants && !entry.Refused && entry.Asked != state.FrameCounter) {
			entry.Asked = state.FrameCounter;
			entry.Refused = (entry.Baked == 0 && !Make(state.Device, ask, entry)) || !Bake(state, ask, entry);
			if (entry.Refused) {
				ENGINE_WARN_EVERY(10.0, "render: the plants of a stack are not baked: {}", SDL_GetError());
				Drop(state.Device, entry);
			} else {
				++entry.Baked;
			}
		}
		return !entry.Refused && entry.Baked >= ask.Plants ? &entry.Pictures : nullptr;
	}

	bool ScatterShapes::Make(SDL_GPUDevice *device, const Ask &ask, Entry &entry) {
		entry.Tile = ShapeTile(ask.Plants);
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
		info.width = LAYERS * entry.Tile;
		info.height = ask.Plants * VARIANTS * entry.Tile;
		info.layer_count_or_depth = 1;
		info.num_levels = LEVELS;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		for (SDL_GPUTexture *&sheet : entry.Pictures) {
			if ((sheet = gpu::CreateTexture(device, &info)) == nullptr) return false;
			// The second one is smooth, so half as wide will do.
			info.width /= 2;
			info.height /= 2;
		}
		return true;
	}

	bool ScatterShapes::Bake(RendererAccess::Impl &state, const Ask &ask, const Entry &entry) {
		ENGINE_PROFILE_CAT("bake scattered plants", core::ProfileCategory::Render);
		if (Pipeline == nullptr)
			Pipeline = state.LoadComputePipeline("scatter-shapes.comp", 2, 0, 1, 0, 8, 8, 1);
		SDL_GPUCommandBuffer *const command =
			Pipeline != nullptr ? SDL_AcquireGPUCommandBuffer(state.Device) : nullptr;
		if (command == nullptr) return false;
		for (uint32_t index = 0; index < 2 * LEVELS; ++index) {
			const uint32_t look = index / LEVELS, level = index % LEVELS;
			SDL_GPUStorageTextureReadWriteBinding write{};
			write.texture = entry.Pictures[look];
			write.mip_level = level;
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, &write, 1, nullptr, 0);
			SDL_BindGPUComputePipeline(pass, Pipeline);
			SDL_GPUTexture *const pictures = ask.Pictures != nullptr ? ask.Pictures : state.FallbackTexture;
			const SDL_GPUTextureSamplerBinding reads[2]{
				{ask.Texels, state.Textures.Sampler()}, {pictures, state.Textures.Sampler()}
			};
			SDL_BindGPUComputeSamplers(pass, 0, reads, 2);
			const uint32_t tile = entry.Tile >> (level + look);
			const ShapeJob job{
				.Height = ask.Height,
				.Tile = float(tile),
				.Level = float(level),
				.Plant = int32_t(entry.Baked),
				.Pictured = ask.Pictures != nullptr ? 1 : 0,
				.Look = int32_t(look)
			};
			SDL_PushGPUComputeUniformData(command, 0, &job, sizeof(job));
			SDL_DispatchGPUCompute(pass, (LAYERS * tile + 7) / 8, (VARIANTS * tile + 7) / 8, 1);
			SDL_EndGPUComputePass(pass);
		}
		return SDL_SubmitGPUCommandBuffer(command);
	}

	void ScatterShapes::Drop(SDL_GPUDevice *device, Entry &entry) {
		for (SDL_GPUTexture *&sheet : entry.Pictures)
			if (sheet != nullptr) gpu::ReleaseTexture(device, std::exchange(sheet, nullptr));
	}

	void ScatterShapes::Trim(RendererAccess::Impl &state) {
		if (state.FrameCounter < Trimmed + 60) return;
		Trimmed = state.FrameCounter;
		std::erase_if(Entries, [&](auto &held) {
			if (held.second.Used + SHAPE_IDLE_FRAMES >= state.FrameCounter) return false;
			Drop(state.Device, held.second);
			return true;
		});
	}

	void ScatterShapes::Release(SDL_GPUDevice *device) {
		for (auto &[key, entry] : Entries)
			Drop(device, entry);
		Entries.clear();
		if (Pipeline != nullptr) SDL_ReleaseGPUComputePipeline(device, std::exchange(Pipeline, nullptr));
	}
}
