// Plants that are mostly body: cacti, mushrooms and fallen logs.

#include "PlantBuilder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector2;
		using core::Vector3;

	}

	void GrowCactus(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		const Stream seeds(request.Seed);
		const float scale = AgeScale(request.Age);
		const float height = recipe.Height * scale;
		const float radius = recipe.StemRadius * AgeRadiusScale(request.Age);
		const auto arms = static_cast<size_t>(std::round(recipe.BranchCount * request.Age));

		struct Column {
			std::vector<Vector3> Path;
			float Radius;
		};
		std::vector<Column> columns;
		Stream random = seeds.Fork(1);
		const Vector3 lean = Vector3{random.Signed(), 0.0f, random.Signed()} * std::sin(Radians(recipe.Lean));
		Column body{{}, radius};
		for (int index = 0; index <= 8; ++index) {
			const float t = static_cast<float>(index) / 8.0f;
			body.Path.push_back(
				UP * (height * t - (index == 0 ? radius * 0.5f : 0.0f)) + lean * (height * t * t)
			);
		}
		columns.push_back(std::move(body));
		for (size_t index = 0; index < arms; ++index) {
			Stream arm = seeds.Fork(index + 20);
			const float turn = static_cast<float>(index) * GOLDEN_ANGLE + arm.Signed() * 0.5f;
			const Vector3 across{std::cos(turn), 0.0f, std::sin(turn)};
			const float at = arm.Range(0.32f, 0.62f);
			const Vector3 start = UP * (height * at) + lean * (height * at * at);
			const float thick = radius * arm.Range(0.5f, 0.7f);
			const float reach =
				std::max(recipe.Spread * scale * arm.Range(0.6f, 1.0f), radius + thick * 1.6f);
			const float rise = height * arm.Range(0.22f, 0.45f);
			// Out, round a bend, and up.
			Column column{{}, thick};
			column.Path = {
				start,
				start + across * (reach * 0.6f) + UP * (thick * 0.2f),
				start + across * (reach * 0.92f) + UP * (thick * 0.9f),
				start + across * reach + UP * (thick * 2.0f),
				start + across * reach + UP * (thick * 2.0f + rise * 0.5f),
				start + across * reach + UP * (thick * 2.0f + rise),
			};
			columns.push_back(std::move(column));
		}

		const auto ribs = static_cast<uint32_t>(recipe.Ribs);
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			PlantBuilder builder(plant.Levels[level]);
			// Two sides to a rib show the grooves; further off the body is round.
			const std::array<uint32_t, PLANT_LEVELS> sides{
				std::min(ribs * 2, 40u), std::min(ribs, 12u), 6, 4
			};
			const std::array<float, 1> depth{level == 0 ? 0.11f : 0.0f};
			for (size_t index = 0; index < columns.size(); ++index) {
				const PlantBuilder::Mark before = builder.Here();
				const Column &column = columns[index];
				std::vector<Ring> rings;
				const size_t last = column.Path.size() - 1;
				const auto add = [&](const Vector3 &centre, float share, float t) {
					Ring ring;
					ring.Centre = centre;
					ring.Radius = column.Radius * share;
					ring.Colour = recipe.BarkColour.Lerp(recipe.BarkAccent, 0.15f + 0.35f * (1.0f - t));
					ring.Sway = 0.25f * std::clamp(centre.Y / std::max(height, 0.01f), 0.0f, 1.0f);
					rings.push_back(ring);
				};
				const size_t stride = level >= 2 && index == 0 ? 4 : 1;
				for (size_t point = 0; point <= last; point += stride) {
					const float t = static_cast<float>(point) / static_cast<float>(last);
					add(column.Path[point], point == 0 && index == 0 ? 0.86f : 1.0f - 0.08f * t, t);
				}
				// A rounded top.
				const Vector3 up = (column.Path[last] - column.Path[last - 1]).Unit();
				const Vector3 top = column.Path[last];
				if (level < 3) add(top + up * (column.Radius * 0.55f), 0.76f, 1.0f);
				if (level < 2) add(top + up * (column.Radius * 0.85f), 0.4f, 1.0f);
				RingShape shape;
				shape.Lobes = static_cast<float>(ribs);
				if (level == 0) shape.Depths = depth;
				builder.Tube(rings, sides[level], true, shape);
				if (!builder.KeepWithin(before, PLANT_TRIANGLES[level])) break;
			}
			if (recipe.FlowerCount <= 0.0f || !request.Blooming || level > 1) continue;
			// Blossoms sit on the crowns of the columns.
			for (size_t index = 0; index < static_cast<size_t>(recipe.FlowerCount); ++index) {
				const PlantBuilder::Mark before = builder.Here();
				Stream bloom = seeds.Fork(index + 60);
				const Column &column = columns[index % columns.size()];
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
