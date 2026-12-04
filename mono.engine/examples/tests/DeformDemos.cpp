// The deformable-body demos load, tick and simulate: Cloth.luau and
// ClothLab.luau build lattices that step, SoftBodies.luau builds soft copies
// that step, Contact.luau twists, piles, tears and spins them, and
// Rigging.luau's arm, track and tracker work through a heartbeat.
// MeshSoftBodies.luau dents its soft primitives, MeshCloths.luau holds its
// pinned cloth in place, SoftTissues.luau's lumps lag a dash and settle, and
// SpringBones.luau's chains swing and skin their tube. Each scene is stepped
// by the deform runtime as the client would.

#include <engine/core/Paths.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.examples.deformdemos")
TEST_DEPENDS("engine.examples.scene")

using namespace engine;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = core::Paths::Assets();
		StagedAssets() {
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
		}
		~StagedAssets() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	// Loads `name`, then runs `ticks` heartbeats with cloth and soft bodies
	// (and bone controllers, with `bones`) stepped and drawn as a client would.
	void Run(ecs::Store &store, ecs::Scheduler &systems, const char *name, int ticks, bool bones = false) {
		std::string error;
		const bool loaded = examples::LoadScene(store, systems, examples::ExamplePath(name), error);
		INFO(error);
		REQUIRE(loaded);
		deform::RegisterClothSystem(systems, true);
		deform::RegisterSoftBodySystem(systems, true);
		if (bones) scene::RegisterBoneControllerSystem(systems);
		for (int i = 0; i < ticks; ++i)
			systems.Tick(store, 1.0f / 60.0f);
	}

	void Tick(ecs::Store &store, ecs::Scheduler &systems, int ticks) {
		for (int i = 0; i < ticks; ++i)
			systems.Tick(store, 1.0f / 60.0f);
	}

	// Checks every `T` body has stepped to finite deformed vertices, and
	// returns how many there are.
	template <typename T> size_t FiniteBodies(ecs::Store &store) {
		size_t count = 0;
		store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
			if (store.Get<T>(e) == nullptr) return;
			++count;
			const auto vertices = deform::DeformedVertices(store, e);
			REQUIRE(vertices);
			REQUIRE_FALSE(vertices->empty());
			for (const core::Vector3 &v : *vertices)
				REQUIRE(std::isfinite(v.X + v.Y + v.Z));
		});
		return count;
	}

	// The largest displacement of any `T` body's vertex.
	template <typename T> float MostDisplaced(ecs::Store &store) {
		float most = 0.0f;
		store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
			if (store.Get<T>(e) == nullptr) return;
			if (const auto moved = deform::Displacements(store, e))
				for (const float d : *moved)
					most = std::max(most, d);
		});
		return most;
	}

	size_t Count(ecs::Store &store, auto &&has) {
		size_t count = 0;
		store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) { count += has(e) ? 1 : 0; });
		return count;
	}
}

TEST_CASE("the cloth demo's lattices simulate and draw", "[examples][deform]") {
	const StagedAssets assets;
	ecs::Store store("cloth.demo");
	ecs::Scheduler systems;
	Run(store, systems, "Cloth.luau", 30);
	size_t lattices = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::ClothLattice>(e) == nullptr) return;
		++lattices;
		const auto particles = deform::ParticlesOf(store, e);
		REQUIRE(particles);
		for (const core::Vector3 &p : particles->Positions)
			REQUIRE(std::isfinite(p.X + p.Y + p.Z));
		CHECK_FALSE(store.Get<scene::EditableMesh>(e)->Positions.empty());
	});
	CHECK(lattices == 5);
	// The cape: a MeshCloth drawing a split copy of the plane.
	size_t capes = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::MeshCloth>(e) == nullptr) return;
		++capes;
		CHECK(store.Get<scene::EditableMesh>(e)->Indices.size() == 2 * 256 * 3);
		// Its pinned edge stays at the top: some vertex is still near y = 9.
		const auto vertices = deform::DeformedVertices(store, e);
		REQUIRE(vertices);
		float highest = -1e9f;
		for (const core::Vector3 &p : *vertices)
			highest = std::max(highest, p.Y);
		CHECK(highest > 8.9f);
	});
	CHECK(capes == 1);
}

