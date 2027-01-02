// The rows of the GPU memory graph, against resources this file makes on a real device.

#include "../../src/resources/GpuHeap.hpp"
#include "../RenderFixture.hpp"

#include <engine/core/MemoryGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/diagnostics/GpuMemoryGraph.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.gpuheapgpu")
TEST_DEPENDS("engine.core.memorygraph")

using namespace engine;
using core::ProfileCategory;

namespace {
	core::MemoryReading Read(const render::Renderer &renderer, bool precise) {
		std::vector<core::MemoryRow> rows;
		render::AddGpuMemory(renderer, precise, rows);
		return core::BuildMemoryReading("GPU", 0, rows, precise);
	}

	uint64_t Named(const core::MemoryReading &reading, ProfileCategory system, std::string_view name) {
		uint64_t bytes = 0;
		for (const core::MemoryNode &node : reading.Nodes)
			if (node.System == system && node.Name == name) bytes += node.Bytes;
		return bytes;
	}
}

TEST_CASE("the memory of the graphics card is broken down by system, family and shape", "[render][gpu][.]") {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto total = [&] {
		const auto held = fixture.Render.MemoryStatistics();
		return held.BufferBytes + held.TextureBytes + held.TransferBufferBytes;
	};
	std::vector<core::MemoryRow> copies;
	render::AddMeshCopies(fixture.Render, copies);
	REQUIRE(copies.size() == 1);
	// The engine's own meshes are always there.
	CHECK(copies.front().Bytes > 0);
	const uint64_t before = total();
	REQUIRE(before > 0);
	CHECK(Read(fixture.Render, false).TotalBytes() == before);

	SDL_GPUBufferCreateInfo storage{};
	storage.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_BUFFERUSAGE_VERTEX;
	storage.size = 4096;
	SDL_GPUTextureCreateInfo target{};
	target.type = SDL_GPU_TEXTURETYPE_2D;
	target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
	target.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
	target.width = 321;
	target.height = 123;
	target.layer_count_or_depth = 1;
	target.num_levels = 1;
	const uint64_t targetBytes = uint64_t{321} * 123 * 8;

	SDL_GPUBuffer *buffer = nullptr;
	SDL_GPUTexture *texture = nullptr;
	{
		ENGINE_PROFILE_CAT("gpuheap.weather", ProfileCategory::Weather);
		buffer = render::gpu::CreateBuffer(device, &storage);
		texture = render::gpu::TakeTarget(device, &target);
	}
	REQUIRE(buffer != nullptr);
	REQUIRE(texture != nullptr);

	core::MemoryReading coarse = Read(fixture.Render, false);
	core::MemoryReading precise = Read(fixture.Render, true);
	CHECK(coarse.SystemBytes(ProfileCategory::Weather) == 4096 + targetBytes);
	CHECK(precise.SystemBytes(ProfileCategory::Weather) == 4096 + targetBytes);
	CHECK(coarse.TotalBytes() == total());
	CHECK(precise.TotalBytes() == total());
	for (const core::MemoryNode &node : coarse.Nodes)
		CHECK(node.Depth <= 1);
	CHECK(Named(precise, ProfileCategory::Weather, "buffers") == 4096);
	CHECK(Named(precise, ProfileCategory::Weather, "vertex, storage") == 4096);
	CHECK(Named(precise, ProfileCategory::Weather, "render targets") == targetBytes);
	CHECK(Named(precise, ProfileCategory::Weather, "321x123 R16G16B16A16_FLOAT") == targetBytes);

	// Given up, it waits for the next that wants its shape, and nobody's is the renderer's.
	const uint64_t renderer = coarse.SystemBytes(ProfileCategory::Render);
	render::gpu::ParkTarget(device, texture);
	coarse = Read(fixture.Render, false);
	CHECK(coarse.SystemBytes(ProfileCategory::Weather) == 4096);
	CHECK(coarse.SystemBytes(ProfileCategory::Render) == renderer + targetBytes);
	render::gpu::AgeTargets(device);
	{
		ENGINE_PROFILE_CAT("gpuheap.portals", ProfileCategory::Portals);
		texture = render::gpu::TakeTarget(device, &target);
	}
	CHECK(Read(fixture.Render, false).SystemBytes(ProfileCategory::Portals) == targetBytes);

	render::gpu::ReleaseTexture(device, texture);
	render::gpu::ReleaseBuffer(device, buffer);
	CHECK(total() == before);
	coarse = Read(fixture.Render, false);
	CHECK(coarse.TotalBytes() == before);
	CHECK(coarse.SystemBytes(ProfileCategory::Weather) == 0);
	CHECK(Read(fixture.Render, true).TotalBytes() == before);
}
