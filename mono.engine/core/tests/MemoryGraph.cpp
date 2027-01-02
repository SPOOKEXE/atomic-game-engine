#include <engine/core/HeapProfile.hpp>
#include <engine/core/MemoryGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/SystemScope.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.core.memorygraph")
TEST_DEPENDS("engine.core.heapprofile")
TEST_DEPENDS("engine.core.framegraph")
TEST_TIER("fast")

using namespace engine::core;

namespace {
	constexpr size_t BLOCK = 256 * 1024;

	const MemoryNode *Find(const MemoryReading &reading, std::string_view name, ProfileCategory system) {
		for (const MemoryNode &node : reading.Nodes)
			if (node.Depth > 1 && node.Name == name && node.System == system) return &node;
		return nullptr;
	}

	uint64_t BytesOf(const MemoryReading &reading, std::string_view name, ProfileCategory system) {
		const MemoryNode *node = Find(reading, name, system);
		return node == nullptr ? 0 : node->Bytes;
	}

	// Every node holds what its children do and its own, and starts after its parent.
	void CheckAddsUp(const MemoryReading &reading) {
		std::vector<uint64_t> below(reading.Nodes.size(), 0);
		for (size_t index = reading.Nodes.size(); index-- > 0;) {
			const MemoryNode &node = reading.Nodes[index];
			CHECK(node.Bytes == below[index] + node.SelfBytes);
			if (index == 0) break;
			REQUIRE(node.Parent < index);
			CHECK(node.Depth == reading.Nodes[node.Parent].Depth + 1);
			below[node.Parent] += node.Bytes;
		}
	}
}

TEST_CASE("a memory reading is one bar to a system, or all that is inside them", "[memory]") {
	const std::vector<MemoryRow> rows{
		{.Name = "frame", .System = ProfileCategory::Render, .Bytes = 10, .Count = 1},
		{.Name = "shadows", .Parent = 0, .System = ProfileCategory::Render, .Bytes = 300, .Count = 3},
		// Another system's work inside the frame is not the renderer's memory.
		{.Name = "solver", .Parent = 1, .System = ProfileCategory::Physics, .Bytes = 50, .Count = 2},
		{.Name = "contacts", .Parent = 2, .System = ProfileCategory::Physics, .Bytes = 25, .Count = 1},
		// Its own system comes back below that, and stands under its nearest own row.
		{.Name = "debug lines", .Parent = 3, .System = ProfileCategory::Render, .Bytes = 5, .Count = 1},
		// The same bar opened in two places.
		{.Name = "solver", .System = ProfileCategory::Physics, .Bytes = 7, .Count = 1},
		{.Name = "empty", .System = ProfileCategory::Audio},
	};

	const MemoryReading coarse = BuildMemoryReading("client", 1000, rows, false);
	REQUIRE(coarse.Nodes.size() == 4);
	CHECK_FALSE(coarse.Precise);
	CHECK(coarse.Nodes[0].Name == "client");
	CHECK(coarse.Nodes[1].System == ProfileCategory::Render);
	CHECK(coarse.Nodes[1].Bytes == 315);
	CHECK(coarse.Nodes[1].Count == 5);
	CHECK(coarse.Nodes[2].System == ProfileCategory::Physics);
	CHECK(coarse.Nodes[2].Bytes == 82);
	// The rest of the program is said to be unknown, and is not hidden.
	CHECK(coarse.Nodes[3].Name == UNCOUNTED_MEMORY);
	CHECK_FALSE(coarse.Nodes[3].Counted);
	CHECK(coarse.Nodes[3].Bytes == 603);
	CHECK(coarse.TotalBytes() == 1000);
	CHECK(coarse.CountedBytes() == 397);
	CheckAddsUp(coarse);

	const MemoryReading precise = BuildMemoryReading("client", 1000, rows, true);
	CHECK(precise.Precise);
	CheckAddsUp(precise);
	for (const ProfileCategory system :
		 {ProfileCategory::Render, ProfileCategory::Physics, ProfileCategory::Audio})
		CHECK(precise.SystemBytes(system) == coarse.SystemBytes(system));
	const MemoryNode *shadows = Find(precise, "shadows", ProfileCategory::Render);
	REQUIRE(shadows != nullptr);
	CHECK(precise.Nodes[shadows->Parent].Name == "frame");
	const MemoryNode *lines = Find(precise, "debug lines", ProfileCategory::Render);
	REQUIRE(lines != nullptr);
	CHECK(precise.Nodes[lines->Parent].Name == "shadows");
	const MemoryNode *solver = Find(precise, "solver", ProfileCategory::Physics);
	REQUIRE(solver != nullptr);
	CHECK(solver->Bytes == 82);
	CHECK(solver->SelfBytes == 57);
	CHECK(solver->Depth == 2);

	// What is known of the rest stands under it, never wider than it is.
	const std::vector<MemoryRow> rest{{.Name = "libraries", .Bytes = 400}, {.Name = "shared", .Bytes = 900}};
	const MemoryReading told = BuildMemoryReading("client", 1000, rows, true, rest);
	CheckAddsUp(told);
	CHECK(told.CountedBytes() == 397);
	const auto libraries = std::find_if(told.Nodes.begin(), told.Nodes.end(), [](const MemoryNode &node) {
		return node.Name == "libraries";
	});
	REQUIRE(libraries != told.Nodes.end());
	CHECK_FALSE(libraries->Counted);
	CHECK(libraries->Bytes == 400);
	CHECK(told.Nodes[libraries->Parent].Name == UNCOUNTED_MEMORY);
	CHECK(told.Nodes[libraries->Parent].Bytes == 603);
	CHECK(BuildMemoryReading("client", 1000, rows, false, rest).Nodes.size() == 4);

	// Less in all than was counted, as when pages are swapped out, is not a negative bar.
	const MemoryReading swapped = BuildMemoryReading("client", 100, rows, false);
	CHECK(swapped.TotalBytes() == 397);
	CHECK(swapped.Nodes.size() == 3);
	CHECK(BuildMemoryReading("client", 0, {}, true).Nodes.size() == 1);

	CHECK(FormatMemory(0) == "0 B");
	CHECK(FormatMemory(1023) == "1023 B");
	CHECK(FormatMemory(1536) == "1.5 KiB");
	CHECK(FormatMemory(uint64_t{3} << 30) == "3.0 GiB");
}

