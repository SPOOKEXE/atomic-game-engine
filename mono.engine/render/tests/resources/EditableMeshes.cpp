// Host conversion and device upload checks for editable resource ownership.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "resources/EditableConversions.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/callback_sink.h>

#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.render.editablemeshes")
TEST_DEPENDS("engine.scene.editablemesh")

using Catch::Approx;
using engine::core::Color3;
using engine::core::Vector2;
using engine::core::Vector3;
using engine::scene::EditableMesh;

namespace {
	// Automatic levels build on a worker with no drain call, so the GPU case
	// polls once a millisecond. The cap only bounds a hung build; a loaded
	// machine may take seconds to schedule the worker.
	constexpr size_t BUILD_POLLS = 30000;
}

// One device walks every upload path in turn: each block uses its own store
// and owner, so none sees another's meshes.
TEST_CASE(
	"editable mesh uploads follow worlds, owners and automatic levels",
	"[render][gpu][editable-owner][editable-lod][.]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();

	// Studio's views have no content owner, and its editable meshes upload
	// under their world's name. The view's world is what finds them.
	{
		ecs::Store store("editable.view");
		const auto mesh = store.CreateInstance(scene::EditableMeshClass(), "mesh");
		REQUIRE(scene::AddVertex(store, mesh, {-1, -1, 0}));
		REQUIRE(scene::AddVertex(store, mesh, {1, -1, 0}));
		REQUIRE(scene::AddVertex(store, mesh, {0, 1, 0}));
		REQUIRE(scene::AddTriangle(store, mesh, 0, 1, 2));
		REQUIRE(scene::AddTriangle(store, mesh, 2, 1, 0));
		const core::Name world("editable.view-world");
		render::EditableMeshUploader uploader;
		REQUIRE(uploader.Refresh(store, fixture.Render, world) == 1);

		scene::DrawInstance row;
		row.Frame = core::CFrame(core::Vector3{0, 0, -4});
		row.Mesh = scene::EditableMeshContentName(store, mesh);
		const std::array<scene::DrawInstance, 1> rows{row};
		const render::SceneTarget target{64, 32};
		render::View view;
		view.Target = &target;
		view.World = 1;
		view.WorldName = world;
		view.Instances = rows;
		render::OverlayImage overlay;
		const auto trianglesFrom = [&](core::Name name) {
			view.WorldName = name;
			const std::array<render::View, 1> views{view};
			const render::FrameResult frame = fixture.Render.Render(views, overlay, nullptr, false);
			REQUIRE(frame.Submitted);
			return frame.Triangles;
		};
		CHECK(trianglesFrom(world) > 0);
		// Another world's view never reaches it, even though the name is the same.
		CHECK(trianglesFrom(core::Name("editable.other-world")) == 0);
	}

	// Ground that only stops things takes no room on the device until it is shown.
	{
		ecs::Store store("editable.ground");
		const auto ground = store.CreateInstance(scene::EditableMeshClass(), "ground");
		REQUIRE(scene::AddVertex(store, ground, {-1, 0, -1}));
		REQUIRE(scene::AddVertex(store, ground, {1, 0, -1}));
		REQUIRE(scene::AddVertex(store, ground, {0, 0, 1}));
		REQUIRE(scene::AddTriangle(store, ground, 0, 2, 1));
		store.Set(ground, scene::TerrainChunk{});
		scene::Visual visual;
		visual.Visible = false;
		store.Set(ground, visual);
		const core::Name owner("editable:ground"), name = scene::EditableMeshContentName(store, ground);
		render::EditableMeshUploader uploader;
		core::Vector3 extent;
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 0);
		CHECK_FALSE(fixture.Render.MeshExtentOf(name, extent, owner));
		visual.Visible = true;
		store.Set(ground, visual);
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 1);
		CHECK(fixture.Render.MeshExtentOf(name, extent, owner));
	}

	// A world whose meshes stand still is not walked again, whatever else moves, and
	// each way a mesh can change is still seen.
	{
		ecs::Store store("editable.still");
		store.Observe<scene::EditableMesh>();
		store.Observe<scene::Visual>();
		const core::Name owner("editable:still");
		render::EditableMeshUploader uploader;
		std::vector<ecs::Entity> meshes;
		for (int count = 0; count < 20; ++count) {
			const auto mesh = store.CreateInstance(scene::EditableMeshClass(), "still");
			REQUIRE(scene::AddVertex(store, mesh, {-1, 0, -1}));
			REQUIRE(scene::AddVertex(store, mesh, {1, 0, -1}));
			REQUIRE(scene::AddVertex(store, mesh, {0, float(count), 1}));
			REQUIRE(scene::AddTriangle(store, mesh, 0, 2, 1));
			meshes.push_back(mesh);
		}
		const auto still = [&] {
			CHECK(uploader.Refresh(store, fixture.Render, owner) == 0);
			CHECK(uploader.Looked() == 0);
		};
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 20);
		CHECK(uploader.Looked() == 20);
		still();
		store.ClearChanges();
		still();
		store.Set(store.Create(), scene::Visual{});
		still();
		// Cleared before anybody looked.
		REQUIRE(scene::AddVertex(store, meshes[3], {0, 0, 5}));
		store.ClearChanges();
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 1);
		still();
		// Ground nobody sees counts as done, until somebody sees it.
		scene::Visual visual;
		visual.Visible = false;
		const auto ground = store.CreateInstance(scene::EditableMeshClass(), "ground");
		REQUIRE(scene::AddVertex(store, ground, {-1, 0, -1}));
		REQUIRE(scene::AddVertex(store, ground, {1, 0, -1}));
		REQUIRE(scene::AddVertex(store, ground, {0, 0, 1}));
		REQUIRE(scene::AddTriangle(store, ground, 0, 2, 1));
		store.Set(ground, scene::TerrainChunk{});
		store.Set(ground, visual);
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 0);
		still();
		visual.Visible = true;
		store.Set(ground, visual);
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 1);
		still();
		// One that goes is let go two refreshes later, as without all this.
		const core::Name gone = scene::EditableMeshContentName(store, meshes[5]);
		core::Vector3 extent;
		store.DestroyInstance(meshes[5]);
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 0);
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 0);
		CHECK_FALSE(fixture.Render.MeshExtentOf(gone, extent, owner));
		still();
		// Another owner has seen none of them.
		CHECK(uploader.Refresh(store, fixture.Render, core::Name("editable:still-too")) == 20);
	}

	// A mesh leaves the device with its entity, unless something still draws it.
	{
		ecs::Store store("editable.gone");
		const core::Name owner("editable:gone");
		render::EditableMeshUploader uploader;
		const auto make = [&](const char *called) {
			const auto mesh = store.CreateInstance(scene::EditableMeshClass(), called);
			REQUIRE(scene::AddVertex(store, mesh, {-1, 0, -1}));
			REQUIRE(scene::AddVertex(store, mesh, {1, 0, -1}));
			REQUIRE(scene::AddVertex(store, mesh, {0, 0, 1}));
			REQUIRE(scene::AddTriangle(store, mesh, 0, 2, 1));
			return mesh;
		};
		const auto resident = [&](core::Name name) {
			core::Vector3 extent;
			return fixture.Render.MeshExtentOf(name, extent, owner);
		};
		const auto refresh = [&](int times) {
			for (int time = 0; time < times; ++time)
				(void)uploader.Refresh(store, fixture.Render, owner);
		};
		const auto left = make("left"), kept = make("kept"), plant = make("plant"), alone = make("alone");
		const core::Name leftName = scene::EditableMeshContentName(store, left),
						 keptName = scene::EditableMeshContentName(store, kept),
						 plantName = scene::EditableMeshContentName(store, plant),
						 aloneName = scene::EditableMeshContentName(store, alone);
		const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "part");
		scene::Visual visual;
		visual.Mesh = keptName;
		store.Set(part, visual);
		const ecs::Entity grower = store.Create();
		scene::FoliageSpecies species;
		species.Meshes[1] = plantName;
		store.Set(grower, species);
		refresh(1);
		REQUIRE(resident(leftName));
		REQUIRE(resident(aloneName));

		// Held by a script with no parent, and drawn by nobody: it is still there.
		REQUIRE(store.SetParent(alone, ecs::NULL_ENTITY));
		store.DestroyInstance(left);
		store.DestroyInstance(kept);
		store.DestroyInstance(plant);
		refresh(1);
		// The view of that frame may have been collected before.
		CHECK(resident(leftName));
		refresh(3);
		CHECK_FALSE(resident(leftName));
		CHECK(resident(keptName));
		CHECK(resident(plantName));
		CHECK(resident(aloneName));

		// The last row that draws one takes it along, whichever kind of row it is.
		visual.Mesh = aloneName;
		store.Set(part, visual);
		refresh(2);
		CHECK_FALSE(resident(keptName));
		CHECK(resident(plantName));
		species.Meshes[1] = {};
		store.Set(grower, species);
		refresh(2);
		CHECK_FALSE(resident(plantName));

		// Given up and taken up by a part in one frame, it never leaves.
		const auto late = make("late");
		const core::Name lateName = scene::EditableMeshContentName(store, late);
		refresh(1);
		store.DestroyInstance(late);
		visual.Mesh = lateName;
		store.Set(part, visual);
		refresh(4);
		CHECK(resident(lateName));
		CHECK(resident(aloneName));
		// And the renderer takes a name back in the frame it let it go.
		assets::MeshData again = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
		REQUIRE(fixture.Render.DropMesh(lateName, owner));
		REQUIRE(fixture.Render.AddMesh(lateName, again, owner));
		CHECK(resident(lateName));

		// Travelling: what comes in takes the place of what went.
		const size_t before = render::RendererAccess::State(fixture.Render)->Meshes.Count();
		std::vector<ecs::Entity> chunks;
		for (int step = 0; step < 40; ++step) {
			chunks.push_back(make("chunk"));
			if (chunks.size() > 4) {
				store.DestroyInstance(chunks.front());
				chunks.erase(chunks.begin());
			}
			refresh(1);
		}
		CHECK(render::RendererAccess::State(fixture.Render)->Meshes.Count() <= before + 6);
	}

	// Two stores whose entity handles collide upload under their own owners.
	{
		ecs::Store first("editable.first"), second("editable.second");
		const auto firstMesh = first.CreateInstance(scene::EditableMeshClass(), "mesh");
		const auto secondMesh = second.CreateInstance(scene::EditableMeshClass(), "mesh");
		REQUIRE(firstMesh == secondMesh);
		const auto triangle = [](ecs::Store &store, ecs::Entity mesh, float size) {
			REQUIRE(scene::AddVertex(store, mesh, {0, 0, 0}));
			REQUIRE(scene::AddVertex(store, mesh, {size, 0, 0}));
			REQUIRE(scene::AddVertex(store, mesh, {0, size, 0}));
			REQUIRE(scene::AddTriangle(store, mesh, 0, 1, 2));
		};
		triangle(first, firstMesh, 2);
		triangle(second, secondMesh, 4);
		const core::Name firstOwner("editable:first"), secondOwner("editable:second");
		const auto name = scene::EditableMeshContentName(first, firstMesh);
		CHECK(name == scene::EditableMeshContentName(second, secondMesh));
		render::EditableMeshUploader uploader;
		CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
		CHECK(uploader.Refresh(second, fixture.Render, secondOwner) == 1);
		CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 0);
		CHECK(uploader.Refresh(second, fixture.Render, secondOwner) == 0);
		scene::EditablePacking packing;
		packing.Attributes = static_cast<uint8_t>(scene::EditablePackingAttribute::Position);
		packing.Format = scene::EditablePackingFormat::Unsigned8;
		REQUIRE(scene::SetEditableMeshPacking(first, firstMesh, packing));
		CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
		auto *heldPacking = first.GetMutable<scene::EditableMesh>(firstMesh);
		REQUIRE(heldPacking != nullptr);
		const uint32_t meshRevision = heldPacking->Revision;
		heldPacking->Packing.Maximum = 2.0f;
		heldPacking->Packing.Revision++;
		CHECK(heldPacking->Revision == meshRevision);
		CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
		core::Vector3 extent;
		REQUIRE(fixture.Render.MeshExtentOf(name, extent, firstOwner));
		CHECK(extent.X == Approx(1));
		REQUIRE(fixture.Render.MeshExtentOf(name, extent, secondOwner));
		CHECK(extent.X == Approx(2));
		CHECK_FALSE(fixture.Render.MeshExtentOf(name, extent));
		uploader.ForgetWorld(first.Identity());
		CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
		CHECK(uploader.Refresh(second, fixture.Render, secondOwner) == 0);
		fixture.Render.DropContentOwner(firstOwner);
		uploader.ForgetOwner(firstOwner);
		CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
		CHECK(uploader.Refresh(second, fixture.Render, secondOwner) == 0);
		CHECK(uploader.Refresh(first, fixture.Render, core::Name("editable:rebound")) == 1);
		CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 0);
	}

	// An upload also publishes the automatic decimated ladder.
	{
		ecs::Store store("editable.lod");
		const ecs::Entity mesh = store.CreateInstance(scene::EditableMeshClass(), "mesh");
		for (uint32_t y = 0; y <= 4; y++) {
			for (uint32_t x = 0; x <= 4; x++) {
				REQUIRE(scene::AddVertex(store, mesh, {float(x), 0.0f, float(y)}));
			}
		}
		for (uint32_t y = 0; y < 4; y++) {
			for (uint32_t x = 0; x < 4; x++) {
				const uint32_t a = y * 5 + x;
				REQUIRE(scene::AddTriangle(store, mesh, a, a + 1, a + 5));
				REQUIRE(scene::AddTriangle(store, mesh, a + 1, a + 6, a + 5));
			}
		}
		const core::Name base = scene::EditableMeshContentName(store, mesh);
		const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "part");
		scene::Visual visual;
		visual.Mesh = base;
		store.Set(part, visual);
		scene::LODAuto policy;
		policy.Levels = 3;
		policy.Ratios[0] = 0.5f;
		policy.Ratios[1] = 0.25f;
		store.Set(part, policy);
		const core::Name owner("editable-lod-owner");
		render::EditableMeshUploader uploader;
		CHECK(uploader.RefreshLods(store, fixture.Render, owner) == 0);
		CHECK(scene::TrianglesOf(store, base) == 0);
		const core::Name first = scene::AutoMeshLodArtifactName(base, 1, 0.5f);
		const core::Name second = scene::AutoMeshLodArtifactName(base, 2, 0.25f);
		size_t initialUploads = 0;
		for (size_t attempt = 0; attempt < BUILD_POLLS && scene::TrianglesOf(store, second) == 0; attempt++) {
			initialUploads += uploader.Refresh(store, fixture.Render, owner);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(initialUploads == 3);
		CHECK(scene::TrianglesOf(store, base) == 32);
		CHECK(scene::TrianglesOf(store, first) < 32);
		CHECK(scene::TrianglesOf(store, second) <= scene::TrianglesOf(store, first));

		const float editedRatio = 0.4f;
		REQUIRE(store.SetProperty(part, core::Name("AutoLod1Ratio"), &editedRatio, sizeof(editedRatio)));
		const core::Name replacement = scene::AutoMeshLodArtifactName(base, 1, editedRatio);
		for (size_t attempt = 0; attempt < BUILD_POLLS && scene::TrianglesOf(store, replacement) == 0;
			 attempt++) {
			(void)uploader.Refresh(store, fixture.Render, owner);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(scene::TrianglesOf(store, replacement) > scene::TrianglesOf(store, first));
		CHECK(scene::TrianglesOf(store, first) == 0);

		REQUIRE(scene::AddTriangle(store, mesh, 0, 1, 5));
		size_t geometryUploads = 0;
		for (size_t attempt = 0; attempt < BUILD_POLLS && geometryUploads < 3; attempt++) {
			geometryUploads += uploader.Refresh(store, fixture.Render, owner);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(geometryUploads == 3);
		CHECK(scene::TrianglesOf(store, base) == 33);
	}

	// A stream edit patches the resident mesh and its levels without a rebuild.
	{
		ecs::Store store("editable.stream");
		const ecs::Entity mesh = store.CreateInstance(scene::EditableMeshClass(), "mesh");
		for (uint32_t y = 0; y <= 8; y++)
			for (uint32_t x = 0; x <= 8; x++)
				REQUIRE(scene::AddVertex(store, mesh, {float(x), 0.0f, float(y)}));
		for (uint32_t y = 0; y < 8; y++)
			for (uint32_t x = 0; x < 8; x++) {
				const uint32_t a = y * 9 + x;
				REQUIRE(scene::AddTriangle(store, mesh, a, a + 9, a + 1));
				REQUIRE(scene::AddTriangle(store, mesh, a + 1, a + 9, a + 10));
			}
		const core::Name base = scene::EditableMeshContentName(store, mesh);
		const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "part");
		scene::Visual visual;
		visual.Mesh = base;
		store.Set(part, visual);
		scene::LODAuto policy;
		policy.Levels = 2;
		policy.Ratios[0] = 0.5f;
		store.Set(part, policy);
		const core::Name owner("editable-stream-owner");
		const core::Name level = scene::AutoMeshLodArtifactName(base, 1, 0.5f);
		render::EditableMeshUploader uploader;
		for (size_t attempt = 0; attempt < BUILD_POLLS && scene::TrianglesOf(store, level) == 0; attempt++) {
			(void)uploader.Refresh(store, fixture.Render, owner);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		const uint32_t levelTriangles = scene::TrianglesOf(store, level);
		REQUIRE(levelTriangles > 0);
		const uint64_t baseRevision = fixture.Render.MeshRevision(base, owner);

		// Lift every vertex: a pure position stream edit.
		std::vector<float> lifted;
		for (const core::Vector3 &position : store.Get<scene::EditableMesh>(mesh)->Positions)
			lifted.insert(lifted.end(), {position.X, position.X * 0.5f, position.Z});
		REQUIRE(
			scene::SetEditableVertexStream(
				store, mesh, scene::EditableVertexStream::Position, std::as_bytes(std::span(lifted))
			)
		);
		REQUIRE(scene::RecalculateEditableMeshNormals(store, mesh));

		// The base and its level are patched in this call, not queued for a build.
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 2);
		CHECK(fixture.Render.MeshRevision(base, owner) > baseRevision);
		CHECK(scene::TrianglesOf(store, level) == levelTriangles);
		core::Vector3 extent;
		REQUIRE(fixture.Render.MeshExtentOf(base, extent, owner));
		CHECK(extent.Y == Approx(2.0f));
		REQUIRE(fixture.Render.MeshExtentOf(level, extent, owner));
		CHECK(extent.Y == Approx(2.0f));
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 0);

		// A structural edit still rebuilds the ladder.
		REQUIRE(scene::AddTriangle(store, mesh, 0, 9, 1));
		size_t rebuilt = 0;
		for (size_t attempt = 0; attempt < BUILD_POLLS && rebuilt < 2; attempt++) {
			rebuilt += uploader.Refresh(store, fixture.Render, owner);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(rebuilt == 2);
	}
}

