// Plants that are mostly body: cacti, mushrooms and fallen logs.

#include "PlantBuilder.hpp"
#include "Trunks.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector2;
		using core::Vector3;

		// Clusters of pale spines along the ribs of one column.
		//
		// @param thick How wide the column is at a share of its length, over its radius.
		void Spines(
			const SpeciesRecipe &recipe,
			const CactusColumn &column,
			const auto &thick,
			uint32_t ribs,
			Stream random,
			PlantBuilder &builder
		) {
			constexpr float APART = 0.09f;
			constexpr size_t MOST = 40;
			LeafTraits traits;
			traits.Tissue = PlantTissue::Wood;
			traits.Colour = Color3{0.42f, 0.36f, 0.24f};
			traits.TipColour = Color3{0.62f, 0.56f, 0.42f};
			traits.Flutter = 0.0f;
			// As `Tube` carries its section along, so that the clusters stay on their ribs.
			Vector3 axis = (column.Path[1] - column.Path[0]).Unit();
			Vector3 side = BasisAbout(axis).Side;
			const auto last = static_cast<float>(column.Path.size() - 1);
			for (size_t index = 0; index + 1 < column.Path.size(); ++index) {
				const Vector3 way = column.Path[index + 1] - column.Path[index];
				const float length = way.Magnitude();
				axis = way.Unit();
				side = (side - axis * side.Dot(axis)).Unit();
				const Vector3 over = axis.Cross(side);
				const size_t rows = std::min(static_cast<size_t>(length / APART) + 1, MOST);
				for (size_t row = 0; row < rows; ++row) {
					const float share = (static_cast<float>(row) + 0.5f) / static_cast<float>(rows);
					const float radius =
						column.Radius * thick((static_cast<float>(index) + share) / last) * 1.1f;
					for (uint32_t rib = 0; rib < ribs; ++rib) {
						const float angle = 2.0f * PI * static_cast<float>(rib) / static_cast<float>(ribs);
						const Vector3 out = side * std::cos(angle) + over * std::sin(angle);
						const float up = share + (random.Unit() - 0.5f) * 0.3f / static_cast<float>(rows);
						const Vector3 at = column.Path[index] + way * up + out * radius;
						if (at.Y < 0.0f) continue;
						const float reach = std::min(0.05f, recipe.StemRadius * 0.22f);
						for (int spine = 0; spine < 3; ++spine) {
							const Vector3 along =
								(out * 0.7f + axis * random.Signed() + axis.Cross(out) * random.Signed())
									.Unit();
							traits.Outward = out;
							builder.Leaf(
								LeafShape::Ovate,
								at,
								along,
								axis.Cross(along).Unit(),
								reach * random.Range(0.6f, 1.1f),
								reach * 0.12f,
								traits
							);
						}
					}
				}
			}
		}
	}

	void GrowCactus(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		const Stream seeds(request.Seed);
		const float scale = AgeScale(request.Age);
		const float height = recipe.Height * scale;
		const std::vector<CactusColumn> columns = CactusColumns(recipe, request, LOOKS_CIRCLE);

		const auto ribs = static_cast<uint32_t>(recipe.Ribs);
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			PlantBuilder builder(plant.Levels[level]);
			// Two sides to a rib show the grooves; where those are too fine to see the body is round.
			const uint32_t ribbed = ribs * 2;
			const std::array<uint32_t, PLANT_LEVELS> sides{ribbed, ribbed, ribbed, 6};
			const std::array<float, 1> depth{level < 3 ? 0.11f : 0.0f};
			for (size_t index = 0; index < columns.size(); ++index) {
				const PlantBuilder::Mark before = builder.Here();
				const CactusColumn &column = columns[index];
				std::vector<Ring> rings;
				const size_t last = column.Path.size() - 1;
				// An arm is thinnest where it leaves the stem, and dark in the corner between them.
				const auto thick = [&](float t) {
					return index == 0 ? 1.0f - 0.08f * t : t < 0.3f ? 0.74f + 0.9f * t : 1.05f - 0.13f * t;
				};
				const auto add = [&](const Vector3 &centre, float share, float t) {
					Ring ring;
					if (index > 0) ring.Occlusion = std::min(0.4f + 2.2f * t, 1.0f);
					ring.Centre = centre;
					ring.Radius = column.Radius * share;
					ring.Colour = recipe.BarkColour.Lerp(recipe.BarkAccent, 0.15f + 0.35f * (1.0f - t));
					ring.Sway = 0.25f * std::clamp(centre.Y / std::max(height, 0.01f), 0.0f, 1.0f);
					rings.push_back(ring);
				};
				const size_t stride = level >= 2 && index == 0 ? 4 : 1;
				for (size_t point = 0; point <= last; point += stride) {
					const float t = static_cast<float>(point) / static_cast<float>(last);
					add(column.Path[point], point == 0 && index == 0 ? 0.86f : thick(t), t);
				}
				// A rounded top.
				const Vector3 up = (column.Path[last] - column.Path[last - 1]).Unit();
				const Vector3 top = column.Path[last];
				if (level < 3) add(top + up * (column.Radius * 0.55f), 0.76f, 1.0f);
				if (level < 2) add(top + up * (column.Radius * 0.85f), 0.4f, 1.0f);
				RingShape shape;
				shape.Lobes = static_cast<float>(ribs);
				shape.Depths = depth;
				shape.Groove = level < 3 ? 0.24f : 0.0f;
				builder.Tube(rings, sides[level], true, shape);
				if (level == 0) Spines(recipe, column, thick, ribs, seeds.Fork(index + 90), builder);
				if (!builder.KeepWithin(before, PLANT_TRIANGLES[level])) break;
			}
			if (recipe.FlowerCount <= 0.0f || !request.Blooming || level > 1) continue;
			// Blossoms sit on the crowns of the columns.
			for (size_t index = 0; index < static_cast<size_t>(recipe.FlowerCount); ++index) {
				const PlantBuilder::Mark before = builder.Here();
				Stream bloom = seeds.Fork(index + 60);
				const CactusColumn &column = columns[index % columns.size()];
				const float turn = static_cast<float>(index) * GOLDEN_ANGLE;
				const Vector3 across{std::cos(turn), 0.0f, std::sin(turn)};
				const Vector3 at =
					column.Path.back() + across * (column.Radius * 0.55f) + UP * (column.Radius * 0.7f);
				LeafTraits traits;
				traits.Tissue = PlantTissue::Petal;
				traits.Colour = recipe.PetalColour.Lerp(recipe.PetalAccent, bloom.Unit());
				traits.TipColour = traits.Colour;
				const std::array<Vector2, 2> cup{
					{{recipe.PetalLength, recipe.PetalLength * 0.6f}, {0.0f, 0.0f}}
				};
				builder.Dome(
					at, (UP + across * 0.6f).Unit(), cup, 7, recipe.CentreColour, traits.Colour, traits
				);
				if (!builder.KeepWithin(before, PLANT_TRIANGLES[level])) break;
			}
		}
	}

	void GrowMushrooms(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		const Stream seeds(request.Seed);
		const float scale = AgeScale(request.Age);
		const auto count = static_cast<size_t>(recipe.Stems);
		constexpr std::array<uint32_t, PLANT_LEVELS> CAP_SIDES{16, 10, 6, 4};
		constexpr std::array<uint32_t, PLANT_LEVELS> STEM_SIDES{8, 5, 3, 3};
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			PlantBuilder builder(plant.Levels[level]);
			for (size_t index = 0; index < count; ++index) {
				const PlantBuilder::Mark before = builder.Here();
				Stream random = seeds.Fork(index + 1);
				const float size = index == 0 ? 1.0f : random.Range(0.35f, 0.85f);
				const float turn = static_cast<float>(index) * GOLDEN_ANGLE + random.Unit();
				const Vector3 across{std::cos(turn), 0.0f, std::sin(turn)};
				const float apart =
					index == 0 ? 0.0f : recipe.Spread * (0.8f + 0.9f * std::sqrt(static_cast<float>(index)));
				const Vector3 base = across * (apart * scale);
				const float height = recipe.Height * size * scale;
				const float cap = recipe.Spread * size * scale;
				const float stem = recipe.StemRadius * size * scale;
				const Vector3 lean =
					across * (std::sin(Radians(recipe.Lean)) * random.Range(0.2f, 1.0f) * height);
				const Vector3 neck = base + UP * height + lean;
				std::vector<Ring> rings(3);
				rings[0] = {
					base - UP * (stem * 0.8f),
					stem * (1.0f + recipe.RootFlare),
					recipe.BarkAccent,
					0.7f,
					0.0f,
					0.0f
				};
				rings[1] = {
					base + UP * (height * 0.45f) + lean * 0.3f, stem, recipe.BarkColour, 1.0f, 0.1f, 0.0f
				};
				rings[2] = {neck, stem * 0.85f, recipe.BarkColour, 0.6f, 0.2f, 0.0f};
				builder.Tube(rings, STEM_SIDES[level], false);
				const Vector3 axis = (UP + lean * (0.8f / std::max(height, 0.001f))).Unit();
				const float tall = cap * recipe.CapHeight;
				LeafTraits traits;
				traits.Tissue = PlantTissue::Petal;
				traits.Sway = 0.2f;
				traits.Flutter = 0.0f;
				// Gills below, then the skin from the rim to the crown.
				const std::array<Vector2, 2> gills{{{0.0f, tall * 0.22f}, {cap * 0.96f, 0.0f}}};
				if (level < 2) {
					LeafTraits under = traits;
					under.Occlusion = 0.5f;
					builder.Dome(
						neck,
						axis,
						gills,
						CAP_SIDES[level],
						recipe.CentreColour * 0.8f,
						recipe.CentreColour,
						under
					);
				}
				const Color3 rim = recipe.PetalAccent;
				if (level == 0) {
					const std::array<Vector2, 5> skin{
						{{cap * 0.96f, 0.0f},
						 {cap, tall * 0.18f},
						 {cap * 0.8f, tall * 0.62f},
						 {cap * 0.42f, tall * 0.92f},
						 {0.0f, tall}}
					};
					builder.Dome(neck, axis, skin, CAP_SIDES[level], recipe.PetalColour, rim, traits);
				} else {
					const std::array<Vector2, 3> skin{
						{{cap, 0.0f}, {cap * 0.72f, tall * 0.7f}, {0.0f, tall}}
					};
					builder.Dome(neck, axis, skin, CAP_SIDES[level], recipe.PetalColour, rim, traits);
				}
				if (!builder.KeepWithin(before, PLANT_TRIANGLES[level])) break;
			}
		}
	}

	void GrowLog(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		const Stream seeds(request.Seed);
		const float length = recipe.Height * AgeScale(request.Age);
		const float radius = recipe.StemRadius * AgeRadiusScale(request.Age);
		Stream random = seeds.Fork(1);
		constexpr int STEPS = 8;
		// Lies along X, settled into the ground by a third of its radius.
		std::vector<Vector3> path;
		std::vector<float> radii;
		float bend = 0.0f;
		for (int index = 0; index <= STEPS; ++index) {
			const float t = static_cast<float>(index) / static_cast<float>(STEPS);
			bend += random.Signed() * recipe.Crook * radius * 0.7f;
			radii.push_back(radius * (1.0f - 0.35f * t) * random.Range(0.94f, 1.06f));
			path.push_back({length * (t - 0.5f), radii.back() * 0.68f, bend});
		}
		// Where along the log the moss is thick.
		const float sown = seeds.Fork(2).Range(0.0f, 6.28f);
		constexpr std::array<uint32_t, PLANT_LEVELS> SIDES{12, 8, 6, 4};
		constexpr std::array<size_t, PLANT_LEVELS> STRIDES{1, 2, 4, 8};
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			PlantBuilder builder(plant.Levels[level]);
			std::vector<Ring> rings;
			for (size_t index = 0; index < path.size(); index += STRIDES[level]) {
				const float t = static_cast<float>(index) / static_cast<float>(STEPS);
				rings.push_back(
					{path[index],
					 radii[index],
					 recipe.BarkColour.Lerp(recipe.BarkAccent, 0.3f + 0.4f * t),
					 0.85f,
					 0.0f,
					 0.0f}
				);
			}
			const size_t first = plant.Levels[level].Vertices.size();
			builder.Tube(rings, SIDES[level], false);
			// Moss settles in patches on whatever faces the sky, thin enough that the bark shows
			// through it, and the underside is dark.
			for (size_t index = first; index < plant.Levels[level].Vertices.size(); ++index) {
				PlantVertex &vertex = plant.Levels[level].Vertices[index];
				const float up = vertex.Normal.Y, along = vertex.Position.X / radius;
				const float patch = std::sin(along * 1.1f + sown) *
									std::cos(along * 0.43f + sown * 2.0f + vertex.Normal.Z * 1.7f);
				const float moss = std::clamp((up - 0.3f + 0.7f * patch) * 0.9f, 0.0f, 0.8f);
				vertex.Colour = vertex.Colour.Lerp(recipe.LeafColour, moss * request.Leaves);
				vertex.Occlusion *= std::clamp(0.65f + 0.5f * up, 0.3f, 1.0f);
			}
			// Heartwood shows where it broke.
			const Color3 heart = recipe.CentreColour;
			if (level < 3) {
				builder.Cap(rings.front(), (rings[0].Centre - rings[1].Centre).Unit(), SIDES[level], heart);
				builder.Cap(
					rings.back(),
					(rings.back().Centre - rings[rings.size() - 2].Centre).Unit(),
					SIDES[level],
					heart
				);
			}
			if (level > 1) continue;
			for (size_t index = 0; index < static_cast<size_t>(recipe.BranchCount); ++index) {
				Stream stub = seeds.Fork(index + 10);
				const float t = stub.Range(0.15f, 0.9f);
				const auto at = static_cast<size_t>(t * static_cast<float>(STEPS));
				const float turn = stub.Range(-0.4f, 2.0f);
				const Vector3 across = (Vector3{0.3f, std::sin(turn), std::cos(turn)}).Unit();
				const float thick = radii[at] * stub.Range(0.18f, 0.32f);
				const float reach = radii[at] + recipe.Spread * stub.Range(0.4f, 1.0f);
				std::vector<Ring> limb{
					{path[at] + across * (radii[at] * 0.6f), thick, recipe.BarkColour, 0.8f, 0.0f, 0.0f},
					{path[at] + across * reach, thick * 0.6f, recipe.BarkAccent, 1.0f, 0.0f, 0.0f},
				};
				const PlantBuilder::Mark before = builder.Here();
				builder.Tube(limb, level == 0 ? 5 : 3, true);
				if (!builder.KeepWithin(before, PLANT_TRIANGLES[level])) break;
			}
		}
	}
}