TEST_CASE("the cloth lab's five sheets hold together under their stresses", "[examples][deform]") {
	const StagedAssets assets;
	ecs::Store store("clothlab.demo");
	ecs::Scheduler systems;
	Run(store, systems, "ClothLab.luau", 180);
	CHECK(Count(store, [&](ecs::Entity e) { return store.Get<scene::ClothLattice>(e) != nullptr; }) == 5);
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::ClothLattice>(e) == nullptr) return;
		const auto particles = deform::ParticlesOf(store, e);
		REQUIRE(particles);
		// A corner held by one pinned particle concentrates the load there, so
		// the bound is "nothing blew up", not "nothing stretched".
		const float rest = 4.0f / 23.0f;
		for (uint32_t r = 0; r < particles->Rows; ++r) {
			for (uint32_t c = 0; c + 1 < particles->Columns; ++c) {
				const core::Vector3 d = particles->Positions[r * particles->Columns + c + 1] -
										particles->Positions[r * particles->Columns + c];
				REQUIRE(std::isfinite(d.X + d.Y + d.Z));
				REQUIRE(std::sqrt(d.MagnitudeSquared()) < rest * 2.5f);
			}
		}
	});
}

TEST_CASE("the soft body demo's bodies simulate and hide their rest meshes", "[examples][deform]") {
	const StagedAssets assets;
	ecs::Store store("softbody.demo");
	ecs::Scheduler systems;
	Run(store, systems, "SoftBodies.luau", 60);
	size_t bodies = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::SoftBody>(e) == nullptr) return;
		++bodies;
		const auto vertices = deform::DeformedVertices(store, e);
		REQUIRE(vertices);
		CHECK(vertices->size() > 100);
	});
	CHECK(bodies == 3);
	// The block, the ball and the pillow, each drawn as a split copy.
	size_t meshBodies = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::MeshSoftBody>(e) == nullptr) return;
		++meshBodies;
		CHECK(deform::DeformedVertices(store, e));
		CHECK_FALSE(store.Get<scene::EditableMesh>(e)->Indices.empty());
	});
	CHECK(meshBodies == 3);
	size_t tissues = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::SoftTissue>(e) == nullptr) return;
		++tissues;
		CHECK(deform::DeformedVertices(store, e));
	});
	CHECK(tissues == 1);
}

TEST_CASE("the rigging demo's arm, track and tracker run", "[examples][deform]") {
	const StagedAssets assets;
	ecs::Store store("rigging.demo");
	ecs::Scheduler systems;
	Run(store, systems, "Rigging.luau", 30);
	// The arm's IK chain and the tail's spring chain.
	CHECK(Count(store, [&](ecs::Entity e) { return store.Get<scene::IKHierarchyChain>(e) != nullptr; }) == 2);
	CHECK(Count(store, [&](ecs::Entity e) { return store.Get<scene::SpringBoneChain>(e) != nullptr; }) == 1);
	size_t valid = 0;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::TrackedTriangle>(e)) valid += scene::EvaluateTracked(store, e) ? 1 : 0;
	});
	CHECK(valid == 24);
}

TEST_CASE(
	"the contact demo twists, piles and spins without blowing up, and its sheet tears", "[examples][deform]"
) {
	const StagedAssets assets;
	ecs::Store store("contact.demo");
	ecs::Scheduler systems;
	// Ten seconds: the tear's corners finish parting at eight.
	Run(store, systems, "Contact.luau", 600);
	size_t lattices = 0;
	bool tornOpen = false;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		const scene::ClothLattice *lattice = store.Get<scene::ClothLattice>(e);
		if (lattice == nullptr) return;
		++lattices;
		const auto particles = deform::ParticlesOf(store, e);
		REQUIRE(particles);
		for (const core::Vector3 &p : particles->Positions) {
			REQUIRE(std::isfinite(p.X + p.Y + p.Z));
			REQUIRE(std::abs(p.X) + std::abs(p.Y) + std::abs(p.Z) < 200.0f);
		}
		if (lattice->TearStretch > 0.0f) {
			// Some row link has opened far past its rest spacing.
			const float rest = lattice->Width / float(particles->Columns - 1);
			for (uint32_t r = 0; r < particles->Rows; ++r)
				for (uint32_t c = 0; c + 1 < particles->Columns; ++c) {
					const core::Vector3 d = particles->Positions[r * particles->Columns + c + 1] -
											particles->Positions[r * particles->Columns + c];
					tornOpen = tornOpen || std::sqrt(d.MagnitudeSquared()) > rest * 3.0f;
				}
		}
	});
	// The bow tie, the ribbon, six pile layers and the torn sheet.
	CHECK(lattices == 9);
	CHECK(tornOpen);
	CHECK(Count(store, [&](ecs::Entity e) { return store.Get<scene::SoftBody>(e) != nullptr; }) == 2);
}

TEST_CASE("the mesh soft body demo's primitives step and dent under their presses", "[examples][deform]") {
	const StagedAssets assets;
	ecs::Store store("meshsoftbody.demo");
	ecs::Scheduler systems;
	// A second and a half: the first press is down in its block.
	Run(store, systems, "MeshSoftBodies.luau", 90);
	// Block, sphere, cylinder, wedge, foam, vase and the tearing ball.
	CHECK(FiniteBodies<scene::MeshSoftBody>(store) == 7);
	CHECK(MostDisplaced<scene::MeshSoftBody>(store) > 0.1f);
}