TEST_CASE("an editable mesh converts to MeshData once it has a triangle", "[render][editablemeshes]") {
	// An empty mesh, and the vertices-only state `Instance.new("EditableMesh")`
	// produces, are unfinished rather than broken: empty and invalid.
	const engine::assets::MeshData empty = engine::render::BuildMeshData(EditableMesh{});
	CHECK(empty.Vertices.empty());
	CHECK(empty.Indices.empty());
	CHECK(empty.Submeshes.empty());
	CHECK_FALSE(empty.IsValid());
	EditableMesh started;
	started.Positions.push_back(Vector3{0.0f, 0.0f, 0.0f});
	started.Normals.push_back(Vector3{0.0f, 1.0f, 0.0f});
	started.UVs.push_back(Vector2{});
	started.Colours.push_back(Color3{1.0f, 1.0f, 1.0f});
	started.Alphas.push_back(0.0f);
	CHECK_FALSE(engine::render::BuildMeshData(started).IsValid());

	// A triangle converts position, normal and UV without touching them.
	EditableMesh mesh;
	mesh.Positions = {
		Vector3{0.0f, 0.0f, 0.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 1.0f, 0.0f},
	};
	mesh.Normals.assign(3, Vector3{0.0f, 0.0f, 1.0f});
	mesh.UVs = {Vector2{0.0f, 0.0f}, Vector2{1.0f, 0.0f}, Vector2{0.0f, 1.0f}};
	mesh.Colours.assign(3, Color3{1.0f, 1.0f, 1.0f});
	mesh.Alphas = {0.0f, 0.0f, 0.0f};
	mesh.Indices = {0, 1, 2};
	const engine::assets::MeshData built = engine::render::BuildMeshData(mesh);
	REQUIRE(built.IsValid());
	REQUIRE(built.Vertices.size() == 3);
	CHECK(built.Vertices[1].Position[0] == Approx(1.0f));
	CHECK(built.Vertices[2].Position[1] == Approx(1.0f));
	CHECK(built.Vertices[0].Normal[2] == Approx(1.0f));
	CHECK(built.Vertices[1].TexCoord[0] == Approx(1.0f));
	REQUIRE(built.Indices.size() == 3);
	CHECK(built.Indices[0] == 0);
	CHECK(built.Indices[2] == 2);

	// A split collision cell holds only positions and indices; the converter
	// gives it default normals and UVs rather than reading past their end.
	EditableMesh bare;
	bare.Positions = mesh.Positions;
	bare.Indices = {0, 1, 2};
	const engine::assets::MeshData defaulted = engine::render::BuildMeshData(bare);
	REQUIRE(defaulted.Vertices.size() == 3);
	CHECK(defaulted.Vertices[2].Normal[1] == Approx(1.0f));
	CHECK(defaulted.Vertices[2].TexCoord[0] == Approx(0.0f));
}

