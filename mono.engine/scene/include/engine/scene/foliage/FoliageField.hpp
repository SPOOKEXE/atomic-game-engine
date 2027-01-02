#pragma once

// Plants by the thousand, held as copied batches on one instance.
//
// A `FoliageField` is a placed instance that owns batches. A batch names one
// species and lists where its plants stand: 32 bytes each, no entity per plant.
// A `FoliageSpecies` is an instance too, so its meshes, distances and wind are
// ordinary properties that Studio edits and a file saves. A batch finds its
// species by the instance's name: first among the field's children, then
// anywhere in the world, so many fields can share one set.
//
// Nothing here collides, thinks or animates. A plant that needs a trunk to walk
// into has a part of its own.
//
// ## Where the plants come from
//
// With no `Generator` the batches are authored: saved with the field and sent to
// clients whole. With one, they are rebuilt from the settings on each machine
// that shows them, kept in `FoliageBuilt`, and neither saved nor sent. So a
// generator has to be a pure function of its request and of what replicates.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Mesh levels of one species, the finest first. Impostors come after them.
	inline constexpr size_t FOLIAGE_LODS = 4;

	// The most plants in one batch. A batch is one upload and one culling box, so
	// it should also stay small on the ground: `BatchFoliage` cuts by tile.
	inline constexpr size_t MAX_FOLIAGE_BATCH_INSTANCES = 16384;

	// The most batches and plants one field holds. A larger forest is several
	// fields, which is also what lets it stream.
	inline constexpr size_t MAX_FOLIAGE_BATCHES = 2048;
	inline constexpr size_t MAX_FOLIAGE_INSTANCES = 1u << 20;

	// The side of the ground tile `BatchFoliage` cuts batches by, in metres.
	inline constexpr float FOLIAGE_TILE_METRES = 64.0f;

	// Bytes of one packed plant, on disk, on the wire, in scripts and on the GPU.
	inline constexpr size_t FOLIAGE_INSTANCE_BYTES = 32;

	// One plant. Its origin is where it meets the ground and +Y is its up.
	//
	// @since v0.28
	struct FoliageInstance {
		// Metres, in the field's frame.
		core::Vector3 Position;
		// Uniform scale on the species' mesh.
		float Scale = 1.0f;
		// A unit quaternion as signed normalised 16 bit x, y, z, w.
		std::array<int16_t, 4> Rotation{0, 0, 0, 32767};
		// RGBA8 in linear light, 0 to 1, red in the lowest byte. Multiplies the
		// leaves' colour, or every colour of a mesh that does not say what is leaf.
		// Alpha is unused and 255.
		uint32_t Tint = 0xFFFFFFFFu;
		// How far wind moves this plant, 0 to 65535 for none to all of the species'
		// `WindStrength`.
		uint16_t WindWeight = 65535;
		// Where in the sway it starts, 0 to 65535 for a whole turn.
		uint16_t WindPhase = 0;

		bool operator==(const FoliageInstance &) const = default;
	};
	static_assert(sizeof(FoliageInstance) == FOLIAGE_INSTANCE_BYTES);

	// Packs a plant from ordinary values. `windWeight` is 0 to 1 and `windPhase`
	// is in turns.
	FoliageInstance MakeFoliageInstance(
		const core::CFrame &frame,
		float scale = 1.0f,
		const core::Color3 &tint = {1.0f, 1.0f, 1.0f},
		float windWeight = 1.0f,
		float windPhase = 0.0f
	);

	// The frame a packed plant stands in, in its field's frame.
	core::CFrame FoliageInstanceFrame(const FoliageInstance &instance);

	// Plants of one species that are uploaded and culled together. Make one with
	// `MakeFoliageBatch` or `BatchFoliage`; the derived fields must match the list.
	//
	// The list is immutable and shared, so copying a field or a frame's view of it
	// copies a handle and never the plants. It is written out whole in a file or a
	// message.
	//
	// @since v0.28
	struct FoliageBatch {
		// The `FoliageSpecies` instance's name.
		core::Name Species;
		std::shared_ptr<const std::vector<FoliageInstance>> Instances;

		// The box round the plants' origins in the field's frame, and the range of
		// their scales. A reader adds the species' own size.
		core::Vector3 Minimum;
		core::Vector3 Maximum;
		float SmallestScale = 0.0f;
		float LargestScale = 0.0f;

		// Moves when the species or any plant does. Never zero for a real batch.
		uint64_t Key = 0;

		// How many plants it holds.
		size_t Count() const {
			return Instances ? Instances->size() : 0;
		}
	};

	// Settings of a `FoliageField` and the batches an author or a tool put in it.
	//
	// @since v0.28
	struct FoliageField {
		// Whether its plants are drawn.
		bool Enabled = true;
		// Which registered function builds the batches; invalid for authored ones.
		// See `RegisterFoliageGenerator`.
		core::Name Generator;
		// What a generator starts its random streams from.
		uint64_t Seed = 0;
		// The box a generator fills, centred on the field, in metres.
		core::Vector3 Size{64.0f, 64.0f, 64.0f};
		// Multiplies how many plants a generator places.
		float Density = 1.0f;
		// The authored plants. Read them through `FoliageBatchesOf`, which knows
		// whether a generator's stand in for them.
		std::vector<FoliageBatch> Batches;
	};

	// What this machine's generator built for a `FoliageField`. Never saved and
	// never sent: a restored or replicated field builds its own.
	//
	// @since v0.28
	struct FoliageBuilt {
		// `FoliageRecipe` of the settings the batches came from; zero is stale.
		uint64_t Recipe = 0;
		std::vector<FoliageBatch> Batches;
	};

	// How a species without distances of its own gets them, for a picture of 1440 lines or
	// more through a lens of 70 degrees.
	//
	// @since v0.29
	//@{
	// Where levels one to three start, in sizes of the plant.
	inline constexpr std::array<float, FOLIAGE_LODS - 1> FOLIAGE_LEVEL_SIZES{9.0f, 24.0f, 60.0f};
	// What `ImpostorDistance` is asked with: pixels one metre covers at a distance of one,
	// and the pixels a triangle is meant to cover.
	inline constexpr float FOLIAGE_FOCAL = 1028.0f;
	inline constexpr float FOLIAGE_QUAD_AREA = 4.0f;
	// How much nearer coarser levels start in a picture of fewer lines. More lines keep the
	// distances, so 4K draws no more triangles. Half the distance is the least: a small
	// picture is cheap, and with less a bush right before the camera takes its coarsest mesh.
	//
	// @param shown Lines of the finished picture.
	// @param scale The share of them that is drawn. The finished picture is built up from
	//        several frames and shows more than one, so the lines that count lie between
	//        the two.
	float FoliageDetail(uint32_t shown, float scale);
	//@}

	// How one kind of plant looks, moves and is placed.
	//
	// Meshes hold their own textures. A texture with alpha is cut out at
	// `AlphaCutoff`, which is how leaf cards work.
	//
	// A mesh can be painted and moved by its vertices instead, through the float4
	// `Attributes` of `EditableMesh` and `assets::Mesh`:
	//
	//   0  linear colour, which may pass one to outshine a tint, and in w how open
	//      the vertex is to the sky, 0 to 1
	//   1  x metres it leans and y metres it shakes, for a plant of scale one in a
	//      wind of 10 m/s; z where its shake starts, in turns; w its tissue: below
	//      0.95 bark, 1 leaf, 2 petal
	//
	// With channel one, `WindStrength` and `WindFlutter` are not read, only leaves
	// take a plant's tint, and only they let light through.
	//
	// @since v0.28
	struct FoliageSpecies {
		// Mesh names, finest first: a published mesh or an `EditableMesh`'s content
		// name. The first invalid name ends the ladder.
		std::array<core::Name, FOLIAGE_LODS> Meshes{};
		// Metres at which levels one to three take over for a plant of scale one, seen
		// through a lens of 70 degrees in a picture of 1440 lines or more. Fewer lines
		// bring them nearer: at 1080 to three quarters, at 720 and below to half. Zero
		// derives the distance from the plant's size on screen.
		std::array<float, FOLIAGE_LODS - 1> LodDistances{};
		// Metres at which the impostor takes over. Zero derives it, below zero never.
		float ImpostorDistance = 0.0f;
		// Metres past which nothing is drawn. Zero never hides.
		float CullDistance = 0.0f;
		// Metres the top of a plant of scale one leans in a wind of 10 m/s.
		float WindStrength = 0.35f;
		// Metres its leaves shake in the same wind.
		float WindFlutter = 0.03f;
		// How far a character who walks through pushes it over, 0 to 1. Zero stands
		// like a tree.
		float BendStrength = 0.0f;
		// Seconds a way through it can be seen, for a species with a `BendStrength`. Zero
		// stands up again at once.
		//
		// @since v0.28
		float TrailSeconds = 0.0f;
		// Texture alpha below this is a hole.
		float AlphaCutoff = 0.4f;
		// How much light passes through a leaf from behind, 0 to 1.
		float Translucency = 0.5f;
		float Roughness = 0.75f;
		// How much light its leaves stop, 0 to 1, for each other and for what is under
		// them: 1 as much as they do, 0 none. Leaves packed in clumps may want about 0.5.
		//
		// @since v0.28
		float CrownShade = 0.0f;
		// Whether it casts sun shadows.
		bool CastShadow = true;

		// What a scatter brush reads. Drawing does not.
		//@{
		// Metres between neighbours at least.
		float Spacing = 4.0f;
		float MinimumScale = 0.8f;
		float MaximumScale = 1.25f;
		// Degrees from level ground past which it does not grow.
		float MaximumSlope = 35.0f;
		// 0 stands upright and 1 leans with the ground.
		float AlignToGround = 0.0f;
		// Metres pushed into the ground, so a slope shows no gap.
		float Sink = 0.05f;
		// How far tint strays from white, 0 to 1.
		float ColourVariation = 0.15f;
		//@}
	};

	// Builds one batch, or an empty one when `instances` is empty, too long, or
	// holds a number that is not finite or a scale that is not positive.
	FoliageBatch MakeFoliageBatch(core::Name species, std::vector<FoliageInstance> instances);

	// Cuts any number of plants into batches by ground tile and by the batch limit.
	// Plants with bad numbers are dropped.
	std::vector<FoliageBatch> BatchFoliage(core::Name species, std::vector<FoliageInstance> instances);

	// The batches a field shows: its generator's, or its own.
	std::span<const FoliageBatch> FoliageBatchesOf(const ecs::Store &store, ecs::Entity field);

	// How many plants that is.
	size_t FoliageCount(const ecs::Store &store, ecs::Entity field);

	// Every species of a world by name, for a caller with many names to look up.
	// Good until the world changes.
	//
	// @since v0.28
	class FoliageSpeciesTable {
	  public:
		explicit FoliageSpeciesTable(ecs::Store &store);

		// The species a batch of `field` means by `name`, or null: a child of the
		// field before any other, and the oldest of equals.
		const FoliageSpecies *Find(ecs::Entity field, const core::Name &name) const;

	  private:
		struct Entry {
			ecs::Entity Instance = ecs::NULL_ENTITY;
			ecs::Entity Parent = ecs::NULL_ENTITY;
			const FoliageSpecies *Species = nullptr;
		};
		// By name, oldest first.
		std::unordered_map<uint64_t, std::vector<Entry>> Entries;
	};

	// One lookup in a `FoliageSpeciesTable` made for it.
	const FoliageSpecies *FindFoliageSpecies(ecs::Store &store, ecs::Entity field, const core::Name &name);

	// Replaces every authored batch. False, changing nothing, when the instance is
	// not a field, is a replica's, or the batches pass a limit.
	bool SetFoliageBatches(ecs::Store &store, ecs::Entity field, std::vector<FoliageBatch> batches);

	// Adds plants of one species, filling the batches of the tiles they fall in.
	bool AddFoliage(
		ecs::Store &store,
		ecs::Entity field,
		const core::Name &species,
		std::vector<FoliageInstance> instances
	);

	// Removes authored plants whose origin is within `radius` metres of a world
	// point, of one species or, with an invalid name, of all.
	//
	// @return How many went.
	size_t EraseFoliage(
		ecs::Store &store,
		ecs::Entity field,
		const core::Vector3 &centre,
		float radius,
		const core::Name &species = {}
	);

	// The packed bytes of plants, little endian, as scripts pass them.
	std::vector<std::byte> PackFoliageInstances(std::span<const FoliageInstance> instances);

	// Reads those back. False for a length that is not whole plants, more than
	// `MAX_FOLIAGE_INSTANCES`, or a bad number.
	bool ReadFoliageInstances(std::span<const std::byte> bytes, std::vector<FoliageInstance> &out);

	// What a generator is asked for. The references live for the call only.
	//
	// @since v0.28
	struct FoliageRequest {
		const ecs::Store &Store;
		ecs::Entity Field;
		const FoliageField &Settings;
		// Where the field stands, from the world's origin as it is now.
		core::CFrame Frame;
		// The same place from the world's zero. Noise reads this one, so a moved
		// origin changes nothing.
		world::WorldPoint Place;
	};

	// Places a field's plants, in the field's frame. Every machine runs it for
	// itself, so equal requests must give equal batches.
	using FoliageGenerator = std::function<std::vector<FoliageBatch>(const FoliageRequest &)>;

	// Registers (or replaces) the generator `FoliageField::Generator` names. A null
	// function removes it.
	//
	// @threadsafe
	void RegisterFoliageGenerator(const core::Name &name, FoliageGenerator generator);

	// A signature of the settings a generator reads and of where the field stands,
	// to a centimetre. Never zero.
	uint64_t
	FoliageRecipe(const FoliageField &field, const core::CFrame &frame, const world::WorldPoint &place);

	// Builds what is stale, oldest entity first, at most `maximumFields` a call. A
	// field whose generator nobody registered here shows nothing. Collecting a
	// world to draw it does this, so a host that draws nothing builds nothing.
	//
	// @return How many fields were built or emptied.
	size_t BuildFoliage(ecs::Store &store, size_t maximumFields = 4);

	// Makes a generated field build again, for a generator that read something
	// besides the settings: a repainted mask, a new ground.
	void InvalidateFoliage(ecs::Store &store, ecs::Entity field);

	// The `FoliageField` and `FoliageSpecies` classes.
	//@{
	ecs::ClassId FoliageFieldClass();
	ecs::ClassId FoliageSpeciesClass();
	//@}

	// Called by `RegisterSceneComponents` and the class tree; nothing else should.
	//@{
	void RegisterFoliageComponents();
	void RegisterFoliageClasses(ecs::ClassId instance, ecs::ClassId pvInstance);
	//@}
}
