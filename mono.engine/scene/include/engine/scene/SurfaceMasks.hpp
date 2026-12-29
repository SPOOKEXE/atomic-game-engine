#pragma once

// Painted surface masks: named areas on parts that other systems generate from.
//
// A mask is a name, like a tag, and a tag says which part while a mask says
// where on it. Somebody paints an area as "Vegetation" and a generator asks for
// points on that area with `ScatterMask`.
//
// **The paint belongs to the painted instance**, in that instance's own space,
// so it needs no texture coordinates, follows a moving part and is destroyed
// with it. Weights are 8 bits on a flat grid per facing: a triangle's paint is
// kept under the axis its normal points along most and the depth it lies at, so
// the back of a thin wall is another surface than its front. `MaskTile` says
// how that is laid out.
//
// **Painting is order independent.** Paint leaves a cell with the higher of
// what it had and what the brush gives, and erasing with the lower, so stamp
// spacing, stamp order and a stroke repeated all give the same bytes.
//
// **What moves the paint and what does not.** It stretches with a resized part.
// It stays where it is in the part's space when an `EditableMesh` is reshaped,
// so ground raised by more than two cells has to be painted again. A generated
// terrain chunk keeps nothing: its paint is on `Workspace.Terrain`, by place in
// the world.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The side of one mask cell on an instance that names none, in metres.
	inline constexpr float DEFAULT_MASK_CELL_SIZE = 0.5f;
	inline constexpr float MINIMUM_MASK_CELL_SIZE = 0.05f;
	inline constexpr float MAXIMUM_MASK_CELL_SIZE = 16.0f;

	// The most masks one instance carries, and the most tiles all of them hold.
	// At the default cell size the tiles cover two square kilometres of flat
	// ground, in 9.4 megabytes. An edit past either is refused whole.
	inline constexpr size_t MAXIMUM_SURFACE_MASKS = 32;
	inline constexpr size_t MAXIMUM_MASK_TILES = size_t{1} << 17;

	// The most masks one world names.
	inline constexpr size_t MAXIMUM_NAMED_MASKS = 1024;

	// Cells along one side of a tile.
	inline constexpr int32_t MASK_TILE_CELLS = 8;

	// The smallest spacing `ScatterMask` accepts, in metres, and the most
	// candidate places one call looks at. A request past it is refused.
	inline constexpr float MINIMUM_SCATTER_SPACING = 0.05f;
	inline constexpr size_t MAXIMUM_SCATTER_CANDIDATES = size_t{1} << 23;

	// Eight by eight cells of one facing at one depth. 0 is bare, 255 is full.
	//
	// Where a tile is comes from its key: which of the six axis directions the
	// surface faces, how deep it lies along that axis in steps of two cells, and
	// the tile's place across it.
	struct MaskTile {
		std::array<uint8_t, size_t{MASK_TILE_CELLS} * MASK_TILE_CELLS> Weights{};

		bool operator==(const MaskTile &) const = default;
	};

	// One mask on one instance.
	struct SurfaceMaskLayer {
		core::Name Mask;

		// Moves on every change to this layer, and never comes back to a value it
		// had: it is drawn from `SurfaceMaskTable::NextRevision`.
		uint64_t Revision = 0;

		// The painted tiles, by ascending key. No tile is bare.
		std::vector<uint64_t> Keys;
		std::vector<MaskTile> Tiles;
	};

	// The masks painted on one instance.
	struct SurfaceMasks {
		// The side of one cell at the size the part had when painted, in metres.
		float CellSize = DEFAULT_MASK_CELL_SIZE;

		// The full size of the part the cells are laid over. A part of another
		// size now wears the same paint stretched, until it is painted again and
		// the cells are laid anew.
		core::Vector3 PaintedSize{1.0f, 1.0f, 1.0f};

		// By the mask's text.
		std::vector<SurfaceMaskLayer> Layers;

		// The layer of a mask, or null.
		const SurfaceMaskLayer *Find(const core::Name &mask) const;
	};

	// Resource: the masks a world names and their colours.
	struct SurfaceMaskTable {
		// One mask and the colour an editor shows it in.
		struct Row {
			core::Name Mask;
			core::Color3 Colour;
		};

		// By the mask's text.
		std::vector<Row> Rows;

		// The revision the next change gets.
		uint64_t NextRevision = 1;
	};

	// --- names and colours ----------------------------------------------------

	// Gives a mask a row in the world's table, with a colour made from its name.
	// Painting does this by itself.
	//
	// @return False for an invalid name or a full table.
	bool RegisterSurfaceMask(ecs::Store &store, const core::Name &mask);

	// Sets the colour a mask is shown in, registering the mask when it is new.
	bool SetSurfaceMaskColour(ecs::Store &store, const core::Name &mask, const core::Color3 &colour);

	// The colour a mask is shown in: the one set, else the one its name gives.
	core::Color3 SurfaceMaskColour(const ecs::Store &store, const core::Name &mask);

	// Every mask the world names, by text.
	std::vector<core::Name> NamedSurfaceMasks(const ecs::Store &store);

	// Takes a mask out of the world: its row and the paint on every instance.
	//
	// @return How many instances wore it.
	size_t ForgetSurfaceMask(ecs::Store &store, const core::Name &mask);

	// --- painting -------------------------------------------------------------

	// A place on a drawn surface.
	struct SurfaceHit {
		ecs::Entity Surface;
		core::Vector3 Position;
		// The flat normal of the triangle hit, pointing out of the surface.
		core::Vector3 Normal;
		float Distance = 0.0f;
	};

	// The first drawn triangle a ray meets on a part in Workspace.
	//
	// Meshes are met as drawn, so this and the painting agree about where the
	// surface is. Backs of triangles are passed through.
	//
	// @param only One part to look at, or null for every one.
	std::optional<SurfaceHit> RaycastSurface(
		const ecs::Store &store, const core::Ray &ray, float maximumDistance, ecs::Entity only = {}
	);

	// The nearest place on one part's surface.
	std::optional<SurfaceHit>
	ClosestSurface(const ecs::Store &store, ecs::Entity surface, const core::Vector3 &position);

	enum class MaskBrushMode : uint8_t { Paint, Erase };

	// What a stroke does.
	struct MaskBrush {
		core::Name Mask;
		// Metres from the stamp to where the brush stops.
		float Radius = 2.0f;
		// The weight the middle leaves, or takes away when erasing, 0 to 1.
		float Strength = 1.0f;
		// How much of the radius has full strength, 0 to 1. The rest fades out.
		float Hardness = 0.5f;
		MaskBrushMode Mode = MaskBrushMode::Paint;
		// Paints every side in reach. Off, a triangle facing away from the stamp's
		// normal is left alone, which is what keeps paint off a wall's back.
		bool AllSides = false;
	};

	// One press of the brush, in world space.
	struct MaskStamp {
		core::Vector3 Position;
		// The way the painted surface faces. Zero takes the normal of the nearest
		// place on each surface.
		core::Vector3 Normal;
	};

	// What an edit did.
	struct MaskEdit {
		// Instances whose paint changed.
		size_t Surfaces = 0;
		// Instances that would have held more than their limit and were left as
		// they were.
		size_t Refused = 0;
	};

	// The paint instances had before an edit, for whoever undoes it. One history
	// handed to many edits keeps what was there before the first.
	struct MaskHistory {
		// One instance and the masks it wore before the first edit.
		struct Row {
			ecs::Entity Holder;
			// Nothing for an instance that wore no masks.
			std::optional<SurfaceMasks> Before;
		};
		std::vector<Row> Rows;

		// Remembers an instance's paint, unless it already does.
		void Keep(const ecs::Store &store, ecs::Entity holder);
	};

	// Presses a brush at every stamp, as one edit.
	//
	// @param surfaces The parts painted, or empty for every part in Workspace
	//                 the brush reaches. A terrain chunk stands for the terrain.
	// @param history  Told of every instance about to be painted, when given.
	MaskEdit PaintSurfaces(
		ecs::Store &store,
		const MaskBrush &brush,
		std::span<const MaskStamp> stamps,
		std::span<const ecs::Entity> surfaces = {},
		MaskHistory *history = nullptr
	);

	// Gives every cell of a part one weight.
	//
	// @param normal Limits the fill to triangles facing within 60 degrees of
	//               this. Zero fills every side.
	MaskEdit FillSurface(
		ecs::Store &store,
		ecs::Entity surface,
		const core::Name &mask,
		float weight = 1.0f,
		const core::Vector3 &normal = {}
	);

	// Takes one mask off an instance, or every mask when `mask` is invalid.
	//
	// @return False when there was nothing to take.
	bool ClearSurface(ecs::Store &store, ecs::Entity surface, const core::Name &mask = {});

	// Changes the side of an instance's cells, and lays its paint anew.
	//
	// @return False for an instance that cannot be painted, a size outside the
	//         limits, or paint that would not fit.
	bool SetMaskCellSize(ecs::Store &store, ecs::Entity surface, float cellSize);

	// The text that turns `before` into `after` when it is written to an
	// instance's `SurfaceMasks` property. Null is an unpainted instance.
	//
	// It names only the tiles that differ, so a stroke over a large terrain is a
	// small undo record, and strokes two people make at once on different tiles
	// both stand. Paint laid on another grid is given whole.
	std::string SurfaceMaskPatch(const SurfaceMasks *before, const SurfaceMasks *after);

	// Whether an instance can be painted: a `BasePart`, or `Workspace.Terrain`.
	bool CanWearMasks(const ecs::Store &store, ecs::Entity instance);

	// The instance a surface's paint is kept on: the terrain for a generated
	// chunk, else the surface itself.
	ecs::Entity MaskHolderOf(const ecs::Store &store, ecs::Entity surface);

	// --- asking ---------------------------------------------------------------

	// The weight of a mask at a place on a surface, 0 to 1.
	//
	// @param position A point on the surface, in world space.
	// @param normal   The way the surface faces there. Zero asks at the nearest
	//                 place on the surface.
	float SampleSurfaceMask(
		const ecs::Store &store,
		ecs::Entity surface,
		const core::Name &mask,
		const core::Vector3 &position,
		const core::Vector3 &normal = {}
	);

	// The same at many places of one surface, in order. A mesh is measured and placed
	// once for all of them, which is most of what a single question costs.
	std::vector<float> SampleSurfaceMask(
		const ecs::Store &store,
		ecs::Entity surface,
		const core::Name &mask,
		std::span<const core::Vector3> positions,
		const core::Vector3 &normal = {}
	);

	// The instances in Workspace that wear a mask, by entity id.
	std::vector<ecs::Entity> PaintedSurfaces(const ecs::Store &store, const core::Name &mask);

	// How much of an instance a mask covers.
	struct MaskMeasure {
		// Square metres, a half-painted one counting half.
		float Area = 0.0f;
		// The world box around the paint, when there is any.
		std::optional<core::AABB> Bounds;
	};
	MaskMeasure MeasureSurfaceMask(const ecs::Store &store, ecs::Entity surface, const core::Name &mask);

	// The world box in which a tile has a say, for a reader that keeps a copy of an
	// instance's masks and wants to know where they changed. A sample outside the
	// box does not read the tile.
	//
	// A key means a place only on the grid it was painted on, so the masks are
	// handed in: the kept copy for a tile that is gone, the present row for one
	// that is new. When `CellSize` or `PaintedSize` differ between the two, every
	// tile of both has changed.
	//
	// @param surface The instance as it stands now, or a terrain chunk for its
	//                terrain.
	// @param masks   Whose grid `key` is on. The tile need not be in it.
	// @return Nothing for an instance that cannot be painted, a grid no masks
	//         have or a number that is no tile's key.
	std::optional<core::AABB>
	MaskTileBounds(const ecs::Store &store, ecs::Entity surface, const SurfaceMasks &masks, uint64_t key);

	// The box round all of these tiles. It measures the surface once, and with a mesh of many
	// vertices that is nearly all of what one tile's box costs.
	std::optional<core::AABB> MaskTileBounds(
		const ecs::Store &store,
		ecs::Entity surface,
		const SurfaceMasks &masks,
		std::span<const uint64_t> keys
	);

	// One painted cell, for drawing it.
	struct MaskCell {
		// Its corners on the surface's plane, in world space, seen from outside
		// counter-clockwise.
		std::array<core::Vector3, 4> Corners;
		// Where the surface is asked for the weight, which decides whose box it is in.
		core::Vector3 Middle;
		core::Vector3 Normal;
		float Weight = 0.0f;
	};

	// The painted cells of an instance whose middle is within `bounds`, for an
	// overlay. A cell is given once for each triangle its middle lies on.
	//
	// @param maximum Stops after this many.
	void CollectMaskCells(
		const ecs::Store &store,
		ecs::Entity surface,
		const core::Name &mask,
		const core::AABB &bounds,
		size_t maximum,
		std::vector<MaskCell> &out
	);

	// The painted cells of whole parts, for an overlay that is asked again and again.
	//
	// A part's cells are made once and kept while its paint, place and shape stay the
	// same, wherever the camera goes. A part with more cells than are worth keeping is
	// asked again for each box.
	class MaskCellCache {
	  public:
		MaskCellCache();
		~MaskCellCache();
		MaskCellCache(MaskCellCache &&) noexcept;
		MaskCellCache &operator=(MaskCellCache &&) noexcept;

		// Looks at every part wearing one of `masks` and forgets the cells of those that
		// changed. It makes no cells.
		//
		// @return Whether a part changed, came or went since the last call.
		bool Refresh(const ecs::Store &store, std::span<const core::Name> masks);

		// Cells of one mask on one part.
		struct Run {
			core::Name Mask;
			std::span<const MaskCell> Cells;
		};

		// What `CollectMaskCells` gives for every part found by the last `Refresh`, which
		// has to be of the same store as it is now.
		//
		// @param out Cleared, then filled by mask, instance and part. Valid until the next
		//            call on this cache.
		// @return How many cells there are, `maximum` when there may be more.
		size_t
		Collect(const ecs::Store &store, const core::AABB &bounds, size_t maximum, std::vector<Run> &out);

	  private:
		struct State;
		std::unique_ptr<State> Held;
	};

	// --- changes --------------------------------------------------------------

	// A mask changed on an instance.
	struct MaskChange {
		core::Name Mask;
		// The instance, or null when it was destroyed or taken out of Workspace.
		ecs::Entity Surface;
	};

	// One reader's place in the changes. It keeps the revisions it saw rather
	// than reading a log, because a replica adopts painted rows and writes none.
	struct MaskCursor {
		// The last revision this reader saw of one mask on one instance.
		struct Seen {
			uint64_t Surface = 0;
			core::Name Mask;
			uint64_t Revision = 0;
		};
		std::vector<Seen> Rows;
		uint64_t Version = 0;
		uint64_t Membership = 0;
		uint64_t TreeVersion = 0;
		uint64_t TreeMembership = 0;
		bool Read = false;
	};

	// The masks that changed since `cursor`, which moves past them. A new cursor
	// reports everything already painted; `FirstMaskChange` starts after it.
	std::vector<MaskChange> TakeMaskChanges(ecs::Store &store, MaskCursor &cursor);
	MaskCursor FirstMaskChange(ecs::Store &store);

	// --- scattering -----------------------------------------------------------

	// One generated place on a painted surface.
	struct SurfacePoint {
		core::Vector3 Position;
		core::Vector3 Normal;
		// The mask's weight here, above 0 and at most 1.
		float Weight = 0.0f;
		// Which place this is. The same place has the same key in every call, in
		// every process and whatever else is painted, so a reader can tell what
		// stayed. Made from the seed and whole grid cells.
		uint64_t Key = 0;
		// The part the point is on. For terrain it is the chunk.
		ecs::Entity Surface;
	};

	// Which places to generate.
	struct ScatterRequest {
		// The least distance between two points whose surfaces turn less than 60
		// degrees from each other, in metres. A full mask gets
		// about 0.53 points in a square of this side, measured on flat ground.
		float Spacing = 1.0f;

		uint64_t Seed = 0;

		// Only points in this box, its low sides included and its high sides not:
		// boxes laid side by side give together exactly what one around them
		// gives. World space, or the space of `Frame` when that is set.
		core::AABB Bounds{
			core::Vector3{-1e9f, -1e9f, -1e9f},
			core::Vector3{1e9f, 1e9f, 1e9f},
		};

		// How steep the surface may be, in degrees from level: 0 is a floor, 90 a
		// wall and 180 a ceiling.
		//@{
		float MinimumSlopeDegrees = 0.0f;
		float MaximumSlopeDegrees = 180.0f;
		//@}

		// Keeps at most this many points, the ones with the lowest keys, which
		// are spread over the whole area.
		size_t MaximumPoints = std::numeric_limits<size_t>::max();

		// The space the grid stands still in. Unset is the world, whatever its
		// origin does. Set it to a moving part's frame, such as a ship's deck, to
		// get the same places on it wherever it is.
		std::optional<core::CFrame> Frame;

		// One instance to generate on, or null for every one with the mask.
		ecs::Entity Surface;
	};

	// Generates evenly spread places on everything painted with a mask.
	//
	// The places depend on the seed, the spacing and the shape of the painted
	// parts, never on the order anything was made in or on the box asked for.
	// Weight only decides which of them are kept, each with that chance, so
	// painting more adds points and moves none on the same part. Two painted
	// parts that touch share one grid: no gap, no double.
	//
	// @param out Cleared, then filled in ascending key order.
	// @return How many points were written. None for a spacing below
	//         `MINIMUM_SCATTER_SPACING` or a request that would look at more than
	//         `MAXIMUM_SCATTER_CANDIDATES` places; ask by smaller boxes. Nor over a
	//         large area of more than about six parts lying almost on each other.
	size_t ScatterMask(
		const ecs::Store &store,
		const core::Name &mask,
		const ScatterRequest &request,
		std::vector<SurfacePoint> &out
	);

	// The surfaces in Workspace painted with one mask as they were at one moment, to scatter over on
	// a thread that does not own the world. Nothing in it changes or points into a
	// store.
	class ScatterGround;

	// Takes such a copy. Shapes and paint that did not change since `before` are shared
	// with it, so asking again costs a look at every painted surface.
	//
	// @param before What the last call gave for the same mask, or null.
	// @return `before` itself when nothing changed. Never null.
	std::shared_ptr<const ScatterGround> HoldScatterGround(
		const ecs::Store &store,
		const core::Name &mask,
		const std::shared_ptr<const ScatterGround> &before = nullptr
	);

	// What the other `ScatterMask` gives in the world the ground was taken from.
	//
	// @threadsafe
	size_t
	ScatterMask(const ScatterGround &ground, const ScatterRequest &request, std::vector<SurfacePoint> &out);

	// Whether any paint of the held mask may lie in a box of the world. Without any,
	// `ScatterMask` gives nothing there.
	//
	// @threadsafe
	bool ScatterReaches(const ScatterGround &ground, const core::AABB &box);

	// Whether `ScatterMask` would refuse a request, for a caller that has to say
	// so.
	bool ScatterTooLarge(const ecs::Store &store, const core::Name &mask, const ScatterRequest &request);

	// Registers the components under explicit names. Idempotent.
	void RegisterSurfaceMaskComponents();

	// Gives parts, the terrain and Workspace the properties that save and show
	// masks. Called once, as the class tree is built.
	void RegisterSurfaceMaskProperties(ecs::ClassId part, ecs::ClassId terrain, ecs::ClassId workspace);
}