TEST_CASE("face colours become flat submesh runs", "[render][editablemeshes]") {
	// `assets::MeshVertex` carries no colour, so a second face colour can only
	// live in a second submesh run; averaging every face into one run is what
	// makes a coloured terrain read as uniform mud.
	EditableMesh one;
	one.Positions = {Vector3{}, Vector3{1.0f, 0.0f, 0.0f}, Vector3{0.0f, 1.0f, 0.0f}};
	one.Normals.assign(3, Vector3{0.0f, 1.0f, 0.0f});
	one.UVs.assign(3, Vector2{});
	one.Colours = {
		Color3{1.0f, 0.0f, 0.0f},
		Color3{0.0f, 1.0f, 0.0f},
		Color3{0.0f, 0.0f, 1.0f},
	};
	one.Alphas = {0.0f, 0.3f, 0.6f};
	one.Indices = {0, 1, 2};
	const engine::assets::MeshData averaged = engine::render::BuildMeshData(one);
	REQUIRE(averaged.Submeshes.size() == 1);
	const engine::assets::Submesh &submesh = averaged.Submeshes.front();
	CHECK(submesh.BaseColour[0] == Approx(1.0f / 3.0f));
	CHECK(submesh.BaseColour[1] == Approx(1.0f / 3.0f));
	CHECK(submesh.BaseColour[2] == Approx(1.0f / 3.0f));
	// Alpha is carried as one minus the average, matching `Visual::
	// Transparency`'s sense rather than an opacity's.
	CHECK(submesh.BaseColour[3] == Approx(1.0f - 0.3f));
	CHECK(submesh.IndexCount == 3);

	// Two triangles sharing no vertex, so each face's three corners agree and
	// the average is exact.
	EditableMesh mesh;
	mesh.Positions = {
		Vector3{},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 0.0f, 1.0f},
		Vector3{4.0f, 0.0f, 0.0f},
		Vector3{5.0f, 0.0f, 0.0f},
		Vector3{4.0f, 0.0f, 1.0f},
	};
	mesh.Normals.assign(6, Vector3{0.0f, 1.0f, 0.0f});
	mesh.UVs.assign(6, Vector2{});
	mesh.Colours.assign(3, Color3{1.0f, 0.0f, 0.0f});
	mesh.Colours.resize(6, Color3{0.0f, 0.0f, 1.0f});
	mesh.Alphas.assign(6, 0.0f);
	mesh.Indices = {0, 1, 2, 3, 4, 5};
	const engine::assets::MeshData built = engine::render::BuildMeshData(mesh);
	REQUIRE(built.IsValid());
	REQUIRE(built.Submeshes.size() == 2);
	// First-appearance order, so a second conversion of the same mesh produces
	// the same file.
	CHECK(built.Submeshes[0].BaseColour[0] == Approx(1.0f));
	CHECK(built.Submeshes[0].BaseColour[2] == Approx(0.0f));
	CHECK(built.Submeshes[1].BaseColour[0] == Approx(0.0f));
	CHECK(built.Submeshes[1].BaseColour[2] == Approx(1.0f));
	// Contiguous and covering, which is what a run means.
	CHECK(built.Submeshes[0].FirstIndex == 0);
	CHECK(built.Submeshes[0].IndexCount == 3);
	CHECK(built.Submeshes[1].FirstIndex == 3);
	CHECK(built.Submeshes[1].IndexCount == 3);
	CHECK(built.Indices.size() == 6);
	// The vertices bring their own colours too, as the mesh is opaque and has two.
	const auto paintOf = [](const engine::assets::MeshData &data) {
		return data.Attributes[engine::assets::MeshData::PAINT];
	};
	REQUIRE(paintOf(built).size() == 6);
	CHECK(paintOf(built)[2] == std::array{1.0f, 0.0f, 0.0f, 1.0f});
	CHECK(paintOf(built)[3] == std::array{0.0f, 0.0f, 1.0f, 1.0f});
	CHECK(engine::render::DeriveMesh(built).Clusters.size() == 1);
	EditableMesh clear = mesh;
	clear.Alphas.assign(6, 0.5f);
	CHECK(paintOf(engine::render::BuildMeshData(clear)).empty());
	EditableMesh packed = mesh;
	packed.Packing.Attributes = static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Position);
	packed.Packing.Format = engine::scene::EditablePackingFormat::Unsigned16;
	REQUIRE(packed.Packing.Enabled());
	CHECK(paintOf(engine::render::BuildMeshData(packed)).empty());

	// Two colours a display cannot tell apart do not cost two draw runs.
	mesh.Colours.assign(3, Color3{0.5f, 0.5f, 0.5f});
	mesh.Colours.resize(6, Color3{0.5f + 1.0f / 2000.0f, 0.5f, 0.5f});
	const engine::assets::MeshData merged = engine::render::BuildMeshData(mesh);
	REQUIRE(merged.Submeshes.size() == 1);
	CHECK(merged.Submeshes.front().IndexCount == 6);
	CHECK(paintOf(merged).empty());
}