TEST_CASE("the mesh cloth demo's cloth hangs and its pinned vertices stay put", "[examples][deform]") {
	const StagedAssets assets;
	ecs::Store store("meshcloth.demo");
	ecs::Scheduler systems;
	Run(store, systems, "MeshCloths.luau", 1);
	// Each cloth's vertices inside one of its pins, and where they started.
	std::vector<std::pair<ecs::Entity, std::vector<std::pair<size_t, core::Vector3>>>> held;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		if (store.Get<scene::MeshCloth>(e) == nullptr) return;
		const auto vertices = deform::DeformedVertices(store, e);
		REQUIRE(vertices);
		const core::CFrame frame = store.Get<scene::Transform>(store.ParentOf(e))->Frame;
		std::vector<std::pair<size_t, core::Vector3>> inside;
		store.EachChild(e, [&](ecs::Entity c) {
			const scene::ClothPin *pin = store.Get<scene::ClothPin>(c);
			if (pin == nullptr) return;
			const core::Vector3 centre = frame.PointToWorldSpace(pin->Center);
			for (size_t v = 0; v < vertices->size(); ++v)
				if (std::sqrt(((*vertices)[v] - centre).MagnitudeSquared()) <= pin->Radius)
					inside.push_back({v, (*vertices)[v]});
		});
		if (!inside.empty()) held.push_back({e, std::move(inside)});
	});
	// The flag and the sleeve are pinned; the sheet is grabbed by script.
	CHECK(held.size() == 2);
	Tick(store, systems, 179);
	CHECK(FiniteBodies<scene::MeshCloth>(store) == 3);
	// The free cloth has fallen and blown well away from where it started.
	CHECK(MostDisplaced<scene::MeshCloth>(store) > 0.5f);
	for (const auto &[cloth, inside] : held) {
		const auto vertices = deform::DeformedVertices(store, cloth);
		REQUIRE(vertices);
		for (const auto &[v, start] : inside)
			CHECK(std::sqrt(((*vertices)[v] - start).MagnitudeSquared()) < 0.05f);
	}
}

TEST_CASE("the soft tissue demo's lumps lag a dash and settle after it", "[examples][deform]") {
	const StagedAssets assets;
	ecs::Store store("softtissue.demo");
	ecs::Scheduler systems;
	// Just after the dash stops, the regions are still swinging.
	Run(store, systems, "SoftTissues.luau", 54);
	CHECK(FiniteBodies<scene::SoftTissue>(store) == 3);
	const float dashing = MostDisplaced<scene::SoftTissue>(store);
	CHECK(dashing > 0.1f);
	// Three seconds after the stop, still for the rest of the beat.
	Tick(store, systems, 180);
	CHECK(FiniteBodies<scene::SoftTissue>(store) == 3);
	CHECK(MostDisplaced<scene::SoftTissue>(store) < dashing / 4.0f);
}

TEST_CASE("the spring bone demo's chains swing and skin their tube off its rest", "[examples][deform]") {
	const StagedAssets assets;
	ecs::Store store("springbone.demo");
	ecs::Scheduler systems;
	Run(store, systems, "SpringBones.luau", 90, true);
	CHECK(Count(store, [&](ecs::Entity e) { return store.Get<scene::SpringBoneChain>(e) != nullptr; }) == 3);
	// The tail's tube: at rest every vertex is 0.35 from the chain's line, so
	// a vertex well off that radius has been skinned onto a bent chain.
	size_t skins = 0;
	float bent = 0.0f;
	store.EachDescendant(scene::WorkspaceOf(store), [&](ecs::Entity e) {
		const scene::SpringBoneChain *spring = store.Get<scene::SpringBoneChain>(e);
		if (spring == nullptr || spring->SkinMesh == ecs::NULL_ENTITY) return;
		++skins;
		store.EachChild(spring->SkinMesh, [&](ecs::Entity c) {
			const scene::EditableMesh *mesh = store.Get<scene::EditableMesh>(c);
			if (mesh == nullptr) return;
			REQUIRE_FALSE(mesh->Positions.empty());
			for (const core::Vector3 &p : mesh->Positions) {
				REQUIRE(std::isfinite(p.X + p.Y + p.Z));
				bent = std::max(bent, std::abs(std::sqrt(p.X * p.X + p.Z * p.Z) - 0.35f));
			}
		});
	});
	CHECK(skins == 1);
	CHECK(bent > 0.1f);
}
