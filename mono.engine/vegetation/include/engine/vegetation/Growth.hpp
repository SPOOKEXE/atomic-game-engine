#pragma once

// Grows one plant of a species as geometry, at four levels of detail.
//
// Trees are parametric: a stem that crooks and seeks the light, first-order
// branches that fill the crown outline in a golden angle spiral or in whorls,
// and twigs that carry the leaves. Radii follow the pipe model, so a branch is
// as thick as what it feeds needs and no thinner child leaves a thicker parent.
// The other forms (fronds, blades, petal rings, ribbed columns, caps, cushions)
// share the same mesh builder.
//
// A coarser level draws fewer, larger leaves that cover the same area, and
// drops twigs, then branches. Every level stays inside `PLANT_TRIANGLES`.
//
// Pure: the same request gives the same bytes on any thread. Sines make the
// last bits differ between C libraries, so nothing a simulation reads comes from
// here; `TrunksOf` uses plain arithmetic for that.
//
// @tier L8 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/vegetation/Species.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::vegetation {

	inline constexpr size_t PLANT_LEVELS = 4;

	// The most triangles one plant may have at each level. Both faces of a leaf
	// count.
	inline constexpr std::array<uint32_t, PLANT_LEVELS> PLANT_TRIANGLES{60000, 24000, 7000, 1400};

	// What a surface shader should do with a vertex.
	enum class PlantTissue : uint8_t {
		// Bark, cactus skin, mushroom.
		Wood,
		// Leaves and blades: tinted per plant, lit through.
		Leaf,
		// Petals and seed heads: lit through, never tinted.
		Petal,
	};

	// What is cut out of the four corners of a leaf where it is drawn.
	enum class LeafCut : uint8_t {
		// Nothing: the leaf is what its triangles are.
		None,
		// A round leaf with a toothed rim.
		Broad,
		// A twig with small leaves, and one whose leaves are lobed.
		Spray,
		LobedSpray,
		// A twig with small sprays, for four corners as long as an arm.
		FineSpray,
		// Many small leaves in no order, for four corners as large as a bough.
		Bough,
		// A twig of a fir with smaller ones at its sides, and needles on all of them.
		Needles,
	};

	// The share of its triangles that a leaf covers once it is cut.
	float FillOf(LeafCut cut);

	// One corner of a grown plant's mesh, in the plant's own space.
	struct PlantVertex {
		core::Vector3 Position;
		core::Vector3 Normal;
		// Wood: turns around and metres along the stem. Leaves: across and along.
		core::Vector2 UV;
		// Linear colour.
		core::Color3 Colour;
		// How much sky reaches the vertex through its own plant, 0 to 1.
		float Occlusion = 1.0f;
		// How far the whole plant's sway moves the vertex: 0 at the root, 1 at the top.
		float Sway = 0.0f;
		// How much the vertex flutters on its own.
		float Flutter = 0.0f;
		// Where in the wind's cycle the vertex's branch is, 0 to 1.
		float Phase = 0.0f;
		PlantTissue Tissue = PlantTissue::Wood;
		LeafCut Cut = LeafCut::None;
	};

	// One level of one plant: metres, Y up, the root at the origin. Triangles wind
	// counter-clockwise from outside; a leaf has both windings over the same
	// vertices.
	struct PlantMesh {
		std::vector<PlantVertex> Vertices;
		std::vector<uint32_t> Indices;

		size_t Triangles() const {
			return Indices.size() / 3;
		}
	};

	// What to grow.
	struct GrowthRequest {
		// Picks the individual.
		uint64_t Seed = 0;
		// 0 is a seedling and 1 is full grown.
		float Age = 1.0f;
		// Share of the leaves still on it.
		float Leaves = 1.0f;
		// Whether its flowers are open.
		bool Blooming = true;
		// Which way and how hard the prevailing wind bent it while it grew, on X
		// and Z. A length of 1 is a coast tree.
		core::Vector2 Wind{};
	};

	// A plant at every level.
	struct Plant {
		std::array<PlantMesh, PLANT_LEVELS> Levels;
		core::Vector3 Minimum;
		core::Vector3 Maximum;

		size_t Bytes() const;
	};

	// Grows one plant.
	//
	// @param recipe  A recipe `ClampSpecies` has passed.
	// @param request Seed, age and state. Values outside their range are clamped.
	// @threadsafe
	Plant GrowPlant(const SpeciesRecipe &recipe, const GrowthRequest &request);

	// One cylinder of what is solid of a plant, in the plant's own space.
	struct Trunk {
		float Radius = 0.0f;
		float Height = 0.0f;
		// The middle of its lower end, and the way it goes from there, one long.
		core::Vector3 Foot;
		core::Vector3 Along{0.0f, 1.0f, 0.0f};
	};

	// What is solid of the individual `request` grows, at `scale`: its stems as they lean and
	// swell, and the arms and roots a body can reach. At most 24, and none for a species with
	// no `Collision` and for what one walks through. Plain arithmetic, so a server and its
	// clients agree on it.
	//
	// @threadsafe
	std::vector<Trunk> TrunksOf(const SpeciesRecipe &recipe, const GrowthRequest &request, float scale);

	// How much smaller than full grown a plant of `age` is, for lengths and for
	// the stem's radius.
	float AgeScale(float age);
	float AgeRadiusScale(float age);
}
