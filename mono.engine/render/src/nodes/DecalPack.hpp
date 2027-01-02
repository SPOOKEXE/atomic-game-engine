#pragma once

// What the `decals` node works out before it draws: which decals a view sees, how
// they group into draws, which instances each may paint, and the rows the shaders
// read. No device work, so every rule here is tested without one.
//
// **A receiver rule is a small number a pixel carries.** Rows of the draw list are
// sorted into at most 127 classes the visible decals tell apart, `InstanceMask`
// draws each class's number, and a decal carries one bit per class. Plain scenery
// is class zero and is never drawn, so a view whose decals only skip characters
// draws the characters near them and nothing else.

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {

	// One decal as `decal.glsl` declares it.
	struct DecalRow {
		// xyz: the box's local axes in the world. w: its half extent on each.
		std::array<glm::vec4, 3> Axes{};
		// xyz: its centre in the world. w: opacity.
		glm::vec4 Centre{};
		// w: `ColourWeight`.
		glm::vec4 Colour{};
		// w: `SurfaceWeight`.
		glm::vec4 Emission{};
		// Roughness, metalness, the normal's weight and `Flatness`.
		glm::vec4 Surface{};
		// Depth fade, edge fade, and the cosines where the angle fade starts and ends.
		glm::vec4 Fades{};
		// x: flipbook cell scale. yz: its offset. w: 1 for an ellipse.
		glm::vec4 Cell{};
		// One bit per receiver class it paints.
		glm::uvec4 Classes{};
		// x: which maps are bound, by `DecalMap`. As their bits, y: `VisibleDecal::Slack`,
		// z: `TileSize`, w: `HeightMix`.
		glm::uvec4 Maps{};
	};
	static_assert(sizeof(DecalRow) == 176);

	// The bits of `DecalRow::Maps`, in the order the maps are bound.
	enum DecalMap : uint32_t {
		DecalColourMap = 1,
		DecalNormalMap = 2,
		DecalRoughnessMap = 4,
		DecalMetalnessMap = 8,
		DecalEmissiveMap = 16,
	};

	// The names of a decal's maps in `DecalMap` order.
	std::array<core::Name, 5> DecalMaps(const effects::DecalInstance &decal);

	// The smooth ground a view draws, which is no row of its draw list.
	struct DecalGround {
		// The `Terrain`'s handle, or zero without ground.
		uint64_t Source = 0;
		uint64_t Tags = 0;
		// Whom it is drawn for. The furthest of the three axes is what counts.
		core::Vector3 Eye{};
		// Where it starts to leave its full detail and where that is gone, in metres.
		//@{
		float Whole = 0.0f;
		float Coarse = 0.0f;
		//@}
		// Metres between two samples at full detail.
		float VoxelSize = 1.0f;

		// How far the ground drawn at a place may be from where it is, in metres.
		float OffBy(const core::Vector3 &place) const;
	};

	// The camera a view's decals are picked for.
	struct DecalView {
		glm::mat4 ViewProjection{1.0f};
		core::Vector3 Eye;
		uint32_t Width = 0;
		uint32_t Height = 0;
		// What `FadeDistance` is measured from.
		scene::Viewer Viewer;
		DecalGround Ground{};
	};

	struct VisibleDecal {
		// Into `DecalFrame::Instances`.
		uint32_t Index = 0;
		// With the fade by distance.
		float Opacity = 0.0f;
		// Its box's local axes in the world, and the world box around it.
		std::array<core::Vector3, 3> Axes;
		core::AABB Bounds;
		// Metres the box is deeper at each end for ground alone: see `DecalGround::OffBy`.
		float Slack = 0.0f;
	};

	// The pixels a view's decals may touch, empty when it sees none.
	struct DecalArea {
		uint32_t X = 0;
		uint32_t Y = 0;
		uint32_t Width = 0;
		uint32_t Height = 0;
	};

	// The most decals one view draws, the nearest of those it sees. It bounds the parts
	// that own one as well: see `DecalReceiverPlan`.
	inline constexpr size_t MAXIMUM_VISIBLE_DECALS = 4096;

	// What a view that sees too many decals drew last. It draws one of those until
	// another is nearer by a margin, so two as far away as each other do not take turns
	// while the camera moves.
	struct DecalChoice {
		// `DecalInstance::Id`, ascending. Empty while the view draws all it sees.
		std::vector<uint64_t> Drawn;
	};

	// Picks the decals a view sees, in drawing order. Leaves out one that is outside
	// the view, past its fade distance, or smaller than about a pixel, and the furthest
	// ones past `MAXIMUM_VISIBLE_DECALS`.
	//
	// @param choice What this view drew last, brought up to date. Null for one that is
	//               not known again next frame.
	// @return The pixels they lie in.
	DecalArea SelectDecals(
		const effects::DecalFrame &frame,
		const DecalView &view,
		std::vector<VisibleDecal> &visible,
		DecalChoice *choice = nullptr
	);

	// The straight line through each pixel: a surface point relative to the eye is
	// `Origin(pixel) + depth * Direction(pixel)`, where each is
	// `[0] + x * [1] + y * [2]` and `depth` is the linear depth image's value.
	//
	// Worked out in double precision, so a point keeps its place far from the
	// world's origin. Holds for any projection whose depth does not depend on the
	// pixel, orthographic and off-centre ones included.
	struct PixelRays {
		std::array<glm::vec4, 3> Origin{};
		std::array<glm::vec4, 3> Direction{};
	};
	// @param cameraDepth `PbrUniforms::CameraDepth`.
	PixelRays RaysOf(const DecalView &view, const glm::vec4 &cameraDepth);

	// Which rows of a draw list each visible decal may paint, and the ground.
	class DecalReceiverPlan {
	  public:
		// The most classes besides plain scenery.
		static constexpr uint32_t MAXIMUM = 127;

		// @param decals     The frame's decals.
		// @param visible    The ones drawn.
		// @param rows       The view's instances.
		// @param order      Which of them are drawn, and in which slot order.
		// @param viewWorld  The world of a row that names none.
		// @param decalWorld `DecalFrame::World`.
		// @param ground     The ground of the decals' world.
		void Build(
			std::span<const effects::DecalInstance> decals,
			std::span<const VisibleDecal> visible,
			std::span<const scene::DrawInstance> rows,
			std::span<const uint32_t> order,
			core::Name viewWorld,
			core::Name decalWorld,
			const DecalGround &ground = {}
		);

		// The class of each entry of `order`; empty when everything is plain scenery.
		std::span<const uint8_t> Marks() const {
			return Classes.size() > 1 ? std::span<const uint8_t>(MarkOf) : std::span<const uint8_t>{};
		}

		// What the ground is marked with: its class, and `GROUND_BIT` when a decal is
		// deeper there. Zero needs no mark.
		uint32_t GroundMark() const {
			return MarkOfGround;
		}
		static constexpr uint32_t GROUND_BIT = 128;

		// Round every decal the plan is of.
		const core::AABB &Reach() const {
			return Painted;
		}

		// The highest class in use.
		uint32_t Count() const {
			return static_cast<uint32_t>(Classes.size()) - 1;
		}

		// The classes one decal paints, a bit each.
		glm::uvec4 ClassesOf(const effects::DecalInstance &decal) const;

		// Rows that needed a class when all were taken. Nothing is painted on them.
		uint32_t Refused() const {
			return RefusedRows;
		}

	  private:
		// The parts one mark stands for. Parts that own a `ParentOnly` decal share a
		// class when no decal of one reaches the other, so hundreds of marked parts
		// need a handful of classes.
		struct Class {
			uint64_t Tags = 0;
			bool Character = false;
			bool Owners = false;
		};
		struct Owner {
			// Where its decals are, and where it is.
			core::AABB Painted;
			core::AABB Bounds;
			uint64_t Tags = 0;
			bool Character = false;
			bool Seen = false;
			uint32_t Class = 0;
		};

		// A bit per class.
		using ClassBits = std::array<uint64_t, 2>;
		static_assert(MAXIMUM < 128);
		// A node of the tree over the owners, holding what is said of those of them
		// that have a class.
		struct Branch {
			// Around every one's decals and place, and what all of them share.
			//@{
			core::AABB Painted, Bounds;
			core::AABB AllPainted, AllBounds;
			//@}
			ClassBits Held{};
		};

		uint32_t ClassFor(uint64_t tags, bool character);
		void PlaceOwners();
		// Gives each seen owner a leaf, near ones near each other.
		void SeatOwners();
		// Those of `wanted` that an owner within reach of this one already has.
		ClassBits TakenAround(const Owner &owner, const ClassBits &wanted) const;
		void Hold(uint32_t owner);

		std::vector<Class> Classes{1};
		std::vector<uint8_t> MarkOf;
		std::vector<Owner> Owners;
		// The seen owners by where they start on X, the order they get classes in.
		std::vector<uint32_t> Sweep;
		// A heap: the children of `n` are `2n` and `2n + 1`, and the leaves come last.
		std::vector<Branch> Tree;
		std::vector<uint32_t> LeafOf, Seats;
		std::vector<core::Vector3> Middles;
		std::unordered_map<uint64_t, uint32_t> OwnerOf;
		// Per entry of `order`, its owner plus one.
		std::vector<uint32_t> OwnerAt;
		uint32_t MarkOfGround = 0;
		core::AABB Painted;
		uint32_t RefusedRows = 0;
	};

	// The part of a row that is the same for every decal `SameDecalLook` calls equal,
	// but `Cell`'s place in a sheet, `Classes` and `Maps`.
	DecalRow PackDecalLook(const effects::DecalInstance &decal);
	// The rest of it: where this one is and how solid.
	void PlaceDecal(DecalRow &row, const effects::DecalInstance &decal, const VisibleDecal &visible);
}
