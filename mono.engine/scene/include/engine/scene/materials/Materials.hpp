#pragma once

// What a part is made of, as an asset rather than as a word.
//
// **`Enum.Material` is something else.** `BasePart.Material` names a row of the
// `SurfaceTable`, which says how a part feels: its friction and its bounce. It
// draws nothing, because a name is not a texture. What a part looks like is only
// ever said here.
//
// ## A `Material` is an instance, not a field
//
// A material carries textures, factors, a shader and that shader's values, so it
// is an object in the tree. It is an `Instance` and not a `PVInstance`, because it
// has no place in the world of its own.
//
// ## Which parts wear it
//
// A part or a `ClothLattice` wears the `Material` its `MaterialInstance` names, so
// thousands of parts share one kept in `ReplicatedStorage`. One that names none
// wears a `Material` child, the last of several, and one without either wears the `Fur`
// of the Model around it, see `Fur.hpp`. `MaterialOf` is that rule, and everything that
// asks what a part wears goes through it.
//
// ## The resolve pass, and what it writes
//
// `ResolveMaterials` works each `Material` out once and writes the answer into the
// `SurfaceAppearance` of every part wearing it, because the draw collection is a
// batched walk over a fixed signature and cannot follow a reference. The
// instance's own value wins where it was set, then the `.amat` asset's, then the
// default. A value equal to the property's default is not set.
//
// **A part that stops wearing one is cleared**, however it stopped: its row is
// marked `Dressed`, and a marked row nothing dresses goes back to the default.
//
// **What it writes is derived**, so it is never saved or sent: each host resolves
// its own from the `Material` it holds.
//
// The pass compares before it writes: a `SurfaceAppearance` write redraws the
// part and asks for its content again.
//
// ## Nothing here reads a material file
//
// `scene` is `shared` and does not link `assets`. The catalogue takes a texture
// name from whoever *did* read the `.amat` - the client's content pump, the same
// caller as `RecordMesh` and `RecordTexture` - which is `TextureCatalogue`'s
// rule and its reason.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <functional>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	struct PropertyDescriptor;
	class Store;
}

namespace engine::scene {
	struct SurfaceAppearance;

	// What a world knows about the materials its parts name.
	//
	// **Derived rather than authored, so it is not saved** - `TextureCatalogue`'s
	// rule. Its contents come from whatever registered the materials this run,
	// and a save file carrying last run's texture names would be names that agree
	// with nothing on disk.
	//
	// Every texture one material names.
	//
	// **A struct rather than five parallel maps**, because they are written and
	// read together on every path - recorded from one `.amat`, resolved onto one
	// part, demanded as one set. Five maps keyed the same way would be five
	// places for a material to be half-present.
	//
	// @since v0.11
	// **Every map is initialised where it is declared**, which is what lets a
	// caller name the one it has - `MaterialMaps{.Colour = texture}` is the
	// ordinary case, because a material with a colour and nothing else is the
	// ordinary material. Without these `= {}` the omitted five are still
	// value-initialised and still invalid, and GCC still refuses the designated
	// initialiser under `-Wmissing-field-initializers`, which the `ci` preset
	// makes fatal. `core::Name` already defaults to invalid, so this changes no
	// value - it says so where the compiler can see it.
	struct MaterialMaps {
		// The albedo, and the one a material usually has on its own.
		core::Name Colour = {};

		// Tangent-space normals, as the baker writes them.
		core::Name Normal = {};

		// Per-texel roughness. Absent leaves the material's own scalar.
		core::Name Roughness = {};

		// Baked ambient occlusion, multiplied into the ambient term.
		core::Name Occlusion = {};

		// Height sampled by the default PBR paths for bounded parallax mapping.
		core::Name Height = {};

		// Per-texel metalness. Absent leaves the surface dielectric.
		core::Name Metalness = {};

		// What the surface emits on its own, independent of any light.
		core::Name Emissive = {};