namespace {
	EditableMesh PackingTriangle() {
		EditableMesh mesh;
		mesh.Positions = {Vector3{}, Vector3{1, 0, 0}, Vector3{0, 1, 0}};
		mesh.Normals.assign(3, Vector3{0, 0, 1});
		mesh.UVs = {Vector2{}, Vector2{1, 0}, Vector2{0, 1}};
		mesh.Colours.assign(3, Color3{0.2f, 0.4f, 0.6f});
		mesh.Alphas.assign(3, 0.3f);
		mesh.Indices = {0, 1, 2};
		mesh.Packing.Format = engine::scene::EditablePackingFormat::Unsigned4;
		return mesh;
	}
}

TEST_CASE("every packed editable attribute and codec has an explicit result", "[render][editablemeshes]") {
	EditableMesh mesh = PackingTriangle();
	for (const auto attribute :
		 {engine::scene::EditablePackingAttribute::Position,
		  engine::scene::EditablePackingAttribute::Normal,
		  engine::scene::EditablePackingAttribute::UV}) {
		mesh.Packing.Attributes = static_cast<uint8_t>(attribute);
		const auto packed = engine::render::BuildPackedMeshData(mesh);
		REQUIRE(packed.IsValid());
		const size_t selected = attribute == engine::scene::EditablePackingAttribute::Position ? 0
								: attribute == engine::scene::EditablePackingAttribute::Normal ? 1
																							   : 2;
		CHECK(packed.Streams[selected].Format == engine::render::PackedMeshFormat::Unsigned4);
		for (size_t stream = 0; stream < packed.Streams.size(); ++stream)
			if (stream != selected)
				CHECK(packed.Streams[stream].Format == engine::render::PackedMeshFormat::Float32);
	}

	mesh.Packing.Attributes =
		engine::scene::EditablePackingAttribute::Colour | engine::scene::EditablePackingAttribute::Alpha;
	const auto coloured = engine::render::BuildPackedMeshData(mesh);
	REQUIRE(coloured.IsValid());
	REQUIRE(coloured.Submeshes.size() == 1);
	CHECK(coloured.Submeshes[0].BaseColour[0] == Approx(3.0f / 15.0f));
	CHECK(coloured.Submeshes[0].BaseColour[3] == Approx(1.0f - 4.0f / 15.0f));

	// Every codec keeps its odd tail byte when the stream does not fill it.
	mesh.Packing.Attributes = static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Position);
	for (const auto &[format, expected] : std::array{
			 std::pair{engine::scene::EditablePackingFormat::Float16, size_t{18}},
			 std::pair{engine::scene::EditablePackingFormat::Float8E4M3FN, size_t{9}},
			 std::pair{engine::scene::EditablePackingFormat::Signed16, size_t{18}},
			 std::pair{engine::scene::EditablePackingFormat::Unsigned16, size_t{18}},
			 std::pair{engine::scene::EditablePackingFormat::Signed8, size_t{9}},
			 std::pair{engine::scene::EditablePackingFormat::Unsigned8, size_t{9}},
			 std::pair{engine::scene::EditablePackingFormat::Signed4, size_t{5}},
			 std::pair{engine::scene::EditablePackingFormat::Unsigned4, size_t{5}},
			 std::pair{engine::scene::EditablePackingFormat::Boolean, size_t{2}},
		 }) {
		mesh.Packing.Format = format;
		const auto packed = engine::render::BuildPackedMeshData(mesh);
		REQUIRE(packed.IsValid());
		CHECK(packed.Streams[0].ByteCount == expected);
		CHECK(packed.Vertices.size() < mesh.Positions.size() * sizeof(engine::assets::MeshVertex));
	}
}

