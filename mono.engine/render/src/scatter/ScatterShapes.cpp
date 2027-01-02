#include "scatter/ScatterShapes.hpp"

#include "RendererState.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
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
			int32_t Piece, Pictured, Look;
		};

		// How many layers a piece has: a tuft has one with its blades and one with its numbers.
		uint32_t LayersOf(const ScatterShapes::Ask &ask) {
			return ask.Tuft ? 2 : ScatterShapes::LAYERS;
		}

		// How many texels wide a piece is baked that is so wide in the picture. Its quads are up to half as
		// wide again, and stems and thin leaves go missing with fewer than two texels to a pixel. 128 texels
		// take 7 MB, or half of one for a tuft, and each step down a quarter of that.
		uint32_t TileFor(float pixels) {
			return pixels > 20.0f ? 128 : pixels > 10.0f ? 64 : 32;
		}

		// The widest there is room for: after half a gigabyte of sheets new ones are at most half as wide,
		// and after twice that a quarter, so that hundreds of pieces do not fill the device.
		uint32_t MostTile(uint64_t held) {
			constexpr uint64_t ROOM = 512ull << 20;
			return held < ROOM ? 128 : held < 2 * ROOM ? 64 : 32;
		}

		uint64_t ShapeKey(const ScatterShapes::Ask &ask) {
			uint64_t key = ask.Look;
			for (const uint64_t value :
				 {uint64_t(std::bit_cast<uint32_t>(ask.Height * ask.Tall)),
				  uint64_t(std::bit_cast<uintptr_t>(ask.Pictures)),
				  ask.PictureRevision}) {
				key = (key ^ value) * 0x9e3779b97f4a7c15ull;
				key ^= key >> 29;
			}
			return key;
		}
	}

	const ScatterShapes::Sheets *ScatterShapes::Find(RendererAccess::Impl &state, const Ask &ask) {
		if (ask.Texels == nullptr) return nullptr;
		Trim(state);
		const auto [found, fresh] = Entries.try_emplace(ShapeKey(ask));
		Entry &entry = found->second;
		entry.Used = state.FrameCounter;
		// The texels came to the device with the frame that asked first.
		if (fresh) entry.Asked = state.FrameCounter;
		if (BakeFrame != state.FrameCounter) Bakes = 0;
		BakeFrame = state.FrameCounter;
		const uint32_t needs = TileFor(ask.Pixels), tile = std::min(needs, MostTile(Held));
		if (needs >= entry.Tile) entry.Needed = state.FrameCounter;
		const bool outgrown = tile > entry.Tile, idle = entry.Needed + SHAPE_IDLE_FRAMES < state.FrameCounter;
		if ((outgrown || idle) && !entry.Refused && entry.Asked != state.FrameCounter && Bakes < MOST_BAKES) {
			++Bakes;
			// The old ones serve until the new ones are there.
			Entry next{.Tile = tile, .Asked = entry.Asked, .Used = entry.Used, .Needed = state.FrameCounter};
			next.Baked = Make(state.Device, ask, next) && Bake(state, ask, next);
			if (next.Baked) {
				Drop(state.Device, entry);
				entry = next;
			} else {
				ENGINE_WARN_EVERY(10.0, "render: a piece of a stack is not baked: {}", SDL_GetError());
				entry.Refused = true;
				Drop(state.Device, next);
			}
		}
		return entry.Baked ? &entry.Pictures : nullptr;
	}

	bool ScatterShapes::Make(SDL_GPUDevice *device, const Ask &ask, Entry &entry) {
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
		info.width = LayersOf(ask) * entry.Tile;
		info.height = VARIANTS * entry.Tile;
		info.layer_count_or_depth = 1;
		info.num_levels = LEVELS;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		for (SDL_GPUTexture *&sheet : entry.Pictures) {
			if ((sheet = gpu::CreateTexture(device, &info)) == nullptr) return false;
			// Four bytes a texel, and a third more for the other levels.
			const uint64_t bytes = uint64_t(info.width) * info.height * 16 / 3;
			entry.Bytes += bytes;
			Held += bytes;
			// The second one is smooth, so half as wide will do.
			info.width /= 2;
			info.height /= 2;
		}
		return true;
	}

	bool ScatterShapes::Bake(RendererAccess::Impl &state, const Ask &ask, const Entry &entry) {
		ENGINE_PROFILE_CAT("bake scattered pieces", core::ProfileCategory::Render);
		ENGINE_DELTA("render.scatter.shapes.bake");
		if (Pipeline == nullptr)
			Pipeline = state.LoadComputePipeline("scatter-shapes.comp", 2, 0, 1, 0, 8, 8, 1);
		SDL_GPUCommandBuffer *const command =
			Pipeline != nullptr ? SDL_AcquireGPUCommandBuffer(state.Device) : nullptr;
		if (command == nullptr) return false;
		SubmissionRange timing(state.Device, command, "gpu scattered piece pictures");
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
				.Piece = int32_t(ask.Piece),
				.Pictured = ask.Pictures != nullptr ? 1 : 0,
				.Look = int32_t(look)
			};
			SDL_PushGPUComputeUniformData(command, 0, &job, sizeof(job));
			SDL_DispatchGPUCompute(pass, (LayersOf(ask) * tile + 7) / 8, (VARIANTS * tile + 7) / 8, 1);
			SDL_EndGPUComputePass(pass);
		}
		timing.End();
		return SDL_SubmitGPUCommandBuffer(command);
	}

	void ScatterShapes::Drop(SDL_GPUDevice *device, Entry &entry) {
		for (SDL_GPUTexture *&sheet : entry.Pictures)
			if (sheet != nullptr) gpu::ReleaseTexture(device, std::exchange(sheet, nullptr));
		Held -= std::exchange(entry.Bytes, 0);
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
