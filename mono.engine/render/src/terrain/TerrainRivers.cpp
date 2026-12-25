// See `TerrainRivers.hpp`.

#include "TerrainRivers.hpp"

#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/water/RiverChannels.hpp>

#include <glm/packing.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <utility>

namespace engine::render {
	namespace {
		constexpr uint32_t POND = 1u << 31;

		SDL_GPUBuffer *
		SendWords(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, std::span<const uint32_t> words) {
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			info.size = uint32_t(words.size_bytes());
			SDL_GPUTransferBufferCreateInfo way{};
			way.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			way.size = info.size;
			SDL_GPUBuffer *buffer = gpu::CreateBuffer(device, &info);
			SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(device, &way);
			void *const mapped =
				staging != nullptr ? SDL_MapGPUTransferBuffer(device, staging, false) : nullptr;
			SDL_GPUCopyPass *const copy =
				buffer != nullptr && mapped != nullptr ? SDL_BeginGPUCopyPass(command) : nullptr;
			if (mapped != nullptr) {
				if (copy != nullptr) std::memcpy(mapped, words.data(), words.size_bytes());
				SDL_UnmapGPUTransferBuffer(device, staging);
			}
			if (copy != nullptr) {
				const SDL_GPUTransferBufferLocation from{staging, 0};
				const SDL_GPUBufferRegion to{buffer, 0, info.size};
				gpu::UploadBuffer(copy, &from, &to, false, "terrain rivers");
				SDL_EndGPUCopyPass(copy);
			} else if (buffer != nullptr)
				gpu::ReleaseBuffer(device, std::exchange(buffer, nullptr));
			if (staging != nullptr) gpu::ReleaseTransferBuffer(device, staging);
			return buffer;
		}
	}

	TerrainRiverTable PackTerrainRivers(const scene::RiverNetwork &network) {
		ENGINE_PROFILE_CAT("pack terrain rivers", core::ProfileCategory::Render);
		const std::span<const uint32_t> starts = network.SquareStarts(), entries = network.SquareEntries();
		const std::span<const scene::RiverPoint> points = network.Points();
		const std::span<const scene::RiverPond> ponds = network.Ponds();
		TerrainRiverTable table;
		table.Narrowest = std::numeric_limits<float>::max();
		table.FirstEntry = uint32_t(starts.size());
		table.FirstRow = uint32_t(starts.size() + entries.size() + 3) & ~3u;
		table.Words.reserve(table.FirstRow + (points.size() + 2 * ponds.size()) * 4);
		table.Words.assign(starts.begin(), starts.end());
		for (const uint32_t entry : entries)
			table.Words.push_back(
				entry < points.size() ? entry : uint32_t(points.size() + 2 * (entry - points.size())) | POND
			);
		table.Words.resize(table.FirstRow, 0);
		const auto row = [&](float x, float y, float z, uint32_t w) {
			for (const float value : {x, y, z})
				table.Words.push_back(std::bit_cast<uint32_t>(value));
			table.Words.push_back(w);
		};
		for (size_t at = 0; at < points.size(); ++at) {
			const scene::RiverPoint &point = points[at];
			const scene::RiverPoint &next = points[std::min(at + 1, points.size() - 1)];
			table.Narrowest = std::min(table.Narrowest, point.Width);
			// Of the piece that starts here. The last point of a stretch starts none.
			const float way = std::hypot(next.X - point.X, next.Z - point.Z);
			const float slope = std::max(point.Y - next.Y, 0.0f) / std::max(way, 0.1f);
			row(point.X,
				point.Z,
				point.Width * 0.5f,
				glm::packHalf2x16({point.Depth, water::RapidsOf(slope, point.Speed, point.Depth)}));
		}
		for (const scene::RiverPond &pond : ponds) {
			table.Narrowest = std::min(table.Narrowest, 2.0f * std::min(pond.HalfX, pond.HalfZ));
			row(pond.X, pond.Z, pond.HalfX, std::bit_cast<uint32_t>(pond.HalfZ));
			row(pond.TurnX, pond.TurnZ, 0.0f, glm::packHalf2x16({pond.Depth, 0.0f}));
		}
		return table;
	}

	TerrainRivers::Bound TerrainRivers::Get(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		const std::shared_ptr<const scene::RiverNetwork> &network,
		uint64_t frame
	) {
		if (None == nullptr) None = SendWords(device, command, std::array<uint32_t, 4>{});
		if (network == nullptr) return {None};
		const auto found = std::ranges::find(Tables, network, &Held::Of);
		if (found != Tables.end()) {
			found->Seen = frame;
			return found->Table;
		}
		const TerrainRiverTable table = PackTerrainRivers(*network);
		Bound sent{
			SendWords(device, command, table.Words), table.FirstEntry, table.FirstRow, table.Narrowest
		};
		if (sent.Rows == nullptr) {
			ENGINE_WARN("terrain: no room for the rivers far off: {}", SDL_GetError());
			// Kept, so that it is not tried each frame.
			sent = {None};
		}
		Tables.push_back({network, sent, frame});
		return sent;
	}

	void TerrainRivers::Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept) {
		std::erase_if(Tables, [&](const Held &held) {
			if (held.Seen + kept >= frame) return false;
			if (held.Table.Rows != None) gpu::ReleaseBuffer(device, held.Table.Rows);
			return true;
		});
	}

	void TerrainRivers::Release(SDL_GPUDevice *device) {
		for (const Held &held : Tables)
			if (held.Table.Rows != None) gpu::ReleaseBuffer(device, held.Table.Rows);
		Tables.clear();
		if (None != nullptr) gpu::ReleaseBuffer(device, std::exchange(None, nullptr));
	}
}
