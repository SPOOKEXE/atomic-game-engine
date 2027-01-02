#pragma once

// What the renderer's resources hold on the graphics card, for a memory graph.
//
// @tier L12 · client

#include <engine/core/MemoryGraph.hpp>

#include <vector>

namespace engine::render {
	class Renderer;

	// Adds a row for each system with live buffers and textures. A resource belongs to the
	// system that asked for it (`core::CurrentSystem`), in every build. A render target that
	// waits in the pool belongs to `Render`.
	//
	// With `precise`, a system's resources are split into families, and those by shape, format
	// and use. With the allocator hooks they also stand under the heap tags they were made in.
	// That reads every resource under the tracker's lock: sample it slowly.
	//
	// The bytes are what was asked for, as in `GpuMemoryStatistics`, and not what the driver
	// set aside.
	//
	// @since v0.28
	// @client
	void AddGpuMemory(const Renderer &renderer, bool precise, std::vector<core::MemoryRow> &rows);

	// Adds a row for the CPU's copy of every mesh, for the graph of the CPU. It comes from the
	// system and not from the heap, so no heap tag has it.
	//
	// @since v0.28
	// @client
	void AddMeshCopies(const Renderer &renderer, std::vector<core::MemoryRow> &rows);
}
