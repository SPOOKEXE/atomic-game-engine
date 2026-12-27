// What the waves of a shore leave behind, on the device: foam, water that still runs off
// the ground, and how wet it is. `water-shore-memory.comp` carries it on.

#include "../diagnostics/GpuTransfers.hpp"
#include "../resources/GpuHeap.hpp"
#include "WaterGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::render {
	namespace {
		// Metres a texel covers, unless the box is too wide for that, and the most of them
		// along a side.
		constexpr float TEXEL_METRES = 0.25f;
		constexpr uint32_t MOST_TEXELS = 1024;
		// Seconds one step carries it on at most, and those after which nothing of it is
		// worth keeping.
		constexpr double LONGEST_STEP = 0.1;
		constexpr double FORGOTTEN_SECONDS = 2.0;
		// A shore nobody looked at for that long starts with the waves of the last seconds,
		// all in one frame: so many steps, each so long.
		constexpr int32_t WARMING_STEPS = 10;
		constexpr float WARMING_SECONDS = 0.9f;

		// `Step` in the shader.
		struct StepRow {
			glm::vec4 Row{};
			glm::uvec4 First{};
			glm::vec4 Later{};
		};

		uint32_t TexelsOf(float metres, float texel) {
			const uint32_t pieces =
				static_cast<uint32_t>(std::ceil(metres / texel / static_cast<float>(SHORE_PIECE)));
			return std::clamp(pieces * SHORE_PIECE, SHORE_PIECE, MOST_TEXELS);
		}

		// Whether waves come to a cell, or foam of theirs does.
		bool IsReached(const water::ShoreMap &map, size_t cell) {
			const water::ShoreCell &ground = map.Cells[cell];
			return std::ranges::any_of(map.Ways, [&](const std::vector<water::ShoreWay> &ways) {
				const float wave = ways[cell].Height * map.Sea.Height;
				// The highest of many waves is about twice as high as they are.
				const bool wets = ways[cell].RunUp > 0.0f &&
								  ground.Ground < 2.0f * ways[cell].RunUp * map.Sea.Height + 0.3f;
				return ground.Ground < 0.0f ? wave > 0.02f && ground.WaveDepth < 4.0f * wave + 0.5f : wets;
			});
		}
	}

	size_t ShorePiecesOf(
		const water::ShoreView &shore, uint32_t width, uint32_t height, std::vector<uint32_t> &pieces
	) {
		const uint32_t across = width / SHORE_PIECE, along = height / SHORE_PIECE;
		std::vector<uint8_t> reached(size_t{across} * along);
		for (const auto &map : {shore.Map, shore.Last}) {
			if (map == nullptr) continue;
			// The box of the map before may stand some whole cells aside.
			const bool isLast = map == shore.Last;
			const auto cellsOf = [&](float metres) {
				return isLast ? static_cast<int32_t>(std::lround(metres / map->CellMetres)) : 0;
			};
			const int32_t asideX = cellsOf(shore.LastShift.X), asideZ = cellsOf(shore.LastShift.Z);
			// Each cell marks the pieces it lies in or touches, so that no foam ends in a line.
			const auto first = [](int32_t cell, int32_t cells, uint32_t count) {
				return std::max(cell - 2, 0) * static_cast<int32_t>(count) / cells;
			};
			const auto last = [](int32_t cell, int32_t cells, uint32_t count) {
				return std::min(cell + 2, cells - 1) * static_cast<int32_t>(count) / cells;
			};
			for (int32_t z = 0; z < map->CellsZ; z++)
				for (int32_t x = 0; x < map->CellsX; x++) {
					if (!IsReached(
							*map,
							static_cast<size_t>(z) * static_cast<size_t>(map->CellsX) + static_cast<size_t>(x)
						))
						continue;
					const int32_t cellX = x + asideX, cellZ = z + asideZ;
					if (cellX < 0 || cellZ < 0 || cellX >= map->CellsX || cellZ >= map->CellsZ) continue;
					for (int32_t row = first(cellZ, map->CellsZ, along);
						 row <= last(cellZ, map->CellsZ, along);
						 row++)
						for (int32_t column = first(cellX, map->CellsX, across);
							 column <= last(cellX, map->CellsX, across);
							 column++)
							reached[static_cast<size_t>(row) * across + static_cast<size_t>(column)] = 1;
				}
		}
		pieces.clear();
		size_t count = 0;
		for (const uint8_t wanted : {uint8_t{1}, uint8_t{0}}) {
			for (uint32_t row = 0; row < along; row++)
				for (uint32_t column = 0; column < across; column++)
					if (reached[size_t{row} * across + column] == wanted)
						pieces.push_back(row << 16u | column);
			if (wanted == 1) count = pieces.size();
		}
		return count;
	}

	core::AABB ShoreBoundsOf(const WaterBodyRow &row, const water::ShoreMap &map) {
		const glm::vec2 low(row.Shore.Box), high = low + glm::vec2(row.Shore.Maps) * row.Shore.Box.z;
		// Up to where waves climb a cliff.
		return {
			{low.x, row.Place.y - row.Place.w, low.y},
			{high.x, row.Place.y + 4.0f * map.Sea.Height + 1.0f, high.y}
		};
	}

	void WaterResources::Release(WaterShoreMemory &memory) {
		for (auto &pair : memory.Images)
			for (SDL_GPUTexture *&image : pair)
				if (image != nullptr) gpu::ReleaseTexture(Device, std::exchange(image, nullptr));
		if (memory.Pieces != nullptr) gpu::ReleaseBuffer(Device, std::exchange(memory.Pieces, nullptr));
	}

	uint32_t WaterResources::StepShoreMemory(
		SDL_GPUCommandBuffer *command,
		WaterSet &set,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		SDL_GPUSampler *nearest,
		SDL_GPUSampler *smooth
	) {
		const WaterSight sight(viewProjection, eye, !HasEye(viewProjection));
		uint32_t dispatches = 0;
		std::erase_if(set.Memories, [&](WaterShoreMemory &memory) {
			const auto body = std::ranges::find(set.Field.Bodies, memory.Body, &water::CompiledWater::Body);
			if (body != set.Field.Bodies.end() && body->Shore.Map != nullptr) return false;
			Release(memory);
			return true;
		});
		for (size_t index = 0; index < set.Field.Bodies.size(); index++) {
			const water::CompiledWater &body = set.Field.Bodies[index];
			std::array<SDL_GPUTexture *, 2> maps{};
			WaterBodyRow row = set.Bodies[index].Row;
			row.Shore = ShoreRowOf(body.Shore, maps);
			const water::ShoreView shown = ShownShore(body.Shore);
			// Nothing to carry on until the map is here.
			if (row.Shore.Maps.z == 0.0f || !sight.Sees(ShoreBoundsOf(row, *shown.Map))) continue;
			auto held = std::ranges::find(set.Memories, body.Body, &WaterShoreMemory::Body);
			if (held == set.Memories.end()) {
				held = set.Memories.emplace(set.Memories.end());
				held->Body = body.Body;
			}
			WaterShoreMemory &memory = *held;
			const glm::vec2 size = glm::vec2(row.Shore.Maps) * row.Shore.Box.z;
			const float texel = std::max(TEXEL_METRES, std::max(size.x, size.y) / float(MOST_TEXELS));
			const uint32_t width = TexelsOf(size.x, texel), height = TexelsOf(size.y, texel);
			const glm::vec2 corner(row.Shore.Box);
			bool forget = memory.Images[0][0] == nullptr, listed = false;
			if (memory.Width != width || memory.Height != height) {
				Release(memory);
				SDL_GPUTextureCreateInfo info{};
				info.type = SDL_GPU_TEXTURETYPE_2D;
				// Half of the second one is spare: not every device writes two channels.
				info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
				info.width = memory.Width = width;
				info.height = memory.Height = height;
				info.layer_count_or_depth = 1;
				info.num_levels = 1;
				for (ShoreLeft &pair : memory.Images)
					for (SDL_GPUTexture *&image : pair)
						image = gpu::CreateTexture(Device, &info);
				memory.Map = memory.Last = nullptr;
				forget = true;
			}
			if (std::ranges::any_of(memory.Images, [](const ShoreLeft &pair) {
					return pair[0] == nullptr || pair[1] == nullptr;
				})) {
				ENGINE_ERROR("water: no room for what a shore of {} by {} texels keeps", width, height);
				Release(memory);
				memory.Width = 0;
				continue;
			}
			// Where a box that follows somebody moved, what lies in both of its places moves in the
			// images. While the map is the same, it is the zero of the world that moved.
			glm::vec2 moved(0.0f);
			if (corner != memory.Corner && memory.Map != shown.Map) {
				if (memory.Map != nullptr && memory.Map == shown.Last)
					moved = {-shown.LastShift.X, -shown.LastShift.Z};
				else
					forget = true;
			}
			if (memory.Map != shown.Map || memory.Last != shown.Last || memory.Pieces == nullptr) {
				std::vector<uint32_t> pieces;
				memory.Reached = static_cast<uint32_t>(ShorePiecesOf(shown, width, height, pieces));
				memory.Count = static_cast<uint32_t>(pieces.size());
				memory.Pieces = UploadWaterRows(
					Device,
					command,
					SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
					std::as_bytes(std::span(pieces)),
					memory.Pieces,
					"water shore pieces"
				);
				if (memory.Pieces == nullptr) continue;
				memory.Map = shown.Map;
				memory.Last = shown.Last;
				listed = true;
			}
			const double passed = set.Field.Seconds - memory.Seconds;
			forget = forget || std::fabs(passed) > FORGOTTEN_SECONDS;
			if (forget) core::Metrics::Count("water.shore_forgotten", 1.0);
			// The clock of a replica steps back a little when word of the server is late. What
			// the waves left waits until it has caught up.
			if (forget || passed > 0.0)
				memory.Seconds = set.Field.Seconds;
			else if (passed < 0.0)
				core::Metrics::Count("water.shore_waits_for_clock", 1.0);
			memory.Corner = corner;

			enum class Doing : uint8_t { Carries, Clears, Moves };
			const auto run =
				[&](uint32_t into, uint32_t first, uint32_t count, float seconds, float later, Doing doing) {
					if (count == 0) return;
					const ShoreLeft &before = memory.Images[1 - into], &after = memory.Images[into];
					const std::array<SDL_GPUStorageTextureReadWriteBinding, 2> written{
						SDL_GPUStorageTextureReadWriteBinding{after[0], 0, 0, false, 0, 0, 0},
						SDL_GPUStorageTextureReadWriteBinding{after[1], 0, 0, false, 0, 0, 0}
					};
					SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(
						command, written.data(), static_cast<uint32_t>(written.size()), nullptr, 0
					);
					if (pass == nullptr) return;
					SDL_BindGPUComputePipeline(pass, Remember);
					const std::array<SDL_GPUTextureSamplerBinding, 4> read{
						SDL_GPUTextureSamplerBinding{before[0], smooth},
						SDL_GPUTextureSamplerBinding{before[1], smooth},
						SDL_GPUTextureSamplerBinding{maps[0], nearest},
						SDL_GPUTextureSamplerBinding{maps[1], nearest}
					};
					SDL_BindGPUComputeSamplers(pass, 0, read.data(), static_cast<uint32_t>(read.size()));
					SDL_BindGPUComputeStorageBuffers(pass, 0, &memory.Pieces, 1);
					const WaterWaveRows &waves = set.Waves[set.Bodies[index].Waves];
					const StepRow step{
						{static_cast<float>(width),
						 static_cast<float>(height),
						 seconds,
						 static_cast<float>(doing)},
						{first, 0u, 0u, 0u},
						{later, moved.x, moved.y, 0.0f}
					};
					SDL_PushGPUComputeUniformData(command, 0, &row, sizeof(row));
					SDL_PushGPUComputeUniformData(command, 1, waves.data(), sizeof(waves));
					SDL_PushGPUComputeUniformData(command, 2, &step, sizeof(step));
					SDL_DispatchGPUCompute(pass, count, 1, 1);
					SDL_EndGPUComputePass(pass);
					dispatches++;
				};
			if (!forget && moved != glm::vec2(0.0f)) {
				run(1 - memory.Latest, 0, memory.Count, 0.0f, 0.0f, Doing::Moves);
				memory.Latest = 1 - memory.Latest;
				core::Metrics::Count("water.shore_moved", 1.0);
			}
			// What no wave reaches any more is dry in both images, and no step touches it.
			if (forget || listed)
				for (const uint32_t into : {0u, 1u}) {
					const uint32_t first = forget ? 0u : memory.Reached;
					run(into, first, memory.Count - first, 0.0f, 0.0f, Doing::Clears);
				}
			const auto carry = [&](float seconds, float later) {
				run(1 - memory.Latest, 0, memory.Reached, seconds, later, Doing::Carries);
				memory.Latest = 1 - memory.Latest;
			};
			if (forget)
				for (int32_t step = WARMING_STEPS - 1; step >= 0; step--)
					carry(WARMING_SECONDS, -WARMING_SECONDS * static_cast<float>(step));
			else if (passed > 0.0)
				carry(static_cast<float>(std::min(passed, LONGEST_STEP)), 0.0f);
		}
		return dispatches;
	}

	bool WaterResources::RemembersShore(const WaterSet &set, ecs::Entity body) const {
		const auto held = std::ranges::find(set.Memories, body, &WaterShoreMemory::Body);
		return held != set.Memories.end() && held->Width != 0;
	}

	ShoreLeft WaterResources::ShoreLeftOf(const WaterSet &set, ecs::Entity body) const {
		const auto held = std::ranges::find(set.Memories, body, &WaterShoreMemory::Body);
		if (held == set.Memories.end() || held->Width == 0) return {NoMemory, NoMemory};
		return held->Images[held->Latest];
	}
}
