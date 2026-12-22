#include "Publisher.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/vegetation/Authoring.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <algorithm>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// One triangle too small to see: what a pooled mesh holds, because the
		// renderer draws a stand-in for a mesh with none.
		FittedMesh Nothing() {
			scene::EditableMeshGeometry geometry;
			geometry.Positions = {{0.0f, 0.0f, 0.0f}, {1e-4f, 0.0f, 0.0f}, {0.0f, 0.0f, 1e-4f}};
			geometry.Normals.assign(3, {0.0f, 1.0f, 0.0f});
			geometry.UVs.assign(3, {});
			geometry.Colours.assign(3, {1.0f, 1.0f, 1.0f});
			geometry.Alphas.assign(3, 0.0f);
			geometry.Indices = {0, 2, 1};
			return {scene::PrepareEditableMesh(std::move(geometry)), {}, {0.01f, 0.01f, 0.01f}};
		}

		// A drawn part with no collider.
		ecs::Entity MakeDrawn(ecs::Store &store, ecs::Entity layer, uint64_t key, bool shadow) {
			scene::PartDesc desc;
			desc.Class = ClassOf("VegetationPlant");
			desc.Shape = scene::ShapeKind::Mesh;
			const ecs::Entity part = scene::MakePart(store, desc);
			if (part == ecs::NULL_ENTITY) return part;
			// Trunks are colliders of their own; leaves stop nothing.
			store.Remove<scene::Collider>(part);
			store.Set(part, VegetationRow{layer, key});
			if (scene::Visual *visual = store.GetMutable<scene::Visual>(part)) visual->CastShadow = shadow;
			return part;
		}

		void
		Stand(ecs::Store &store, ecs::Entity part, const core::CFrame &frame, const Vector3 &halfExtent) {
			store.Set(part, scene::Transform{frame});
			store.Set(part, scene::Bounds{halfExtent});
		}
	}

	ecs::ClassId ClassOf(std::string_view name) {
		return ecs::Classes::Find(core::Name(name));
	}

	bool RefillMesh(ecs::Store &store, ecs::Entity holder, FittedMesh mesh) {
		const auto *held = store.Get<scene::EditableMesh>(holder);
		if (held == nullptr) return false;
		// First, because the renderer reads it when the revision moves.
		store.Set(holder, scene::EditableMeshFit{mesh.HalfExtent * -1.0f, mesh.HalfExtent});
		const scene::EditableMeshCommit done =
			scene::CommitEditableMesh(store, holder, std::move(mesh.Prepared), held->Revision);
		return done == scene::EditableMeshCommit::Applied || done == scene::EditableMeshCommit::Unchanged;
	}

	ecs::Entity TakeMesh(ecs::Store &store, MeshPool &pool, ecs::Entity layer, FittedMesh mesh) {
		ecs::Entity holder = ecs::NULL_ENTITY;
		while (holder == ecs::NULL_ENTITY && !pool.Free.empty()) {
			holder = pool.Free.back();
			pool.Free.pop_back();
			if (!store.Alive(holder)) holder = ecs::NULL_ENTITY;
		}
		if (holder == ecs::NULL_ENTITY) holder = store.CreateInstance(ClassOf("VegetationMesh"));
		if (holder == ecs::NULL_ENTITY) return holder;
		store.Set(holder, VegetationRow{layer, 0});
		if (!RefillMesh(store, holder, std::move(mesh))) ReleaseMesh(store, pool, holder);
		return holder;
	}

	void ReleaseMesh(ecs::Store &store, MeshPool &pool, ecs::Entity &holder) {
		if (holder == ecs::NULL_ENTITY) return;
		if (store.Alive(holder)) {
			RefillMesh(store, holder, Nothing());
			pool.Free.push_back(holder);
		}
		holder = ecs::NULL_ENTITY;
	}

	bool PublishIndividual(
		ecs::Store &store,
		MeshPool &pool,
		ecs::Entity layer,
		std::array<FittedMesh, PLANT_LEVELS> meshes,
		IndividualMesh &out
	) {
		out = {};
		out.Centre = meshes[0].Centre;
		out.HalfExtent = meshes[0].HalfExtent;
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			out.Bytes += BytesOf(meshes[level].Prepared.Geometry);
			out.Triangles[level] = static_cast<float>(meshes[level].Prepared.Geometry.Indices.size() / 3);
			out.Meshes[level] = TakeMesh(store, pool, layer, std::move(meshes[level]));
			if (out.Meshes[level] == ecs::NULL_ENTITY) {
				ReleaseIndividual(store, pool, out);
				return false;
			}
			out.Names[level] = scene::EditableMeshContentName(store, out.Meshes[level]);
		}
		return true;
	}

	void ReleaseIndividual(ecs::Store &store, MeshPool &pool, IndividualMesh &individual) {
		for (ecs::Entity &mesh : individual.Meshes)
			ReleaseMesh(store, pool, mesh);
	}

	scene::MaterialRef LookOfPlants(float wind) {
		scene::MaterialRef look;
		look.Shader = core::Name(PLANT_SHADER);
		look.Parameters[0] = wind;
		look.ParameterMask = 1;
		return look;
	}

	core::Color3 NeutralTint() {
		return {PLANT_TINT, PLANT_TINT, PLANT_TINT};
	}

	void PublishMaterial(ecs::Store &store, ecs::Entity layer, float wind, ecs::Entity &material) {
		if (material != ecs::NULL_ENTITY && !store.Alive(material)) material = ecs::NULL_ENTITY;
		if (material == ecs::NULL_ENTITY) {
			material = store.CreateInstance(ClassOf("VegetationMaterial"));
			if (material == ecs::NULL_ENTITY) return;
			store.Set(material, VegetationRow{layer, 0});
			store.SetParent(material, layer);
		}
		store.Set(material, LookOfPlants(wind));
	}

	void PublishPlant(
		ecs::Store &store,
		ecs::Entity layer,
		ecs::Entity material,
		const PlantInstance &plant,
		const IndividualMesh &individual,
		float distance,
		ecs::Entity &part
	) {
		const bool fresh = part == ecs::NULL_ENTITY || !store.Alive(part);
		if (fresh) part = MakeDrawn(store, layer, plant.Key, true);
		if (part == ecs::NULL_ENTITY) return;
		core::CFrame frame = FrameOf(plant);
		frame.Position = frame.PointToWorldSpace(individual.Centre * plant.Scale);
		Stand(store, part, frame, individual.HalfExtent * plant.Scale);
		if (scene::Visual *visual = store.GetMutable<scene::Visual>(part)) {
			visual->Mesh = individual.Names[0];
			const auto stored = [](float value) { return std::clamp(value * PLANT_TINT, 0.0f, 1.0f); };
			visual->Tint = {stored(plant.Tint.R), stored(plant.Tint.G), stored(plant.Tint.B)};
		}
		scene::LODCustom levels;
		for (size_t level = 1; level < PLANT_LEVELS; ++level) {
			levels.Meshes[level - 1] = individual.Names[level];
			levels.Ratios[level - 1] = individual.Triangles[level] / std::max(individual.Triangles[0], 1.0f);
		}
		store.Set(part, levels);
		store.Set(part, scene::LODHider{distance});
		store.Set(part, scene::MaterialBinding{material});
		// Last, so nothing is ever in the world half described.
		if (fresh) store.SetParent(part, layer);
	}

	void PublishTile(
		ecs::Store &store,
		ecs::Entity layer,
		ecs::Entity material,
		ecs::Entity mesh,
		const Vector3 &centre,
		const Vector3 &halfExtent,
		float distance,
		ecs::Entity &part
	) {
		const bool fresh = part == ecs::NULL_ENTITY || !store.Alive(part);
		// Grass shadows cost a second pass over every blade and shade only grass;
		// occlusion baked into the vertices stands in for them.
		if (fresh) part = MakeDrawn(store, layer, 0, false);
		if (part == ecs::NULL_ENTITY) return;
		Stand(store, part, core::CFrame(centre), halfExtent);
		if (scene::Visual *visual = store.GetMutable<scene::Visual>(part)) {
			visual->Mesh = scene::EditableMeshContentName(store, mesh);
			visual->Tint = NeutralTint();
		}
		store.Set(part, scene::LODHider{distance});
		store.Set(part, scene::MaterialBinding{material});
		if (fresh) store.SetParent(part, layer);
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
