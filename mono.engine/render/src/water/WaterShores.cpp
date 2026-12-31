// Shore maps on the device, for `engine-water-shore.glsl`.

#include "../diagnostics/GpuTransfers.hpp"
#include "../resources/GpuHeap.hpp"
#include "WaterGpu.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		constexpr SDL_GPUTextureFormat SHORE_FORMAT = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
		// Frames an image outlives the last one that asked for it.
		constexpr uint64_t SHORE_KEPT_FRAMES = 120;

		static_assert(sizeof(water::ShoreCell) == sizeof(glm::vec4));
		static_assert(sizeof(water::ShoreWay) == sizeof(glm::vec4));
		static_assert(sizeof(water::ShoreWall) == sizeof(glm::vec4));

		SDL_GPUTexture *MakeShoreImages(
			SDL_GPUDevice *device,
			uint32_t width,
			uint32_t height,
			uint32_t images,
			SDL_GPUTextureType type = SDL_GPU_TEXTURETYPE_2D_ARRAY,
			SDL_GPUTextureFormat format = SHORE_FORMAT
		) {
			SDL_GPUTextureCreateInfo info{};
			info.type = type;
			info.format = format;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = images;
			info.num_levels = 1;
			return gpu::CreateTexture(device, &info);
		}

		bool FillShoreImage(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *images,
			uint32_t layer,
			uint32_t width,
			uint32_t height,
			std::span<const std::byte> rows
		) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = static_cast<uint32_t>(rows.size());
			SDL_GPUTransferBuffer *const transfer = gpu::CreateTransferBuffer(device, &info);
			void *const mapped =
				transfer != nullptr ? SDL_MapGPUTransferBuffer(device, transfer, false) : nullptr;
			if (mapped != nullptr) {
				std::memcpy(mapped, rows.data(), rows.size());
				SDL_UnmapGPUTransferBuffer(device, transfer);
				SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
				const SDL_GPUTextureTransferInfo source{transfer, 0, width, height};
				SDL_GPUTextureRegion target{};
				target.texture = images;
				target.layer = layer;
				target.w = width;
				target.h = height;
				target.d = 1;
				gpu::UploadTexture(copy, &source, &target, false, info.size, "water shore");
				SDL_EndGPUCopyPass(copy);
				Count(RenderCounter::WaterUploadBytes, info.size);
			}
			if (transfer != nullptr) gpu::ReleaseTransferBuffer(device, transfer);
			return mapped != nullptr;
		}
	}

	bool WaterResources::UploadShores(
		SDL_GPUCommandBuffer *command, const water::WaterField &field, uint64_t frame
	) {
		if (NoShore == nullptr) {
			NoShore = MakeShoreImages(Device, 1, 1, 1);
			const glm::vec4 none{};
			if (NoShore == nullptr ||
				!FillShoreImage(Device, command, NoShore, 0, 1, 1, std::as_bytes(std::span(&none, 1))))
				return false;
		}
		if (NoMemory == nullptr) {
			NoMemory = MakeShoreImages(
				Device, 1, 1, 1, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
			);
			// `NEVER_WET` in `water-shore-memory.glsl`.
			const uint64_t dry = glm::packHalf4x16(glm::vec4(0.0f, 0.0f, 0.0f, -8.0f));
			if (NoMemory == nullptr ||
				!FillShoreImage(Device, command, NoMemory, 0, 1, 1, std::as_bytes(std::span(&dry, 1))))
				return false;
		}
		for (const water::CompiledWater &body : field.Bodies)
			for (const auto &map : {body.Shore.Map, body.Shore.Last}) {
				if (map == nullptr) continue;
				auto held = std::ranges::find(Shores, map, &WaterShoreImage::Map);
				if (held == Shores.end()) {
					ENGINE_PROFILE_CAT("water shore map room", core::ProfileCategory::Render);
					SDL_GPUTexture *const rows = MakeShoreImages(
						Device,
						static_cast<uint32_t>(map->CellsX),
						static_cast<uint32_t>(map->CellsZ),
						WaterShoreImage::Layers(*map)
					);
					if (rows == nullptr) {
						// The sea goes on without it.
						if (!std::exchange(RoomReported, true))
							ENGINE_WARN(
								"water: no room for a shore of {} by {} cells", map->CellsX, map->CellsZ
							);
						continue;
					}
					Shores.push_back({map, rows, 0, frame, EmptyReachOf(*map)});
					held = Shores.end() - 1;
				}
				held->UsedFrame = frame;
			}
		std::erase_if(Shores, [&](const WaterShoreImage &held) {
			if (held.UsedFrame + SHORE_KEPT_FRAMES >= frame) return false;
			// A panel that was hidden for a while finds its surf as it left it.
			for (const auto &[owner, set] : Worlds)
				if (std::ranges::any_of(set.Field.Bodies, [&](const water::CompiledWater &body) {
						return body.Shore.Map == held.Map || body.Shore.Last == held.Map;
					}))
					return false;
			gpu::ReleaseTexture(Device, held.Rows);
			return true;
		});
		const auto next =
			std::ranges::find_if(Shores, [](const WaterShoreImage &held) { return !held.IsWhole(); });
		if (next == Shores.end() || std::exchange(ShoreFilledFrame, frame) == frame) return true;
		ENGINE_PROFILE_CAT("water shore map", core::ProfileCategory::Render);
		ENGINE_DELTA("render.water.shores.upload");
		const water::ShoreMap &map = *next->Map;
		const std::span<const std::byte> rows = next->Filled == 0 ? std::as_bytes(std::span(map.Cells))
												: next->Filled > map.Ways.size()
													? std::as_bytes(std::span(map.Walls))
													: std::as_bytes(std::span(map.Ways[next->Filled - 1]));
		if (!FillShoreImage(
				Device,
				command,
				next->Rows,
				next->Filled,
				static_cast<uint32_t>(map.CellsX),
				static_cast<uint32_t>(map.CellsZ),
				rows
			))
			// Nothing of it was sent, and the next frame tries again.
			return true;
		if (next->Filled > 0) MarkReach(map, next->Filled - 1, next->Reach);
		next->Filled++;
		return true;
	}

	bool WaterResources::UploadShores(SDL_GPUCommandBuffer *command, WaterSet &set, uint64_t frame) {
		if (!UploadShores(command, set.Field, frame)) return false;
		std::erase_if(set.Shown, [&](const WaterShoreShown &shown) {
			const auto body = std::ranges::find(set.Field.Bodies, shown.Body, &water::CompiledWater::Body);
			return body == set.Field.Bodies.end() || body->Shore.Map == nullptr;
		});
		for (const water::CompiledWater &body : set.Field.Bodies) {
			if (body.Shore.Map == nullptr) continue;
			const water::ShoreView whole = ShownShore(body.Shore);
			auto shown = std::ranges::find(set.Shown, body.Body, &WaterShoreShown::Body);
			if (whole.Map != nullptr) {
				if (shown == set.Shown.end()) shown = set.Shown.emplace(set.Shown.end());
				*shown = {body.Body, whole, body.Position};
			} else {
				if (shown == set.Shown.end()) continue;
				// Neither map has arrived, so what was drawn last stays where it lies in the world.
				shown->View = ShownShore(shown->View);
				if (shown->View.Map == nullptr) {
					// Nobody drew it for so long that its images are gone.
					set.Shown.erase(shown);
					continue;
				}
				shown->View.Corner = shown->View.Corner + (body.Position - shown->Position);
				shown->Position = body.Position;
				core::Metrics::Count("water.shore_held", 1.0);
			}
			for (WaterShoreImage &image : Shores)
				if (image.Map == shown->View.Map || image.Map == shown->View.Last) image.UsedFrame = frame;
		}
		return true;
	}

	water::ShoreView WaterSet::ShoreOf(ecs::Entity body) const {
		const auto shown = std::ranges::find(Shown, body, &WaterShoreShown::Body);
		return shown != Shown.end() ? shown->View : water::ShoreView{};
	}

	bool WaterResources::IsFillingShores(const water::WaterField &field, uint64_t frame) const {
		return std::ranges::any_of(Shores, [&](const WaterShoreImage &held) {
			// No frame goes on filling the map of water that is out of sight.
			return !held.IsWhole() && held.UsedFrame + 2 >= frame &&
				   std::ranges::any_of(field.Bodies, [&](const water::CompiledWater &body) {
					   return held.Map == body.Shore.Map || held.Map == body.Shore.Last;
				   });
		});
	}

	water::ShoreView WaterResources::ShownShore(const water::ShoreView &shore) const {
		const auto isThere = [&](const std::shared_ptr<const water::ShoreMap> &map) {
			const auto held = std::ranges::find(Shores, map, &WaterShoreImage::Map);
			return map != nullptr && held != Shores.end() && held->IsWhole();
		};
		water::ShoreView shown = shore;
		if (!isThere(shown.Map)) {
			shown.Map = std::exchange(shown.Last, nullptr);
			shown.Corner = shown.Corner + std::exchange(shown.LastShift, {});
			shown.Share = 1.0f;
			if (!isThere(shown.Map)) return {};
		}
		if (!isThere(shown.Last)) {
			// Taking over from the open sea is for the first map alone. In the place of one that is
			// missing it would drown the beach.
			if (shown.Last != nullptr) shown.Share = 1.0f;
			shown.Last = nullptr;
			shown.LastShift = {};
		}
		return shown;
	}

	WaterShoreRow
	WaterResources::ShoreRowOf(const water::ShoreView &shore, std::array<SDL_GPUTexture *, 2> &images) const {
		images = {NoShore, NoShore};
		const water::ShoreView shown = ShownShore(shore);
		if (shown.Map == nullptr) return {};
		images[0] = std::ranges::find(Shores, shown.Map, &WaterShoreImage::Map)->Rows;
		if (shown.Last != nullptr)
			images[1] = std::ranges::find(Shores, shown.Last, &WaterShoreImage::Map)->Rows;
		const water::ShoreMap &map = *shown.Map;
		return {
			{shown.Corner.X, shown.Corner.Z, map.CellMetres, shown.Share},
			{static_cast<float>(map.CellsX),
			 static_cast<float>(map.CellsZ),
			 static_cast<float>(map.Ways.size()),
			 shown.Last != nullptr ? static_cast<float>(shown.Last->Ways.size()) : 0.0f},
			{shown.LastShift.X,
			 shown.LastShift.Z,
			 map.Walls.empty() ? 0.0f : 1.0f,
			 shown.Last == nullptr || shown.Last->Walls.empty() ? 0.0f : 1.0f}
		};
	}
}
