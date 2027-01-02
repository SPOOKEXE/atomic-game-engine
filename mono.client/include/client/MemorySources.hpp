#pragma once

// What a program with worlds holds in ordinary memory, for its CPU memory graph.
//
// With the allocator hooks of a dev build every C++ allocation has a tag, and the tags tell
// all of it. Without them only what can say its own size is told: worlds, physics, decoded
// sounds and videos. Script VMs have an allocator of their own, so they are told either way.
//
// @tier L13 · client

#include <engine/core/MemoryGraph.hpp>

#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::script {
	class Runtime;
}

namespace client {
	class SoundCatalogue;
	class VideoCatalogue;

	// Whether the heap's tags hold the memory of worlds, sounds and videos. Rows for them
	// would then count it twice.
	//
	// @since v0.28
	bool HeapTagsCountAll();

	// A world's columns by component, and the buffers of its physics.
	//
	// @param world What to call it.
	// @since v0.28
	void AddWorldMemory(
		engine::ecs::Store &store, std::string_view world, std::vector<engine::core::MemoryRow> &rows
	);

	// A script VM. Nothing for one that cannot say.
	//
	// @since v0.28
	void AddScriptMemory(
		const engine::script::Runtime &runtime,
		std::string_view world,
		std::vector<engine::core::MemoryRow> &rows
	);

	// Decoded samples, and opened videos with their sound.
	//
	// @since v0.28
	//@{
	void AddSoundMemory(const SoundCatalogue &sounds, std::vector<engine::core::MemoryRow> &rows);
	void AddVideoMemory(const VideoCatalogue &videos, std::vector<engine::core::MemoryRow> &rows);
	//@}

	// Adds the heap tags to the rows and compares them with what the system says the process
	// holds.
	//
	// @param program What the whole is called.
	// @since v0.28
	engine::core::MemoryReading
	ReadCpuMemory(std::string_view program, std::vector<engine::core::MemoryRow> rows, bool precise);
}