namespace {
	// The warnings logged while it lives.
	struct Warnings {
		std::vector<std::string> Lines;
		spdlog::sink_ptr Sink =
			std::make_shared<spdlog::sinks::callback_sink_mt>([this](const spdlog::details::log_msg &entry) {
				if (entry.level == spdlog::level::warn)
					Lines.emplace_back(entry.payload.data(), entry.payload.size());
			});

		Warnings() {
			engine::core::Log::Logger().sinks().push_back(Sink);
		}
		~Warnings() {
			std::erase(engine::core::Log::Logger().sinks(), Sink);
		}
	};
}

TEST_CASE("a mesh with a broken number says so once and not while it is built", "[render][editablemeshes]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	const Warnings warnings;
	// Without a device: the refusal comes before one is asked for.
	render::Renderer renderer;
	render::EditableMeshUploader uploader;
	ecs::Store store("editable.broken");
	const auto part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "Bed");
	const auto mesh = store.CreateInstance(scene::EditableMeshClass(), "Frost");
	REQUIRE(store.SetParent(mesh, part));
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const auto refresh = [&] { (void)uploader.Refresh(store, renderer, core::Name("broken")); };

	REQUIRE(scene::AddVertex(store, mesh, {-1, -1, 0}));
	REQUIRE(scene::AddVertex(store, mesh, {1, nan, 0}));
	REQUIRE(scene::AddVertex(store, mesh, {0, 1, 0}, {0, nan, 0}));
	refresh();
	CHECK(warnings.Lines.empty());

	REQUIRE(scene::AddTriangle(store, mesh, 0, 1, 2));
	refresh();
	refresh();
	REQUIRE(warnings.Lines.size() == 1);
	CHECK(warnings.Lines[0].find("'Frost' in 'Bed'") != std::string::npos);
	CHECK(warnings.Lines[0].find("2 of 3 vertices") != std::string::npos);
	CHECK(warnings.Lines[0].find("position of vertex 1") != std::string::npos);

	// An edit that leaves one of them broken is not said again.
	REQUIRE(scene::SetVertexPosition(store, mesh, 1, {1, -1, 0}));
	refresh();
	CHECK(warnings.Lines.size() == 1);
}

