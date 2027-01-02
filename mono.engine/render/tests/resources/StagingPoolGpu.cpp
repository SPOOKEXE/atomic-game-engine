// Upload buffers handed out again by `gpu::CreateTransferBuffer`: what an
// upload already recorded reads does not change with the next one.

#include "../RenderFixture.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/StagingPool.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>

TEST_SUITE_ID("engine.render.stagingpool.gpu")
TEST_DEPENDS("engine.render.stagingpool")

TEST_CASE("an upload buffer is used again once the card is done with it", "[render][gpu][memory]") {
	using namespace engine::render;
	test::FixtureDevice fixture;
	fixture.Initialise();
	auto *const device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	gpu::ReleaseParkedTargets(device);
	const GpuMemoryStatistics before = gpu::MemoryStatistics(device);

	SDL_GPUTransferBufferCreateInfo info{};
	info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	info.size = 100'000;
	SDL_GPUTransferBuffer *const first = gpu::CreateTransferBuffer(device, &info);
	REQUIRE(first != nullptr);
	gpu::ReleaseTransferBuffer(device, first);
	// One set aside is nobody's, and is not handed out in the same frames.
	CHECK(gpu::MemoryStatistics(device).TransferBuffers == before.TransferBuffers);
	SDL_GPUTransferBuffer *const second = gpu::CreateTransferBuffer(device, &info);
	CHECK(second != first);
	for (uint64_t frame = 0; frame < StagingPool::QUIET_FRAMES; frame++)
		gpu::AgeTargets(device);
	info.size = 60'000;
	SDL_GPUTransferBuffer *const third = gpu::CreateTransferBuffer(device, &info);
	CHECK(third == first);
	CHECK(gpu::MemoryStatistics(device).TransferBufferBytes == before.TransferBufferBytes + 160'000);

	// Recorded and not sent yet, however many frames pass: the next user gets other memory.
	SDL_GPUBufferCreateInfo kept{};
	kept.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
	kept.size = info.size;
	SDL_GPUBuffer *const target = gpu::CreateBuffer(device, &kept);
	std::memset(SDL_MapGPUTransferBuffer(device, third, false), 7, info.size);
	SDL_UnmapGPUTransferBuffer(device, third);
	SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
	SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
	const SDL_GPUTransferBufferLocation source{third, 0};
	const SDL_GPUBufferRegion whole{target, 0, info.size};
	SDL_UploadToGPUBuffer(copy, &source, &whole, false);
	gpu::ReleaseTransferBuffer(device, third);
	for (uint64_t frame = 0; frame < StagingPool::QUIET_FRAMES; frame++)
		gpu::AgeTargets(device);
	SDL_GPUTransferBuffer *const fourth = gpu::CreateTransferBuffer(device, &info);
	CHECK(fourth == first);
	std::memset(SDL_MapGPUTransferBuffer(device, fourth, false), 9, info.size);
	SDL_UnmapGPUTransferBuffer(device, fourth);

	SDL_GPUTransferBufferCreateInfo down = info;
	down.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
	SDL_GPUTransferBuffer *const readback = gpu::CreateTransferBuffer(device, &down);
	const SDL_GPUTransferBufferLocation back{readback, 0};
	SDL_DownloadFromGPUBuffer(copy, &whole, &back);
	SDL_EndGPUCopyPass(copy);
	SDL_GPUFence *const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
	REQUIRE(fence != nullptr);
	REQUIRE(SDL_WaitForGPUFences(device, true, &fence, 1));
	SDL_ReleaseGPUFence(device, fence);
	const auto *const seen = static_cast<const uint8_t *>(SDL_MapGPUTransferBuffer(device, readback, false));
	CHECK(seen[0] == 7);
	CHECK(seen[info.size - 1] == 7);
	SDL_UnmapGPUTransferBuffer(device, readback);

	// A readback is never lent for an upload.
	gpu::ReleaseTransferBuffer(device, readback);
	for (uint64_t frame = 0; frame < StagingPool::QUIET_FRAMES; frame++)
		gpu::AgeTargets(device);
	SDL_GPUTransferBuffer *const fifth = gpu::CreateTransferBuffer(device, &info);
	CHECK(fifth != readback);
	gpu::ReleaseTransferBuffer(device, fifth);
	gpu::ReleaseTransferBuffer(device, fourth);
	gpu::ReleaseTransferBuffer(device, second);
	gpu::ReleaseBuffer(device, target);
	CHECK(gpu::MemoryStatistics(device).TransferBuffers == before.TransferBuffers);
}
