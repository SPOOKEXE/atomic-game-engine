#pragma once

// A box that paints whatever surfaces are inside it: bullet holes, scorches,
// footprints, puddles and area markers.
//
// The face-bound `Decal` in `Ribbon.hpp` is a quad laid over one flat face of one
// part. This one has no surface of its own: the renderer finds each surface point
// inside the box and changes the colour, normal, roughness, metalness and emission
// the point already had, before the light reaches it, so it follows any shape.
//
// **The picture lies in the box's local X and Y**, with `LookVector` (local -Z)
// pointing out of the surface it is meant for. A decal facing up lies on the floor.
//
// There are two ways to have one:
//
// - A `ProjectedDecal` in the tree is an `Attachment`, so it has a place, follows
//   the part it is parented to, saves and replicates.
// - `StampDecal` copies an existing one to another place. A stamp is a small row in
//   `DecalPool` and not an instance: a gun fires hundreds and each is only a place
//   and an age. It reads its look from the decal it was stamped from, belongs to one
//   process, and is neither saved nor sent.
//
// **The pool has two hard limits**, `ProjectedDecal::MaxStamps` for one decal and
// `DecalPool::Limit` for the world, and one rule: when a limit is reached the oldest
// stamp under it goes. So that this is not seen, the oldest start their fade-out
// when a limit is seven eighths full.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::ecs {
	class Store;
}

namespace engine::effects {

	// Which surfaces a projected decal paints. Stored as its ordinal: append only.
	//
	// @since v0.28
	enum class DecalReceivers : uint8_t {
		// Everything but characters, so a player walking over a puddle is not
		// painted by it.
		Scenery = 0,
		// Everything, characters included.
		Everything = 1,
		// Characters alone.
		Characters = 2,
		// Only the part the decal or stamp is attached to, or the smooth ground.
		ParentOnly = 3,
	};

	// The outline a decal's picture is cut to. Stored as its ordinal: append only.
	//
	// @since v0.28
	enum class DecalShape : uint8_t {
		Box = 0,
		// The ellipse that fills the box's X and Y.
		Ellipse = 1,
	};

	// The most stamps one world holds, and the default of `DecalPool::Limit`.
	inline constexpr uint32_t MAX_DECAL_STAMPS = 1024;

	// What an author writes. Its place is the `scene::Attachment` beside it.
	//
	// @since v0.28
	struct ProjectedDecal {
		// Width, height and depth of the box, in metres.
		core::Vector3 Size{2.0f, 2.0f, 1.0f};

		// The tint, multiplied into `ColourMap`.
		core::Color3 Colour{1.0f, 1.0f, 1.0f};
		// Glow added to the surface, multiplied into `EmissiveMap`.
		core::Color3 EmissiveTint{1.0f, 1.0f, 1.0f};

		// The images. `ColourMap`'s alpha masks every channel. An absent map is
		// white, and an absent normal map leaves the surface's normal.
		//@{
		core::Name ColourMap;
		core::Name NormalMap;
		core::Name RoughnessMap;
		core::Name MetalnessMap;
		core::Name EmissiveMap;
		//@}

		// How see-through the whole decal is, 0 solid to 1 invisible.
		float Transparency = 0.0f;
		// How far each group of channels is replaced, 0 to 1.
		//@{
		float ColourWeight = 1.0f;
		float NormalWeight = 1.0f;
		float SurfaceWeight = 0.0f;
		//@}
		// How far the surface's normal turns towards the decal's own axis, 0 to 1.
		// What makes a puddle flat on rough ground.
		float Flatness = 0.0f;
		// The values `SurfaceWeight` blends in, multiplied into their maps.
		//@{
		float Roughness = 0.5f;
		float Metalness = 0.0f;
		//@}
		float EmissiveStrength = 0.0f;