namespace {
	// A strip of `cells` squares with a slope in it, so its bytes differ by `lift`.
	engine::ecs::Entity Strip(engine::ecs::Store &store, uint32_t cells, float lift) {
		using namespace engine;
		scene::EditableMeshGeometry geometry;
		for (uint32_t x = 0; x <= cells; ++x)
			for (uint32_t side = 0; side < 2; ++side) {
				geometry.Positions.push_back({float(x), lift * float(x), float(side)});
				geometry.Normals.push_back({0, 1, 0});
				geometry.UVs.push_back({float(x) / float(cells), float(side)});
				geometry.Colours.push_back(x % 2 == 0 ? Color3{1, 0, 0} : Color3{0, 0.5f, 1});
				geometry.Alphas.push_back(0.0f);
			}
		for (uint32_t x = 0; x < cells; ++x) {
			const uint32_t a = x * 2;
			geometry.Indices.insert(geometry.Indices.end(), {a, a + 1, a + 2, a + 2, a + 1, a + 3});
		}
		const auto mesh = store.CreateInstance(scene::EditableMeshClass(), "strip");
		REQUIRE(
			scene::ReplaceEditableMesh(store, mesh, std::move(geometry)) == scene::EditableMeshCommit::Applied
		);
		return mesh;
	}

