#pragma once

// The pieces every plant is made of: tubes, leaves, strips and domes, written
// into one level's mesh.

#include "Seeds.hpp"

#include <engine/vegetation/Growth.hpp>

#include <algorithm>
#include <span>

namespace engine::vegetation {

	inline constexpr float PI = 3.14159265358979f;
	inline constexpr core::Vector3 UP{0.0f, 1.0f, 0.0f};
	// The turn between successive leaves on most stems, which never lines two up.
	inline constexpr float GOLDEN_ANGLE = 2.39996322972865f;

	inline float Radians(float degrees) {
		return degrees * (PI / 180.0f);
	}

	// Two directions square to `axis` and to each other.
	struct Basis {
		core::Vector3 Side;
		core::Vector3 Over;
	};
	Basis BasisAbout(const core::Vector3 &axis);

	// `direction` turned about the unit `axis`.
	core::Vector3 Turn(const core::Vector3 &direction, const core::Vector3 &axis, float radians);

	// One ring of a tube.
	struct Ring {
		core::Vector3 Centre;
		float Radius = 0.0f;
		core::Color3 Colour;
		float Occlusion = 1.0f;
		float Sway = 0.0f;
		float Phase = 0.0f;
	};

	// How a tube's cross-section departs from a circle.
	struct RingShape {
		// Lobes around the section: root buttresses, or cactus ribs.
		float Lobes = 0.0f;
		// Depth of the lobes as a share of the radius, for each ring or for all.
		std::span<const float> Depths;
		// How much darker the grooves are than the lobes, beyond the light they lose.
		float Groove = 0.0f;
		// What it is made of: a green stalk is a leaf.
		PlantTissue Tissue = PlantTissue::Wood;
	};

	// The traits every vertex of a leaf shares.
	struct LeafTraits {
		core::Color3 Colour;
		core::Color3 TipColour;
		float Occlusion = 1.0f;
		float Sway = 0.0f;
		float Phase = 0.0f;
		float Flutter = 1.0f;
		PlantTissue Tissue = PlantTissue::Leaf;
		// The direction a leaf's shading leans toward: out of the crown. Zero
		// shades by the leaf's own plane.
		core::Vector3 Outward;
		// How high the plants around stand, for a blade among them: its foot and whatever
		// stays below is in their shade. Zero is a blade that opens along its length.
		float Sward = 0.0f;
		// How much of its own plane a leaf with an `Outward` keeps in its shading.
		float Glitter = 0.45f;
		// Draws only the face `facing` looks at. Coarse crowns use it: half the
		// triangles buy twice the leaves, and the far side is behind the near one.
		bool OneSided = false;
		// The way the leaf faces for its shading, where that is not the way it lies.
		// Zero takes the way it lies.
		core::Vector3 ShadedFacing;
		// See `PlantVertex::Cut`. Any but `None` has the four corners of an ovate leaf.
		LeafCut Cut = LeafCut::None;
		// Gives a plain leaf six corners where it has four, for a level seen from close by.
		bool Round = false;
		// How far its sides rise from its midrib, 1 as much as a broad leaf's.
		float Fold = 1.0f;
	};

	// Writes pieces into one mesh.
	class PlantBuilder {
	  public:
		explicit PlantBuilder(PlantMesh &mesh) : Mesh(mesh) {}

		// A tube through `rings`, closed to a point at the far end when `tip`.
		void Tube(std::span<const Ring> rings, uint32_t sides, bool tip, const RingShape &shape = {});

		// A flat, slightly domed end for a tube's last ring.
		void Cap(const Ring &ring, const core::Vector3 &axis, uint32_t sides, const core::Color3 &centre);

		// A leaf from `base` along `along`, facing `facing`.
		void Leaf(
			LeafShape shape,
			const core::Vector3 &base,
			const core::Vector3 &along,
			const core::Vector3 &facing,
			float length,
			float width,
			const LeafTraits &traits
		);

		// Two crossed diamonds about `along`: a seed head.
		void Spindle(
			const core::Vector3 &base,
			const core::Vector3 &along,
			const core::Vector3 &facing,
			float length,
			float width,
			const LeafTraits &traits
		);

		// A blade that narrows to a point along `path`. `side` is the direction
		// of its width. A one-sided blade has a `path` of two points.
		void Blade(
			std::span<const core::Vector3> path,
			const core::Vector3 &side,
			float width,
			const LeafTraits &traits,
			float baseSway = 0.0f
		);

		// A surface of revolution about `axis` through (radius, height) pairs.
		void Dome(
			const core::Vector3 &base,
			const core::Vector3 &axis,
			std::span<const core::Vector2> profile,
			uint32_t sides,
			const core::Color3 &inner,
			const core::Color3 &rim,
			const LeafTraits &traits
		);

		// Every vertex passes here, so the shares a renderer packs into bytes are
		// bounded here: a crown stands above the height its sway is measured
		// against, and a tinted petal can leave the gamut.
		uint32_t Vertex(const PlantVertex &vertex) {
			PlantVertex &added = Mesh.Vertices.emplace_back(vertex);
			added.Sway = std::clamp(added.Sway, 0.0f, 1.0f);
			added.Colour = {
				std::clamp(added.Colour.R, 0.0f, 1.0f),
				std::clamp(added.Colour.G, 0.0f, 1.0f),
				std::clamp(added.Colour.B, 0.0f, 1.0f),
			};
			return static_cast<uint32_t>(Mesh.Vertices.size() - 1);
		}
		void Triangle(uint32_t a, uint32_t b, uint32_t c) {
			Mesh.Indices.insert(Mesh.Indices.end(), {a, b, c});
		}
		// A triangle seen from both sides.
		void Both(uint32_t a, uint32_t b, uint32_t c) {
			Mesh.Indices.insert(Mesh.Indices.end(), {a, b, c, a, c, b});
		}
		size_t Triangles() const {
			return Mesh.Triangles();
		}

		// Where the mesh ends now, for `KeepWithin`.
		struct Mark {
			size_t Vertices = 0;
			size_t Indices = 0;
		};
		Mark Here() const {
			return {Mesh.Vertices.size(), Mesh.Indices.size()};
		}

		// Lets moss grow over the wood written since `mark`, in patches: most on what faces the sky
		// and near the ground.
		//
		// @param amount 0 to 1.
		// @param height How high the plant is.
		void Moss(const Mark &mark, float amount, float height);

		// Takes back everything written since `mark` when the level has grown past
		// `triangles`, and says whether it was kept.
		bool KeepWithin(const Mark &mark, size_t triangles) {
			if (Mesh.Triangles() <= triangles) return true;
			Mesh.Vertices.resize(mark.Vertices);
			Mesh.Indices.resize(mark.Indices);
			return false;
		}

	  private:
		PlantMesh &Mesh;
	};

	// The forms, each writing every level.
	void GrowBranched(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
	void GrowFronds(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
	void GrowBlades(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
	void GrowFlowers(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
	void GrowMoss(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
	void GrowCactus(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
	void GrowMushrooms(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
	void GrowLitter(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
	void GrowLog(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant);
}
