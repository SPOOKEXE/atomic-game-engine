#pragma once

// How big each mesh a world knows about is, by name.
//
// **This exists because a part does not know what it is made of.** `Visual::
// Mesh` is a name - rule 4, so it survives a save file and a wire - and the
// geometry behind that name lives wherever the bytes were read: the renderer's
// `MeshTable` on a client, and nowhere at all on a headless server. A script
// asking `MeshPart.TrianglesCount` is asking a question about the *mesh*, and
// this is the one place in the shared tier that can answer it.
//
// **A count per mesh, never per part.** A thousand parts naming one mesh share
// one entry, and `scene/AGENTS.md` refuses the alternative in as many words: a
// derived fact cached on a row goes stale silently the first time the thing it
// was derived from changes. Here there is one copy, written where the mesh was
// read, and a part holds only the name it already held.
//
// **A triangle count is not device data**, which is what makes it legal here at
// all - apply this module's own test: a server with no graphics stack could
// produce this number and mean it, because it is `Indices.size() / 3` of a file
// on disk. What it could not produce is a GPU buffer offset, and that is why
// `render::MeshRange` stays where it is.
//
// **Nothing here reads a mesh.** `scene` may not link `assets` - see
// AGENTS.md - so this takes an integer from
// whoever *did* read the mesh rather than taking `assets::MeshData` and pulling
// the number out itself. The client's content pump is that caller today.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// A data-rig reply can retain this many vertices. At 16 bytes each the
	// per-mesh, per-world skinning payload is at most 16 KiB, rather than a copy
	// of an asset's four-million-vertex render stream.
	inline constexpr size_t MAXIMUM_RETAINED_SKINNING_VERTICES = 1024;

	// One vertex's authored skin palette references. Joint numbers are local to
	// the mesh's named skeleton palette, never process-local entity IDs.
	struct MeshSkinningVertex {
		// Four mesh-local skeleton-palette indices influencing this vertex.
		std::array<uint16_t, 4> Joints{};
		// Corresponding uint16-normalized influence weights.
		std::array<uint16_t, 4> Weights{};
	};
	static_assert(sizeof(MeshSkinningVertex) == 16);

	// The bounded skinning source that arrived with one published mesh. We keep
	// the exact uint16 normalization the renderer consumes, so data export never
	// has to reconstruct weights from a pose or a GPU buffer.
	struct MeshSkinning {
		// Number of joints in the mesh-local skeleton palette.
		uint16_t JointCount = 0;

		// The full mesh source count. It remains exact when `Vertices` retains
		// only the bounded prefix, so export can refuse a non-exportable mesh
		// rather than silently returning a partial skin.
		uint32_t VertexCount = 0;

		// Retained prefix of source vertex palette references and weights.
		std::vector<MeshSkinningVertex> Vertices;
	};

	// One joint of the skin a published mesh was authored against.
	struct MeshSourceJoint {
		// What the source file called it.
		std::string Name;
		// Parent palette slot, lower than this joint's own, or `NO_PARENT`.
		uint16_t Parent = 0xFFFFu;
		// Local rest frame relative to the parent joint.
		core::CFrame Rest;
		// Mesh space into joint space at bind time.
		core::CFrame InverseBind;

		static constexpr uint16_t NO_PARENT = 0xFFFFu;
	};

	// A published mesh's geometry, kept so `ContentService:ReadMesh` can hand it
	// to a script. Arrays are packed and ready to copy into script buffers.
	//
	// **Shared and immutable**: one decode feeds every world that received the
	// mesh, so a world holds a pointer rather than a copy. Bounded by
	// `assets::Mesh`'s vertex and index ceilings, which the reader enforced.
	struct MeshSource {
		uint32_t VertexCount = 0;
		// f32 x3, f32 x3 and f32 x2 per vertex.
		std::vector<float> Positions;
		std::vector<float> Normals;
		std::vector<float> UVs;
		// u16 x4 slots and f32 x4 weights per vertex, both empty when unskinned.
		std::vector<uint16_t> Joints;
		std::vector<float> Weights;
		// u32 triangle list.
		std::vector<uint32_t> Indices;
		// First index and index count of each material run.
		std::vector<std::array<uint32_t, 2>> Submeshes;
		// Palette length the joint indices may name.
		uint16_t JointCount = 0;
		// The skin's joints, one per palette slot, or empty when the file had none.
		std::vector<MeshSourceJoint> Skeleton;
		// The mesh's morph targets, in the mesh's order.
		std::vector<MorphShape> Morphs;
	};

	// What a world knows about the meshes named on its parts.
	//
	// **Derived rather than authored, so it is not saved.** Its registration
	// writes nothing and reads back empty, exactly as `engine::render::DrawList`'s
	// does: the contents come from whatever registered the meshes this run, and
	// a save file carrying last run's counts would be a number that agrees with
	// nothing on disk. A world reloaded with no content attached honestly knows
	// nothing, which is the same answer it gives before content arrives.
	//
	// @since v0.9
	struct MeshCatalogue {
		// Triangles per mesh, keyed by `core::Name::Id`.
		//
		// The id rather than the `Name`, matching `render::MeshTable::Entries`:
		// a `Name` is already an integer in this process and hashing the
		// integer skips the registry lock that comparing text would take.
		std::unordered_map<uint32_t, uint32_t> Triangles;

		// Authored object-space extents, keyed like triangles.
		std::unordered_map<uint32_t, core::Vector3> Sizes;

		// How many triangles a mesh has, or zero when this world has not been
		// told.
		//
		// **Zero means "not known here", not "empty".** A mesh with no
		// triangles is not a thing a publisher produces - `assets::Mesh::Read`
		// refuses one - so the two cases cannot be confused, and the honest
		// answer on a headless server is the same as the honest answer before
		// the content pump has run.
		//
		// @param mesh The mesh's name.
		// @return The count, or zero.
		uint32_t Find(const core::Name &mesh) const;

		// The sheets a mesh's own submeshes name, keyed the same way.
		//
		// **What a script cannot otherwise find out.** A `MeshPart` wearing no
		// `ColorMap` shows whatever each submesh recorded at bake time, and
		// those names live *inside* the mesh file - so an author who wants to
		// swap a model's sheet has no way to learn what it is wearing, and no
		// name to put back. Recorded here at intake, where the file is open and
		// the names are readable, exactly as the triangle count is.
		//
		// **In submesh order and duplicates kept.** A character with twenty
		// submeshes sharing four sheets is four names repeated, and collapsing
		// them would lose which run wears which - a fact the day something wants
		// per-submesh overrides.
		//
		// @since v0.13
		std::unordered_map<uint32_t, std::vector<core::Name>> Textures;

		// Exact authored skin weights keyed by the stable mesh name. This is
		// intake metadata, like triangle counts: it is rebuilt from content and
		// never survives a save without the mesh that supplied it.
		std::unordered_map<uint32_t, MeshSkinning> Skinning;

		// Readable geometry keyed by the mesh name, for `ReadMesh`.
		std::unordered_map<uint32_t, std::shared_ptr<const MeshSource>> Sources;

		// The sheets a mesh names, or an empty span.
		//
		// **Empty means "not known here", like `Find`'s zero.** A mesh whose
		// submeshes name nothing is a real thing - every built-in is one - so
		// this cannot distinguish that from a mesh nothing has recorded, and
		// says so rather than implying otherwise.
		//
		// @param mesh The mesh's name.
		// @return Its sheets, valid until the catalogue is next written.
		// @since v0.13
		std::span<const core::Name> Sheets(const core::Name &mesh) const;
	};

	// The world's catalogue, creating an empty one if it has none.
	//
	// **`RegisterSceneComponents` must have run first**, as it must before any
	// resource here is set. `SetResource` keys on a component id, and one
	// minted before the explicit registration lands takes the compiler's
	// spelling of the type - which aborts the whole process when the
	// registration finally arrives, at a call site with nothing to do with this
	// one. It is order-dependent, so it passes most runs.
	//
	// @param store The world.
	// @return The catalogue.
	MeshCatalogue &MeshesOf(ecs::Store &store);

	// Records how many triangles a mesh has.
	//
	// **Last writer wins, and re-registering is legal**, because that is what
	// the content path does: a publisher may replace a mesh under a name it
	// already used, and a catalogue that refused the second one would keep
	// answering with the geometry that is no longer drawn.
	//
	// @param store     The world.
	// @param mesh      The mesh's name.
	// @param triangles How many triangles it has.
	// @param sheets    The textures its submeshes name, in submesh order.
	//        Replaces whatever was recorded, because a republished mesh may
	//        name different ones and a merge would leave a sheet listed that
	//        the geometry no longer wears.
	// @param skinning  The authored joint indices and weights, when present.
	// @param size      Finite nonnegative object-space extent, or zero when unknown.
	// @return `false` for an invalid name.
	bool RecordMesh(
		ecs::Store &store,
		const core::Name &mesh,
		uint32_t triangles,
		std::span<const core::Name> sheets = {},
		const MeshSkinning &skinning = {},
		core::Vector3 size = {}
	);
	// Removes metadata for a resource retired from this world's residency.
	bool ForgetMesh(ecs::Store &store, const core::Name &mesh);

	// Records the readable geometry for a mesh, replacing any earlier one.
	// @return `false` for an invalid name or a null source.
	bool
	RecordMeshSource(ecs::Store &store, const core::Name &mesh, std::shared_ptr<const MeshSource> source);

	// The readable geometry for a mesh, or null when this world has not
	// received it. Never creates the resource.
	std::shared_ptr<const MeshSource> MeshSourceOf(const ecs::Store &store, const core::Name &mesh);

	// Copies the exact skinning source for a mesh. Returns false when this world
	// has not received that mesh; a successful empty result means an observed
	// unskinned mesh rather than invented zero-weight vertices.
	bool SkinningOf(const ecs::Store &store, const core::Name &mesh, MeshSkinning &out);

	// The sheets a mesh's submeshes name, in this world.
	//
	// The `const` reader, like `TrianglesOf`: it never creates the resource, so
	// a property getter and a script binding can both use it.
	//
	// @param store The world.
	// @param mesh  The mesh's name.
	// @param out   Filled with the sheets. Cleared first.
	// @return How many there are.
	// @since v0.13
	size_t SheetsOf(const ecs::Store &store, const core::Name &mesh, std::vector<core::Name> &out);

	// How many triangles a mesh has in this world, or zero.
	//
	// The `const` reader, so a property getter can use it: it never creates the
	// resource, and a world that has none answers zero rather than acquiring an
	// empty one from inside a read.
	//
	// @param store The world.
	// @param mesh  The mesh's name.
	// @return The count, or zero.
	uint32_t TrianglesOf(const ecs::Store &store, const core::Name &mesh);

	// Authored object-space size, or zero before content arrives.
	core::Vector3 MeshSizeOf(const ecs::Store &store, const core::Name &mesh);
}