		// Share of the half depth over which it fades at both ends of the box.
		float DepthFade = 0.25f;
		// Share of the picture's half size over which its outline fades.
		float EdgeFade = 0.0f;
		// Metres one copy of the maps covers. Above zero they repeat, and each surface
		// takes them from the side of the box it faces, so nothing is stretched. 0 lays
		// one copy over the box.
		float TileSize = 0.0f;
		// How the decal thins out where a fade leaves only part of it. 0 fades all of it
		// alike. 1 takes `ColourMap`'s alpha for a height and leaves out the lowest first,
		// so soil stays in clods and leaves go one by one. Above zero it does not paint
		// the leaves of plants, which stand in it.
		float HeightMix = 0.0f;
		// Angle between the surface and the decal, in degrees, where it starts to
		// fade and where it is gone.
		//@{
		float AngleFadeStart = 60.0f;
		float AngleFadeEnd = 80.0f;
		//@}
		// Distance from the camera, in metres, at which it is gone; it fades over
		// the last fifth. 0 never fades.
		float FadeDistance = 0.0f;

		// Seconds shown before the fade-out starts. 0 stays.
		float Lifetime = 0.0f;
		//@{
		float FadeInTime = 0.0f;
		float FadeOutTime = 0.5f;
		//@}
		// Largest share a stamp's width and height differ from `Size` by.
		float SizeVariation = 0.0f;

		// Only surfaces carrying this tag, and none carrying the other.
		//@{
		core::Name ReceiverTag;
		core::Name IgnoreTag;
		//@}

		// Higher draws over lower. At equal orders one decal's newest stamp is on
		// top, and different decals keep a fixed order chosen by the engine.
		int32_t SortOrder = 0;
		// Most stamps of this decal alive at once.
		int32_t MaxStamps = 64;

		DecalReceivers Receivers = DecalReceivers::Scenery;
		DecalShape Shape = DecalShape::Box;
		// Whether the decal's own box paints. Stamps of a disabled decal still do,
		// so one can be kept only to stamp from.
		bool Enabled = true;
		// Turns each stamp by a random angle about its axis.
		bool RandomSpin = false;
	};

	// How far a decal in the tree has faded in, kept by each machine that draws it.
	struct DecalFade {
		// 0 to 1, or negative before the first step, when `Enabled` decides.
		float Shown = -1.0f;
		// Seconds since it was enabled.
		float Age = 0.0f;
	};

	// One copy of a decal at another place.
	struct DecalStamp {
		// In `Anchor`'s space, or the world's: see `StaysInWorld`.
		core::CFrame Frame;
		// The `ProjectedDecal` whose look it has, and the part it sticks to or the
		// `Terrain`.
		//@{
		ecs::Entity Template = ecs::NULL_ENTITY;
		ecs::Entity Anchor = ecs::NULL_ENTITY;
		//@}
		// Seconds since it was stamped.
		float Age = 0.0f;
		// `Age` when its fade-out started, or negative while it has not.
		float FadeStart = -1.0f;
		float SizeScale = 1.0f;
		// `DecalPool::Made` when it was, so no two are alike.
		uint64_t Serial = 0;
	};

	// Every stamp of one world, oldest first. A resource made by the first stamp.
	//
	// @since v0.28
	struct DecalPool {
		std::vector<DecalStamp> Stamps;
		// Lowering it takes effect at the next stamp.
		uint32_t Limit = MAX_DECAL_STAMPS;
		// Stamps ever made, which seeds the random spin and size.
		uint64_t Made = 0;
		// Stamps a limit removed before their fade-out ended.
		uint64_t Evicted = 0;
	};

	// One decal as the renderer draws it this frame. No padding, so its bytes are
	// what a frame is compared by.
	struct DecalInstance {
		// The same from frame to frame, and no other decal's of its world.
		uint64_t Id = 0;
		core::CFrame Frame;
		core::Vector3 HalfExtent;
		// The authored opacity times the fades over time.
		float Opacity = 1.0f;