	void DrawAt(engine::ecs::Store &store, engine::ecs::Entity mesh, float distance) {
		using namespace engine;
		const auto part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "part");
		scene::Visual visual;
		visual.Mesh = scene::EditableMeshContentName(store, mesh);
		store.Set(part, visual);
		store.Set(part, scene::Transform{core::CFrame(Vector3{0, 0, -distance})});
	}

	bool SameMesh(const engine::assets::MeshData &left, const engine::assets::MeshData &right) {
		return left.Indices == right.Indices && left.Submeshes.size() == right.Submeshes.size() &&
			   left.Vertices.size() == right.Vertices.size() && left.Minimum == right.Minimum &&
			   left.Maximum == right.Maximum &&
			   std::memcmp(
				   left.Vertices.data(),
				   right.Vertices.data(),
				   left.Vertices.size() * sizeof(engine::assets::MeshVertex)
			   ) == 0;
	}
}

TEST_CASE("a conversion on a worker is the conversion made here", "[render][editablemeshes]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store store("editable.workers");
	const auto plain = Strip(store, 300, 0.25f), packed = Strip(store, 40, 0.5f);
	scene::EditablePacking packing;
	packing.Attributes = static_cast<uint8_t>(scene::EditablePackingAttribute::Normal);
	packing.Format = scene::EditablePackingFormat::Float16;
	REQUIRE(scene::SetEditableMeshPacking(store, packed, packing));

	render::EditableConversions conversions;
	for (const auto entity : {plain, packed}) {
		const EditableMesh &mesh = *store.Get<EditableMesh>(entity);
		const auto conversion = conversions.Want(render::EditableSourceOf(store, entity, mesh));
		conversions.Start(conversion);
		// The same bytes again are the same conversion, whoever asks.
		CHECK(conversions.Want(render::EditableSourceOf(store, entity, mesh)) == conversion);
		conversions.Finish(std::array{conversion});
		REQUIRE(conversion->Finished.Ready());
		const render::ConvertedMesh &made = *conversion->Finished.Value();
		const assets::MeshData here = render::BuildMeshData(mesh);
		REQUIRE(made.Valid);
		CHECK(SameMesh(*made.Built, here));
		CHECK(made.UsesPacked == (entity == packed));
		if (made.UsesPacked) {
			const render::PackedMeshData bytes = render::BuildPackedMeshData(mesh);
			CHECK(made.Packed.Vertices == bytes.Vertices);
			CHECK(made.Packed.Indices == bytes.Indices);
		} else {
			const render::MeshDerived derived = render::DeriveMesh(here);
			CHECK(made.Derived.Content == derived.Content);
			CHECK(made.Derived.Clusters.size() == derived.Clusters.size());
			CHECK(made.Derived.UvDensity == derived.UvDensity);
			CHECK(made.Derived.RunUvDensity == derived.RunUvDensity);
		}
	}
	CHECK(conversions.Made() == 2);

	// One number of another mesh, and it is another mesh.
	const auto other = Strip(store, 300, 0.25f);
	REQUIRE(scene::SetVertexUV(store, other, 301, {9, 9}));
	const auto conversion =
		conversions.Want(render::EditableSourceOf(store, other, *store.Get<EditableMesh>(other)));
	CHECK_FALSE(conversion->Started);
}

TEST_CASE("an unchanged mesh is converted once for all its worlds", "[render][editablemeshes]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	// Without a device nothing is ever accepted, which is the hardest case: the finished
	// mesh is offered again and again and must not be made again.
	render::Renderer renderer;
	render::EditableMeshUploader uploader;
	render::EditableMeshPacing pacing;
	pacing.KeptBytes = size_t{1} << 20;
	pacing.Eye = Vector3{};
	ecs::Store server("editable.once.server"), client("editable.once.client");
	const auto original = Strip(server, 20, 0.5f), copy = Strip(client, 20, 0.5f);
	DrawAt(server, original, 5);
	DrawAt(client, copy, 5);
	const auto refresh = [&](int times) {
		for (int time = 0; time < times; ++time) {
			CHECK(uploader.Refresh(server, renderer, core::Name("once.server"), &pacing) == 0);
			CHECK(uploader.Refresh(client, renderer, core::Name("once.client"), &pacing) == 0);
		}
	};
	refresh(200);
	CHECK(uploader.Converted() == 1);
	CHECK(uploader.Waiting() == 2);
	// Nor when the picture is one that somebody asked for.
	for (int time = 0; time < 100; ++time)
		CHECK(uploader.Refresh(server, renderer, core::Name("once.server")) == 0);
	CHECK(uploader.Converted() == 1);

	REQUIRE(scene::AddTriangle(client, copy, 0, 3, 5));
	refresh(200);
	CHECK(uploader.Converted() == 2);

	client.DestroyInstance(copy);
	refresh(1);
	CHECK(uploader.Waiting() == 1);
}