		// Texture carrying one or more packed PBR channels.
		core::Name PackedPbr = {};
		// PackedPbr channel for roughness, or 255 when absent.
		uint8_t RoughnessChannel = 255;
		// PackedPbr channel for ambient occlusion, or 255 when absent.
		uint8_t OcclusionChannel = 255;
		// PackedPbr channel for height, or 255 when absent.
		uint8_t HeightChannel = 255;
		// PackedPbr channel for metalness, or 255 when absent.
		uint8_t MetalnessChannel = 255;
		// Authored specular strength, from 0 to 1.
		float SpecularFactor = 1.0f;
		// Authored transmission amount, from 0 to 1.
		float TransmissionFactor = 0.0f;
		// Dielectric index of refraction used by transmission shading.
		float IndexOfRefraction = 1.5f;
		// Authored surface thickness used by volume transmission.
		float Thickness = 0.0f;
		// What light scattered under the surface does, see `MaterialRef::ScatterMap`.
		//@{
		core::Name Scatter = {};
		float Scattering = 0.0f;
		float Sparkle = 0.0f;
		float SparkleGrains = 512.0f;
		//@}

		// The authored shader and the values it reads, from `assets::MaterialData`.
		core::Name Shader = {};
		core::Name Texture0 = {};
		core::Name Texture1 = {};
		std::array<float, 16> Parameters{};
		uint16_t ParameterMask = 0;

		// Whether this names anything at all.
		//
		// @return `true` when any map is set. A material naming none is a real
		//         state - see `assets::MaterialData` - so this says "the
		//         catalogue knows this material" rather than "it is usable".
		bool IsValid() const {
			return Colour.IsValid() || Normal.IsValid() || Roughness.IsValid() || Occlusion.IsValid() ||
				   Height.IsValid() || Metalness.IsValid() || Emissive.IsValid() || PackedPbr.IsValid() ||
				   Shader.IsValid() || Texture0.IsValid() || Texture1.IsValid() || ParameterMask != 0 ||
				   Scatter.IsValid() || Scattering > 0.0f || Sparkle > 0.0f;
		}

		bool operator==(const MaterialMaps &) const = default;
	};

	// @since v0.10
	struct MaterialCatalogue {
		// The colour map each known material names, keyed by `core::Name::Id`.
		//
		// The id as the key and the `Name` as the value, matching
		// `TextureCatalogue::Flipbooks`: a `Name` is already an integer in this
		// process, so hashing the integer skips the registry lock comparing text
		// would take, and the value has to be a `Name` because it is what gets
		// written onto a component.
		std::unordered_map<uint32_t, MaterialMaps> ColourMaps;

		// Moves when `RecordMaterial` changes what a name resolves to.
		uint64_t Revision = 0;

		// How many parts wore a `Material` when `SyncMaterials` last resolved.
		size_t Worn = 0;

		// What `SyncMaterials` last resolved from. Zero is never.
		uint64_t Stamp = 0;

		// Who wears what, so that a changed material reaches its own parts and no
		// others are looked at. Kept by `SyncMaterials` and never saved.
		struct WearIndex {
			// What one part names: its `MaterialInstance`, and the material it wears,
			// which is that one or its last Material child. Zero is none.
			struct Held {
				uint64_t Bound = 0;
				uint64_t Worn = 0;
			};
			// The parts that name one material. Those that stopped are left in the
			// list until it is half stale.
			struct Wearers {
				std::vector<uint64_t> Parts{};
				size_t Live = 0;
			};
			std::unordered_map<uint64_t, Held> ByPart{};
			std::unordered_map<uint64_t, Wearers> ByMaterial{};
			// How many of the parts wear something.
			size_t Worn = 0;
			// Every `Fur`, and one more than the count of Materials made and destroyed
			// that the list was made at. Zero is never.
			std::vector<ecs::Entity> Furs{};
			uint64_t FurStamp = 0;
			// The last write of each watched component that was read.
			std::array<uint64_t, 5> Writes{};
			// The answers of every part at once hang on these.
			uint64_t Shared = 0;
			bool Ready = false;
		};
		WearIndex Wear{};

		// How many parts were resolved since the world was made, for tests and
		// benchmarks.
		uint64_t PartsResolved = 0;

		// The colour map a material names, or an invalid name.
		//
		// **An invalid name means "nothing to sample", and that covers two
		// states on purpose**: a material this world has not been told about, and
		// a material that names no texture. Neither is something to draw, and a
		// consumer that had to tell them apart would be asking a question with no
		// use - the renderer draws `render::DefaultTexture` either way.
		//
		// @param material The material's asset name.
		// @return The texture's name, or an invalid one.
		MaterialMaps Find(const core::Name &material) const;
	};

