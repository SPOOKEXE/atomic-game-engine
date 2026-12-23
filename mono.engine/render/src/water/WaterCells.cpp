// Simulated bodies on the device. The sums are in `water-simulate.comp`; this
// uploads what they read and cuts each step as `water::StepShallow` does.

#include "../RendererAccess.hpp"
#include "../RendererState.hpp"
#include "../diagnostics/GpuTransfers.hpp"
#include "../resources/GpuHeap.hpp"
#include "WaterGpu.hpp"

#include <algorithm>
#include <cstring>

namespace engine::render {
	namespace {
		constexpr uint32_t GROUP_CELLS = 8;

		// `Piece` in the shader.
		struct PieceRow {
			glm::uvec4 Size{};
			glm::vec4 Step{};
			glm::vec4 Limits{};
			glm::vec4 Cell{};
			std::array<glm::vec4, water::MAX_SHALLOW_BODIES> Bodies{};
			std::array<glm::vec4, water::MAX_SHALLOW_SOURCES> Pours{};
		};
		enum class CellPass : uint32_t { Prepare, Speeds, Water };

		constexpr SDL_GPUBufferUsageFlags READ = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		constexpr SDL_GPUBufferUsageFlags READ_WRITE = READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		constexpr SDL_GPUBufferUsageFlags DRAWN =
			SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
	}

	bool WaterResources::UploadCells(
		SDL_GPUCommandBuffer *command, WaterCells &cells, const water::WaterRegion &region
	) {
		const water::ShallowGrid &grid = region.Grid;
		const size_t count = grid.Water.size();
		if (cells.CellsX != grid.CellsX || cells.CellsZ != grid.CellsZ) {
			Release(cells);
			cells.CellsX = grid.CellsX;
			cells.CellsZ = grid.CellsZ;
		}
		static thread_local std::vector<glm::vec4> rows;
		if (cells.States[0] == nullptr) {
			rows.resize(count);
			for (size_t cell = 0; cell < count; cell++)
				rows[cell] = {grid.Water[cell], grid.SpeedX[cell], grid.SpeedZ[cell], grid.Raised[cell]};
			for (SDL_GPUBuffer *&state : cells.States)
				state = UploadWaterRows(
					Device, command, READ_WRITE, std::as_bytes(std::span(rows)), nullptr, "water cells"
				);
			cells.Latest = 0;
			cells.Seconds = -1.0;
			cells.GroundRevision = cells.WaterRevision = 0;
		}
		if (cells.GroundRevision != region.GroundRevision) {
			static thread_local std::vector<glm::vec2> ground;
			ground.resize(count);
			for (size_t cell = 0; cell < count; cell++)
				ground[cell] = {grid.Bed[cell], grid.Held[cell]};
			cells.Ground = UploadWaterRows(
				Device, command, READ, std::as_bytes(std::span(ground)), cells.Ground, "water ground"
			);
		}
		if (cells.WaterRevision != region.WaterRevision) {
			static thread_local std::vector<float> targets;
			targets.resize(count);
			for (size_t cell = 0; cell < count; cell++)
				targets[cell] = static_cast<float>(region.Sent[cell]) * scene::WATER_TILE_STEP;
			cells.Targets = UploadWaterRows(
				Device, command, READ, std::as_bytes(std::span(targets)), cells.Targets, "water targets"
			);
		}
		if (cells.Drawn == nullptr && !UploadDrawnCells(command, cells, region)) return false;
		if (cells.States[0] == nullptr || cells.States[1] == nullptr || cells.Ground == nullptr ||
			cells.Targets == nullptr) {
			Release(cells);
			return false;
		}
		cells.GroundRevision = region.GroundRevision;
		cells.WaterRevision = region.WaterRevision;
		return true;
	}

