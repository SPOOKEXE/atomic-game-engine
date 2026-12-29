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
		constexpr uint32_t POND = 1u << 31, WORK_PAD = 1u << 31;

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

	uint32_t PackTerrainWorks(const scene::TerrainWorks &works, std::vector<uint32_t> &words) {
		const auto covers = [](const auto &work) { return work.Layer >= 0; };
		if (!std::ranges::any_of(works.Roads(), covers) && !std::ranges::any_of(works.Pads(), covers))
			return 0;
		ENGINE_PROFILE_CAT("pack terrain works", core::ProfileCategory::Render);
		const scene::TerrainWorks::Squares squares = works.CoverSquares();
		const auto points = uint32_t(works.Points().size());
		// By point: the layer and the wear of its road in 8 bits each, and which road it is.
		std::vector<uint32_t> kinds(points);
		const auto kindOf = [](int32_t layer, float wear, uint32_t number) {
			return uint32_t(layer) | uint32_t(std::clamp(wear, 0.0f, 1.0f) * 255.0f + 0.5f) << 8 |
				   number << 16;
		};
		for (uint32_t index = 0; index < works.Roads().size(); ++index) {
			const scene::TerrainWorks::Road &road = works.Roads()[index];
			std::fill_n(
				kinds.begin() + road.First,
				road.Count,
				road.Layer < 0 ? ~uint32_t(0) : kindOf(road.Layer, road.Wear, index)
			);
		}
		words.resize((words.size() + 3) & ~size_t(3), 0);
		const auto head = uint32_t(words.size());
		words.resize(head + 8);
		words[head + 5] = uint32_t(words.size());
		std::vector<uint32_t> entries;
		for (size_t square = 0; square + 1 < squares.Start.size(); ++square) {
			words.push_back(uint32_t(entries.size()));
			for (uint32_t at = squares.Start[square]; at < squares.Start[square + 1]; ++at) {
				const uint32_t item = squares.Items[at];
				if (item < points ? kinds[item] == ~uint32_t(0) : works.Pads()[item - points].Layer < 0)
					continue;
				entries.push_back(item < points ? item : (points + 2 * (item - points)) | WORK_PAD);
			}
		}
		words.push_back(uint32_t(entries.size()));
		words[head + 6] = uint32_t(words.size());
		words.insert(words.end(), entries.begin(), entries.end());
		words.resize((words.size() + 3) & ~size_t(3), 0);
		words[head + 7] = uint32_t(words.size());
		const auto row = [&](float x, float y, float z, uint32_t w) {
			for (const float value : {x, y, z})
				words.push_back(std::bit_cast<uint32_t>(value));
			words.push_back(w);
		};
		for (const scene::TerrainWorks::Road &road : works.Roads())
			for (uint32_t at = road.First; at < road.First + road.Count; ++at)
				row(works.Points()[at].X,
					works.Points()[at].Z,
					road.Half * works.Points()[at].Covered,
					kinds[at]);
		for (const scene::TerrainWorks::Pad &pad : works.Pads()) {
			row(pad.X, pad.Z, pad.HalfX, std::bit_cast<uint32_t>(pad.HalfZ));
			row(pad.TurnX, pad.TurnZ, pad.Rounding, kindOf(std::max(pad.Layer, 0), pad.Wear, 0));
		}
		words[head] = uint32_t(squares.Across);
		words[head + 1] = uint32_t(squares.Down);
		words[head + 2] = std::bit_cast<uint32_t>(float(squares.LowX));
		words[head + 3] = std::bit_cast<uint32_t>(float(squares.LowZ));
		words[head + 4] = std::bit_cast<uint32_t>(float(squares.Side));
		return head;
	}

	TerrainRivers::Bound TerrainRivers::Get(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		const std::shared_ptr<const scene::RiverNetwork> &network,
		const std::shared_ptr<const scene::TerrainWorks> &works,
		uint64_t frame
	) {
		if (None == nullptr) None = SendWords(device, command, std::array<uint32_t, 4>{});
		if (network == nullptr && works == nullptr) return {None};
		const auto found = std::ranges::find_if(Tables, [&](const Held &held) {
			return held.Of == network && held.Works == works;
		});
		if (found != Tables.end()) {
			found->Seen = frame;
			return found->Table;
		}
		TerrainRiverTable table;
		if (network != nullptr) table = PackTerrainRivers(*network);
		// No table begins with the works, as a first word of zero stands for none.
		if (table.Words.empty()) table.Words.resize(4);
		const uint32_t first = works != nullptr ? PackTerrainWorks(*works, table.Words) : 0;
		Bound sent{
			SendWords(device, command, table.Words), table.FirstEntry, table.FirstRow, table.Narrowest, first
		};
		if (sent.Rows == nullptr) {
			ENGINE_WARN("terrain: no room for the roads and the rivers far off: {}", SDL_GetError());
			// Kept, so that it is not tried each frame.
			sent = {None};
		}
		Tables.push_back({network, works, sent, frame});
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