	// The world's material catalogue, creating an empty one if it has none.
	//
	// **`RegisterSceneComponents` must have run first**, as it must before any
	// resource here is set - `MeshesOf` carries why in full.
	//
	// @param store The world.
	// @return The catalogue.
	MaterialCatalogue &MaterialsOf(ecs::Store &store);

	// Records which textures a material's maps name.
	//
	// **Last writer wins, and re-registering is legal**, because that is what the
	// content path does: a publisher may replace a material under a name it
	// already used, and a catalogue that refused the second would keep answering
	// with the texture that is no longer wanted.
	//
	// @param store    The world.
	// @param material The material's asset name.
	// @param maps     The textures its maps name. Every one may be invalid,
	//                 which is a material somebody has not textured yet.
	// @return `false` for an invalid material name.
	bool RecordMaterial(ecs::Store &store, const core::Name &material, const MaterialMaps &maps);

	// Which texture a material resolves to in this world.
	//
	// The `const` reader, so a resolve pass can use it: it never creates the
	// resource, and a world that has none answers an invalid name rather than
	// acquiring an empty catalogue from inside a read.
	//
	// @param store    The world.
	// @param material The material's asset name.
	// @return The texture's name, or an invalid one.
	MaterialMaps ColourMapOf(const ecs::Store &store, const core::Name &material);

	// The `Material` `part` wears: the one its `MaterialInstance` names, else its
	// last `Material` child, else the last `Fur` in the nearest Model around it that has
	// one. A name that points at nothing living is no name. The workspace is no such Model.
	//
	// @return The `Material` instance, or `NULL_ENTITY`.
	ecs::Entity MaterialOf(const ecs::Store &store, ecs::Entity part);

	// Every drawable that wears the `Fur` of a Model around it, each once.
	void
	EachFurredByModel(ecs::Store &store, const std::function<void(ecs::Entity part, ecs::Entity fur)> &body);

	// The shader a `Material` draws with: its own, else its asset's.
	//
	// @param material A `Material` instance, or `NULL_ENTITY`.
	// @return The shader's name, or an invalid one for the engine's.
	core::Name MaterialShaderOf(const ecs::Store &store, ecs::Entity material);

	// What a `Material` gives whatever wears it: only the derived fields are set.
	//
	// @return A default row for anything that is not a `Material`.
	SurfaceAppearance MaterialLook(const ecs::Store &store, ecs::Entity material);

	// Writes what every `Material` comes to into the `SurfaceAppearance` of the
	// parts wearing it, then composes their layers. Writes only rows that differ.
	//
	// It looks at every `Material` each time: a host that draws calls
	// `SyncMaterials` once a frame instead, and one that only reads a part's look
	// calls `ResolvedAppearance`, which writes nothing.
	//
	// @param store The world.
	// @return How many parts wear a `Material`.
	size_t ResolveMaterials(ecs::Store &store);

	// The `SurfaceAppearance` of `part` with what its `Material` comes to now,
	// whether or not anything has resolved this world: what a server export, a
	// data capture or a surface read uses. `Shader` is the `Material`'s own, under
	// any layers; `HasMaterialLayers` says whether there are some.
	//
	// @return A default row for an entity that has none.
	SurfaceAppearance ResolvedAppearance(const ecs::Store &store, ecs::Entity part);

	// `ResolveMaterials`, skipped while nothing it reads has moved. The first call
	// starts change tracking on those components. A `SurfaceAppearance` that
	// arrived from a server counts as moved.
	//
	// @param store The world.
	// @return How many parts wear a `Material`.
	size_t SyncMaterials(ecs::Store &store);

	// `MaterialInstance`: the `Material` a drawable wears, over `MaterialBinding`.
	// It refuses anything that is not a `Material`.
	ecs::PropertyDescriptor MaterialInstanceProperty();

	// The `Material` class id, registering the tree if nobody has yet.
	//
	// @return The class id.
	ecs::ClassId MaterialClass();
}