TEST_CASE("a thread knows the system it works for, recording or not", "[memory]") {
	for (const bool recording : {false, true}) {
		FrameGraph::SetEnabled(recording);
		if (recording) FrameGraph::BeginFrame();
		CHECK(CurrentSystem() == ProfileCategory::Engine);
		{
			ENGINE_PROFILE_CAT("memorygraph.outer", ProfileCategory::Physics);
			CHECK(CurrentSystem() == ProfileCategory::Physics);
			{
				// General work belongs to whoever asked for it.
				ENGINE_PROFILE_CAT("memorygraph.general", ProfileCategory::Engine);
				CHECK(CurrentSystem() == ProfileCategory::Physics);
				ENGINE_PROFILE_DYNAMIC("memorygraph.named", std::string("a name"), ProfileCategory::Audio);
				CHECK(CurrentSystem() == ProfileCategory::Audio);
				std::thread([] { CHECK(CurrentSystem() == ProfileCategory::Engine); }).join();
			}
			CHECK(CurrentSystem() == ProfileCategory::Physics);
			// Past the deepest span the graph keeps, where a scope has no index of its own.
			const auto descend = [](const auto &self, size_t depth) -> void {
				if (depth == 0) return;
				ENGINE_PROFILE_CAT("memorygraph.deep", ProfileCategory::Weather);
				CHECK(CurrentSystem() == ProfileCategory::Weather);
				self(self, depth - 1);
				CHECK(CurrentSystem() == ProfileCategory::Weather);
			};
			descend(descend, FrameGraph::MAXIMUM_DEPTH + 4);
			CHECK(CurrentSystem() == ProfileCategory::Physics);
		}
		CHECK(CurrentSystem() == ProfileCategory::Engine);
		if (recording) {
			FrameGraph::EndFrame();
			const auto &spans = FrameGraph::Spans();
			const auto named = std::find_if(spans.begin(), spans.end(), [](const auto &span) {
				return span.Name == "a name";
			});
			REQUIRE(named != spans.end());
			CHECK(named->Category == ProfileCategory::Audio);
			CHECK(named->Depth == 2);
		}
		FrameGraph::SetEnabled(false);
	}
}

TEST_CASE("heap memory is charged to the system that was at work", "[memory]") {
	std::vector<MemoryRow> before;
	AddHeapMemory(before);
	if (!HeapProfile::IsCompiledIn()) {
		CHECK(before.empty());
		CHECK(SystemOfHeapTag(1) == ProfileCategory::Engine);
		SUCCEED("allocator hooks are not compiled in");
		return;
	}
	// One name, as the scheduler's "system" is, opened for two systems in turn.
	const auto allocate = [](ProfileCategory system, size_t bytes) {
		ENGINE_PROFILE_CAT("memorygraph.shared", system);
		ENGINE_HEAP_SCOPE("memorygraph.inner");
		return std::make_unique<std::byte[]>(bytes);
	};
	auto audio = allocate(ProfileCategory::Audio, BLOCK);
	auto weather = allocate(ProfileCategory::Weather, 3 * BLOCK);
	// And once more, which finds the tags there already.
	auto more = allocate(ProfileCategory::Audio, BLOCK);

	const auto read = [] {
		std::vector<MemoryRow> rows;
		AddHeapMemory(rows);
		return BuildMemoryReading("test", 0, rows, true);
	};
	const MemoryReading reading = read();
	CheckAddsUp(reading);
	CHECK(BytesOf(reading, "memorygraph.shared", ProfileCategory::Audio) == 2 * BLOCK);
	CHECK(BytesOf(reading, "memorygraph.shared", ProfileCategory::Weather) == 3 * BLOCK);
	const MemoryNode *inner = Find(reading, "memorygraph.inner", ProfileCategory::Weather);
	REQUIRE(inner != nullptr);
	CHECK(reading.Nodes[inner->Parent].Name == "memorygraph.shared");
	CHECK(inner->Count == 1);

	weather.reset();
	CHECK(BytesOf(read(), "memorygraph.shared", ProfileCategory::Weather) == 0);
	CHECK(BytesOf(read(), "memorygraph.shared", ProfileCategory::Audio) == 2 * BLOCK);
}
