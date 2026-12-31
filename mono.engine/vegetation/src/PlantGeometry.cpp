#include "PlantGeometry.hpp"

#include "PlantBuilder.hpp"
#include "Seeds.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/scene/foliage/FoliageSpray.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector3;

		// A box thinner than this on an axis breaks a mesh fit.
		constexpr float THINNEST = 0.01f;
		// Metres the tip of a fully flexible plant moves for each metre of height,
		// in the wind its shader calls one.
		constexpr float SWAY = 0.075f;
		constexpr float FLUTTER = 0.022f;
		// Grass bends further than a crown for its height, and shakes less.
		constexpr float GROUND_SWAY = 2.2f;
		constexpr float GROUND_FLUTTER = 0.5f;
		// How much wider coarser ground cover is. Some individuals of a species are
		// not drawn that far out, and the rest cover for them.
		constexpr std::array<float, PLANT_LEVELS> GROUND_WIDEN{1.0f, 1.0f, 1.2f, 1.5f};

		// How the wind moves one individual, and how its geometry is changed on the
		// way.
		struct Styling {
			float Sway = 0.0f;
			float Flutter = 0.0f;
			// What `Attribute1` says of wood.
			float Bark = 0.0f;
			float LeafGain = 1.0f;
			float Widen = 1.0f;
			// Leaves a leaf's second winding out, for a pass that draws both faces.
			bool OneWinding = false;
			// Whether what draws it cuts leaves out, see `LeafCut`. Otherwise they are made
			// narrower, to cover as much.
			bool Cuts = false;
		};

		// The triangles without those that are only the one before seen from behind, as
		// `PlantBuilder::Both` writes them.
		std::vector<uint32_t> OneWindingOf(const std::vector<uint32_t> &indices) {
			std::vector<uint32_t> out;
			out.reserve(indices.size());
			for (size_t at = 0; at + 2 < indices.size(); at += 3) {
				out.insert(out.end(), {indices[at], indices[at + 1], indices[at + 2]});
				if (at + 5 < indices.size() && indices[at + 3] == indices[at] &&
					indices[at + 4] == indices[at + 2] && indices[at + 5] == indices[at + 1])
					at += 3;
			}
			return out;
		}

		float TissueOfCut(LeafCut cut) {
			constexpr std::array<float, 7> TISSUES{
				1.0f,
				scene::FOLIAGE_BROAD_LEAF,
				scene::FOLIAGE_SPRAY,
				scene::FOLIAGE_LOBED_SPRAY,
				scene::FOLIAGE_FINE_SPRAY,
				scene::FOLIAGE_BOUGH,
				scene::FOLIAGE_NEEDLES
			};
			return TISSUES[static_cast<size_t>(cut)];
		}

		// What `Attribute1` says of a vertex, see `foliage-paint.glsl`.
		float TissueOf(const PlantVertex &vertex, const Styling &style) {
			if (vertex.Tissue == PlantTissue::Wood) return style.Bark;
			return style.Cuts && vertex.Cut != LeafCut::None ? TissueOfCut(vertex.Cut)
															 : static_cast<float>(vertex.Tissue);
		}

		// Makes each cut leaf one that covers as much uncut. A triangle and its back are one.
		void NarrowLeaves(const PlantMesh &mesh, std::vector<Vector3> &positions) {
			for (size_t at = 0; at + 2 < mesh.Indices.size(); at += 3) {
				const uint32_t *const corners = &mesh.Indices[at];
				const LeafCut cut = mesh.Vertices[corners[0]].Cut;
				if (cut == LeafCut::None) continue;
				// `PlantBuilder::Both` writes the back right behind the front.
				if (at >= 3 && corners[0] == corners[-3] && corners[1] == corners[-1] &&
					corners[2] == corners[-2])
					continue;
				Vector3 *const places[3]{
					&positions[corners[0]], &positions[corners[1]], &positions[corners[2]]
				};
				const auto &a = mesh.Vertices[corners[0]].UV, &b = mesh.Vertices[corners[1]].UV,
						   &c = mesh.Vertices[corners[2]].UV;
				scene::NarrowFoliageLeaf(places, {a.X, b.X, c.X}, {a.Y, b.Y, c.Y}, FillOf(cut));
			}
		}

		float BarkOf(const SpeciesRecipe &recipe) {
			switch (recipe.Form) {
			case PlantForm::Cactus:
			case PlantForm::Mushroom:
			// The club of a bulrush is felt.
			case PlantForm::Grass:
				return -1.0f;
			case PlantForm::Palm:
				return -0.5f;
			default:
				return recipe.BarkBanding * 0.9f;
			}
		}

		Styling StyleOf(const SpeciesRecipe &recipe) {
			return {
				.Sway = recipe.Flexibility * recipe.Height * SWAY,
				.Flutter = std::min(recipe.LeafLength, 0.6f) * FLUTTER * 4.0f,
				.Bark = BarkOf(recipe),
			};
		}

		struct Box {
			Vector3 Low{1e9f, 1e9f, 1e9f};
			Vector3 High{-1e9f, -1e9f, -1e9f};
		};

		scene::EditableMeshGeometry GeometryOf(const PlantMesh &mesh, const Styling &style, Box &box) {
			scene::EditableMeshGeometry out;
			const size_t vertices = mesh.Vertices.size();
			out.Positions.reserve(vertices);
			out.Normals.reserve(vertices);
			out.UVs.reserve(vertices);
			out.Attributes[0].reserve(vertices);
			out.Attributes[1].reserve(vertices);
			for (const PlantVertex &vertex : mesh.Vertices) {
				const Vector3 at{
					vertex.Position.X * style.Widen, vertex.Position.Y, vertex.Position.Z * style.Widen
				};
				const float gain = vertex.Tissue == PlantTissue::Leaf ? style.LeafGain : 1.0f;
				out.Positions.push_back(at);
				out.Normals.push_back(vertex.Normal);
				out.UVs.push_back(vertex.UV);
				out.Attributes[0].push_back(
					{vertex.Colour.R * gain, vertex.Colour.G * gain, vertex.Colour.B * gain, vertex.Occlusion}
				);
				out.Attributes[1].push_back(
					{vertex.Sway * style.Sway,
					 vertex.Flutter * style.Flutter,
					 vertex.Phase,
					 TissueOf(vertex, style)}
				);
				box.Low = box.Low.Min(at);
				box.High = box.High.Max(at);
			}
			if (!style.Cuts) NarrowLeaves(mesh, out.Positions);
			out.Indices = style.OneWinding ? OneWindingOf(mesh.Indices) : mesh.Indices;
			out.Colours.assign(vertices, Color3{1.0f, 1.0f, 1.0f});
			out.Alphas.assign(vertices, 0.0f);
			return out;
		}
	}

	float FillOf(LeafCut cut) {
		return scene::FoliageFill(TissueOfCut(cut));
	}

	core::CFrame FrameOf(const PlantInstance &plant) {
		const Vector3 up = plant.Up;
		// A direction square to `up`, turned about it.
		const Vector3 level = std::abs(up.X) > 0.999f ? (Vector3{0.0f, 0.0f, 1.0f} - up * up.Z).Unit()
													  : (Vector3{1.0f, 0.0f, 0.0f} - up * up.X).Unit();
		const Vector3 right = Turn(level, up, plant.Turn * 2.0f * PI);
		return core::CFrame::FromMatrix(plant.Position, right, up);
	}

	core::CFrame TrunkFrame(const core::CFrame &plant, const Trunk &trunk) {
		// One that lies along X stands on its Z, whatever way that is.
		const Vector3 seed =
			std::abs(trunk.Along.X) < 0.9f ? Vector3{1.0f, 0.0f, 0.0f} : Vector3{0.0f, 0.0f, 1.0f};
		const Vector3 right = (seed - trunk.Along * trunk.Along.Dot(seed)).Unit();
		return plant *
			   core::CFrame::FromMatrix(trunk.Foot + trunk.Along * (trunk.Height * 0.5f), right, trunk.Along);
	}

	std::array<FittedMesh, PLANT_LEVELS> MeshesOfPlant(const SpeciesRecipe &recipe, const Plant &plant) {
		ENGINE_PROFILE_CAT("vegetation.mesh-plant", core::ProfileCategory::Terrain);
		const Styling style = StyleOf(recipe);
		std::array<scene::EditableMeshGeometry, PLANT_LEVELS> geometry;
		Box box;
		for (size_t level = 0; level < PLANT_LEVELS; ++level)
			geometry[level] = GeometryOf(plant.Levels[level], style, box);
		std::array<FittedMesh, PLANT_LEVELS> out;
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			if (!geometry[level].Positions.empty()) {
				out[level].Centre = (box.Low + box.High) * 0.5f;
				out[level].HalfExtent = ((box.High - box.Low) * 0.5f).Max({THINNEST, THINNEST, THINNEST});
				for (Vector3 &position : geometry[level].Positions)
					position = position - out[level].Centre;
			}
			out[level].Prepared = scene::PrepareEditableMesh(std::move(geometry[level]));
		}
		return out;
	}

	namespace {
		// How far a character walking through pushes a species over. Only what one could: nothing
		// with a trunk. A bush keeps its crown and parts at the body, and one that stands over
		// a head is walked round, not through.
		float BendOf(const SpeciesRecipe &recipe) {
			switch (recipe.Form) {
			case PlantForm::Grass:
			case PlantForm::Fern:
			case PlantForm::Flower:
				return std::clamp(recipe.Flexibility * 1.4f, 0.0f, 1.0f);
			case PlantForm::Shrub:
				// A low one goes over whole and a tall one moves twigs, which are softer.
				return std::clamp(
						   recipe.Flexibility *
							   (1.0f + 1.5f * std::clamp((recipe.Height - 1.4f) / 0.6f, 0.0f, 1.0f)),
						   0.0f,
						   1.0f
					   ) *
					   std::clamp((4.0f - recipe.Height) / 0.5f, 0.0f, 1.0f);
			default:
				return 0.0f;
			}
		}
	}

	FoliageMeshes FoliageMeshesOf(const SpeciesRecipe &recipe, const Plant &plant) {
		ENGINE_PROFILE_CAT("vegetation.mesh-foliage", core::ProfileCategory::Terrain);
		const bool ground = recipe.Layer == Stratum::Ground;
		Styling style = StyleOf(recipe);
		style.LeafGain = TINT_ROOM;
		style.OneWinding = true;
		style.Cuts = true;
		if (ground) {
			style.Sway *= GROUND_SWAY;
			style.Flutter = FLUTTER * recipe.Flexibility * GROUND_FLUTTER;
		}
		style.Sway *= WIND_ROOM;
		style.Flutter *= WIND_ROOM;
		FoliageMeshes out;
		out.Lean = style.Sway;
		out.Shake = style.Flutter;
		out.Bend = BendOf(recipe);
		out.Translucency = recipe.Translucency;
		out.Ground = ground;
		Box box;
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			style.Widen = ground ? GROUND_WIDEN[level] : 1.0f;
			scene::EditableMeshGeometry geometry = GeometryOf(plant.Levels[level], style, box);
			out.Triangles[level] = static_cast<uint32_t>(geometry.Indices.size() / 3);
			out.Bytes += BytesOf(geometry);
			out.Levels[level] = scene::PrepareEditableMesh(std::move(geometry));
		}
		const Vector3 side = box.High - box.Low;
		out.Size = std::max({side.X, side.Y, side.Z, 0.0f});
		return out;
	}

	std::vector<PackedPlants> PackPlants(std::span<const PlantInstance> plants, const Vector3 &frame) {
		ENGINE_PROFILE_CAT("vegetation.pack", core::ProfileCategory::Terrain);
		std::map<uint16_t, std::vector<scene::FoliageInstance>> groups;
		for (const PlantInstance &plant : plants) {
			core::CFrame stands = FrameOf(plant);
			stands.Position = stands.Position - frame;
			const Color3 tint{plant.Tint.R / TINT_ROOM, plant.Tint.G / TINT_ROOM, plant.Tint.B / TINT_ROOM};
			groups[static_cast<uint16_t>(plant.Species * PLANT_VARIANTS + plant.Variant)].push_back(
				scene::MakeFoliageInstance(
					stands,
					plant.Scale,
					tint,
					1.0f / WIND_ROOM,
					UnitFloat(core::math::noise::Mix(plant.Key ^ 1))
				)
			);
		}
		std::vector<PackedPlants> out;
		out.reserve(groups.size());
		for (auto &[slot, packed] : groups) {
			packed.shrink_to_fit();
			out.push_back({slot, std::move(packed)});
		}
		return out;
	}

	size_t BytesOf(const scene::EditableMeshGeometry &geometry) {
		size_t bytes =
			geometry.Positions.capacity() * sizeof(Vector3) + geometry.Normals.capacity() * sizeof(Vector3) +
			geometry.UVs.capacity() * sizeof(core::Vector2) + geometry.Colours.capacity() * sizeof(Color3) +
			geometry.Alphas.capacity() * sizeof(float) + geometry.Indices.capacity() * sizeof(uint32_t);
		for (const auto &channel : geometry.Attributes)
			bytes += channel.capacity() * sizeof(scene::EditableAttribute);
		return bytes;
	}
}