	bool WaterResources::UploadDrawnCells(
		SDL_GPUCommandBuffer *command, WaterCells &cells, const water::WaterRegion &region
	) {
		const water::ShallowGrid &grid = region.Grid;
		static thread_local std::vector<glm::vec4> rows;
		rows.resize(grid.Water.size());
		for (int32_t z = 0; z < grid.CellsZ; z++)
			for (int32_t x = 0; x < grid.CellsX; x++) {
				const size_t cell = grid.Index(x, z);
				const float metres = static_cast<float>(region.Sent[cell]) * scene::WATER_TILE_STEP;
				const bool held = grid.Held[cell] > water::SHALLOW_FREE;
				const core::Vector3 speed = region.SpeedIn(x, z);
				rows[cell] = {
					grid.Bed[cell],
					held ? -std::max(grid.Held[cell] - grid.Bed[cell], 0.0f) : metres,
					speed.X,
					speed.Z
				};
			}
		cells.Drawn = UploadWaterRows(
			Device, command, DRAWN, std::as_bytes(std::span(rows)), cells.Drawn, "water drawn cells"
		);
		return cells.Drawn != nullptr;
	}

	uint32_t WaterResources::StepCells(
		SDL_GPUCommandBuffer *command,
		WaterCells &cells,
		const water::ShallowGrid &grid,
		const water::ShallowInput &input,
		float deepest,
		int32_t steps,
		float steer
	) {
		const water::ShallowPiece piece = water::PieceOf(input, grid.CellMetres, deepest);
		PieceRow row;
		row.Size = {static_cast<uint32_t>(grid.CellsX), static_cast<uint32_t>(grid.CellsZ), 0u, 0u};
		row.Step = {piece.Seconds, piece.PerCell, piece.Gravity, piece.Drag};
		row.Limits = {piece.Kept, piece.Hold, piece.Fastest, steer};
		uint32_t bodies = 0, pours = 0;
		for (const water::ShallowBody &body :
			 input.Bodies.first(std::min(input.Bodies.size(), row.Bodies.size()))) {
			const water::ShallowMound mound = water::MoundOf(body, grid.CellMetres);
			if (mound.Metres > 0.0f) row.Bodies[bodies++] = {body.X, body.Z, mound.Radius, mound.Metres};
		}
		for (const water::ShallowSource &source :
			 input.Sources.first(std::min(input.Sources.size(), row.Pours.size()))) {
			const water::ShallowPour pour = water::PourOf(grid, source);
			if (pour.Metres != 0.0f) row.Pours[pours++] = {pour.X, pour.Z, pour.Radius, pour.Metres};
		}
		row.Cell = {grid.CellMetres, static_cast<float>(bodies), static_cast<float>(pours), 0.0f};

		uint32_t dispatches = 0;
		const auto run = [&](CellPass kind, bool last) {
			row.Size.z = static_cast<uint32_t>(kind);
			row.Size.w = last ? 1u : 0u;
			const uint32_t next = 1u - cells.Latest;
			const std::array<SDL_GPUStorageBufferReadWriteBinding, 2> written{
				SDL_GPUStorageBufferReadWriteBinding{cells.States[next], false, 0, 0, 0},
				SDL_GPUStorageBufferReadWriteBinding{cells.Drawn, false, 0, 0, 0}
			};
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, written.data(), 2);
			if (pass == nullptr) return;
			SDL_BindGPUComputePipeline(pass, Simulate);
			const std::array<SDL_GPUBuffer *, 3> read{
				cells.Ground, cells.Targets, cells.States[cells.Latest]
			};
			SDL_BindGPUComputeStorageBuffers(pass, 0, read.data(), static_cast<uint32_t>(read.size()));
			SDL_PushGPUComputeUniformData(command, 0, &row, sizeof(row));
			SDL_DispatchGPUCompute(
				pass,
				(row.Size.x + GROUP_CELLS - 1) / GROUP_CELLS,
				(row.Size.y + GROUP_CELLS - 1) / GROUP_CELLS,
				1
			);
			SDL_EndGPUComputePass(pass);
			cells.Latest = next;
			dispatches++;
		};
		for (int32_t step = 0; step < steps; step++) {
			run(CellPass::Prepare, false);
			for (int32_t part = 0; part < piece.Pieces; part++) {
				run(CellPass::Speeds, false);
				run(CellPass::Water, part + 1 == piece.Pieces);
			}
		}
		return dispatches;
	}
}
