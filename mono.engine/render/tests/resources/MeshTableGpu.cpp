// That the mesh table's buffers hold what was added, over growths and gaps, and that a
// growth sends the new meshes and not the whole table again. That no submission carries
// more than a piece, and that one which fails leaves the table as it was.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "diagnostics/GpuTransfers.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.meshtablegpu")
TEST_DEPENDS("engine.render.meshtable")

namespace {
	// `count` elements of a device buffer from element `first`, as a command that first
	// ran `before` finds them.
	template <class T>
	std::vector<T> ReadBack(
		SDL_GPUDevice *device,
		const std::function<SDL_GPUBuffer *(SDL_GPUCommandBuffer *)> &before,
		size_t first,
		size_t count
	) {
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
		SDL_GPUBuffer *const buffer = before(command);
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
	template <class T>
	std::vector<T> ReadBack(SDL_GPUDevice *device, SDL_GPUBuffer *buffer, size_t first, size_t count) {
		return ReadBack<T>(device, [buffer](SDL_GPUCommandBuffer *) { return buffer; }, first, count);
	}

	// A strip whose vertices and channels all hold numbers of `seed`: four channels, or the
	// first and third of an even seed.
	assets::MeshData Strip(uint32_t vertices, float seed, bool channels = true) {
		assets::MeshData mesh;
		for (uint32_t vertex = 0; vertex < vertices; ++vertex)
			mesh.Vertices.push_back({{float(vertex % 2), float(vertex / 2), seed}, {0, 0, 1}, {0, seed}});
		for (uint32_t vertex = 0; vertex + 2 < vertices; ++vertex)
			mesh.Indices.insert(mesh.Indices.end(), {vertex, vertex + 1, vertex + 2});
		if (channels)
			for (size_t channel = 0; channel < assets::MeshData::SHADER_CHANNELS;
				 channel += int(seed) % 2 == 0 ? 2 : 1)
				for (uint32_t vertex = 0; vertex < vertices; ++vertex)
					mesh.Attributes[channel].push_back({seed, float(channel), float(vertex), 1});
		mesh.ComputeBounds();
		return mesh;
	}

	// How many of `held` the device buffers hold wrongly: vertices, indices, the channel
	// row and the channel values. What the host holds is what the device has to.
	size_t WrongOnDevice(
		SDL_GPUDevice *device, const MeshTable &table, const std::map<std::string, assets::MeshData> &held
	) {
		const auto vertices =
			ReadBack<assets::MeshVertex>(device, table.Vertices(), 0, table.HostVertexCount());
		const auto indices = ReadBack<uint32_t>(device, table.Indices(), 0, table.HostIndexCount());
		const std::vector<uint32_t> host = table.BuildAttributeWords();
		const auto words = ReadBack<uint32_t>(device, table.Attributes(), 0, host.size());
		size_t wrong = 0;
		for (const auto &[name, mesh] : held) {
			const MeshEntry &entry = table.Resolve(core::Name(name));
			bool right =
				entry.VertexCount == mesh.Vertices.size() &&
				std::equal(
					mesh.Indices.begin(), mesh.Indices.end(), indices.begin() + entry.Whole.FirstIndex
				) &&
				std::memcmp(
					&vertices[size_t(entry.Whole.VertexOffset)],
					mesh.Vertices.data(),
					mesh.Vertices.size() * sizeof(assets::MeshVertex)
				) == 0;
			if (!mesh.Attributes[0].empty()) {
				const uint32_t mask = mesh.Attributes[1].empty() ? 0b0101 : 0b1111;
				bool row = false;
				for (uint32_t at = 0; at < words[0] && at < host[0]; ++at)
					row = row || (words[2 + at * 4] == uint32_t(entry.Whole.VertexOffset) &&
								  words[3 + at * 4] == entry.VertexCount &&
								  words[4 + at * 4] == entry.AttributeFirst && words[5 + at * 4] == mask);
				right = right && row && words[1] == host[1];
				size_t at = words[1] + size_t(entry.AttributeFirst) * 4;
				for (size_t vertex = 0; right && vertex < mesh.Vertices.size(); ++vertex)
					for (const auto &channel : mesh.Attributes) {
						if (channel.empty()) continue;
						right = right && std::memcmp(&words[at], channel[vertex].data(), 16) == 0;
						at += 4;
					}
			}
			wrong += !right;
		}
		return wrong;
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

TEST_CASE(
	"a level of meshes goes to the device in small submissions before the frame", "[render][meshtable][gpu]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	SDL_GPUDevice *const device = RendererAccess::State(fixture.Render)->Device;
	const struct Disarm {
		~Disarm() {
			test_support::MeshBufferFailure.Disarm();
			test_support::MeshSubmissionFailure.Disarm();
		}
	} disarm;
	MeshTable table;
	REQUIRE(table.Initialise(device));
	std::map<std::string, assets::MeshData> held;
	float seed = 0;
	const auto add = [&](const std::string &name, uint32_t vertices, bool channels = true) {
		held[name] = Strip(vertices, ++seed, channels);
		REQUIRE(table.Add(core::Name(name), held[name]));
	};
	constexpr uint32_t LARGE = 60'000;

	// About 40 MB in one frame, in pieces. The frame's own command finds it all there.
	for (int mesh = 0; mesh < 6; ++mesh)
		add("large." + std::to_string(mesh), LARGE);
	const MeshEntry last = table.Resolve(core::Name("large.5"));
	const auto seen = ReadBack<assets::MeshVertex>(
		device,
		[&](SDL_GPUCommandBuffer *command) {
			REQUIRE(table.Record(command));
			return table.Vertices();
		},
		size_t(last.Whole.VertexOffset),
		LARGE
	);
	table.Settle(true);
	CHECK(std::memcmp(seen.data(), held["large.5"].Vertices.data(), LARGE * sizeof(seen[0])) == 0);
	CHECK(table.LargestSubmissionBytes() <= MeshTable::SUBMISSION_BYTES);
	CHECK(table.SubmissionCount() >= 3);
	CHECK(WrongOnDevice(device, table, held) == 0);

	// More rows than there was room for move every value, beside one mesh that is replaced
	// and one that goes in the same frame. Only what is new is sent.
	const auto grow = [&](const std::string &prefix, int meshes) {
		for (int mesh = 0; mesh < meshes; ++mesh)
			add(prefix + std::to_string(mesh), 4);
	};
	grow("row.", 70);
	add("large.1", LARGE / 2);
	REQUIRE(table.Drop(core::Name("large.2"), {}));
	held.erase("large.2");
	const size_t before = table.UploadedAttributeBytes();
	REQUIRE(table.Flush());
	const size_t sent = table.UploadedAttributeBytes() - before;
	INFO(sent << " bytes of channels sent for " << (LARGE / 2 + 70 * 4) * 64 << " new");
	CHECK(sent < (LARGE / 2 + 70 * 4) * 64 + 4096);
	CHECK(WrongOnDevice(device, table, held) == 0);

	// A buffer that cannot be made, and a first piece that cannot be handed in: the table
	// keeps its buffers and what they hold, and owes the same runs still.
	const auto settled = held;
	const auto unchanged = [&](auto &&attempt) {
		const std::array buffers{table.Vertices(), table.Indices(), table.Attributes()};
		const size_t owed = table.PendingVertexCount(), records = table.PendingAttributeRecordCount();
		CHECK_FALSE(attempt());
		CHECK(buffers == std::array{table.Vertices(), table.Indices(), table.Attributes()});
		CHECK(table.PendingVertexCount() == owed);
		CHECK(table.PendingAttributeRecordCount() == records);
		const MeshEntry &kept = table.Resolve(core::Name("large.3"));
		const auto read =
			ReadBack<assets::MeshVertex>(device, table.Vertices(), size_t(kept.Whole.VertexOffset), LARGE);
		CHECK(std::memcmp(read.data(), held["large.3"].Vertices.data(), LARGE * sizeof(read[0])) == 0);
	};
	for (int mesh = 6; mesh < 16; ++mesh)
		add("large." + std::to_string(mesh), LARGE);
	grow("more.", 70);
	unchanged([&] {
		test_support::MeshBufferFailure.Arm();
		return table.Flush();
	});
	unchanged([&] {
		test_support::MeshSubmissionFailure.Arm(0);
		return table.Flush();
	});
	// A later piece that fails leaves what was there right, and everything is sent again.
	test_support::MeshSubmissionFailure.Arm(1);
	CHECK_FALSE(table.Flush());
	CHECK(WrongOnDevice(device, table, settled) == 0);
	REQUIRE(table.Flush());
	CHECK(WrongOnDevice(device, table, held) == 0);

	// A small delta goes with the frame, and is owed again when that one is never submitted.
	const size_t submissions = table.SubmissionCount();
	for (const bool lost : {true, false}) {
		if (lost) add("large.3", 100);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(table.Record(command));
		CHECK(table.PendingVertexCount() == 0);
		REQUIRE((lost ? SDL_CancelGPUCommandBuffer(command) : SDL_SubmitGPUCommandBuffer(command)));
		table.Settle(!lost);
		CHECK(table.PendingVertexCount() == (lost ? 100 : 0));
	}
	CHECK(table.SubmissionCount() == submissions);
	CHECK(table.LargestSubmissionBytes() <= MeshTable::SUBMISSION_BYTES);
	CHECK(WrongOnDevice(device, table, held) == 0);
	table.Shutdown();
}