		// From here on every stamp of one decal is equal: see `SameDecalLook`.
		core::Color3 Colour;
		// `EmissiveTint` times `EmissiveStrength`.
		core::Color3 Emission;
		core::Name ColourMap;
		core::Name NormalMap;
		core::Name RoughnessMap;
		core::Name MetalnessMap;
		core::Name EmissiveMap;
		float ColourWeight = 1.0f;
		float NormalWeight = 1.0f;
		float SurfaceWeight = 0.0f;
		float Flatness = 0.0f;
		float Roughness = 0.5f;
		float Metalness = 0.0f;
		float DepthFade = 0.25f;
		float EdgeFade = 0.0f;
		// Cosines of the two fade angles, the start's the larger.
		//@{
		float FadeStartCosine = 0.5f;
		float FadeEndCosine = 0.17f;
		//@}
		float FadeDistance = 0.0f;
		float TileSize = 0.0f;
		float HeightMix = 0.0f;
		int32_t SortOrder = 0;
		// `scene::TagBits` a surface must share, and must not. Zero asks nothing.
		//@{
		uint64_t ReceiverTags = 0;
		uint64_t IgnoreTags = 0;
		//@}
		// `scene::DrawInstance::Source` of the one part `ParentOnly` paints, or the
		// `Terrain` for smooth ground.
		uint64_t Owner = 0;
		DecalReceivers Receivers = DecalReceivers::Scenery;
		DecalShape Shape = DecalShape::Box;
		uint8_t Reserved[6] = {};
	};
	static_assert(sizeof(DecalInstance) == 184);

	// Whether two decals differ in nothing but their place, size and opacity.
	inline bool SameDecalLook(const DecalInstance &a, const DecalInstance &b) {
		constexpr size_t LOOK = offsetof(DecalInstance, Colour);
		return std::memcmp(
				   reinterpret_cast<const std::byte *>(&a) + LOOK,
				   reinterpret_cast<const std::byte *>(&b) + LOOK,
				   sizeof(DecalInstance) - LOOK
			   ) == 0;
	}

	// Every decal of one world that paints anything now, in drawing order.
	struct DecalFrame {
		std::vector<DecalInstance> Instances;
		// Of the rows' content: zero without any, and equal only for equal rows of
		// one process.
		uint64_t Revision = 0;
		// The `scene::DrawInstance::SourceWorld` its owners and tags belong to, or
		// invalid for the view's own world. The collector's caller sets it.
		core::Name World;
	};

	// Copies a decal to a place in the world, evicting by the rule above.
	//
	// @param store  The world.
	// @param decal  The `ProjectedDecal` to copy.
	// @param place  Where, in world space, `LookVector` out of the surface.
	// @param anchor The part the stamp sticks to, or null to stay in the world. The
	//               `Terrain` or any piece of smooth ground stands for all of it.
	// @return `false`, changing nothing, when `decal` is not one, allows no stamps,
	//         or `anchor` is given and has no place.
	bool StampDecal(
		ecs::Store &store, ecs::Entity decal, const core::CFrame &place, ecs::Entity anchor = ecs::NULL_ENTITY
	);

	// Whether a stamp with this anchor is placed in the world and not on a part: it has
	// none, or it is on the ground, which does not move.
	bool StaysInWorld(const ecs::Store &store, ecs::Entity anchor);

	// Removes every stamp of one decal at once.
	//
	// @return How many there were.
	size_t ClearDecalStamps(ecs::Store &store, ecs::Entity decal);

	// Ages stamps and fades, and drops stamps that ended or lost their decal or part.
	//
	// @return How many stamps are alive.
	size_t StepDecals(ecs::Store &store, float delta);

	// Fills `frame`. Reads the frame each part is drawn at, so an attached decal does
	// not trail its part.
	//
	// Decals in storage or inside a `ViewportFrame` are left out.
	void CollectDecals(ecs::Store &store, DecalFrame &frame);

	void WriteProjectedDecals(core::ByteWriter &writer, const void *source, size_t count);
	void ReadProjectedDecals(core::ByteReader &reader, void *destination, size_t count);
}
