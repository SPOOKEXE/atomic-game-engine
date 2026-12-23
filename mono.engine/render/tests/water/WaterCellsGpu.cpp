// `water-simulate.comp` against `water::StepShallow` on a real device: a flood is
// decided by one and drawn by the other.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "water/WaterGpu.hpp"

#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

TEST_SUITE_ID("engine.render.water-cells-gpu")
TEST_DEPENDS("engine.water.shallow")

namespace {
	using namespace engine;
	using namespace engine::render;

	std::vector<glm::vec4>
	Download(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, SDL_GPUBuffer *rows, size_t count) {
		const auto bytes = static_cast<uint32_t>(count * sizeof(glm::vec4));
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = bytes;
		const auto release = [device](SDL_GPUTransferBuffer *buffer) {
			gpu::ReleaseTransferBuffer(device, buffer);
		};
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(release)> download(
			gpu::CreateTransferBuffer(device, &info), release
		);
		REQUIRE(download);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUBufferRegion source{rows, 0, bytes};
		const SDL_GPUTransferBufferLocation destination{download.get(), 0};
		SDL_DownloadFromGPUBuffer(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		const auto releaseFence = [device](SDL_GPUFence *fence) { SDL_ReleaseGPUFence(device, fence); };
		std::unique_ptr<SDL_GPUFence, decltype(releaseFence)> fence(
			SDL_SubmitGPUCommandBufferAndAcquireFence(command), releaseFence
		);
		REQUIRE(fence);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!SDL_QueryGPUFence(device, fence.get()) && std::chrono::steady_clock::now() < deadline)
			SDL_Delay(1);
		REQUIRE(SDL_QueryGPUFence(device, fence.get()));
		const void *mapped = SDL_MapGPUTransferBuffer(device, download.get(), false);
		REQUIRE(mapped != nullptr);
		std::vector<glm::vec4> found(count);
		std::memcpy(found.data(), mapped, bytes);
		SDL_UnmapGPUTransferBuffer(device, download.get());
		return found;
	}
}

TEST_CASE("a flood runs the same on a device as on the processor", "[render][gpu][water][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto &state = *RendererAccess::State(fixture.Render);
	WaterResources water;
	water.Device = state.Device;
	water.Simulate = state.LoadComputePipeline("water-simulate.comp", 0, 3, 0, 2, 8, 8);
	INFO(SDL_GetError());
	REQUIRE(water.Simulate != nullptr);

	// Hills, a dam that has just gone, a lake along one side, a boat under way and
	// a spring.
	water::WaterRegion region;
	region.Body = ecs::Entity{1};
	water::ShallowGrid &grid = region.Grid;
	grid.Resize(100, 72, 0.5f);
	for (int32_t z = 0; z < grid.CellsZ; z++)
		for (int32_t x = 0; x < grid.CellsX; x++) {
			const size_t cell = grid.Index(x, z);
			grid.Bed[cell] =
				0.4f * std::sin(static_cast<float>(x) * 0.21f) * std::cos(static_cast<float>(z) * 0.17f);
			if (x < 40 && z > 8) grid.Water[cell] = std::max(1.4f - grid.Bed[cell], 0.0f);
			if (z < 6) {
				grid.Bed[cell] = -2.0f;
				grid.Held[cell] = 0.1f;
			}
			if (x == 0 || x == grid.CellsX - 1) grid.Bed[cell] = water::SHALLOW_WALL;
		}
	region.Sent.assign(grid.Water.size(), 0);
	const water::ShallowSource source{40.0f, 20.0f, 2.0f, 3.0f};
	const water::ShallowBody boat{12.0f, 18.0f, 1.0f, 2.0f};
	water::ShallowInput input;
	input.Sources = std::span(&source, 1);
	input.Bodies = std::span(&boat, 1);

	SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(state.Device);
	REQUIRE(command != nullptr);
	WaterCells cells;
	REQUIRE(water.UploadCells(command, cells, region));
	double difference = 0.0;
	float worst = 0.0f, deepest = 0.0f;
	constexpr int STEPS = 300;
	std::vector<glm::vec4> found;
	for (int step = 0; step < STEPS; step++) {
		deepest = 0.0f;
		for (size_t cell = 0; cell < grid.Water.size(); cell++)
			if (grid.Held[cell] <= water::SHALLOW_FREE) deepest = std::max(deepest, grid.Water[cell]);
		CHECK(water.StepCells(command, cells, grid, input, deepest, 1, 0.0f) > 2);
		(void)water::StepShallow(grid, input);
		// A device is given a second's work at a time.
		if (step % 60 == 59) {
			found = Download(state.Device, command, cells.States[cells.Latest], grid.Water.size());
			command = SDL_AcquireGPUCommandBuffer(state.Device);
			REQUIRE(command != nullptr);
		}
	}
	for (size_t cell = 0; cell < grid.Water.size(); cell++) {
		const float apart = std::fabs(found[cell].x - grid.Water[cell]);
		worst = std::max(worst, apart);
		difference += apart;
	}
	INFO("worst " << worst << " m, mean " << difference / static_cast<double>(grid.Water.size()) << " m");
	CHECK(worst < 0.005f);
	CHECK(grid.Volume() > 100.0);

	// Left alone it goes to the depth it is told.
	std::ranges::fill(region.Sent, uint16_t{40});
	region.WaterRevision++;
	REQUIRE(water.UploadCells(command, cells, region));
	(void)water.StepCells(command, cells, grid, {}, deepest, 240, 0.05f);
	found = Download(state.Device, command, cells.States[cells.Latest], grid.Water.size());
	const size_t middle = grid.Index(70, 40);
	CHECK(std::fabs(found[middle].x - 0.2f) < 0.15f);
	for (const glm::vec4 &row : found)
		REQUIRE((std::isfinite(row.x) && row.x >= 0.0f));
	water.Release(cells);
}