TEST_CASE("a mesh nothing draws waits until it stands still", "[render][editablemeshes]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::Renderer renderer;
	render::EditableMeshUploader uploader;
	const render::EditableMeshPacing pacing;
	ecs::Store store("editable.unseen");
	const auto belt = Strip(store, 8, 0.5f);
	const auto refresh = [&] { (void)uploader.Refresh(store, renderer, core::Name("unseen"), &pacing); };
	// One that a script rewrites for an image graph is read out of the world, never drawn.
	for (int time = 0; time < 200; ++time) {
		REQUIRE(scene::AddTriangle(store, belt, 0, 1, 2 + time % 8));
		refresh();
	}
	CHECK(uploader.Converted() == 0);
	SECTION("a part that draws it takes it at once") {
		DrawAt(store, belt, 5);
		refresh();
		CHECK(uploader.Converted() == 1);
	}
	SECTION("and one left alone is there for whoever names it") {
		for (int time = 0; time < 100; ++time)
			refresh();
		CHECK(uploader.Converted() == 1);
	}
}

TEST_CASE("paced uploads bring in a world a piece at a time", "[render][gpu][editablemeshes][.]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	constexpr size_t MESHES = 30;
	ecs::Store store("editable.paced");
	store.Observe<EditableMesh>();
	store.Observe<scene::Visual>();
	const core::Name owner("editable:paced");
	std::vector<ecs::Entity> meshes;
	for (size_t count = 0; count < MESHES; ++count) {
		meshes.push_back(Strip(store, 20, 0.01f * float(count)));
		DrawAt(store, meshes.back(), 5.0f + float(count));
	}
	render::EditableMeshUploader uploader;
	render::EditableMeshPacing pacing;
	pacing.UploadBytes = 1;
	pacing.Eye = Vector3{};
	size_t uploaded = 0;
	for (size_t attempt = 0; attempt < BUILD_POLLS && uploaded < MESHES; ++attempt) {
		const size_t now = uploader.Refresh(store, fixture.Render, owner, &pacing);
		REQUIRE(now <= 1);
		uploaded += now;
		if (now == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	CHECK(uploaded == MESHES);
	CHECK(uploader.Converted() == MESHES);
	CHECK(uploader.Waiting() == 0);
	CHECK(uploader.Refresh(store, fixture.Render, owner, &pacing) == 0);
	CHECK(uploader.Looked() == 0);

	// What is on the device is what an upload without pacing puts there.
	const core::Name whole("editable:whole");
	render::EditableMeshUploader serial;
	CHECK(serial.Refresh(store, fixture.Render, whole) == MESHES);
	for (const auto mesh : meshes) {
		const core::Name name = scene::EditableMeshContentName(store, mesh);
		assets::MeshData paced, direct;
		REQUIRE(fixture.Render.CopyMesh(name, paced, 4096, 16384, owner) == render::MeshCopyStatus::Copied);
		REQUIRE(fixture.Render.CopyMesh(name, direct, 4096, 16384, whole) == render::MeshCopyStatus::Copied);
		CHECK(SameMesh(paced, direct));
	}

	// A small edit of what is drawn shows in the same call, also one that is no patch.
	const uint64_t before =
		fixture.Render.MeshRevision(scene::EditableMeshContentName(store, meshes[7]), owner);
	REQUIRE(scene::AddTriangle(store, meshes[7], 0, 3, 5));
	CHECK(uploader.Refresh(store, fixture.Render, owner, &pacing) == 1);
	CHECK(fixture.Render.MeshRevision(scene::EditableMeshContentName(store, meshes[7]), owner) > before);
	CHECK(uploader.Converted() == MESHES + 1);
}

TEST_CASE(
	"a mesh that breaks while it is drawn keeps its last good shape", "[render][gpu][editablemeshes][.]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	const Warnings warnings;
	render::EditableMeshUploader uploader;
	ecs::Store store("editable.breaks");
	const auto mesh = store.CreateInstance(scene::EditableMeshClass(), "Cloth");
	REQUIRE(scene::AddVertex(store, mesh, {-1, -1, 0}));
	REQUIRE(scene::AddVertex(store, mesh, {1, -1, 0}));
	REQUIRE(scene::AddVertex(store, mesh, {0, 1, 0}));
	REQUIRE(scene::AddTriangle(store, mesh, 0, 1, 2));
	const core::Name owner("breaks");
	const core::Name name = scene::EditableMeshContentName(store, mesh);
	REQUIRE(uploader.Refresh(store, fixture.Render, owner) == 1);
	CHECK(warnings.Lines.empty());

	// These edits go the short way, a patch of what is on the device.
	const float nan = std::numeric_limits<float>::quiet_NaN();
	for (size_t round = 1; round <= 2; ++round) {
		const uint64_t drawn = fixture.Render.MeshRevision(name, owner);
		REQUIRE(scene::SetVertexPosition(store, mesh, 0, {nan, -1, 0}));
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 0);
		CHECK(warnings.Lines.size() == round);
		CHECK(fixture.Render.MeshRevision(name, owner) == drawn);
		REQUIRE(scene::SetVertexPosition(store, mesh, 0, {-1, -2, 0}));
		CHECK(uploader.Refresh(store, fixture.Render, owner) == 1);
		CHECK(warnings.Lines.size() == round);
	}
}
