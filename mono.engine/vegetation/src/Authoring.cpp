#include "OwnInstances.hpp"
#include "PlantGeometry.hpp"
#include "Publisher.hpp"
#include "Seeds.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/vegetation/Authoring.hpp>

#include <algorithm>
#include <string>

namespace engine::vegetation {

	namespace {
		// What a `Material` holds to draw plants in a wind, and the part colour that
		// leaves them as they were grown.
		scene::MaterialRef LookOfPlants(float wind) {
			scene::MaterialRef look;
			look.Shader = core::Name(PLANT_SHADER);
			look.Parameters[0] = wind;
			look.ParameterMask = 1;
			return look;
		}
		constexpr core::Color3 NEUTRAL_TINT{PLANT_TINT, PLANT_TINT, PLANT_TINT};

		GrowthRequest RequestOf(const SpeciesRecipe &recipe, const PlantOptions &options) {
			return {
				.Seed = options.Seed,
				.Age = options.Age,
				.Leaves = LeavesInSeason(recipe, options.Season),
				.Blooming = BloomsInSeason(recipe, options.Season),
				.Wind = {},
			};
		}

		ecs::Entity MakeMesh(
			ecs::Store &store, bool playersOwn, std::string_view name, scene::PreparedEditableMesh mesh
		) {
			const ecs::Entity made = MakeFor(store, playersOwn, scene::EditableMeshClass(), name);
			if (made == ecs::NULL_ENTITY) return made;
			if (scene::CommitEditableMesh(store, made, std::move(mesh), 0) ==
				scene::EditableMeshCommit::Applied)
				return made;
			store.DestroyInstance(made);
			return ecs::NULL_ENTITY;
		}
	}

	GrownMesh GrowPlantMesh(const SpeciesRecipe &recipe, const PlantOptions &options, size_t level) {
		const SpeciesRecipe coloured = InSeason(recipe, options.Season);
		const Plant plant = GrowPlant(coloured, RequestOf(coloured, options));
		std::array<FittedMesh, PLANT_LEVELS> meshes = MeshesOfPlant(coloured, plant);
		FittedMesh &mesh = meshes[std::min(level, PLANT_LEVELS - 1)];
		// Back on its root, where somebody editing it expects the origin.
		scene::EditableMeshGeometry geometry = std::move(mesh.Prepared.Geometry).Take();
		for (core::Vector3 &position : geometry.Positions)
			position = position + mesh.Centre;
		return {
			scene::PrepareEditableMesh(std::move(geometry)),
			mesh.Centre - mesh.HalfExtent,
			mesh.Centre + mesh.HalfExtent
		};
	}

	ecs::Entity
	MakePlantMesh(ecs::Store &store, const SpeciesRecipe &recipe, const PlantOptions &options, size_t level) {
		return MakeMesh(store, options.PlayersOwn, recipe.Name, GrowPlantMesh(recipe, options, level).Mesh);
	}

	ecs::Entity MakePlant(ecs::Store &store, const SpeciesRecipe &recipe, const PlantOptions &options) {
		const SpeciesRecipe coloured = InSeason(recipe, options.Season);
		const Plant plant = GrowPlant(coloured, RequestOf(coloured, options));
		std::array<FittedMesh, PLANT_LEVELS> meshes = MeshesOfPlant(coloured, plant);
		const ecs::Entity model = MakeFor(store, options.PlayersOwn, ClassOf("Model"), recipe.Name);
		if (model == ecs::NULL_ENTITY) return model;

		scene::PartDesc desc;
		desc.PlayersOwn = options.PlayersOwn || store.AdoptOnly();
		desc.Class = ClassOf("MeshPart");
		desc.Shape = scene::ShapeKind::Mesh;
		desc.Size = meshes[0].HalfExtent * 2.0f;
		desc.Frame = options.Frame;
		desc.Frame.Position = options.Frame.PointToWorldSpace(meshes[0].Centre);
		const ecs::Entity part = scene::MakePart(store, desc);
		const ecs::Entity material = MakeFor(store, options.PlayersOwn, ClassOf("Material"), "Look");
		if (part == ecs::NULL_ENTITY || material == ecs::NULL_ENTITY) {
			store.DestroyInstance(model);
			return ecs::NULL_ENTITY;
		}
		store.SetInstanceName(part, "Plant");
		store.SetParent(part, model);
		store.SetParent(material, part);
		store.Set(material, LookOfPlants(1.0f));
		store.Set(part, scene::MaterialBinding{material});

		scene::LODCustom levels;
		const auto whole =
			static_cast<float>(std::max<size_t>(meshes[0].Prepared.Geometry.Indices.size(), 1));
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			const float share = static_cast<float>(meshes[level].Prepared.Geometry.Indices.size()) / whole;
			const ecs::Entity mesh = MakeMesh(
				store, options.PlayersOwn, "Level" + std::to_string(level), std::move(meshes[level].Prepared)
			);
			if (mesh == ecs::NULL_ENTITY) continue;
			store.SetParent(mesh, part);
			const core::Name content = scene::EditableMeshContentName(store, mesh);
			if (level > 0) {
				levels.Meshes[level - 1] = content;
				levels.Ratios[level - 1] = share;
			} else if (scene::Visual *visual = store.GetMutable<scene::Visual>(part)) {
				visual->Mesh = content;
				visual->Tint = NEUTRAL_TINT;
			}
		}
		store.Set(part, levels);
		// Leaves stop nothing, whatever the stem does.
		if (scene::Collider *collider = store.GetMutable<scene::Collider>(part)) {
			collider->Trigger = true;
			collider->TouchDisabled = true;
			collider->CanQuery = false;
		}

		const Trunk trunk = options.Collide ? TrunkOf(recipe, options.Age, 1.0f) : Trunk{};
		if (trunk.Radius > 0.0f) {
			scene::PartDesc stem;
			stem.PlayersOwn = desc.PlayersOwn;
			stem.Shape = scene::ShapeKind::Cylinder;
			stem.Size = {trunk.Radius * 2.0f, trunk.Height, trunk.Radius * 2.0f};
			stem.Frame = options.Frame;
			stem.Frame.Position = options.Frame.PointToWorldSpace({0.0f, trunk.Height * 0.5f, 0.0f});
			if (const ecs::Entity made = scene::MakePart(store, stem); made != ecs::NULL_ENTITY) {
				if (scene::Visual *visual = store.GetMutable<scene::Visual>(made)) {
					visual->Transparency = 1.0f;
					visual->CastShadow = false;
				}
				store.SetInstanceName(made, "Trunk");
				store.SetParent(made, model);
			}
		}
		return model;
	}
}
