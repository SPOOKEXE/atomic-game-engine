// See LakeMasks.hpp.

#include "LakeMasks.hpp"

#include "../diagnostics/GpuTransfers.hpp"
#include "../resources/GpuHeap.hpp"

#include <engine/scene/planets/PlanetGround.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		// Frames that what nobody asks for is kept, and tasks at a time.
		constexpr uint64_t LAKE_KEPT_FRAMES = 600;
		constexpr size_t LAKE_MOST_TASKS = 4;

		SDL_GPUTexture *MakeLakeMask(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			uint32_t side,
			std::span<const uint8_t> texels
		) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
			info.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = info.height = side;
			info.layer_count_or_depth = info.num_levels = 1;
			SDL_GPUTexture *const made = gpu::CreateTexture(device, &info);
			SDL_GPUTransferBufferCreateInfo room{};
			room.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			room.size = uint32_t(texels.size_bytes());
			SDL_GPUTransferBuffer *const staging =
				made != nullptr ? gpu::CreateTransferBuffer(device, &room) : nullptr;
			void *const mapped =
				staging != nullptr ? SDL_MapGPUTransferBuffer(device, staging, false) : nullptr;
			if (mapped == nullptr) {
				if (staging != nullptr) gpu::ReleaseTransferBuffer(device, staging);
				if (made != nullptr) gpu::ReleaseTexture(device, made);
				return nullptr;
			}
			std::memcpy(mapped, texels.data(), texels.size_bytes());
			SDL_UnmapGPUTransferBuffer(device, staging);
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			SDL_GPUTextureTransferInfo from{};
			from.transfer_buffer = staging;
			from.pixels_per_row = from.rows_per_layer = side;
			SDL_GPUTextureRegion region{};
			region.texture = made;
			region.w = region.h = side;
			region.d = 1;
			gpu::UploadTexture(copy, &from, &region, false, texels.size_bytes(), "lake mask");
			SDL_EndGPUCopyPass(copy);
			gpu::ReleaseTransferBuffer(device, staging);
			return made;
		}
	}

	LakeMasks::~LakeMasks() {
		for (const std::unique_ptr<Ground> &ground : Grounds)
			Drop(*ground);
	}

	void LakeMasks::Drop(Ground &ground) {
		for (const std::unique_ptr<Mask> &mask : ground.Masks)
			if (mask->Texture != nullptr) gpu::ReleaseTexture(Device, std::exchange(mask->Texture, nullptr));
	}

	std::span<const water::RoundLake>
	LakeMasks::LakesOf(const std::shared_ptr<const scene::PlanetGround> &land, uint64_t frame) {
		if (land == nullptr || land->Map() == nullptr) return {};
		auto held = std::ranges::find(Grounds, land, [](const auto &ground) { return ground->Land; });
		if (held == Grounds.end()) {
			held = Grounds.insert(held, std::make_unique<Ground>());
			Ground &made = **held;
			made.Land = land;
			made.Scope.Start("find lakes", [&made] {
				made.Lakes = water::LakesOf(*made.Land->Map());
				made.Found.store(true, std::memory_order_release);
			});
		}
		Ground &ground = **held;
		ground.Seen = frame;
		if (ground.Scope.Outstanding() > 0) ground.Scope.Poll();
		if (!ground.Found.load(std::memory_order_acquire)) return {};
		return ground.Lakes;
	}

	SDL_GPUTexture *LakeMasks::MaskOf(
		SDL_GPUCommandBuffer *command, const scene::PlanetGround *land, uint32_t lake, uint64_t frame
	) {
		const auto held =
			std::ranges::find(Grounds, land, [](const auto &ground) { return ground->Land.get(); });
		if (held == Grounds.end()) return nullptr;
		Ground &ground = **held;
		auto known = std::ranges::find(ground.Masks, lake, [](const auto &mask) { return mask->Lake; });
		if (known == ground.Masks.end()) {
			if (ground.Scope.Outstanding() >= LAKE_MOST_TASKS) return nullptr;
			known = ground.Masks.insert(known, std::make_unique<Mask>());
			Mask &made = **known;
			made.Lake = lake;
			made.Side = water::LakeMaskSide(ground.Lakes[lake], *ground.Land->Map());
			ground.Scope.Start("paint lake", [&ground, &made] {
				made.Texels.resize(size_t(made.Side) * made.Side);
				water::PaintLakeMask(*ground.Land, ground.Lakes[made.Lake], made.Side, 0, made.Texels);
				made.Painted.store(true, std::memory_order_release);
			});
		}
		Mask &mask = **known;
		mask.Seen = frame;
		if (command != nullptr && mask.Texture == nullptr && !mask.Refused &&
			mask.Painted.load(std::memory_order_acquire)) {
			mask.Texture = MakeLakeMask(Device, command, mask.Side, mask.Texels);
			mask.Refused = mask.Texture == nullptr;
			mask.Texels = {};
		}
		return mask.Texture;
	}

	bool LakeMasks::Arriving() const {
		return std::ranges::any_of(Grounds, [](const auto &ground) {
			return !ground->Found.load(std::memory_order_acquire) ||
				   std::ranges::any_of(ground->Masks, [](const auto &mask) {
					   return mask->Texture == nullptr && !mask->Refused;
				   });
		});
	}

	void LakeMasks::Sweep(uint64_t frame) {
		for (const std::unique_ptr<Ground> &ground : Grounds)
			std::erase_if(ground->Masks, [&](const auto &mask) {
				// One that is being painted is written to.
				if (mask->Seen + LAKE_KEPT_FRAMES >= frame || (mask->Texture == nullptr && !mask->Refused))
					return false;
				if (mask->Texture != nullptr) gpu::ReleaseTexture(Device, mask->Texture);
				return true;
			});
		std::erase_if(Grounds, [&](const auto &ground) {
			if (ground->Seen + LAKE_KEPT_FRAMES >= frame) return false;
			Drop(*ground);
			return true;
		});
	}
}
