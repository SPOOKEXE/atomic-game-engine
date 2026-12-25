#pragma once

// Binary glTF 2.0 (`.glb`) to and from a scene description, for the `Gltf` global.
//
// The scene is a `ScriptValue` map, the same shape both ways:
//
//   Meshes    { { Name, Positions, Normals?, Uvs?, Joints?, Weights?, Indices?,
//                 Targets? = { { Name, Positions } }, Material? } }
//   Skeleton? { { Name, Parent, Rest: CFrame, World: CFrame } }
//   Materials? { { Name, BaseColor?, Normal?, BaseColorFactor?, Roughness?,
//                  Metalness? } }
//   Scale?    metres per unit of the positions (default 1)
//   Extras?   any JSON value, written as the document's `extras`
//
// Streams are flat number arrays: three per vertex for positions, normals and
// target deltas, two for UVs (v down from the top, as glTF has it), four for
// joints and weights. A primitive with more than one `JOINTS_n`/`WEIGHTS_n`
// set decodes each vertex's four heaviest influences across all of them,
// renormalised. Indices, materials and parents count from 0, with -1 for
// a root joint. `Rest` is a joint's transform in its parent, `World` its
// transform in the model, both in the positions' units. Every mesh with joints
// is skinned to the one skeleton.
//
// Decoding reads every triangle-list primitive of every mesh (one entry per
// primitive), the first skin, and each material's texture file names. Accessors
// of any component type are read, normalised where flagged; sparse accessors
// and embedded data URIs are refused.
//
// @tier L9 · shared

#include <engine/script/Codec.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace engine::script::gltf {

	// Writes `scene` as a `.glb`. Leaves `out` alone and sets `failure` when the
	// scene is malformed.
	bool Encode(const ScriptValue &scene, std::vector<std::byte> &out, std::string &failure);

	// What a `.glb` holds: its JSON document and its binary chunk.
	struct Parts {
		ScriptValue Document;
		std::vector<std::byte> Binary;
	};

	bool Split(std::span<const std::byte> glb, Parts &out, std::string &failure);

	// Accessor `index` of a split `.glb` as numbers, components in order.
	bool ReadAccessor(const Parts &parts, size_t index, std::vector<double> &out, std::string &failure);

	// The scene in `glb`, in `Encode`'s shape, with positions divided by `scale`
	// (metres per unit wanted back). A file that decodes to more than 16777216
	// numbers, counting an accessor each time it is named, is refused.
	bool DecodeScene(const Parts &parts, double scale, ScriptValue &scene, std::string &failure);
}
