// That the mesh table's buffers hold what was added, over growths and gaps, and that a
// growth sends the new meshes and not the whole table again.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "diagnostics/GpuTransfers.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.meshtablegpu")
TEST_DEPENDS("engine.render.meshtable")

namespace {
	// `count` elements of a device buffer from element `first`.
	template <class T>
	std::vector<T> ReadBack(SDL_GPUDevice *device, SDL_GPUBuffer *buffer, size_t first, size_t count) {
		const auto bytes = static_cast<Uint32>(count * sizeof(T));
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = bytes;
		const auto release = [device](SDL_GPUTransferBuffer *held) {
			gpu::ReleaseTransferBuffer(device, held);
		};
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(release)> download(
			gpu::CreateTransferBuffer(device, &info), release
		);
		REQUIRE(download);
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUBufferRegion from{buffer, static_cast<Uint32>(first * sizeof(T)), bytes};
		const SDL_GPUTransferBufferLocation to{download.get(), 0};
		SDL_DownloadFromGPUBuffer(copy, &from, &to);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		REQUIRE(fence != nullptr);
		const bool done = SDL_WaitForGPUFences(device, true, &fence, 1);
		SDL_ReleaseGPUFence(device, fence);
		REQUIRE(done);
		std::vector<T> read(count);
		std::memcpy(read.data(), SDL_MapGPUTransferBuffer(device, download.get(), false), bytes);
		SDL_UnmapGPUTransferBuffer(device, download.get());
		return read;
	}
}

TEST_CASE("a table that grows keeps its meshes and sends only the new ones", "[render][meshtable][gpu]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	SDL_GPUDevice *const device = RendererAccess::State(fixture.Render)->Device;
	MeshTable table;
	REQUIRE(table.Initialise(device));
	const assets::MeshData cube = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
	const auto shifted = [&](int by) {
		assets::MeshData mesh = cube;
		for (assets::MeshVertex &vertex : mesh.Vertices)
			vertex.Position[0] += float(by);
		mesh.ComputeBounds();
		return mesh;
	};
	const auto name = [](int mesh) { return core::Name("grow." + std::to_string(mesh)); };

	const auto traffic = std::make_unique<core::GpuTrafficSample>();
	core::GpuTraffic::Reset();
	core::GpuTraffic::SetEnabled(true);
	size_t growths = 0;
	const SDL_GPUBuffer *last = table.Vertices();
	std::vector<int> held;
	size_t added = 0;
	for (int mesh = 0; mesh < 700; ++mesh) {
		REQUIRE(table.Add(name(mesh), shifted(mesh)));
		added += cube.Vertices.size() * sizeof(assets::MeshVertex) + cube.Indices.size() * sizeof(uint32_t);
		held.push_back(mesh);
		// Gaps, so what is sent lies in several runs and not only at the end.
		if (mesh % 5 == 4) {
			REQUIRE(table.Drop(name(mesh - 3), {}));
			std::erase(held, mesh - 3);
		}
		REQUIRE(table.Flush());
		if (table.Vertices() != last) ++growths, last = table.Vertices();
	}
	core::GpuTraffic::EndFrame();
	core::GpuTraffic::Read(*traffic);
	core::GpuTraffic::SetEnabled(false);
	uint64_t sent = 0;
	for (const core::GpuTrafficSource &source : traffic->Sources)
		if (source.Name.starts_with("mesh ")) sent += source.Total.UploadBytes;

	const auto vertices = ReadBack<assets::MeshVertex>(device, table.Vertices(), 0, table.HostVertexCount());
	const auto indices = ReadBack<uint32_t>(device, table.Indices(), 0, table.HostIndexCount());
	size_t wrong = 0;
	for (const int mesh : held) {
		const MeshEntry &entry = table.Resolve(name(mesh));
		const assets::MeshData expected = shifted(mesh);
		REQUIRE(entry.VertexCount == expected.Vertices.size());
		wrong += std::memcmp(
					 &vertices[size_t(entry.Whole.VertexOffset)],
					 expected.Vertices.data(),
					 expected.Vertices.size() * sizeof(assets::MeshVertex)
				 ) != 0;
		wrong += std::memcmp(
					 &indices[entry.Whole.FirstIndex],
					 expected.Indices.data(),
					 expected.Indices.size() * sizeof(uint32_t)
				 ) != 0;
	}
	INFO(growths << " growths, " << sent << " bytes sent for " << added << " added");
	CHECK(growths >= 3);
	CHECK(wrong == 0);
	CHECK(sent < added * 11 / 10);
	table.Shutdown();
}
