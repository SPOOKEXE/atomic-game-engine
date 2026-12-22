#include "ChunkMesh.hpp"

#include "PlantBuilder.hpp"
#include "PlantCache.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <algorithm>
#include <cmath>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector3;

		// A box thinner than this on an axis breaks a mesh fit.
		constexpr float THINNEST = 0.01f;
		// Metres the tip of a fully flexible plant moves for each metre of height,
		// in a breeze.
		constexpr float SWAY = 0.075f;
		constexpr float FLUTTER = 0.022f;

		// Collects vertices and the box around them.
		struct Gathering {
			scene::EditableMeshGeometry Geometry;
			Vector3 Low{1e9f, 1e9f, 1e9f};
			Vector3 High{-1e9f, -1e9f, -1e9f};

			void Reserve(size_t vertices, size_t indices) {
				Geometry.Positions.reserve(vertices);
				Geometry.Normals.reserve(vertices);
				Geometry.UVs.reserve(vertices);
				Geometry.Attributes[0].reserve(vertices);
				Geometry.Attributes[1].reserve(vertices);
				Geometry.Indices.reserve(indices);
			}
			void
			Add(const PlantVertex &vertex,
				const Vector3 &at,
				const Vector3 &normal,
				const Color3 &colour,
				float sway,
				float flutter,
				float phase,
				float band) {
				Geometry.Positions.push_back(at);
				Geometry.Normals.push_back(normal);
				Geometry.UVs.push_back(vertex.UV);
				Geometry.Attributes[0].push_back({colour.R, colour.G, colour.B, vertex.Occlusion});
				const float tissue =
					vertex.Tissue == PlantTissue::Wood ? band * 0.9f : static_cast<float>(vertex.Tissue);
				Geometry.Attributes[1].push_back(
					{vertex.Sway * sway, vertex.Flutter * flutter, phase, tissue}
				);
				Low = Low.Min(at);
				High = High.Max(at);
			}
			// Centres the mesh in the box from `low` to `high`.
			FittedMesh Finish(const Vector3 &low, const Vector3 &high) {
				FittedMesh out;
				const size_t vertices = Geometry.Positions.size();
				if (vertices > 0) {
					out.Centre = (low + high) * 0.5f;
					out.HalfExtent = ((high - low) * 0.5f).Max({THINNEST, THINNEST, THINNEST});
					for (Vector3 &position : Geometry.Positions)
						position = position - out.Centre;
				}
				Geometry.Colours.assign(vertices, Color3{1.0f, 1.0f, 1.0f});
				Geometry.Alphas.assign(vertices, 0.0f);
				out.Prepared = scene::PrepareEditableMesh(std::move(Geometry));
				return out;
			}
		};
	}

	size_t TileOf(const Vector3 &position, const core::Vector2 &chunk) {
		return (position.X >= chunk.X + TILE_EXTENT ? 1u : 0u) +
			   (position.Z >= chunk.Y + TILE_EXTENT ? 2u : 0u);
	}

	core::CFrame FrameOf(const PlantInstance &plant) {
		const Vector3 up = plant.Up;
		// A direction square to `up`, turned about it.
		const Vector3 level = (Vector3{1.0f, 0.0f, 0.0f} - up * up.X).Unit();
		const Vector3 right = Turn(level, up, plant.Turn * 2.0f * PI);
		return core::CFrame::FromMatrix(plant.Position, right, up);
	}

	std::array<FittedMesh, PLANT_LEVELS> MeshesOfPlant(const SpeciesRecipe &recipe, const Plant &plant) {
		ENGINE_PROFILE("vegetation.mesh-plant");
		const float sway = recipe.Flexibility * recipe.Height * SWAY;
		const float flutter = std::min(recipe.LeafLength, 0.6f) * FLUTTER * 4.0f;
		std::array<Gathering, PLANT_LEVELS> gathered;
		Vector3 low = gathered[0].Low;
		Vector3 high = gathered[0].High;
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			const PlantMesh &mesh = plant.Levels[level];
			Gathering &gathering = gathered[level];
			gathering.Reserve(mesh.Vertices.size(), mesh.Indices.size());
			for (const PlantVertex &vertex : mesh.Vertices)
				gathering.Add(
					vertex,
					vertex.Position,
					vertex.Normal,
					vertex.Colour,
					sway,
					flutter,
					vertex.Phase,
					recipe.BarkBanding
				);
			gathering.Geometry.Indices = mesh.Indices;
			low = low.Min(gathering.Low);
			high = high.Max(gathering.High);
		}
		std::array<FittedMesh, PLANT_LEVELS> out;
		for (size_t level = 0; level < PLANT_LEVELS; ++level)
			out[level] = gathered[level].Finish(low, high);
		return out;
	}

	FittedMesh MeshOfGround(
		const PlantCache &cache,
		std::span<const PlantInstance> plants,
		std::span<const VegetationClearing> cleared,
		const core::Vector2 &chunk,
		size_t tile,
		size_t level
	) {
		ENGINE_PROFILE("vegetation.mesh-ground");
		const std::span<const SpeciesRecipe> species = cache.Species();
		const float share = GROUND_SHARE[level];
		// Fewer plants, each wider, cover as much ground.
		const float wide = std::sqrt(1.0f / share);
		std::vector<const PlantInstance *> kept;
		size_t vertices = 0;
		size_t indices = 0;
		for (const PlantInstance &plant : plants) {
			if (plant.Layer != Stratum::Ground || TileOf(plant.Position, chunk) != tile) continue;
			// A plant keeps its place in the order at every level, so a coarser tile
			// only loses plants.
			if (UnitFloat(core::math::noise::Mix(plant.Key)) >= share) continue;
			if (std::ranges::any_of(cleared, [&](const VegetationClearing &clearing) {
					return (plant.Position - clearing.Centre).MagnitudeSquared() <=
						   clearing.Radius * clearing.Radius;
				}))
				continue;
			const PlantMesh &mesh = cache.Get(plant.Species, plant.Variant).Levels[level];
			kept.push_back(&plant);
			vertices += mesh.Vertices.size();
			indices += mesh.Indices.size();
		}
		Gathering gathering;
		gathering.Reserve(vertices, indices);
		for (const PlantInstance *plant : kept) {
			const SpeciesRecipe &recipe = species[plant->Species];
			const PlantMesh &mesh = cache.Get(plant->Species, plant->Variant).Levels[level];
			const core::CFrame frame = FrameOf(*plant);
			const Vector3 right = frame.RightVector() * plant->Scale;
			const Vector3 up = plant->Up * plant->Scale;
			const Vector3 back = frame.RightVector().Cross(plant->Up) * plant->Scale;
			const auto base = static_cast<uint32_t>(gathering.Geometry.Positions.size());
			const float sway = recipe.Flexibility * recipe.Height * plant->Scale * SWAY * 2.2f;
			const float flutter = FLUTTER * recipe.Flexibility * 0.5f;
			const float phase = UnitFloat(core::math::noise::Mix(plant->Key ^ 1));
			for (const PlantVertex &vertex : mesh.Vertices) {
				const Vector3 &p = vertex.Position;
				const Vector3 at = plant->Position + right * (p.X * wide) + up * p.Y + back * (p.Z * wide);
				const Vector3 normal =
					(right * vertex.Normal.X + up * vertex.Normal.Y + back * vertex.Normal.Z).Unit();
				Color3 colour = vertex.Colour;
				if (vertex.Tissue == PlantTissue::Leaf)
					colour = {colour.R * plant->Tint.R, colour.G * plant->Tint.G, colour.B * plant->Tint.B};
				gathering.Add(vertex, at, normal, colour, sway, flutter, phase, 0.0f);
			}
			for (const uint32_t index : mesh.Indices)
				gathering.Geometry.Indices.push_back(base + index);
		}
		return gathering.Finish(gathering.Low, gathering.High);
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
