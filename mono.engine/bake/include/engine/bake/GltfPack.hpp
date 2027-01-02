#pragma once

// Joins a `.gltf` and the files its buffers are in.
//
// @tier L9 · shared

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace engine::bake {

	// Reads one buffer's file, or returns `false` when there is none.
	//
	// @param uri The path beside the document, with its `%20`s undone.
	using GltfBuffer = std::function<bool(const std::string &uri, std::vector<std::byte> &out)>;

	// Turns a `.gltf` whose buffers are files of their own into the one `.glb` the
	// importer reads. This module opens no file, so the caller does it.
	//
	// @param document The `.gltf`. A `.glb`, or one that names no file, is left
	//                 alone: `packed` stays empty and the document is what to read.
	// @param read     Called once for each buffer that is a file, in order.
	// @param packed   Filled when there was something to join.
	// @param failure  Set to why on failure, naming the buffer.
	// @return `false` when a buffer cannot be read, is shorter than the document
	//         says, or a field has the wrong type.
	bool PackGltf(
		std::span<const std::byte> document,
		const GltfBuffer &read,
		std::vector<std::byte> &packed,
		std::string &failure
	);
}
