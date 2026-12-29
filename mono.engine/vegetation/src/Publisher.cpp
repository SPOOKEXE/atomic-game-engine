#include "Publisher.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/foliage/FoliageShade.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// Where coarser levels take over: in sizes of a tree, and in metres for
		// ground cover, whose blades are what one sees whatever its height. A bush or a fern
		// stands among it and holds as long, or longer where it is large.
		constexpr std::array<float, PLANT_LEVELS - 1> WOODY_LEVELS{1.4f, 3.5f, 9.0f};
		// The same for the picture of a tree. It shows each leaf of the finest level, and the coarsest level
		// has so few that a crown is a heap of boughs, so the picture comes before it.
		constexpr float TREE_PICTURE = 8.5f;
		constexpr std::array<float, PLANT_LEVELS - 1> GROUND_LEVELS{8.0f, 20.0f, 38.0f};
		// Ground cover thins with distance: a third of the individuals of a species
		// end at each of these shares of `GroundDistance`, the largest last.
		constexpr std::array<float, 3> GROUND_ENDS{0.45f, 0.72f, 1.0f};

		// One triangle too small to see: what a pooled mesh holds, because the
		// renderer draws a stand-in for a mesh with none.
		scene::PreparedEditableMesh Nothing() {
			scene::EditableMeshGeometry geometry;
			geometry.Positions = {{0.0f, 0.0f, 0.0f}, {1e-4f, 0.0f, 0.0f}, {0.0f, 0.0f, 1e-4f}};
			geometry.Normals.assign(3, {0.0f, 1.0f, 0.0f});
			geometry.UVs.assign(3, {});
			geometry.Colours.assign(3, {1.0f, 1.0f, 1.0f});
			geometry.Alphas.assign(3, 0.0f);
			geometry.Indices = {0, 2, 1};
			return scene::PrepareEditableMesh(std::move(geometry));
		}

		bool RefillMesh(ecs::Store &store, ecs::Entity holder, scene::PreparedEditableMesh mesh) {
			const auto *held = store.Get<scene::EditableMesh>(holder);
			if (held == nullptr) return false;
			const scene::EditableMeshCommit done =
				scene::CommitEditableMesh(store, holder, std::move(mesh), held->Revision);
			return done == scene::EditableMeshCommit::Applied || done == scene::EditableMeshCommit::Unchanged;
		}

		// An instance from `free` that is still alive, or null.
		ecs::Entity TakeFree(const ecs::Store &store, std::vector<ecs::Entity> &free) {
			while (!free.empty()) {
				const ecs::Entity taken = free.back();
				free.pop_back();
				if (store.Alive(taken)) return taken;
			}
			return ecs::NULL_ENTITY;
		}

		void ReleaseMesh(ecs::Store &store, FieldPool &pool, ecs::Entity &holder) {
			if (holder == ecs::NULL_ENTITY) return;
			if (store.Alive(holder)) {
				RefillMesh(store, holder, Nothing());
				pool.Meshes.push_back(holder);
			}
			holder = ecs::NULL_ENTITY;
		}

		// Puts geometry into a pooled mesh instance. Null when that failed.
		ecs::Entity
		TakeMesh(ecs::Store &store, FieldPool &pool, ecs::Entity layer, scene::PreparedEditableMesh mesh) {
			ecs::Entity holder = TakeFree(store, pool.Meshes);
			if (holder == ecs::NULL_ENTITY) holder = store.CreateInstance(ClassOf("VegetationMesh"));
			if (holder == ecs::NULL_ENTITY) return holder;
			store.Set(holder, VegetationRow{layer, 0});
			if (!RefillMesh(store, holder, std::move(mesh))) ReleaseMesh(store, pool, holder);
			return holder;
		}
	}

	ecs::ClassId ClassOf(std::string_view name) {
		return ecs::Classes::Find(core::Name(name));
	}

	bool PublishIndividual(
		ecs::Store &store,
		FieldPool &pool,
		ecs::Entity layer,
		uint64_t key,
		const FoliageMeshes &meshes,
		IndividualMesh &out
	) {
		out = {};
		out.Triangles = meshes.Triangles;
		out.Bytes = meshes.Bytes;
		out.Size = meshes.Size;
		out.Bend = meshes.Bend;
		scene::FoliageSpecies look;
		SharedLevels &shared = pool.Grown[key];
		const bool first = shared.Uses++ == 0;
		out.Levels = key;
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			// An empty level would end the ladder; the finer one is drawn in its place.
			if (meshes.Triangles[level] == 0) break;
			if (first) shared.Meshes[level] = TakeMesh(store, pool, layer, meshes.Levels[level]);
			if (!store.Alive(shared.Meshes[level])) {
				ReleaseIndividual(store, pool, out);
				return false;
			}
			look.Meshes[level] = scene::EditableMeshContentName(store, shared.Meshes[level]);
		}
		look.WindStrength = meshes.Lean;
		look.WindFlutter = meshes.Shake;
		look.Translucency = meshes.Translucency;
		look.Roughness = 0.68f;
		// Shadows of grass cost a second pass over every blade and shade only grass;
		// occlusion baked into the vertices stands in for them.
		look.CastShadow = !meshes.Ground;
		out.Kind = TakeFree(store, pool.Kinds);
		if (out.Kind == ecs::NULL_ENTITY)
			out.Kind =
				store.CreateInstance(ClassOf("VegetationKind"), "Vegetation." + std::to_string(++pool.Named));
		if (out.Kind == ecs::NULL_ENTITY) {
			ReleaseIndividual(store, pool, out);
			return false;
		}
		store.Set(out.Kind, VegetationRow{layer, 0});
		store.Set(out.Kind, look);
		out.Name = store.InstanceNameOf(out.Kind);
		return true;
	}

	void ReleaseIndividual(ecs::Store &store, FieldPool &pool, IndividualMesh &individual) {
		if (individual.Levels) {
			const auto shared = pool.Grown.find(*individual.Levels);
			if (--shared->second.Uses == 0) {
				for (ecs::Entity &mesh : shared->second.Meshes)
					ReleaseMesh(store, pool, mesh);
				pool.Grown.erase(shared);
			}
		}
		if (individual.Kind != ecs::NULL_ENTITY && store.Alive(individual.Kind)) {
			store.Set(individual.Kind, scene::FoliageSpecies{});
			pool.Kinds.push_back(individual.Kind);
		}
		individual = {};
	}

	float FarReachOf(const VegetationLayer &layer) {
		return layer.FarDistance > layer.ViewDistance ? layer.FarDistance : 0.0f;
	}

	DrawDistances
	DistancesOf(const VegetationLayer &layer, Stratum stratum, uint8_t variant, float size, float largest) {
		const bool ground = stratum == Stratum::Ground, tree = stratum == Stratum::Canopy;
		const float detail = std::clamp(layer.DetailScale, 0.1f, 8.0f);
		DrawDistances out;
		for (size_t level = 0; level < out.Levels.size(); ++level)
			out.Levels[level] =
				std::max(ground ? 0.0f : WOODY_LEVELS[level] * size, tree ? 0.01f : GROUND_LEVELS[level]) *
				detail;
		if (tree) out.Picture = TREE_PICTURE * size * detail;
		const float reach =
			ground ? layer.GroundDistance * GROUND_ENDS[size_t{variant} * GROUND_ENDS.size() / PLANT_VARIANTS]
			: stratum == Stratum::Canopy ? std::max(layer.ViewDistance, FarReachOf(layer))
										 : layer.ViewDistance;
		// The renderer scales the distance with the plant. The largest one still
		// ends where the chunks do.
		out.End = std::max(reach, 0.01f) / std::max(largest, 0.01f);
		out.Bend = layer.Bend ? std::clamp(layer.BendStrength, 0.0f, 1.0f) : 0.0f;
		out.Trail = layer.TrailSeconds;
		out.CrownShade = scene::FoliageShadeOf(layer.CrownShade);
		return out;
	}

	void
	PublishDistances(ecs::Store &store, const IndividualMesh &individual, const DrawDistances &distances) {
		const auto *held = store.Get<scene::FoliageSpecies>(individual.Kind);
		if (held == nullptr) return;
		scene::FoliageSpecies look = *held;
		look.LodDistances = distances.Levels;
		look.CullDistance = distances.End;
		look.ImpostorDistance = distances.Picture;
		look.BendStrength = individual.Bend * distances.Bend;
		look.TrailSeconds = look.BendStrength > 0.0f ? distances.Trail : 0.0f;
		look.CrownShade = distances.CrownShade;
		store.Set(individual.Kind, look);
	}

	void AppendBatches(
		core::Name individual,
		std::span<const scene::FoliageInstance> plants,
		std::span<const VegetationClearing> cleared,
		float wind,
		std::vector<scene::FoliageBatch> &out
	) {
		const auto weight = static_cast<uint16_t>(std::clamp(wind / WIND_ROOM, 0.0f, 1.0f) * 65535.0f + 0.5f);
		std::vector<scene::FoliageInstance> batch;
		batch.reserve(std::min(plants.size(), scene::MAX_FOLIAGE_BATCH_INSTANCES));
		const auto finish = [&] {
			if (batch.empty()) return;
			scene::FoliageBatch made = scene::MakeFoliageBatch(individual, std::exchange(batch, {}));
			if (made.Count() > 0) out.push_back(std::move(made));
		};
		for (const scene::FoliageInstance &plant : plants) {
			if (std::ranges::any_of(cleared, [&](const VegetationClearing &clearing) {
					return (plant.Position - clearing.Centre).MagnitudeSquared() <=
						   clearing.Radius * clearing.Radius;
				}))
				continue;
			batch.push_back(plant);
			batch.back().WindWeight = weight;
			if (batch.size() == scene::MAX_FOLIAGE_BATCH_INSTANCES) finish();
		}
		finish();
	}

	size_t FitField(std::vector<scene::FoliageBatch> &batches) {
		size_t held = 0;
		size_t kept = 0;
		while (kept < batches.size() && kept < scene::MAX_FOLIAGE_BATCHES &&
			   held + batches[kept].Count() <= scene::MAX_FOLIAGE_INSTANCES)
			held += batches[kept++].Count();
		size_t dropped = 0;
		for (size_t index = kept; index < batches.size(); ++index)
			dropped += batches[index].Count();
		batches.resize(kept);
		return dropped;
	}

	void ReleaseField(ecs::Store &store, FieldPool &pool, ecs::Entity &field) {
		if (field == ecs::NULL_ENTITY) return;
		--pool.Fields;
		if (store.Alive(field)) store.DestroyInstance(field);
		field = ecs::NULL_ENTITY;
	}

	bool PublishField(
		ecs::Store &store,
		FieldPool &pool,
		ecs::Entity layer,
		const Vector3 &frame,
		std::vector<scene::FoliageBatch> batches,
		size_t room,
		ecs::Entity &field
	) {
		if (batches.empty() || !store.Alive(field)) ReleaseField(store, pool, field);
		if (batches.empty()) return true;
		const bool fresh = field == ecs::NULL_ENTITY;
		if (fresh) {
			if (pool.Fields >= room) {
				static std::atomic<bool> warned{false};
				if (!warned.exchange(true))
					ENGINE_WARN(
						"vegetation: a world's layers fill {} fields; the plants past them are not drawn",
						room
					);
				return false;
			}
			field = store.CreateInstance(ClassOf("VegetationField"));
			if (field == ecs::NULL_ENTITY) return false;
			++pool.Fields;
			store.Set(field, VegetationRow{layer, 0});
			store.Set(field, scene::Transform{core::CFrame(frame)});
		}
		const bool held = scene::SetFoliageBatches(store, field, std::move(batches));
		// Last, so nothing is ever in the world half described.
		if (fresh) store.SetParent(field, layer);
		return held;
	}

	ecs::Entity
	PublishTrunk(ecs::Store &store, ecs::Entity layer, const PlantInstance &plant, const Trunk &trunk) {
		scene::PartDesc desc;
		desc.Class = ClassOf("VegetationTrunk");
		desc.Shape = scene::ShapeKind::Cylinder;
		desc.Size = {trunk.Radius * 2.0f, trunk.Height, trunk.Radius * 2.0f};
		desc.Frame = FrameOf(plant);
		desc.Frame.Position = plant.Position + plant.Up * (trunk.Height * 0.5f);
		const ecs::Entity part = scene::MakePart(store, desc);
		if (part == ecs::NULL_ENTITY) return part;
		if (scene::Visual *visual = store.GetMutable<scene::Visual>(part)) {
			visual->Transparency = 1.0f;
			visual->CastShadow = false;
		}
		store.Set(part, VegetationRow{layer, plant.Key});
		store.SetParent(part, layer);
		return part;
	}
}
