#pragma once

// The per-format model readers behind the rows of `Importer.cpp`.
//
// Private, because which formats exist is the registry's business.

#include <engine/bake/Model.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::bake {

	// The ceiling every importer checks a declared count against.
	//
	// **One number rather than one per format**, because the question each of
	// them is asking is the same: is this count plausible for a mesh, or is it
	// four bytes an attacker chose. It matches `assets::Mesh::MAXIMUM_VERTICES`
	// deliberately - an importer that accepted more than the format can store
	// would do the whole parse and then fail at the write.
	constexpr uint64_t MAXIMUM_IMPORTED_VERTICES = 4u * 1024u * 1024u;

	// The same, for indices.
	constexpr uint64_t MAXIMUM_IMPORTED_INDICES = 16u * 1024u * 1024u;

	// Imports glTF 2.0, as `.glb` or as raw JSON.
	//
	// @param bytes   The file.
	// @param out     Filled on success, left alone on failure.
	// @param failure Set to why on failure.
	// @return `false` on anything malformed or unsupported.
	bool ReadGltf(std::span<const std::byte> bytes, ImportedModel &out, std::string &failure);

	// `%20` in a glTF `uri` back to a space. What is not an escape is kept.
	std::string UriPath(std::string_view uri);

	// The bytes of a base64 `data:` uri, or `false` for any other.
	bool DataUri(std::string_view uri, std::vector<std::byte> &out);

	// Imports a Wavefront OBJ.
	//
	// @param bytes   The file.
	// @param out     Filled on success, left alone on failure.
	// @param failure Set to why on failure.
	// @return `false` on anything malformed.
	bool ReadObj(std::span<const std::byte> bytes, ImportedModel &out, std::string &failure);

	// Imports a PMX model.
	//
	// @param bytes   The file.
	// @param out     Filled on success, left alone on failure.
	// @param failure Set to why on failure.
	// @return `false` on anything malformed or unsupported.
	bool ReadPmx(std::span<const std::byte> bytes, ImportedModel &out, std::string &failure);

	// Imports the meshes a Blender file shows in its active scene.
	//
	// Reads the file's own structure table, so one reader covers every version
	// from 2.63, where polygons arrived, to the 5.x container. Collections hidden
	// from renders are skipped, collection instances are expanded, and modifiers
	// are named in the notes because their result is not in the file.
	//
	// @param bytes   The file, plain, gzip or Zstandard.
	// @param out     Filled on success, left alone on failure.
	// @param failure The object at fault and why.
	// @return `false` on anything malformed or unsupported.
	bool ReadBlend(std::span<const std::byte> bytes, ImportedModel &out, ImportNote &failure);

	// Imports the meshes of an FBX 7 scene, binary or text.
	//
	// Units and axes come from the file. Skin clusters become the joint palette
	// and blend shapes become morph targets. Animation is not read.
	//
	// @param bytes   The file.
	// @param out     Filled on success, left alone on failure.
	// @param failure The object at fault and why.
	// @return `false` on anything malformed or unsupported.
	bool ReadFbx(std::span<const std::byte> bytes, ImportedModel &out, ImportNote &failure);
}
