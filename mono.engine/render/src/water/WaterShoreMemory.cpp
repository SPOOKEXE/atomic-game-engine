// What the waves of a shore leave behind, on the device: foam, water that still runs off
// the ground, and how wet it is. `water-shore-memory.comp` carries it on.

#include "../diagnostics/GpuTransfers.hpp"
#include "../resources/GpuHeap.hpp"
#include "WaterGpu.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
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
		// Metres from the eye to a box from which on its images are made, so that they are there
		// when somebody turns to the shore.
		constexpr float NEAR_METRES = 256.0f;
		// Rows of pieces a worker looks for waves in at a time, over 64 rows of the widest map.
		constexpr size_t REACH_GRAIN = 16;

		// `Step` in the shader.
		struct StepRow {
			glm::vec4 Row{};
			glm::uvec4 First{};
			glm::vec4 Later{};
		};

		// The texels across and along the image over the box of `map`, in whole pieces.
		glm::uvec2 TexelsOf(const water::ShoreMap &map) {
			const float width = static_cast<float>(map.CellsX) * map.CellMetres;
			const float height = static_cast<float>(map.CellsZ) * map.CellMetres;
			const float texel = std::max(TEXEL_METRES, std::max(width, height) / float(MOST_TEXELS));
			const auto along = [&](float metres) {
				const float pieces = std::ceil(metres / texel / static_cast<float>(SHORE_PIECE));
				return std::clamp(static_cast<uint32_t>(pieces) * SHORE_PIECE, SHORE_PIECE, MOST_TEXELS);
			};
			return {along(width), along(height)};
		}

		// Whether waves of one heading come to a cell, or foam of theirs does.
		bool IsReached(const water::ShoreCell &ground, const water::ShoreWay &way, float seaHeight) {
			const float wave = way.Height * seaHeight;
			if (ground.Ground < 0.0f) return wave > 0.02f && ground.WaveDepth < 4.0f * wave + 0.5f;
			// The highest of many waves is about twice as high as they are.
			return way.RunUp > 0.0f && ground.Ground < 2.0f * way.RunUp * seaHeight + 0.3f;
		}

		// Whether foam comes to a cell that a wall beside it threw out over deep water.
		bool IsReached(const water::ShoreCell &ground, const water::ShoreWall &wall, float seaHeight) {
			return ground.Ground < 0.0f && wall.Share * wall.Thrown > 0.15f && seaHeight > 0.02f;
		}

		// The first and the last piece that `cells` cells, moved on by `shift` of them, move
		// `count` pieces by.
		std::array<int64_t, 2> PiecesMoved(int64_t shift, int64_t count, int64_t cells) {
			const int64_t whole = shift * count, down = whole / cells - (whole % cells < 0 ? 1 : 0);
			return {down, whole % cells == 0 ? down : down + 1};
		}

		// Marks the pieces that the waves of one layer of a map reach.
		template <typename Way>
		void MarkReached(const water::ShoreMap &map, std::span<const Way> ways, ShoreReach &reach) {
			ENGINE_PROFILE_CAT("water shore reach", core::ProfileCategory::Render);
			ENGINE_DELTA("render.water.shores.reach");
			const size_t across = reach.Width / SHORE_PIECE, along = reach.Height / SHORE_PIECE;
			const auto cellsX = static_cast<size_t>(map.CellsX), cellsZ = static_cast<size_t>(map.CellsZ);
			// Each cell marks the pieces it lies in or touches, so that no foam ends in a line.
			const auto first = [](size_t cell, size_t cells, size_t count) {
				return (cell < 2 ? 0 : cell - 2) * count / cells;
			};
			const auto last = [](size_t cell, size_t cells, size_t count) {
				return std::min(cell + 2, cells - 1) * count / cells;
			};
			const std::span<const water::ShoreCell> cells(map.Cells);
			// A worker writes only its own rows of pieces, and reads the cells round them.
			parallel::Jobs::For(
				along,
				REACH_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t z = 0; z < cellsZ; z++) {
						const size_t low = std::max(first(z, cellsZ, along), begin);
						const size_t high = std::min(last(z, cellsZ, along) + 1, end);
						if (low >= high) continue;
						const auto rowCells = cells.subspan(z * cellsX, cellsX);
						const auto rowWays = ways.subspan(z * cellsX, cellsX);
						for (size_t x = 0; x < cellsX; x++) {
							if (!IsReached(rowCells[x], rowWays[x], map.Sea.Height)) continue;
							const size_t left = first(x, cellsX, across), right = last(x, cellsX, across);
							for (size_t row = low; row < high; row++)
								for (size_t column = left; column <= right; column++)
									reach.Pieces[row * across + column] = 1;
						}
					}
				},
				2
			);
		}
	}

	ShoreReach EmptyReachOf(const water::ShoreMap &map) {
		const glm::uvec2 texels = TexelsOf(map);
		ShoreReach reach{texels.x, texels.y, {}};
		reach.Pieces.assign(size_t{reach.Width / SHORE_PIECE} * (reach.Height / SHORE_PIECE), 0);
		return reach;
	}

	void MarkReach(const water::ShoreMap &map, size_t heading, ShoreReach &reach) {
		if (heading < map.Ways.size())
			MarkReached(map, std::span(map.Ways[heading]), reach);
		else
			MarkReached(map, std::span(map.Walls), reach);
	}

	size_t ShorePiecesOf(
		const water::ShoreView &shore,
		const ShoreReach &now,
		const ShoreReach *last,
		std::vector<uint32_t> &pieces
	) {
		const int64_t across = now.Width / SHORE_PIECE, along = now.Height / SHORE_PIECE;
		std::vector<uint8_t> reached = now.Pieces;
		if (last != nullptr && shore.Last != nullptr && last->Pieces.size() == reached.size()) {
			// The box of the map before may stand some whole cells aside, which need not be whole
			// pieces.
			const water::ShoreMap &map = *shore.Last;
			const auto cellsOf = [&](float metres) { return std::llround(metres / map.CellMetres); };
			const auto movedX = PiecesMoved(cellsOf(shore.LastShift.X), across, map.CellsX);
			const auto movedZ = PiecesMoved(cellsOf(shore.LastShift.Z), along, map.CellsZ);
			for (int64_t row = 0; row < along; row++)
				for (int64_t column = 0; column < across; column++) {
					if (last->Pieces[static_cast<size_t>(row * across + column)] == 0) continue;
					for (const int64_t z : {row + movedZ[0], row + movedZ[1]})
						for (const int64_t x : {column + movedX[0], column + movedX[1]})
							if (x >= 0 && z >= 0 && x < across && z < along)
								reached[static_cast<size_t>(z * across + x)] = 1;
				}
		}
		const auto count = static_cast<size_t>(std::ranges::count(reached, uint8_t{1}));
		pieces.resize(reached.size());
		size_t wet = 0, dry = count, at = 0;
		for (int64_t row = 0; row < along; row++)
			for (int64_t column = 0; column < across; column++)
				pieces[reached[at++] != 0 ? wet++ : dry++] = static_cast<uint32_t>(row << 16 | column);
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
		SDL_GPUSampler *smooth,
		uint64_t frame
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
			if (body.Shore.Map == nullptr) continue;
			const water::ShoreView shown = set.ShoreOf(body.Body);
			std::array<SDL_GPUTexture *, 2> maps{};
			WaterBodyRow row = set.Bodies[index].Row;
			row.Shore = ShoreRowOf(shown, maps);
			// While the first map is on its way, room is made for it.
			const water::ShoreView &coming = shown.Map != nullptr ? shown : body.Shore;
			WaterBodyRow placed = row;
			placed.Shore.Box = {coming.Corner.X, coming.Corner.Z, coming.Map->CellMetres, 1.0f};
			placed.Shore.Maps = {
				static_cast<float>(coming.Map->CellsX), static_cast<float>(coming.Map->CellsZ), 0.0f, 0.0f
			};
			const core::AABB bounds = ShoreBoundsOf(placed, *coming.Map);
			const bool isSeen = sight.Sees(bounds);
			const float awayX = std::max({bounds.Minimum.X - eye.X, eye.X - bounds.Maximum.X, 0.0f});
			const float awayZ = std::max({bounds.Minimum.Z - eye.Z, eye.Z - bounds.Maximum.Z, 0.0f});
			if (!isSeen && std::hypot(awayX, awayZ) > NEAR_METRES) continue;
			auto held = std::ranges::find(set.Memories, body.Body, &WaterShoreMemory::Body);
			if (held == set.Memories.end()) {
				held = set.Memories.emplace(set.Memories.end());
				held->Body = body.Body;
			}
			WaterShoreMemory &memory = *held;
			memory.UsedFrame = frame;
			const glm::uvec2 texels = TexelsOf(*coming.Map);
			const uint32_t width = texels.x, height = texels.y;
			if (memory.Width != width || memory.Height != height) {
				Release(memory);
				memory.Width = width;
				memory.Height = height;
				memory.IsReady = false;
				memory.Map = memory.Last = nullptr;
			}
			// A pair a frame: they are 16 MiB for the widest box, and a device takes its time to
			// find that. A map takes two frames or more to get there as well.
			const auto missing =
				std::ranges::find_if(memory.Images, [](const ShoreLeft &pair) { return pair[0] == nullptr; });
			if (missing != memory.Images.end()) {
				ENGINE_PROFILE_CAT("water shore room", core::ProfileCategory::Render);
				SDL_GPUTextureCreateInfo info{};
				info.type = SDL_GPU_TEXTURETYPE_2D;
				// Half of the second one is spare: not every device writes two channels.
				info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
				info.width = width;
				info.height = height;
				info.layer_count_or_depth = 1;
				info.num_levels = 1;
				for (SDL_GPUTexture *&image : *missing)
					image = gpu::CreateTexture(Device, &info);
				if ((*missing)[0] == nullptr || (*missing)[1] == nullptr) {
					if (!std::exchange(RoomReported, true))
						ENGINE_ERROR(
							"water: no room for what a shore of {} by {} texels keeps", width, height
						);
					Release(memory);
					memory.Width = 0;
					continue;
				}
			}
			// Nothing to carry on until the map and all the room are here.
			if (memory.Images.back()[0] == nullptr || shown.Map == nullptr || !isSeen) continue;
			// The first map takes over from the open sea, whose bed lies deep under the beach. Seen
			// through such a mix all of the sand is under water, and it would stay wet for a minute
			// after. The ground is what it is from the start.
			if (shown.Last == nullptr) row.Shore.Box.w = 1.0f;
			const glm::vec2 corner(row.Shore.Box);
			bool forget = !memory.IsReady, listed = false;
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
				ENGINE_PROFILE_CAT("water shore pieces", core::ProfileCategory::Render);
				// Both maps are whole, and so is what was found out about them on the way.
				const auto now = std::ranges::find(Shores, shown.Map, &WaterShoreImage::Map);
				const auto last = std::ranges::find(Shores, shown.Last, &WaterShoreImage::Map);
				std::vector<uint32_t> pieces;
				memory.Reached = static_cast<uint32_t>(
					ShorePiecesOf(shown, now->Reach, last != Shores.end() ? &last->Reach : nullptr, pieces)
				);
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
			memory.IsReady = true;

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
						{first, static_cast<uint32_t>(frame), 0u, 0u},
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

	bool WaterResources::IsMakingMemories(const WaterSet &set, uint64_t frame) const {
		return std::ranges::any_of(set.Memories, [&](const WaterShoreMemory &memory) {
			return memory.Width != 0 && memory.Images.back()[0] == nullptr && memory.UsedFrame + 2 >= frame;
		});
	}

	bool WaterResources::RemembersShore(const WaterSet &set, ecs::Entity body) const {
		const auto held = std::ranges::find(set.Memories, body, &WaterShoreMemory::Body);
		return held != set.Memories.end() && held->IsReady;
	}

	ShoreLeft WaterResources::ShoreLeftOf(const WaterSet &set, ecs::Entity body) const {
		const auto held = std::ranges::find(set.Memories, body, &WaterShoreMemory::Body);
		if (held == set.Memories.end() || !held->IsReady) return {NoMemory, NoMemory};
		return held->Images[held->Latest];
	}
}
